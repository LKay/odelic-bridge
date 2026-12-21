// Configuration page, used both in setup mode and while the bridge is running.
#include "web_ui.h"
#include <atomic>
#include <cstring>
#include <string>
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#if defined(ODELIC_MQTT)
#include "mqtt_bridge.h"
#elif defined(ODELIC_ZIGBEE)
#include "zigbee_bridge.h"
#else
#include <qrcode.h>
#endif
#include "ble_scan.h"
#include "config.h"
#include "form.h"
#if !defined(ODELIC_MQTT) && !defined(ODELIC_ZIGBEE)
#include "matter_bridge.h"
#include "pairing.h"
#endif
#include "text.h"

static constexpr uint64_t RESTART_DELAY_US = 1500000;  // lets the browser receive the reply
static std::atomic<int64_t> s_last_activity{0};

static void schedule_restart() {
  esp_timer_create_args_t args = {};
  args.callback = [](void *) { esp_restart(); };
  args.name = "restart";
  esp_timer_handle_t timer;
  ESP_ERROR_CHECK(esp_timer_create(&args, &timer));
  ESP_ERROR_CHECK(esp_timer_start_once(timer, RESTART_DELAY_US));
}

static constexpr int HTTP_IO_TIMEOUT_S = 20;  // chosen policy: generous for a slow shared radio
// Chosen policy: the page is sent in pieces of about 2 KB, so this leaves room for them and the QR code.
static constexpr size_t MIN_PAGE_BLOCK_BYTES = 8192;
static constexpr size_t MAX_BODY = 16384;  // ten fixtures plus a URL-encoded CA certificate
#if !defined(ODELIC_MQTT) && !defined(ODELIC_ZIGBEE)
static constexpr int QR_QUIET_ZONE = 4;  // modules of white border required around a QR code

static void append_qr_svg(esp_qrcode_handle_t qr, void *out) {
  const int size = esp_qrcode_get_size(qr), full = size + 2 * QR_QUIET_ZONE;
  std::string &svg = *static_cast<std::string *>(out);
  svg.reserve(svg.size() + 4096);
  svg +=
      "<svg viewBox=\"0 0 " + std::to_string(full) + " " + std::to_string(full) +
      "\" shape-rendering=\"crispEdges\"><rect width=\"100%\" height=\"100%\" fill=\"#fff\"/><path fill=\"#000\" d=\"";
  // One "M x y h<run> v1 h-<run> z" per horizontal run of dark modules: far smaller than one square per module,
  // which matters because the page is built while Matter, Thread, BLE and Wi-Fi hold most of the RAM.
  for (int y = 0; y < size; y++) {
    for (int x = 0; x < size;) {
      if (!esp_qrcode_get_module(qr, x, y)) {
        x++;
        continue;
      }
      int run = 1;
      while (x + run < size && esp_qrcode_get_module(qr, x + run, y))
        run++;
      const std::string w = std::to_string(run);
      svg += "M" + std::to_string(x + QR_QUIET_ZONE) + " " + std::to_string(y + QR_QUIET_ZONE) + "h" + w + "v1h-" + w +
             "z";
      x += run;
    }
  }
  svg += "\"/></svg>";
}

// The QR code and the pairing code are secrets of the pairing window: only /qr hands them out, and only while a
// window is open or a phone is pairing. The page script fetches them then and removes them again afterwards.
static std::string qr_html() {
  std::string p;
  const std::string payload = pairing_qr_payload();
  esp_qrcode_config_t qr = {};
  qr.display_func_with_cb = append_qr_svg;
  qr.max_qrcode_version = 10;
  qr.qrcode_ecc_level = ESP_QRCODE_ECC_MED;
  qr.user_data = &p;
  if (esp_qrcode_generate(&qr, payload.c_str()) != ESP_OK)
    p += "<p>QR code could not be drawn.</p>";
  p += form::code_text(pairing_manual_code(), payload);
  return p;
}

static std::string pairing_html(const MatterStatus &status) {
  if (!status.running)
    return "<p>Pair once the lighting ID and a fixture are saved and the bridge has restarted.</p>";
  // The page script fills the text, the progress line and the QR code; the countdown runs from data-left (seconds).
  return "<p>Thread network: " + text::html_escape(matter_bridge_thread_info()) + "</p><p>Paired with " +
         std::to_string(status.fabrics) + " hub(s). <span id=\"pairstate\" data-open=\"" + (status.active ? "1" : "0") +
         "\" data-left=\"" + std::to_string(status.window_left_s) +
         "\"></span></p><p id=\"pairmsg\"></p><div id=\"qrbox\"></div>";
}
#endif  // Matter firmware (QR code and pairing code)

