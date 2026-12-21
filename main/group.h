// The state of all fixtures as one light, shared by the Matter and MQTT firmwares (host-testable).
// Both expose a single proxy light for the whole group instead of one device per fixture: the fixtures share one
// lighting ID and are used together.
#pragma once
#include <cstddef>
#include <mutex>
#include "protocol.h"

namespace odelic {
struct Group {
  bool reachable = false;  // at least one fixture answers
  protocol::Status status;
};

// ON if any reachable fixture is on. Brightness and colour come from the first reachable fixture that is on and has
// confirmed levels (else the first with levels); commands set every fixture alike, so they normally agree.
inline Group aggregate(const protocol::Status *actual, const bool *reachable, const bool *used, size_t count) {
  Group g;
  const protocol::Status *levels = nullptr, *levels_on = nullptr;
  for (size_t i = 0; i < count; i++) {
    if (!used[i] || !reachable[i])
      continue;
    g.reachable = true;
    if (!actual[i].known)
      continue;
    g.status.known = true;
    g.status.on |= actual[i].on;
    if (actual[i].levels && !levels)
      levels = &actual[i];
    if (actual[i].levels && actual[i].on && !levels_on)
      levels_on = &actual[i];
  }
  if (const auto *source = levels_on ? levels_on : levels) {
    g.status.levels = true;
    g.status.color = source->color;
    g.status.dimming = source->dimming;
  }
  return g;
}

// The latest reading of each of the N fixtures, kept by the BLE worker and read by the bridge, as one Group.
// `configured(slot)` tells whether a slot holds a fixture; a configured fixture that has not reported yet is left out.
template<size_t N> class GroupTracker {
 public:
  template<typename Configured>
  Group update(size_t slot, bool reachable, const protocol::Status &actual, Configured configured) {
    std::lock_guard<std::mutex> lock(mutex_);
    actual_[slot] = actual;
    reachable_[slot] = reachable;
    seen_[slot] = true;
    return group_locked(configured);
  }
  template<typename Configured> Group current(Configured configured) {
    std::lock_guard<std::mutex> lock(mutex_);
    return group_locked(configured);
  }

 private:
  template<typename Configured> Group group_locked(Configured configured) const {
    bool used[N];
    for (size_t i = 0; i < N; i++)
      used[i] = configured(i) && seen_[i];
    return aggregate(actual_, reachable_, used, N);
  }
  std::mutex mutex_;
  protocol::Status actual_[N] = {};
  bool reachable_[N] = {}, seen_[N] = {};
};
}  // namespace odelic
