// Zigbee firmware front end: the fixtures as one Zigbee Home Automation colour temperature light, on a Zigbee router.
// The BLE side is the odelic_ble.cpp the other firmwares use; the mapping between Zigbee values and fixture steps is
// in zigbee_payload.h (host-tested). Written against esp-zigbee-lib 2.x (the "ezb_" core API and the "esp_zigbee_"
// SDK API), following Espressif's color_dimmable_light example; not yet compiled with ESP-IDF or tried on hardware.
#include "zigbee_bridge.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <esp_log.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_zigbee.h>
#include <ezbee/zha.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>
#include "ble_scan.h"
#include "config.h"
#include "group.h"
#include "led.h"
#include "odelic_ble.h"
#include "protocol.h"
#include "zigbee_payload.h"

static const char *TAG = "zigbee";

// The one endpoint: the light for the whole group. Fixtures are not exposed one by one, as in the other firmwares.
static constexpr uint8_t LIGHT_ENDPOINT = 1;
// Same as the Matter firmware: enough time to put a coordinator into permit-join mode and for the scan to find it.
// Chosen policy.
static constexpr uint32_t PAIRING_WINDOW_S = 600;
// A steering scan that finds no open network ends on its own; it is simply started again (Espressif's examples do the
// same). Chosen policy: one second between scans.
static constexpr uint32_t STEERING_RETRY_MS = 1000;
static constexpr uint32_t INIT_RETRY_MS = 1000;  // Espressif's examples retry a failed start-up after one second
// A router keeps its children (other Zigbee devices that attach to it). Same value as Espressif's examples.
static constexpr uint8_t MAX_CHILDREN = 10;
// The Zigbee main loop runs in this task and the stack calls our signal handler from it. Chosen policy: a little above
// the 4096 bytes of Espressif's examples, because the handler formats text.
static constexpr uint32_t ZIGBEE_TASK_STACK_BYTES = 5120;
static constexpr UBaseType_t ZIGBEE_TASK_PRIORITY = 5;  // the priority of Espressif's examples
// How long other tasks wait for the Zigbee stack's lock. The BLE worker must never wait long: a missed update is
// found again at the next read, because only differences are written.
static constexpr uint32_t LOCK_TIMEOUT_MS = 100;
static constexpr uint64_t RESET_DELAY_US = 1500000;  // lets the web page receive its reply before the reset
// The stack keeps the joined network in this NVS partition (see config/partitions.zigbee.csv). Erasing it makes the
// device factory new.
static constexpr const char *STORAGE_PARTITION = "zb_storage";

// The coordinator (ZHA, Zigbee2MQTT) is always network address 0x0000 and, in both, serves endpoint 1.
static constexpr uint16_t COORDINATOR_SHORT_ADDRESS = 0x0000;
static constexpr uint8_t COORDINATOR_ENDPOINT = 1;

static constexpr char DEVICE_NAME[] = "Zigbee Bridge";
static constexpr char VENDOR_NAME[] = "ODELIC";

static std::atomic<bool> s_running{false};      // the Zigbee task was started
static std::atomic<bool> s_stack_ready{false};  // the stack finished its start-up: Zigbee calls are allowed
static std::atomic<bool> s_accept{false};       // commands from the coordinator are applied
static std::atomic<bool> s_joined{false};
static std::atomic<int64_t> s_window_end_us{0};  // end of the search for a network; 0 = not searching
// Set while our own state updates are written into the attributes, so they are not sent back to the fixtures.
static std::atomic<bool> s_mirroring{false};
static std::atomic<const char *> s_message{"Pairing is off."};

static odelic::GroupTracker<MAX_FIXTURES> s_group;

// ZCL character strings for the Basic cluster: a length byte, then the text.
static char s_manufacturer[1 + zigbee_payload::ZCL_STRING_MAX_CHARS];
static char s_model[1 + zigbee_payload::ZCL_STRING_MAX_CHARS];

static esp_timer_handle_t s_retry_timer;  // starts the next commissioning step in the Zigbee stack's lock
static esp_timer_handle_t s_reset_timer;  // resets the device after the web page has its reply
static std::atomic<uint8_t> s_retry_mode{0};

static void progress(const char *message) {
  s_message = message;
  ESP_LOGI(TAG, "pairing: %s (free heap %u, lowest %u)", message, static_cast<unsigned>(esp_get_free_heap_size()),
           static_cast<unsigned>(esp_get_minimum_free_heap_size()));
}

