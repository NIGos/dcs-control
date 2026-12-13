// Frame contract ([Contract] Enable, default kContractDefault = 0, main/config.inc; fable audit 2026-12-07, ED-WISHLIST.md section D):
// ONE place in the payload that states, per DCS frame, what Eagle Dynamics would give as a runtime contract, built
// from what the module already infers, with self-checks. Passive: it reads what other parts already see and changes
// nothing DCS draws or does. Shared-memory side: contract_shm.h (Local\DcsVrFrameContract_v1); worker side:
// main/contract_tick.inc; parser: tools\contract_report.py.
//
// Sources (nothing new is hooked; every tap is one relaxed load while off, contract_taps.h):
//   frames and passes   diag_kit.h dpass::OnBoundary (pass_timing.h's g_diagBoundary, the [Diag] instruments' chain):
//                       a frame at the first top-level pass after perfgov's collect counter moved; each pass's
//                       stable id from its inline / RTTI name (PassIdOf, refining dpass::Classify), cached per pass
//                       object as dpass's own cache does.
//   views               HMD views by the CopyToHMDPass ordinal (DCS renders periphery L, periphery R, focus L,
//                       focus R, each a LightsBuffersPass ... CopyToHMDPass run: periph_lod.h, fixation_depth.h),
//                       checked against DCS's per-view depth target (fixation_depth.h's G-buffer capture through
//                       fcttap::g_depth; titem::ViewMap, review 3's B1 rule: learnt from a clean QV-shaped frame, then
//                       authoritative). Shadow views: each top-level CascadeShadowPass (index at pass+0x60,
//                       gpt::CascadeOfGuarded) and the flat shadow pass. A LightsBuffersPass run that ends without
//                       CopyToHMDPass is a sensor view (MFD, TGP, mirror).
//   cameras             the collect hook's classified views (views.inc Prepare, fcttap::g_collect): apex, axis,
//                       image-plane corners and the collection's view-projection of the HMD views, in collect order.
//   content time        DCS's own xrLocateViews call for the frame (cockpit_time.h's ring, paired by the frame's
//                       displayTime as ctime::PickLocate does; fcttap::g_wantLocate keeps the ring recording),
//                       and DCS's model time (World.dll wTime::modelTime) at that call and at the frame's first pass.
//   raw model time      (revision 2, [Contract] RawModelTime, default 1 inside Enable) DCS's own sample of the world
//                       clock for the frame, the value its per-frame function takes first (wTime::GetModelTimeRaw):
//                       Frame::rawModelTime at the frame's first pass, rawmt (raw_model_time.h) says from where.
//                       Display time: DCS's XrFrameEndInfo::displayTime (fcttap::g_xrEnd from the cockpit mask's
//                       xrEndFrame hook) = the predictedDisplayTime its xrWaitFrame returned. Without the cockpit mask
//                       export (Framegen off) there is no xrEndFrame / xrLocateViews hook: frames end at the next
//                       frame's start and the content time is the frame's first pass (content_source::begin).
//   HUD range           each HMD view's OverlayHDRPass (pre-tone-map HUD / HMCS, R89) and OverlayLDRPass begin / end.
//   events              the loader's mission events (exports.inc OnMissionEvent -> NoteMissionEvent) and
//                       scene_cut.h's cuts (gap: load / rebuild; jump / turn: F1 / F2 / F10, respawn): each raises
//                       the scene generation.
// Self-checks (cumulative in the block, per window in the log line): unknown passes (pass_id::other), unknown views
// (an HMD ordinal past 3, a view with no type), HMD view count against the collect's, ordinal vs depth identity,
// content time missing / backwards, model time backwards / same, |d(display - content)| > 50 ms, frames without
// xrEndFrame. The display-minus-content step (d(display) - d(content) per frame, the A2 model's per-frame judder
// metric, tools\fgpace\contract_ct.py) and the model-time step against the pose clock are logged as sd / p95.
// One "frame contract:" line every [Contract] LogSec seconds (FormatLine; parser tools\contract_report.py).
//
// In-process API (for the payload's own parts; nothing uses it yet, see the switch list in the round's report):
// fct::Latest (the newest finished frame), fct::SceneGeneration, and on the render thread fct::RtPassId /
// fct::RtViewType (the pass and the view open now).
//
// Never touched: ED's terrain zone check, the decoder-adjacent functions, metashaders.edce.
// Included once from main.cpp (main/features.inc, last) inside its anonymous namespace: uses dpass, titem, gpt,
// fixdepth::cmask::ctime, scenecut, perfgov, perc_sfx, g_quadFrame, g_tscHz, Log.
#pragma once


