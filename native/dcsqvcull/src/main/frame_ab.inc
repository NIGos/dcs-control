// [Bench] FrameAb (frame_ab.h): the worker's side of the frame-block A/B. Once a second (worker.inc, before
// ConfigurePerception): start a run when the keys ask for one (10 s after the first 3D frame, no seconds-bench
// running), stop it when they change, drain the render thread's pairs into DcsQvCull.log ("frame ab pair:" lines, the
// file the rig copies) and frame_ab_<time>.tsv next to it, and log a summary every FrameAbLogSec. The verdict is
// artifacts\tools-validity\frame_ab.py's (batches of ~2 s, the run's median frame time for hitches, the A/A control).
// Which RtLeanOff bits alternate and which are held: frame_ab.h's header. A change of the engine state (F9 optimisation,
// the kill switch) stops the run and drops the pairs not yet drained (they may straddle the change).
namespace fabw {  // inside main.cpp's anonymous namespace; frame_ab.h's ::frameab is global
using namespace ::frameab;

constexpr ULONGLONG kStartDelayMs = 10000;  // after the first 3D frame: no allocation by this tool before that
constexpr double kHitch = 2.0;               // a pair with a frame over 2 x its mean frame time is left out of the line
constexpr double kBatchSec = 2.0;            // the summary's batches (frame_ab.py's default)
constexpr size_t kMinBatches = 8;            // J 2: 8 clean pairs for render-thread time

struct Params {
  int mode = kModeOff, lever = kLeverNone;
  uint32_t mask = 0, frames = 32, guard = 4, cfgValue = 0;
  bool pass = false;
  bool enabled = false, engineOff = false;  // F9 optimisation, the kill switch: a change stops the run
  bool SameKeys(const Params& o) const {
    return mode == o.mode && lever == o.lever && mask == o.mask && frames == o.frames && guard == o.guard &&
           cfgValue == o.cfgValue && pass == o.pass;
  }
  bool SameEngine(const Params& o) const { return enabled == o.enabled && engineOff == o.engineOff; }
  bool operator==(const Params& o) const { return SameKeys(o) && SameEngine(o); }
};

// RtLeanOff bits never alternated, held at the key's value (frame_ab.h's header): 8 the G-buffer probe back-off
// (hysteresis), 4096 the texture-bind variant (a hook-slot swap).
constexpr uint32_t kRtLeanHeld = 8u | static_cast<uint32_t>(kSr2TexFlags);
// The two arms' values of [D3D] RtLeanOff: A/B = the key with the mask's bits cleared (ON) / set (OFF); A/A = the key in
// both. *held: the bits of the mask that are held (kRtLeanHeld) instead.
inline void RtLeanArms(int mode, uint32_t cfg, uint32_t mask, uint32_t* on, uint32_t* off, uint32_t* held) {
  const uint32_t m = mask & kRtLeanOffMask & ~kRtLeanHeld;
  *held = mask & kRtLeanHeld;
  if (mode == kModeAA) {
    *on = *off = cfg;
    return;
  }
  *on = cfg & ~m;
  *off = cfg | m;
}

struct Worker {
  bool running = false, releasePending = false;
  Params p;    // as running (pass off when the pass hook could not be installed)
  Params req;  // as the keys asked
  uint64_t run = 0;
  FILE* tsv = nullptr;
  std::vector<double> rt, pass, ft;  // clean pairs: ON - OFF (rt, pass), mean frame time
  size_t pairs = 0, clean = 0, passOther = 0;  // passOther: clean pairs whose passes ran on another thread
  ULONGLONG lastLog = 0, firstFrameTick = 0;
  uint64_t droppedAtStart = 0;
  bool tidNoted = false;
  bool discardPending = false;  // Finish drops the undrained pairs (the engine state changed)
  uint64_t takeovers = 0;       // render-thread changes logged so far
};
Worker g_w;

inline std::string SummaryText(const Worker& w) {
  double ftMean = 0;
  for (double x : w.ft) ftMean += x;
  if (!w.ft.empty()) ftMean /= w.ft.size();
  const size_t k = BatchPairs(kBatchSec, 2 * (w.p.frames + w.p.guard), ftMean);
  const bool aa = w.p.mode == kModeAA;
  const Summary r = Summarize(Batch(w.rt, k));
  char b[700];
  int n = snprintf(b, sizeof(b),
                   "%zu pairs (%zu clean), %zu batches of %zu; rt on-off %+.4f ms [CI95 %+.4f..%+.4f] sd %.4f MDE "
                   "%.4f -> %s",
                   w.pairs, w.clean, r.n, k, r.mean, r.lo, r.hi, r.sd, r.mde, Verdict(r, aa, kMinBatches));
  if (w.p.pass && w.passOther && n > 0 && n < static_cast<int>(sizeof(b))) {
    snprintf(b + n, sizeof(b) - n, "; pass column not counted (%zu pairs with passes on another thread)", w.passOther);
  } else if (w.p.pass && n > 0 && n < static_cast<int>(sizeof(b))) {
    const Summary s = Summarize(Batch(w.pass, k));
    snprintf(b + n, sizeof(b) - n, "; pass on-off %+.4f ms [CI95 %+.4f..%+.4f] sd %.4f MDE %.4f -> %s", s.mean, s.lo,
             s.hi, s.sd, s.mde, Verdict(s, aa, kMinBatches));
  }
  return b;
}

// discard: the pairs are dropped unlogged (the engine state changed since the last drain); returns how many.
inline size_t Drain(Worker& w, bool discard = false) {
  PairRec r;
  bool wrote = false;
  size_t dropped = 0;
  while (g_ring.Pop(&r)) {
    if (r.run != w.run) continue;  // a pair of an earlier run, still in flight at its stop
    if (discard) {
      ++dropped;
      continue;
    }
    const PairMs m = ToMs(r, g_tscHz, g_qpcToUs, w.p.pass);
    Log("%s", PairLine(w.run, r, m).c_str());
    if (w.tsv) fputs(TsvRow(w.run, r, m).c_str(), w.tsv), wrote = true;
    w.pairs++;
    if (PairClean(m, w.p.frames, kHitch)) {
      w.clean++;
      w.rt.push_back(m.rt[kOn] - m.rt[kOff]);
      if (m.passOther) w.passOther++;
      else if (w.p.pass) w.pass.push_back(m.pass[kOn] - m.pass[kOff]);
      w.ft.push_back((m.ft[kOn] + m.ft[kOff]) / 2);
    }
  }
  if (wrote) fflush(w.tsv);
  return dropped;
}

inline void Start(Worker& w, const Params& p) {
  uint32_t on = p.cfgValue, off = p.cfgValue;
  uint32_t held = 0;
  if (p.lever == kLeverRtLeanOff) RtLeanArms(p.mode, p.cfgValue, p.mask, &on, &off, &held);
  w.p = p;
  w.req = p;
  if (p.mode == kModeAB && on == off) {
    static Params refused;
    if (!(refused == p))
      Log("frame ab: not started: FrameAbMask=%u alternates no RtLeanOff bit (bits 8 and 4096 are held: probe back-off "
          "hysteresis, a hook-slot swap); FrameAb=2 is the A/A run",
          p.mask);
    refused = p;
    return;
  }
  // The boundary is taken in pass_timing.h's hook on the render thread (frame_ab.h OnTopPass): no hook, no run.
  if (!ptiming::g_orig) ptiming::Install();
  if (!ptiming::g_orig) {
    static Params refusedNoHook;
    if (!(refusedNoHook == p))
      Log("frame ab: not started: the render-pass hook is not installed (GraphicsCore not loaded yet?); the frame "
          "boundary is taken there; retried every second");
    refusedNoHook = p;
    return;
  }
  w.p.pass = p.pass;
  w.run = g_run.fetch_add(1) + 1;
  w.rt.clear(), w.pass.clear(), w.ft.clear();
  w.pairs = w.clean = w.passOther = 0;
  w.discardPending = false;
  w.tidNoted = false;
  w.droppedAtStart = g_ring.dropped.load();
  {  // what is left in the ring belongs to an earlier run
    PairRec r;
    while (g_ring.Pop(&r)) {
    }
  }
  g_lever.store(p.lever);
  g_val[kOn].store(on);
  g_val[kOff].store(off);
  g_frames.store(p.frames);
  g_guard.store(p.guard);
  g_apply.store(&FrameAbApply);
  g_ownsRtLean.store(p.lever == kLeverRtLeanOff, std::memory_order_release);
  g_passOn.store(w.p.pass);
  g_frameTid.store(0);  // the first thread with a top-level pass after this is the run's render thread
  g_takeovers.store(0);
  w.takeovers = 0;
  g_gen.fetch_add(1, std::memory_order_release);
  SYSTEMTIME st;
  GetLocalTime(&st);
  wchar_t name[80];
  swprintf_s(name, L"frame_ab_%04d%02d%02d_%02d%02d%02d_run%llu.tsv", st.wYear, st.wMonth, st.wDay, st.wHour,
             st.wMinute, st.wSecond, static_cast<unsigned long long>(w.run));
  if (w.tsv) fclose(w.tsv);
  w.tsv = _wfsopen((g_dir + name).c_str(), L"w", _SH_DENYWR);
  if (w.tsv) {
    fprintf(w.tsv, "# frame ab run=%llu lever=%s mode=%s on=%u off=%u frames=%u guard=%u pass=%d tsc_mhz=%.1f\n",
            static_cast<unsigned long long>(w.run), LeverName(p.lever), p.mode == kModeAA ? "A/A" : "A/B", on, off,
            p.frames, p.guard, w.p.pass ? 1 : 0, g_tscHz / 1e6);
    fputs(TsvHeader(), w.tsv);
    fflush(w.tsv);
  }
  Log("frame ab: start run=%llu lever=%s mode=%s on=%u off=%u frames=%u guard=%u pass=%s tsc_mhz=%.1f (%u frames per "
      "pair, first arm alternating; file %ls)%s%s%s",
      static_cast<unsigned long long>(w.run), LeverName(p.lever), p.mode == kModeAA ? "A/A" : "A/B", on, off, p.frames,
      p.guard, w.p.pass ? "on" : "off", g_tscHz / 1e6,
      2 * (p.frames + p.guard), w.tsv ? name : L"not written",
      held ? "; held at the key's value, not alternated:" : "", (held & 8) ? " 8 (probe back-off: hysteresis)" : "",
      (held & kSr2TexFlags) ? " 4096 (texture-bind variant: a hook-slot swap)" : "");
  w.running = true;
  w.lastLog = GetTickCount64();
  g_active.store(true, std::memory_order_release);
}

// The render thread may finish one more frame of the run: ownership of the lever is released a second later
// (Finish), so the worker's apply never races an arm switch.
inline void Stop(Worker& w, const char* why, bool discard = false) {
  if (!w.running) return;
  w.discardPending = discard;
  g_active.store(false, std::memory_order_release);
  g_passOn.store(false);
  w.running = false;
  w.releasePending = true;
  Log("frame ab: stop run=%llu (%s)", static_cast<unsigned long long>(w.run), why);
}

inline void Finish(Worker& w) {
  const size_t discarded = Drain(w, w.discardPending);
  if (w.discardPending)
    Log("frame ab: run=%llu: %zu pairs since the last drain dropped (they may straddle the engine state change)",
        static_cast<unsigned long long>(w.run), discarded);
  w.discardPending = false;
  const uint64_t lost = g_ring.dropped.load() - w.droppedAtStart;
  Log("frame ab: end run=%llu lever=%s mode=%s: %s%s", static_cast<unsigned long long>(w.run), LeverName(w.p.lever),
      w.p.mode == kModeAA ? "A/A" : "A/B", SummaryText(w).c_str(),
      lost ? " (pairs lost: the ring was full)" : "");
  if (w.tsv) fclose(w.tsv), w.tsv = nullptr;
  g_ownsRtLean.store(false, std::memory_order_release);  // ConfigurePerception applies the key again right after
  w.releasePending = false;
}

}  // namespace fabw