static bool window_open() {
  const int64_t end = s_window_end_us;
  return end != 0 && esp_timer_get_time() < end;
}

static void begin_window() {
  s_window_end_us = esp_timer_get_time() + static_cast<int64_t>(PAIRING_WINDOW_S) * 1000000;
  led_blink_setup();  // slow blink while a network is being looked for, as during Matter pairing
}

static void end_window(const char *message) {
  s_window_end_us = 0;
  led_blink_off();
  progress(message);
}

// ---- Commands from the coordinator to the fixtures ----

// A command on the light goes to every configured fixture, as with the proxy light of the Matter firmware. The BLE
// layer merges the field with each fixture's confirmed state, so a brightness change keeps the actual colour and a
// colour change keeps the actual brightness.
static void command_all(odelic::Field field, uint8_t value) {
  for (size_t slot = 0; slot < MAX_FIXTURES; slot++)
    if (g_config.fixtures[slot].used)
      odelic::ble_command(slot, field, value);
}

// Runs in the Zigbee task after the stack has applied a command to an attribute.
static void on_attribute(const ezb_zcl_set_attr_value_message_t *message) {
  if (!message || message->info.status != EZB_ZCL_STATUS_SUCCESS)
    return;
  if (message->info.dst_ep != LIGHT_ENDPOINT || !s_accept || s_mirroring)
    return;
  const ezb_zcl_attribute_t &attribute = message->in.attribute;
  if (!attribute.data.value)
    return;
  switch (message->info.cluster_id) {
    case EZB_ZCL_CLUSTER_ID_ON_OFF:
      if (attribute.id == EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID && attribute.data.type == EZB_ZCL_ATTR_TYPE_BOOL)
        command_all(odelic::Field::ON, *static_cast<const uint8_t *>(attribute.data.value) ? 1 : 0);
      break;
    case EZB_ZCL_CLUSTER_ID_LEVEL:
      if (attribute.id == EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID && attribute.data.type == EZB_ZCL_ATTR_TYPE_UINT8) {
        const uint8_t step = zigbee_payload::level_to_step(*static_cast<const uint8_t *>(attribute.data.value));
        if (step)
          command_all(odelic::Field::LEVEL, step);
      }
      break;
    case EZB_ZCL_CLUSTER_ID_COLOR_CONTROL:
      if (attribute.id == EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_MIREDS_ID &&
          attribute.data.type == EZB_ZCL_ATTR_TYPE_UINT16) {
        uint16_t mireds;
        memcpy(&mireds, attribute.data.value, sizeof(mireds));
        if (zigbee_payload::valid_mireds(mireds))
          command_all(odelic::Field::COLOR, odelic::protocol::mireds_to_step(mireds));
      }
      break;
    default:
      break;
  }
}

static void action_handler(ezb_zcl_core_action_callback_id_t callback_id, void *message) {
  if (callback_id == EZB_ZCL_CORE_SET_ATTR_VALUE_CB_ID)
    on_attribute(static_cast<const ezb_zcl_set_attr_value_message_t *>(message));
  else
    ESP_LOGD(TAG, "ignored action callback 0x%x", static_cast<unsigned>(callback_id));
}

// ---- Confirmed fixture state to the light's attributes ----
// Only an actual readback is mirrored: an acknowledgement of a command is not state (AGENTS.md).

// The attribute's current value, or false when the attribute does not exist or has another size. The caller holds the
// Zigbee lock.
template<typename T> static bool read_attribute(uint16_t cluster, uint16_t attribute, T &value) {
  const ezb_zcl_attr_desc_t desc =
      ezb_zcl_get_attr_desc(LIGHT_ENDPOINT, cluster, EZB_ZCL_CLUSTER_SERVER, attribute, EZB_ZCL_STD_MANUF_CODE);
  if (desc == EZB_INVALID_ZCL_ATTR_DESC || ezb_zcl_attr_desc_get_value_size(desc) != sizeof(T))
    return false;
  return ezb_zcl_attr_desc_get_value(desc, &value) == EZB_ERR_NONE;
}

