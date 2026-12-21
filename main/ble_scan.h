// Discovery of nearby Odelic fixtures. Setup mode only: in normal operation the bridge owns Bluetooth (Matter
// starts the host itself; the MQTT firmware starts it with ble_host_start), and scanning next to Thread is unreliable.
#pragma once
#include <string>

bool ble_host_start();        // starts the NimBLE host once; false if it did not sync (the MQTT firmware needs it)
bool ble_scan_start();        // starts Bluetooth on first use; false if it could not scan
std::string ble_scan_json();  // {"scanning":bool,"devices":[{"mac","name","rssi","type"}]}