// Worker, once a second, before ConfigurePerception.
void TickFrameAb(bool po) {
  using namespace ::frameab;
  using namespace fabw;
  Worker& w = g_w;
  if (!w.firstFrameTick && perfgov::g_frames.load() > 0) w.firstFrameTick = GetTickCount64();
  if (w.releasePending) {
    Finish(w);
    return;  // a new run (changed keys) starts next second
  }
  Params p;
  p.mode = g_cfg.frameAb;
  p.lever = g_cfg.frameAbLever;
  p.mask = g_cfg.frameAbMask;
  p.frames = static_cast<uint32_t>(g_cfg.frameAbFrames);
  p.guard = static_cast<uint32_t>(g_cfg.frameAbGuard);
  p.pass = g_cfg.frameAbPassMs;
  p.cfgValue = g_cfg.rtLeanOff;
  p.enabled = g_enabled.load();
  p.engineOff = g_engineOff.load();
  const ULONGLONG now = GetTickCount64();
  const bool want = !po && !g_collectMissing.load() && p.mode != kModeOff && p.lever != kLeverNone &&
                    !g_benchRunningFlag.load() && w.firstFrameTick && now - w.firstFrameTick >= kStartDelayMs;
  if (w.running && want && p.SameKeys(w.req) && !p.SameEngine(w.req)) {
    Stop(w, "engine state changed (F9 optimisation / kill switch)", true);
    return;
  }
  if (w.running && (!want || !(p == w.req))) {
    Stop(w, !want ? (g_benchRunningFlag.load() ? "a benchmark started" : p.mode == kModeOff ? "FrameAb=0" : "not wanted")
                  : "keys changed");
    return;
  }
  if (!w.running) {
    static int lastBadLever = -1;
    if (p.mode != kModeOff && p.lever == kLeverNone && lastBadLever != g_cfg.frameAbLever) {
      lastBadLever = g_cfg.frameAbLever;
      Log("frame ab: [Bench] FrameAbLever names no lever this build alternates (RtLeanOff); not started");
    }
    if (want) Start(w, p);
    return;
  }
  Drain(w);
  if (!w.tidNoted && w.pairs) {
    w.tidNoted = true;
    Log("frame ab: run=%llu: frame boundaries on render thread %lu (top-level passes; the main collect's frame counter)",
        static_cast<unsigned long long>(w.run), static_cast<unsigned long>(g_frameTid.load()));
  }
  if (g_takeovers.load() != w.takeovers) {
    w.takeovers = g_takeovers.load();
    Log("frame ab: run=%llu: the render thread changed to %lu (%llu changes; no boundary for 2 s on the previous one)",
        static_cast<unsigned long long>(w.run), static_cast<unsigned long>(g_frameTid.load()),
        static_cast<unsigned long long>(w.takeovers));
  }
  if (now - w.lastLog >= static_cast<ULONGLONG>(g_cfg.frameAbLogSec) * 1000) {
    w.lastLog = now;
    Log("frame ab: run=%llu lever=%s mode=%s on=%u off=%u: %s (verdict: frame_ab.py)",
        static_cast<unsigned long long>(w.run), LeverName(w.p.lever), w.p.mode == kModeAA ? "A/A" : "A/B",
        g_val[kOn].load(), g_val[kOff].load(), SummaryText(w).c_str());
  }
}