// Stores the value and sends it to the coordinator. A change made with the Odelic remote or app must reach the
// coordinator: it does not poll, and the stack alone reports only attributes the coordinator configured reporting for.
// (A report to the bound destination, without an address, was rejected; the coordinator's address works.) The caller
// holds the Zigbee lock.
template<typename T> static void write_attribute(uint16_t cluster, uint16_t attribute, T value) {
  ezb_zcl_set_attr_value(LIGHT_ENDPOINT, cluster, EZB_ZCL_CLUSTER_SERVER, attribute, EZB_ZCL_STD_MANUF_CODE, &value,
                         false);
  ezb_zcl_report_attr_cmd_t report = {};
  report.cmd_ctrl.dst_addr.addr_mode = EZB_ADDR_MODE_SHORT;
  report.cmd_ctrl.dst_addr.u.short_addr = COORDINATOR_SHORT_ADDRESS;
  report.cmd_ctrl.dst_ep = COORDINATOR_ENDPOINT;
  report.cmd_ctrl.src_ep = LIGHT_ENDPOINT;
  report.cmd_ctrl.cluster_id = cluster;
  report.cmd_ctrl.manuf_code = EZB_ZCL_STD_MANUF_CODE;
  report.cmd_ctrl.fc.direction = 1;
  report.cmd_ctrl.fc.dis_default_rsp = 1;
  report.payload.attr_id = attribute;
  const ezb_err_t sent = ezb_zcl_report_attr_cmd_req(&report);
  if (sent != EZB_ERR_NONE)
    ESP_LOGW(TAG, "could not report attribute 0x%04x of cluster 0x%04x (0x%x)", static_cast<unsigned>(attribute),
             static_cast<unsigned>(cluster), static_cast<unsigned>(sent));
}

// BLE worker task. Same aggregation as the Matter and MQTT firmwares: one state for the whole group.
static void state_cb(size_t slot, bool reachable, const odelic::protocol::Status &actual) {
  const odelic::Group group = s_group.update(slot, reachable, actual, fixture_configured);
  if (!s_stack_ready || !group.reachable || !group.status.known)
    return;
  if (!esp_zigbee_lock_acquire(pdMS_TO_TICKS(LOCK_TIMEOUT_MS)))
    return;
  s_mirroring = true;
  uint8_t stored = 0;
  if (!read_attribute(EZB_ZCL_CLUSTER_ID_ON_OFF, EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID, stored) ||
      static_cast<bool>(stored) != group.status.on)
    write_attribute<uint8_t>(EZB_ZCL_CLUSTER_ID_ON_OFF, EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID, group.status.on);
  if (group.status.levels) {
    const uint8_t step = odelic::protocol::BRIGHTNESS_STEPS - group.status.dimming;
    // Only overwrite when the stored value maps to a different fixture step, so sliders do not jump.
    uint8_t level = 0;
    if (!read_attribute(EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID, level) ||
        zigbee_payload::level_to_step(level) != step)
      write_attribute<uint8_t>(EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID,
                               odelic::protocol::level_to_matter(step));
    uint16_t mireds = 0;
    if (!read_attribute(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_MIREDS_ID,
                        mireds) ||
        !zigbee_payload::valid_mireds(mireds) || odelic::protocol::mireds_to_step(mireds) != group.status.color)
      write_attribute<uint16_t>(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL,
                                EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_MIREDS_ID,
                                odelic::protocol::step_to_mireds(group.status.color));
  }
  s_mirroring = false;
  esp_zigbee_lock_release();
}

// ---- The light ----

