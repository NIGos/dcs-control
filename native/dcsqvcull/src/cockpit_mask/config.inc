// Configuration, statistics and the pure helpers
// Part of cockpit_mask.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Configuration (config thread writes; render thread reads)
// ---------------------------------------------------------------------------

constexpr int kMaxDiv = 8, kMaxDilate = 4, kSlots = cm::slot_count, kTsFrames = 4;
constexpr uint32_t kAutoMaxW = 512;  // CockpitMaskDivisor=0 (auto): the smallest divisor giving a view <= 512 texels wide
constexpr ULONGLONG kHandleGraceMs = 2000;
// R76: while every slot is held by the reader's release fence (each frame skipped, "reader busy"), the header is still
// published at least this often, so heartbeatQpc stays fresh: the reader's lookup gates its release on that freshness
// (500 ms), so a frozen heartbeat after a 0.5-2 s reader pause locked both sides for the rest of the generation.
constexpr ULONGLONG kBusyBeatMs = 100;

std::atomic<bool> g_on{false};        // [Perception] CockpitMaskExport
std::atomic<int> g_div{0};            // [Perception] CockpitMaskDivisor (1-8; 0 = auto, per view: width <= 512)
std::atomic<int> g_dilate{0};         // [Perception] CockpitMaskDilate (0-4 mask texels)
std::atomic<float> g_nearM{1.0f};     // [Perception] CockpitMaskNearM (0: stencil only)
std::atomic<uint32_t> g_views{3u};    // [Perception] CockpitMaskViews (bit v: HMD view v)
std::atomic<bool> g_xrHookWanted{true};  // tests: false keeps the OpenXR table untouched
std::atomic<bool> g_stopping{false};
std::atomic<bool> g_fault{false};
std::wstring g_blockName = cm::block_name;  // + DCSVR_PERCEPTION_SHM_SUFFIX (Configure)

// R69: [Perception] CockpitDepthExport (the depth companion; only with the mask export).
std::atomic<bool> g_depthOn{false};
std::wstring g_dBlockName = cdp::block_name;  // + DCSVR_PERCEPTION_SHM_SUFFIX (Configure)

// R70: [Perception] CockpitMotionExport / CockpitMotionClass (the motion companion; only with the mask export).
std::atomic<bool> g_motionOn{false};
std::atomic<bool> g_motionClass{true};
std::wstring g_mBlockName = cmv::block_name;  // + DCSVR_PERCEPTION_SHM_SUFFIX (Configure)
// Motion contract revision 4 (15. at the top): [Perception] CockpitMotionFocus, CockpitMotionDepth; [Dev]
// CockpitMotionFocusAssumeJitterFree (view_flags::jitter_proven on views 2 / 3 before the live R70 T1 check on them:
// OFXR bring-up only).
std::atomic<bool> g_motionFocus{false};
std::atomic<bool> g_motionPlane{false};
std::atomic<bool> g_focusJitterAssumed{false};
// Once CockpitMotionFocus was on (with the motion export) in this payload, the set's layout includes 2 / 3
// (EffectiveViews): its switch-off then keeps the set's layout (no new generation, 15. at the top). The mask and depth
// blocks still publish only the configured views (MaskViews, review MEDIUM-1).
std::atomic<bool> g_focusViewsKept{false};
// The larger motion set could not be made (VRAM): revision 3's set is used, latched until either key changes.
std::atomic<bool> g_extFailed{false};
// Review LOW-1: whether the larger set failed at a layout (g_extFailedAt, after Layout below); a relayout to another
// layout tries it again (VRAM may be free then).
bool g_extFailedAtSet = false;
std::atomic<bool> g_testFailExt{false};  // tests: the larger motion atlases fail to be made

