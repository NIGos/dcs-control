// DCS's mission events (loader_api.h: 1 simulation stopped, 2 mission load begins, 3 the player changed slot) on their way
// to the payload. DCS started straight into a mission begins to load it about a second before the payload runs (round
// 20261226-0828): the event was lost, and the payload took the whole first mission for the menu (eye-focus blur off
// without Quad Views). The newest load or stop nothing could take is kept for the payload that starts next; a slot change is
// not: a payload that has seen no unit has nothing of one to forget.
#pragma once
#include <cstdint>
#include <mutex>
#include <utility>

class MissionRelay {
 public:
  using Fn = void (*)(uint32_t event);
  // From DCS's callbacks (the Lua thread). The payload only takes a note of an event, so the lock is held for no time.
  void Event(uint32_t event) {
    std::lock_guard lock(mutex_);
    if (active_) return active_(event);
    if (event != 3) missed_ = event;
  }
  // The payload that runs from now on; null: none. True: it was told of an event that came before it.
  bool Set(Fn payload) {
    std::lock_guard lock(mutex_);
    active_ = payload;
    if (!active_ || !missed_) return false;
    active_(std::exchange(missed_, 0u));
    return true;
  }
  bool Active() {
    std::lock_guard lock(mutex_);
    return active_ != nullptr;
  }

 private:
  std::mutex mutex_;
  Fn active_ = nullptr;
  uint32_t missed_ = 0;
};