static void register_light() {
  const bool strings_fit = zigbee_payload::zcl_string(VENDOR_NAME, s_manufacturer, sizeof(s_manufacturer)) &&
                           zigbee_payload::zcl_string(DEVICE_NAME, s_model, sizeof(s_model));
  ESP_ERROR_CHECK(strings_fit ? ESP_OK : ESP_FAIL);

  // The SDK's Home Automation "color dimmable light" (device ID 0x0102): on/off, level and colour control, plus the
  // mandatory Basic, Identify, Groups and Scenes clusters. Its colour capabilities are narrowed to colour temperature
  // below, so a coordinator offers a colour temperature control and no colour wheel.
  ezb_zha_color_dimmable_light_config_t light = EZB_ZHA_COLOR_DIMMABLE_LIGHT_CONFIG();
  light.basic_cfg.power_source = EZB_ZCL_BASIC_POWER_SOURCE_SINGLE_PHASE_MAINS;  // the bridge is on mains power
  light.level_cfg.current_level = zigbee_payload::LEVEL_INITIAL;
  light.color_cfg.color_mode = EZB_ZCL_COLOR_CONTROL_COLOR_MODE_COLOR_TEMPERATURE_MIREDS;
  light.color_cfg.enhanced_color_mode = EZB_ZCL_COLOR_CONTROL_ENHANCED_COLOR_MODE_COLOR_TEMPERATURE_MIREDS;
  light.color_cfg.color_capabilities = EZB_ZCL_COLOR_CONTROL_COLOR_CAPABILITIES_COLOR_TEMPERATURE_SUPPORTED;
  ezb_af_ep_desc_t endpoint = ezb_zha_create_color_dimmable_light(LIGHT_ENDPOINT, &light);

  const ezb_zcl_cluster_desc_t basic =
      ezb_af_endpoint_get_cluster_desc(endpoint, EZB_ZCL_CLUSTER_ID_BASIC, EZB_ZCL_CLUSTER_SERVER);
  ESP_ERROR_CHECK(ezb_zcl_basic_cluster_desc_add_attr(basic, EZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, s_manufacturer));
  ESP_ERROR_CHECK(ezb_zcl_basic_cluster_desc_add_attr(basic, EZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, s_model));

  // The colour temperature and its range, which are those of the fixtures.
  const zigbee_payload::MiredRange range = zigbee_payload::mired_range();
  const uint16_t mireds = (range.cool + range.warm) / 2, mireds_min = range.cool, mireds_max = range.warm;
  const ezb_zcl_cluster_desc_t color =
      ezb_af_endpoint_get_cluster_desc(endpoint, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_CLUSTER_SERVER);
  ESP_ERROR_CHECK(ezb_zcl_color_control_cluster_desc_add_attr(
      color, EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_MIREDS_ID, &mireds));
  ESP_ERROR_CHECK(ezb_zcl_color_control_cluster_desc_add_attr(
      color, EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMP_PHYSICAL_MIN_MIREDS_ID, &mireds_min));
  ESP_ERROR_CHECK(ezb_zcl_color_control_cluster_desc_add_attr(
      color, EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMP_PHYSICAL_MAX_MIREDS_ID, &mireds_max));

  ezb_af_device_desc_t device = ezb_af_create_device_desc();
  ESP_ERROR_CHECK(ezb_af_device_add_endpoint_desc(device, endpoint));
  ESP_ERROR_CHECK(ezb_af_device_desc_register(device));
  ezb_zcl_core_action_handler_register(action_handler);
}

// ---- Joining a network ----

// Network steering: scan the channels for a network that allows joining and join it. A scan that finds none ends with
// a failure signal, and then this starts it again while the window is open. The caller holds the Zigbee lock.
static void steering_attempt() {
  if (s_joined)
    return;
  if (!window_open()) {
    end_window("Pairing timed out. Press Start pairing to try again.");
    return;
  }
  ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_NETWORK_STEERING);
}

// Starts the next commissioning step after a delay. The step runs from a timer, outside the Zigbee task, so it takes
// the Zigbee lock first.
static void schedule_commissioning(uint8_t mode, uint32_t delay_ms) {
  s_retry_mode = mode;
  esp_timer_stop(s_retry_timer);  // fails harmlessly when it is not running
  esp_timer_start_once(s_retry_timer, static_cast<uint64_t>(delay_ms) * 1000);
}

static void retry_cb(void *) {
  if (!esp_zigbee_lock_acquire(portMAX_DELAY))
    return;
  const uint8_t mode = s_retry_mode;
  if (mode == EZB_BDB_MODE_NETWORK_STEERING)
    steering_attempt();
  else
    ezb_bdb_start_top_level_commissioning(mode);
  esp_zigbee_lock_release();
}

static void erase_stored_network() {
  const esp_partition_t *storage =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, STORAGE_PARTITION);
  if (!storage || esp_partition_erase_range(storage, 0, storage->size) != ESP_OK)
    ESP_LOGW(TAG, "could not erase the %s partition", STORAGE_PARTITION);
}

// Leaves the network, forgets it and restarts. Runs from a timer, some time after the request.
static void reset_cb(void *) {
  if (s_stack_ready)
    esp_zigbee_factory_reset();  // erases the stored network and restarts, so it does not return
  erase_stored_network();
  esp_restart();
}

static void schedule_reset() {
  esp_timer_stop(s_reset_timer);  // fails harmlessly when it is not running
  esp_timer_start_once(s_reset_timer, RESET_DELAY_US);
}