bool Wanted() { return g_on.load(std::memory_order_relaxed); }
bool MotionWanted() { return g_on.load(std::memory_order_relaxed) && g_motionOn.load(std::memory_order_relaxed); }
bool DepthWanted() { return g_on.load(std::memory_order_relaxed) && g_depthOn.load(std::memory_order_relaxed); }
bool FocusMotionWanted() { return MotionWanted() && g_motionFocus.load(std::memory_order_relaxed); }
bool PlaneWanted() { return MotionWanted() && g_motionPlane.load(std::memory_order_relaxed); }
bool Active() { return g_on.load(std::memory_order_relaxed) && !g_stopping.load(std::memory_order_relaxed) && !g_fault.load(std::memory_order_relaxed); }

// R67 reader heartbeat: idle while no reader heartbeat is fresh (render thread decides at a frame's first pass; the
// config thread sets the initial state at the install, before the callback goes in).
bool g_idle = true;                     // render thread
std::atomic<bool> g_idleA{true};        // its mirror for the status bits and the log (any thread)
int64_t g_qpcFreq = 0;                  // QueryPerformanceFrequency (Install)
std::atomic<uint64_t> g_idleFrames{0}, g_toIdle{0}, g_toActive{0}, g_signals{0};
// R69: the depth block's own reader heartbeat (depth is produced only while it AND the mask's are fresh).
bool g_dIdle = true;                    // render thread
std::atomic<bool> g_dIdleA{true};
std::atomic<uint64_t> g_dToIdle{0}, g_dToActive{0};
// R70: the motion block's own reader heartbeat (motion only while it AND the mask's are fresh).
bool g_mIdle = true;                    // render thread
std::atomic<bool> g_mIdleA{true};
std::atomic<uint64_t> g_mToIdle{0}, g_mToActive{0};

// R76 (HB-1, HB-3): the OM hooks' MV note (fixdepth::g_mvWanted) only while MVs are copied: the motion export on, its
// heartbeat AND the mask's fresh, no fault. Written only where g_idle / g_mIdle change (render thread; Install before
// the callback goes in); ConfigureMotion (config thread) only clears it when the export goes off (it recomputed it
// from g_mIdleA, so a transition between its load and its store was overwritten for up to 1 s).
bool MvWantedNow() { return MotionWanted() && !g_idle && !g_mIdle && !g_fault.load(std::memory_order_relaxed); }

