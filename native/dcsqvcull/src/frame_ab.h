// Frame-block A/B ([Bench] FrameAb, final audit 2026-12-06 U_MISSED_WINS 4.2 T1 / T2, J_TEST_PROCESS 2): the payload
// alternates one lever by itself every N frames (N ON, G guard, N OFF, G guard; defaults 32 / 4 / 32 / 4) and keeps two
// accumulators per arm: the render thread's own CPU cycles per frame (QueryThreadCycleTime between two frame
// boundaries on that thread) and the top-level render passes' time per frame (pass_timing.h's hook, rdtsc around each
// top-level execute, the payload's per-pass callbacks included).
// The frame boundary is taken ON THE RENDER THREAD: at the first top-level pass after the main collect counted a new
// frame (perfgov::g_frames), before that pass runs; the lever is switched there too. Live DCS (2026-12-07 flight,
// quad views, FG on) runs the main collect on rotating worker threads, not on the render thread: a boundary taken in
// the collect hook changed thread every frame (every interval "bad") and saw every pass as foreign. The thread that
// takes the first boundary is the run's render thread; another thread's top-level pass takes over only after the
// render thread made no boundary for 2 s (a mission reload with a new render thread). Drift, the user, the governor and other processes
// fall on both arms alike at a scale of one second. One cycle = one pair; the first arm alternates per cycle (ON OFF,
// OFF ON, ...) so a linear drift cancels over two pairs. Guard frames (the first G of each arm) are not counted.
//
// Only for levers without warm state, without hysteresis and without an effect on frame-generation pacing (J 2).
// [D3D] RtLeanOff, bit by bit (main/frame_ab.inc kRtLeanHeld holds the unsafe ones at the key's value):
//   alternated, stateless per call (each call reads the flag and takes one path; nothing is kept between calls):
//     1 ownship scan prefetch, 2 masks-only draw path, 32 mask replay save, 64 texture-check prefetch,
//     256 pass name compare, 2048 DrawPre counters, 8192 mask replay reuse
//   alternated, a cache that OFF frames neither clear nor freeze in a wrong state (ON frames find it as they left it):
//     4 G-buffer probe VS memo (immutable entries, filled only in ON frames, never cleared), 16 table-write region
//     cache (per-thread regions; a stale one faults once and takes the checked path), 128 pass record cache (cleared
//     only where records leave the map)
//   alternated, but their cost moves to other threads (render-thread time cannot see it: a GO on rt for these needs a
//   process-CPU check): 512 command lists released by a pool worker, 1024 observer lanes (recorder threads too),
//   16384 log writer kick (the log writer thread)
//   HELD (never alternated): 8 G-buffer probe back-off (hysteresis: while set, BackoffNote is not called, the back-off
//     table freezes and every key re-probes in step at the first ON frame); 4096 texture-bind variant (a hook-slot
//     swap, not a flag)
// A/A mode (T2, the mandatory control): both arms apply the same value through the same switch path.
// Render-thread time (rt) sees only that thread; the pass column only the passes on the boundary thread (a pair whose
// passes ran on another thread is flagged passtid=other and its pass column does not count).
//
// This header holds the pure parts (the block scheduler, the per-frame runner, the pair ring, the statistics) and the
// few atomics the render-thread hooks read; main/frame_ab.inc drives it from the worker (start / stop, log, file).
// Off: pass_timing.h's hook pays one relaxed load per pass (g_active); nothing else runs.
// No heap use on the render thread at all (the ring is static); the worker starts a run only 10 s after the first 3D
// frame.
#pragma once

#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace frameab {

enum Arm : int { kOn = 0, kOff = 1 };  // ON = the lever on (the treatment), OFF = the base; diffs are ON - OFF
enum Lever : int { kLeverNone = 0, kLeverRtLeanOff = 1 };
enum Mode : int { kModeOff = 0, kModeAB = 1, kModeAA = 2 };

constexpr uint32_t kMinFrames = 4, kMaxFrames = 4096, kMinGuard = 1, kMaxGuard = 1024;

inline const char* LeverName(int lever) { return lever == kLeverRtLeanOff ? "RtLeanOff" : "none"; }
// [Bench] FrameAbLever: the lever's name (case-insensitive); unknown -> kLeverNone.
inline int ParseLever(const wchar_t* s) {
  if (!s || !*s) return kLeverNone;
  return _wcsicmp(s, L"RtLeanOff") == 0 ? kLeverRtLeanOff : kLeverNone;
}

