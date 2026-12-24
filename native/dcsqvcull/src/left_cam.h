// Where the left periphery view's camera was in the last quad frame (main/views.inc Prepare, which decodes it from DCS's clipping volume in any case), for who follows
// the aircraft without a hook of its own ([D3D] EmptyItemSkipFlight at rest in a turn, empty_item_lever.h). Metres, DCS's world axes.
#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>

namespace leftcam {
std::atomic<bool> g_want{false};  // nothing is written otherwise
std::atomic<uint32_t> g_seq{0};   // odd: being written
std::atomic<double> g_p[3];
std::atomic<uint64_t> g_ms{0};    // GetTickCount64 of it; 0: none yet
inline void Put(const double p[3]) {  // one thread
  if (!g_want.load(std::memory_order_relaxed)) return;
  g_seq.fetch_add(1, std::memory_order_acq_rel);
  for (int k = 0; k < 3; ++k) g_p[k].store(p[k], std::memory_order_relaxed);
  g_ms.store(GetTickCount64(), std::memory_order_relaxed);
  g_seq.fetch_add(1, std::memory_order_release);
}
// False: none, or an old one (ms: its age allowed).
inline bool Get(double p[3], uint64_t ms) {
  for (int i = 0; i < 8; ++i) {
    const uint32_t s = g_seq.load(std::memory_order_acquire);
    for (int k = 0; k < 3; ++k) p[k] = g_p[k].load(std::memory_order_relaxed);
    const uint64_t at = g_ms.load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (!(s & 1) && g_seq.load(std::memory_order_relaxed) == s) return at && GetTickCount64() - at <= ms;
  }
  return false;
}
}  // namespace leftcam