static void on_started(ezb_bdb_comm_status_t status) {
  if (status != EZB_BDB_STATUS_SUCCESS) {
    ESP_LOGW(TAG, "the Zigbee stack did not start (status 0x%02x), retrying", static_cast<unsigned>(status));
    progress("The Zigbee stack did not start, retrying.");
    schedule_commissioning(EZB_BDB_MODE_INITIALIZATION, INIT_RETRY_MS);
    return;
  }
  s_stack_ready = true;
  if (ezb_bdb_is_factory_new()) {
    // A device without a network does not search by itself: joining is started with the page's Start pairing button
    // or a 3-8 s BOOT hold. A request made before the stack was up has opened the window already; honour it now.
    s_joined = false;
    if (window_open()) {
      progress("Looking for a Zigbee network that allows joining. Put your coordinator in permit-join mode.");
      ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_NETWORK_STEERING);
    } else {
      progress("Not on a Zigbee network. Press Start pairing, or hold BOOT for 3-8 seconds, to look for one.");
    }
  } else {
    // The stack rejoined the network that is stored in the Zigbee partition. A search that was started before the
    // stack was up (a button press) is over, and so is its LED blink.
    s_joined = true;
    end_window("On a Zigbee network.");
  }
}

static void on_steering(ezb_bdb_comm_status_t status) {
  if (status == EZB_BDB_STATUS_SUCCESS) {
    s_joined = true;
    end_window("Joined a Zigbee network.");
    return;
  }
  if (window_open()) {
    progress("No Zigbee network that allows joining yet; still looking. Put your coordinator in permit-join mode.");
    schedule_commissioning(EZB_BDB_MODE_NETWORK_STEERING, STEERING_RETRY_MS);
  } else {
    end_window("Pairing timed out. Press Start pairing to try again.");
  }
}

// Called by the Zigbee stack, in its task, for every stack event.
static bool signal_handler(const ezb_app_signal_t *signal) {
  const ezb_app_signal_type_t type = ezb_app_signal_get_type(signal);
  const void *params = ezb_app_signal_get_params(signal);
  switch (type) {
    case EZB_ZDO_SIGNAL_SKIP_STARTUP:
      ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_INITIALIZATION);
      break;
    case EZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case EZB_BDB_SIGNAL_DEVICE_REBOOT:
      if (params)
        on_started(*static_cast<const ezb_bdb_comm_status_t *>(params));
      break;
    case EZB_BDB_SIGNAL_STEERING:
      if (params)
        on_steering(*static_cast<const ezb_bdb_comm_status_t *>(params));
      break;
    case EZB_ZDO_SIGNAL_LEAVE: {
      // The coordinator removed this device without asking it to rejoin. Forget the network and start again as a new
      // device.
      const auto *leave = static_cast<const ezb_zdo_signal_leave_params_t *>(params);
      if (leave && leave->leave_type == EZB_ZDO_LEAVE_TYPE_RESET) {
        s_joined = false;
        progress("Removed from the Zigbee network. Restarting to look for one again.");
        schedule_reset();
      }
      break;
    }
    default:
      ESP_LOGD(TAG, "signal 0x%x", static_cast<unsigned>(type));
      break;
  }
  return true;
}

static void zigbee_task(void *) {
  esp_zigbee_config_t config = {};
  config.device_config.device_type = EZB_NWK_DEVICE_TYPE_ROUTER;
  config.device_config.install_code_policy = false;  // a plain network key exchange, as for most lights
  config.device_config.zczr_config.max_children = MAX_CHILDREN;
  config.platform_config.storage_partition_name = STORAGE_PARTITION;
  config.platform_config.radio_config.radio_mode = ESP_ZIGBEE_RADIO_MODE_NATIVE;  // the SoC's own 802.15.4 radio
  ESP_ERROR_CHECK(esp_zigbee_init(&config));
  ezb_aps_secur_enable_distributed_security(false);  // join centralized networks, the ones coordinators form
  ESP_ERROR_CHECK(ezb_bdb_set_primary_channel_set(zigbee_payload::CHANNEL_MASK_2G4_ALL));
  ESP_ERROR_CHECK(ezb_bdb_set_secondary_channel_set(0));
  ESP_ERROR_CHECK(ezb_app_signal_add_handler(signal_handler));
  register_light();
  ESP_ERROR_CHECK(esp_zigbee_start(false));
  s_accept = true;
  esp_zigbee_launch_mainloop();  // returns only when the stack is stopped
  esp_zigbee_deinit();
  vTaskDelete(nullptr);
}

// ---- Public interface ----

