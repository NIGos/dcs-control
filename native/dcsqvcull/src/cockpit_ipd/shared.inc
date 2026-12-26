// Shared memory: BoostOut, the gaze ring, the StereoAck block; the statistics
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Shared memory: BoostOut (read-only) and the gaze ring (fixation_depth.h's
// GazeOut mapping, when it is open)
// ---------------------------------------------------------------------------

HANDLE g_boostMap = nullptr;
std::atomic<void*> g_boostView{nullptr};
ULONGLONG g_lastBoostTry = 0;
bool g_boostMissingLogged = false;

std::wstring BoostName() {
  if (!g_boostNameOverride.empty()) return g_boostNameOverride;
  return perc_sfx::Name(psh::boost_block_name);  // R79: the shared suffix rule (perception_suffix.h)
}

// Config thread: once per second while missing.
void OpenBoost(bool force = false) {
  if (g_boostView.load()) return;
  const ULONGLONG now = GetTickCount64();
  if (!force && g_lastBoostTry && now - g_lastBoostTry < 1000) return;
  g_lastBoostTry = now;
  const std::wstring name = BoostName();
  g_boostOpens++;
  HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
  if (!h) {
    if (!g_boostMissingLogged) Log("cockpit ipd: %ls not found (no Depth boost layer yet); retried once per second", name.c_str());
    g_boostMissingLogged = true;
    return;
  }
  void* v = MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(psh::BoostOut));
  if (!v) {
    CloseHandle(h);
    return;
  }
  g_boostMap = h;
  g_boostView = v;
  Log("cockpit ipd: %ls opened (Depth boost layer)", name.c_str());
}

void CloseBoost() {
  if (void* v = g_boostView.exchange(nullptr)) UnmapViewOfFile(v);
  if (g_boostMap) CloseHandle(g_boostMap);
  g_boostMap = nullptr;
  g_lastBoostTry = 0;
  g_boostMissingLogged = false;
}

// ---------------------------------------------------------------------------
// StereoAck: Local\DcsVrCockpitStereo_v1 (engine to layer; CockpitStereo in
// dcsvr_perception_shm.h)
// ---------------------------------------------------------------------------
// While CockpitTrueIpd is 1 or 2 (started), the block is created or opened
// (CreateFileMapping, the DCSVR_PERCEPTION_SHM_SUFFIX suffix as BoostOut) and
// EndFrame writes it once per rendered frame on the render thread (seqlock):
//   active    CockpitTrueIpd=1, not paused by the in-flight key (g_userOff),
//             not faulted, not inert (pairing fault, k, self-check, axis,
//             gPrevFrameViewProj refuted), and BoostOut read and fresh (not
//             stale, not dry); the scale may be 1 (the cockpit is at the true
//             eye distance whatever the scale). Hysteresis: an active ack
//             stays active while BoostOut is not fresh for up to 150 ms
//             (g_ackHoldMs, under the layer's 200 ms freshness), so a
//             transient gap does not take the layer out of dual-camera mode;
//             the key pause and the health conditions clear it at once;
//   observing CockpitTrueIpd=2;
//   engineFrame our frame counter (g_frame); qpc QueryPerformanceCounter.
// The layer takes the ack as fresh while qpc is less than 200 ms old. Stop
// writes flags 0 once, then unmaps. CockpitTrueIpd=0: never created or written.
constexpr uint32_t kStereoActive = psh::cockpit_stereo_flags::active;
constexpr uint32_t kStereoObserve = psh::cockpit_stereo_flags::observing;
struct StereoAckFields {
  uint32_t flags = 0;
  uint64_t engineFrame = 0;
  int64_t qpc = 0;
};
// The values of one write (pure). active: the conditions above except the
// pause; paused: the in-flight key (clears active).
inline StereoAckFields StereoAckCompose(bool active, bool observe, bool paused, uint64_t engineFrame, int64_t qpc) {
  StereoAckFields v;
  v.flags = (active && !observe && !paused ? kStereoActive : 0u) | (observe ? kStereoObserve : 0u);
  v.engineFrame = engineFrame;
  v.qpc = qpc;
  return v;
}
inline void StereoAckWrite(psh::CockpitStereo* block, const StereoAckFields& v) {
  if (!block) return;
  psh::CockpitStereo b{};
  b.flags = v.flags;
  b.reserved = 0;
  b.engineFrame = v.engineFrame;
  b.qpc = v.qpc;
  psh::seqlock_write(block, b);
}
inline int64_t QpcNow() {
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return q.QuadPart;
}

