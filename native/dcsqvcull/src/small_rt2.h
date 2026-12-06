// Small RT 2 (2026-12-06, artifacts\final-audit-2026-12-06\SMALL_RT2.md; I_LEVERS.md rows 2, 4, 5): the window line of
// the four levers' scope timers. The levers are bits of [D3D] RtLeanOff (config.inc kSr2*, a set bit = the old code,
// live); [D3D] SmallRt2Timing=1 (measure only, live, default 0) turns their rdtsc scopes on:
//   512  gb_rec.h WrapSlot / shadow_rec.h WrapTarget: the pass-end release (or hand-off) loop on the render thread,
//        and, off the render thread, the retire queue's drains (pool workers' job ends, the payload worker's tick);
//   1024 shadow_inst.h GbObserver: its whole body per call, on the render thread's lane, other threads' lanes and the
//        shared (old) path apart;
//   2048 vb_spread.h DrawPre: its whole body per call (render thread);
//   4096 tex_bind.h: the texture-bind hook, every call counted and one in 32 timed (render thread).
// One "small rt2:" line per [D3D] SmallExactLogSec window, tagged with [D3D] SmallExactBlock (the same window keys as
// small_exact.h's lines; a change of the block, of RtLeanOff or of the timing key ends the window, marked partial).
// The scopes cost ~10-20 ns per timed call in both arms of an A/B; compare arms with the same SmallRt2Timing.
// Included once from main.cpp (main/features.inc) after small_exact.h.
#pragma once

