// DCS's mission events (loader_api.h: 1 simulation stopped, 2 mission load begins, 3 the player changed slot) on their way
// to the payload. DCS started straight into a mission begins to load it about a second before the payload runs (round
// 20261226-0828): the event was lost, and the payload took the whole first mission for the menu (eye-focus blur off
// without Quad Views). The newest event nothing could take is kept for the payload that starts next.
#pragma once
#include <atomic>
#include <cstdint>

struct MissionRelay {
  using Fn = void (*)(uint32_t event);
  std::atomic<Fn> active{nullptr};
  std::atomic<uint32_t> missed{0};
  // From DCS's callbacks (the Lua thread).
  void Event(uint32_t event) {
    if (const Fn f = active.load()) return f(event);
    missed.store(event);
    if (const Fn f = active.load()) HandOver(f);  // a payload started meanwhile: one of the two hands it over
  }
  // The payload that runs from now on; null: none. True: it got an event that came before it.
  bool Set(Fn f) {
    active.store(f);
    return f && HandOver(f);
  }

 private:
  bool HandOver(Fn f) {
    const uint32_t event = missed.exchange(0);
    if (event) f(event);
    return event != 0;
  }
};
