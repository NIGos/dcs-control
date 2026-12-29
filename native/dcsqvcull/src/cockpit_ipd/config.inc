// Configuration (config thread writes, render thread reads)
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Configuration (config thread writes; render thread reads)
// ---------------------------------------------------------------------------

std::atomic<int> g_cfgMode{0};  // 0 off, 1 on, 2 observe
std::atomic<bool> g_cfgLighting{false}, g_cfgForward{true}, g_cfgForeign{false};
std::atomic<bool> g_cfgOverlays{true};  // [Perception] CockpitTrueIpdOverlays
std::atomic<bool> g_cfgOvlMvp{true};    // [Perception] CockpitTrueIpdOverlayMvp: the effect buffers' MVPs too
std::atomic<bool> g_cfgOvlRestore{false};  // [Perception] CockpitTrueIpdOverlayRestore: DCS's bytes back after each pass
// [Perception] CockpitTrueIpdOverlayPath (R32): cpu (default) sets DCS's MVP camera per record where DCS builds it
// (ovl_cpu.h; the d3d11 hooks of the overlay passes only observe); d3d11 is the path before R32 (the uploaded
// cPerView and effect MVPs rewritten: it also moves the collimated HUD, R32 2.6), kept for A/B only.
enum : int { kOvlPathCpu = 0, kOvlPathD3d11 = 1 };
std::atomic<int> g_cfgOvlPath{kOvlPathCpu};
inline bool PathCpu() { return g_cfgOvlPath.load(std::memory_order_relaxed) == kOvlPathCpu; }
std::atomic<double> g_cfgShiftMm{0.0};
std::atomic<int> g_logLeft{0};
std::atomic<int> g_prevLogLeft{0};  // [Perception] CockpitTrueIpdPrevLog: frames left of the gPrev trace
std::atomic<bool> g_on{false};     // started: the render-thread paths run
std::atomic<bool> g_fault{false};  // SEH: off for this load
std::atomic<int> g_busy{0};
qvbusy::InFlight g_upBusy;  // OnUploadSeh's callers, the same for DCS's uploads: a lane each with [D3D] PayloadLean (kPlBusy), else two locked adds
// None inside. The flag they read after they counted themselves in (g_on) is written before this is asked (busy_lanes.h).
inline bool NoneInside() { return g_busy.load() == 0 && g_upBusy.Count() == 0; }
// In-flight A/B ([Perception] CockpitTrueIpdToggle): true leaves the cockpit at
// the layer's boosted eye (today's image) until pressed again.
std::atomic<bool> g_userOff{false};
// The explicit stop (g_userOff on) drops the stereo ack, and the layer goes to x1 at once; DCS still renders the frames
// already located at the boosted eye for one or two frames (live 2026-11-29 boostctl: h 0 at frame 1143, the layer's
// scale 1.25 until frame 1145: the cockpit at the boosted eye for 2 frames). The shift is kept while the frame's
// matched record still applies a boost, until the first record at x1 or kPauseHoldFrames frames (a layer that does
// not go to x1: about 0.2 s at 45 fps), counted in frames so the hold is the same at any frame rate (render thread).
struct PauseHold {
  bool paused = false, drained = false;
  uint64_t deadline = 0;
};
constexpr uint64_t kPauseHoldFrames = 10;
PauseHold g_pauseHold;
bool g_pauseKeepNow = false;  // this frame's decision (views 1-3's verified shift follows it)
std::atomic<uint64_t> g_pauseHeldFrames{0};
// True: this frame keeps its shift although paused. boosted: the frame's matched record moves the eyes (h != 0).
inline bool PauseKeepsShift(PauseHold& p, bool paused, bool boosted, uint64_t frame) {
  const uint64_t now = frame;
  if (!paused) {
    p = PauseHold{};
    return false;
  }
  if (!p.paused) p = PauseHold{true, false, now + kPauseHoldFrames};
  if (p.drained) return false;
  if (!boosted || now >= p.deadline) {
    p.drained = true;  // x1 reached (or the deadline): from here the pause is h 0, whatever a late record says
    return false;
  }
  return true;
}
// Waits that belong to the clock are written in frames at 45 fps and scaled to the frame rate: as many seconds at 30 and
// at 90 fps, and a hitch counts as one frame of them (render thread).
constexpr double kWaitFps = 45;
double g_waitFps = kWaitFps;
bool g_waitFpsFixed = false;  // tests: their frames have no real rate
inline void NoteFramePeriod(double s) {
  if (!g_waitFpsFixed && s > 1 / 125.0 && s < 1 / 15.0) g_waitFps += (1 / s - g_waitFps) / 32;
}
inline int WaitFrames(int at45) { return std::max(1, static_cast<int>(std::lround(at45 * g_waitFps / kWaitFps))); }
// R128: [Perception] CockpitIpdDormant (default 1): frames at scale 1 skip the work nothing uses at h 0.
std::atomic<bool> g_cfgDormant{true};
inline void SetDormant(bool on) { g_cfgDormant.store(on, std::memory_order_relaxed); }
// Small exact levers 2026-12-03 (perf-ground OFFLINE.md R3): [Perception] CockpitTrueIpdOwnshipOneRead (module default 0,
// the app writes 1 with the ownship; [D3D] SmallExactOff=1 holds it off for the A/B). The ownship scan (OwnNearCount)
// takes an item's origin from the transform it has just read (ItemXfRaw) instead of reading the item a second time
// (ItemOriginRaw): the same floats, the same norm test through the same function (OriginFromRows), so the same result.
std::atomic<bool> g_cfgOwnOneRead{false};
inline void SetOwnOneRead(bool on) { g_cfgOwnOneRead.store(on, std::memory_order_relaxed); }
// Its counters (render thread writes, the worker's small exact line reads): items whose origin came from the one read,
// items read a second time (key off, or the transform not readable), and the scan's own time (QPC ticks, both arms).
std::atomic<uint64_t> g_ownOneReadItems{0}, g_ownTwoReadItems{0}, g_ownScanTicks{0}, g_ownScanCalls{0};
// Render-thread efficiency round (artifacts\efficiency-audit-2026-12-05\B_RENDERTHREAD.md): exact speed-ups of our
// render-thread paths, each a bit of [D3D] RtLeanOff (default 0: all on; a set bit holds that lever off, live; 3 = the
// old code everywhere, for the A/B):
//   1 kLeanOwnScan  the ownship scan (OwnNearCount) prefetches the entries, items and sbPositions elements it reads a
//                   few entries ahead, and skips the norm test of an item already beyond kOwnNearDist (it was dropped
//                   after the test either way);
//   2 kLeanDrawPre  fixation_depth.h DrawPre: a draw that only the DLSS masks look at skips the RTV / viewport reads
//                   nothing in that draw uses.
// (A third one, the draw hooks' cost scope batched per thread instead of one locked add per draw, was measured and
// left out: ~8 ns per draw, and the cost lines and their tests read the counters right after a scope.)
// None changes a D3D11 call that sets state, draws or uploads, nor a value any decision reads.
enum : uint32_t { kLeanOwnScan = 1, kLeanDrawPre = 2, kLeanAll = 3 };
std::atomic<uint32_t> g_leanOff{0};
inline void SetRtLeanOff(uint32_t bits) { g_leanOff.store(bits & kLeanAll, std::memory_order_relaxed); }
inline bool Lean(uint32_t bit) { return (g_leanOff.load(std::memory_order_relaxed) & bit) == 0; }
// Its counters (one writer, the render thread: a plain load and store, no locked add; the log lines read them).
std::atomic<uint64_t> g_leanDrawPreFast{0};  // draws DrawPre handled on the masks-only path
inline void LeanCount(std::atomic<uint64_t>& c, uint64_t n = 1) {
  c.store(c.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
}
// Seams and diagnostics (the off-path tests read them).
std::atomic<uint64_t> g_gbInstallCalls{0}, g_boostOpens{0}, g_starts{0};
std::wstring g_boostNameOverride;  // tests: their own mapping name

inline bool Observe() { return g_cfgMode.load(std::memory_order_relaxed) == 2; }
inline bool Wanted() { return g_cfgMode.load() != 0 && !g_cfgForeign.load(); }
// Perception audit 2026-11-28 (2): the app turns Depth boost off live by writing PupilShift.ini Enabled=0 and
// CockpitTrueIpd=0, read independently. An engine that read its key first stopped correcting while the layer still
// applied the boosted eye distance (the cockpit at the boosted eye for up to a second). So CockpitTrueIpd 1 -> 0 while
// on drains: the engine keeps patching (mode 1) until the layer's BoostOut shows nothing applied for a frame (or
// kDrainMs pass); DrainTick (once per second) then lets the mode go to 0. The frame with h = 0 sends the previous
// frame's correction (dp), so the stop leaves no cockpit motion vector wrong.
constexpr ULONGLONG kDrainMs = 3000;
std::atomic<bool> g_draining{false};
std::atomic<ULONGLONG> g_drainDeadline{0};
std::atomic<int> g_drainTo{0};
std::atomic<uint64_t> g_drains{0};
// Bumped when the stored previous-frame shift is dropped without a frame that sent it (Stop, ResetRender): the
// cockpit motion export flags its next slot reset (cockpit_mask.h), instead of one frame of wrong cockpit MVs.
std::atomic<uint64_t> g_mvBreaks{0};
int DrainDecide(int mode, bool foreignConfigured);  // (below Configure)
// The render-thread paths patch, split or classify only while this is true:
// started, no fault of ours and none of fixation_depth.h's (whose boundary
// callback then stops; a pass of ours that is still open is closed by its
// fault path, OnBoundary). g_on stays set after a fault: only Stop clears it,
// after draining g_busy, so a pass open at the fault is still closed (its
// restore and its arm) on the render thread.
inline bool Active() {
  return g_on.load(std::memory_order_relaxed) && !g_fault.load(std::memory_order_relaxed) &&
         !::fixdepth::g_fault.load(std::memory_order_relaxed);
}
// The cPerView upload entries are armed in G-buffer passes only while this is true.
inline bool WantUploads() { return Active(); }
