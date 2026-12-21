// This device's own Matter pairing code: random on first boot, then kept in NVS. It survives restarts,
// reflashing without erase and Matter factory reset; erasing all settings creates a new one.
#pragma once
#include <string>

namespace chip {
namespace DeviceLayer {
class CommissionableDataProvider;
}
}  // namespace chip

void pairing_load();  // call after nvs_flash_init() and before the radios start
std::string pairing_manual_code();
std::string pairing_qr_payload();
chip::DeviceLayer::CommissionableDataProvider *pairing_provider();  // register before Matter starts
void pairing_regenerate();  // new code and discriminator for the next boot; the caller restarts the device