namespace fct {

namespace dfc = dcsvr_frame_contract;
namespace fct_ct = fixdepth::cmask::ctime;

// ---------------------------------------------------------------------------
// Pure parts (offline tested)
// ---------------------------------------------------------------------------

// The stable pass id of a pass from its RTTI and inline names (either may be empty).
inline uint8_t PassIdOf(const char* rtti, const char* inl) {
  auto any = [&](const char* w) { return dpass::Has(rtti, w) || dpass::Has(inl, w); };
  if (inl && strcmp(inl, "CopyToHMDPass") == 0) return dfc::pass_id::copy_to_hmd;
  if (inl && strcmp(inl, "LightsBuffersPass") == 0) return dfc::pass_id::lights_buffers;
  if (any("OverlayHDR")) return dfc::pass_id::overlay_hdr;
  if (any("OverlayLDR") || any("GUIPass")) return dfc::pass_id::overlay_ldr;
  if (any("ToneMapping")) return dfc::pass_id::tonemap;
  switch (dpass::Classify(rtti, inl)) {
    case dpass::kGBuffer: return dfc::pass_id::gbuffer;
    case dpass::kCascade: return dfc::pass_id::shadow_cascade;
    case dpass::kFlat: return dfc::pass_id::shadow_flat;
    case dpass::kTerrain: return dfc::pass_id::terrain;
    case dpass::kForward: return dfc::pass_id::forward;
    case dpass::kTransparent: return dfc::pass_id::transparent;
    case dpass::kPost: return dfc::pass_id::post;
    case dpass::kDlss: return dfc::pass_id::dlss;
    default: return dfc::pass_id::other;
  }
}
const char* const kPassNames[dfc::pass_id::count] = {"other", "gbuffer", "cascade", "flat", "terrain", "forward",
                                                    "transparent", "overlay_hdr", "tonemap", "post", "dlss",
                                                    "overlay_ldr", "copy_to_hmd", "lights_buffers"};

// The type of the HMD view with CopyToHMDPass ordinal `ord` in a frame expected to have `expect` HMD views (4 quad
// views, 2 stereo; 0 unknown: taken as 4 when ord >= 2 was seen before, else by the ordinal alone).
inline uint8_t HmdType(int ord, int expect) {
  if (ord < 0) return dfc::view_type::unknown;
  if (expect == 2) return ord == 0 ? dfc::view_type::stereo_left : ord == 1 ? dfc::view_type::stereo_right
                                                                             : dfc::view_type::hmd_extra;
  switch (ord) {
    case 0: return dfc::view_type::periphery_left;
    case 1: return dfc::view_type::periphery_right;
    case 2: return dfc::view_type::focus_left;
    case 3: return dfc::view_type::focus_right;
    default: return dfc::view_type::hmd_extra;
  }
}

// The window the worker logs (render thread fills, worker takes at a frame end).
constexpr int kJudderCap = 4096;
struct Window {
  uint64_t frames = 0, hmdViews = 0, shadowViews = 0, sensorViews = 0, passes = 0, unknownPasses = 0;
  uint64_t unknownViews = 0, viewCountBad = 0, depthMismatch = 0, depthViews = 0, ctPose = 0, ctBegin = 0;
  uint64_t ctBackwards = 0, simBackwards = 0, simSame = 0, latencyOutliers = 0, xrEnd = 0, events = 0;
  uint64_t hudViews = 0, selfTicks = 0;
  bool depthLearnt = false;
  // d(display) - d(content) per consecutive pair (ms): sum, squares, and the absolute values (p95)
  uint64_t jn = 0;
  double js = 0, jss = 0;
  float jabs[kJudderCap];
  // d(sim) - d(pose) per consecutive pair (ms)
  uint64_t sn = 0;
  double ss = 0, sss = 0;
  // [Contract] LuaCrossCheck: the pairing's model time minus the Lua hook's newest DCS.getModelTime (ms)
  uint64_t ln = 0, lsame = 0;
  double ls = 0, lss = 0;
  // Revision 2 (RawModelTime): d(raw model time) - d(pose) per consecutive pair (ms), the raw clock against the pose
  // clock as sn / ss / sss do for the quantized one; the pairs where the raw time went backwards or stood still.
  uint64_t rn = 0, rawBack = 0, rawSame = 0;
  double rs = 0, rss = 0;
};

inline double Sd(uint64_t n, double s, double ss) {
  if (n < 2) return 0;
  const double m = s / n, v = (ss - n * m * m) / (n - 1);
  return v > 0 ? std::sqrt(v) : 0;
}
inline double P95(const float* a, uint64_t n) {
  if (!n) return 0;
  std::vector<float> v(a, a + n);
  const size_t k = static_cast<size_t>(std::ceil(0.95 * v.size())) - 1;
  std::nth_element(v.begin(), v.begin() + k, v.end());
  return v[k];
}

// LuaCrossCheck fields: lua_n samples, lua_dsim the mean and lua_dsim_sd the sd of (pairing model time - the Lua
// hook's newest model time) in ms, lua_same those exactly equal. raw_n / raw_back / raw_same / raw_step_mean /
// raw_step_sd (revision 2, at the end of the line): the pairs of frames with a raw model time and a pose, the raw time
// going backwards / not moving between two frames, and the mean and sd of d(raw) - d(pose) in ms (tracks the pose
// clock when the mean is ~0 and the sd under ~0.3 ms).
// One line: "frame contract: sec=.. frames=.. fps=.. | views hmd=.. shadow=.. sensor=.. unknown=.. count_bad=..
// depth=learnt|no depth_views=.. mismatch=.. | passes=.. unknown_passes=.. hud=.. | content pose=.. begin=..
// back=.. sim_back=.. sim_same=.. | judder_sd=.. judder_p95=.. judder_n=.. outliers=.. sim_step_sd=.. sim_n=.. |
// xr_end=.. events=.. scene=.. reader=.. self_us=..". Per-frame means for views / passes; counts otherwise.
inline std::string FormatLine(const Window& w, double sec, uint32_t scene, bool reader, double tscHz) {
  const double f = w.frames ? static_cast<double>(w.frames) : 1.0;
  char b[1100];
  snprintf(b, sizeof(b),
           "frame contract: sec=%.1f frames=%llu fps=%.1f | views hmd=%.2f shadow=%.2f sensor=%.2f unknown=%llu "
           "count_bad=%llu depth=%s depth_views=%llu mismatch=%llu | passes=%.1f unknown_passes=%llu hud=%.2f | "
           "content pose=%llu begin=%llu back=%llu sim_back=%llu sim_same=%llu | judder_sd=%.3f judder_p95=%.3f "
           "judder_n=%llu outliers=%llu sim_step_sd=%.3f sim_n=%llu | xr_end=%llu events=%llu scene=%u reader=%d "
           "self_us=%.2f | lua_n=%llu lua_dsim=%.3f lua_dsim_sd=%.3f lua_same=%llu | raw_n=%llu raw_back=%llu "
           "raw_same=%llu raw_step_mean=%.3f raw_step_sd=%.3f",
           sec, static_cast<unsigned long long>(w.frames), sec > 0 ? w.frames / sec : 0.0, w.hmdViews / f,
           w.shadowViews / f, w.sensorViews / f, static_cast<unsigned long long>(w.unknownViews),
           static_cast<unsigned long long>(w.viewCountBad), w.depthLearnt ? "learnt" : "no",
           static_cast<unsigned long long>(w.depthViews), static_cast<unsigned long long>(w.depthMismatch),
           w.passes / f, static_cast<unsigned long long>(w.unknownPasses), w.hudViews / f,
           static_cast<unsigned long long>(w.ctPose), static_cast<unsigned long long>(w.ctBegin),
           static_cast<unsigned long long>(w.ctBackwards), static_cast<unsigned long long>(w.simBackwards),
           static_cast<unsigned long long>(w.simSame), Sd(w.jn, w.js, w.jss),
           P95(w.jabs, std::min<uint64_t>(w.jn, kJudderCap)), static_cast<unsigned long long>(w.jn),
           static_cast<unsigned long long>(w.latencyOutliers), Sd(w.sn, w.ss, w.sss),
           static_cast<unsigned long long>(w.sn), static_cast<unsigned long long>(w.xrEnd),
           static_cast<unsigned long long>(w.events), scene, reader ? 1 : 0,
           tscHz > 0 ? w.selfTicks / f * 1e6 / tscHz : 0.0, static_cast<unsigned long long>(w.ln),
           w.ln ? w.ls / w.ln : 0.0, Sd(w.ln, w.ls, w.lss), static_cast<unsigned long long>(w.lsame),
           static_cast<unsigned long long>(w.rn), static_cast<unsigned long long>(w.rawBack),
           static_cast<unsigned long long>(w.rawSame), w.rn ? w.rs / w.rn : 0.0, Sd(w.rn, w.rs, w.rss));
  return b;
}

// QPC ticks to ns (no overflow for any QPC value).
inline int64_t QpcNs(int64_t q, int64_t freq) {
  return freq > 0 ? q / freq * 1000000000LL + q % freq * 1000000000LL / freq : 0;
}

// The self-checks between two consecutive finished frames (pure; offline tested). `event`: an event came between
// them (load, mission change, cut): nothing compared. Adds to `w` and `c`.
inline void CompareFrames(const dfc::Frame& prev, const dfc::Frame& cur, bool event, int64_t qpcFreq, Window& w,
                          dfc::SelfCheck& c) {
  if (event || prev.seq == 0) return;
  if (cur.contentQpc && prev.contentQpc && cur.contentQpc <= prev.contentQpc) ++w.ctBackwards, ++c.contentBackwards;
  if ((cur.flags & dfc::frame_flags::sim) && (prev.flags & dfc::frame_flags::sim)) {
    if (cur.simTime < prev.simTime) ++w.simBackwards, ++c.simBackwards;
    if (cur.simTime == prev.simTime) ++w.simSame;
    if ((cur.flags & dfc::frame_flags::pose) && (prev.flags & dfc::frame_flags::pose)) {
      const double dPose = (QpcNs(cur.poseQpc, qpcFreq) - QpcNs(prev.poseQpc, qpcFreq)) / 1e6;
      const double x = (cur.simTime - prev.simTime) * 1000.0 - dPose;
      ++w.sn, w.ss += x, w.sss += x * x;
    }
  }
  // Revision 2: DCS's raw model time (Frame::rawModelTime) against the pose clock, and its own order.
  if ((cur.flags & dfc::frame_flags::raw_model_time) && (prev.flags & dfc::frame_flags::raw_model_time)) {
    if (cur.rawModelTime < prev.rawModelTime) ++w.rawBack;
    if (cur.rawModelTime == prev.rawModelTime) ++w.rawSame;
    if ((cur.flags & dfc::frame_flags::pose) && (prev.flags & dfc::frame_flags::pose)) {
      const double dPose = (QpcNs(cur.poseQpc, qpcFreq) - QpcNs(prev.poseQpc, qpcFreq)) / 1e6;
      const double x = (cur.rawModelTime - prev.rawModelTime) * 1000.0 - dPose;
      ++w.rn, w.rs += x, w.rss += x * x;
    }
  }
  const uint32_t need = dfc::frame_flags::display_time;
  if ((cur.flags & need) && (prev.flags & need) && cur.contentQpc && prev.contentQpc) {
    const double dd = (cur.displayTime - prev.displayTime) / 1e6;
    const double dc = (QpcNs(cur.contentQpc, qpcFreq) - QpcNs(prev.contentQpc, qpcFreq)) / 1e6;
    const double x = dd - dc;
    if (std::fabs(x) > 50.0) {
      ++w.latencyOutliers, ++c.latencyOutliers;
    } else {
      if (w.jn < kJudderCap) w.jabs[w.jn] = static_cast<float>(std::fabs(x));
      ++w.jn, w.js += x, w.jss += x * x;
    }
  }
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------

std::atomic<bool> g_on{false};        // the render-thread side records (worker: Install / Uninstall)
std::atomic<uint32_t> g_scene{0};     // scene generation (render thread writes)
// Mission events from the loader's thread (applied by the render thread at the next frame's start).
std::atomic<uint32_t> g_missionCount[4] = {};
std::atomic<int64_t> g_missionQpc{0};
const double* g_modelTime = nullptr;  // World.dll wTime::modelTime (worker sets at install)
rawmt::Resolved g_raw;                 // [Contract] RawModelTime: where the raw model time is read (worker sets at install)
int64_t g_qpcFreq = 0;

// Pass id cache (render thread), as dpass's.
struct IdEntry {
  const void* pass = nullptr;
  void* vt = nullptr;
  uint64_t name8 = 0;
  uint8_t id = 0;
};
constexpr uint32_t kIdSlots = 4096;
IdEntry g_ids[kIdSlots];
uint64_t g_idMisses = 0;

uint8_t ClassifyObject(const void* pass) {
  char rtti[512] = {}, inl[40] = {};
  ptiming::RttiRaw(const_cast<void*>(pass), rtti, sizeof(rtti));
  dpass::InlineNameRaw(pass, inl, sizeof(inl));
  return PassIdOf(rtti, inl);
}
uint8_t IdOf(const void* pass) {
  void* vt = nullptr;
  uint64_t n8 = 0;
  if (!dpass::IdentityRaw(pass, &vt, &n8)) return dfc::pass_id::other;
  const uint32_t h = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(pass) >> 4) * 2654435761u) & (kIdSlots - 1);
  for (uint32_t i = 0; i < 8; ++i) {
    IdEntry& e = g_ids[(h + i) & (kIdSlots - 1)];
    if (e.pass == pass && e.vt == vt && e.name8 == n8) return e.id;
    if (e.pass == nullptr || e.pass == pass) {
      e = {pass, vt, n8, ClassifyObject(pass)};
      ++g_idMisses;
      return e.id;
    }
  }
  IdEntry& e = g_ids[h];
  e = {pass, vt, n8, ClassifyObject(pass)};
  ++g_idMisses;
  return e.id;
}

