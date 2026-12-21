// NimBLE central for Odelic fixtures. Login, framing and the command planning are adapted from
// derrickhayashi/odelic-esphome (MIT, see ../LICENSE).
// All state is owned by one worker task; NimBLE callbacks only post events.
//
// One gateway connection. The fixtures form a mesh and the fixture we are connected to relays packets addressed to the
// others, as a phone does. This was tested on three fixtures: the discovery broadcast was answered by all three, and
// readback and POWER ON/OFF for another fixture worked through one connection. Fixtures refused new connections while
// another bridge held them, so keeping a connection to every fixture, as this client first did, locked every other
// bridge out. Now the client holds one connection to one configured fixture, addresses the others by their mesh
// addresses, and tries another configured fixture when one is busy or gone. See ble_share.h.
#include <sdkconfig.h>
#include "odelic_ble.h"
#include <atomic>
#include <cstring>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <host/ble_hs.h>
#include <host/ble_uuid.h>
#include <psa/crypto.h>
#include "ble_share.h"
#include "config.h"

namespace odelic {
static const char *TAG = "odelic";

// 9e5d1e47-5c13-43a0-8635-82adffcX386f, X = 0 service, 1 command, 2 status (little-endian).
#define ODELIC_UUID(x) \
  BLE_UUID128_INIT(0x6f, 0x38, x, 0xff, 0xad, 0x82, 0x35, 0x86, 0xa0, 0x43, 0x13, 0x5c, 0x47, 0x1e, 0x5d, 0x9e)
static const ble_uuid128_t SERVICE = ODELIC_UUID(0xc0);
static const ble_uuid128_t COMMAND = ODELIC_UUID(0xc1);
static const ble_uuid128_t STATUS = ODELIC_UUID(0xc2);

static constexpr uint32_t CONNECT_TIMEOUT_MS = 5000;
static constexpr uint32_t GATT_SETUP_TIMEOUT_MS = 8000;
static constexpr uint32_t WRITE_TIMEOUT_MS = 3000;
static constexpr uint32_t TRANSACTION_TIMEOUT_MS = 4000;
static constexpr uint32_t REPLY_ADDRESS_TIMEOUT_MS = 3000;
static constexpr uint32_t SETTLE_MS = 500;
// Time between two state reads of one fixture: how soon a change made with the remote shows up. See Kconfig.
static constexpr uint32_t POLL_MS = CONFIG_ODELIC_STATE_POLL_MS;
static constexpr uint32_t DEBOUNCE_MS = 300;
static constexpr uint32_t COMMAND_EXPIRY_MS = 60000;
static constexpr uint8_t MAX_ATTEMPTS = 3;
static constexpr size_t MAX_NOTIFY = 248;
// How long the mesh has to answer the discovery broadcast. The replies of three fixtures all arrived within 0.2 s; the
// wait ends earlier when every configured fixture has answered. Chosen policy: generous, because a fixture that is
// busy relaying may answer late.
static constexpr uint32_t DISCOVERY_WINDOW_MS = 2500;
// How often a configured fixture that did not answer is looked for again while the connection stays up.
static constexpr uint32_t REDISCOVER_MS = 15000;
// Readbacks of one fixture that may fail in a row before it is reported unreachable (it may be off at the wall switch).
static constexpr uint8_t MAX_QUERY_FAILURES = 3;
// Pause before the next configured fixture is tried as the gateway after one refused. Chosen policy: short, because a
// refusal (the fixture is held by another controller) says nothing about the others.
static constexpr uint32_t NEXT_FIXTURE_DELAY_MS = 200;
// Release mode (see Kconfig): the connection is let go after this much inactivity and reopened to read the fixtures.
static constexpr uint32_t RELEASE_AFTER_MS = CONFIG_ODELIC_BLE_RELEASE_AFTER_S * 1000u;
#ifdef CONFIG_ODELIC_BLE_RELEASED_POLL_S
static constexpr uint32_t RELEASED_POLL_MS = CONFIG_ODELIC_BLE_RELEASED_POLL_S * 1000u;
#else
static constexpr uint32_t RELEASED_POLL_MS = 0;
#endif
// In release mode a reading is trusted for this long: several reconnection periods plus the time a reconnection takes.
static constexpr uint32_t RELEASED_STALE_MS = 3 * RELEASED_POLL_MS + RELEASE_AFTER_MS + 30000;

// The connection's setup. READY means logged in; what is read and written after that belongs to the fixtures (Tx).
enum class Phase { IDLE, CONNECTING, MTU, SERVICES, CHARS, DESCRIPTORS, SUBSCRIBING, CHALLENGE, LOGIN, READY };
// What one fixture is waiting for on the connection.
enum class Tx : uint8_t { IDLE, QUERYING, SETTLING };
enum class Ev : uint8_t {
  COMMAND_IN,
  CONNECTED,
  DISCONNECTED,
  MTU,
  SERVICE,
  SERVICES_DONE,
  CHAR,
  CHARS_DONE,
  DESCRIPTOR,
  DESCRIPTORS_DONE,
  WRITTEN,
  NOTIFY
};

struct Event {
  Ev type;
  uint8_t slot;         // COMMAND_IN only
  uint16_t generation;  // drops callbacks that belong to an earlier connection
  uint16_t conn;
  uint16_t a, b;  // handles, or command field/value
  int status;
  uint16_t length;
  uint8_t data[MAX_NOTIFY];
};

// The one connection.
struct Link {
  Phase phase{Phase::IDLE};
  uint32_t phase_at{0}, write_at{0}, retry_at{0}, backoff{share::BACKOFF_START_MS};
  uint32_t ready_at{0}, work_at{0}, discover_at{0}, rediscover_at{0};
  uint16_t generation{0}, conn{BLE_HS_CONN_HANDLE_NONE};
  uint16_t svc_start{0}, svc_end{0}, command_handle{0}, notify_handle{0}, status_end{0}, cccd_handle{0};
  bool write_pending{false}, login_pending{false};
  bool have_mask{false}, have_own{false};
  bool discover_due{true}, discovering{false};
  bool releasing{false};  // the connection is being let go on purpose (release mode)
  bool released{false};   // it was let go on purpose and may be reopened as soon as a command arrives
  uint8_t login_reply[19]{}, mask[4]{}, own[4]{};
  size_t via{0};    // the configured fixture this connection goes to
  size_t next{0};   // the configured fixture to try next
  size_t tried{0};  // fixtures tried in a row without success
  size_t rr{0};     // where the next round over the fixtures starts, so none starves another
};

// One configured fixture, reached through the connection by its mesh address.
struct Fixture {
  Tx tx{Tx::IDLE};
  uint32_t tx_at{0}, poll_at{0}, ok_at{0};
  bool have_address{false}, poll_due{true}, fresh{false}, reported{false};
  uint8_t address[4]{}, failures{0};
  protocol::Status actual{};
  // Requested by Matter, MQTT or Zigbee, not yet turned into a transaction.
  bool want{false}, set_on{false}, set_level{false}, set_color{false};
  bool want_on{false};
  uint8_t want_level{20}, want_color{0};
  uint32_t want_at{0};
  // Transaction in progress.
  bool active{false};
  bool goal_on_set{false}, goal_level_set{false}, goal_color_set{false}, goal_on{false};
  uint8_t goal_level{20}, goal_color{0}, attempts{0};
  uint32_t goal_at{0};
};

static Link s_link;
static Fixture s_fixtures[MAX_FIXTURES];
static QueueHandle_t s_queue;
static StateCallback s_callback;
static std::atomic<bool> s_allowed{false};
static uint8_t s_home[4], s_password[4];

static uint32_t now_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }
static bool reached(uint32_t deadline) { return static_cast<int32_t>(now_ms() - deadline) >= 0; }
static bool used(size_t slot) { return g_config.fixtures[slot].used; }
static size_t used_count() {
  size_t count = 0;
  for (size_t i = 0; i < MAX_FIXTURES; i++)
    count += used(i);
  return count;
}