#ifdef ODELIC_ZIGBEE
// There is no code to show: the device joins a network that a coordinator has opened. The page script fills the
// progress line and the countdown.
static std::string zigbee_pairing_html(const ZigbeeStatus &status) {
  if (!status.running)
    return "<p>Join a Zigbee network once the lighting ID and a fixture are saved and the bridge has restarted.</p>";
  return "<p>Zigbee network: " + text::html_escape(zigbee_bridge_network_info()) + "</p><p>" +
         (status.joined ? "On a Zigbee network." : "Not on a Zigbee network.") +
         " <span id=\"pairstate\" data-open=\"" + (status.active ? "1" : "0") + "\" data-left=\"" +
         std::to_string(status.window_left_s) + "\"></span></p><p id=\"pairmsg\"></p>";
}
#endif

// Every reply closes its connection. A kept-alive socket holds TCP buffers that this device cannot spare: with a
// browser's idle connections open, free memory fell from 20 KB to under 3 KB, and Matter then ran out of buffers.
static esp_err_t finish(httpd_req_t *req, esp_err_t result) {
  httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
  return result;
}

static esp_err_t send_text(httpd_req_t *req, const char *status, const char *message) {
  httpd_resp_set_hdr(req, "Connection", "close");
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "text/plain");
  return finish(req, httpd_resp_sendstr(req, message));
}

// Normal operation (as opposed to setup mode) once the bridge has started.
static bool bridge_running() {
#if defined(ODELIC_MQTT)
  return mqtt_bridge_running();
#elif defined(ODELIC_ZIGBEE)
  return zigbee_bridge_running();
#else
  return matter_bridge_status().running;
#endif
}

static esp_err_t send_page(httpd_req_t *req, const char *status, const std::string &message) {
  const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT);
  ESP_LOGI("web", "page request: free heap %u, largest block %u", static_cast<unsigned>(esp_get_free_heap_size()),
           static_cast<unsigned>(largest));
  // Building the page with too little memory aborts the whole device; refuse instead.
  if (largest < MIN_PAGE_BLOCK_BYTES)
    return send_text(req, "503 Service Unavailable", "Low memory, try again in a moment");
#ifdef ODELIC_MQTT
  // The MQTT firmware has no pairing; the MQTT section replaces it. The client key is never sent to the page.
  const MqttConfig mqtt = config_load_mqtt();
  form::PageState state{mqtt_bridge_running(), config_load_ca(), message, ""};
  state.mqtt = &mqtt;
  state.mqtt_ca = config_load_mqtt_pem(MqttPem::CA);
  state.mqtt_cert = config_load_mqtt_pem(MqttPem::CLIENT_CERT);
  state.mqtt_key_saved = !config_load_mqtt_pem(MqttPem::CLIENT_KEY).empty();
  state.mqtt_status = mqtt_bridge_status();
#elif defined(ODELIC_ZIGBEE)
  const ZigbeeStatus zigbee = zigbee_bridge_status();
  form::PageState state{zigbee.running, config_load_ca(), message, zigbee_pairing_html(zigbee)};
  state.zigbee = true;
#else
  const MatterStatus matter = matter_bridge_status();
  form::PageState state{matter.running, config_load_ca(), message, pairing_html(matter)};
#endif
  state.version = esp_app_get_description()->version;
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "Connection", "close");
  // Chunked: the whole page does not fit in one free heap block next to Matter (see form::page_to).
  esp_err_t err = ESP_OK;
  form::page_to(g_config, state, [&](std::string_view piece) {
    if (err == ESP_OK && !piece.empty())
      err = httpd_resp_send_chunk(req, piece.data(), piece.size());
  });
  if (err != ESP_OK)
    return finish(req, err);
  return finish(req, httpd_resp_send_chunk(req, nullptr, 0));
}

static esp_err_t get_handler(httpd_req_t *req) {
  s_last_activity = esp_timer_get_time();
  return send_page(req, "200 OK", "");
}

static std::string header(httpd_req_t *req, const char *name) {
  char value[96];
  const esp_err_t err = httpd_req_get_hdr_value_str(req, name, value, sizeof(value));
  if (err == ESP_ERR_NOT_FOUND)
    return "";
  return err == ESP_OK ? value : "?";  // too long to be ours: never matches
}

// Reads a URL-encoded body posted by this page. On false a reply has already been sent.
static bool read_form(httpd_req_t *req, form::Fields &fields) {
  if (!text::same_site(header(req, "Host"), header(req, "Origin"))) {
    send_text(req, "403 Forbidden", "Open the page by the device's own address");
    return false;
  }
  s_last_activity = esp_timer_get_time();
  if (req->content_len == 0 || req->content_len > MAX_BODY) {
    send_text(req, "400 Bad Request", "Invalid form size");
    return false;
  }
  std::string body(req->content_len, '\0');
  size_t got = 0;
  while (got < body.size()) {
    const int n = httpd_req_recv(req, &body[got], body.size() - got);
    if (n <= 0)
      return false;
    got += n;
  }
  fields = text::parse_form(body);
  return true;
}

