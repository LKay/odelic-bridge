#include "matter_bridge.h"
#include <atomic>
#include <cstring>
#include <esp_coexist.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_openthread.h>
#include <esp_openthread_lock.h>
#include <esp_timer.h>
#include <openthread/ip6.h>
#include <openthread/link.h>
#include <openthread/thread.h>
#include <esp_matter.h>
#include <app/server/CommissioningWindowManager.h>
#include <app/server/Server.h>
#include <common_macros.h>
#include <platform/ESP32/OpenthreadLauncher.h>
#include <esp_matter_providers.h>
#include <platform/ConfigurationManager.h>
#include <platform/DeviceInstanceInfoProvider.h>
#include "config.h"
#include "group.h"
#include "led.h"
#include "odelic_ble.h"
#include "pairing.h"
#include "wifi_net.h"

using namespace esp_matter;
using namespace chip::app::Clusters;

static const char *TAG = "bridge";
// The single proxy light that represents all fixtures. The fixtures are not exposed one by one.
static uint16_t s_light_endpoint;
static odelic::GroupTracker<MAX_FIXTURES> s_group;
static std::atomic<bool> s_accept{false};
static std::atomic<bool> s_running{false};
// Pairing is always on: the pairing window is opened again whenever it closes, so a hub can always share the device.
// Same as CONFIG_CHIP_DISCOVERY_TIMEOUT_SECS (config/sdkconfig.matter.defaults), the window that opens on its own for
// an unpaired device. Matter requires at least 180 s. Chosen policy: enough for a phone to find the device and pair.
static constexpr uint32_t PAIRING_WINDOW_S = 600;
static constexpr uint32_t STARTUP_PAIRING_DELAY_MS = 5000;  // chosen: the stored hubs are loaded after about 2 s
static constexpr uint32_t KEEP_PAIRING_PERIOD_MS = 5000;    // chosen: how often the window and the LED are checked
static constexpr uint32_t KEEP_PAIRING_KICK_MS = 1000;      // chosen: the check after a pairing ended
// A phone's Bluetooth link or a pairing session is taken as stuck after this long without an end event. Chosen policy:
// pairing takes well under a minute; a session that was dropped silently must not keep the fixtures locked out.
static constexpr int64_t PAIRING_STALE_US = 180LL * 1000000;
// A phone is connected over Bluetooth / a pairing session (PASE) is running. The SDK closes the pairing window as soon
// as the session starts, so a closed window alone does not mean pairing has ended.
static std::atomic<bool> s_ble_connected{false}, s_session_active{false};
static std::atomic<int64_t> s_pairing_since_us{0};

// A command on the proxy light goes to every configured fixture.
static esp_err_t attribute_cb(attribute::callback_type_t type, uint16_t endpoint_id, uint32_t cluster_id,
                              uint32_t attribute_id, esp_matter_attr_val_t *val, void *) {
  if (type != attribute::PRE_UPDATE || !s_accept || endpoint_id != s_light_endpoint)
    return ESP_OK;
  for (size_t slot = 0; slot < MAX_FIXTURES; slot++) {
    if (!g_config.fixtures[slot].used)
      continue;
    if (cluster_id == OnOff::Id && attribute_id == OnOff::Attributes::OnOff::Id) {
      odelic::ble_command(slot, odelic::Field::ON, val->val.b);
    } else if (cluster_id == LevelControl::Id && attribute_id == LevelControl::Attributes::CurrentLevel::Id) {
      if (val->val.u8 >= 1 && val->val.u8 <= 254)
        odelic::ble_command(slot, odelic::Field::LEVEL, odelic::protocol::matter_to_level(val->val.u8));
    } else if (cluster_id == ColorControl::Id && attribute_id == ColorControl::Attributes::ColorTemperatureMireds::Id) {
      if (val->val.u16)
        odelic::ble_command(slot, odelic::Field::COLOR, odelic::protocol::mireds_to_step(val->val.u16));
    }
  }
  return ESP_OK;
}

static esp_err_t identify_cb(identification::callback_type_t, uint16_t, uint8_t, uint8_t, void *) { return ESP_OK; }

static void report(uint16_t endpoint, uint32_t cluster, uint32_t attr, esp_matter_attr_val_t val) {
  if (attribute::report(endpoint, cluster, attr, &val) != ESP_OK)
    ESP_LOGW(TAG, "report failed: endpoint %u cluster 0x%lx", endpoint, static_cast<unsigned long>(cluster));
}

