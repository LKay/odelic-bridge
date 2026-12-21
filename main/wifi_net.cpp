#include "wifi_net.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <dhcpserver/dhcpserver.h>
#include <esp_eap_client.h>
#include <esp_event.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/task.h>
#include "config.h"
#include "web_ui.h"

static const char *TAG = "wifi";
static constexpr int64_t SETUP_IDLE_TIMEOUT_US = 10LL * 60 * 1000000;
static constexpr uint32_t JOIN_TIMEOUT_MS = 20000;
// Pause between attempts: continuous scanning would take radio time from Thread and BLE.
static constexpr uint64_t RETRY_DELAY_US = 10000000;
static constexpr uint64_t HEAP_LOG_PERIOD_US = 60000000;
static constexpr EventBits_t GOT_IP = 1;
// Hotspot addressing (/24). The device serves the page and DHCP at HOTSPOT_IP; HOTSPOT_GATEWAY is only
// the router address handed to clients. The lease range must exclude both.
#define HOTSPOT_IP "192.168.1.100"
#define HOTSPOT_GATEWAY "192.168.1.1"
#define HOTSPOT_NETMASK "255.255.255.0"
#define HOTSPOT_LEASE_FIRST "192.168.1.101"
#define HOTSPOT_LEASE_LAST "192.168.1.110"

static EventGroupHandle_t s_events;
static esp_timer_handle_t s_retry_timer;
static volatile bool s_reconnect;

// When the saved network is not found, log what the radio does see: strongest networks with channel and signal. It
// separates "nothing is heard" (antenna or radio) from "everything but this network is heard" (name, band, hiding).
static constexpr uint16_t SCAN_LOG_MAX = 10;
static constexpr int64_t SCAN_LOG_GAP_US = 60LL * 1000000;
static int64_t s_last_scan_us = -SCAN_LOG_GAP_US;

static void log_scan_results() {
  uint16_t count = SCAN_LOG_MAX;
  auto *records = static_cast<wifi_ap_record_t *>(calloc(SCAN_LOG_MAX, sizeof(wifi_ap_record_t)));
  uint16_t total = 0;
  esp_wifi_scan_get_ap_num(&total);
  if (records && esp_wifi_scan_get_ap_records(&count, records) == ESP_OK) {
    ESP_LOGW(TAG, "scan: %u network(s) heard, strongest first", static_cast<unsigned>(total));
    for (uint16_t i = 0; i < count; i++)
      ESP_LOGW(TAG, "scan:   \"%.32s\" channel %u, %d dBm", reinterpret_cast<const char *>(records[i].ssid),
               records[i].primary, records[i].rssi);
  } else {
    esp_wifi_clear_ap_list();
  }
  free(records);
}

static void wifi_event(void *, esp_event_base_t base, int32_t id, void *data) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
    log_scan_results();
    return;
  }
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    // The reason says why joining failed: 201 = the network was not found (out of range or wrong name), 202/15/204 =
    // authentication or password, 2/205 = the access point refused or dropped the device.
    const auto *event = static_cast<wifi_event_sta_disconnected_t *>(data);
    ESP_LOGW(TAG, "not connected to \"%.32s\": reason %d%s", reinterpret_cast<const char *>(event->ssid), event->reason,
             s_reconnect ? ", retrying" : "");
    if (event->reason == WIFI_REASON_NO_AP_FOUND && esp_timer_get_time() - s_last_scan_us >= SCAN_LOG_GAP_US) {
      s_last_scan_us = esp_timer_get_time();
      wifi_scan_config_t scan = {};  // all channels; the result arrives as WIFI_EVENT_SCAN_DONE (no blocking here)
      esp_wifi_scan_start(&scan, false);
    }
  }
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED && s_reconnect) {
    esp_timer_stop(s_retry_timer);  // fails harmlessly when it is not running
    esp_timer_start_once(s_retry_timer, RETRY_DELAY_US);
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    auto *event = static_cast<ip_event_got_ip_t *>(data);
    ESP_LOGW(TAG, "web page: http://" IPSTR "/", IP2STR(&event->ip_info.ip));
    xEventGroupSetBits(s_events, GOT_IP);
  }
}

