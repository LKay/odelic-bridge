// Zigbee firmware helpers that need no Zigbee stack (host-testable): the channel mask, the identity strings and how
// Zigbee Home Automation values map onto the fixtures. zigbee_bridge.cpp (in the zigbee_bridge component) uses them.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "protocol.h"

namespace zigbee_payload {
// IEEE 802.15.4 channels 11 to 26, the 2.4 GHz channels Zigbee uses, as a bit mask (bit n = channel n). The device
// scans all of them for a network that allows joining. Source: the Zigbee specification (channel page 0).
constexpr uint32_t CHANNEL_MASK_2G4_ALL = 0x07FFF800U;

// Zigbee Level Control and the fixtures share the Matter scale: 1..254 is a level, 0 is "minimum" in a command and
// 255 is invalid. Both map to the fixtures' 20 brightness steps through the same function the Matter firmware uses.
constexpr uint8_t LEVEL_MIN = 1, LEVEL_MAX = 254, LEVEL_INITIAL = 254;

// The fixture brightness step 1..20 for a Level Control value, or 0 when the value is not a usable level and must
// be ignored (a "move to level 0" arrives as an on/off change as well).
inline uint8_t level_to_step(uint8_t level) {
  return level >= LEVEL_MIN && level <= LEVEL_MAX ? odelic::protocol::matter_to_level(level) : 0;
}

// The colour temperature range of the fixtures in mireds, from KELVIN_COOL (lowest mireds) to KELVIN_WARM.
struct MiredRange {
  uint16_t cool, warm;
};
inline MiredRange mired_range() {
  return {odelic::protocol::step_to_mireds(odelic::protocol::COLOR_STEP_MAX), odelic::protocol::step_to_mireds(0)};
}

// A usable ColorTemperatureMireds value: the Zigbee Cluster Library reserves 0 and 0xFFFF.
inline bool valid_mireds(uint16_t mireds) { return mireds != 0 && mireds != 0xFFFF; }

// A ZCL character string is its length in one byte followed by the characters, with no terminator. Writes `text`
// to `out` and returns true, or returns false (leaving `out` untouched) when `text` or the length byte does not fit.
// The Basic cluster's strings are limited to 32 characters.
constexpr size_t ZCL_STRING_MAX_CHARS = 32;
inline bool zcl_string(const char *text, char *out, size_t out_size) {
  const size_t length = strlen(text);
  if (length > ZCL_STRING_MAX_CHARS || out_size < length + 1)
    return false;
  out[0] = static_cast<char>(length);
  memcpy(out + 1, text, length);
  return true;
}
}  // namespace zigbee_payload
