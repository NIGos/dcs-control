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
// Included once from main.cpp (main/features.inc) after early_shaders.h (uses eshd, fixdepth::ckipd, g_quadFrame, Log).
#pragma once

namespace smallx {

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
struct Window {
  ULONGLONG start = 0;
  Counters at;
  int block = 0;
  bool off = false;
  uint32_t esMask = 0;   // the levers' state as applied when the window started (the line reports these)
  bool oneRead = false;
};
Window g_w;
// Each worker second, after TickEngineParts and ConfigurePerception have applied this second's keys: one line per
// window while [D3D] SmallExactLogSec > 0.
void Tick(int logSec, int block, bool masterOff) {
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
  const Counters c = Read();
  const bool changed = g_w.start && (block != g_w.block || masterOff != g_w.off);
  if (g_w.start && (changed || now - g_w.start >= static_cast<ULONGLONG>(logSec) * 1000)) {
    const Counters d = Delta(g_w.at, c);
    if (d.frames)
      Log("%s", Line((now - g_w.start) / 1000.0, g_w.block, g_w.off, g_w.esMask, g_w.oneRead, changed, d, qpcPerUs).c_str());
  }
  if (!g_w.start || changed || now - g_w.start >= static_cast<ULONGLONG>(logSec) * 1000) {
    g_w.start = now;
    g_w.at = c;
    g_w.block = block;
    g_w.off = masterOff;
    g_w.esMask = eshd::g_mask.load();
    g_w.oneRead = fixdepth::ckipd::g_cfgOwnOneRead.load();
  }
}

}  // namespace smallx