// ---- NimBLE callbacks (host task) -----------------------------------------------------
static void *token() { return reinterpret_cast<void *>(static_cast<uintptr_t>(s_link.generation)); }
static Event make(Ev type, void *arg, uint16_t conn, int status) {
  Event e{};
  e.type = type;
  e.generation = static_cast<uint16_t>(reinterpret_cast<uintptr_t>(arg));
  e.conn = conn;
  e.status = status;
  return e;
}
static void post(const Event &e) {
  if (xQueueSend(s_queue, &e, pdMS_TO_TICKS(50)) != pdTRUE)
    ESP_LOGE(TAG, "event queue full");
}
static int gap_cb(ble_gap_event *event, void *arg) {
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
      post(make(Ev::CONNECTED, arg, event->connect.conn_handle, event->connect.status));
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      post(make(Ev::DISCONNECTED, arg, event->disconnect.conn.conn_handle, event->disconnect.reason));
      break;
    case BLE_GAP_EVENT_NOTIFY_RX: {
      Event e = make(Ev::NOTIFY, arg, event->notify_rx.conn_handle, 0);
      const uint16_t len = OS_MBUF_PKTLEN(event->notify_rx.om);
      if (len > MAX_NOTIFY || os_mbuf_copydata(event->notify_rx.om, 0, len, e.data) != 0)
        break;
      e.length = len;
      e.a = event->notify_rx.attr_handle;
      post(e);
      break;
    }
    default:
      break;
  }
  return 0;
}
static int mtu_cb(uint16_t conn, const ble_gatt_error *error, uint16_t, void *arg) {
  post(make(Ev::MTU, arg, conn, error->status));
  return 0;
}
static int svc_cb(uint16_t conn, const ble_gatt_error *error, const ble_gatt_svc *svc, void *arg) {
  if (error->status == 0) {
    Event e = make(Ev::SERVICE, arg, conn, 0);
    e.a = svc->start_handle;
    e.b = svc->end_handle;
    post(e);
  } else {
    post(make(Ev::SERVICES_DONE, arg, conn, error->status == BLE_HS_EDONE ? 0 : error->status));
  }
  return 0;
}
static int chr_cb(uint16_t conn, const ble_gatt_error *error, const ble_gatt_chr *chr, void *arg) {
  if (error->status == 0) {
    Event e = make(Ev::CHAR, arg, conn, 0);
    e.a = chr->def_handle;
    e.b = chr->val_handle;
    if (!ble_uuid_cmp(&chr->uuid.u, &COMMAND.u))
      e.length = 1;
    if (!ble_uuid_cmp(&chr->uuid.u, &STATUS.u))
      e.length = 2;
    post(e);
  } else {
    post(make(Ev::CHARS_DONE, arg, conn, error->status == BLE_HS_EDONE ? 0 : error->status));
  }
  return 0;
}
static int dsc_cb(uint16_t conn, const ble_gatt_error *error, uint16_t, const ble_gatt_dsc *dsc, void *arg) {
  if (error->status == 0) {
    if (ble_uuid_u16(&dsc->uuid.u) == 0x2902) {
      Event e = make(Ev::DESCRIPTOR, arg, conn, 0);
      e.a = dsc->handle;
      post(e);
    }
  } else {
    post(make(Ev::DESCRIPTORS_DONE, arg, conn, error->status == BLE_HS_EDONE ? 0 : error->status));
  }
  return 0;
}
static int write_cb(uint16_t conn, const ble_gatt_error *error, ble_gatt_attr *, void *arg) {
  post(make(Ev::WRITTEN, arg, conn, error->status));
  return 0;
}

