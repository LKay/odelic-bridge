// Scheduling decisions of the Bluetooth client that need no Bluetooth stack (host-testable).
//
// The fixtures form a mesh. A connection to any one fixture reaches all of them, because the connected fixture relays
// packets addressed to the others (tested on three fixtures: discovery, readback and POWER ON/OFF commands for another
// fixture all went through one connection). Fixtures refused new connections while another bridge held them, so a
// bridge that keeps a connection to every fixture, as before, locks every other bridge out. The client therefore holds
// one connection to one fixture, the "gateway", and moves to another configured fixture when one is busy or gone.
#pragma once
#include <cstddef>
#include <cstdint>

namespace odelic::share {
// The next configured fixture to try as the gateway after `from`, or `count` when none is configured. `used` has
// `count` entries; the search wraps around and comes back to `from` last.
inline size_t next_used(const bool *used, size_t count, size_t from) {
  for (size_t step = 1; step <= count; step++) {
    const size_t index = (from + step) % count;
    if (used[index])
      return index;
  }
  return count;
}

// Delay before the next round of connection attempts after every configured fixture refused or did not answer:
// doubles from the current value up to the maximum. Chosen policy: a busy fixture is retried often at first, then
// every 30 s, which leaves the radio to Wi-Fi and Zigbee or Thread.
constexpr uint32_t BACKOFF_START_MS = 2000, BACKOFF_MAX_MS = 30000;
inline uint32_t next_backoff_ms(uint32_t current) {
  return current >= BACKOFF_MAX_MS / 2 ? BACKOFF_MAX_MS : current * 2;
}

// A reading is stale when no readback confirmed it within `limit_ms`. Unknown state never means OFF: a stale fixture
// is reported unreachable instead.
inline bool stale(uint32_t now_ms, uint32_t read_at_ms, uint32_t limit_ms) {
  return static_cast<int32_t>(now_ms - read_at_ms) > static_cast<int32_t>(limit_ms);
}

// Whether the gateway connection may be released now, so that another controller can use the fixture. Only in the
// optional release mode (release_after_ms > 0), and only when every configured fixture has a fresh reading, nothing is
// being written, no command waits, and nothing has happened for `release_after_ms`.
inline bool may_release(uint32_t release_after_ms, uint32_t idle_ms, bool all_read, bool nothing_pending) {
  return release_after_ms > 0 && idle_ms >= release_after_ms && all_read && nothing_pending;
}
}  // namespace odelic::share
