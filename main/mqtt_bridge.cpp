// MQTT firmware front end: publishes the fixtures to Home Assistant through MQTT discovery and applies commands.
// Message formats are in mqtt_payload.h (host-tested). The BLE side is the odelic_ble.cpp the Matter firmware uses.
#include "mqtt_bridge.h"
#include <sdkconfig.h>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <esp_crt_bundle.h>
#include <esp_log.h>
#include <esp_tls_errors.h>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <esp_mac.h>
#include <mqtt_client.h>
#include "ble_scan.h"
#include "config.h"
#include "group.h"
#include "mqtt_payload.h"
#include "odelic_ble.h"

static const char *TAG = "mqtt";
static constexpr int MQTT_QOS = 1;  // at least once: state and commands must not be lost, duplicates are harmless

static std::atomic<bool> s_running{false}, s_connected{false};
static esp_mqtt_client_handle_t s_client;
static std::mutex s_mutex;  // guards the status text and the last published values
static std::string s_status = "Not started";
static odelic::GroupTracker<MAX_FIXTURES> s_group;
static std::string s_id;  // "odelic-XXXX", from the Wi-Fi MAC like the host name
static mqtt_payload::Topics s_topics;
static std::string s_uri;

static std::string node_id() {
  uint8_t mac[6];
  ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
  char id[16];
  snprintf(id, sizeof(id), "odelic-%02X%02X", mac[4], mac[5]);
  return id;
}

static void set_status(const std::string &text) {
  std::lock_guard<std::mutex> lock(s_mutex);
  s_status = text;
}

std::string mqtt_bridge_status() {
  std::lock_guard<std::mutex> lock(s_mutex);
  return s_status;
}

// Non-blocking: the BLE worker calls this and must never wait for the network.
static void publish(const std::string &topic, const std::string &payload, bool retain) {
  if (!s_client || !s_connected)
    return;
  if (esp_mqtt_client_enqueue(s_client, topic.c_str(), payload.data(), payload.size(), MQTT_QOS, retain, true) < 0)
    ESP_LOGW(TAG, "could not queue %s", topic.c_str());
}

// Publishes the group's state. Called from the BLE worker after every fixture update and again after (re)connecting.
// force: send even if unchanged (after connecting, when the broker may have lost the retained values).
static std::string s_last_available, s_last_state;  // guarded by s_mutex
static void publish_group(bool force = false) {
  const odelic::Group group = s_group.current(fixture_configured);
  // An acknowledgement is not state: only a confirmed readback is published. And only changes: with a read every
  // second per fixture, repeating an unchanged state would flood the broker.
  const std::string available = group.reachable ? "online" : "offline";
  const std::string state = group.reachable ? mqtt_payload::state_json(group.status) : "";
  std::lock_guard<std::mutex> lock(s_mutex);
  if (force || available != s_last_available) {
    s_last_available = available;
    publish(s_topics.available(), available, true);
  }
  if (!state.empty() && (force || state != s_last_state)) {
    s_last_state = state;
    publish(s_topics.state(), state, true);
  }
}

// BLE worker task.
static void state_cb(size_t slot, bool reachable, const odelic::protocol::Status &actual) {
  s_group.update(slot, reachable, actual, fixture_configured);
  publish_group();
}

static void announce() {
  publish(s_topics.status(), "online", true);
  publish("homeassistant/binary_sensor/" + mqtt_payload::bridge_identifier(s_id) + "/config",
          mqtt_payload::bridge_config(s_topics, s_id), true);
  publish("homeassistant/light/" + mqtt_payload::bridge_identifier(s_id) + "/config",
          mqtt_payload::light_config(s_topics, s_id), true);
  // Earlier versions announced every fixture as a device of its own. Those messages are retained on the broker, so
  // clear them (an empty retained payload removes a Home Assistant entity).
  for (size_t i = 0; i < MAX_FIXTURES; i++) {
    if (!g_config.fixtures[i].used)
      continue;
    publish("homeassistant/light/odelic_" + mqtt_payload::mac_hex(g_config.fixtures[i].addr) + "/config", "", true);
    publish(s_topics.base + "/" + std::to_string(i) + "/state", "", true);
    publish(s_topics.base + "/" + std::to_string(i) + "/available", "", true);
  }
  publish_group(true);
}

// One command for the whole group: every configured fixture gets it.
static void handle_command(const std::string &topic, const std::string &payload) {
  if (topic != s_topics.set()) {
    ESP_LOGW(TAG, "ignored message on %s", topic.c_str());
    return;
  }
  const mqtt_payload::Command c = mqtt_payload::parse_command(payload);
  ESP_LOGI(TAG, "command for all lights: %s", payload.c_str());
  // Same separate fields as the Matter side, so a brightness change keeps the actual colour and a colour change keeps
  // the actual brightness (the BLE layer merges them with each fixture's confirmed state).
  for (size_t slot = 0; slot < MAX_FIXTURES; slot++) {
    if (!g_config.fixtures[slot].used)
      continue;
    if (c.has_state)
      odelic::ble_command(slot, odelic::Field::ON, c.on ? 1 : 0);
    if (c.has_brightness && (!c.has_state || c.on))
      odelic::ble_command(slot, odelic::Field::LEVEL, mqtt_payload::brightness_to_level(c.brightness));
    if (c.has_color && (!c.has_state || c.on))
      odelic::ble_command(slot, odelic::Field::COLOR, odelic::protocol::mireds_to_step(c.mireds));
  }
}

