#pragma once

#include <string>

// Zigbee counterpart of matter_bridge.h: starts the Odelic BLE client and a Zigbee router that shows all fixtures as
// one Home Automation colour temperature light to a Zigbee coordinator (ZHA, Zigbee2MQTT, deCONZ, ...).
void zigbee_bridge_run();
bool zigbee_bridge_running();  // false until the Zigbee task has started; safe from other tasks

// For the web page; safe from other tasks.
struct ZigbeeStatus {
  bool running;            // false in setup mode
  bool joined;             // on a Zigbee network
  bool active;             // looking for a network to join
  const char *message;     // pairing progress for the page
  unsigned window_left_s;  // 0 when not looking
};
ZigbeeStatus zigbee_bridge_status();

// Looks for a coordinator that allows joining (network steering), repeating the scan until it succeeds or the window
// ends. Returns false when the Zigbee task is not running. When the device is already on a network nothing starts;
// the message says so and the call still returns true.
bool zigbee_bridge_open_pairing_window();
bool zigbee_bridge_close_pairing_window();  // true when no search is running afterwards

// Which Zigbee network this device is on, for the web page (PAN ID and channel).
std::string zigbee_bridge_network_info();

// Leaves the Zigbee network, erases the Zigbee data and restarts, a moment after the call returns so that a web reply
// can still be sent. In setup mode (the stack was never started) it only erases the stored network and returns; the
// caller restarts.
void zigbee_bridge_factory_reset();

// Erases the stored Zigbee network without restarting, for the full factory reset (which erases the settings and
// restarts by itself). Safe with or without the stack running.
void zigbee_bridge_erase_network();