// R76 (HB-2): a latched fault (render thread: the atlas could not be made, or an SEH in the xrEndFrame hook) also ends
// the active state's side effects. Active() is false from now on, so OnEndFrame never reaches UpdateReader / SetIdle:
// without this the gProj upload capture (fdexport::g_maskUploads) and the MV note stayed on until the next install.
void LatchFault() {
  g_fault = true;
  fdexport::g_maskUploads = false;
  fixdepth::g_mvWanted = false;
  g_idle = true;
  g_idleA.store(true, std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------
// Statistics (any thread)
// ---------------------------------------------------------------------------

std::atomic<uint64_t> g_captures{0}, g_commits{0}, g_paired{0}, g_late{0}, g_partial{0}, g_skipNoSrv{0},
    g_skipFormat{0}, g_skipIdentity{0}, g_skipSize{0}, g_skipNoFov{0}, g_skipBusy{0}, g_skipNoRes{0}, g_relayouts{0},
    g_xeCalls{0}, g_xeOffThread{0}, g_xeEmpty{0}, g_afterWater{0}, g_atLighting{0}, g_atTransparent{0}, g_atOther{0},
    g_droppedAtEnd{0}, g_stateChecks{0}, g_stateDiffs{0}, g_fovGaze{0}, g_noStencil{0}, g_texCreates{0};
std::atomic<ULONGLONG> g_lastCommitMs{0};
std::atomic<bool> g_lastPaired{false};
// R69 depth: commits, views with depth, views without cPerView (no depth), jitter known / refused (FOV mismatch or
// > 2 px), slots with poses, views with a dual-camera shift.
std::atomic<uint64_t> g_dCommits{0}, g_dViews{0}, g_dNoCb{0}, g_dJitter{0}, g_dJitterBad{0}, g_dPoses{0}, g_dDual{0};
std::atomic<ULONGLONG> g_lastDepthMs{0};
// R70 motion: commits, views copied, slots flagged reset (and why: no previous, generation, sequence, jitter, cut),
// views without an MV target / without its SRV / of another format or size, partial slots.
std::atomic<uint64_t> g_mCommits{0}, g_mViews{0}, g_mResets{0}, g_mResetPrev{0}, g_mResetGen{0}, g_mResetSeq{0},
    g_mResetJit{0}, g_mResetCut{0}, g_mNoMv{0}, g_mNoSrv{0}, g_mBadFmt{0}, g_mPartial{0};
std::atomic<ULONGLONG> g_lastMotionMs{0};
// Revision 4: focus views copied, depth-plane views written, slots with focus_partial, larger sets that failed.
std::atomic<uint64_t> g_mFocusViews{0}, g_mPlaneViews{0}, g_mFocusPartial{0}, g_mExtFails{0};
// R70: the live checks (R70 �10): T1 (still frames, DLSS jitter 0.3-0.95 px between frames): DCS's MVs are 0 +- 0.001
// px, i.e. JITTER-FREE (includes_jitter is never set; jitter_free is); T2 (synthetic yaw turns): every terrain / sky /
// model texel's MV equals the head rotation's motion at infinity within 0.016 px (p99.9 at 20 deg/s), the sky included.
constexpr bool kMvIncludesJitter = false;
constexpr bool kMvJitterFree = true;
constexpr bool kMvSkyIsInfinity = true;
std::atomic<bool> g_xrHooked{false};
namespace ctime {
std::atomic<bool> g_hooked{false};  // R74a (cockpit_time.h): the xrLocateViews hook is in; companions carry slotTime
}
std::mutex g_statMutex;
double g_gpuUsSum = 0, g_gpuUsMax = 0, g_cpuUsSum = 0, g_cpuUsMax = 0;  // under g_statMutex
// R66: the fence Signal's share of the render-thread time (ID3D11DeviceContext4::Signal submits the context's queued
// work like a Flush: ~55 us on the bare driver, more inside DCS; DCS's own xrEndFrame / Present flush then has less to
// submit, so this share is mostly moved, not added; the paired A/B is the authority). Under g_statMutex.
double g_sigUsSum = 0, g_sigUsMax = 0;
uint64_t g_gpuN = 0, g_cpuN = 0;

// ---------------------------------------------------------------------------
// Pure helpers (offline tested)
// ---------------------------------------------------------------------------

inline int ClampDiv(int d) { return std::clamp(d, 1, kMaxDiv); }
// A view's divisor: the configured one, or (0 = auto) the smallest that makes the view at most kAutoMaxW wide
// (DLSS periphery 476 -> 1, focus 1176 -> 3, a native 2448 -> 5).
inline int ViewDiv(int cfgDiv, uint32_t srcW) {
  if (cfgDiv > 0) return ClampDiv(cfgDiv);
  return ClampDiv(static_cast<int>((srcW + kAutoMaxW - 1) / kAutoMaxW));
}
inline uint32_t MaskDim(uint32_t src, int div) {
  div = ClampDiv(div);
  return src ? (src + static_cast<uint32_t>(div) - 1) / static_cast<uint32_t>(div) : 0;
}

struct Layout {
  uint32_t x[4] = {}, w[4] = {}, h[4] = {}, srcW[4] = {}, srcH[4] = {};
  uint32_t atlasW = 0, atlasH = 0, views = 0;
  int div = 0;          // the configured divisor (0 = auto)
  int dv[4] = {};       // each view's divisor
  bool Same(const Layout& o) const {
    return atlasW == o.atlasW && atlasH == o.atlasH && views == o.views && div == o.div && !memcmp(dv, o.dv, sizeof(dv)) &&
           !memcmp(x, o.x, sizeof(x)) &&
           !memcmp(w, o.w, sizeof(w)) && !memcmp(h, o.h, sizeof(h)) && !memcmp(srcW, o.srcW, sizeof(srcW)) &&
           !memcmp(srcH, o.srcH, sizeof(srcH));
  }
};

// The configured views left to right in view order, each ceil(src / divisor) texels (divisor: ViewDiv); false when a
// configured view's
// source size is not known yet or the atlas would exceed 16384 texels.
bool MakeLayout(const uint32_t srcW[4], const uint32_t srcH[4], uint32_t views, int div, Layout& out) {
  out = Layout{};
  div = div > 0 ? ClampDiv(div) : 0;
  views &= 15u;
  if (!views) return false;
  uint32_t x = 0, hMax = 0;
  for (int v = 0; v < 4; ++v) {
    if (!(views & (1u << v))) continue;
    if (!srcW[v] || !srcH[v]) return false;
    out.x[v] = x;
    out.dv[v] = ViewDiv(div, srcW[v]);
    out.w[v] = MaskDim(srcW[v], out.dv[v]);
    out.h[v] = MaskDim(srcH[v], out.dv[v]);
    out.srcW[v] = srcW[v];
    out.srcH[v] = srcH[v];
    x += out.w[v];
    hMax = std::max(hMax, out.h[v]);
  }
  if (x > 16384 || hMax > 16384) return false;
  out.atlasW = x;
  out.atlasH = hMax;
  out.views = views;
  out.div = div;
  return true;
}

Layout g_extFailedAt;  // review LOW-1: the layout the larger motion set failed at (g_extFailedAtSet)

// Motion contract revision 4: the motion atlases' rects (the MV, class and depth-plane textures share them; divisor 1,
// render resolution) for layout L. Without the focus views (focus false, or no focus view in L.views): views 0 / 1
// left to right at y = 0, revision 3's layout. With them: periphery 0 above 1 in a column at x = 0 (as wide as the
// wider), focus 2 and 3 side by side to its right (docs/FOCUS_MOTION.md). False: no view, or wider / taller than 16384.
struct MotionRects {
  uint32_t x[4] = {}, y[4] = {}, w[4] = {}, h[4] = {}, W = 0, H = 0;
  bool focus = false;
};
bool MotionRectsOf(const Layout& L, bool focus, MotionRects& out) {
  out = MotionRects{};
  out.focus = focus && (L.views & 12u) != 0;
  uint32_t W = 0, H = 0;
  if (!out.focus) {
    for (int v = 0; v < 2; ++v) {
      if (!(L.views & (1u << v))) continue;
      out.x[v] = W;
      out.w[v] = L.srcW[v];
      out.h[v] = L.srcH[v];
      W += L.srcW[v];
      H = std::max(H, L.srcH[v]);
    }
  } else {
    uint32_t colW = 0, y = 0;
    for (int v = 0; v < 2; ++v) {
      if (!(L.views & (1u << v))) continue;
      out.y[v] = y;
      out.w[v] = L.srcW[v];
      out.h[v] = L.srcH[v];
      y += L.srcH[v];
      colW = std::max(colW, L.srcW[v]);
    }
    W = colW;
    H = y;
    for (int v = 2; v < 4; ++v) {
      if (!(L.views & (1u << v))) continue;
      out.x[v] = W;
      out.w[v] = L.srcW[v];
      out.h[v] = L.srcH[v];
      W += L.srcW[v];
      H = std::max(H, L.srcH[v]);
    }
  }
  if (!W || !H || W > 16384 || H > 16384) return false;
  out.W = W;
  out.H = H;
  return true;
}

// The rect's outer edges as tangents (left, right, up, down) for a separable projection p: the rect covers the source
// texels [vp.x, vp.x + w * div) x [vp.y, vp.y + h * div), which may pass the viewport's right / bottom edge by less
// than one block.
bool RectFov(const Proj& p, const Viewport& vp, uint32_t w, uint32_t h, int div, float out[4]) {
  if (!p.ok || vp.w <= 0 || vp.h <= 0) return false;
  const double ex = static_cast<double>(w) * div / vp.w, ey = static_cast<double>(h) * div / vp.h;
  const double nxL = -1.0, nxR = -1.0 + 2.0 * ex, nyU = 1.0, nyD = 1.0 - 2.0 * ey;
  const double v[4] = {(nxL - p.ox) / p.P[0][0], (nxR - p.ox) / p.P[0][0], (nyU - p.oy) / p.P[1][1],
                       (nyD - p.oy) / p.P[1][1]};
  for (int k = 0; k < 4; ++k) {
    if (!std::isfinite(v[k])) return false;
    out[k] = static_cast<float>(v[k]);
  }
  return out[1] > out[0] && out[2] > out[3];
}

// The same from a view FOV (left, right, up, down) covering exactly the viewport (GazeOut fovTan).
bool RectFovFromFov(const float fov[4], double vpW, double vpH, uint32_t w, uint32_t h, int div, float out[4]) {
  if (!(fov[1] > fov[0]) || !(fov[2] > fov[3]) || vpW <= 0 || vpH <= 0) return false;
  const double ex = static_cast<double>(w) * div / vpW, ey = static_cast<double>(h) * div / vpH;
  out[0] = fov[0];
  out[1] = static_cast<float>(fov[0] + (static_cast<double>(fov[1]) - fov[0]) * ex);
  out[2] = fov[2];
  out[3] = static_cast<float>(fov[2] - (static_cast<double>(fov[2]) - fov[3]) * ey);
  return true;
}

// The slot to write this frame: the one with the oldest maskSeq; -1 when the reader has not released it yet
// (releaseCompleted: the release fence's completed value; 0 = no reader uses it).
int PickSlot(const uint64_t seqs[kSlots], uint64_t releaseCompleted) {
  int best = 0;
  for (int i = 1; i < kSlots; ++i)
    if (seqs[i] < seqs[best]) best = i;
  const uint64_t prev = seqs[best];
  if (prev == 0 || releaseCompleted == 0 || prev <= releaseCompleted) return best;
  return -1;
}

// The CPU reference of the shader (tests): mask value of texel (col, row) of a view from its stencil bytes and
// forward distances (row-major, srcW x srcH, the viewport at the origin).
uint8_t RefTexel(const uint8_t* stencil, const float* distM, uint32_t srcW, uint32_t srcH, int div, int dilate,
                 float nearM, uint32_t col, uint32_t row) {
  const int apron = dilate * div;
  const int x0 = std::max(0, static_cast<int>(col) * div - apron), y0 = std::max(0, static_cast<int>(row) * div - apron);
  const int x1 = std::min(static_cast<int>(srcW), (static_cast<int>(col) + 1) * div + apron);
  const int y1 = std::min(static_cast<int>(srcH), (static_cast<int>(row) + 1) * div + apron);
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x) {
      const size_t i = static_cast<size_t>(y) * srcW + x;
      if (stencil && (stencil[i] & 0x38) == 0x28) return 255;
      if (distM && nearM > 0 && distM[i] > 0 && distM[i] < nearM) return 255;
    }
  return 0;
}

// R69: the CPU reference of the depth variant for the same texel and block: out[0] the nearest cockpit distance (0
// none), out[1] the farthest distance (cdp::sky_depth_m for the sky: distM 0 / inf, or beyond). Cockpit = RefTexel's
// test per texel.
void RefDepth(const uint8_t* stencil, const float* distM, uint32_t srcW, uint32_t srcH, int div, int dilate, float nearM,
              uint32_t col, uint32_t row, float out[2]) {
  const int apron = dilate * div;
  const int x0 = std::max(0, static_cast<int>(col) * div - apron), y0 = std::max(0, static_cast<int>(row) * div - apron);
  const int x1 = std::min(static_cast<int>(srcW), (static_cast<int>(col) + 1) * div + apron);
  const int y1 = std::min(static_cast<int>(srcH), (static_cast<int>(row) + 1) * div + apron);
  float nearC = cdp::sky_depth_m, farW = 0;
  bool any = false;
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x) {
      const size_t i = static_cast<size_t>(y) * srcW + x;
      const float d = distM ? distM[i] : 0.0f;
      const float w = (d > 0 && d < cdp::sky_depth_m) ? d : cdp::sky_depth_m;
      bool ck = stencil && (stencil[i] & 0x38) == 0x28;
      if (nearM > 0 && w < nearM) ck = true;
      if (ck) {
        any = true;
        nearC = std::min(nearC, w);
      }
      farW = std::max(farW, w);
    }
  out[0] = any ? nearC : 0.0f;
  out[1] = farW;
}

