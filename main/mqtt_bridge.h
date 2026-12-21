#pragma once
#include <string>
#include "settings.h"

// MQTT firmware counterpart of matter_bridge.h: starts Bluetooth and the Odelic BLE client, then the MQTT client that
// announces the lights to Home Assistant (MQTT discovery) and carries state and commands.
void mqtt_bridge_run();
bool mqtt_bridge_running();        // false in setup mode; safe from other tasks
std::string mqtt_bridge_status();  // for the web page: what the connection to the broker is doing

// Tries to connect once with the given settings (the values typed on the page, not necessarily saved) and reports the
// result in words. Blocks for up to about ten seconds. Uses its own client id and publishes nothing.
std::string mqtt_bridge_test(const MqttConfig &config, const std::string &ca, const std::string &cert,
                             const std::string &key);
