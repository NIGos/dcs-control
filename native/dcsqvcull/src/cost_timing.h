// [Log] CostTiming (default 0, live): the switch of the render thread's measure-only cost timers and counters, off in
// production since the overhead audit 2026-12-08. One flag, read with a relaxed load:
//   cockpit ipd's cost scopes (CostScope / CostScopeIf: two rdtsc and a locked add per hooked draw, upload, overlay
//   record) and the dormant mode's full-work reference frames (they exist only to compare cost);
//   the cockpit mask's and the fixation depth's GPU timestamp queries, QPC pairs and statistics lock;
//   the symbology's CPU scopes and GPU timing, the colour pass's slot binding timer;
//   the collect timeline's per-call accumulators (also on while the suite installs them);
//   the texture streaming hook's request counter (texbind::g_passed).
// On = every cost line, timing and counter works as before. The app writes 1 only with its engine diagnostic hooks.
#pragma once

#include <atomic>

namespace qvcost {
inline std::atomic<bool> g_on{false};
inline std::atomic<bool> g_testForce{false};  // the test binary holds the timers on across config reloads (never set in the module)
inline bool On() { return g_on.load(std::memory_order_relaxed); }
}  // namespace qvcost