// The collect's HMD cameras (collect thread -> render thread; a seqlock).
struct Collect {
  int cams = 0, pairs = 0;
  dfc::Camera cam[dfc::max_cameras];
};
std::atomic<uint32_t> g_colSeq{0};
Collect g_col;
std::atomic<bool> g_colFresh{false};

// Render thread
struct Rt {
  bool open = false;           // a frame is being built
  dfc::Frame f;
  uint64_t t0 = 0;             // TSC at the frame's start
  double tscPerUs = 0;
  int hmdOrd = 0;              // CopyToHMDPass ends so far
  int lastHmd = 0;             // the previous frame's
  int mainView = -1;           // index of the open LightsBuffersPass .. CopyToHMDPass view
  int shadowView = -1;         // index of the open shadow view
  const void* mainTex = nullptr;  // the open main view's depth target
  uint32_t mainTexW = 0;
  uint64_t topBegin = 0;       // TSC at the open top-level pass's start
  uint8_t topId = 0;           // its id (RtPassId)
  bool event = false;          // an event since the previous finished frame
  int sensors = 0;
  // depth identity: this frame's HMD views' textures in view order (titem::ViewMap learns from clean frames)
  const void* ftex[8] = {};
  uint32_t fw[8] = {};
  int nf = 0;
  dfc::Frame prev;             // the previous finished frame (self-checks)
  uint64_t cutsSeen[4] = {};
  uint32_t missionSeen[4] = {};
  DWORD tid = 0;
  uint64_t self = 0;           // TSC ticks in this file's render-thread callbacks (this frame)
};
Rt g_rt;
titem::ViewMap g_map;
dfc::SelfCheck g_check;        // render thread
dfc::Event g_events[dfc::event_count];
uint32_t g_eventCount = 0;
uint64_t g_seq = 0;

