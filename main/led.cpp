#include "led.h"
#include <driver/gpio.h>
#include <esp_err.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sdkconfig.h>

static constexpr uint64_t SETUP_TOGGLE_US = 1000000;  // 1 s on, 1 s off
static constexpr uint32_t CONFIRM_TOGGLE_MS = 100;    // 5 flashes per second

#if CONFIG_ODELIC_LED_ACTIVE_LOW
static constexpr int LED_ON = 0;
#else
static constexpr int LED_ON = 1;
#endif

static esp_timer_handle_t s_blink;
static bool s_lit;

static bool enabled() { return CONFIG_ODELIC_LED_GPIO >= 0; }

static void set(bool lit) {
  s_lit = lit;
  gpio_set_level(static_cast<gpio_num_t>(CONFIG_ODELIC_LED_GPIO), lit ? LED_ON : !LED_ON);
}

void led_init() {
  if (!enabled())
    return;
  gpio_config_t io = {};
  io.pin_bit_mask = 1ULL << (CONFIG_ODELIC_LED_GPIO & 63);  // the mask keeps the shift valid when disabled
  io.mode = GPIO_MODE_OUTPUT;
  ESP_ERROR_CHECK(gpio_config(&io));
  set(false);
  esp_timer_create_args_t args = {};
  args.callback = [](void *) { set(!s_lit); };
  args.name = "led";
  ESP_ERROR_CHECK(esp_timer_create(&args, &s_blink));
}

void led_blink_setup() {
  if (!enabled())
    return;
  if (esp_timer_is_active(s_blink))
    return;
  set(true);
  ESP_ERROR_CHECK(esp_timer_start_periodic(s_blink, SETUP_TOGGLE_US));
}

void led_blink_off() {
  if (!enabled())
    return;
  if (esp_timer_is_active(s_blink))
    ESP_ERROR_CHECK(esp_timer_stop(s_blink));
  set(false);
}

void led_blink_times(unsigned count, unsigned half_period_ms) {
  if (!enabled())
    return;
  if (esp_timer_is_active(s_blink))
    ESP_ERROR_CHECK(esp_timer_stop(s_blink));
  for (unsigned i = 0; i < count; i++) {
    set(true);
    vTaskDelay(pdMS_TO_TICKS(half_period_ms));
    set(false);
    vTaskDelay(pdMS_TO_TICKS(half_period_ms));
  }
}