// ---- Crypto ----------------------------------------------------------------------------
static bool aes_ecb(const char *suffix, bool encrypt, const uint8_t *in, uint8_t *out, size_t size) {
  uint8_t key[16];
  for (size_t i = 0; i < 4; i++) {
    key[2 * i] = s_home[i];
    key[2 * i + 1] = s_password[i];
  }
  memcpy(key + 8, suffix, 8);
  psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
  psa_set_key_bits(&attr, 128);
  psa_set_key_algorithm(&attr, PSA_ALG_ECB_NO_PADDING);
  psa_set_key_usage_flags(&attr, encrypt ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT);
  psa_key_id_t id;
  if (psa_import_key(&attr, key, sizeof(key), &id) != PSA_SUCCESS)
    return false;
  size_t written = 0;
  const psa_status_t status = encrypt ? psa_cipher_encrypt(id, PSA_ALG_ECB_NO_PADDING, in, size, out, size, &written)
                                      : psa_cipher_decrypt(id, PSA_ALG_ECB_NO_PADDING, in, size, out, size, &written);
  psa_destroy_key(id);
  return status == PSA_SUCCESS && written == size;
}

// ---- State machine (worker task) -------------------------------------------------------
static void enter(Phase phase) {
  s_link.phase = phase;
  s_link.phase_at = now_ms();
}
// Tells the owner of the fixture that it is not reachable, and forgets its reading: unknown state never means OFF.
static void invalidate(size_t slot) {
  Fixture &f = s_fixtures[slot];
  const bool was_reported = f.reported;
  f.actual = {};
  f.reported = false;
  f.fresh = false;
  if (was_reported)
    s_callback(slot, false, f.actual);
}
static void report(size_t slot) {
  Fixture &f = s_fixtures[slot];
  f.reported = true;
  s_callback(slot, true, f.actual);
}
// Forgets everything the connection had learned. keep_readings: a connection let go on purpose keeps the last readings
// and the fixtures' mesh addresses, which do not change; a lost one invalidates the readings.
static void clear_link(bool keep_readings) {
  Link &l = s_link;
  l.generation++;  // drops callbacks of the old connection
  l.conn = BLE_HS_CONN_HANDLE_NONE;
  l.svc_start = l.svc_end = l.command_handle = l.notify_handle = l.status_end = l.cccd_handle = 0;
  l.write_pending = l.login_pending = false;
  l.have_mask = l.have_own = false;
  l.discover_due = true;
  l.discovering = false;
  l.releasing = false;
  enter(Phase::IDLE);
  for (size_t i = 0; i < MAX_FIXTURES; i++) {
    Fixture &f = s_fixtures[i];
    f.tx = Tx::IDLE;
    f.fresh = f.active = false;
    f.poll_due = true;
    if (!keep_readings) {
      f.have_address = false;
      invalidate(i);
    }
  }
}
// The connection could not be made or broke: try the next configured fixture soon, and after every one failed wait
// longer each time.
static void link_failed() {
  Link &l = s_link;
  clear_link(false);
  bool configured[MAX_FIXTURES];
  for (size_t i = 0; i < MAX_FIXTURES; i++)
    configured[i] = used(i);
  l.next = share::next_used(configured, MAX_FIXTURES, l.via);
  l.released = false;
  if (++l.tried >= used_count()) {
    l.tried = 0;
    l.retry_at = now_ms() + l.backoff;
    l.backoff = share::next_backoff_ms(l.backoff);
  } else {
    l.retry_at = now_ms() + NEXT_FIXTURE_DELAY_MS;
  }
}
static void fail(const char *reason) {
  Link &l = s_link;
  ESP_LOGW(TAG, "fixture %u: %s", static_cast<unsigned>(l.via + 1), reason);
  if (l.phase == Phase::CONNECTING)
    ble_gap_conn_cancel();
  else if (l.conn != BLE_HS_CONN_HANDLE_NONE)
    ble_gap_terminate(l.conn, BLE_ERR_REM_USER_CONN_TERM);
  link_failed();
}
// While s_allowed is false, Bluetooth belongs to Matter's commissioning: a phone pairing with the device needs the
// radio and the Bluetooth host to itself. Letting only new connections wait was not enough, because a connection that
// was already up kept being read every few seconds and the phone's connection dropped before pairing started.
static void release_for_pairing() {
  Link &l = s_link;
  ESP_LOGI(TAG, "released for pairing");
  if (l.phase == Phase::CONNECTING)
    ble_gap_conn_cancel();
  else if (l.conn != BLE_HS_CONN_HANDLE_NONE)
    ble_gap_terminate(l.conn, BLE_ERR_REM_USER_CONN_TERM);
  clear_link(false);
  l.tried = 0;
  l.backoff = share::BACKOFF_START_MS;  // not a failure: reconnect promptly once Bluetooth is allowed again
  l.retry_at = now_ms();
}
static bool write_attr(uint16_t handle, const uint8_t *data, size_t size) {
  Link &l = s_link;
  if (l.write_pending || !handle)
    return false;
  if (ble_gattc_write_flat(l.conn, handle, data, size, write_cb, token()) != 0) {
    fail("GATT write could not be queued");
    return false;
  }
  l.write_pending = true;
  l.write_at = now_ms();
  return true;
}
static void connect_link() {
  Link &l = s_link;
  bool configured[MAX_FIXTURES];
  for (size_t i = 0; i < MAX_FIXTURES; i++)
    configured[i] = used(i);
  const size_t slot =
      l.next < MAX_FIXTURES && configured[l.next] ? l.next : share::next_used(configured, MAX_FIXTURES, l.next);
  uint8_t own_type;
  if (slot >= MAX_FIXTURES || ble_hs_id_infer_auto(0, &own_type) != 0)
    return;
  const FixtureConfig &cfg = g_config.fixtures[slot];
  ble_addr_t peer = {};
  peer.type = cfg.addr_random ? BLE_ADDR_RANDOM : BLE_ADDR_PUBLIC;
  memcpy(peer.val, cfg.addr, 6);
  l.via = slot;
  l.released = false;
  enter(Phase::CONNECTING);
  const int rc = ble_gap_connect(own_type, &peer, CONNECT_TIMEOUT_MS, nullptr, gap_cb, token());
  if (rc != 0) {
    ESP_LOGW(TAG, "fixture %u: connect not started (%d)", static_cast<unsigned>(slot + 1), rc);
    link_failed();
  }
}
// Broadcast to the mesh: every fixture answers with its MAC address and its mesh address.
static void send_discovery() {
  Link &l = s_link;
  uint8_t ping[] = {3, 255, 255, 255, 255, 0xfe, 0, 0, 0, 0};
  memcpy(ping + 6, l.own, 4);
  if (write_attr(l.command_handle, ping, sizeof(ping))) {
    l.discovering = true;
    l.discover_due = false;
    l.discover_at = now_ms();
  }
}
// Asks one fixture, by its mesh address, for its state.
static void start_query(size_t slot) {
  Link &l = s_link;
  Fixture &f = s_fixtures[slot];
  if (!f.have_address || l.write_pending)
    return;
  uint8_t query[] = {3, 0, 0, 0, 0, 0x20, 0, 0, 0, 0, 0x70};
  memcpy(query + 1, f.address, 4);
  memcpy(query + 6, l.own, 4);
  f.fresh = false;
  if (write_attr(l.command_handle, query, sizeof(query))) {
    f.tx = Tx::QUERYING;
    f.tx_at = now_ms();
  }
}
static bool login(const uint8_t *challenge) {
  Link &l = s_link;
  uint8_t plain[16], answer[16], reply[19] = {1, 0x16, 3};
  if (!aes_ecb("LOGINKEY", false, challenge, plain, 16) || memcmp(plain, s_home, 4))
    return false;
  memcpy(l.mask, plain + 4, 4);
  l.have_mask = true;
  memcpy(answer, s_home, 4);
  memcpy(answer + 4, s_password, 4);
  memcpy(answer + 8, plain + 4, 4);
  memset(answer + 12, 4, 4);
  if (!aes_ecb("LOGINKEY", true, answer, reply + 3, 16))
    return false;
  memcpy(l.login_reply, reply, sizeof(reply));
  l.login_pending = true;  // sent after the challenge request is acknowledged
  return true;
}
static size_t decrypt(const uint8_t *data, size_t size, uint8_t *plain) {
  const Link &l = s_link;
  if (!l.have_mask || size < 22 || size > 246 || (size - 6) % 16)
    return 0;
  uint8_t cipher[240];
  const size_t length = size - 6;
  for (size_t i = 0; i < length; i++)
    cipher[i] = data[i + 6] ^ l.mask[i % 4];
  if (!aes_ecb("EVENTKEY", false, cipher, plain, length))
    return 0;
  const uint8_t padding = plain[length - 1];
  if (padding < 1 || padding > 16)
    return 0;
  for (size_t i = length - padding; i < length; i++)
    if (plain[i] != padding)
      return 0;
  return length - padding;
}
// Our own mesh address changed: replies are addressed to it, so every address and reading must be fetched again.
static void forget_addresses() {
  s_link.discover_due = true;
  for (Fixture &f : s_fixtures) {
    f.have_address = f.fresh = false;
    f.tx = Tx::IDLE;
    f.poll_due = true;
  }
}
static void notify(const uint8_t *data, size_t size) {
  Link &l = s_link;
  if (size == 18 && data[0] == 2 && data[1] == 0x20 && l.phase == Phase::CHALLENGE) {
    if (!login(data + 2))
      fail("login challenge mismatch (check the lighting ID)");
    return;
  }
  if (size == 3 && data[0] == 2 && data[1] == 0x16 && l.phase == Phase::LOGIN) {
    if (data[2] != 0)
      return fail("login rejected");
    ESP_LOGI(TAG, "logged in through fixture %u", static_cast<unsigned>(l.via + 1));
    enter(Phase::READY);
    l.ready_at = l.work_at = now_ms();
    l.tried = 0;
    l.backoff = share::BACKOFF_START_MS;
    l.next = l.via;  // stay with this fixture if the connection drops
    return;
  }
  if (size == 6 && data[0] == 1 && data[1] == 0x0a) {
    if (l.have_own && memcmp(l.own, data + 2, 4))
      forget_addresses();
    memcpy(l.own, data + 2, 4);
    l.have_own = true;
    return;
  }
  if (size < 22 || data[0] != 6 || !l.have_own || memcmp(data + 1, l.own, 4))
    return;
  uint8_t plain[240];
  const size_t length = decrypt(data, size, plain);
  if (!length)
    return;
  if (data[5] == 0xff && length >= 14) {
    // A mesh node's answer to the discovery broadcast: its MAC address, then its mesh address. The MAC picks the
    // configured fixture (the mesh can hold other fixtures that share the credentials, such as a neighbour's).
    for (size_t i = 0; i < MAX_FIXTURES; i++) {
      Fixture &f = s_fixtures[i];
      if (!used(i) || memcmp(plain, g_config.fixtures[i].addr, 6))
        continue;
      if (!f.have_address || memcmp(f.address, plain + 6, 4)) {
        memcpy(f.address, plain + 6, 4);
        f.have_address = true;
        f.fresh = false;
        f.poll_due = true;
        ESP_LOGI(TAG, "fixture %u: on the mesh at %02x%02x%02x%02x", static_cast<unsigned>(i + 1), f.address[0],
                 f.address[1], f.address[2], f.address[3]);
      }
    }
    return;
  }
  if (data[5] == 0x27) {
    // A status answer. Neighbours can share credentials, so the address in it must be that of a fixture we asked.
    for (size_t i = 0; i < MAX_FIXTURES; i++) {
      Fixture &f = s_fixtures[i];
      protocol::Status status;
      if (!used(i) || !f.have_address || f.tx != Tx::QUERYING ||
          !protocol::parse_status(plain, length, f.address, status))
        continue;
      f.actual = status;
      f.fresh = true;
      f.poll_due = false;
      f.poll_at = now_ms() + POLL_MS;
      f.ok_at = now_ms();
      f.failures = 0;
      f.tx = Tx::IDLE;
      // Do not report an old state over a command that is still being applied.
      if (!f.want && !f.active)
        report(i);
      return;
    }
  }
}
static void finish(size_t slot) {
  Fixture &f = s_fixtures[slot];
  f.active = false;
  if (!f.want && f.actual.known)
    report(slot);
}
static void apply(size_t slot) {
  Link &l = s_link;
  Fixture &f = s_fixtures[slot];
  protocol::Intent intent;
  intent.kind = protocol::Kind::LIGHT;
  intent.on = f.goal_on_set ? f.goal_on : f.actual.on;
  intent.brightness = f.goal_level_set  ? f.goal_level
                      : f.actual.levels ? protocol::BRIGHTNESS_STEPS - f.actual.dimming
                                        : protocol::BRIGHTNESS_STEPS;
  intent.set_color = f.goal_color_set;
  intent.color = f.goal_color;
  const protocol::Plan plan = protocol::plan(f.actual, intent);
  if (plan.action == protocol::Action::DONE)
    return finish(slot);
  if (plan.action == protocol::Action::REJECT || f.attempts >= MAX_ATTEMPTS) {
    ESP_LOGW(TAG, "fixture %u: command not confirmed", static_cast<unsigned>(slot + 1));
    return finish(slot);
  }
  std::array<uint8_t, 18> packet;
  if (!protocol::setting(f.address, l.own, FIXTURE_UNIT, plan.color, plan.dimming, packet))
    return finish(slot);
  if (write_attr(l.command_handle, packet.data(), packet.size())) {
    f.attempts++;
    f.fresh = false;
    f.tx = Tx::SETTLING;
    f.tx_at = now_ms();
  }
}
static void command(size_t slot, Field field, uint8_t value) {
  Fixture &f = s_fixtures[slot];
  if (!f.want)
    f.set_on = f.set_level = f.set_color = false;
  if (field == Field::ON) {
    f.set_on = true;
    f.want_on = value != 0;
  } else if (field == Field::LEVEL) {
    f.set_level = true;
    f.want_level = value;
  } else {
    f.set_color = true;
    f.want_color = value;
  }
  f.want = true;
  f.want_at = now_ms();
}
// Moves a settled request into the transaction, merging with one still in progress.
static void promote(Fixture &f) {
  if (!f.active)
    f.goal_on_set = f.goal_level_set = f.goal_color_set = false;
  if (f.set_on)
    f.goal_on_set = true, f.goal_on = f.want_on;
  if (f.set_level)
    f.goal_level_set = true, f.goal_level = f.want_level;
  if (f.set_color)
    f.goal_color_set = true, f.goal_color = f.want_color;
  f.want = false;
  f.active = true;
  f.attempts = 0;
  f.goal_at = f.want_at;
  f.fresh = false;  // always re-read the fixture before writing
  f.poll_due = true;
}
static void handle(const Event &e) {
  Link &l = s_link;
  if (e.type == Ev::COMMAND_IN) {
    if (e.slot < MAX_FIXTURES)
      command(e.slot, static_cast<Field>(e.a), e.b);
    return;
  }
  if (e.generation != l.generation) {
    // A connection we gave up on completed late: close it.
    if (e.type == Ev::CONNECTED && e.status == 0)
      ble_gap_terminate(e.conn, BLE_ERR_REM_USER_CONN_TERM);
    return;
  }
  switch (e.type) {
    case Ev::CONNECTED:
      if (e.status != 0) {
        // The reason is a NimBLE host status (BLE_HS_*, e.g. 13 = the connection attempt timed out) or, for 0x200 and
        // up, a controller error. A timeout is what a fixture that another controller holds looks like.
        ESP_LOGW(TAG, "fixture %u: connect failed (%d)", static_cast<unsigned>(l.via + 1), e.status);
        return link_failed();
      }
      l.conn = e.conn;
      enter(Phase::MTU);
      // The login reply and state notifications exceed the default 23-byte MTU.
      if (ble_gattc_exchange_mtu(l.conn, mtu_cb, token()) != 0)
        fail("MTU exchange failed");
      break;
    case Ev::DISCONNECTED:
      if (l.releasing) {
        ESP_LOGI(TAG, "connection released");
        clear_link(true);
        l.released = true;
        l.tried = 0;
        l.backoff = share::BACKOFF_START_MS;
        l.retry_at = now_ms() + RELEASED_POLL_MS;
      } else {
        ESP_LOGW(TAG, "fixture %u: disconnected (%d)", static_cast<unsigned>(l.via + 1), e.status);
        link_failed();
      }
      break;
    case Ev::MTU:
      if (e.status != 0)
        return fail("MTU exchange rejected");
      enter(Phase::SERVICES);
      if (ble_gattc_disc_svc_by_uuid(l.conn, &SERVICE.u, svc_cb, token()) != 0)
        fail("service discovery");
      break;
    case Ev::SERVICE:
      l.svc_start = e.a;
      l.svc_end = l.status_end = e.b;
      break;
    case Ev::SERVICES_DONE:
      if (e.status != 0 || !l.svc_start)
        return fail("Odelic service missing");
      enter(Phase::CHARS);
      if (ble_gattc_disc_all_chrs(l.conn, l.svc_start, l.svc_end, chr_cb, token()) != 0)
        fail("characteristic discovery");
      break;
    case Ev::CHAR:
      if (e.length == 1)
        l.command_handle = e.b;
      if (e.length == 2)
        l.notify_handle = e.b;
      if (l.notify_handle && e.a > l.notify_handle && e.a - 1 < l.status_end)
        l.status_end = e.a - 1;
      break;
    case Ev::CHARS_DONE:
      if (e.status != 0 || !l.command_handle || !l.notify_handle)
        return fail("characteristics missing");
      enter(Phase::DESCRIPTORS);
      if (ble_gattc_disc_all_dscs(l.conn, l.notify_handle, l.status_end, dsc_cb, token()) != 0)
        fail("descriptor discovery");
      break;
    case Ev::DESCRIPTOR:
      if (!l.cccd_handle)
        l.cccd_handle = e.a;
      break;
    case Ev::DESCRIPTORS_DONE: {
      if (e.status != 0 || !l.cccd_handle)
        return fail("notification descriptor missing");
      enter(Phase::SUBSCRIBING);
      const uint8_t enable[] = {1, 0};
      write_attr(l.cccd_handle, enable, sizeof(enable));
      break;
    }
    case Ev::WRITTEN:
      l.write_pending = false;
      if (e.status != 0)
        return fail("GATT write rejected");
      if (l.phase == Phase::SUBSCRIBING) {
        enter(Phase::CHALLENGE);
        const uint8_t request[] = {1, 0x20};
        write_attr(l.command_handle, request, sizeof(request));
      }
      break;
    case Ev::NOTIFY:
      if (e.a == l.notify_handle)
        notify(e.data, e.length);
      break;
    default:
      break;
  }
}