static std::string refusal(esp_mqtt_connect_return_code_t code) {
  switch (code) {
    case MQTT_CONNECTION_REFUSE_BAD_USERNAME:
      return "the broker rejected the user name or password";
    case MQTT_CONNECTION_REFUSE_NOT_AUTHORIZED:
      return "the broker says this client is not authorized";
    case MQTT_CONNECTION_REFUSE_ID_REJECTED:
      return "the broker rejected the client id";
    case MQTT_CONNECTION_REFUSE_PROTOCOL:
      return "the broker does not accept MQTT 3.1.1";
    default:
      return "the broker is unavailable";
  }
}

// Why a connection attempt failed, in words a person can act on.
static std::string describe_error(const esp_mqtt_error_codes_t *error) {
  if (error->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED)
    return refusal(error->connect_return_code);
  switch (error->esp_tls_last_esp_err) {
    case ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME:
      return "the host name was not found (check the host)";
    case ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT:
      return "the connection timed out (check the host and port, and any firewall)";
    case ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST:
      return "could not connect (check that the broker runs and the port is right)";
    default:
      break;
  }
  if (error->esp_tls_cert_verify_flags)
    return "the broker's certificate is not trusted (check the CA certificate and the host name)";
  if (error->esp_tls_last_esp_err)
    return std::string("TLS error ") + esp_err_to_name(error->esp_tls_last_esp_err);
  return "cannot reach the broker (check the host, the port and the security mode)";
}

static void on_event(void *, esp_event_base_t, int32_t id, void *data) {
  auto *event = static_cast<esp_mqtt_event_handle_t>(data);
  switch (static_cast<esp_mqtt_event_id_t>(id)) {
    case MQTT_EVENT_CONNECTED:
      s_connected = true;
      set_status("Connected to " + s_uri);
      ESP_LOGI(TAG, "connected to %s", s_uri.c_str());
      esp_mqtt_client_subscribe_single(s_client, s_topics.set().c_str(), MQTT_QOS);
      announce();
      break;
    case MQTT_EVENT_DISCONNECTED:
      s_connected = false;
      set_status("Disconnected from " + s_uri + ", retrying");
      break;
    case MQTT_EVENT_ERROR: {
      const std::string why = describe_error(event->error_handle);
      set_status("Not connected: " + why);
      ESP_LOGW(TAG, "%s", why.c_str());
      break;
    }
    case MQTT_EVENT_DATA:
      // Commands are far smaller than the buffer; a message split over several events is ignored.
      if (event->current_data_offset == 0 && event->data_len == event->total_data_len)
        handle_command(std::string(event->topic, event->topic_len), std::string(event->data, event->data_len));
      break;
    default:
      break;
  }
}

// The text esp-mqtt keeps pointers to, for as long as a client lives.
struct ClientText {
  std::string uri, user, pass, ca, cert, key, client_id, will_topic;
};

static std::string broker_uri(const MqttConfig &mqtt) {
  const bool tls = mqtt.tls != MqttTls::OFF;
  const unsigned port = mqtt.port ? mqtt.port : tls ? MQTT_PORT_TLS : MQTT_PORT_PLAIN;
  return std::string(tls ? "mqtts://" : "mqtt://") + mqtt.host + ":" + std::to_string(port);
}

static void configure(esp_mqtt_client_config_t &cfg, ClientText &text, const MqttConfig &mqtt) {
  text.uri = broker_uri(mqtt);
  text.user = mqtt.user;
  text.pass = mqtt.pass;
  cfg.broker.address.uri = text.uri.c_str();
  cfg.credentials.client_id = text.client_id.c_str();
  if (!text.user.empty()) {
    cfg.credentials.username = text.user.c_str();
    cfg.credentials.authentication.password = text.pass.c_str();
  }
  if (mqtt.tls != MqttTls::OFF) {
    if (!text.ca.empty()) {
      cfg.broker.verification.certificate = text.ca.c_str();
      cfg.broker.verification.certificate_len = text.ca.size() + 1;  // PEM must include its terminating NUL
    } else {
      cfg.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;  // the built-in list of public CAs
    }
  }
  if (mqtt.tls == MqttTls::CLIENT_CERT) {
    cfg.credentials.authentication.certificate = text.cert.c_str();
    cfg.credentials.authentication.certificate_len = text.cert.size() + 1;
    cfg.credentials.authentication.key = text.key.c_str();
    cfg.credentials.authentication.key_len = text.key.size() + 1;
  }
  cfg.buffer.size = 2048;  // the largest message is a discovery config of about 800 bytes
  cfg.buffer.out_size = 2048;
}