// Worker handshake for the window (as terrain_items.h).
std::atomic<bool> g_swapReq{false}, g_swapDone{false};
Window g_win, g_taken;

// In-process: the newest finished frame (seqlock; render thread writes).
std::atomic<uint32_t> g_latestSeq{0};
dfc::Frame g_latest;

// Shared memory (worker opens; render thread writes while g_shmLive).
HANDLE g_map_ = nullptr;
std::atomic<dfc::Header*> g_view{nullptr};
// Audit 2026-12-08 M1: Publish calls in flight (render thread). Publish counts itself in before it loads g_view; the
// worker's Stop takes g_view out first and then waits for 0 before it writes the last header and unmaps (both seq_cst:
// either Publish sees null, or Stop sees it counted).
std::atomic<int> g_pubIn{0};
dfc::Header g_hdr;             // the render thread's copy (the worker fills it only while the render side is off)
std::atomic<bool> g_shmLive{false};  // a reader is alive: frames go to the block
std::atomic<uint32_t> g_hdrFlags{0};  // header_flags the worker decided (render thread copies into g_hdr)
uint64_t g_shmWrites = 0;

// [Contract] LuaCrossCheck (the official path): the Lua hook's onSimulationFrame hands DCS.getModelTime() to the
// payload through the G-load call (exports.inc DcsQvPayload_GLoad; GLoadWanted asks for it while g_luaWant). Model
// time < 0 = an external camera (the hook's R58 rule): no sample. Seqlock (one writer: DCS's main thread).
std::atomic<bool> g_luaWant{false};
std::atomic<uint32_t> g_luaSeq{0};
double g_luaSim = 0;
int64_t g_luaQpc = 0;
inline void NoteLuaSim(double modelTime) {
  if (!g_luaWant.load(std::memory_order_relaxed) || !(modelTime >= 0)) return;
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  g_luaSeq.fetch_add(1, std::memory_order_acq_rel);
  g_luaSim = modelTime, g_luaQpc = q.QuadPart;
  g_luaSeq.fetch_add(1, std::memory_order_release);
}
inline bool LuaSample(double& sim, int64_t& qpc) {
  for (int i = 0; i < 4; ++i) {
    const uint32_t s0 = g_luaSeq.load(std::memory_order_acquire);
    if (s0 == 0 || (s0 & 1)) continue;
    sim = g_luaSim, qpc = g_luaQpc;
    std::atomic_thread_fence(std::memory_order_acquire);
    if (g_luaSeq.load(std::memory_order_relaxed) == s0) return true;
  }
  return false;
}
// The pairing's model time against the newest Lua sample taken before the frame ended and at most 100 ms old (pure).
inline void LuaCompare(const dfc::Frame& f, double luaSim, int64_t luaQpc, int64_t qpcFreq, Window& w) {
  if (!(f.flags & dfc::frame_flags::sim) || luaQpc <= 0 || luaQpc > f.endQpc || qpcFreq <= 0) return;
  if (f.endQpc - luaQpc > qpcFreq / 10) return;
  const double x = (f.simTime - luaSim) * 1000.0;
  ++w.ln, w.ls += x, w.lss += x * x;
  if (f.simTime == luaSim) ++w.lsame;
}

