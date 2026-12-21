#pragma once

#include <string>

// Starts the Matter bridge (Thread) and the Odelic BLE client.
void matter_bridge_run();
void matter_bridge_factory_reset();
bool matter_bridge_running();  // false until the Matter stack has started

// For the web page; safe from other tasks.
struct MatterStatus {
  bool running;  // false in setup mode
  unsigned fabrics;
  const char *message;  // pairing progress for the page
};
MatterStatus matter_bridge_status();

// Which Thread network this device is on, for the web page. A Thread device is on exactly one network, so a hub whose
// border router is on another network cannot reach it: seeing the name here shows such a mismatch at a glance.
std::string matter_bridge_thread_info();
