#pragma once
#include <cstdint>

// Requires the TCP/IP stack; saving the form restarts the device.
void web_ui_start();
int64_t web_ui_idle_us();  // time since the last request
