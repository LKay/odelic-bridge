#pragma once
#include <cstddef>
#include <cstdint>
#include "protocol.h"

namespace odelic {
enum class Field : uint8_t { ON, LEVEL, COLOR };

// Called from the BLE worker task.
using StateCallback = void (*)(size_t slot, bool reachable, const protocol::Status &actual);

void ble_start(StateCallback callback);
void ble_set_allowed(bool allowed);  // false while Matter needs BLE for commissioning
// Safe from any task, never blocks. value: ON 0/1, LEVEL 1..20, COLOR 0..20.
void ble_command(size_t slot, Field field, uint8_t value);
}  // namespace odelic