// BLE worker task: mirror the confirmed state of the fixtures, as one group, into the proxy light.
// report() does not call attribute_cb.
static void state_cb(size_t slot, bool reachable, const odelic::protocol::Status &actual) {
  const odelic::Group group = s_group.update(slot, reachable, actual, fixture_configured);
  const uint16_t ep = s_light_endpoint;
  if (!ep || !group.reachable || !group.status.known)
    return;
  lock::ScopedChipStackLock lock(portMAX_DELAY);
  esp_matter_attr_val_t current = {};
  // Reports only changes: the fixtures are read every second, and every report goes out to all subscribed hubs.
  if (attribute::get_val(ep, OnOff::Id, OnOff::Attributes::OnOff::Id, &current) != ESP_OK ||
      current.val.b != group.status.on)
    report(ep, OnOff::Id, OnOff::Attributes::OnOff::Id, esp_matter_bool(group.status.on));
  if (!group.status.levels)
    return;
  const uint8_t level = odelic::protocol::BRIGHTNESS_STEPS - group.status.dimming;
  current = {};
  // Only overwrite when the Matter value maps to a different fixture step, so sliders do not jump.
  if (attribute::get_val(ep, LevelControl::Id, LevelControl::Attributes::CurrentLevel::Id, &current) != ESP_OK ||
      odelic::protocol::matter_to_level(current.val.u8) != level)
    report(ep, LevelControl::Id, LevelControl::Attributes::CurrentLevel::Id,
           esp_matter_nullable_uint8(nullable<uint8_t>(odelic::protocol::level_to_matter(level))));
  current = {};
  if (attribute::get_val(ep, ColorControl::Id, ColorControl::Attributes::ColorTemperatureMireds::Id, &current) !=
          ESP_OK ||
      !current.val.u16 || odelic::protocol::mireds_to_step(current.val.u16) != group.status.color)
    report(ep, ColorControl::Id, ColorControl::Attributes::ColorTemperatureMireds::Id,
           esp_matter_uint16(odelic::protocol::step_to_mireds(group.status.color)));
}

static bool pairing_in_progress() {
  return (s_ble_connected || s_session_active) && esp_timer_get_time() - s_pairing_since_us < PAIRING_STALE_US;
}

// Bluetooth belongs to Matter until the device has a hub, and while a phone is pairing; otherwise to the fixtures. A
// device with a hub keeps its always-on window on the network only (see keep_pairing_on), so it needs no Bluetooth.
static void update_ble_permission() {
  odelic::ble_set_allowed(chip::Server::GetInstance().GetFabricTable().FabricCount() > 0 && !pairing_in_progress());
}

// Pairing progress, shown on the web page (see matter_bridge_status). Each message also logs the free heap, because
// memory is what pairing failed on before.
static std::atomic<const char *> s_message{"Waiting for a hub: scan the QR code."};
static void progress(const char *message) {
  s_message = message;
  ESP_LOGI(TAG, "pairing: %s (free heap %u, lowest %u)", message, static_cast<unsigned>(esp_get_free_heap_size()),
           static_cast<unsigned>(esp_get_minimum_free_heap_size()));
}

// The SDK copies the addresses OpenThread configures (such as the one derived from the border router's prefix, the
// address hubs are told to use) to the lwIP interface through events. A copy that does not arrive leaves an address
// that is advertised but that lwIP drops packets for: the hub's secure-session request then never reaches Matter
// (seen: three addresses on the Thread interface in one pairing, two in the next). So every few seconds any Thread
// address missing from lwIP is added.
static constexpr uint64_t ADDRESS_SYNC_PERIOD_US = 2ULL * 1000000;
static constexpr char THREAD_NETIF_KEY[] = "OT_DEF";  // ESP-IDF's key for the OpenThread interface

static void sync_thread_addresses(void *) {
  esp_netif_t *netif = esp_netif_get_handle_from_ifkey(THREAD_NETIF_KEY);
  if (!netif || !esp_netif_is_netif_up(netif))
    return;
  esp_ip6_addr_t wanted[CONFIG_LWIP_IPV6_NUM_ADDRESSES];
  size_t wanted_count = 0;
  if (!esp_openthread_lock_acquire(pdMS_TO_TICKS(200)))
    return;
  if (otInstance *ot = esp_openthread_get_instance()) {
    for (const otNetifAddress *a = otIp6GetUnicastAddresses(ot); a && wanted_count < CONFIG_LWIP_IPV6_NUM_ADDRESSES;
         a = a->mNext) {
      const uint8_t *b = a->mAddress.mFields.m8;
      const bool link_local = b[0] == 0xfe && (b[1] & 0xc0) == 0x80;
      // The routing locator (...:0:ff:fe00:xxxx) is internal to Thread and not given to lwIP either.
      const bool locator = !memcmp(b + 8, "\0\0\0\xff\xfe\0", 6);
      if (!a->mValid || link_local || locator)
        continue;
      memcpy(wanted[wanted_count].addr, b, sizeof(wanted[0].addr));
      wanted[wanted_count].zone = 0;
      wanted_count++;
    }
  }
  esp_openthread_lock_release();
  esp_ip6_addr_t have[CONFIG_LWIP_IPV6_NUM_ADDRESSES];
  const int have_count = esp_netif_get_all_ip6(netif, have);
  for (size_t i = 0; i < wanted_count; i++) {
    bool found = false;
    for (int j = 0; j < have_count && !found; j++)
      found = !memcmp(have[j].addr, wanted[i].addr, sizeof(wanted[i].addr));
    if (!found) {
      ESP_LOGW(TAG, "thread: adding the missing address " IPV6STR " to the network stack", IPV62STR(wanted[i]));
      esp_netif_add_ip6_address(netif, wanted[i], true);
    }
  }
}

