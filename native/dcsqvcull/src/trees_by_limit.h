// N4 (fable audit 2026-12-07 A5, I_LEVERS N4, U_MISSED_WINS R1): the distant-tree levers by what limits the frame.
// [D3D] TreesByLimit, default 0 (nothing changes; the trees follow their own keys as before).
//
// The billboard VB spread and packing ("Faster distant trees", vb_spread.h / bb_pack.h) give the GPU 1.3-2 ms per frame
// and cost the render thread 0.45-0.96 ms [L F4, RIG_NEXT §3]. Where the render thread is the limit and the GPU has
// room for the trees' stock cost, they cost fps; where the GPU limits they pay. Both states draw the same image (the
// spread and the packing are exact, and the engine A/B switches them hot every block), so this rule changes only which
// thread does the work.
//
// Per judged second (perf_mon.h, after the governor; at least kMinFps): rtMs = the render thread's CPU ms per DCS frame,
// gpuMs = the adapter's GPU busy ms per DCS frame (all processes: the compositor and the layers compete for the same
// GPU, so this is the conservative reading; DCS's own share when the adapter's is unknown), budgetMs = the frame that decides fps: inside a
// frame-generation cadence the frame of the next faster cadence (gov.h CadenceBudgetMs, as the governor), else the
// second's mean frame time. Rule (mode 1 switches, mode 2 only logs what it would do):
//   trees on -> stock  when, for needSec judged seconds in a row: rtMs >= renderPct % of budgetMs (the render thread
//                      is at the limit) and rtMs - gpuMs >= gpuCostMs + marginMs (the GPU stays below the render
//                      thread even after taking the trees' stock cost back)
//   stock -> trees on  when, for needSec judged seconds in a row: rtMs - gpuMs <= marginMs (the GPU is about to limit)
//                      or rtMs < (renderPct - 10) % of budgetMs (the render thread is no longer the limit)
// At least dwellSec between two switches; a switch back within 2 x dwell of the previous one is a bounce and doubles
// the dwell (up to kMaxDwellSec); a switch that is not a bounce halves it back towards dwellSec. A second without a
// reading (menus, loading, fewer than 3 frames, unknown GPU share) breaks the streak. Mission events, the kill switch,
// a benchmark and mode 0 put the trees back on and clear the state.
// Kill path: TreesByLimit=0 (live reload), the engine kill switch, BillboardVbSpread=0.
// Included from main.cpp after gov.h (pure: the offline tests drive it with synthetic seconds).
#pragma once

#include <cstdint>
#include <cstdio>

namespace treelim {

enum Mode : int { kOff = 0, kOn = 1, kObserve = 2 };
constexpr int kMaxDwellSec = 600;
// A second below this frame rate is not judged (loading, a mission start's stall: the first window after a load reads
// 140+ ms of render thread at 4-5 fps in the logs, which would switch at once).
constexpr double kMinFps = 10.0;
// Nor a second whose render thread runs more than this many deciding frames per DCS frame (a stall or a hitch
// window, not steady work: 80 ms against a 22 ms frame in a replayed F-14B log).
constexpr double kMaxRtFrames = 2.0;

struct Config {
  int mode = kOff;
  double gpuCostMs = 2.0;  // GPU ms per frame the trees add when stock (live: 1.3-2 ms)
  double marginMs = 1.0;
  int needSec = 10;
  int dwellSec = 60;
  int renderPct = 85;
};

struct Input {
  bool valid = false;
  double fps = 0;
  double rtMs = -1, gpuMs = -1, budgetMs = -1;
};

enum Event : int { kNone = 0, kToStock = 1, kToOn = 2 };

struct State {
  bool stock = false;      // the rule's decision (mode 2: what it would have decided)
  int streak = 0;          // judged seconds in a row that meet the condition of the switch away from the current state
  double lastChange = -1e9;
  double dwell = 0;        // current dwell (s); 0 = the configured one
  int switches = 0, bounces = 0;
  bool lastBounce = false;  // the last switch was a bounce
  double lastRt = -1, lastGpu = -1, lastBudget = -1;  // the last judged second (for the log line)
  void Reset() { *this = State(); }
};

inline bool LimitsRender(const Input& in, const Config& c) {
  return in.rtMs >= c.renderPct / 100.0 * in.budgetMs && in.rtMs - in.gpuMs >= c.gpuCostMs + c.marginMs;
}
inline bool BackOn(const Input& in, const Config& c) {
  return in.rtMs - in.gpuMs <= c.marginMs || in.rtMs < (c.renderPct - 10) / 100.0 * in.budgetMs;
}

// One second (t in seconds). Returns the switch taken this second, if any.
inline Event Step(State& s, const Config& c, const Input& in, double t) {
  if (c.mode == kOff) {
    if (s.stock || s.streak) s.Reset();
    return kNone;
  }
  if (s.dwell <= 0) s.dwell = c.dwellSec;
  if (!in.valid || in.fps < kMinFps || in.rtMs < 0 || in.gpuMs < 0 || in.budgetMs <= 0 ||
      in.rtMs > kMaxRtFrames * in.budgetMs) {
    s.streak = 0;
    return kNone;
  }
  s.lastRt = in.rtMs, s.lastGpu = in.gpuMs, s.lastBudget = in.budgetMs;
  const bool want = s.stock ? BackOn(in, c) : LimitsRender(in, c);
  s.streak = want ? s.streak + 1 : 0;
  if (s.streak < (c.needSec < 1 ? 1 : c.needSec) || t - s.lastChange < s.dwell) return kNone;
  const bool bounce = t - s.lastChange < 2 * s.dwell;
  s.lastBounce = bounce;
  if (bounce) {
    s.dwell = s.dwell * 2 > kMaxDwellSec ? kMaxDwellSec : s.dwell * 2;
    ++s.bounces;
  } else {
    s.dwell = s.dwell / 2 < c.dwellSec ? c.dwellSec : s.dwell / 2;
  }
  s.stock = !s.stock;
  s.streak = 0;
  s.lastChange = t;
  ++s.switches;
  return s.stock ? kToStock : kToOn;
}

// The spread / pack keys the worker applies: the configured ones, or 0 while the rule (mode 1) holds the trees stock.
inline bool HoldsStock(const State& s, const Config& c) { return c.mode == kOn && s.stock; }

inline void EventLine(char* out, size_t n, Event e, const State& s, const Config& c) {
  const int needSec = c.needSec < 1 ? 1 : c.needSec;
  snprintf(out, n,
           "trees by limit%s: render thread %.1f ms, GPU %.1f ms per frame (frame %.1f ms) for %d s -> %s "
           "(switch %d, dwell now %.0f s%s)",
           c.mode == kObserve ? " (observe only, nothing switched)" : "", s.lastRt, s.lastGpu, s.lastBudget, needSec,
           e == kToStock ? "distant trees stock (spread and packing off: the render thread limits, the GPU has room)"
                         : "distant trees back on (the GPU limits or the render thread has room)",
           s.switches, s.dwell, s.lastBounce ? ", a bounce: dwell doubled" : "");
}

}  // namespace treelim