static esp_err_t save_handler(httpd_req_t *req) {
  form::Fields fields;
  if (!read_form(req, fields))
    return ESP_OK;
  const form::Result result = form::apply(fields, g_config);
  if (!result.error.empty())
    return send_page(req, "400 Bad Request", result.error);
  // g_config stays untouched: the running tasks read it, and the restart loads the new copy.
  esp_err_t err = config_save_ca(result.ca);
#ifdef ODELIC_MQTT
  // The MQTT settings are validated and stored on their own keys, so the Matter firmware never touches them.
  const bool key_saved = !config_load_mqtt_pem(MqttPem::CLIENT_KEY).empty();
  const form::MqttResult mqtt = form::apply_mqtt(fields, config_load_mqtt(), key_saved);
  if (!mqtt.error.empty())
    return send_page(req, "400 Bad Request", mqtt.error);
  if (err == ESP_OK)
    err = config_save_mqtt(mqtt.config);
  if (err == ESP_OK)
    err = config_save_mqtt_pem(MqttPem::CA, mqtt.ca);
  if (err == ESP_OK)
    err = config_save_mqtt_pem(MqttPem::CLIENT_CERT, mqtt.cert);
  if (err == ESP_OK && !mqtt.keep_key)
    err = config_save_mqtt_pem(MqttPem::CLIENT_KEY, mqtt.key);
#endif
  if (err == ESP_OK)
    err = config_save(result.config);
  if (err != ESP_OK)
    return send_page(req, "500 Internal Server Error", "Could not write to flash");
  const esp_err_t sent = send_text(req, "200 OK", "Saved. Restarting.");
  schedule_restart();
  return sent;
}

#ifndef ODELIC_MQTT
// What the pairing section shows, from whichever firmware this is.
struct PairingView {
  bool active;
  unsigned left_s;
  const char *message;
};

static PairingView pairing_view() {
#ifdef ODELIC_ZIGBEE
  const ZigbeeStatus zigbee = zigbee_bridge_status();
  return {zigbee.active, zigbee.window_left_s, zigbee.message};
#else
  const MatterStatus matter = matter_bridge_status();
  return {matter.active, matter.window_left_s, matter.message};
#endif
}

// Pairing state for the page script: the whole answer is a few dozen bytes, so polling it is cheap.
static std::string pairing_json() {
  const PairingView view = pairing_view();
  return std::string("{\"open\":") + (view.active ? "true" : "false") + ",\"left\":" + std::to_string(view.left_s) +
         ",\"msg\":" + text::json_string(view.message ? view.message : "") + "}";  // json_string adds the quotes
}

static esp_err_t send_json(httpd_req_t *req, const std::string &json) {
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "Connection", "close");
  return finish(req, httpd_resp_send(req, json.c_str(), json.size()));
}

static esp_err_t status_handler(httpd_req_t *req) {
  s_last_activity = esp_timer_get_time();
  return send_json(req, pairing_json());
}

#ifndef ODELIC_ZIGBEE  // the Zigbee firmware has no code or QR to hand out
static esp_err_t qr_handler(httpd_req_t *req) {
  s_last_activity = esp_timer_get_time();
  if (!matter_bridge_status().active)
    return send_text(req, "403 Forbidden", "Pairing is off");
  if (heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT) < MIN_PAGE_BLOCK_BYTES)
    return send_text(req, "503 Service Unavailable", "Low memory, try again in a moment");
  const std::string html = qr_html();
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "Connection", "close");
  return finish(req, httpd_resp_send(req, html.c_str(), html.size()));
}
#endif

static esp_err_t pair_handler(httpd_req_t *req) {
  form::Fields fields;
  if (!read_form(req, fields))
    return ESP_OK;
  // JSON for the page script, which updates in place instead of reloading the page. action=close stops pairing.
  if (fields["action"] == "reset") {
#ifdef ODELIC_ZIGBEE
    // Same as seven BOOT clicks (app_main.cpp start_over): the Zigbee network is forgotten, then a restart.
    const esp_err_t sent = send_json(req, "{\"msg\":\"Starting over\"}");
    zigbee_bridge_factory_reset();  // restarts by itself, after the answer is sent
#else
    // Same as seven BOOT clicks (app_main.cpp start_over): new pairing code, every hub forgotten, restart. For hubs
    // that left a stale pairing behind, which makes the next pairing with the same hub fail (fabric conflict).
    pairing_regenerate();
    const esp_err_t sent = send_json(req, "{\"msg\":\"Starting over\"}");
    matter_bridge_factory_reset();  // restarts by itself, after the answer is sent
#endif
    return sent;
  }
  const bool close = fields["action"] == "close";
#ifdef ODELIC_ZIGBEE
  const bool changed = close ? zigbee_bridge_close_pairing_window() : zigbee_bridge_open_pairing_window();
#else
  const bool changed = close ? matter_bridge_close_pairing_window() : matter_bridge_open_pairing_window();
#endif
  if (!changed)
    return send_text(req, "500 Internal Server Error", "The device could not change the pairing window");
  return send_json(req, pairing_json());
}

