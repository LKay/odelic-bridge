#include "ble_scan.h"
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <host/ble_hs.h>
#include <nimble/nimble_port.h>
#include <nimble/nimble_port_freertos.h>
#include "text.h"

static const char *TAG = "scan";
static constexpr int32_t SCAN_MS = 8000;
static constexpr size_t MAX_RESULTS = 20;

struct Found {
  ble_addr_t addr;
  std::string name;
  int rssi;
};

static std::mutex s_mutex;
static std::vector<Found> s_found;
static std::atomic<bool> s_scanning{false};

static int gap_cb(ble_gap_event *event, void *) {
  if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
    s_scanning = false;
    return 0;
  }
  if (event->type != BLE_GAP_EVENT_DISC || !text::odelic_address(event->disc.addr.val))
    return 0;
  ble_hs_adv_fields fields = {};
  std::string name;
  if (ble_hs_adv_parse_fields(&fields, event->disc.data, event->disc.length_data) == 0 && fields.name != nullptr)
    name.assign(reinterpret_cast<const char *>(fields.name), fields.name_len);
  std::lock_guard<std::mutex> lock(s_mutex);
  for (auto &f : s_found) {
    if (!memcmp(f.addr.val, event->disc.addr.val, 6)) {
      f.rssi = event->disc.rssi;
      if (!name.empty())
        f.name = name;
      return 0;
    }
  }
  if (s_found.size() < MAX_RESULTS)
    s_found.push_back({event->disc.addr, name, event->disc.rssi});
  return 0;
}

static void host_task(void *) {
  nimble_port_run();
  nimble_port_freertos_deinit();
}

bool ble_host_start() {
  static bool started = false;
  if (!started) {
    if (nimble_port_init() != ESP_OK)
      return false;
    nimble_port_freertos_init(host_task);
    started = true;
  }
  for (int i = 0; i < 40 && !ble_hs_synced(); i++)
    vTaskDelay(pdMS_TO_TICKS(50));
  return ble_hs_synced();
}

bool ble_scan_start() {
  if (s_scanning)
    return true;
  uint8_t own_type;
  if (!ble_host_start() || ble_hs_id_infer_auto(0, &own_type) != 0)
    return false;
  {
    std::lock_guard<std::mutex> lock(s_mutex);
    s_found.clear();
  }
  ble_gap_disc_params params = {};  // active scan (passive = 0), so names in scan responses are seen
  s_scanning = true;
  const int rc = ble_gap_disc(own_type, SCAN_MS, &params, gap_cb, nullptr);
  if (rc != 0) {
    ESP_LOGW(TAG, "scan not started (%d)", rc);
    s_scanning = false;
  }
  return rc == 0;
}

std::string ble_scan_json() {
  std::string out = std::string("{\"scanning\":") + (s_scanning ? "true" : "false") + ",\"devices\":[";
  std::lock_guard<std::mutex> lock(s_mutex);
  for (size_t i = 0; i < s_found.size(); i++) {
    const Found &f = s_found[i];
    if (i)
      out += ',';
    out += "{\"mac\":" + text::json_string(text::format_mac(f.addr.val)) + ",\"name\":" + text::json_string(f.name) +
           ",\"rssi\":" + std::to_string(f.rssi) + ",\"type\":" + (f.addr.type == BLE_ADDR_RANDOM ? "1" : "0") + "}";
  }
  return out + "]}";
}
