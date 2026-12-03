// Small exact levers (2026-12-03, artifacts\perf-audit-2026-12-03\small-exact\SMALL_EXACT.md): optimizations that give
// the same image (or the same result) and were parked only because each is small. Each has its own key, on in the
// app's ini:
//   - SSAO water skip:      [D3D] EarlyShaders bit 0 (early_shaders.h; bit-identical, -0.23 ms on open sea);
//   - hot-air idle skip:    [D3D] EarlyShaders bit 1 (early_shaders.h; the stock picture, 0.02-0.08 ms with no heat);
//   - ownship one-read:     [Perception] CockpitTrueIpdOwnshipOneRead (cockpit_ipd.h OwnNearCount; the same floats
//                           through the same test, one read of each item instead of two; render thread, cockpit only).
// The cumulative A/B's keys, all measure only and live:
//   - [D3D] SmallExactOff=1 holds every lever above off whatever its own key says (worker.inc EarlyShadersMask,
//     perception_tick.inc ConfigurePerception); 0 (default) leaves each to its key;
//   - [D3D] SmallExactLogSec=N (0 = no line, the default): one "small exact:" window line every N seconds with what
//     each lever did in the window (its validity counters) and the ownship scan's own render-thread time;
//   - [D3D] SmallExactBlock: the runner's block tag; a change of it or of SmallExactOff ends the window (marked partial).
// GPU time per block comes from asub_grid.h's window line ([ChainFast] AsubGpuGridTiming=1, frame_ms), run with the
// same block tag. Nothing here changes what DCS draws.
//
// Second round (SMALL_EXACT2.md), each lever behind its own key (module default 0, the app writes them), one master:
//   - pass records:         [D3D] PassInfoCache (early_shaders.h PassRec: one lookup per top-level pass instead of
//                           five; verify [Suite] PassInfoCacheVerify=N);
//   - tone-map check cache: [Color] CheckBoundCache (color_pass.h CheckBoundCached: the verdict per bound views,
//                           references held; verify [Suite] CheckBoundCacheVerify=N; only with a colour mode or VrFx);
//   - collect census off:   [Log] Census=0 (main/wiring.inc; the app writes 0, the module default stays 1);
//   - [D3D] SmallExact2Off=1 holds the three off (the census on) whatever their keys say (Apply2 below, wiring.inc
//     ApplyR90Config). The "small exact2:" line comes with the "small exact:" line (same SmallExactLogSec / Block), with
//     the validity counters (verify differences must be 0) and the render thread's CPU time per frame
//     (QueryThreadCycleTime over the window, the metric of this round: all three act on the render thread).
// Included once from main.cpp (main/features.inc) after early_shaders.h (uses eshd, fixdepth::ckipd, g_quadFrame, Log).
#pragma once