// R69: the dual camera's shift of view `idx` as the contract states it: world camera centre minus cockpit camera centre
// in the view's own space with OpenXR axes (x right, y up, z backward), metres. cockpit_ipd.h moves the cockpit camera
// by +dw (DCS world units, K units per metre; R rows: the camera's right, up, forward axes in DCS's world), so world
// minus cockpit = -dw: x = -(dw . right), y = -(dw . up), z = +(dw . forward) (z backward).
void WorldMinusCockpit(const double dw[3], const double R[3][3], double K, float out[3]) {
  const double k = K > 0 ? K : 1.0;
  const double r = dw[0] * R[0][0] + dw[1] * R[0][1] + dw[2] * R[0][2];
  const double u = dw[0] * R[1][0] + dw[1] * R[1][1] + dw[2] * R[1][2];
  const double f = dw[0] * R[2][0] + dw[1] * R[2][1] + dw[2] * R[2][2];
  out[0] = static_cast<float>(-r / k);
  out[1] = static_cast<float>(-u / k);
  out[2] = static_cast<float>(f / k);
}

// R69: Depth boost's shift of DCS's camera from the unboosted eye along the view's +x: left views (0, 2) -h, right +h.
float BoostShift(int idx, double h) { return static_cast<float>((idx & 1) ? h : -h); }
// R77: a view's boostShiftM and boost flag from the dual camera's frame: the boost record DCS renders with
// (Frame::boostH), not the shift the dual camera applied (Frame::h: 0 in a paused, inert, limited or off frame
// although DCS's camera is boosted). Unknown (NaN, flag clear) when the frame decided no record.
inline void FrameBoost(const ckipd::Frame& cf, int idx, float* shiftM, uint32_t* flags) {
  if (!cf.latched || !std::isfinite(cf.boostH)) return;
  *shiftM = BoostShift(idx, cf.boostH);
  *flags |= cdp::view_flags::boost;
}