// Some configured fixture has a request or a transaction in progress.
static bool work_pending() {
  for (size_t i = 0; i < MAX_FIXTURES; i++) {
    const Fixture &f = s_fixtures[i];
    if (used(i) && (f.want || f.active || f.tx != Tx::IDLE))
      return true;
  }
  return false;
}
// Every configured fixture has been read since the connection came up.
static bool all_read() {
  for (size_t i = 0; i < MAX_FIXTURES; i++) {
    const Fixture &f = s_fixtures[i];
    if (used(i) && (!f.have_address || !f.actual.known || static_cast<int32_t>(f.ok_at - s_link.ready_at) < 0))
      return false;
  }
  return true;
}
// A command is waiting or being applied. Routine polling is not activity: it goes on while the connection is idle.
static bool command_pending() {
  for (size_t i = 0; i < MAX_FIXTURES; i++)
    if (used(i) && (s_fixtures[i].want || s_fixtures[i].active))
      return true;
  return false;
}
static bool address_missing() {
  for (size_t i = 0; i < MAX_FIXTURES; i++)
    if (used(i) && !s_fixtures[i].have_address)
      return true;
  return false;
}
static bool any_want() {
  for (size_t i = 0; i < MAX_FIXTURES; i++)
    if (used(i) && s_fixtures[i].want)
      return true;
  return false;
}

