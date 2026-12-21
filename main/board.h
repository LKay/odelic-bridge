#pragma once

// Board-specific hardware that has to be set up before the radios start. Currently the antenna
// switch of boards such as the XIAO ESP32C6; does nothing when no switch pins are configured.
void board_init();