#endif  // !ODELIC_MQTT

#ifdef ODELIC_MQTT
// "Test connection": validates and tries the settings as typed on the page, without saving anything. It blocks the web
// server for up to about 12 seconds, which is acceptable for a button the user just pressed.
static esp_err_t mqtt_test_handler(httpd_req_t *req) {
  form::Fields fields;
  if (!read_form(req, fields))
    return ESP_OK;
  const bool key_saved = !config_load_mqtt_pem(MqttPem::CLIENT_KEY).empty();
  const form::MqttResult mqtt = form::apply_mqtt(fields, config_load_mqtt(), key_saved);
  if (!mqtt.error.empty())
    return send_text(req, "200 OK", ("FAILED: " + mqtt.error).c_str());
  const std::string key = mqtt.keep_key ? config_load_mqtt_pem(MqttPem::CLIENT_KEY) : mqtt.key;
  return send_text(req, "200 OK", mqtt_bridge_test(mqtt.config, mqtt.ca, mqtt.cert, key).c_str());
}
#endif

static esp_err_t scan_handler(httpd_req_t *req) {
  form::Fields fields;
  if (!read_form(req, fields))
    return ESP_OK;
  if (bridge_running())
    return send_text(req, "409 Conflict", "Scanning needs setup mode");
  if (fields["start"] == "1" && !ble_scan_start())
    return send_text(req, "500 Internal Server Error", "Bluetooth scan could not start");
  const std::string json = ble_scan_json();
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "Connection", "close");
  return finish(req, httpd_resp_send(req, json.c_str(), json.size()));
}

static esp_err_t setup_mode_handler(httpd_req_t *req) {
  form::Fields fields;
  if (!read_form(req, fields))
    return ESP_OK;
  config_request_setup(SetupRequest::NETWORK);
  const esp_err_t sent = send_text(req, "200 OK", "Restarting in setup mode. Reload this address shortly.");
  schedule_restart();
  return sent;
}

static void route(httpd_handle_t server, const char *uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t *)) {
  httpd_uri_t entry = {};
  entry.uri = uri;
  entry.method = method;
  entry.handler = handler;
  ESP_ERROR_CHECK(httpd_register_uri_handler(server, &entry));
}

void web_ui_start() {
  httpd_handle_t server = nullptr;
  httpd_config_t http = HTTPD_DEFAULT_CONFIG();
  // The page is sent in chunks and the big strings live on the heap, so a small task stack is enough. Chosen policy to
  // keep RAM for Matter; raise it if the log ever reports a stack overflow in the httpd task.
  http.stack_size = 6144;
  http.max_open_sockets = 2;  // one browser page at a time; a third socket mostly held RAM
  http.lru_purge_enable = true;
  // The default 5 s is too short: Wi-Fi shares the radio with Bluetooth and Thread, so TCP retransmits can stall a
  // browser's transfer for longer, which cut the page off mid-send (send error 11, EAGAIN).
  http.send_wait_timeout = HTTP_IO_TIMEOUT_S;
  http.recv_wait_timeout = HTTP_IO_TIMEOUT_S;
  ESP_ERROR_CHECK(httpd_start(&server, &http));
  route(server, "/", HTTP_GET, get_handler);
  route(server, "/save", HTTP_POST, save_handler);
#ifndef ODELIC_MQTT
  route(server, "/pair", HTTP_POST, pair_handler);
  route(server, "/status", HTTP_GET, status_handler);
#ifndef ODELIC_ZIGBEE
  route(server, "/qr", HTTP_GET, qr_handler);
#endif
#endif
#ifdef ODELIC_MQTT
  route(server, "/mqtt-test", HTTP_POST, mqtt_test_handler);
#endif
  route(server, "/scan", HTTP_POST, scan_handler);
  route(server, "/setup-mode", HTTP_POST, setup_mode_handler);
  s_last_activity = esp_timer_get_time();
}

int64_t web_ui_idle_us() { return esp_timer_get_time() - s_last_activity; }