// What the connection does when it is READY: find the fixtures on the mesh, then read and write them one at a time.
static void ready_tick() {
  Link &l = s_link;
  const uint32_t now = now_ms();
  if (!l.have_own) {
    if (now - l.ready_at > REPLY_ADDRESS_TIMEOUT_MS)
      fail("no reply address");
    return;
  }
  if (l.discovering && (!address_missing() || now - l.discover_at >= DISCOVERY_WINDOW_MS)) {
    l.discovering = false;
    l.rediscover_at = now + REDISCOVER_MS;
    for (size_t i = 0; i < MAX_FIXTURES; i++)
      if (used(i) && !s_fixtures[i].have_address) {
        ESP_LOGW(TAG, "fixture %u: not heard on the mesh (switched off at the wall?)", static_cast<unsigned>(i + 1));
        invalidate(i);
      }
  }
  if (!l.discovering && !l.write_pending && (l.discover_due || (address_missing() && reached(l.rediscover_at))))
    return send_discovery();
  for (size_t k = 0; k < MAX_FIXTURES && !l.write_pending; k++) {
    const size_t i = (l.rr + k) % MAX_FIXTURES;
    Fixture &f = s_fixtures[i];
    if (!used(i) || !f.have_address)
      continue;
    if (f.tx == Tx::QUERYING && now - f.tx_at > TRANSACTION_TIMEOUT_MS) {
      // No answer: it may be off, or the mesh is busy. Try again at the next poll, and give up after a few.
      f.tx = Tx::IDLE;
      f.fresh = false;
      f.poll_due = false;
      f.poll_at = now + POLL_MS;
      if (++f.failures >= MAX_QUERY_FAILURES) {
        ESP_LOGW(TAG, "fixture %u: no answer", static_cast<unsigned>(i + 1));
        invalidate(i);
      }
      continue;
    }
    if (f.tx == Tx::SETTLING) {
      if (now - f.tx_at >= SETTLE_MS)
        start_query(i);
      continue;
    }
    if (f.tx != Tx::IDLE)
      continue;
    if (f.want && f.actual.known && now - f.want_at >= DEBOUNCE_MS)
      promote(f);
    if (f.active && f.fresh)
      apply(i);
    else if (f.poll_due || f.active || reached(f.poll_at))
      start_query(i);
    if (l.write_pending)
      l.rr = (i + 1) % MAX_FIXTURES;  // the next fixture goes first next time, so none is starved
  }
  if (command_pending() || l.discovering || l.discover_due)
    l.work_at = now;
  if (share::may_release(RELEASE_AFTER_MS, now - l.work_at, all_read(), !work_pending() && !l.discovering) &&
      !l.write_pending) {
    ESP_LOGI(TAG, "releasing the connection to fixture %u after %u s without activity",
             static_cast<unsigned>(l.via + 1), static_cast<unsigned>((now - l.work_at) / 1000));
    l.releasing = true;
    ble_gap_terminate(l.conn, BLE_ERR_REM_USER_CONN_TERM);
  }
}
static void tick() {
  Link &l = s_link;
  const uint32_t now = now_ms();
  for (size_t i = 0; i < MAX_FIXTURES; i++) {
    Fixture &f = s_fixtures[i];
    if (f.want && reached(f.want_at + COMMAND_EXPIRY_MS))
      f.want = false;
    if (f.active && reached(f.goal_at + COMMAND_EXPIRY_MS))
      f.active = false;
    // Between reconnections of the release mode a reading is trusted only for a while.
    if (RELEASE_AFTER_MS > 0 && f.reported && share::stale(now, f.ok_at, RELEASED_STALE_MS))
      invalidate(i);
  }
  if (!s_allowed) {
    if (l.phase != Phase::IDLE)
      release_for_pairing();
    return;
  }
  if (l.phase == Phase::IDLE) {
    // A released connection is reopened at the poll time, or at once when a command waits.
    const bool due = reached(l.retry_at) || (l.released && any_want());
    if (due && ble_hs_synced() && used_count() > 0)
      connect_link();
    return;
  }
  if (l.releasing)
    return;  // waiting for the disconnect event
  const uint32_t elapsed = now - l.phase_at;
  if (l.phase == Phase::CONNECTING) {
    if (elapsed > CONNECT_TIMEOUT_MS + 1000)
      fail("connect timeout");
    return;
  }
  if (l.write_pending && now - l.write_at > WRITE_TIMEOUT_MS)
    return fail("write acknowledgement timeout");
  const uint32_t limit = l.phase < Phase::CHALLENGE ? GATT_SETUP_TIMEOUT_MS : TRANSACTION_TIMEOUT_MS;
  if (l.phase != Phase::READY && elapsed > limit)
    return fail("transaction timeout");
  if (l.phase == Phase::CHALLENGE && l.login_pending && !l.write_pending) {
    l.login_pending = false;
    enter(Phase::LOGIN);
    write_attr(l.command_handle, l.login_reply, sizeof(l.login_reply));
  } else if (l.phase == Phase::READY) {
    ready_tick();
  }
}
static void worker(void *) {
  static Event event;
  uint32_t last_warning = 0;
  while (true) {
    if (xQueueReceive(s_queue, &event, pdMS_TO_TICKS(50)) == pdTRUE) {
      do
        handle(event);
      while (xQueueReceive(s_queue, &event, 0) == pdTRUE);
    }
    tick();
    if (s_allowed && !ble_hs_synced() && now_ms() - last_warning > 10000) {
      last_warning = now_ms();
      ESP_LOGW(TAG, "waiting for the BLE host started by Matter");
    }
  }
}

