// N4 (fable audit 2026-12-07 A5, I_LEVERS N4, U_MISSED_WINS R1): the distant-tree levers by what limits the frame.
// [D3D] TreesByLimit, default 0 (nothing changes; the trees follow their own keys as before); the app writes 3 with Packed
// distant trees.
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
// second's mean frame time. The gap G = rtMs - gpuMs moves by the switch itself: stock takes the trees' render-thread
// cost off the render thread and puts their GPU cost on the GPU, so G drops by shift = gpuCostMs + rtCostMs (live:
// 1.3-2 ms GPU + 0.45-0.96 ms render thread = 1.75-2.96 ms) going stock and rises by it going back on (review 3: the
// first rule entered at G >= 3 ms and left at G <= 1 ms, so a 2-3 ms shift bounced it by construction). The defaults
// (2.0 + 1.0 = 3.0 ms) cover the largest measured shift. The shift is not learnt in flight: G before and after a
// switch also moves with the scene, and one switch during a scene change would learn a shift that blocks the rule for
// the rest of the flight. Rule (mode 1 switches, mode 2 only logs), judged on the window of the last needSec seconds
// since the last switch (or reset), when at least 8 in 10 of them (kMinValidPerTen) are judged: the means of rtMs, gpuMs
// and budgetMs over the window's judged seconds (r10 vbgate 20261210-0900 vg_cpu: the first rule needed needSec
// qualifying seconds in a row, and a G scattering around the entry, p10 1.39 / p50 1.86 / p90 2.56 ms with about 1 ms
// of other processes' GPU work on the adapter, broke every streak: the hook never came out):
//   trees on -> stock  when the window's means give rtMs >= renderPct % of budgetMs (the render thread is at the limit)
//                      and G - shift >= marginMs (after the switch the GPU still stays marginMs below the render thread)
//   stock -> trees on  when the window's means give G + shift <= marginMs / 2 (with the trees back on the GPU would
//                      still limit: exit fix below) or rtMs + rtCostMs < (renderPct - 10) % of budgetMs (with the trees
//                      back the render thread would still have room)
// No bounce from the rule's own effect while the real shift is at most the configured one: right after going stock
// G >= marginMs > marginMs / 2 - shift; going back on needs G + shift <= marginMs / 2, so the trees-on scene itself is
// GPU-limited, and right after it G <= marginMs / 2 < shift + marginMs. A larger real shift can bounce; the dwell
// doubling below then bounds it (closed-loop replay: tools/trees_by_limit_replay.py).
// At least dwellSec between two switches; a switch back within 2 x dwell of the previous one is a bounce and doubles
// the dwell (up to kMaxDwellSec); a switch that is not a bounce halves it back towards dwellSec. A second without a
// reading (menus, loading, fewer than 3 frames, unknown GPU share) is an unjudged slot of the window; a switch empties
// the window (its seconds described the other state), so the next decision needs needSec new seconds. The means
// replace the streak's per-second test, not the thresholds: the hysteresis between entry (shift + margin) and exit
// (margin / 2) and the dwell are those of the streak rule. A mission event also leaves the next kSettleSec seconds
// unjudged (State::Settle). Mission events, the kill switch,
// a benchmark and mode 0 put the trees back on and clear the state.
// Kill path: TreesByLimit=0 (live reload), the engine kill switch, BillboardVbSpread=0.
//
// Pinned cost set (r10 vbpin gate, 2026-12-09): with [D3D] BillboardPinAtCreation=1 covering every billboard VB
// (vb_pin.h CoversNow: each 720-byte VB already has a fast address), "stock" is no longer DCS's slow VB: it is the
// pinned VB drawn without the spread's per-draw hook, so the only GPU the switch adds is the packing's saving (the
// packing rides on that hook). Measured on that very contrast (run 20261209-1605 vbpin_p, heavy_germany_f4, DLSS off,
// FG off, 12 ABBA pairs, BillboardPack 272 -> 0 with the pin fixed): DCS GPU +1.01 ms per frame (adapter +0.98),
// render thread -0.48 ms, frame -0.50 ms (stock G = rt - GPU 1.05 ms, on G 2.51 ms: real shift 1.46 ms). The unpinned
// defaults (2.0 + 1.0 = 3.0 ms shift + 1.0 margin) never let the rule switch there (replay: 0 switches). The pinned
// set ([D3D] TreesByLimitPinnedGpuMs 1.0, TreesByLimitPinnedRtMs 0.5, TreesByLimitPinnedMarginMs 0.5: enter at G >=
// 2.0 ms, back on at G <= 0.25 ms) enters within 10-20 s in 11 of that flight's 12 trees-on blocks (G p10 2.12, p50
// 2.55) and holds (closed-loop replay: 1 switch, 99 % stock, no own-effect bounce for any real shift up to 1.75 ms =
// shift + margin / 2), and still never switches in the DLSS-on factorial (20261209-0958) or the FG 3X ramp
// (20261209-1038 k2trees). The smaller margin is safe only because the pinned stock state is cheap (no slow VB):
// the unpinned set keeps its own. Windowed rule (r10 vbgate fix, 2026-12-10): TreesByLimitPinnedMarginMs 0.5 -> 0.25
// (enter at mean G >= 1.75 ms; back on at mean G <= 0.125 - 1.5 = -1.375 ms with the exit fix): vg_cpu's G p50 1.86 sat below the 2.0 entry with the
// adapter's other GPU work (the adapter-wide input stays: it is the conservative one). No own-effect bounce for a real
// shift up to shift + margin / 2 = 1.625 ms (measured 1.46 ms). PinnedCosts below picks the set;
// perf_mon.h passes the pin's coverage every second, and coverage lost while stock puts the trees back on at once.
// Flown as GO on 2026-12-14 (2.9.33, vg_cpu 20261214-1434, vg_dlss and vg_fg 20261214-1544) with the margin at 0.5 ms, so
// that is the default again. Mode 3 (what the app writes) is mode 1 only while the pin covers every billboard VB: the
// unpinned cost set has no gain verdict, and a VB that missed its fast address (start-up race, a run of slow slots) leaves
// the trees on as without the rule; since 2026-12-22 up to 1 in 100 may miss it (vb_pin.h CoversForLimit). The "waiting" line says how many are missing and why (WaitingLine), again whenever the
// count changes.
// Included from main.cpp after gov.h (pure: the offline tests drive it with synthetic seconds).
#pragma once