// ---- the block scheduler (pure) -------------------------------------------------------------------------------------
// One slot per frame interval: the arm the interval runs under, whether it is counted (not a guard frame), whether it
// ends its pair. A cycle is [G guard + N counted] of its first arm, then [G guard + N counted] of the other arm.
struct Slot {
  int arm = kOn;
  bool counted = false;
  bool pairEnd = false;
  uint64_t cycle = 0;
};
struct Scheduler {
  uint32_t n = 32, g = 4;
  uint64_t cycle = 0;
  uint32_t pos = 0;
  void Reset(uint32_t frames, uint32_t guard) {
    n = (std::max)(kMinFrames, (std::min)(kMaxFrames, frames));
    g = (std::max)(kMinGuard, (std::min)(kMaxGuard, guard));  // at least one: the switch frame is never counted
    cycle = 0;
    pos = 0;
  }
  static int FirstArm(uint64_t c) { return (c & 1) ? kOff : kOn; }  // ON OFF | OFF ON | ON OFF ...
  uint32_t CycleFrames() const { return 2 * (n + g); }
  Slot Next() {
    const uint32_t half = g + n;
    const bool second = pos >= half;
    const uint32_t p = second ? pos - half : pos;
    Slot s;
    s.cycle = cycle;
    s.arm = second ? 1 - FirstArm(cycle) : FirstArm(cycle);
    s.counted = p >= g;
    s.pairEnd = second && p == half - 1;
    if (++pos == 2 * half) {
      pos = 0;
      ++cycle;
    }
    return s;
  }
};

// ---- the per-frame runner (pure: the caller hands it the thread id, its cycle count, the QPC and the pass ticks) ------
struct ArmAcc {
  uint32_t frames = 0;     // counted frames with a valid sample
  uint32_t bad = 0;        // counted frames without one (the thread changed, the cycle count went back)
  uint64_t rtCycles = 0;   // render-thread cycles over the counted frames
  uint64_t passTicks = 0;  // top-level pass TSC ticks over the counted frames
  int64_t qpc = 0;         // frame intervals (QPC ticks) over the counted frames
  int64_t qpcMax = 0;      // the longest counted interval (a hitch)
  uint32_t passForeign = 0;  // counted frames in which a top-level pass ran on another thread than the boundary
};
struct PairRec {
  uint64_t run = 0;
  uint64_t cycle = 0;
  int firstArm = kOn;
  ArmAcc a[2];  // [kOn], [kOff]
  int64_t endQpc = 0;
};
struct Runner {
  Scheduler sch;
  Slot cur;
  bool haveCur = false;
  ArmAcc acc[2];
  bool havePrev = false;
  uint32_t prevTid = 0;
  uint64_t prevCyc = 0;
  int64_t prevQpc = 0;
  void Reset(uint32_t frames, uint32_t guard) {
    sch.Reset(frames, guard);
    cur = Slot{};
    haveCur = false;
    acc[0] = acc[1] = ArmAcc{};
    havePrev = false;
    prevTid = 0;
    prevCyc = 0;
    prevQpc = 0;
  }
  // At a frame boundary: the interval that just ended goes to its slot's arm (if counted); a pair that ends there is
  // written to *out (*emitted = true). Returns the arm the next interval runs under (the caller applies it on a change).
  int OnFrame(uint32_t tid, uint64_t cyc, int64_t qpc, uint64_t passTicks, PairRec* out, bool* emitted,
              bool passForeign = false) {
    *emitted = false;
    if (haveCur && cur.counted) {
      ArmAcc& a = acc[cur.arm];
      if (passForeign) a.passForeign++;
      if (havePrev && tid == prevTid && cyc >= prevCyc && qpc > prevQpc) {
        a.frames++;
        a.rtCycles += cyc - prevCyc;
        a.passTicks += passTicks;
        a.qpc += qpc - prevQpc;
        a.qpcMax = (std::max)(a.qpcMax, qpc - prevQpc);
      } else {
        a.bad++;
      }
    }
    if (haveCur && cur.pairEnd) {
      out->cycle = cur.cycle;
      out->firstArm = Scheduler::FirstArm(cur.cycle);
      out->a[0] = acc[0];
      out->a[1] = acc[1];
      out->endQpc = qpc;
      *emitted = true;
      acc[0] = acc[1] = ArmAcc{};
    }
    havePrev = true;
    prevTid = tid;
    prevCyc = cyc;
    prevQpc = qpc;
    cur = sch.Next();
    haveCur = true;
    return cur.arm;
  }
};