static ClientText s_text;

static void start_client(const MqttConfig &mqtt) {
  s_text.client_id = s_id;
  s_text.will_topic = s_topics.status();
  s_text.ca = config_load_mqtt_pem(MqttPem::CA);
  s_text.cert = config_load_mqtt_pem(MqttPem::CLIENT_CERT);
  s_text.key = config_load_mqtt_pem(MqttPem::CLIENT_KEY);
  esp_mqtt_client_config_t cfg = {};
  configure(cfg, s_text, mqtt);
  s_uri = s_text.uri;
  // If this device vanishes, Home Assistant marks every light unavailable.
  cfg.session.last_will.topic = s_text.will_topic.c_str();
  cfg.session.last_will.msg = "offline";
  cfg.session.last_will.msg_len = 7;
  cfg.session.last_will.qos = MQTT_QOS;
  cfg.session.last_will.retain = 1;
  s_client = esp_mqtt_client_init(&cfg);
  ESP_ERROR_CHECK(s_client ? ESP_OK : ESP_ERR_NO_MEM);
  ESP_ERROR_CHECK(esp_mqtt_client_register_event(s_client, MQTT_EVENT_ANY, on_event, nullptr));
  set_status("Connecting to " + s_uri);
  ESP_ERROR_CHECK(esp_mqtt_client_start(s_client));
}

// ---- "Test connection" on the web page ----
// Chosen policy: a TLS handshake over Wi-Fi can take several seconds.
static constexpr uint32_t TEST_TIMEOUT_MS = 12000;
static constexpr EventBits_t TEST_CONNECTED = 1, TEST_FAILED = 2;
struct TestResult {
  EventGroupHandle_t events;
  std::string failure;
};

static void on_test_event(void *context, esp_event_base_t, int32_t id, void *data) {
  auto *result = static_cast<TestResult *>(context);
  if (id == MQTT_EVENT_CONNECTED) {
    xEventGroupSetBits(result->events, TEST_CONNECTED);
  } else if (id == MQTT_EVENT_ERROR) {
    result->failure = describe_error(static_cast<esp_mqtt_event_handle_t>(data)->error_handle);
    xEventGroupSetBits(result->events, TEST_FAILED);
  }
}

std::string mqtt_bridge_test(const MqttConfig &config, const std::string &ca, const std::string &cert,
                             const std::string &key) {
  if (!config.host[0])
    return "Enter a broker host first.";
  ClientText text;
  text.client_id = node_id() + "-test";  // never the running client's id: a broker drops the older of two equal ids
  text.ca = ca;
  text.cert = cert;
  text.key = key;
  esp_mqtt_client_config_t cfg = {};
  configure(cfg, text, config);
  cfg.network.disable_auto_reconnect = true;
  TestResult result{xEventGroupCreate(), ""};
  if (!result.events)
    return "Out of memory.";
  std::string answer;
  esp_mqtt_client_handle_t client = esp_mqtt_client_init(&cfg);
  if (!client) {
    vEventGroupDelete(result.events);
    return "Out of memory.";
  }
  esp_mqtt_client_register_event(client, MQTT_EVENT_ANY, on_test_event, &result);
  if (esp_mqtt_client_start(client) != ESP_OK) {
    answer = "FAILED: the test client could not start.";
  } else {
    const EventBits_t bits = xEventGroupWaitBits(result.events, TEST_CONNECTED | TEST_FAILED, pdTRUE, pdFALSE,
                                                 pdMS_TO_TICKS(TEST_TIMEOUT_MS));
    if (bits & TEST_CONNECTED)
      answer = "OK: connected to " + text.uri + (config.user[0] ? " as " + std::string(config.user) : "") + ".";
    else if (bits & TEST_FAILED)
      answer = "FAILED: " + result.failure + ".";
    else
      answer = "FAILED: no answer from " + text.uri + " within 12 seconds.";
  }
  esp_mqtt_client_destroy(client);
  vEventGroupDelete(result.events);
  return answer;
}

void mqtt_bridge_run() {
  s_id = node_id();
  s_topics.base = "odelic/" + s_id;
  // The Matter firmware gets the BLE host from Matter; here nothing else starts it.
  if (!ble_host_start())
    ESP_LOGE(TAG, "the Bluetooth host did not start");
  odelic::ble_start(state_cb);
  odelic::ble_set_allowed(true);
  s_running = true;
  const MqttConfig mqtt = config_load_mqtt();
  if (!g_config.wifi_ssid[0]) {
    // Without Wi-Fi nothing has created the TCP/IP stack, and starting the client would assert.
    set_status("No Wi-Fi network saved");
    ESP_LOGW(TAG, "no Wi-Fi network saved: MQTT not started");
    return;
  }
  if (!mqtt.host[0]) {
    set_status("No broker saved");
    ESP_LOGW(TAG, "no MQTT broker saved");
    return;
  }
  start_client(mqtt);
}

bool mqtt_bridge_running() { return s_running; }