// R69: the DLSS jitter in render texels (+x right, +y down; image = unjittered + jitter) from this frame's gProj view
// axis (ox, oy: P20 / P23, P21 / P23) and scales (p00, p11) against DCS's submitted XrFovf (angles, radians) of the
// view, viewport vw x vh. false when the FOVs disagree (the scales differ by more than 0.2 %) or the result exceeds
// 2 texels (not a jitter).
bool JitterPx(double ox, double oy, double p00, double p11, double vw, double vh, const float xrFov[4], float out[2]) {
  const double l = std::tan(static_cast<double>(xrFov[0])), r = std::tan(static_cast<double>(xrFov[1]));
  const double u = std::tan(static_cast<double>(xrFov[2])), d = std::tan(static_cast<double>(xrFov[3]));
  if (!(r > l) || !(u > d) || !(vw > 0) || !(vh > 0)) return false;
  const double sx = 2.0 / (r - l), sy = 2.0 / (u - d);
  if (!(std::fabs(p00 - sx) <= 2e-3 * sx) || !(std::fabs(p11 - sy) <= 2e-3 * sy)) return false;
  const double oxu = -(r + l) / (r - l), oyu = -(u + d) / (u - d);
  const double jx = (ox - oxu) * vw * 0.5, jy = -(oy - oyu) * vh * 0.5;
  if (!std::isfinite(jx) || !std::isfinite(jy) || std::fabs(jx) > 2.0 || std::fabs(jy) > 2.0) return false;
  out[0] = static_cast<float>(jx);
  out[1] = static_cast<float>(jy);
  return true;
}