// ---------------------------------------------------------------------------
// In-process API
// ---------------------------------------------------------------------------

inline bool Latest(dfc::Frame& out) {
  for (int i = 0; i < 4; ++i) {
    const uint32_t s0 = g_latestSeq.load(std::memory_order_acquire);
    if (s0 == 0 || (s0 & 1)) continue;
    memcpy(&out, &g_latest, sizeof(out));
    std::atomic_thread_fence(std::memory_order_acquire);
    if (g_latestSeq.load(std::memory_order_relaxed) == s0) return true;
  }
  return false;
}
inline uint32_t SceneGeneration() { return g_scene.load(std::memory_order_relaxed); }
inline uint8_t RtPassId() { return g_rt.topId; }  // render thread
inline uint8_t RtViewType() {                     // render thread: the open view's provisional type
  if (!g_rt.open) return dfc::view_type::unknown;
  if (g_rt.shadowView >= 0) return g_rt.f.view[g_rt.shadowView].type;
  if (g_rt.mainView >= 0) return HmdType(g_rt.hmdOrd, g_rt.lastHmd);
  return dfc::view_type::unknown;
}

// ---------------------------------------------------------------------------
// Render thread
// ---------------------------------------------------------------------------

inline uint32_t UsAt(uint64_t t) {
  const Rt& r = g_rt;
  if (t < r.t0 || r.tscPerUs <= 0) return 0;
  const double us = (t - r.t0) / r.tscPerUs;
  return us >= 4.0e9 ? 0xfffffffeu : static_cast<uint32_t>(us);
}