std::wstring g_ackNameOverride;                       // tests: their own mapping name
psh::SharedBlock<psh::CockpitStereo> g_ackBlock;      // config thread opens / closes
std::atomic<psh::CockpitStereo*> g_ackView{nullptr};  // render thread writes through it
ULONGLONG g_lastAckTry = 0;
bool g_ackFailLogged = false;
std::atomic<uint64_t> g_ackOpens{0}, g_ackWrites{0};

std::wstring AckName() {
  if (!g_ackNameOverride.empty()) return g_ackNameOverride;
  return perc_sfx::Name(psh::cockpit_stereo_block_name);  // R79: the shared suffix rule (perception_suffix.h)
}

// Config thread (Start, then TickCfg once per second while it failed).
void OpenAck(bool force = false) {
  if (g_ackView.load()) return;
  const ULONGLONG now = GetTickCount64();
  if (!force && g_lastAckTry && now - g_lastAckTry < 1000) return;
  g_lastAckTry = now;
  const std::wstring name = AckName();
  g_ackOpens++;
  if (!g_ackBlock.open(name.c_str(), nullptr)) {
    if (!g_ackFailLogged) Log("cockpit ipd: %ls could not be created (%lu); retried once per second", name.c_str(), GetLastError());
    g_ackFailLogged = true;
    return;
  }
  g_ackView = g_ackBlock.get();
  Log("cockpit ipd: %ls open (stereo ack to the Depth boost layer)", name.c_str());
}

// Stop (the render thread drained): flags 0 once, then unmapped.
void CloseAck(uint64_t engineFrame) {
  if (psh::CockpitStereo* b = g_ackView.exchange(nullptr)) StereoAckWrite(b, StereoAckFields{0, engineFrame, QpcNow()});
  g_ackBlock.close();
  g_lastAckTry = 0;
  g_ackFailLogged = false;
}

// ---------------------------------------------------------------------------
// Statistics
// ---------------------------------------------------------------------------

