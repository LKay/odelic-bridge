#include "board.h"
#include <driver/gpio.h>
#include <esp_err.h>
#include <sdkconfig.h>

#if CONFIG_ODELIC_EXTERNAL_ANTENNA
static constexpr int ANTENNA_LEVEL = 1;
#else
static constexpr int ANTENNA_LEVEL = 0;  // built-in antenna
#endif

static void drive(int pin, int level) {
  if (pin < 0)
    return;
  gpio_config_t io = {};
  io.pin_bit_mask = 1ULL << (pin & 63);  // the mask keeps the shift valid when disabled
  io.mode = GPIO_MODE_OUTPUT;
  ESP_ERROR_CHECK(gpio_config(&io));
  ESP_ERROR_CHECK(gpio_set_level(static_cast<gpio_num_t>(pin), level));
}

void board_init() {
  drive(CONFIG_ODELIC_RF_SWITCH_POWER_GPIO, 0);  // active low
  drive(CONFIG_ODELIC_ANTENNA_SELECT_GPIO, ANTENNA_LEVEL);
}
