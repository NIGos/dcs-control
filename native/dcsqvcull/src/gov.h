// R30 field diagnostics (section 5, L1) and the GPU-bound governor (R30
// proposal 1): the parts that do not depend on main.cpp's globals, so the
// offline tests can drive them with synthetic timings.
//
//  - Frame sampler: one call per main collect call (DCS makes one
//    collectSceneObjectsRenderables call per frame with every collection of
//    the frame: calls/s == quad/s in our logs, quad or stereo). The call runs
//    on whichever pool thread picks up the culling task (live 2026-10-11:
//    not the render thread, and not always the same thread), so every
//    main-sized call counts, from any thread. It stores the frame interval in
//    a ring and the view layout of that call. No lock, no system call: one
//    QPC (taken by the hook anyway) and a few atomics per frame.
//  - Detector: one verdict per second from the frame rate, the render
//    thread's busy share (its cycle time over the wall time, read by the
//    worker) and the GPU's busy share (D3DKMT node running time, any vendor).
//  - Governor: steps the recorders down while the PC is GPU-bound and back up
//    when it is not, with a verdict window, a minimum dwell per stage and a
//    longer dwell after a bounce (step up, then down again soon after).
//  - Stage settings: which exact path each stage uses (all already exist and
//    are switched at run time by the kill switch and bench modes 28/29).
#pragma once

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <vector>