struct Stats {
  std::atomic<uint64_t> frames{0}, framesPatched{0}, offStale{0}, offScale1{0}, offForeign{0}, offFault{0},
      offNext{0}, offView0{0}, offMulti{0}, offInert{0}, tooBig{0}, gbExecs{0}, ckExecs{0}, ckNotHmd{0},
      tagOther{0}, idFail{0}, gbPatched{0}, fwdPatched{0}, fwdPasses{0}, fwdNoArm{0}, uploadsSeen{0},
      patched{0}, observed{0}, restored{0}, partialBox{0}, subNz{0}, bigSrc{0}, unknownBuf{0}, selfFail{0},
      camFar{0}, failNoUpload{0}, tail{0}, stencilOk{0}, stencilMismatch{0}, stencilWorld{0}, prevOk{0},
      prevBad{0}, boostReads{0}, boostTorn{0}, gazeReads{0}, nested{0}, learned{0}, badBound{0},
      lightSplit{0}, lightSkip{0}, lightArms{0}, lightNoCopy{0}, offDry{0}, fwdFail{0}, fwdFailNoArm{0}, fwdFailArmLost{0}, fwdFailUnpatched{0}, ambiguous{0},
      restFull{0};
  // Forward passes armed inside another feature's in-pass arm; such arms handed over at that feature's end.
  std::atomic<uint64_t> fwdNested{0}, fwdHandover{0};
  // Frame pairing ambiguous across a scale step (Matcher::kAmbH): frames, then views 1-3 on the record
  // |C1 - C0| verified, or not decisive (views 1-3 keep view 0's smallest shift).
  std::atomic<uint64_t> pairAmb{0}, pairAmbVerified{0}, pairAmbUnverified{0};
  // "Fast head-turn compensation": frames with a line from the layer; another record's taken at the latch (measured before the frame
  // renders) and only at view 1 (view 0 had the wrong one).
  std::atomic<uint64_t> lineFrames{0}, linePicked{0}, lineLate{0};
  // gPrevFrameViewProj (R6): the camera of its eye (d_t common to the views), the store, the gate.
  std::atomic<uint64_t> relRef{0}, relOk{0}, relBad{0}, relNoStore{0}, relNoCentre{0}, storeMis{0}, prevGate{0},
      offPrevRel{0}, xfStd{0}, xfOther{0}, xfAlt{0}, capOnly{0};
  std::atomic<uint64_t> rebase[4] = {};  // reference view's d_t explained by gOrigin: k 0, +1, -1, none
  // Overlay passes (CockpitTrueIpdOverlays): armed, not armed, nested in another feature's arm; cPerView
  // uploads seen / patched / of another camera (forwarded); failed passes; passes without a cPerView upload.
  std::atomic<uint64_t> ovlPasses{0}, ovlNoArm{0}, ovlNested{0}, ovlUploads{0}, ovlPatched{0}, ovlOtherCam{0},
      ovlFail{0}, ovlNoUpload{0};
  // The probe of their other constant-buffer uploads: examined, with an MVP of the view's camera, with its VP itself.
  std::atomic<uint64_t> ovlProbe{0}, ovlProbeMvp{0}, ovlProbeVp{0};
  // Lighting split per view-frame: arm refused (no depth texture), arm not obtained, no draw seen at the pass
  // end (the draw went past the hook), draws seen but none split (b7 not at the true eye), passes with more than
  // one draw; view-frames whose G-buffer moved but whose cockpit was lit from the boosted eye.
  std::atomic<uint64_t> lightNoDepth{0}, lightArmFail{0}, lightNoDraw{0}, lightUnsplit{0}, lightMulti{0},
      lightMiss{0};
  // StereoAck: active -> inactive transitions (the layer logs "gone") by reason: BoostOut not fresh (stale /
  // dry) for longer than the hold, not healthy (fault, inert, gPrev refuted), paused (the in-flight key).
  std::atomic<uint64_t> ackDrops{0}, ackDropBoost{0}, ackDropHealth{0}, ackDropPause{0};
  // StereoAck hysteresis: frames kept active while BoostOut was not fresh (within kAckHoldMs), gaps bridged.
  std::atomic<uint64_t> ackHeld{0}, ackBridged{0};
  // Overlay MVPs (CockpitTrueIpdOverlayMvp): effect-buffer uploads examined / patched (matrices), observed;
  // skipped: no MVP of the view's camera, refused matrices only, no restore entry, too big, sub != 0; overlay
  // passes of a moved view in which no MVP was patched.
  // examined = patched + observed + none + implOnly + restFull + big; mixed: patched uploads that also held a
  // refused matrix; rejMatrices / far: matrices refused / patched with an origin beyond kMvpFarDist.
  std::atomic<uint64_t> mvpSeen{0}, mvpPatched{0}, mvpMatrices{0}, mvpObserved{0}, mvpNone{0}, mvpImplOnly{0},
      mvpMixed{0}, mvpRejMatrices{0}, mvpFar{0}, mvpRestFull{0}, mvpBig{0}, mvpSub{0}, mvpPassNone{0};
  // Overlay passes whose upload entries were found switched by d3d11 (a table toggle not repaired in time: later
  // effect uploads of the pass may have gone past) at the pass end / at a draw (probe), and Flush /
  // ExecuteCommandList calls inside an overlay pass (each repaired at once).
  std::atomic<uint64_t> ovlArmLost{0}, ovlDrawSlotLost{0}, ovlToggles{0};
  // Overlay draw probe (the first kOvlDrawProbe overlay passes per load): draws seen, draws with a bound VS / PS
  // constant buffer that this view's earlier overlay pass restored to DCS's bytes and that was not uploaded again
  // in this pass (it is drawn with the boosted eye's matrices), passes with such a draw.
  std::atomic<uint64_t> ovlProbeDraws{0}, ovlStaleDraws{0}, ovlStalePasses{0}, ovlProbePasses{0};
  // ... draws with a bound effect buffer that their pass did not upload through our hooks; Maps of constant buffers.
  std::atomic<uint64_t> ovlDrawsUnseen{0}, ovlMapCb{0};
  // Overlay passes' upload entries found switched at a re-arm point other than our own upload; toggle points
  // (Flush / Map / GetData) called on DCS's context from another thread.
  std::atomic<uint64_t> ovlMidLoss{0}, tpOtherThread{0};
  // Context-table toggles (fixation_depth.h): Flush / ExecuteCommandList inside one of our arms, tables put back
  // to d3d11's normal entries (by our private upload) at a toggle or at an arm, upload entries armed onto a
  // toggled table before that existed.
  std::atomic<uint64_t> tblToggles{0}, tblNormalized{0}, tblNormArm{0};
  // Frame pairing: latches without a new record served from the ring (carried: the record / latch phase names
  // it; late: the newest one stands in), early records; ambiguous steps while the stereo ack was active.
  std::atomic<uint64_t> carried{0}, carriedLate{0}, ambAckActive{0};
  // Frames off (offNext / offMulti / offView0) whose cockpit views still got the gPrev tail (motion vectors).
  std::atomic<uint64_t> offTail{0};
  // Uploads on DCS's immediate context from a thread other than the render thread (forwarded untouched).
  std::atomic<uint64_t> usOtherThread{0};
  // Lighting: the lighting pass's cPerView forwarded at the true eye (restored at the pass end); arms whose draw
  // was not seen with that b7 bound (cockpit lit from the true eye, world pixels too), or without it.
  std::atomic<uint64_t> lightFwd{0}, lightNoDrawTrue{0};
  // R32 4.5: in-pass arms found "normal, not ours" at a toggle point (a toggled entry called since d3d11's toggle
  // wrote its normal entries over our hooks) and repaired there; per call in fixation_depth.h's g_tpNormalRepair.
  std::atomic<uint64_t> tpNormalRepair{0};
  // Overlay passes observed on the cpu path whose upload entries were lost (fewer observer samples; no image change).
  std::atomic<uint64_t> ovlObsLost{0};
  std::atomic<uint64_t> ovlLearnPasses{0};  // cpu path: overlay passes armed at h 0 only for the learner
};
Stats g_st;
// Render-thread cost of cockpit ipd's hooks (QPC ticks), by part: uploads, overlay-pass draw hooks, the
// G-buffer observer, the pass boundaries (arms / pass ends / restores), the cpu overlay path (ovl_cpu.h: our part
// of the record replay and filter hooks, without DCS's own work inside them, and its frame end). Logged per frame
// in microseconds.
// R126: the scopes count TSC ticks (__rdtsc, about 7 ns here) instead of two QueryPerformanceCounter calls (16 ns
// each): a scope costs about 15 ns instead of 36 (R126 doc, 9800X3D), and every hooked draw, armed upload
// and overlay record takes one. LogStats converts with TscPerSec (invariant TSC: one rate for the session). Only the
// logged cost numbers depend on it, nothing the hooks decide.
enum CostPart { kCostUpload = 0, kCostDraw, kCostObserver, kCostBoundary, kCostOvlCpu, kCostParts };
std::atomic<uint64_t> g_cost[kCostParts] = {};
struct CostScope {
  int part;
  uint64_t t0;
  // [Log] CostTiming=0 (default): no rdtsc and no locked add (qvcost::On, cost_timing.h); the cost line then logs no costs.
  explicit CostScope(int p) : part(qvcost::On() ? p : -1), t0(part >= 0 ? __rdtsc() : 0) {}
  ~CostScope() {
    if (part >= 0) g_cost[part].fetch_add(__rdtsc() - t0, std::memory_order_relaxed);
  }
};
// R126: a scope that times only when `on` (fixation_depth.h's draw hooks: far depth's own draw arms run with cockpit
// ipd off too, and its cost line is logged only while it is on).
struct CostScopeIf {
  int part;
  uint64_t t0;
  CostScopeIf(int p, bool on) : part(on && qvcost::On() ? p : -1), t0(part >= 0 ? __rdtsc() : 0) {}
  ~CostScopeIf() {
    if (part >= 0) g_cost[part].fetch_add(__rdtsc() - t0, std::memory_order_relaxed);
  }
};
// TSC ticks per second, measured once against QPC over 2 ms (LogStats' thread: the config thread, or a test's).
double TscPerSec() {
  static double rate = 0;
  if (rate > 0) return rate;
  LARGE_INTEGER f, a, b;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&a);
  const uint64_t t0 = __rdtsc();
  do {
    QueryPerformanceCounter(&b);
  } while (b.QuadPart - a.QuadPart < f.QuadPart / 500);
  const uint64_t t1 = __rdtsc();
  rate = static_cast<double>(t1 - t0) * static_cast<double>(f.QuadPart) / static_cast<double>(b.QuadPart - a.QuadPart);
  return rate;
}
std::mutex g_traceMutex;
std::vector<std::string> g_trace;  // render thread fills (under g_traceMutex), Tick logs
double g_lastH = 0, g_lastScale = 1;
double g_lastBoostH = NAN;  // R77: the last latch's Frame::boostH (tests, diagnostics)
int g_lastPath = 0;

void TraceLine(const char* fmt, ...) {
  char line[400];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  std::lock_guard<std::mutex> lock(g_traceMutex);
  if (g_trace.size() < 6000) g_trace.emplace_back(line);
}