// Shared initialisation. Matter may already have created the TCP/IP stack and event loop.
static void init_driver() {
  s_events = xEventGroupCreate();
  ESP_ERROR_CHECK(esp_netif_init());
  const esp_err_t loop = esp_event_loop_create_default();
  if (loop != ESP_ERR_INVALID_STATE)
    ESP_ERROR_CHECK(loop);
  esp_timer_create_args_t args = {};
  args.callback = [](void *) {
    if (s_reconnect)
      esp_wifi_connect();
  };
  args.name = "wifi_retry";
  ESP_ERROR_CHECK(esp_timer_create(&args, &s_retry_timer));
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init));
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, nullptr));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, nullptr));
}

static void device_name(char *out, size_t size, const char *prefix) {
  uint8_t mac[6];
  ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
  snprintf(out, size, "%s-%02X%02X", prefix, mac[4], mac[5]);
}

static const unsigned char *bytes(const char *s) { return reinterpret_cast<const unsigned char *>(s); }

static void set_enterprise_credentials() {
  const char *identity = g_config.wifi_identity[0] ? g_config.wifi_identity : g_config.wifi_user;
  ESP_ERROR_CHECK(esp_eap_client_set_identity(bytes(identity), strlen(identity)));
  ESP_ERROR_CHECK(esp_eap_client_set_username(bytes(g_config.wifi_user), strlen(g_config.wifi_user)));
  ESP_ERROR_CHECK(esp_eap_client_set_password(bytes(g_config.wifi_pass), strlen(g_config.wifi_pass)));
  if (g_config.wifi_security == WifiSecurity::ENTERPRISE_TTLS) {
    ESP_ERROR_CHECK(esp_eap_client_set_eap_methods(ESP_EAP_TYPE_TTLS));
    ESP_ERROR_CHECK(esp_eap_client_set_ttls_phase2_method(ESP_EAP_TTLS_PHASE2_MSCHAPV2));
  } else {
    ESP_ERROR_CHECK(esp_eap_client_set_eap_methods(ESP_EAP_TYPE_PEAP));
  }
  static std::string ca;  // the supplicant keeps the pointer
  ca = config_load_ca();
  if (ca.empty())
    ESP_LOGW(TAG, "no CA certificate: the authentication server is not verified");
  else
    ESP_ERROR_CHECK(esp_eap_client_set_ca_cert(bytes(ca.c_str()), ca.size() + 1));
  ESP_ERROR_CHECK(esp_wifi_sta_enterprise_enable());
}

// Power saving stays at the default (modem sleep), which sharing the radio with BLE requires.
static void start_station() {
  esp_netif_t *netif = esp_netif_create_default_wifi_sta();
  char hostname[32];
  device_name(hostname, sizeof(hostname), "odelic");
  ESP_ERROR_CHECK(esp_netif_set_hostname(netif, hostname));
  wifi_config_t cfg = {};
  memcpy(cfg.sta.ssid, g_config.wifi_ssid, strnlen(g_config.wifi_ssid, 32));
  if (g_config.wifi_security == WifiSecurity::PERSONAL) {
    memcpy(cfg.sta.password, g_config.wifi_pass, strnlen(g_config.wifi_pass, 64));
    cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;  // refuse weaker look-alike networks
  }
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
  if (is_enterprise(g_config.wifi_security))
    set_enterprise_credentials();
  ESP_ERROR_CHECK(esp_wifi_start());
  s_reconnect = true;
  ESP_ERROR_CHECK(esp_wifi_connect());
}

