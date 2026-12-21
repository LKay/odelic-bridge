#include <cstring>
#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>
#include "board.h"
#include "button.h"
#include "config.h"
#include "led.h"
#if defined(ODELIC_MQTT)
#include "mqtt_bridge.h"
#elif defined(ODELIC_ZIGBEE)
#include "zigbee_bridge.h"
#else
#include "matter_bridge.h"
#include "pairing.h"
#endif
#include "wifi_net.h"

static const char *TAG = "app";
static constexpr uint32_t BUTTON_POLL_MS = 50;
static constexpr unsigned FACTORY_RESET_BLINKS = 3;
static constexpr unsigned FACTORY_RESET_HALF_PERIOD_MS = 500;  // slow blinks, unlike the quick ones of start_over
static constexpr uint32_t START_OVER_WAIT_MS = 3000;  // time for the Matter or Zigbee reset to restart the device

// Seven quick clicks, the LED flashes seven times. Matter: a new QR code and pairing code, every hub forgotten, then a
// restart. Zigbee: the Zigbee network is forgotten, then a restart. MQTT: the broker address, credentials and
// certificates are cleared. Wi-Fi, the lighting ID and the fixtures are kept in every case.
static void start_over() {
  led_blink_times(button::CLICKS_TO_START_OVER);
#ifdef ODELIC_MQTT
  ESP_LOGW(TAG, "7 clicks: clearing the MQTT settings, restarting");
  config_save_mqtt(MqttConfig{});
  for (MqttPem pem : {MqttPem::CA, MqttPem::CLIENT_CERT, MqttPem::CLIENT_KEY})
    config_save_mqtt_pem(pem, "");
#elif defined(ODELIC_ZIGBEE)
  ESP_LOGW(TAG, "7 clicks: leaving the Zigbee network, restarting");
  zigbee_bridge_factory_reset();  // erases the stored network, with or without the stack running, and restarts
  vTaskDelay(pdMS_TO_TICKS(START_OVER_WAIT_MS));
#else
  ESP_LOGW(TAG, "7 clicks: new pairing code, forgetting all hubs, restarting");
  pairing_regenerate();  // its own NVS namespace, so the Matter factory reset below keeps it
  if (matter_bridge_running())
    matter_bridge_factory_reset();  // restarts by itself; the delay below only lets it finish
  vTaskDelay(pdMS_TO_TICKS(START_OVER_WAIT_MS));
#endif
  esp_restart();
}

// The firmware has a pairing function and it is running (not in setup mode).
static bool pairing_running() {
#if defined(ODELIC_MQTT)
  return false;
#elif defined(ODELIC_ZIGBEE)
  return zigbee_bridge_running();
#else
  return matter_bridge_running();
#endif
}

static void wait_for_release(gpio_num_t pin) {
  while (gpio_get_level(pin) == 0)
    vTaskDelay(pdMS_TO_TICKS(BUTTON_POLL_MS));
}

// Works in setup mode and normal operation. See button.h for the timings. Holding BOOT during reset
// enters the ROM downloader instead, so press it only after the device has started.
static void button_task(void *) {
  const gpio_num_t pin = static_cast<gpio_num_t>(CONFIG_ODELIC_BUTTON_GPIO);
  gpio_config_t io = {};
  io.pin_bit_mask = 1ULL << pin;
  io.mode = GPIO_MODE_INPUT;
  io.pull_up_en = GPIO_PULLUP_ENABLE;
  ESP_ERROR_CHECK(gpio_config(&io));
  int64_t pressed_at = 0;
  button::Gesture announced = button::Gesture::NONE;
  button::Clicks clicks;
  while (true) {
    vTaskDelay(pdMS_TO_TICKS(BUTTON_POLL_MS));
    const int64_t now = esp_timer_get_time();
    if (gpio_get_level(pin) == 0) {
      if (!pressed_at)
        pressed_at = now;
      const uint32_t held = (now - pressed_at) / 1000;
      const button::Gesture current = button::on_release(held);
      if (current != announced) {
        announced = current;
        if (current == button::Gesture::HOTSPOT)
          ESP_LOGW(TAG, "release now: %s", pairing_running() ? "start pairing" : "open setup hotspot");
      }
      if (held >= button::FACTORY_RESET_MS) {
        // Factory reset: Wi-Fi, fixtures, lighting ID, MQTT, pairing code, Thread credentials, Matter pairings and the
        // Zigbee network (which lives in its own partition, not in NVS).
        ESP_LOGW(TAG, "factory reset");
        ESP_ERROR_CHECK(nvs_flash_erase());
        led_blink_times(FACTORY_RESET_BLINKS, FACTORY_RESET_HALF_PERIOD_MS);
        wait_for_release(pin);  // a press still held after the restart would count as a new one
#ifdef ODELIC_ZIGBEE
        zigbee_bridge_erase_network();  // last, so the running stack cannot write the network back before the restart
#endif
        esp_restart();
      }
    } else if (pressed_at) {
      const uint32_t held_ms = (now - pressed_at) / 1000;
      const button::Gesture gesture = button::on_release(held_ms);
      pressed_at = 0;
      announced = button::Gesture::NONE;
      if (gesture == button::Gesture::NONE) {
        if (clicks.on_release(held_ms, now / 1000))
          start_over();
        continue;
      }
#ifdef ODELIC_ZIGBEE
      // Zigbee: a 3-8 s hold starts looking for a network (the LED blinks slowly until it is over).
      if (zigbee_bridge_running()) {
        ESP_LOGW(TAG, "button: looking for a Zigbee network");
        zigbee_bridge_open_pairing_window();
        continue;
      }
#elif !defined(ODELIC_MQTT)
      // Matter: a 3-8 s hold starts pairing (the LED blinks slowly until it is over) and keeps the hubs and settings.
      // The setup hotspot stays reachable from the page and, before Wi-Fi is set up, from this same hold.
      if (matter_bridge_running()) {
        ESP_LOGW(TAG, "button: pairing mode");
        matter_bridge_open_pairing_window();
        continue;
      }
#endif
      config_request_setup(SetupRequest::HOTSPOT);
      esp_restart();
    }
  }
}

extern "C" void app_main() {
  board_init();
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  ESP_ERROR_CHECK(err);
  config_load();
#if !defined(ODELIC_MQTT) && !defined(ODELIC_ZIGBEE)
  pairing_load();  // the Matter pairing code; the other firmwares have none
#endif
  led_init();
  ESP_ERROR_CHECK(xTaskCreate(button_task, "button", 4096, nullptr, 3, nullptr) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
  const SetupRequest request = config_take_setup_request();
  if (request != SetupRequest::NONE || !config_complete()) {
    led_blink_setup();
    wifi_setup_run(request == SetupRequest::HOTSPOT);
  }
#ifdef ODELIC_MQTT
  // The MQTT client resolves names and opens sockets, so the TCP/IP stack must exist first. Wi-Fi creates it; the
  // Matter firmware gets it from Matter instead and starts Wi-Fi afterwards.
  wifi_runtime_start();
  mqtt_bridge_run();
#elif defined(ODELIC_ZIGBEE)
  // Wi-Fi first, like the MQTT firmware: the Zigbee stack creates no TCP/IP stack or event loop of its own.
  wifi_runtime_start();
  zigbee_bridge_run();
#else
  matter_bridge_run();
  wifi_runtime_start();
#endif
}