bool ReadModelTime(double& out) {
  const double* p = g_modelTime;
  if (!p) return false;
  __try {
    out = *p;
    return out == out;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void AddEvent(uint32_t kind, uint32_t arg, int64_t qpc) {
  dfc::Event& e = g_events[g_eventCount % dfc::event_count];
  e.kind = kind, e.arg = arg, e.frameSeq = g_seq + 1, e.qpc = qpc;
  ++g_eventCount;
  g_scene.fetch_add(1, std::memory_order_relaxed);
  g_rt.event = true;
  ++g_win.events;
}

int NewView(uint8_t type, uint8_t index, uint64_t t) {
  dfc::Frame& f = g_rt.f;
  if (f.viewCount >= dfc::max_views) return -1;
  dfc::View& v = f.view[f.viewCount];
  v = dfc::View{};
  v.type = type, v.index = index, v.beginUs = UsAt(t), v.endUs = dfc::no_us, v.camera = -1;
  return f.viewCount++;
}

// The open main view ends: by its CopyToHMDPass (an HMD view) or without one (a sensor view).
void CloseMain(bool hmd, uint64_t t) {
  Rt& r = g_rt;
  if (r.mainView < 0) return;
  dfc::View& v = r.f.view[r.mainView];
  v.endUs = UsAt(t);
  v.flags |= dfc::view_flags::closed;
  if (r.mainTex) v.flags |= dfc::view_flags::depth_seen, v.depthWidth = static_cast<uint16_t>(std::min<uint32_t>(r.mainTexW, 65535));
  if (hmd) {
    const int ord = r.hmdOrd++;
    ++r.f.hmdViews;
    v.index = static_cast<uint8_t>(std::min(ord, 255));
    v.source |= dfc::view_source::ordinal;
    int id = ord;
    if (r.mainTex) {
      if (r.nf < 8) r.ftex[r.nf] = r.mainTex, r.fw[r.nf] = r.mainTexW, ++r.nf;
      if (g_map.learnt) {
        const int d = g_map.Lookup(r.mainTex);
        if (d < 4) {
          v.source |= dfc::view_source::depth;
          ++g_win.depthViews;
          if (d != ord) {
            v.source &= static_cast<uint8_t>(~dfc::view_source::ordinal);
            ++g_win.depthMismatch, ++g_check.depthIdMismatch;
            id = d;
          }
        }
      }
    }
    const int expect = r.f.collectPairs == 2 ? 4 : r.f.collectPairs == 1 ? 2 : r.lastHmd;
    v.type = HmdType(id, expect);
    if (r.f.collectHmd > id && id >= 0) v.camera = id, v.source |= dfc::view_source::collect;
    if (v.type == dfc::view_type::hmd_extra) ++g_win.unknownViews, ++g_check.unknownViews;
    ++g_win.hmdViews;
  } else {
    v.type = dfc::view_type::sensor;
    v.index = static_cast<uint8_t>(std::min(r.sensors++, 255));
    ++g_win.sensorViews;
  }
  r.mainView = -1;
  r.mainTex = nullptr;
  r.mainTexW = 0;
}

void Publish();

// The frame ends: at DCS's xrEndFrame (info != nullptr) or at the next frame's start.
void Finish(const void* xrInfo, uint64_t t) {
  Rt& r = g_rt;
  if (!r.open) return;
  dfc::Frame& f = r.f;
  if (r.shadowView >= 0) {
    f.view[r.shadowView].endUs = UsAt(t), f.view[r.shadowView].flags |= dfc::view_flags::closed;
    r.shadowView = -1;
  }
  if (r.mainView >= 0) CloseMain(false, t);
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  f.endQpc = q.QuadPart;
  f.flags |= dfc::frame_flags::complete;
  if (xrInfo) {
    f.flags |= dfc::frame_flags::xr_end;
    ++g_win.xrEnd;
    f.displayTime = fixdepth::cmask::ReadDisplayTimeSeh(xrInfo);
    if (f.displayTime) {
      f.flags |= dfc::frame_flags::display_time;
      static fct_ct::Rec recs[fct_ct::kRing];  // render thread only
      AcquireSRWLockShared(&fct_ct::g_lock);
      memcpy(recs, fct_ct::g_ring, sizeof(recs));
      ReleaseSRWLockShared(&fct_ct::g_lock);
      const fct_ct::Pick p = fct_ct::PickLocate(recs, fct_ct::kRing, f.displayTime, nullptr, f.endQpc);
      f.locateCalls = p.calls;
      if (p.idx >= 0) {
        const fct_ct::Rec& rec = recs[p.idx];
        f.poseQpc = rec.q0, f.poseReturnQpc = rec.q1;
        f.flags |= dfc::frame_flags::pose | (p.calls > 1 ? dfc::frame_flags::pose_ambiguous : 0u);
        if (rec.simOk) f.simTime = rec.sim, f.flags |= dfc::frame_flags::sim;
      }
    }
  } else {
    ++g_check.framesNoXrEnd;
  }
  if (f.flags & dfc::frame_flags::pose) {
    f.contentQpc = f.poseQpc, f.contentSource = dfc::content_source::pose;
    ++g_win.ctPose;
  } else {
    f.contentQpc = f.beginQpc, f.contentSource = dfc::content_source::begin;
    ++g_win.ctBegin, ++g_check.contentMissing;
  }
  if (g_luaWant.load(std::memory_order_relaxed)) {  // [Contract] LuaCrossCheck
    double ls = 0;
    int64_t lq = 0;
    if (LuaSample(ls, lq)) LuaCompare(f, ls, lq, g_qpcFreq, g_win);
  }
  // HMD view count against the collect's
  const int expect = f.collectPairs == 2 ? 4 : f.collectPairs == 1 ? 2 : 0;
  if (expect && f.hmdViews != expect && !r.event) {
    f.flags |= dfc::frame_flags::view_count_bad;
    ++g_win.viewCountBad, ++g_check.viewCountBad;
  }
  g_map.Learn(r.ftex, r.fw, r.nf);  // a clean QV-shaped frame (re)learns the depth map
  if (g_map.learnt) f.flags |= dfc::frame_flags::depth_learnt;
  g_win.depthLearnt = g_map.learnt;
  CompareFrames(r.prev, f, r.event, g_qpcFreq, g_win, g_check);
  ++g_check.frames;
  ++g_win.frames;
  g_win.passes += f.passCount;
  g_win.unknownPasses += f.unknownPasses;
  g_check.unknownPasses += f.unknownPasses;
  for (int v = 0; v < f.viewCount; ++v)
    if (f.view[v].type == dfc::view_type::shadow_cascade || f.view[v].type == dfc::view_type::shadow_flat)
      ++g_win.shadowViews;
  for (const dfc::Hud& h : f.hud)
    if (h.hdrBeginUs != dfc::no_us) ++g_win.hudViews;
  // publish
  g_latestSeq.fetch_add(1, std::memory_order_acq_rel);
  memcpy(&g_latest, &f, sizeof(f));
  g_latestSeq.fetch_add(1, std::memory_order_release);
  Publish();
  r.prev = f;
  r.lastHmd = f.hmdViews;
  r.event = false;
  r.open = false;
  g_win.selfTicks += r.self;
  r.self = 0;
  if (g_swapReq.load(std::memory_order_acquire) && !g_swapDone.load(std::memory_order_relaxed)) {
    memcpy(&g_taken, &g_win, sizeof(g_win));
    memset(&g_win, 0, sizeof(g_win));  // trivially copyable; every member's zero is its default
    g_swapDone.store(true, std::memory_order_release);
  }
}

// Shared memory (the render thread is the block's one writer while the contract runs): the finished frame into the
// ring and the header out while a reader is alive; without one, the header alone (flags idle) once a second.
int64_t g_idleWriteQpc = 0;
void PublishTo(dfc::Header* v);
void Publish() {
  g_pubIn.fetch_add(1, std::memory_order_seq_cst);
  if (dfc::Header* v = g_view.load(std::memory_order_seq_cst)) PublishTo(v);
  g_pubIn.fetch_sub(1, std::memory_order_release);
}
void PublishTo(dfc::Header* v) {
  const bool live = g_shmLive.load(std::memory_order_acquire);
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  if (live) {
    const int slot = static_cast<int>(g_rt.f.seq % dfc::frame_count);
    g_hdr.frame[slot] = g_rt.f;
    g_hdr.newestSeq = g_rt.f.seq;
    g_hdr.newestSlot = static_cast<uint32_t>(slot);
  } else if (q.QuadPart - g_idleWriteQpc < g_qpcFreq) {
    return;
  }
  g_idleWriteQpc = q.QuadPart;
  g_hdr.flags = g_hdrFlags.load(std::memory_order_relaxed);
  g_hdr.sceneGeneration = g_scene.load(std::memory_order_relaxed);
  g_hdr.eventCount = g_eventCount;
  memcpy(g_hdr.event, g_events, sizeof(g_events));
  g_hdr.check = g_check;
  g_hdr.heartbeatQpc = q.QuadPart;
  dfc::seqlock_write(v, g_hdr);
  ++g_shmWrites;
}

// Events since the previous frame (render thread, at a frame's start).
void PollEvents(int64_t qpc) {
  Rt& r = g_rt;
  for (int k = 1; k <= 3; ++k) {
    const uint32_t n = g_missionCount[k].load(std::memory_order_acquire);
    if (n != r.missionSeen[k]) {
      r.missionSeen[k] = n;
      AddEvent(k == 1 ? dfc::event_kind::simulation_stopped
                      : k == 2 ? dfc::event_kind::mission_load_begin : dfc::event_kind::slot_changed,
               n, g_missionQpc.load(std::memory_order_relaxed));
    }
  }
  const uint64_t gap = scenecut::g_cutsByReason[scenecut::kGap].load(std::memory_order_relaxed);
  const uint64_t jump = scenecut::g_cutsByReason[scenecut::kJump].load(std::memory_order_relaxed) +
                        scenecut::g_cutsByReason[scenecut::kTurn].load(std::memory_order_relaxed);
  if (gap != r.cutsSeen[0]) r.cutsSeen[0] = gap, AddEvent(dfc::event_kind::scene_cut_gap, static_cast<uint32_t>(gap), qpc);
  if (jump != r.cutsSeen[1]) r.cutsSeen[1] = jump, AddEvent(dfc::event_kind::scene_cut_jump, static_cast<uint32_t>(jump), qpc);
}

// diag_kit.h dpass::OnFrame (render thread): a new frame starts at its first top-level pass.
void OnFrame(uint64_t t0, uint64_t fc) {
  if (!g_on.load(std::memory_order_relaxed)) return;
  Rt& r = g_rt;
  const uint64_t a = __rdtsc();
  if (r.open) Finish(nullptr, t0);
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  const DWORD tid = GetCurrentThreadId();
  if (tid != r.tid) {
    if (r.tid) AddEvent(dfc::event_kind::render_thread, 0, q.QuadPart);
    r.tid = tid;
  }
  PollEvents(q.QuadPart);
  dfc::Frame& f = r.f;
  memset(&f, 0, sizeof(f));
  for (dfc::Pass& p : f.pass) p.firstBeginUs = dfc::no_us, p.lastEndUs = dfc::no_us;
  for (dfc::Hud& h : f.hud) h.hdrBeginUs = h.hdrEndUs = h.ldrBeginUs = h.ldrEndUs = dfc::no_us;
  f.seq = ++g_seq;
  f.engineFrame = fc;
  f.quadFrame = g_quadFrame.load(std::memory_order_relaxed);
  f.beginQpc = q.QuadPart;
  f.sceneGeneration = g_scene.load(std::memory_order_relaxed);
  if (r.event) f.flags |= dfc::frame_flags::scene_event;
  if (ReadModelTime(f.simAtBegin)) f.flags |= dfc::frame_flags::sim_at_begin;
  // revision 2: DCS's raw model time, where the worker found it (none: the field stays 0, the flag clear)
  if (g_raw.source != rawmt::Source::none && rawmt::Read(g_raw, f.rawModelTime)) f.flags |= dfc::frame_flags::raw_model_time;
  // the collect's cameras of this frame (taken once)
  if (g_colFresh.exchange(false, std::memory_order_acq_rel)) {
    for (int i = 0; i < 4; ++i) {
      const uint32_t s0 = g_colSeq.load(std::memory_order_acquire);
      if (s0 & 1) continue;
      f.collectHmd = static_cast<uint16_t>(g_col.cams);
      f.collectPairs = static_cast<uint16_t>(g_col.pairs);
      memcpy(f.camera, g_col.cam, sizeof(f.camera));
      std::atomic_thread_fence(std::memory_order_acquire);
      if (g_colSeq.load(std::memory_order_relaxed) == s0) break;
      f.collectHmd = f.collectPairs = 0;
    }
  }
  r.t0 = t0;
  r.tscPerUs = g_tscHz > 0 ? g_tscHz / 1e6 : 0;
  r.hmdOrd = 0, r.mainView = -1, r.shadowView = -1, r.mainTex = nullptr, r.mainTexW = 0, r.nf = 0, r.sensors = 0;
  r.topId = 0;
  r.open = true;
  r.self += __rdtsc() - a;
}

// diag_kit.h dpass::OnBoundary (render thread, after its frame and thread checks).
void OnPass(void* pass, bool begin, int depth, uint64_t t) {
  Rt& r = g_rt;
  if (!r.open || !g_on.load(std::memory_order_relaxed)) return;
  const uint64_t a = __rdtsc();
  const uint8_t id = IdOf(pass);
  dfc::Frame& f = r.f;
  dfc::Pass& p = f.pass[id];
  const uint32_t us = UsAt(t);
  if (depth > 0) {
    if (begin && p.nested < 0xffff) ++p.nested;
    r.self += __rdtsc() - a;
    return;
  }
  if (begin) {
    if (p.count < 0xffff) ++p.count;
    if (p.firstBeginUs == dfc::no_us) p.firstBeginUs = us;
    ++f.passCount;
    if (id == dfc::pass_id::other) ++f.unknownPasses;
    r.topBegin = t;
    r.topId = id;
    if (id != dfc::pass_id::shadow_cascade && id != dfc::pass_id::shadow_flat) r.shadowView = -1;  // a shadow run ended
    switch (id) {
      case dfc::pass_id::shadow_cascade: {
        const int c = gpt::CascadeOfGuarded(pass);
        const uint8_t ci = static_cast<uint8_t>(c < 0 ? 255 : c);
        if (r.shadowView >= 0 && f.view[r.shadowView].type == dfc::view_type::shadow_cascade &&
            f.view[r.shadowView].index == ci) {
          ++f.view[r.shadowView].passes;  // the same cascade again
        } else {
          r.shadowView = NewView(dfc::view_type::shadow_cascade, ci, t);
          if (r.shadowView >= 0) f.view[r.shadowView].source = dfc::view_source::ordinal, f.view[r.shadowView].passes = 1;
        }
        break;
      }
      case dfc::pass_id::shadow_flat:
        r.shadowView = NewView(dfc::view_type::shadow_flat, 0, t);
        if (r.shadowView >= 0) f.view[r.shadowView].passes = 1;
        break;
      case dfc::pass_id::lights_buffers:
        if (r.mainView >= 0) CloseMain(false, t);  // the run before had no CopyToHMDPass: a sensor view
        r.mainView = NewView(dfc::view_type::unknown, 0, t);
        break;
      case dfc::pass_id::gbuffer:
        if (r.mainView < 0) r.mainView = NewView(dfc::view_type::unknown, 0, t);
        if (r.mainView >= 0) f.view[r.mainView].flags |= dfc::view_flags::gbuffer;
        break;
      case dfc::pass_id::overlay_hdr:
        if (r.hmdOrd < 4) f.hud[r.hmdOrd].hdrBeginUs = us;
        if (r.mainView >= 0) f.view[r.mainView].flags |= dfc::view_flags::hud;
        break;
      case dfc::pass_id::overlay_ldr:
        if (r.hmdOrd < 4) f.hud[r.hmdOrd].ldrBeginUs = us;
        break;
      default:
        break;
    }
    if (r.mainView >= 0 && id != dfc::pass_id::shadow_cascade && id != dfc::pass_id::shadow_flat)
      ++f.view[r.mainView].passes;
  } else {
    p.lastEndUs = us;
    if (t > r.topBegin && r.tscPerUs > 0) p.topUs += static_cast<uint32_t>((t - r.topBegin) / r.tscPerUs);
    switch (id) {
      case dfc::pass_id::shadow_cascade:  // the view stays current: the same cascade's next pass joins it
      case dfc::pass_id::shadow_flat:
        if (r.shadowView >= 0) f.view[r.shadowView].endUs = us, f.view[r.shadowView].flags |= dfc::view_flags::closed;
        break;
      case dfc::pass_id::copy_to_hmd:
        if (r.mainView < 0) r.mainView = NewView(dfc::view_type::unknown, 0, r.topBegin);
        CloseMain(true, t);
        break;
      case dfc::pass_id::overlay_hdr:
        if (r.hmdOrd < 4) f.hud[r.hmdOrd].hdrEndUs = us;
        break;
      case dfc::pass_id::overlay_ldr:
        if (r.hmdOrd < 4) f.hud[r.hmdOrd].ldrEndUs = us;
        break;
      default:
        break;
    }
    r.topId = 0;
  }
  r.self += __rdtsc() - a;
}

// fcttap::g_depth: fixation_depth.h's G-buffer capture (render thread, at the G-buffer pass's end).
void OnDepth(const void* tex, uint32_t width) {
  Rt& r = g_rt;
  if (!r.open || !tex || r.mainView < 0) return;
  r.mainTex = tex;  // the last G-buffer pass of the view (its main pass) wins
  r.mainTexW = width;
}

// fcttap::g_xrEnd: DCS's xrEndFrame on the render thread.
void OnXrEnd(const void* info) {
  if (!g_on.load(std::memory_order_relaxed) || !g_rt.open) return;
  const uint64_t a = __rdtsc();
  Finish(info, a);
  g_win.selfTicks += __rdtsc() - a;  // after Finish: counted into the window that frame went to or the next
}

// 16 floats that can be a view-projection matrix: every one finite, not all zero (pure).
inline bool ViewProjPlausible(const uint8_t* p) {
  float m[16];
  memcpy(m, p, sizeof(m));
  bool any = false;
  for (float v : m) {
    if (!std::isfinite(v)) return false;
    any = any || v != 0.0f;
  }
  return any;
}
std::atomic<uint64_t> g_colBadViewProj{0};  // cameras left empty by it

// fcttap::g_collect: views.inc Prepare's classified views (the HMD pairs in collect order, w1cam's rule).
void OnCollect(uint32_t count, const uint8_t* infos, const std::vector<ViewInfo>& views) {
  if (!g_on.load(std::memory_order_relaxed)) return;
  const ViewInfo* per[2] = {};
  int np = 0;
  for (const ViewInfo& v : views)
    if (v.role == 1 && v.partner >= 0 && np < 2) per[np++] = &v;
  if (np == 0) return;
  const ViewInfo* hmd[4] = {};
  int n = 0;
  for (int i = 0; i < np; ++i) hmd[n++] = per[i];
  for (int i = 0; i < np; ++i) hmd[n++] = &views[per[i]->partner];
  g_colSeq.fetch_add(1, std::memory_order_acq_rel);
  g_col.cams = n;
  g_col.pairs = np;
  for (int k = 0; k < 4; ++k) {
    dfc::Camera& c = g_col.cam[k];
    c = dfc::Camera{};
    c.partner = -1;
    if (k >= n || !hmd[k]->fr.valid || hmd[k]->index < 0 || static_cast<uint32_t>(hmd[k]->index) >= count) continue;
    // CollectionInfo's view-projection (+0x198) has no reader in Scene.dll that names it (scene_layout_check.h learns
    // only the block around it): 16 floats that are not a matrix (not finite, or all zero) are never exported; that
    // camera stays empty, as one without a decoded frustum, and the first time says why.
    if (!ViewProjPlausible(infos + static_cast<size_t>(hmd[k]->index) * kCollectionInfoStride + kCiViewProj)) {
      if (!g_colBadViewProj.fetch_add(1, std::memory_order_relaxed))
        Log("frame contract: camera %d not exported: DCS's view-projection matrix is not where it was (collection "
            "+0x%x holds no finite matrix)",
            k, static_cast<unsigned>(kCiViewProj));
      continue;
    }
    const Frustum& fr = hmd[k]->fr;
    c.apex[0] = fr.apex.x, c.apex[1] = fr.apex.y, c.apex[2] = fr.apex.z;
    c.forward[0] = static_cast<float>(fr.forward.x), c.forward[1] = static_cast<float>(fr.forward.y);
    c.forward[2] = static_cast<float>(fr.forward.z);
    for (int i = 0; i < 4; ++i)
      c.corners[i][0] = static_cast<float>(fr.corners[i].x), c.corners[i][1] = static_cast<float>(fr.corners[i].y),
      c.corners[i][2] = static_cast<float>(fr.corners[i].z);
    memcpy(c.viewProj, infos + static_cast<size_t>(hmd[k]->index) * kCollectionInfoStride + kCiViewProj, 64);
    c.role = k < np ? 1u : 2u;
    c.partner = k < np ? k + np : -1;
  }
  g_colSeq.fetch_add(1, std::memory_order_release);
  g_colFresh.store(true, std::memory_order_release);
}

// exports.inc OnMissionEvent (the loader's thread): 1 simulation stopped, 2 mission load begins, 3 slot changed.
void NoteMissionEvent(uint32_t event) {
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  g_missionQpc.store(q.QuadPart, std::memory_order_relaxed);
  g_missionCount[event >= 1 && event <= 3 ? event : 1].fetch_add(1, std::memory_order_release);
}

}  // namespace fct