namespace perfgov {

// ---------------------------------------------------------------------------
// Frame sampler (render thread)
// ---------------------------------------------------------------------------
constexpr uint32_t kRing = 4096;        // frame intervals kept (> 10 s at 400 fps)
float g_ring[kRing];                    // ms; written by the sampled thread only
std::atomic<uint64_t> g_frames{0};      // main collect calls counted (frames)
std::atomic<DWORD> g_tid{0};            // the thread of the last main call (a culling pool thread)
std::atomic<uint32_t> g_maxCount{0};    // largest collection count this window
std::atomic<uint32_t> g_mainCount{0};   // largest of the previous window (0: none yet)
std::atomic<int> g_views{-1};           // shading-model-0 views of the last main call
std::atomic<int> g_pairs{-1};           // focus/peripheral pairs found in it
std::atomic<uint64_t> g_otherThread{0}; // main calls on a different thread than the previous one (diagnostic)
std::atomic<int64_t> g_lastQpc{0};      // QPC of the last main call
double g_qpcToMs = 0;                   // set by Init

inline void Init() {
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  g_qpcToMs = 1000.0 / static_cast<double>(f.QuadPart);
}

// Collect hook, after the original returned. count = collections in the call,
// views/pairs = Classify's result (-1 when the call was not classified). True: counted as a frame.
inline bool OnCollect(uint32_t count, int views, int pairs, int64_t qpc) {
  if (count < 4) return false;
  uint32_t m = g_maxCount.load(std::memory_order_relaxed);
  while (count > m && !g_maxCount.compare_exchange_weak(m, count, std::memory_order_relaxed)) {
  }
  // The frame's main call: at least half the largest call of the last window
  // (MFD or mirror views, if DCS ever collects them in their own call, are
  // far smaller and do not count as frames).
  const uint32_t main = g_mainCount.load(std::memory_order_relaxed);
  if (main && count * 2 < main) return false;
  const DWORD tid = GetCurrentThreadId();
  if (g_tid.exchange(tid, std::memory_order_relaxed) != tid) g_otherThread.fetch_add(1, std::memory_order_relaxed);
  const int64_t prev = g_lastQpc.exchange(qpc, std::memory_order_relaxed);
  const float ms = prev && qpc > prev && g_qpcToMs > 0 ? static_cast<float>((qpc - prev) * g_qpcToMs) : -1.0f;
  const uint64_t n = g_frames.fetch_add(1, std::memory_order_acq_rel);
  g_ring[n % kRing] = ms;
  g_views.store(views, std::memory_order_relaxed);
  g_pairs.store(pairs, std::memory_order_relaxed);
  return true;
}

// Worker: start of a new main-call window (every 10 s): the largest count of
// the closing window becomes the main-call size.
inline void RollWindow() {
  const uint32_t m = g_maxCount.exchange(0, std::memory_order_relaxed);
  if (m) g_mainCount.store(m, std::memory_order_relaxed);
}

// Worker: the intervals of frames [from, to) (at most kRing - 64 of the
// newest; negative entries = first frame after a thread change, skipped).
template <class Out>
inline uint64_t ReadIntervals(uint64_t from, Out& out) {
  const uint64_t to = g_frames.load(std::memory_order_acquire);
  if (to - from > kRing - 64) from = to - (kRing - 64);
  for (uint64_t k = from; k < to; ++k) {
    const float v = g_ring[k % kRing];
    if (v > 0) out.push_back(v);
  }
  return to;
}

// ---------------------------------------------------------------------------
// Detector
// ---------------------------------------------------------------------------
// kFar (cadence only, feature-health item 3): DCS's GPU per frame is far above the next cadence's frame, so no exact
// stage can reach it; counted with kCpu / kCapped as "no reason to step down" (the governor holds or returns to stage 0).
enum Verdict : int { kNone = 0, kCpu = 1, kGpu = 2, kMixed = 3, kCapped = 4, kFar = 5 };

inline const char* VerdictName(int v) {
  switch (v) {
    case kCpu: return "CPU";
    case kGpu: return "GPU";
    case kMixed: return "mixed";
    case kCapped: return "capped";
    case kFar: return "out of reach";
    default: return "none";
  }
}

struct Thresholds {
  int gpuBusyPct = 92;     // GPU at or above: the GPU is full
  int renderIdlePct = 85;  // render thread at or below: it waits (for the GPU or the runtime)
  int cpuBusyPct = 92;     // render thread at or above: it is the limit
  int gpuFreePct = 80;     // GPU below: it has headroom (CPU, another thread or a frame cap limits)
  // GPU at or above: GPU-bound whatever the render thread's busy share. Live
  // (2026-10-11, 5090, airfield F2, ~67 fps): GPU 98-100% with the render
  // thread 93% busy: a thread waiting for the GPU inside the driver or the
  // runtime may spin, and spinning counts as busy. The governor's fps trial
  // reverts a step that does not pay off, so this verdict may be bold.
  int gpuFullPct = 98;
  int minFrames = 3;       // fewer frames in the second: no verdict (loading, menus)
};

// One second: frames counted, render-thread busy and GPU busy in percent
// (gpu < 0 = unknown).
struct Second {
  uint32_t frames = 0;
  double renderPct = -1;
  double gpuPct = -1;
};

inline Verdict Classify(const Second& s, const Thresholds& t) {
  if (s.frames < static_cast<uint32_t>(t.minFrames) || s.renderPct < 0) return kNone;
  const double rt = s.renderPct, gpu = s.gpuPct;
  if (gpu < 0) return rt >= t.cpuBusyPct ? kCpu : kNone;  // no GPU reading: only a full render thread is clear
  if (gpu >= t.gpuFullPct) return kGpu;
  if (gpu >= t.gpuBusyPct && rt <= t.renderIdlePct) return kGpu;
  if (rt >= t.cpuBusyPct && gpu < t.gpuBusyPct) return kCpu;
  if (gpu < t.gpuFreePct) return rt > t.renderIdlePct ? kCpu : kCapped;
  return kMixed;
}

// ---------------------------------------------------------------------------
// Frame-rate cap (field 2026-10-11: 5080 + Virtual Desktop at 90 Hz with SSW
// ran at exactly 30.0 fps = 90/3 with the GPU at 67-75%; every A/B then reads
// "+0.03%", and an fps trial cannot show anything). A cap is a steady median
// frame time at 1000 * N / Hz for a common headset rate (N = 1..4): the
// runtime releases frames on its vsync multiples. No OpenXR call that tells the
// display refresh is hooked in production: the app passes the rate it measured
// at launch (HeadsetHzFrom below), and only fractions of that one are caps
// then. Unknown (DCS not started by the app, no measurement): the common rates
// cover the headsets in the field, and an uncapped rate near one of their
// fractions can be taken for a cap (20261216-1513: 54-60 fps at 90 Hz read as
// 120 Hz / 2 for ten minutes).
// ---------------------------------------------------------------------------
struct Cap {
  double fps = 0;  // 0 = not capped
  int hz = 0, div = 0;
  bool operator==(const Cap& o) const { return hz == o.hz && div == o.div; }
};

// The order breaks ties (30 = 90/3 before 120/4). 60 Hz is left out: 60 fps is 120/2 far more often.
constexpr int kCapRates[] = {90, 72, 80, 120, 144, 75};

int g_headsetHz = 0;  // the headset's refresh rate the app measured at launch (perf_mon.h ReadHeadsetHz; 0: unknown)

// The headset's refresh rate from the app's launch variable ("90", "72.4"): the common rate within 1.5 % (the compositor's
// measured rate is a little off the nominal one), else the rounded value; 0 = unknown (not set, not a number, not 50-240).
inline int HeadsetHzFrom(const wchar_t* text) {
  if (!text || !*text) return 0;
  wchar_t* end = nullptr;
  const double hz = wcstod(text, &end);
  if (end == text || *end || !(hz >= 50 && hz <= 240)) return 0;
  for (int r : kCapRates)
    if (hz >= r * 0.985 && hz <= r * 1.015) return r;
  return static_cast<int>(hz + 0.5);
}

// headsetHz: the headset's known refresh rate (0: unknown, every common rate is tried).
// Frame intervals (ms) of a window. Capped when at least minFrames, the
// interquartile range within iqrPct of the median, the median's rate within
// tolPct of Hz/N and the mean rate within 2 * tolPct (a long tail is not a
// cap). The smallest N matches first.
inline Cap DetectCap(std::vector<float> iv, double tolPct = 1.5, double iqrPct = 8.0, size_t minFrames = 20,
                     int headsetHz = 0) {
  Cap c;
  if (iv.size() < minFrames) return c;
  double sum = 0;
  for (float v : iv) sum += v;
  std::sort(iv.begin(), iv.end());
  const double p25 = iv[iv.size() / 4], p50 = iv[iv.size() / 2], p75 = iv[(iv.size() * 3) / 4];
  if (p50 <= 0 || sum <= 0 || 100.0 * (p75 - p25) / p50 > iqrPct) return c;
  const double fpsMed = 1000.0 / p50, fpsMean = 1000.0 * iv.size() / sum;
  const int* rates = headsetHz > 0 ? &headsetHz : kCapRates;
  const int rateCount = headsetHz > 0 ? 1 : static_cast<int>(sizeof(kCapRates) / sizeof(kCapRates[0]));
  for (int n = 1; n <= 4; ++n)
    for (int i = 0; i < rateCount; ++i) {
      const int hz = rates[i];
      const double f = static_cast<double>(hz) / n;
      const double errMed = 100.0 * (fpsMed > f ? fpsMed - f : f - fpsMed) / f;
      const double errMean = 100.0 * (fpsMean > f ? fpsMean - f : f - fpsMean) / f;
      if (errMed <= tolPct && errMean <= 2 * tolPct) {
        c.fps = f;
        c.hz = hz;
        c.div = n;
        return c;
      }
    }
  return c;
}

// ---------------------------------------------------------------------------
// Frame-generation / reprojection cadence (a cap at refresh/N with N >= 2: OpenXR frame generation at 3X / 2X, SSW,
// smart smoothing). The GPU's busy share is padded by the cadence (3X at 90 Hz: a 33.3 ms frame with ~22 ms of DCS's
// GPU work reads 62-71 % busy: never "GPU"), and fps cannot move, so neither Classify nor an fps trial sees anything
// (REEVAL 2026-12-03 3.2). What can change the cadence is DCS's GPU time per frame against the frame time of the next
// faster cadence (refresh/(N-1)). One verdict per second:
//   kCpu    the render thread's ms per DCS frame >= renderPct % of the next cadence's frame time (30 fps at 90 Hz:
//           >= 18.9 ms of 22.2): no headroom for the work a step down moves onto it (EXACT, GROUND: +0.3..+1.9 ms).
//           Judged per frame like the GPU, not as a busy share of the wall time, which the cap pads as it pads the
//           GPU's (fable audit 2026-12-05 #4: 17.3 ms at 30 fps reads 52 % busy; perf-ground session B, F-14B ramp
//           at 3X: 21.5-22.2 ms per frame at 64-66 % busy, read as headroom before).
//   kGpu    DCS's GPU ms per frame >= gpuPct % of the next cadence's frame time (30 fps at 90 Hz: >= 20.0 ms of 22.2)
//   kCapped DCS's GPU ms per frame < freePct % of it (headroom: back up)
//   kMixed  between
//   kFar    DCS's GPU ms per frame > reachPct % of it (feature-health item 3, B4: Kola night at 90/2, 15.3-18.8 ms against
//           the 11.1 ms of 90/1; the exact stages give ~0.3 ms, so 4-8 ms are out of reach). Before it the governor went
//           down to stage 2 anyway (+3.4 ms of render thread, 7.7 -> 11.1 ms), the full render thread then sent it back
//           up: 8 stage changes in 100 s with fps fixed at 45. Now such a second is no reason to step down: stage 0 is
//           held (or returned to). A full render thread still reads kCpu (it holds the stage too). Hysteresis (CadenceReach): once out of reach, the
//           target counts as reachable again only at <= reachPct - kReachBandPct % (100 % with the default 105), so a
//           scene sitting at the edge does not flap between the two verdicts.
// The governor then steps only through the exact stages (1, 2: helper lists; the same images, perf-ground 2026-12-03
// session B: G-buffer + cascade GPU -0.31 ms, OFXR GPU per frame -0.12 ms on an F-4E ramp at 3X), without fps trials.
// ---------------------------------------------------------------------------
struct CadenceThresholds {
  int gpuPct = 90;         // 0: off (a cap holds the stage, as before)
  int freePct = 80;
  int renderPct = 85;      // render thread ms per DCS frame, % of the next cadence's frame (0: the render thread not judged)
  int reachPct = 105;      // DCS's GPU ms per frame above this % of it: out of reach, stage 0 held (0: off, as before)
};
constexpr int kReachBandPct = 5;  // hysteresis: out of reach until DCS's GPU ms <= (reachPct - this) % of the frame
// The out-of-reach state across seconds (the hysteresis). Cleared when a cadence starts.
struct CadenceReach {
  bool out = false;
  void Clear() { out = false; }
};
constexpr int kCadenceMaxStage = 2;  // stage 3 (recorders paused) moves whole passes onto the render thread: not here
inline double CadenceBudgetMs(const Cap& c) { return c.div >= 2 && c.hz > 0 ? 1000.0 * (c.div - 1) / c.hz : 0.0; }

// One second's frame intervals on a refresh's vsync grid (REVIEW_R1 round 2). OFXR's adaptive cadence moves between 2X
// and 3X within seconds: the 5-s cap window (CapTracker) then spans both rates and is no cap for seconds at a time,
// which ended the cadence and restarted the governor's window every 4-10 s (live 2026-12-04 03:34, 72 Hz: "cadence
// 24.0 fps" x5, "36.0 fps" x3, "no longer capped" x8 in two minutes, never a verdict). A second belongs to the cadence
// when most of its intervals sit on k vsyncs (k = 2..4) of that refresh, whatever the mix of k, and its frame rate is
// at most refresh/2 (a free-running 50 fps at 90 Hz has 20-ms frames near 2 vsyncs, but is no cadence).
struct CadenceSecond {
  int hz = 0;      // the refresh sampled against (0: not sampled)
  int frames = 0;  // intervals in the second
  int onGrid = 0;  // of them within kCadenceGridTol vsyncs of k = 2..4 vsyncs
  int div = 0;     // the slowest k holding at least a quarter of the intervals (0: none)
  double fps = 0;  // frames over the intervals' sum
};
constexpr double kCadenceGridTol = 0.3;  // vsyncs (72 Hz: 4.2 ms, 90 Hz: 3.3 ms; the k grid is 1 vsync apart)
constexpr double kCadenceShare = 0.6;    // on-grid share for a cadence second
inline CadenceSecond SampleCadence(const std::vector<float>& iv, int hz) {
  CadenceSecond c;
  c.hz = hz;
  if (hz <= 0) return c;
  int perK[5] = {};
  double sum = 0;
  for (float v : iv) {
    if (v <= 0) continue;
    ++c.frames;
    sum += v;
    const double slots = v * hz / 1000.0;
    const int k = static_cast<int>(slots + 0.5);
    if (k < 2 || k > 4 || (slots > k ? slots - k : k - slots) > kCadenceGridTol) continue;
    ++c.onGrid;
    ++perK[k];
  }
  for (int k = 4; k >= 2 && !c.div; --k)
    if (perK[k] * 4 >= c.frames && perK[k] > 0) c.div = k;
  c.fps = sum > 0 ? 1000.0 * c.frames / sum : 0;
  return c;
}
inline bool CadenceLike(const CadenceSecond& c, int hz) {
  return hz > 0 && c.hz == hz && c.frames >= 3 && c.div >= 2 && c.onGrid >= kCadenceShare * c.frames &&
         c.fps <= 1.04 * hz / 2;
}

// The frame-generation cadence as one regime with hysteresis (REVIEW_R1 round 2). It starts on a steady cap at
// refresh/N, N >= 2 (CapTracker, as before), and then lasts while the seconds stay on that refresh's grid at any mix of
// 2X..4X (CadenceLike) or the cap says refresh/N again; exitSec seconds in a row off the grid end it (short blips: a
// loading hitch, a second between rates, keep it). A steady cap at refresh/1 or at another refresh ends it at once (a
// real change). The budget is the frame of the next faster cadence below the slowest division seen in the last
// refHoldSec: hunting 2X/3X is judged against the 2X frame in every second (can DCS hold 2X?), steady 3X likewise,
// steady 2X against refresh/1 as before.
enum RegimeEvent : int { kRegNone = 0, kRegEnter, kRegSlow, kRegExit };
struct CadenceRegimeConfig {
  int exitSec = 5;
  int refHoldSec = 20;
};
struct CadenceRegime {
  bool active = false;
  int hz = 0;
  int slow = 0;         // the slowest division of the last refHoldSec (budget = refresh/(slow-1))
  int prevSlow = 0;     // before the last kRegSlow (for the log)
  bool inSec = false;   // this second belongs to the cadence (else no verdict for it)
  int miss = 0;         // seconds in a row off the grid
  double seen[5] = {};  // per division 2..4: the last second it was seen
  // REVIEW_R3 #6: the refresh of the regime a governor pause ended (0: none). The first second judged after the pause
  // re-enters on it when that second is on its grid (CadenceLike), mixed 2X / 3X included, instead of waiting for a
  // steady 5-s cap (hunting OFXR may give none for a while, and fps trials judged meanwhile: REVIEW_R1 #7). Any other
  // first second forgets it: the strict entry, as at the session's start.
  int resumeHz = 0;
  void Clear() { *this = CadenceRegime(); }
  // A governor pause (perf_mon.h GovIdle, every paused second): the regime ends, its refresh is kept for the resume.
  void Pause() {
    const int h = active ? hz : resumeHz;
    Clear();
    resumeHz = h;
  }
  Cap BudgetCap() const {
    Cap c;
    if (!active || slow < 2) return c;
    c.hz = hz;
    c.div = slow;
    c.fps = static_cast<double>(hz) / slow;
    return c;
  }
  // cap: this second's steady cap (fps 0 = none), cs: its intervals sampled on the regime's refresh (or the cap's).
  RegimeEvent Update(const Cap& cap, const CadenceSecond& cs, double t, const CadenceRegimeConfig& rc) {
    const bool strict = cap.fps > 0 && cap.div >= 2 && cap.div <= 4;
    if (active && cap.fps > 0 && (cap.div < 2 || cap.hz != hz)) {
      Clear();  // a steady cap at refresh/1 or at another refresh: a real change
      if (!strict) return kRegExit;
    }
    if (!active) {
      const int resume = resumeHz;
      resumeHz = 0;  // (only the first second after a pause)
      if (!strict) {
        if (!(resume > 0 && cap.fps <= 0 && CadenceLike(cs, resume))) return kRegNone;
        active = true;  // REVIEW_R3 #6: back on the paused regime's grid
        hz = resume;
        slow = prevSlow = cs.div;
        seen[cs.div] = t;
        inSec = true;
        miss = 0;
        return kRegEnter;
      }
      active = true;
      hz = cap.hz;
      slow = prevSlow = cap.div;
      if (CadenceLike(cs, hz) && cs.div > slow) slow = prevSlow = cs.div;
      seen[cap.div] = t;
      if (CadenceLike(cs, hz)) seen[cs.div] = t;
      inSec = true;
      miss = 0;
      return kRegEnter;
    }
    int div = CadenceLike(cs, hz) ? cs.div : 0;
    if (strict && cap.div > div) div = cap.div;
    if (div < 2) {
      inSec = false;
      if (++miss >= (rc.exitSec < 1 ? 1 : rc.exitSec)) {
        Clear();
        return kRegExit;
      }
      return kRegNone;
    }
    inSec = true;
    miss = 0;
    seen[div] = t;
    int s = div;
    for (int k = 4; k > s; --k)
      if (seen[k] > 0 && t - seen[k] <= rc.refHoldSec) s = k;
    if (s != slow) {
      prevSlow = slow;
      slow = s;
      return kRegSlow;
    }
    return kRegNone;
  }
};
// gpuPct: DCS's own GPU busy share (else the adapter's), renderPct: the render thread's busy share, fps: the second's
// frame rate; *gpuMs / *renderMs = DCS's GPU / the render thread's ms per frame (-1 unknown). kNone without a reading or
// outside a cadence.
// reach: the out-of-reach state (nullptr: no hysteresis, the entry edge reachPct alone).
inline Verdict ClassifyCadence(double fps, double renderPct, double gpuPct, const Cap& cap, const CadenceThresholds& t,
                               double* gpuMs = nullptr, double* renderMs = nullptr, CadenceReach* reach = nullptr) {
  if (gpuMs) *gpuMs = -1;
  if (renderMs) *renderMs = -1;
  const double budget = CadenceBudgetMs(cap);
  if (t.gpuPct <= 0 || budget <= 0 || fps < 3 || renderPct < 0 || gpuPct < 0) return kNone;
  const double ms = gpuPct / 100.0 * 1000.0 / fps;
  const double rtMs = renderPct / 100.0 * 1000.0 / fps;
  if (gpuMs) *gpuMs = ms;
  if (renderMs) *renderMs = rtMs;
  // The reach state first (its hysteresis follows every judged second), then the render thread (a full one reads CPU
  // as before; both hold the stage), then reach.
  bool beyond = false;
  if (t.reachPct > 0) {
    const bool wasOut = reach && reach->out;
    const int edge = wasOut ? (t.reachPct > kReachBandPct ? t.reachPct - kReachBandPct : 0) : t.reachPct;
    beyond = ms > edge / 100.0 * budget;
    if (reach) reach->out = beyond;
  }
  if (t.renderPct > 0 && rtMs >= t.renderPct / 100.0 * budget) return kCpu;
  if (beyond) return kFar;
  if (ms >= t.gpuPct / 100.0 * budget) return kGpu;
  if (ms < t.freePct / 100.0 * budget) return kCapped;
  return kMixed;
}

// A plateau is a cap only while the render thread or the GPU waits. With the render thread at or above cpuBusyPct
// and the GPU at or above gpuFreePct both are working: the frame rate is DCS's own limit sitting near refresh/N by
// chance (GitHub #27, AMD at 72 Hz: "capped" at 60 = 120/2, 45 = 90/2 and 26.7 = 80/3 with the render thread
// 96-98% busy and the GPU 88-100%; the governor then held for seconds). Unknown readings (< 0) do not refute a cap.
inline bool CapPlausible(double renderPct, double gpuPct, const Thresholds& t) {
  return !(renderPct >= t.cpuBusyPct && gpuPct >= t.gpuFreePct);
}

// The last `seconds` seconds of intervals (one Add per second): the cap of
// that rolling window. A change of cap shows within `seconds` (the window
// spanning both rates is not steady: no cap meanwhile).
struct CapTracker {
  static constexpr int kMax = 16;
  std::vector<float> sec[kMax];
  int head = 0, filled = 0, seconds = 5;
  int headsetHz = 0;  // DetectCap's (0: unknown)
  Cap last;
  void Add(const std::vector<float>& thisSecond) {
    sec[head] = thisSecond;
    head = (head + 1) % seconds;
    if (filled < seconds) ++filled;
    std::vector<float> all;
    for (int i = 0; i < filled; ++i) all.insert(all.end(), sec[i].begin(), sec[i].end());
    last = filled >= (seconds + 1) / 2 ? DetectCap(all, 1.5, 8.0, 20, headsetHz) : Cap();
  }
  void Clear() {
    filled = head = 0;
    last = Cap();
  }
};

// ---------------------------------------------------------------------------
// Stages
// ---------------------------------------------------------------------------
//   0  as configured
//   1  shadow recorder helper lists only on cascade 3 (Split & 0x8; R26 9.2a: -0.10 ms GPU)
//   2  no helper lists: shadow Split 0, G-buffer Helpers 0 (one list per job)
//   3  both recorders paused: DCS draws shadows and the G-buffer itself (stock)
// Every stage is a path the recorders already run (ini values, kill switch);
// the image is the same in all of them.
constexpr int kStages = 4;

struct StageSettings {
  uint32_t shadowSplit;
  uint32_t gbHelpers;
  bool pause;
  bool operator==(const StageSettings& o) const {
    return shadowSplit == o.shadowSplit && gbHelpers == o.gbHelpers && pause == o.pause;
  }
};

inline StageSettings ForStage(int stage, uint32_t cfgSplit, uint32_t cfgGbHelpers) {
  StageSettings s{cfgSplit & 0xf, cfgGbHelpers, false};
  if (stage >= 1) s.shadowSplit &= 0x8;
  if (stage >= 2) {
    s.shadowSplit = 0;
    s.gbHelpers = 0;
  }
  if (stage >= 3) s.pause = true;
  return s;
}

// What a stage changes for the recorders that can run: a stage is usable
// when its effective settings differ from the previous usable stage's (so
// every step does something). shadowOn / gbOn = that recorder is configured
// and not latched. Bit k = stage k usable; bit 0 always.
inline uint32_t UsableStages(bool shadowOn, bool gbOn, uint32_t cfgSplit, uint32_t cfgGbHelpers) {
  uint32_t mask = 1;
  if (!shadowOn && !gbOn) return mask;
  auto eff = [&](int st) {
    StageSettings s = ForStage(st, cfgSplit, cfgGbHelpers);
    if (!shadowOn) s.shadowSplit = 0;
    if (!gbOn) s.gbHelpers = 0;
    return s;
  };
  StageSettings prev = eff(0);
  for (int st = 1; st < kStages; ++st) {
    const StageSettings s = eff(st);
    if (!(s == prev)) {
      mask |= 1u << st;
      prev = s;
    }
  }
  return mask;
}

// ---------------------------------------------------------------------------
// Governor (worker, one Tick per second)
// ---------------------------------------------------------------------------
struct GovConfig {
  bool enabled = true;
  int windowSec = 8;     // verdicts considered
  int needSec = 6;       // of them GPU-bound (step down) or not GPU-bound (step up)
  int dwellSec = 10;     // minimum time in a stage before the next step
  int maxDwellSec = 320; // longest up-dwell after repeated bounces
  int bounceSec = 60;    // a step down this soon after a step up from the same stage is a bounce
  // fps proof: every step is a paired trial (A-B-A). A = the trialSec before
  // the step, B = trialSec at the new stage (after trialSettleSec), then the
  // old stage again for recheckSec (after the settle): A'. The reference for
  // B is A and A' interpolated to B's middle, so a scene that drifts linearly
  // (fps rising or falling on its own) does not decide the trial. A step
  // down is kept (the new stage set again) only when B beats the reference
  // by more than minGainPct; a step up is reverted when B is below it by
  // more than minGainPct. A reverted step blocks its target stage for
  // revertBackoffSec, doubling per revert up to maxRevertBackoffSec.
  // recheckSec 0 = plain before/after. Live (airfield, 5090): fps moves
  // +-3% from one 10-s window to the next; 20-s means and the A-B-A
  // reference bring that well under 2%. Pausing the recorders moves their
  // work back to the render thread: near the CPU limit that costs more fps
  // than the GPU time it saves, and the trial catches it.
  double minGainPct = 2.0;
  int trialSettleSec = 2;
  int trialSec = 20;
  int recheckSec = 10;
  int revertBackoffSec = 300;
  int maxRevertBackoffSec = 3600;
  int unsteadySec = 60;  // an unsteady trial's stage waits this long, doubling per unsteady trial of it (to maxRevertBackoffSec)
  bool trials = true;    // false: steps by the verdicts alone (a cadence: fps cannot move; only exact stages usable)
};

// What the last Tick did (for the log).
enum GovEvent : int {
  kEvNone = 0,
  kEvDown,          // stepped down (a trial starts when there is an fps baseline)
  kEvUp,            // stepped up (likewise)
  kEvUnusable,      // the stage stopped applying: moved at once, no trial
  kEvKept,          // a trial ended and the step stays
  kEvInconclusive,  // a trial ended without enough fps seconds: the step stays
  kEvRevertDown,    // a step down did not raise fps: back up, its stage blocked
  kEvRevertUp,      // a step up lowered fps: back down, its stage blocked
  kEvRecheck,       // B measured: back to the old stage for the A' window (temporary)
  kEvUnsteady,      // A and A' disagree (the scene changed during the trial): no verdict; a step down is
                    // undone, a step up (toward the configuration) stays; its stage waits unsteadySec
  kEvMission,       // a mission change reverted a step down that no fps trial proved (MissionChange)
};

struct Governor {
  int stage = 0;
  int window[64] = {};
  int filled = 0, head = 0;
  double lastChange = -1e18;
  double upDwell[kStages] = {};  // per stage: dwell before stepping up from it (0 = dwellSec)
  double lastUpAt = -1e18;
  int lastUpFrom = -1;
  int bounces = 0;
  // fps history (one entry per Tick; < 0 = no frames that second).
  double fpsT[128] = {}, fpsV[128] = {};
  int fpsN = 0;
  // The running trial: phase 1 = measuring B at trialTo, 2 = measuring A' at trialFrom.
  bool trial = false;
  int trialPhase = 0;
  int trialFrom = 0, trialTo = 0;
  double trialT0 = 0, trialT1 = 0, trialBase = 0, trialAfter = 0;
  double evRecheck = 0;  // A' of the last decided trial (0 = none)
  // Reverts: per target stage, blocked until, and the next back-off.
  double blockedUntil[kStages] = {};
  double backoff[kStages] = {};
  double unsteadyBackoff[kStages] = {};  // next wait after an unsteady trial (0 = unsteadySec)
  int reverts = 0;
  // Last decision (for the log).
  int lastGpu = 0, lastFree = 0, lastN = 0;
  GovEvent lastEvent = kEvNone;
  double evFpsBefore = 0, evFpsAfter = 0, evBlockSec = 0;
  int evStage = 0;  // the stage a trial or revert was about
  int evWaitStage = 0;  // kEvUnsteady: the stage that waits
  // The stage below the step(s) down in force that no fps trial has proven (a trial running, ended without enough
  // fps seconds, or never started for want of a baseline); -1 = none. A mission change reverts to it (MissionChange):
  // a step taken for another scene must not stay unproven into the next mission (GitHub #27 context).
  int unprovenFrom = -1;
  void SettleUnproven() {
    if (unprovenFrom >= 0 && stage <= unprovenFrom) unprovenFrom = -1;
  }

