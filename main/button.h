// Gestures on the BOOT button, measured while the firmware is running.
#pragma once
#include <cstdint>

namespace button {
enum class Gesture { NONE, HOTSPOT };

constexpr uint32_t HOTSPOT_MIN_MS = 3000, HOTSPOT_MAX_MS = 8000;
constexpr uint32_t FACTORY_RESET_MS = 10000;  // acts while still held: erases every setting

// The gaps between ranges do nothing, so a badly timed release cancels instead of escalating.
constexpr Gesture on_release(uint32_t held_ms) {
  if (held_ms >= HOTSPOT_MIN_MS && held_ms <= HOTSPOT_MAX_MS)
    return Gesture::HOTSPOT;
  return Gesture::NONE;
}

// A run of quick clicks (a short press and release, repeated). Used to start over: new pairing code, forget all hubs.
constexpr unsigned CLICKS_TO_START_OVER = 7;
constexpr uint32_t CLICK_MAX_HOLD_MS = 500;  // a longer press is a hold gesture, not a click
constexpr uint32_t CLICK_GAP_MS = 1000;      // the count starts over after this long without a click

struct Clicks {
  unsigned count = 0;
  uint32_t last_release_ms = 0;
  // Call on every release with how long the button was held and the time. True when this click completes the run.
  bool on_release(uint32_t held_ms, uint32_t now_ms) {
    if (held_ms > CLICK_MAX_HOLD_MS) {
      count = 0;
      return false;
    }
    if (count && now_ms - last_release_ms > CLICK_GAP_MS)
      count = 0;
    last_release_ms = now_ms;
    if (++count < CLICKS_TO_START_OVER)
      return false;
    count = 0;
    return true;
  }
};
}  // namespace button