#include <cstdint>
#include <cstdio>

namespace treelim {

enum Mode : int { kOff = 0, kOn = 1, kObserve = 2, kOnPinned = 3 };
// The mode the rule runs in this second: kOnPinned is kOn while the pin covers every billboard VB, else kOff.
inline int EffectiveMode(int key, bool pinned) { return key == kOnPinned ? (pinned ? kOn : kOff) : key; }
// What mode 3 waits for (vb_pin.h MissingNow, written by the worker): how many billboard VBs have no fast address.
struct Missing {
  uint64_t seen = 0;      // billboard VBs created through the hook
  uint64_t unpinned = 0;  // of them without a fast address
  uint64_t budget = 0;    // ... because the time budget ended the search
  uint64_t unseen = 0;    // created while the hook only counted
  bool gap = false;       // some may have been created unseen (a mission before the hook, or the hook was out)
  bool hook = false;      // the hook is in and pins
  int unchecked = 0;      // waiting for their address check
  // The same VBs missing for the same reasons (seen grows with every pinned VB and is not a reason for a new line).
  bool SameReason(const Missing& o) const {
    return unpinned == o.unpinned && budget == o.budget && unseen == o.unseen && gap == o.gap && !unchecked == !o.unchecked &&
           hook == o.hook;
  }
};
inline void WaitingLine(char* out, size_t n, const Missing& m) {
  char why[320];
  char counted[40] = "";
  if (m.gap) snprintf(counted, sizeof(counted), " (%llu counted)", static_cast<unsigned long long>(m.unseen));
  if (m.unpinned)
    snprintf(why, sizeof(why), "%llu of %llu billboard VBs have no fast address (time budget %llu, other %llu)%s%s%s",
             static_cast<unsigned long long>(m.unpinned), static_cast<unsigned long long>(m.seen),
             static_cast<unsigned long long>(m.budget),
             static_cast<unsigned long long>(m.unpinned > m.budget ? m.unpinned - m.budget : 0),
             m.gap ? ", and others may have been created before the pin's hook or while it was out" : "", counted,
             m.hook ? "" : ", and the pin is out now");
  else if (m.gap)
    snprintf(why, sizeof(why), "billboard VBs may have been created before the pin's hook or while it was out%s%s", counted,
             m.hook ? "" : ", and the pin is out now");
  else if (!m.hook)
    snprintf(why, sizeof(why), "the pin is not in ([D3D] BillboardPinAtCreation)");
  else if (m.unchecked)
    snprintf(why, sizeof(why), "%d billboard VBs wait for the check of their address", m.unchecked);
  else
    snprintf(why, sizeof(why), "no billboard VB was created yet");
  snprintf(out, n,
           "trees by limit: waiting ([D3D] TreesByLimit=3): %s; the rule switches nothing, the distant trees follow their "
           "own keys",
           why);
}
constexpr int kMaxDwellSec = 600;
// A second below this frame rate is not judged (loading, a mission start's stall: the first window after a load reads
// 140+ ms of render thread at 4-5 fps in the logs, which would switch at once).
constexpr double kMinFps = 10.0;
// Nor a second whose render thread runs more than this many deciding frames per DCS frame (a stall or a hitch
// window, not steady work: 80 ms against a 22 ms frame in a replayed F-14B log). Inside a cadence at refresh / N the
// deciding frame is (N-1)/N of the real one, so at refresh / 2 the whole real frame is already 2 deciding frames: with the
// former 2.0 a full render thread sat on the limit, and one a little over it was never judged (20261216-1513: uncapped
// 54-60 fps taken for 120 Hz / 2, render thread 16.2-17.6 ms against a limit of 16.7 ms, the rule silent in four of six
// blocks). 3.0 leaves half a real frame at refresh / 2 and more at / 3 and / 4. Outside a cadence the deciding frame is
// the second's mean frame, which the render thread cannot exceed: the guard does nothing there.
constexpr double kMaxRtFrames = 3.0;
// The window: at most this many seconds (TreesByLimitSec is clamped to 600), and at least 8 judged in 10.
constexpr int kMaxWindowSec = 600;
constexpr int kMinValidPerTen = 8;
inline int WindowSec(int needSec) { return needSec < 1 ? 1 : needSec > kMaxWindowSec ? kMaxWindowSec : needSec; }
inline int MinValid(int window) { return (window * kMinValidPerTen + 9) / 10; }
// Seconds not judged after a mission event (a mission start or reload): the first seconds of a flight run the render
// thread and the GPU out of step (r10 vbgate vg_fg 09:47:02: render thread 38.6 ms against 26.5 ms of GPU for 2 s,
// then G -2.4 ms), which a window's mean would take for a render-bound scene. Replayed (trees_by_limit_replay.py
// --settle 30): vg_fg and k2trees 2 -> 0 switches, the CPU-bound flights unchanged.
constexpr int kSettleSec = 30;

struct Config {
  int mode = kOff;
  double gpuCostMs = 2.0;  // GPU ms per frame the trees add when stock (live: 1.3-2 ms)
  double rtCostMs = 1.0;   // render-thread ms per frame the trees cost when on (live: 0.45-0.96 ms)
  double marginMs = 1.0;
  int needSec = 10;
  int dwellSec = 60;
  int renderPct = 85;
  bool pinned = false;  // the pinned cost set is in use (PinnedCosts; the log line names it)
};

struct Input {
  bool valid = false;
  double fps = 0;
  double rtMs = -1, gpuMs = -1, budgetMs = -1;
};

enum Event : int { kNone = 0, kToStock = 1, kToOn = 2 };

struct Slot {
  bool valid;
  float rt, gpu, budget;
  bool dropped;  // a full reading not judged only because its render thread is over kMaxRtFrames deciding frames
};

struct State {
  bool stock = false;      // the rule's decision (mode 2: what it would have decided)
  Slot ring[kMaxWindowSec] = {};  // the seconds since the last switch or reset (the last kMaxWindowSec)
  int head = 0;            // next slot to write
  int n = 0;               // seconds in the ring (at most kMaxWindowSec)
  double lastChange = -1e9;
  double dwell = 0;        // current dwell (s); 0 = the configured one
  int switches = 0, bounces = 0;
  bool lastBounce = false;  // the last switch was a bounce
  double lastRt = -1, lastGpu = -1, lastBudget = -1;  // the last full window's means (for the log line)
  int lastValid = 0, lastWindow = 0;                   // its judged seconds of how many
  // This second's full window has too few judged seconds, and would have enough without the dropped ones: no decision
  // for that reason alone (UndecidedLine; perf_mon.h logs it at most once a minute). The dropped seconds' count and means.
  bool undecided = false;
  int dropped = 0;
  double dropRt = -1, dropBudget = -1;
  double settleUntil = -1e9;  // seconds up to this one are not judged (Settle: after a mission event)
  void Reset() { *this = State(); }
  // A mission event at second t: the rule starts over and judges nothing for kSettleSec seconds.
  void Settle(double t) { Reset(), settleUntil = t + kSettleSec; }
  void ClearWindow() { head = 0, n = 0; }
};

// The cost set the rule judges with: the configured (unpinned) costs and margin, or the pinned ones while every billboard VB is
// pinned at creation (the stock state is then the pinned VB without the hook: only the packing's GPU saving is lost).
inline Config PinnedCosts(Config c, bool pinned, double pinnedGpuMs, double pinnedRtMs, double pinnedMarginMs) {
  c.pinned = pinned;
  if (pinned) c.gpuCostMs = pinnedGpuMs, c.rtCostMs = pinnedRtMs, c.marginMs = pinnedMarginMs;
  return c;
}

// How far a switch moves G = rtMs - gpuMs (down going stock, up going back on).
inline double Shift(const Config& c) { return c.gpuCostMs + c.rtCostMs; }

inline bool LimitsRender(const Input& in, const Config& c, double shift) {
  return in.rtMs >= c.renderPct / 100.0 * in.budgetMs && in.rtMs - in.gpuMs - shift >= c.marginMs;
}
// Back on when, with the switch's own shift added back (the trees-on scene), the GPU would still be within margin / 2
// of the render thread: G + shift <= marginMs / 2 (r10 vbgate exit fix, 2026-12-10). The first windowed rule left at
// G <= marginMs / 2 and so went back on in scenes the trees-on state did not limit by the GPU: 3 own-effect bounces in
// the replayed factorial (20261209-0958); this exit has none by construction while the real shift is at most the
// configured one. Or the render thread with the trees back would still have room.
inline bool BackOn(const Input& in, const Config& c) {
  return in.rtMs - in.gpuMs + Shift(c) <= c.marginMs / 2 ||
         in.rtMs + c.rtCostMs < (c.renderPct - 10) / 100.0 * in.budgetMs;
}

// One second (t in seconds). Returns the switch taken this second, if any.
inline Event Step(State& s, const Config& c, const Input& in, double t) {
  if (c.mode == kOff) {
    if (s.stock || s.n) s.Reset();
    return kNone;
  }
  if (s.dwell <= 0) s.dwell = c.dwellSec;
  s.undecided = false;
  const bool reading = t > s.settleUntil && in.valid && in.fps >= kMinFps && in.rtMs >= 0 && in.gpuMs >= 0 && in.budgetMs > 0;
  const bool judged = reading && in.rtMs <= kMaxRtFrames * in.budgetMs;
  s.ring[s.head] = Slot{judged, reading ? (float)in.rtMs : 0.f, reading ? (float)in.gpuMs : 0.f,
                        reading ? (float)in.budgetMs : 0.f, reading && !judged};
  s.head = (s.head + 1) % kMaxWindowSec;
  if (s.n < kMaxWindowSec) ++s.n;
  const int window = WindowSec(c.needSec);
  if (s.n < window) return kNone;
  int valid = 0, dropped = 0;
  double rt = 0, gpu = 0, budget = 0, dropRt = 0, dropBudget = 0;
  for (int i = 1; i <= window; ++i) {
    const Slot& q = s.ring[(s.head - i + kMaxWindowSec) % kMaxWindowSec];
    if (q.dropped) ++dropped, dropRt += q.rt, dropBudget += q.budget;
    if (!q.valid) continue;
    ++valid, rt += q.rt, gpu += q.gpu, budget += q.budget;
  }
  if (valid < MinValid(window)) {
    if (valid + dropped >= MinValid(window)) {
      s.undecided = true;
      s.dropped = dropped, s.dropRt = dropRt / dropped, s.dropBudget = dropBudget / dropped;
      s.lastWindow = window;
    }
    return kNone;
  }
  Input m;
  m.valid = true;
  m.fps = in.fps;
  m.rtMs = rt / valid, m.gpuMs = gpu / valid, m.budgetMs = budget / valid;
  s.lastRt = m.rtMs, s.lastGpu = m.gpuMs, s.lastBudget = m.budgetMs, s.lastValid = valid, s.lastWindow = window;
  const bool want = s.stock ? BackOn(m, c) : LimitsRender(m, c, Shift(c));
  if (!want || t - s.lastChange < s.dwell) return kNone;
  const bool bounce = t - s.lastChange < 2 * s.dwell;
  s.lastBounce = bounce;
  if (bounce) {
    s.dwell = s.dwell * 2 > kMaxDwellSec ? kMaxDwellSec : s.dwell * 2;
    ++s.bounces;
  } else {
    s.dwell = s.dwell / 2 < c.dwellSec ? c.dwellSec : s.dwell / 2;
  }
  s.stock = !s.stock;
  s.ClearWindow();
  s.lastChange = t;
  ++s.switches;
  return s.stock ? kToStock : kToOn;
}

// The spread / pack keys the worker applies: the configured ones, or 0 while the rule (mode 1) holds the trees stock.
inline bool HoldsStock(const State& s, const Config& c) { return c.mode == kOn && s.stock; }

inline void EventLine(char* out, size_t n, Event e, const State& s, const Config& c) {
  snprintf(out, n,
           "trees by limit%s: render thread %.1f ms, GPU %.1f ms per frame (frame %.1f ms), mean of %d judged of the "
           "last %d s -> %s (switch %d, dwell now %.0f s%s; shift %.2f ms%s)",
           c.mode == kObserve ? " (observe only, nothing switched)" : "", s.lastRt, s.lastGpu, s.lastBudget, s.lastValid,
           s.lastWindow,
           e == kToStock ? "distant trees stock (spread and packing off: the render thread limits, the GPU has room)"
                         : "distant trees back on (the GPU limits or the render thread has room)",
           s.switches, s.dwell, s.lastBounce ? ", a bounce: dwell doubled" : "", Shift(c),
           c.pinned ? ", billboard VBs pinned" : "");
}

// Why the rule decides nothing (State::undecided). Without this line a flight looked as if the rule had judged and stayed
// (20261216-1513: four of six blocks).
inline void UndecidedLine(char* out, size_t n, const State& s, const Config& c) {
  snprintf(out, n,
           "trees by limit%s: undecided: %d of the last %d s not judged, the render thread's %.1f ms per frame is over the "
           "stall limit %.1f ms (%.1f x the deciding frame of %.1f ms); the distant trees stay %s",
           c.mode == kObserve ? " (observe only, nothing switched)" : "", s.dropped, s.lastWindow, s.dropRt,
           kMaxRtFrames * s.dropBudget, kMaxRtFrames, s.dropBudget, HoldsStock(s, c) ? "stock" : "on");
}

}  // namespace treelim