  void Clear() {
    filled = head = 0;
  }
  // Clears the window, the fps history and any trial, and restarts the dwell
  // timer (kill switch, bench, nothing to govern). Blocks stay.
  void Reset(double now) {
    Clear();
    fpsN = 0;
    trial = false;
    lastChange = now;
  }
  double UpDwell(const GovConfig& c, int st) const {
    const double d = upDwell[st];
    return d > 0 ? d : static_cast<double>(c.dwellSec);
  }
  bool Blocked(int st, double now) const { return now < blockedUntil[st]; }
  // Mean fps of the seconds with t in (t0, t1]; n = how many had frames.
  double MeanFps(double t0, double t1, int* n) const {
    double sum = 0;
    int k = 0;
    const int first = fpsN > 128 ? fpsN - 128 : 0;
    for (int i = first; i < fpsN; ++i) {
      const double t = fpsT[i % 128], v = fpsV[i % 128];
      if (t <= t0 || t > t1 || v < 0) continue;
      sum += v;
      ++k;
    }
    *n = k;
    return k ? sum / k : 0;
  }
  // A trial for the step from -> to at now, when at least half of the
  // trialSec seconds before it had frames (else the step is verdict-only).
  void StartTrial(const GovConfig& c, int from, int to, double now) {
    int n = 0;
    const double base = MeanFps(now - c.trialSec - 0.5, now, &n);
    trial = c.trials && n * 2 >= c.trialSec && base > 0;
    trialPhase = 1;
    trialFrom = from;
    trialTo = to;
    trialT0 = now;
    trialBase = base;
    if (to > from) {
      if (unprovenFrom < 0) unprovenFrom = from;  // the lowest unproven base is kept
    } else if (unprovenFrom >= 0 && to <= unprovenFrom) {
      unprovenFrom = -1;
    }
  }
  // A mission load, slot change or the simulation stopping: an unproven step down goes back to the stage below it,
  // and a running trial is dropped (its fps windows span two scenes). Returns the stage change (-1 or 0).
  int MissionChange(double now) {
    lastEvent = kEvNone;
    const bool hadTrial = trial;
    trial = false;
    trialPhase = 0;
    if (unprovenFrom < 0 || stage <= unprovenFrom) {
      unprovenFrom = -1;
      if (hadTrial) lastChange = now, Clear();
      return 0;
    }
    evStage = stage;
    stage = unprovenFrom;
    unprovenFrom = -1;
    lastChange = now;
    Clear();
    lastEvent = kEvMission;
    return -1;
  }
  void Block(const GovConfig& c, int st, double now) {
    double b = backoff[st] > 0 ? backoff[st] : static_cast<double>(c.revertBackoffSec);
    if (b > c.maxRevertBackoffSec) b = c.maxRevertBackoffSec;
    blockedUntil[st] = now + b;
    evBlockSec = b;
    backoff[st] = b * 2 > c.maxRevertBackoffSec ? c.maxRevertBackoffSec : b * 2;
    ++reverts;
  }
  // The end of a trial: B (trialAfter) against the reference. The stage is
  // trialFrom when `atFrom` (after the A' window), else trialTo. Returns the
  // stage change it makes (+1 down, -1 up, 0 none).
  int Decide(const GovConfig& c, double now, double ref, bool down, bool atFrom) {
    trial = false;
    trialPhase = 0;
    evFpsBefore = ref;
    evFpsAfter = trialAfter;
    evStage = trialTo;
    const double gain = ref > 0 ? 100.0 * (trialAfter / ref - 1.0) : 0.0;
    const bool revert = down ? gain <= c.minGainPct : gain < -c.minGainPct;
    const int was = stage;
    lastChange = now;
    Clear();
    unsteadyBackoff[trialTo] = unsteadyBackoff[trialFrom] = 0;  // a decisive trial: the scene was steady
    if (!revert) {
      if (down) backoff[trialTo] = 0;  // a kept step down forgets the stage's earlier reverts
      stage = trialTo;
      lastEvent = kEvKept;
      if (unprovenFrom == trialFrom) unprovenFrom = -1;  // this step is proven (an earlier unproven one stays)
    } else {
      Block(c, trialTo, now);
      stage = trialFrom;
      lastEvent = down ? kEvRevertDown : kEvRevertUp;
      if (down) lastUpFrom = -1;  // not a bounce: the stage is blocked instead
    }
    (void)atFrom;
    SettleUnproven();
    return stage > was ? +1 : stage < was ? -1 : 0;
  }
  // +1 = stepped down (to a later stage), -1 = stepped up, 0 = no change;
  // lastEvent says why. fps = this second's frame rate (< 0: no frames).
  // usable = UsableStages(...); a stage beyond it is left at once.
  int Tick(Verdict v, double fps, double now, const GovConfig& c, uint32_t usable) {
    lastEvent = kEvNone;
    fpsT[fpsN % 128] = now;
    fpsV[fpsN % 128] = fps;
    ++fpsN;
    const int w = c.windowSec < 1 ? 1 : c.windowSec > 64 ? 64 : c.windowSec;
    if (filled > w || head >= w) Clear();  // the window was shortened (ini)
    window[head] = v;
    head = (head + 1) % w;
    if (filled < w) ++filled;
    // Decay of a bounce penalty: a step up that held for bounceSec.
    if (lastUpFrom >= 0 && now - lastUpAt > c.bounceSec) {
      upDwell[lastUpFrom] = upDwell[lastUpFrom] > 2.0 * c.dwellSec ? upDwell[lastUpFrom] / 2 : 0;
      lastUpFrom = -1;
    }
    if (!c.enabled) return 0;
    // The current stage is no longer usable (a recorder latched, ini changed): to the nearest usable one below.
    if (stage > 0 && !(usable & (1u << stage))) {
      int to = stage - 1;
      while (to > 0 && !(usable & (1u << to))) --to;
      stage = to;
      lastChange = now;
      lastGpu = lastFree = lastN = 0;
      trial = false;
      lastEvent = kEvUnusable;
      Clear();
      SettleUnproven();
      return -1;
    }
    // A running trial decides first; no other step until it has.
    if (trial) {
      const bool down = trialTo > trialFrom;
      if (trialPhase == 1) {
        if (now < trialT0 + c.trialSettleSec + c.trialSec) return 0;
        int n = 0;
        trialAfter = MeanFps(trialT0 + c.trialSettleSec, now, &n);
        evFpsBefore = trialBase;
        evFpsAfter = trialAfter;
        evRecheck = 0;
        evStage = trialTo;
        if (n * 2 < c.trialSec || trialAfter <= 0) {
          trial = false;
          lastEvent = kEvInconclusive;
          return 0;
        }
        if (c.recheckSec > 0) {  // A': back to the old stage for a moment
          trialPhase = 2;
          trialT1 = now;
          stage = trialFrom;
          lastEvent = kEvRecheck;
          return down ? -1 : +1;
        }
        return Decide(c, now, trialBase, down, false);
      }
      if (now < trialT1 + c.trialSettleSec + c.recheckSec) return 0;
      int n = 0;
      const double again = MeanFps(trialT1 + c.trialSettleSec, now, &n);
      evRecheck = again;
      double ref = trialBase;
      if (n * 2 >= c.recheckSec && again > 0) {
        const double apart = 100.0 * (again > trialBase ? again / trialBase - 1.0 : trialBase / again - 1.0);
        if (apart > c.minGainPct) {
          // A and A' (the same stage) disagree by more than the gain sought: the scene changed (a loading dip,
          // a new view), it did not drift, and no reference is fair (live 2026-10-11: A 48 fps in a dip, B
          // 66.5, A' 66.1 had kept a step for +14.7% that was +0.6%). No verdict: a step down is undone (it
          // needs proof), a step up stays (back toward the configuration); that stage waits unsteadySec.
          trial = false;
          trialPhase = 0;
          evFpsBefore = trialBase;
          evFpsAfter = trialAfter;
          evStage = trialTo;
          const int was = stage;
          stage = down ? trialFrom : trialTo;
          const int waits = down ? trialTo : trialFrom;
          double b = unsteadyBackoff[waits] > 0 ? unsteadyBackoff[waits] : static_cast<double>(c.unsteadySec);
          if (b > c.maxRevertBackoffSec) b = c.maxRevertBackoffSec;
          blockedUntil[waits] = now + b;
          unsteadyBackoff[waits] = b * 2;  // a scene that keeps changing is retried ever more rarely
          evBlockSec = b;
          evWaitStage = waits;
          lastChange = now;
          Clear();
          SettleUnproven();
          lastEvent = kEvUnsteady;
          return stage > was ? +1 : stage < was ? -1 : 0;
        } else {
          // A at the middle of its window, B and A' likewise: ref = A..A' interpolated to B's middle.
          const double ta = trialT0 - c.trialSec / 2.0;
          const double tb = trialT0 + c.trialSettleSec + c.trialSec / 2.0;
          const double tc = trialT1 + c.trialSettleSec + c.recheckSec / 2.0;
          ref = trialBase + (again - trialBase) * (tb - ta) / (tc - ta);
        }
      }
      return Decide(c, now, ref, down, true);
    }
    int gpu = 0, free = 0;
    for (int i = 0; i < filled; ++i) {
      gpu += window[i] == kGpu;
      free += window[i] == kCpu || window[i] == kCapped || window[i] == kFar;
    }
    lastGpu = gpu;
    lastFree = free;
    lastN = filled;
    const int need = c.needSec < 1 ? 1 : c.needSec > w ? w : c.needSec;
    const double since = now - lastChange;
    if (gpu >= need && since >= c.dwellSec) {
      int to = stage + 1;
      while (to < kStages && !(usable & (1u << to))) ++to;
      if (to >= kStages || Blocked(to, now)) return 0;  // a blocked stage is not skipped over
      if (lastUpFrom == to && now - lastUpAt <= c.bounceSec) {
        const double d = UpDwell(c, to) * 2;
        upDwell[to] = d > c.maxDwellSec ? c.maxDwellSec : d;
        lastUpFrom = -1;
        ++bounces;
      }
      StartTrial(c, stage, to, now);
      stage = to;
      lastChange = now;
      Clear();
      lastEvent = kEvDown;
      return +1;
    }
    if (stage > 0 && free >= need && since >= UpDwell(c, stage)) {
      int to = stage - 1;
      while (to > 0 && !(usable & (1u << to))) --to;
      if (Blocked(to, now)) return 0;
      lastUpFrom = stage;
      lastUpAt = now;
      StartTrial(c, stage, to, now);
      stage = to;
      lastChange = now;
      Clear();
      lastEvent = kEvUp;
      return -1;
    }
    return 0;
  }
  // Without fps (no trials): the verdict-only governor.
  int Tick(Verdict v, double now, const GovConfig& c, uint32_t usable) { return Tick(v, -1.0, now, c, usable); }
};

}  // namespace perfgov