static void set_hotspot_addresses(esp_netif_t *netif) {
  const esp_err_t stopped = esp_netif_dhcps_stop(netif);
  if (stopped != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED)
    ESP_ERROR_CHECK(stopped);
  esp_netif_ip_info_t info = {};
  ESP_ERROR_CHECK(esp_netif_str_to_ip4(HOTSPOT_IP, &info.ip));
  ESP_ERROR_CHECK(esp_netif_str_to_ip4(HOTSPOT_GATEWAY, &info.gw));
  ESP_ERROR_CHECK(esp_netif_str_to_ip4(HOTSPOT_NETMASK, &info.netmask));
  ESP_ERROR_CHECK(esp_netif_set_ip_info(netif, &info));
  dhcps_lease_t lease = {};
  lease.enable = true;
  esp_ip4_addr_t first = {}, last = {};
  ESP_ERROR_CHECK(esp_netif_str_to_ip4(HOTSPOT_LEASE_FIRST, &first));
  ESP_ERROR_CHECK(esp_netif_str_to_ip4(HOTSPOT_LEASE_LAST, &last));
  lease.start_ip.addr = first.addr;
  lease.end_ip.addr = last.addr;
  ESP_ERROR_CHECK(
      esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET, ESP_NETIF_REQUESTED_IP_ADDRESS, &lease, sizeof(lease)));
  ESP_ERROR_CHECK(esp_netif_dhcps_start(netif));
}

static void start_hotspot() {
  set_hotspot_addresses(esp_netif_create_default_wifi_ap());
  wifi_config_t cfg = {};
  device_name(reinterpret_cast<char *>(cfg.ap.ssid), sizeof(cfg.ap.ssid), "odelic-setup");
  cfg.ap.ssid_len = strlen(reinterpret_cast<char *>(cfg.ap.ssid));
  static_assert(sizeof(CONFIG_ODELIC_HOTSPOT_PASSWORD) > 8 && sizeof(CONFIG_ODELIC_HOTSPOT_PASSWORD) <= 64,
                "WPA2 needs a hotspot password of 8-63 characters");
  memcpy(cfg.ap.password, CONFIG_ODELIC_HOTSPOT_PASSWORD, sizeof(CONFIG_ODELIC_HOTSPOT_PASSWORD) - 1);
  cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
  cfg.ap.max_connection = 2;
  cfg.ap.channel = 1;
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &cfg));
  ESP_ERROR_CHECK(esp_wifi_start());
  ESP_LOGW(TAG, "join Wi-Fi \"%s\" and open http://" HOTSPOT_IP "/", cfg.ap.ssid);
}

void wifi_setup_run(bool force_hotspot) {
  init_driver();
  ESP_LOGW(TAG, "SETUP MODE");
  bool joined = false;
  if (!force_hotspot && g_config.wifi_ssid[0]) {
    start_station();
    joined = xEventGroupWaitBits(s_events, GOT_IP, pdFALSE, pdFALSE, pdMS_TO_TICKS(JOIN_TIMEOUT_MS)) & GOT_IP;
    if (!joined) {
      s_reconnect = false;
      esp_timer_stop(s_retry_timer);
      ESP_ERROR_CHECK(esp_wifi_stop());
    }
  }
  if (!joined)
    start_hotspot();
  web_ui_start();
  while (true) {
    vTaskDelay(pdMS_TO_TICKS(500));
    // With a complete configuration, an unused setup session falls back to normal operation.
    if (config_complete() && web_ui_idle_us() > SETUP_IDLE_TIMEOUT_US)
      esp_restart();
  }
}

void wifi_runtime_start() {
  if (!g_config.wifi_ssid[0]) {
    ESP_LOGI(TAG, "no network saved: web page disabled");
    return;
  }
  init_driver();
  start_station();
  web_ui_start();
  // Matter, Thread, BLE and Wi-Fi together are tight on RAM: keep the headroom visible.
  static esp_timer_handle_t heap_timer;
  esp_timer_create_args_t args = {};
  args.callback = [](void *) {
    ESP_LOGI(TAG, "free heap %u, lowest %u", static_cast<unsigned>(esp_get_free_heap_size()),
             static_cast<unsigned>(esp_get_minimum_free_heap_size()));
  };
  args.name = "heap";
  ESP_ERROR_CHECK(esp_timer_create(&args, &heap_timer));
  ESP_ERROR_CHECK(esp_timer_start_periodic(heap_timer, HEAP_LOG_PERIOD_US));
}