// ---- the pair ring (single producer: the render thread; single consumer: the worker) ---------------------------------
constexpr uint32_t kRing = 1024;  // ~30 min of pairs at 42 fps
struct Ring {
  PairRec slots[kRing];
  std::atomic<uint32_t> head{0}, tail{0};
  std::atomic<uint64_t> dropped{0};
  bool Push(const PairRec& r) {
    const uint32_t h = head.load(std::memory_order_relaxed);
    if (h - tail.load(std::memory_order_acquire) >= kRing) {
      dropped.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    slots[h % kRing] = r;
    head.store(h + 1, std::memory_order_release);
    return true;
  }
  bool Pop(PairRec* r) {
    const uint32_t t = tail.load(std::memory_order_relaxed);
    if (t == head.load(std::memory_order_acquire)) return false;
    *r = slots[t % kRing];
    tail.store(t + 1, std::memory_order_release);
    return true;
  }
};

// ---- per-pair values and statistics (pure) ----------------------------------------------------------------------------
// One pair in ms per frame: [kOn], [kOff]; pass = -1 when the pass column was not taken.
struct PairMs {
  double rt[2] = {0, 0}, pass[2] = {-1, -1}, ft[2] = {0, 0}, ftMax[2] = {0, 0};
  uint32_t n[2] = {0, 0}, bad[2] = {0, 0};
  bool passOther = false;  // a pass ran on another thread in a counted frame: the pass column does not count
};
inline PairMs ToMs(const PairRec& r, double tscHz, double qpcToUs, bool passTaken) {
  PairMs m;
  m.passOther = r.a[0].passForeign || r.a[1].passForeign;
  for (int k = 0; k < 2; ++k) {
    const ArmAcc& a = r.a[k];
    m.n[k] = a.frames;
    m.bad[k] = a.bad;
    if (!a.frames) continue;
    const double f = static_cast<double>(a.frames);
    m.rt[k] = tscHz > 0 ? a.rtCycles / tscHz * 1000.0 / f : 0;
    m.pass[k] = passTaken && tscHz > 0 ? a.passTicks / tscHz * 1000.0 / f : -1;
    m.ft[k] = a.qpc * qpcToUs / 1000.0 / f;
    m.ftMax[k] = a.qpcMax * qpcToUs / 1000.0;
  }
  return m;
}
// A pair counts when each arm has at least half its frames and no hitch: the longest frame within hitch x the pair's
// mean frame time (the parser applies the run's median instead).
inline bool PairClean(const PairMs& m, uint32_t frames, double hitch) {
  const double ft = (m.ft[0] + m.ft[1]) / 2;
  return m.n[0] * 2 >= frames && m.n[1] * 2 >= frames && ft > 0 && m.ftMax[0] <= hitch * ft && m.ftMax[1] <= hitch * ft;
}

// Student's t quantiles, the tables of artifacts\tools-validity\ab_verdict.py (df beyond 30: the normal's).
inline double T975(size_t df) {
  static const double t[] = {0,     12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228,
                             2.201, 2.179,  2.160, 2.145, 2.131, 2.120, 2.110, 2.101, 2.093, 2.086};
  if (df == 0) return 0;
  if (df <= 20) return t[df];
  return df < 25 ? 2.086 : df < 30 ? 2.060 : df == 30 ? 2.042 : 1.960;
}
inline double T80(size_t df) {
  static const double t[] = {0,     1.376, 1.061, 0.978, 0.941, 0.920, 0.906, 0.896, 0.889, 0.883, 0.879,
                             0.876, 0.873, 0.870, 0.868, 0.866, 0.865, 0.863, 0.862, 0.861, 0.860};
  if (df == 0) return 0;
  if (df <= 20) return t[df];
  return df < 25 ? 0.860 : df < 30 ? 0.856 : df == 30 ? 0.854 : 0.842;
}

struct Summary {
  size_t n = 0;
  double mean = 0, sd = 0, lo = 0, hi = 0, mde = 0;
  size_t neg = 0, pos = 0;
};
// d = per-pair (or per-batch) ON - OFF; 95 % CI = mean +- t(0.975, n-1) sd / sqrt(n), MDE (80 % power) =
// (t(0.975) + t(0.80)) sd / sqrt(n), as ab_verdict.py.
inline Summary Summarize(const std::vector<double>& d) {
  Summary s;
  s.n = d.size();
  if (!s.n) return s;
  for (double x : d) s.mean += x, s.neg += x < 0, s.pos += x > 0;
  s.mean /= s.n;
  if (s.n > 1) {
    for (double x : d) s.sd += (x - s.mean) * (x - s.mean);
    s.sd = std::sqrt(s.sd / (s.n - 1));
  }
  const double se = s.n > 1 ? s.sd / std::sqrt(static_cast<double>(s.n)) : 0;
  const double half = T975(s.n - 1) * se;
  s.lo = s.mean - half;
  s.hi = s.mean + half;
  s.mde = (T975(s.n - 1) + T80(s.n - 1)) * se;
  return s;
}
// Batch means: k consecutive values averaged (a last, shorter batch is left out), so adjacent cycles' shared noise
// does not make the CI too narrow. k <= 1: the values as they are.
inline std::vector<double> Batch(const std::vector<double>& d, size_t k) {
  if (k <= 1) return d;
  std::vector<double> b;
  for (size_t i = 0; i + k <= d.size(); i += k) {
    double s = 0;
    for (size_t j = 0; j < k; ++j) s += d[i + j];
    b.push_back(s / k);
  }
  return b;
}
// Pairs per batch so a batch lasts about batchSec seconds (cycleFrames frames of ftMs each).
inline size_t BatchPairs(double batchSec, uint32_t cycleFrames, double ftMs) {
  if (batchSec <= 0 || ftMs <= 0 || !cycleFrames) return 1;
  const double k = batchSec * 1000.0 / (cycleFrames * ftMs);
  return k < 1.5 ? 1 : static_cast<size_t>(k + 0.5);
}

// The verdict words of frame_ab.py. minN: fewest batches for a verdict (J 2: 8 for render-thread time).
inline const char* Verdict(const Summary& s, bool aa, size_t minN) {
  if (s.n < minN || s.n < 2) return "INVALID";
  const bool zeroIn = s.lo <= 0 && 0 <= s.hi;
  if (aa) return zeroIn ? "A/A PASS" : "A/A FAIL";
  if (zeroIn) return "NOT RESOLVED";
  return s.hi < 0 ? "GO" : "NO-GO";  // lower is better for every column (ms per frame)
}

// The pair's log line (frame_ab.py reads it from DcsQvCull.log, the only payload file the rig copies).
inline std::string PairLine(uint64_t run, const PairRec& r, const PairMs& m) {
  char b[400];
  snprintf(b, sizeof(b),
           "frame ab pair: run=%llu cycle=%llu first=%s n=%u/%u bad=%u/%u rt_ms=%.4f/%.4f pass_ms=%.4f/%.4f "
           "ft_ms=%.3f/%.3f ftmax_ms=%.3f/%.3f passtid=%s",
           static_cast<unsigned long long>(run), static_cast<unsigned long long>(r.cycle),
           r.firstArm == kOn ? "on" : "off", m.n[0], m.n[1], m.bad[0], m.bad[1], m.rt[0], m.rt[1], m.pass[0],
           m.pass[1], m.ft[0], m.ft[1], m.ftMax[0], m.ftMax[1], m.passOther ? "other" : "same");
  return b;
}
// The same pair as a TSV row (frame_ab_<time>.tsv next to the log; header TsvHeader).
inline const char* TsvHeader() {
  return "run\tcycle\tfirst\tn_on\tn_off\tbad_on\tbad_off\trt_on_ms\trt_off_ms\tpass_on_ms\tpass_off_ms\tft_on_ms\t"
         "ft_off_ms\tftmax_on_ms\tftmax_off_ms\tpasstid\n";
}
inline std::string TsvRow(uint64_t run, const PairRec& r, const PairMs& m) {
  char b[400];
  snprintf(b, sizeof(b), "%llu\t%llu\t%s\t%u\t%u\t%u\t%u\t%.4f\t%.4f\t%.4f\t%.4f\t%.3f\t%.3f\t%.3f\t%.3f\t%s\n",
           static_cast<unsigned long long>(run), static_cast<unsigned long long>(r.cycle),
           r.firstArm == kOn ? "on" : "off", m.n[0], m.n[1], m.bad[0], m.bad[1], m.rt[0], m.rt[1], m.pass[0],
           m.pass[1], m.ft[0], m.ft[1], m.ftMax[0], m.ftMax[1], m.passOther ? "other" : "same");
  return b;
}

// ---- the state the render-thread hooks read ---------------------------------------------------------------------------
std::atomic<bool> g_active{false};       // a run is on: pass_timing.h's hook calls OnTopPass
std::atomic<bool> g_passOn{false};       // pass_timing.h's hook sums the top-level passes' ticks
std::atomic<uint64_t> g_passTicks{0};    // render thread: top-level pass ticks since the last frame boundary
std::atomic<bool> g_ownsRtLean{false};   // [D3D] RtLeanOff applied per frame by the run, not by the worker's second
std::atomic<uint32_t> g_gen{0};          // a new run: the render thread resets its runner
std::atomic<int> g_lever{kLeverNone};
std::atomic<uint32_t> g_val[2];           // the lever's value in [kOn], [kOff] (static: zero)
std::atomic<uint32_t> g_frames{32}, g_guard{4};
std::atomic<uint64_t> g_run{0};
std::atomic<bool> g_passForeign{false};  // a top-level pass ran on another thread since the last boundary
std::atomic<uint32_t> g_frameTid{0};     // the run's render thread: the one that takes the boundaries (0: none yet)
std::atomic<uint64_t> g_lastBoundaryTick{0};  // GetTickCount64 of its last boundary (a takeover after 2 s without one)
std::atomic<uint64_t> g_takeovers{0};    // render-thread changes within a run (logged by the worker)
Ring g_ring;
// Render thread only.
uint64_t g_seenFrame = ~0ull;  // the frame counter at the last boundary
Runner g_runner;
uint32_t g_runGen = ~0u;
int g_lastArm = -1;

// Applies the lever's value (main/perception_tick.inc FrameAbApply, set by the worker before a run; render thread at
// an arm change). A pointer: this header sits outside main.cpp's anonymous namespace.
using ApplyFn = void (*)(int lever, uint32_t value);
std::atomic<ApplyFn> g_apply{nullptr};

// The pass hook's share (pass_timing.h, top-level passes only; one writer: the render thread).
// A pass on another thread than the boundary's flags the frame (its ticks would mix intervals: the pass column does
// not count for that pair).
inline void AddPassTicks(uint64_t t) {
  const uint32_t ft = g_frameTid.load(std::memory_order_relaxed);
  if (ft && GetCurrentThreadId() != ft) {
    g_passForeign.store(true, std::memory_order_relaxed);
    return;
  }
  g_passTicks.store(g_passTicks.load(std::memory_order_relaxed) + t, std::memory_order_relaxed);
}

// The boundary, on the render thread (OnTopPass): the interval since the last boundary goes to its arm; the arm of the
// next interval is applied on a change.
inline void OnFrameActive(int64_t qpcNow) {
  const uint32_t gen = g_gen.load(std::memory_order_acquire);
  if (gen != g_runGen) {
    g_runner.Reset(g_frames.load(std::memory_order_relaxed), g_guard.load(std::memory_order_relaxed));
    g_runGen = gen;
    g_lastArm = -1;
    g_passTicks.store(0, std::memory_order_relaxed);
    g_passForeign.store(false, std::memory_order_relaxed);
  }
  g_lastBoundaryTick.store(GetTickCount64(), std::memory_order_relaxed);
  ULONG64 cyc = 0;
  QueryThreadCycleTime(GetCurrentThread(), &cyc);
  const uint32_t tid = GetCurrentThreadId();
  const uint64_t pt = g_passTicks.load(std::memory_order_relaxed);
  g_passTicks.store(0, std::memory_order_relaxed);
  PairRec rec;
  bool emitted = false;
  const bool foreign = g_passForeign.exchange(false, std::memory_order_relaxed);
  const int arm = g_runner.OnFrame(tid, cyc, qpcNow, pt, &rec, &emitted, foreign);
  if (emitted) {
    rec.run = g_run.load(std::memory_order_relaxed);
    g_ring.Push(rec);
  }
  if (arm != g_lastArm) {
    if (ApplyFn f = g_apply.load(std::memory_order_relaxed))
      f(g_lever.load(std::memory_order_relaxed), g_val[arm].load(std::memory_order_relaxed));
    g_lastArm = arm;
  }
}
// pass_timing.h's hook, at the start of every top-level pass while a run is on (before the pass runs). frameCounter:
// perfgov::g_frames (the main collect's count, bumped on whichever thread ran it). A boundary when the counter moved
// since the last one, on the run's render thread only.
constexpr uint64_t kTakeoverMs = 2000;
inline void OnTopPass(uint64_t frameCounter) {
  const uint32_t tid = GetCurrentThreadId();
  uint32_t rt = g_frameTid.load(std::memory_order_relaxed);
  if (rt != tid) {
    if (rt) {
      if (GetTickCount64() - g_lastBoundaryTick.load(std::memory_order_relaxed) < kTakeoverMs) return;  // not ours
      if (!g_frameTid.compare_exchange_strong(rt, tid)) return;
      g_takeovers.fetch_add(1, std::memory_order_relaxed);
    } else if (!g_frameTid.compare_exchange_strong(rt, tid)) {
      return;
    }
    g_seenFrame = ~0ull;  // the new render thread starts with a boundary (its first interval has no sample)
  }
  if (frameCounter == g_seenFrame) return;
  g_seenFrame = frameCounter;
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  OnFrameActive(q.QuadPart);
}
}  // namespace frameab