void zigbee_bridge_run() {
  // The stack keeps its network in an NVS partition of its own, which must be initialised before the stack starts.
  // The partition belongs to the Zigbee stack alone, and on a board that ran the Matter firmware it sits where that
  // firmware's fctry partition was, so whatever is there and cannot be used as NVS is erased: the device is then
  // factory new.
  esp_err_t err = nvs_flash_init_partition(STORAGE_PARTITION);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "the %s partition is not usable (%s), erasing it", STORAGE_PARTITION, esp_err_to_name(err));
    ESP_ERROR_CHECK(nvs_flash_erase_partition(STORAGE_PARTITION));
    err = nvs_flash_init_partition(STORAGE_PARTITION);
  }
  ESP_ERROR_CHECK(err);

  esp_timer_create_args_t retry = {};
  retry.callback = retry_cb;
  retry.name = "zb_retry";
  ESP_ERROR_CHECK(esp_timer_create(&retry, &s_retry_timer));
  esp_timer_create_args_t reset = {};
  reset.callback = reset_cb;
  reset.name = "zb_reset";
  ESP_ERROR_CHECK(esp_timer_create(&reset, &s_reset_timer));

  // Nothing else starts the Bluetooth host in this firmware (the Matter firmware gets it from Matter).
  if (!ble_host_start())
    ESP_LOGE(TAG, "the Bluetooth host did not start");
  odelic::ble_start(state_cb);
  odelic::ble_set_allowed(true);
  s_running = true;
  if (xTaskCreate(zigbee_task, "zigbee", ZIGBEE_TASK_STACK_BYTES, nullptr, ZIGBEE_TASK_PRIORITY, nullptr) != pdPASS) {
    s_running = false;
    ESP_LOGE(TAG, "the Zigbee task could not be created");
  }
}

bool zigbee_bridge_running() { return s_running; }

ZigbeeStatus zigbee_bridge_status() {
  ZigbeeStatus status{};
  if (!s_running)
    return status;
  status.running = true;
  status.joined = s_joined;
  status.active = !s_joined && window_open();
  const int64_t left_us = s_window_end_us - esp_timer_get_time();
  status.window_left_s = status.active && left_us > 0 ? static_cast<unsigned>(left_us / 1000000) : 0;
  status.message = s_message;
  return status;
}

std::string zigbee_bridge_network_info() {
  std::string info = "not on a Zigbee network yet";
  if (!s_running || !s_stack_ready || !s_joined || !esp_zigbee_lock_acquire(pdMS_TO_TICKS(LOCK_TIMEOUT_MS)))
    return info;
  char text[48];
  snprintf(text, sizeof(text), "PAN 0x%04X, channel %u", static_cast<unsigned>(ezb_nwk_get_panid()),
           static_cast<unsigned>(ezb_nwk_get_current_channel()));
  esp_zigbee_lock_release();
  return text;
}

bool zigbee_bridge_open_pairing_window() {
  if (!s_running)
    return false;
  if (s_joined) {
    progress("Already on a Zigbee network. To join another one, forget this one first (BOOT button, 7 quick clicks).");
    return true;
  }
  const bool searching = window_open();
  begin_window();  // a repeated press only extends the window
  if (searching)
    return true;
  progress("Looking for a Zigbee network that allows joining. Put your coordinator in permit-join mode.");
  // Before the stack has started, its start-up signal begins the search (see on_started).
  if (s_stack_ready && esp_zigbee_lock_acquire(pdMS_TO_TICKS(LOCK_TIMEOUT_MS))) {
    ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_NETWORK_STEERING);
    esp_zigbee_lock_release();
  }
  return true;
}

bool zigbee_bridge_close_pairing_window() {
  if (!s_running)
    return false;
  end_window("Pairing is off.");  // also stops the repeating scans: the window is over
  if (s_stack_ready && esp_zigbee_lock_acquire(pdMS_TO_TICKS(LOCK_TIMEOUT_MS))) {
    ezb_bdb_cancel_steering();  // stops a scan that is running; the error when none is running is harmless
    esp_zigbee_lock_release();
  }
  return true;
}

void zigbee_bridge_erase_network() { erase_stored_network(); }

void zigbee_bridge_factory_reset() {
  if (!s_reset_timer) {
    // Setup mode: the Zigbee stack was never started, so there is no network to leave. The stored one is erased and
    // the caller restarts.
    erase_stored_network();
    return;
  }
  schedule_reset();  // after the web page has its reply
}