static void start_address_sync() {
  esp_timer_handle_t timer = nullptr;
  esp_timer_create_args_t args = {};
  args.callback = sync_thread_addresses;
  args.name = "thread_addr_sync";
  ESP_ERROR_CHECK(esp_timer_create(&args, &timer));
  ESP_ERROR_CHECK(esp_timer_start_periodic(timer, ADDRESS_SYNC_PERIOD_US));
}

// Runs in the Matter stack, every KEEP_PAIRING_PERIOD_MS and shortly after a pairing ended. It keeps the pairing window
// open, and the LED blinking while no hub is paired. Bluetooth is advertised only while there is no hub: with one,
// Bluetooth belongs to the fixtures and the window is reachable over the network alone.
static void keep_pairing_on(chip::System::Layer *, void *) {
  auto &server = chip::Server::GetInstance();
  const bool paired = server.GetFabricTable().FabricCount() > 0;
  if (!pairing_in_progress()) {
    s_ble_connected = false;
    s_session_active = false;
    auto &window = server.GetCommissioningWindowManager();
    if (!window.IsCommissioningWindowOpen()) {
      const auto advertise = paired ? chip::CommissioningWindowAdvertisement::kDnssdOnly
                                    : chip::CommissioningWindowAdvertisement::kAllSupported;
      if (window.OpenBasicCommissioningWindow(chip::System::Clock::Seconds32(PAIRING_WINDOW_S), advertise) !=
          CHIP_NO_ERROR)
        ESP_LOGW(TAG, "the pairing window could not be opened, retrying");
    }
  }
  if (paired)
    led_blink_off();
  else
    led_blink_setup();
  update_ble_permission();
  chip::DeviceLayer::SystemLayer().StartTimer(chip::System::Clock::Milliseconds32(KEEP_PAIRING_PERIOD_MS),
                                              keep_pairing_on, nullptr);
}

static void keep_pairing_on_soon() {
  auto &layer = chip::DeviceLayer::SystemLayer();
  layer.CancelTimer(keep_pairing_on, nullptr);
  layer.StartTimer(chip::System::Clock::Milliseconds32(KEEP_PAIRING_KICK_MS), keep_pairing_on, nullptr);
}

static void commissioning_ended() {
  s_session_active = false;
  s_ble_connected = false;
  if (chip::Server::GetInstance().GetFabricTable().FabricCount() > 0)
    esp_coex_preference_set(ESP_COEX_PREFER_BALANCE);
  keep_pairing_on_soon();
}

// Set when a hub completed pairing, until the next pairing starts: the phone's Bluetooth link closes right after it,
// and that is not a failed pairing.
static bool s_just_paired = false;