void ble_start(StateCallback callback) {
  s_callback = callback;
  ESP_ERROR_CHECK(psa_crypto_init() == PSA_SUCCESS ? ESP_OK : ESP_FAIL);
  // First four digits: decimal home ID, little-endian. Last four: ASCII password bytes.
  unsigned home = 0;
  for (size_t i = 0; i < 4; i++)
    home = home * 10 + (g_config.lighting_id[i] - '0');
  for (size_t i = 0; i < 4; i++) {
    s_home[i] = home >> (8 * i);
    s_password[i] = g_config.lighting_id[i + 4];
  }
  // Start at a random configured fixture: two bridges that start together then try different fixtures first.
  s_link.next = esp_random() % MAX_FIXTURES;
  s_queue = xQueueCreate(32, sizeof(Event));
  ESP_ERROR_CHECK(s_queue ? ESP_OK : ESP_ERR_NO_MEM);
  ESP_ERROR_CHECK(xTaskCreate(worker, "odelic", 6144, nullptr, 5, nullptr) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
void ble_set_allowed(bool allowed) { s_allowed = allowed; }
void ble_command(size_t slot, Field field, uint8_t value) {
  if (!s_queue)
    return;
  Event e{};
  e.type = Ev::COMMAND_IN;
  e.slot = slot;
  e.a = static_cast<uint16_t>(field);
  e.b = value;
  if (xQueueSend(s_queue, &e, 0) != pdTRUE)
    ESP_LOGE(TAG, "command dropped: queue full");
}
}  // namespace odelic