namespace smallx {

// [Log] Census's collect census records (main/wiring.inc CensusRecord, under its lock): 0 in a block with the census off.
std::atomic<uint64_t> g_censusCalls{0};

// ===========================================================================
// Pure parts (unit-tested)
// ===========================================================================
struct Counters {
  uint64_t frames = 0;                                  // g_quadFrame
  uint64_t ssaoPasses = 0, ssaoDraws = 0, ssaoVariant = 0;  // early_shaders.h SSAO water skip
  uint64_t heatSkipped = 0, heatRun = 0, heatBusy = 0;  // early_shaders.h hot-air idle skip (heatBusy: heat drawn)
  uint64_t ownOne = 0, ownTwo = 0, ownTicks = 0, ownCalls = 0;  // cockpit_ipd.h ownship scan
};
inline Counters Delta(const Counters& a, const Counters& b) {  // b - a (counters only grow)
  Counters d;
  d.frames = b.frames - a.frames;
  d.ssaoPasses = b.ssaoPasses - a.ssaoPasses;
  d.ssaoDraws = b.ssaoDraws - a.ssaoDraws;
  d.ssaoVariant = b.ssaoVariant - a.ssaoVariant;
  d.heatSkipped = b.heatSkipped - a.heatSkipped;
  d.heatRun = b.heatRun - a.heatRun;
  d.heatBusy = b.heatBusy - a.heatBusy;
  d.ownOne = b.ownOne - a.ownOne;
  d.ownTwo = b.ownTwo - a.ownTwo;
  d.ownTicks = b.ownTicks - a.ownTicks;
  d.ownCalls = b.ownCalls - a.ownCalls;
  return d;
}
// The window line (without the "small exact: " prefix's timestamp): d = the window's counters, qpcPerUs the QPC rate.
inline std::string Line(double sec, int block, bool masterOff, uint32_t esMask, bool oneRead, bool partial,
                        const Counters& d, double qpcPerUs) {
  const double f = d.frames ? static_cast<double>(d.frames) : 1.0;
  const double scanUs = qpcPerUs > 0 ? static_cast<double>(d.ownTicks) / qpcPerUs : 0.0;
  char b[640];
  snprintf(b, sizeof(b),
           "small exact: %.1f s%s block=%d master=%s (EarlyShaders=0x%x, ownship one-read %s) | frames=%llu | ssao "
           "passes/f=%.3f draws/f=%.3f variant/f=%.3f | hot air skipped/f=%.3f run/f=%.3f heat drawn/f=%.3f | ownship "
           "scans=%llu items one-read=%llu two-read=%llu scan_us/scan=%.2f scan_us/f=%.2f",
           sec, partial ? " (partial)" : "", block, masterOff ? "OFF" : "on", esMask, oneRead ? "on" : "off",
           static_cast<unsigned long long>(d.frames), d.ssaoPasses / f, d.ssaoDraws / f, d.ssaoVariant / f,
           d.heatSkipped / f, d.heatRun / f, d.heatBusy / f, static_cast<unsigned long long>(d.ownCalls),
           static_cast<unsigned long long>(d.ownOne), static_cast<unsigned long long>(d.ownTwo),
           d.ownCalls ? scanUs / static_cast<double>(d.ownCalls) : 0.0, scanUs / f);
  return b;
}

// Second round's counters and line.
struct Counters2 {
  uint64_t frames = 0, rtCycles = 0;
  uint64_t recLookups = 0, recMemo = 0, recNew = 0, recChecks = 0, recDiffs = 0;  // early_shaders.h pass records
  uint64_t cbHits = 0, cbMisses = 0, cbDropped = 0, cbChecks = 0, cbDiffs = 0;     // color_pass.h verdict cache
  uint64_t census = 0;                                                             // collect census records
};
inline Counters2 Delta2(const Counters2& a, const Counters2& b) {
  Counters2 d;
  d.frames = b.frames - a.frames;
  d.rtCycles = b.rtCycles >= a.rtCycles ? b.rtCycles - a.rtCycles : 0;
  d.recLookups = b.recLookups - a.recLookups;
  d.recMemo = b.recMemo - a.recMemo;
  d.recNew = b.recNew - a.recNew;
  d.recChecks = b.recChecks - a.recChecks;
  d.recDiffs = b.recDiffs - a.recDiffs;
  d.cbHits = b.cbHits - a.cbHits;
  d.cbMisses = b.cbMisses - a.cbMisses;
  d.cbDropped = b.cbDropped - a.cbDropped;
  d.cbChecks = b.cbChecks - a.cbChecks;
  d.cbDiffs = b.cbDiffs - a.cbDiffs;
  d.census = b.census - a.census;
  return d;
}
// tscPerUs: the render thread's cycle counter rate (QueryThreadCycleTime counts TSC ticks); 0 = no thread time.
inline std::string Line2(double sec, int block, bool master2Off, bool rec, bool cb, bool census, bool partial,
                         const Counters2& d, double tscPerUs) {
  const double f = d.frames ? static_cast<double>(d.frames) : 1.0;
  const double rtUs = tscPerUs > 0 ? static_cast<double>(d.rtCycles) / tscPerUs / f : 0.0;
  char b[640];
  snprintf(b, sizeof(b),
           "small exact2: %.1f s%s block=%d master=%s (PassInfoCache %s, CheckBoundCache %s, census %s) | frames=%llu "
           "rt_us/f=%.1f | pass records lookups/f=%.2f memo/f=%.2f new=%llu verify=%llu diff=%llu | tone-map check "
           "hits=%llu misses=%llu dropped=%llu verify=%llu diff=%llu | census records=%llu",
           sec, partial ? " (partial)" : "", block, master2Off ? "OFF" : "on", rec ? "on" : "off", cb ? "on" : "off",
           census ? "on" : "off", static_cast<unsigned long long>(d.frames), rtUs, d.recLookups / f, d.recMemo / f,
           static_cast<unsigned long long>(d.recNew), static_cast<unsigned long long>(d.recChecks),
           static_cast<unsigned long long>(d.recDiffs), static_cast<unsigned long long>(d.cbHits),
           static_cast<unsigned long long>(d.cbMisses), static_cast<unsigned long long>(d.cbDropped),
           static_cast<unsigned long long>(d.cbChecks), static_cast<unsigned long long>(d.cbDiffs),
           static_cast<unsigned long long>(d.census));
  return b;
}
// The second round's keys as applied: [D3D] SmallExact2Off holds both caches off (the census: ApplyR90Config).
inline bool RecWanted(bool passInfoCache, bool master2Off) { return passInfoCache && !master2Off; }
inline bool CbWanted(bool checkBoundCache, bool master2Off) { return checkBoundCache && !master2Off; }

// ===========================================================================
// Worker part
// ===========================================================================
inline Counters Read() {
  Counters c;
  c.frames = g_quadFrame.load(std::memory_order_relaxed);
  c.ssaoPasses = eshd::g_ssaoPasses.load(std::memory_order_relaxed);
  c.ssaoDraws = eshd::g_ssaoDraws.load(std::memory_order_relaxed);
  c.ssaoVariant = eshd::g_swaps.load(std::memory_order_relaxed);
  c.heatSkipped = eshd::g_heatSkipped.load(std::memory_order_relaxed);
  c.heatRun = eshd::g_heatRun.load(std::memory_order_relaxed);
  c.heatBusy = eshd::g_heatBusy.load(std::memory_order_relaxed);
  c.ownOne = fixdepth::ckipd::g_ownOneReadItems.load(std::memory_order_relaxed);
  c.ownTwo = fixdepth::ckipd::g_ownTwoReadItems.load(std::memory_order_relaxed);
  c.ownTicks = fixdepth::ckipd::g_ownScanTicks.load(std::memory_order_relaxed);
  c.ownCalls = fixdepth::ckipd::g_ownScanCalls.load(std::memory_order_relaxed);
  return c;
}
// The render thread's cycle time (QueryThreadCycleTime), through a handle kept for the current render thread.
inline uint64_t RtCycles() {
  static DWORD tid = 0;
  static HANDLE h = nullptr;
  const DWORD t = ptiming::g_topTid.load(std::memory_order_relaxed);
  if (t != tid) {
    if (h) CloseHandle(h);
    h = t ? OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, t) : nullptr;
    tid = t;
  }
  ULONG64 c = 0;
  return h && QueryThreadCycleTime(h, &c) ? c : 0;
}
inline Counters2 Read2() {
  Counters2 c;
  c.frames = g_quadFrame.load(std::memory_order_relaxed);
  c.rtCycles = RtCycles();
  c.recLookups = eshd::g_recLookups.load(std::memory_order_relaxed);
  c.recMemo = eshd::g_recMemo.load(std::memory_order_relaxed);
  c.recNew = eshd::g_recNew.load(std::memory_order_relaxed);
  c.recChecks = eshd::g_recChecks.load(std::memory_order_relaxed);
  c.recDiffs = eshd::g_recDiffs.load(std::memory_order_relaxed);
  c.cbHits = cpass::g_cbHits.load(std::memory_order_relaxed);
  c.cbMisses = cpass::g_cbMisses.load(std::memory_order_relaxed);
  c.cbDropped = cpass::g_cbDropped.load(std::memory_order_relaxed);
  c.cbChecks = cpass::g_cbChecks.load(std::memory_order_relaxed);
  c.cbDiffs = cpass::g_cbDiffs.load(std::memory_order_relaxed);
  c.census = g_censusCalls.load(std::memory_order_relaxed);
  return c;
}
// Each worker second (also Perception-only: the colour pass runs there): the second round's keys applied.
void Apply2(bool passInfoCache, int recVerify, bool checkBoundCache, int cbVerify, bool master2Off) {
  eshd::g_recVerify.store(recVerify, std::memory_order_relaxed);
  eshd::g_recOn.store(RecWanted(passInfoCache, master2Off), std::memory_order_relaxed);
  cpass::CbTick(CbWanted(checkBoundCache, master2Off), cbVerify);
}
struct Window {
  ULONGLONG start = 0;
  Counters at;
  Counters2 at2;
  bool off2 = false, rec = false, cb = false, census = false;
  int block = 0;
  bool off = false;
  uint32_t esMask = 0;   // the levers' state as applied when the window started (the line reports these)
  bool oneRead = false;
};
Window g_w;
// Each worker second, after TickEngineParts and ConfigurePerception have applied this second's keys: one line per
// window while [D3D] SmallExactLogSec > 0.
void Tick(int logSec, int block, bool masterOff, bool master2Off = false, bool censusOn = true) {
  if (logSec <= 0) {
    g_w.start = 0;
    return;
  }
  static const double qpcPerUs = [] {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    return static_cast<double>(f.QuadPart) / 1e6;
  }();
  const ULONGLONG now = GetTickCount64();
  static const double tscPerUs = fixdepth::ckipd::TscPerSec() / 1e6;
  const Counters c = Read();
  const Counters2 c2 = Read2();
  const bool changed = g_w.start && (block != g_w.block || masterOff != g_w.off || master2Off != g_w.off2);
  if (g_w.start && (changed || now - g_w.start >= static_cast<ULONGLONG>(logSec) * 1000)) {
    const Counters d = Delta(g_w.at, c);
    if (d.frames) {
      const double sec = (now - g_w.start) / 1000.0;
      Log("%s", Line(sec, g_w.block, g_w.off, g_w.esMask, g_w.oneRead, changed, d, qpcPerUs).c_str());
      Log("%s", Line2(sec, g_w.block, g_w.off2, g_w.rec, g_w.cb, g_w.census, changed, Delta2(g_w.at2, c2), tscPerUs).c_str());
    }
  }
  if (!g_w.start || changed || now - g_w.start >= static_cast<ULONGLONG>(logSec) * 1000) {
    g_w.start = now;
    g_w.at = c;
    g_w.block = block;
    g_w.off = masterOff;
    g_w.esMask = eshd::g_mask.load();
    g_w.oneRead = fixdepth::ckipd::g_cfgOwnOneRead.load();
    g_w.at2 = c2;
    g_w.off2 = master2Off;
    g_w.rec = eshd::g_recOn.load();
    g_w.cb = cpass::g_cbOn.load();
    g_w.census = censusOn;
  }
}

}  // namespace smallx