static void event_cb(const ChipDeviceEvent *event, intptr_t) {
  using namespace chip::DeviceLayer;
  switch (event->Type) {
    case DeviceEventType::kCommissioningWindowOpened:
      // Only a device without a hub pairs over Bluetooth. Radio priority to Bluetooth then: the phone's link was seen
      // dropping with a timeout within a second of connecting, with Wi-Fi active and before any pairing step. Wi-Fi
      // stays on; it just yields in a conflict.
      if (chip::Server::GetInstance().GetFabricTable().FabricCount() == 0) {
        s_just_paired = false;
        esp_coex_preference_set(ESP_COEX_PREFER_BT);
        progress("Waiting for a hub: scan the QR code.");
      }
      break;
    case DeviceEventType::kCHIPoBLEConnectionEstablished:
      s_ble_connected = true;
      s_pairing_since_us = esp_timer_get_time();
      s_just_paired = false;
      odelic::ble_set_allowed(false);
      progress("Phone connected over Bluetooth.");
      break;
    case DeviceEventType::kCommissioningSessionStarted:
      s_session_active = true;
      s_pairing_since_us = esp_timer_get_time();
      odelic::ble_set_allowed(false);
      progress("Secure session started, exchanging certificates.");
      break;
    case DeviceEventType::kThreadConnectivityChange:
      if (event->ThreadConnectivityChange.Result == kConnectivity_Established && s_session_active)
        progress("Joined the Thread network, waiting for the hub to finish.");
      break;
    case DeviceEventType::kCHIPoBLEConnectionClosed:
      s_ble_connected = false;
      // A phone that connected and left without pairing. After a started session the controller usually
      // continues over Thread.
      if (!s_session_active && !s_just_paired) {
        progress("Phone disconnected before pairing finished. Pairing is still on.");
        commissioning_ended();
      }
      break;
    case DeviceEventType::kCommissioningWindowClosed:
      // The SDK closes the window when a phone's session starts; that pairing carries on. Otherwise open it again.
      if (!s_session_active && !s_ble_connected)
        keep_pairing_on_soon();
      break;
    case DeviceEventType::kCommissioningComplete:
      s_just_paired = true;
      progress("Paired. The hub can control the lights now.");
      commissioning_ended();
      break;
    case DeviceEventType::kFailSafeTimerExpired:
      // A hub that is already paired often opens a second pairing window right afterwards (to share the device with
      // another app); when that one times out, the first pairing is still in place.
      if (chip::Server::GetInstance().GetFabricTable().FabricCount() > 0)
        progress("Paired. A later pairing session timed out; the hub keeps control.");
      else
        progress("Pairing failed: the hub did not finish in time. Try again.");
      commissioning_ended();
      break;
    case DeviceEventType::kFabricRemoved:
      // Removed from the last hub: start over so it can be paired again over Bluetooth.
      if (chip::Server::GetInstance().GetFabricTable().FabricCount() == 0)
        matter_bridge_factory_reset();
      break;
    default:
      break;
  }
}

// The proxy light's initial values. The colour range is the one every Odelic fixture has (protocol.h).
static endpoint_t *create_proxy_light(node_t *node) {
  endpoint::color_temperature_light::config_t light;
  light.on_off.on_off = false;
  light.on_off_lighting.start_up_on_off = nullptr;
  light.level_control.current_level = 254;
  light.level_control.on_level = nullptr;
  light.level_control_lighting.start_up_current_level = nullptr;
  light.color_control.color_mode = static_cast<uint8_t>(ColorControl::ColorMode::kColorTemperature);
  light.color_control.enhanced_color_mode = static_cast<uint8_t>(ColorControl::ColorMode::kColorTemperature);
  const uint16_t min = odelic::protocol::step_to_mireds(odelic::protocol::COLOR_STEP_MAX);
  const uint16_t max = odelic::protocol::step_to_mireds(0);
  light.color_control_color_temperature.color_temperature_mireds = (min + max) / 2;
  light.color_control_color_temperature.color_temp_physical_min_mireds = min;
  light.color_control_color_temperature.color_temp_physical_max_mireds = max;
  light.color_control_color_temperature.couple_color_temp_to_level_min_mireds = min;
  light.color_control_color_temperature.start_up_color_temperature_mireds = nullptr;
  return endpoint::color_temperature_light::create(node, &light, ENDPOINT_FLAG_NONE, nullptr);
}

// What hubs show for this device. The SDK default is "TEST_PRODUCT", for which Apple Home falls back to "Matter
// Accessory". Hubs may keep a name they stored when the device was paired, so re-add the accessory to see a change.
static constexpr char DEVICE_NAME[] = "Matter Bridge";
static constexpr char VENDOR_NAME[] = "ODELIC";