namespace srt2 {

// ===========================================================================
// Pure parts (unit-tested)
// ===========================================================================
struct Counters {
  uint64_t frames = 0;
  uint64_t clTicks = 0, clPasses = 0, clLists = 0;                          // 512, render thread
  uint64_t retired = 0, refused = 0, drainJob = 0, drainTick = 0, drainStop = 0, drainTicks = 0;  // 512, the queue
  uint64_t obsRtTicks = 0, obsRtCalls = 0, obsLaneTicks = 0, obsLaneCalls = 0, obsSharedTicks = 0, obsSharedCalls = 0;
  uint64_t vbTicks = 0, vbCalls = 0;                                        // 2048
  uint64_t tbCalls = 0, tbTicks = 0, tbTimed = 0;                           // 4096
};
inline uint64_t D(uint64_t a, uint64_t b) { return b >= a ? b - a : 0; }
inline Counters Delta(const Counters& a, const Counters& b) {  // b - a (every counter only grows)
  Counters d;
  d.frames = D(a.frames, b.frames);
  d.clTicks = D(a.clTicks, b.clTicks), d.clPasses = D(a.clPasses, b.clPasses), d.clLists = D(a.clLists, b.clLists);
  d.retired = D(a.retired, b.retired), d.refused = D(a.refused, b.refused);
  d.drainJob = D(a.drainJob, b.drainJob), d.drainTick = D(a.drainTick, b.drainTick);
  d.drainStop = D(a.drainStop, b.drainStop), d.drainTicks = D(a.drainTicks, b.drainTicks);
  d.obsRtTicks = D(a.obsRtTicks, b.obsRtTicks), d.obsRtCalls = D(a.obsRtCalls, b.obsRtCalls);
  d.obsLaneTicks = D(a.obsLaneTicks, b.obsLaneTicks), d.obsLaneCalls = D(a.obsLaneCalls, b.obsLaneCalls);
  d.obsSharedTicks = D(a.obsSharedTicks, b.obsSharedTicks), d.obsSharedCalls = D(a.obsSharedCalls, b.obsSharedCalls);
  d.vbTicks = D(a.vbTicks, b.vbTicks), d.vbCalls = D(a.vbCalls, b.vbCalls);
  d.tbCalls = D(a.tbCalls, b.tbCalls), d.tbTicks = D(a.tbTicks, b.tbTicks), d.tbTimed = D(a.tbTimed, b.tbTimed);
  return d;
}
// The window line. tscPerUs: TSC ticks per microsecond. rtLeanOff: [D3D] RtLeanOff as applied in the window.
inline std::string Line(double sec, int block, uint32_t rtLeanOff, bool timing, bool partial, int queued,
                        const Counters& d, double tscPerUs) {
  const double f = d.frames ? static_cast<double>(d.frames) : 1.0;
  auto us = [&](uint64_t t) { return tscPerUs > 0 ? static_cast<double>(t) / tscPerUs : 0.0; };
  // texture binds: the sampled ns per call, scaled to every call
  const double tbNs = d.tbTimed ? us(d.tbTicks) * 1000.0 / static_cast<double>(d.tbTimed) : 0.0;
  char b[1024];
  snprintf(b, sizeof(b),
           "small rt2: %.1f s%s block=%d RtLeanOff=%u (lists %s, observer lanes %s, DrawPre counters %s, texture-bind "
           "flags %s) timing=%s | frames=%llu | cl release rt_us/f=%.2f passes/f=%.1f lists/f=%.1f retired/f=%.1f "
           "refused=%llu drained job/tick/stop=%llu/%llu/%llu drain_us/f=%.2f queued=%d | observer rt_us/f=%.2f "
           "rt calls/f=%.0f other-lane calls/f=%.0f us/f=%.2f shared calls/f=%.0f us/f=%.2f | DrawPre rt_us/f=%.2f "
           "calls/f=%.0f | texture binds calls/f=%.0f ns/call=%.2f (1 in 32 timed) est_us/f=%.2f",
           sec, partial ? " (partial)" : "", block, rtLeanOff, (rtLeanOff & kSr2ClRelease) ? "OFF" : "on",
           (rtLeanOff & kSr2ObsLane) ? "OFF" : "on", (rtLeanOff & kSr2VbCount) ? "OFF" : "on",
           (rtLeanOff & kSr2TexFlags) ? "OFF" : "on", timing ? "on" : "off", static_cast<unsigned long long>(d.frames),
           us(d.clTicks) / f, d.clPasses / f, d.clLists / f, d.retired / f, static_cast<unsigned long long>(d.refused),
           static_cast<unsigned long long>(d.drainJob), static_cast<unsigned long long>(d.drainTick),
           static_cast<unsigned long long>(d.drainStop), us(d.drainTicks) / f, queued, us(d.obsRtTicks) / f,
           d.obsRtCalls / f, d.obsLaneCalls / f, us(d.obsLaneTicks) / f, d.obsSharedCalls / f, us(d.obsSharedTicks) / f,
           us(d.vbTicks) / f, d.vbCalls / f, d.tbCalls / f, tbNs, tbNs * static_cast<double>(d.tbCalls) / 1000.0 / f);
  return b;
}

// ===========================================================================
// Worker part
// ===========================================================================
inline Counters Read() {
  Counters c;
  auto r = [](const std::atomic<uint64_t>& a) { return a.load(std::memory_order_relaxed); };
  c.frames = g_quadFrame.load(std::memory_order_relaxed);
  c.clTicks = r(g_clTicks), c.clPasses = r(g_clPasses), c.clLists = r(g_clLists);
  c.retired = r(defrec::g_retired), c.refused = r(defrec::g_retireRefused);
  c.drainJob = r(defrec::g_drainedJob), c.drainTick = r(defrec::g_drainedTick), c.drainStop = r(defrec::g_drainedStop);
  c.drainTicks = r(defrec::g_drainTicks);
  // the observer's lanes: the render thread's (ptiming's top-level pass thread) apart from the others
  const DWORD rt = ptiming::g_topTid.load(std::memory_order_relaxed);
  for (const shadowinst::ObsLane& l : shadowinst::g_obsLanes) {
    const bool isRt = rt && l.tid.load(std::memory_order_relaxed) == rt;
    (isRt ? c.obsRtTicks : c.obsLaneTicks) += r(l.ticks);
    (isRt ? c.obsRtCalls : c.obsLaneCalls) += r(l.calls);
  }
  c.obsSharedTicks = r(g_obsSharedTicks), c.obsSharedCalls = r(g_obsSharedCalls);
  c.vbTicks = r(g_vbTicks), c.vbCalls = r(g_vbCalls);
  c.tbCalls = r(g_tbCalls), c.tbTicks = r(g_tbTicks), c.tbTimed = r(g_tbTimed);
  return c;
}
struct Window {
  ULONGLONG start = 0;
  Counters at;
  int block = 0;
  uint32_t off = 0;
  bool timing = false;
};
Window g_w;
// Each worker second, after ConfigurePerception applied this second's RtLeanOff and SmallRt2Timing (worker.inc, next
// to smallx::Tick): one line per window while [D3D] SmallExactLogSec > 0 and SmallRt2Timing is (or was) on.
void Tick(int logSec, int block, uint32_t rtLeanOff, bool timing) {
  if (logSec <= 0 || (!timing && !g_w.timing)) {
    g_w.start = 0;
    g_w.timing = false;
    return;
  }
  static const double tscPerUs = fixdepth::ckipd::TscPerSec() / 1e6;
  const ULONGLONG now = GetTickCount64();
  const Counters c = Read();
  const bool changed = g_w.start && (block != g_w.block || rtLeanOff != g_w.off || timing != g_w.timing);
  if (g_w.start && (changed || now - g_w.start >= static_cast<ULONGLONG>(logSec) * 1000)) {
    const Counters d = Delta(g_w.at, c);
    if (d.frames)
      Log("%s", Line((now - g_w.start) / 1000.0, g_w.block, g_w.off, g_w.timing, changed, defrec::RetiredQueued(), d,
                     tscPerUs)
                    .c_str());
  }
  if (!g_w.start || changed || now - g_w.start >= static_cast<ULONGLONG>(logSec) * 1000) {
    g_w.start = now;
    g_w.at = c;
    g_w.block = block;
    g_w.off = rtLeanOff;
    g_w.timing = timing;
  }
}

}  // namespace srt2
