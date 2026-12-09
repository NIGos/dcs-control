// The payload's own hooks on OpenXR dispatch entries, as a chain a reader can follow.
//
// The submission thread ([D3D] SubmitThread, d3d11_submit_wire.h) wraps Visualizer's dispatch entries (xrEndFrame 35,
// xrWaitFrame 33, ...) with its section wrapper and checks every tick that the entries still lead to it. Other payload
// features hook the same entries later (the cockpit mask export's xrEndFrame hook, FrameTimeline's, frame_start's):
// each takes the entry's current value (the wrapper) as its original and calls it, so the wrapper still runs on every
// call, just not as the entry's own value. "The entry equals the wrapper" is therefore too strict: a hook of ours in front
// of the wrapper is not a loss of the wrapper. A hook registers (hook, where its next target is read) here; Reaches()
// follows registered hooks from an entry and answers whether the wrapper is at the end of the chain. A hook that is
// not registered (another mod's, the loader registry's replacement of a slot) stops the walk: not reached.
//
// Next targets are read on every step (cockpit mask: its chained observer when set, else its original), so the answer
// follows the live chain. Registrations are plain atomics, no lock: a walk racing a (de)registration sees the old or the
// new link, never a torn one, and a miss only means "not reached" (the caller then does what it did before).
#pragma once
#include <atomic>
#include <cstdint>

namespace xrchain {

constexpr int kMaxLinks = 16;
constexpr int kMaxSteps = 6;

struct Link {
  std::atomic<const void*> hook{nullptr};
  void* const* nextVar = nullptr;   // the variable holding the next target ...
  void* (*nextFn)() = nullptr;      // ... or a function that reads it (several variables)
};
inline Link g_links[kMaxLinks];

// A hook of ours now sits in an OpenXR dispatch entry; it calls what nextVar / nextFn gives. Registering the same hook
// again replaces its link. False: the table is full (the hook then reads as a foreign one).
inline bool Register(const void* hook, void* const* nextVar, void* (*nextFn)() = nullptr) {
  if (!hook || (!nextVar && !nextFn)) return false;
  for (Link& l : g_links)
    if (l.hook.load(std::memory_order_acquire) == hook) {
      l.nextVar = nextVar;
      l.nextFn = nextFn;
      return true;
    }
  for (Link& l : g_links) {
    const void* expect = nullptr;
    if (l.hook.compare_exchange_strong(expect, hook, std::memory_order_acq_rel)) {
      l.nextVar = nextVar;
      l.nextFn = nextFn;
      return true;
    }
  }
  return false;
}
inline void Unregister(const void* hook) {
  for (Link& l : g_links) {
    const void* h = hook;
    if (hook) l.hook.compare_exchange_strong(h, nullptr, std::memory_order_acq_rel);
  }
}
inline const Link* Find(const void* hook) {
  for (const Link& l : g_links)
    if (l.hook.load(std::memory_order_acquire) == hook) return &l;
  return nullptr;
}

// True when `entry` is `target`, or a registered hook whose next target leads (through registered hooks, at most
// kMaxSteps) to it.
inline bool Reaches(const void* entry, const void* target) {
  if (!target) return false;
  for (int step = 0; step <= kMaxSteps && entry; ++step) {
    if (entry == target) return true;
    const Link* l = Find(entry);
    if (!l) return false;
    entry = l->nextFn ? l->nextFn() : (l->nextVar ? *l->nextVar : nullptr);
  }
  return false;
}

}  // namespace xrchain