// The device's own identity for hubs. Vendor and product name and ID are the mandatory part; the optional fields
// (part number, URL, manufacturing date, ...) are left out. The IDs are the ones the pairing code already uses
// (CONFIG_DEVICE_VENDOR_ID / PRODUCT_ID, Matter's test values).
#if CONFIG_CUSTOM_DEVICE_INSTANCE_INFO_PROVIDER
class NamedDeviceInfo : public chip::DeviceLayer::DeviceInstanceInfoProvider {
 public:
  CHIP_ERROR GetVendorName(char *buf, size_t size) override { return copy(buf, size, VENDOR_NAME); }
  CHIP_ERROR GetVendorId(uint16_t &id) override {
    id = CONFIG_DEVICE_VENDOR_ID;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR GetProductName(char *buf, size_t size) override { return copy(buf, size, DEVICE_NAME); }
  CHIP_ERROR GetProductId(uint16_t &id) override {
    id = CONFIG_DEVICE_PRODUCT_ID;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR GetPartNumber(char *, size_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }
  CHIP_ERROR GetProductURL(char *, size_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }
  CHIP_ERROR GetProductLabel(char *, size_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }
  CHIP_ERROR GetSerialNumber(char *buf, size_t size) override {
    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    char text[16];
    snprintf(text, sizeof(text), "ODELIC%02X%02X%02X", mac[3], mac[4], mac[5]);  // stable and unique per device
    return copy(buf, size, text);
  }
  CHIP_ERROR GetManufacturingDate(uint16_t &, uint8_t &, uint8_t &) override { return CHIP_ERROR_NOT_IMPLEMENTED; }
  CHIP_ERROR GetHardwareVersion(uint16_t &version) override {
    version = 0;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR GetHardwareVersionString(char *buf, size_t size) override { return copy(buf, size, "1.0"); }
  CHIP_ERROR GetRotatingDeviceIdUniqueId(chip::MutableByteSpan &) override { return CHIP_ERROR_NOT_IMPLEMENTED; }

 private:
  static CHIP_ERROR copy(char *buf, size_t size, const char *text) {
    if (strlen(text) >= size)
      return CHIP_ERROR_BUFFER_TOO_SMALL;
    strcpy(buf, text);
    return CHIP_NO_ERROR;
  }
};
static NamedDeviceInfo s_device_info;
#endif

void matter_bridge_run() {
  node::config_t node_config;
  strlcpy(node_config.root_node.basic_information.node_label, DEVICE_NAME,
          sizeof(node_config.root_node.basic_information.node_label));
  node_t *node = node::create(&node_config, attribute_cb, identify_cb);
  ABORT_APP_ON_FAILURE(node != nullptr, ESP_LOGE(TAG, "node"));
  // One light for the whole group, directly on the node: a hub sees a light, not a bridge with a device per fixture.
  endpoint_t *light = create_proxy_light(node);
  ABORT_APP_ON_FAILURE(light != nullptr, ESP_LOGE(TAG, "light endpoint"));
  s_light_endpoint = endpoint::get_id(light);

  esp_openthread_platform_config_t thread = {};
  thread.radio_config.radio_mode = RADIO_MODE_NATIVE;
  thread.host_config.host_connection_mode = HOST_CONNECTION_MODE_NONE;
  thread.port_config.storage_partition_name = "nvs";
  thread.port_config.netif_queue_size = 10;
  thread.port_config.task_queue_size = 10;
  set_openthread_platform_config(&thread);

  set_custom_commissionable_data_provider(pairing_provider());
#if CONFIG_CUSTOM_DEVICE_INSTANCE_INFO_PROVIDER
  set_custom_device_instance_info_provider(&s_device_info);
#endif
  ESP_ERROR_CHECK(esp_matter::start(event_cb));
  start_address_sync();
  odelic::ble_start(state_cb);
  s_accept = true;
  s_running = true;
  lock::ScopedChipStackLock lock(portMAX_DELAY);
  update_ble_permission();
  // The stored hubs are loaded a moment after start, and "no hubs" must not be read before that (ServerReady is no use:
  // it waits for the network).
  chip::DeviceLayer::SystemLayer().StartTimer(chip::System::Clock::Milliseconds32(STARTUP_PAIRING_DELAY_MS),
                                              keep_pairing_on, nullptr);
}

void matter_bridge_factory_reset() { esp_matter::factory_reset(); }

bool matter_bridge_running() { return s_running; }

std::string matter_bridge_thread_info() {
  std::string info = "not on a Thread network yet";
  if (!s_running || !esp_openthread_lock_acquire(pdMS_TO_TICKS(200)))
    return info;
  if (otInstance *ot = esp_openthread_get_instance()) {
    const otDeviceRole role = otThreadGetDeviceRole(ot);
    if (role != OT_DEVICE_ROLE_DISABLED && role != OT_DEVICE_ROLE_DETACHED) {
      char text[96];
      snprintf(text, sizeof(text), "\"%s\", channel %u, %s", otThreadGetNetworkName(ot), otLinkGetChannel(ot),
               otThreadDeviceRoleToString(role));
      info = text;
    }
  }
  esp_openthread_lock_release();
  return info;
}

MatterStatus matter_bridge_status() {
  MatterStatus status{};
  if (!s_running)
    return status;
  lock::ScopedChipStackLock lock(portMAX_DELAY);
  auto &server = chip::Server::GetInstance();
  status.running = true;
  status.fabrics = server.GetFabricTable().FabricCount();
  status.message = s_message;
  return status;
}
