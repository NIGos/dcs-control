// Fixation depth publisher for Depth boost ([Perception] FixationDepth,
// default 0; design: dlss5vrframegen docs/FIXATION_DEPTH.md, read-only here).
// Not a performance optimization: it is outside the kill switch and is not
// one of the status word's 18 features.
//
// Interface (named file mappings in the session, both #pragma pack(8),
// little-endian, seq odd while writing and even when stable):
//  - reads  Local\DcsVrPerceptionGaze_v1  (GazeOut, the pupil shift layer
//    writes it at each xrLocateViews);
//  - writes Local\DcsVrFixationDepth_v1   (DepthIn, one record per rendered
//    frame, in frame order).
//  - writes Local\DcsVrDepthGrid_v1 ([Perception] DepthGrid, independent of
//    FixationDepth; DepthGrid struct below): a 32 x 32 grid over the whole
//    left periphery view (HMD view 0), read after the water passes like the
//    cone, for the layer's saccade landing prediction. One dispatch of
//    32 x 32 groups reduces every texel of that view (476 x 468 with DLSS:
//    about 15 x 15 texels per cell): nearestM = min distance, typicalM =
//    geometric mean (log-mean) of the distances, nearShare = share under
//    1.5 m (0..255), water bit per cell. 12 KB copied to a 3-slot staging
//    ring, mapped DO_NOT_WAIT >= 2 frames later (the grid is 2 frames old
//    when published), every frame. fovTan from DCS's projection (signed).
//
// Per frame, on the render thread (pass_timing.h's g_depthBoundary):
//  1. Views. DCS renders each main view's G-buffer as a run of GBufferPass
//     executions (cockpit, main, decal; R24 1.2) on the view's own depth
//     target. That DSV and its viewport are bound only inside the pass (see
//     the in-pass capture before CaptureRun); at each GBufferPass end they
//     and the G-buffer's cPerView constant buffer (VS b7, else PS b7) are
//     taken; consecutive passes on the same DSV and viewport are one run. A
//     run closes at the next pass that is not a GBufferPass.
//     When it is sampled: DCS's water passes draw water into the same depth
//     target with depth writes on and stencil composition WATER
//     (Bazar/shaders/enlight/waterCommon.hlsl Water_DepthStencilState,
//     common/stencil.hlsl), after the G-buffer and before the lighting and
//     every transparent pass (pass trace: RiversPass, WaterSeaPass, ...,
//     GBufferLightingPass, TransparentPass, TransparentCockpitPass). So the
//     target run is sampled at the end of WaterSeaPass: opaque scene plus
//     water, no glass or particles (flag bit4). A view without WaterSeaPass
//     is sampled at its GBufferLightingPass / the next view / the frame end.
//     Which run: every HMD view ends with a CopyToHMDPass and DCS renders
//     them in order (periphery L, periphery R, focus L, focus R; MFD sensor
//     views come before all of them), so HMD view t's run is the first run
//     after the t-th CopyToHMDPass of the frame. Measured 2026-10-11 (F-4E,
//     DLSS): all four views render their G-buffer at 816x804 into one shared
//     depth target, so size cannot tell focus from periphery. t = 2 with four
//     HMD views, else 0; the FOV check below moves t if needed. Without
//     CopyToHMDPass (fallback): the largest run size of the previous frame,
//     rank 0 among runs of that size. A frame ends at the next
//     CascadeShadowPass / HeightMapPass after a run or an HMD copy.
//  2. Gaze. GazeOut is read with a seq-guarded copy; the newest record is
//     used (DCS's xrWaitFrame/xrBeginFrame are not hooked in production, so
//     the frame's own displayTime is unknown) and its displayTime is
//     published. A record whose seq has not changed for 30 frames
//     counts as no gaze. Wanted view: 2 (left focus) with four views, else 0.
//     Periphery fallback (Decide, once per frame at its first G-buffer run):
//     when the 1° cone around the gaze is not inside the left focus view's
//     FOV (QV clamps the focus at the edges, or it lags the gaze), view 0
//     (left periphery, rendered first) is sampled instead with its own gaze
//     tangents; its cone is widened so it holds >= 40 texels (ConeDegFor:
//     about 1.1° at the DLSS periphery size, wider at lower densities) and
//     the ring is 1.5 times the cone. Flags: bit2 clear, bit5 set, view 0.
//  3. Projection. DCS's cPerView (Bazar/shaders/common/context.hlsl: gLocal,
//     gLocalInv, gView, gViewInv, gProj at byte 256) is bound to our compute
//     shader as b1, declared exactly as DCS declares it (default column-major
//     packing, DCS compiles with O3 only), so gProj[r][c] means what DCS's
//     shaders mean: clip = mul(float4(view, 1), gProj). The shader writes
//     gProj into the readback, so the CPU converts with the projection of
//     that very frame and view. Reverse-Z and an infinite far plane are
//     detected from it (ParseProj); the viewport's MinDepth/MaxDepth are
//     undone first.
//  4. Window. The shader maps the gaze tangents through gProj into the
//     viewport (exact for the rendered image) and Loads a G x G grid of
//     depth texels around it (stride s), G = 2 * half + 1 <= 127, sized on
//     the CPU from the view's pixels per tangent so the grid covers the 1.5°
//     ring (about 101 x 101 texels, stride 1, at 2028 px over ±31.5°). It
//     writes into our typed UAV buffer, copied (only the used bytes) into one
//     of 3 staging buffers, mapped with DO_NOT_WAIT >= 2 frames later. The
//     depth SRV is created on DCS's typeless depth texture (R32G8X24, R24G8,
//     R32, R16), Texture2D / Array / MS / MS array. While the shader runs,
//     DCS's DSV is unbound when it is the sampled texture (else d3d11 would
//     null our SRV) and put back exactly.
//  5. State. Everything touched on DCS's immediate context is saved and
//     restored: CS shader (+ class instances), CS CB 0-1 (with their *1
//     offsets), CS SRV 0-1 (depth, stencil), CS UAV 0 (counter kept with -1), OM RTVs + DSV (only
//     when the DSV had to be unbound; OM UAVs kept). No sampler, no other
//     stage. The split filter filters only VS/PS/IA/OM-blend/depth/RS setters
//     (none touched here) and its OM rule is unaffected; the d3dstate meter
//     treats OMSetRenderTargets* as "SRVs unknown" (correct). We run between
//     passes, never inside a pass, so no recorder ExecuteCommandList is open.
//  6. Summary (a worker thread, not the render thread): per sample the
//     direction from the texel centre (gProj inverted), the angle to the gaze,
//     the range in metres (forward distance x |dir|). Cone <= 1° (wider in
//     the periphery, see 2), ring (cone, 1.5 cone]. Water in the cone (the
//     stencil plane read with the depth: composition WATER or UNDERWATER)
//     sets flag bit3; its distances are the water surface's (sampled after
//     the water passes). near < 1.5 m, far > 3 m. medianM / nearestM / farMedianM
//     over the cone (ranges clamped to 20 km; sky = 20 km), 16-bin log
//     histogram 0.2 m .. 20 km of the cone. View check: DCS's FOV tangents
//     from gProj are compared with GazeOut.fovTan of every view; a decisive
//     best match other than the wanted view makes the frame invalid, and three
//     in a row move the target (HMD view index by the difference, or the
//     other eye's run in the fallback).
//  7. Publication in frame order; a frame that cannot be sampled is queued as
//     valid = 0 in the same FIFO. latencyFrames = frames between the dispatch
//     and the readback.
// Cost: GPU timestamps around our work (dispatch + copy), CPU QPC around the
// render-thread part; both in the 30 s log line.
// Test gaze ([Perception] FixationDepthTestGaze = "x,y", tangents): when no
// GazeOut mapping exists we create one and write that fixed gaze for every
// view, with each view's fovTan from DCS's projection of that HMD view once
// sampled (a self-consistent check only). [Perception] FixationDepthVerify=1
// samples every HMD view (or run) in turn and logs per index its size, DCS
// FOV tangents, best GazeOut match, camera x and median; =2 also logs one
// trace of the top-level passes and the DSVs bound in them.
// [Perception] FixationDepthDump=1 writes the next window as a PGM and logs
// a whole-texture readback of the depth target (one stall, debug only).
// [Perception] FarDepthExport (far_depth.h, independent of FixationDepth and
// DepthGrid) reuses the run capture, the CopyToHMDPass ordinal and the
// WaterSeaPass flush to copy HMD views 2 and 3 for Quad Views' Far depth; its
// in-pass arm also redirects UpdateSubresource to read cPerView on the CPU.
// SEH contains the render-thread and worker code; a fault latches the
// feature off. Install/uninstall are hot-reload safe: callback out and
// drained, worker joined, D3D objects released, views unmapped, handles closed.
// Included once from main.cpp inside its anonymous namespace, after
// pass_timing.h and periph_lod.h (plod::KindRaw).
#pragma once
#include "cost_timing.h"  // [Log] CostTiming
// (Inside main.cpp's anonymous namespace: no standard headers here; main.cpp
// has <algorithm>, <condition_variable>, <thread>, d3d11_1.h, d3dcompiler.h.)

#include "perception_suffix.h"  // R79: DCSVR_PERCEPTION_SHM_SUFFIX, one rule for every block
#include "far_depth_mask.h"     // [Perception] FarDepthOverlayMask: MaskMain (far_depth.h 5f)
#include "star_size.h"          // [Color] StarSize: the star draws by angle (StarBoundary)

namespace fixdepth {

// ---------------------------------------------------------------------------
// Shared structs (exactly as FIXATION_DEPTH.md)
// ---------------------------------------------------------------------------

#pragma pack(push, 8)
struct GazeOut {
  uint64_t seq;           // even = stable
  int64_t displayTime;    // XrTime of the located views
  uint32_t flags;         // bit0 valid gaze, bit1 saccade, bit2 per-eye gaze
  uint32_t viewCount;     // 2 or 4
  float gazeTan[4][2];    // per view: x right, y up, in that view's frame
  float fovTan[4][4];     // per view: left, right, up, down tangents (signed, XrFovf)
  float vergenceM;        // <= 0 unknown
};
struct DepthIn {
  uint64_t seq;           // even = stable
  int64_t displayTime;    // the GazeOut.displayTime the samples were taken for
  uint32_t flags;         // bit0 valid, bit1 reverse-Z detected, bit2 focus view
  uint32_t view;          // which view was sampled (GazeOut index)
  float coneDeg;          // radius actually used
  float nearShare, farShare, edgeNearShare, edgeFarShare;
  float medianM, nearestM, farMedianM;
  uint16_t histogram[16]; // log-distance bins, 0.2 m .. 20 km
  float latencyFrames;
};
#pragma pack(pop)
static_assert(sizeof(GazeOut) == 128, "GazeOut layout");
static_assert(offsetof(GazeOut, displayTime) == 8 && offsetof(GazeOut, flags) == 16 &&
                  offsetof(GazeOut, viewCount) == 20 && offsetof(GazeOut, gazeTan) == 24 &&
                  offsetof(GazeOut, fovTan) == 56 && offsetof(GazeOut, vergenceM) == 120,
              "GazeOut offsets");
static_assert(sizeof(DepthIn) == 96, "DepthIn layout");
static_assert(offsetof(DepthIn, flags) == 16 && offsetof(DepthIn, view) == 20 && offsetof(DepthIn, coneDeg) == 24 &&
                  offsetof(DepthIn, nearShare) == 28 && offsetof(DepthIn, edgeFarShare) == 40 &&
                  offsetof(DepthIn, medianM) == 44 && offsetof(DepthIn, farMedianM) == 52 &&
                  offsetof(DepthIn, histogram) == 56 && offsetof(DepthIn, latencyFrames) == 88,
              "DepthIn offsets");

// Local\DcsVrDepthGrid_v1 (2026-10-12, the Depth boost layer's saccade
// landing prediction): a coarse 32 x 32 grid over a whole view.
constexpr int kGridN = 32;
#pragma pack(push, 8)
struct DepthGrid {
  uint64_t seq;            // even = stable
  int64_t displayTime;     // newest GazeOut displayTime used (as DepthIn)
  uint32_t flags;          // bit0 valid, bit1 reverse-Z, bit3 water present, bit4 after the water passes
  uint32_t view;           // view sampled (GazeOut index)
  uint32_t w, h;           // 32 x 32
  float fovTan[4];         // left, right, up, down of that view, from DCS's projection (signed, XrFovf)
  float nearestM[kGridN * kGridN];     // min distance in the cell (m; 20 km = sky; 0 = no sample)
  float typicalM[kGridN * kGridN];     // geometric mean (log-mean) of the cell's distances (m)
  uint8_t nearShare[kGridN * kGridN];  // share of the cell under 1.5 m, 0..255
};
#pragma pack(pop)
static_assert(sizeof(DepthGrid) == 9264, "DepthGrid layout");
static_assert(offsetof(DepthGrid, displayTime) == 8 && offsetof(DepthGrid, flags) == 16 &&
                  offsetof(DepthGrid, view) == 20 && offsetof(DepthGrid, w) == 24 && offsetof(DepthGrid, h) == 28 &&
                  offsetof(DepthGrid, fovTan) == 32 && offsetof(DepthGrid, nearestM) == 48 &&
                  offsetof(DepthGrid, typicalM) == 4144 && offsetof(DepthGrid, nearShare) == 8240,
              "DepthGrid offsets");

constexpr uint32_t kGazeValid = 1, kGazeSaccade = 2, kGazePerEye = 4;
// Perception audit 2026-11-28 (4): a single combined gaze (no per-eye flag) is one direction from the eyes' midpoint.
// Taken from a view's own eye it samples beside the target by half the eye distance; the point the cyclopean ray
// meets at distance d lies at x + halfEye / d in the left eye's view (- in the right eye's). d: the last median depth.
inline double CyclopeanTanX(double tanX, bool leftEye, double halfEyeM, double distM) {
  if (!(halfEyeM > 0 && halfEyeM < 0.1) || !(distM > 0.3) || !std::isfinite(distM)) return tanX;
  return tanX + (leftEye ? 1.0 : -1.0) * halfEyeM / std::min(distM, 1e4);
}
std::atomic<float> g_lastMedianM{0};  // the last valid cone median (m)
std::atomic<uint64_t> g_cyclopeanSamples{0};
// Review 2026-11-29 (6): the eye distance for that correction. GazeOut carries none. The pupil shift layer's BoostOut
// (Local\DcsVrDepthBoost_v1 with the shared suffix; read-only here, opened by the worker tick) carries renderedIpdM,
// the distance of the eyes DCS renders with, written at the same xrLocateViews as GazeOut while Depth boost is on: it
// is used when its display time is within 1 s of the gaze's. Else the dual camera's eye pair (DCS's eye cameras,
// CockpitTrueIpd) while it runs and is at most two frames old. Neither (Depth boost and the dual camera off): no
// correction, each view samples along its own ray as in 0.7.2, counted and logged once. Before, the dual camera's
// last pair was read whether or not it ran (its values stay after a stop).
HANDLE g_eyeBoostMap = nullptr;
std::atomic<void*> g_eyeBoostView{nullptr};
ULONGLONG g_lastEyeBoostOpen = 0;
std::atomic<uint64_t> g_cyclopeanNoEye{0}, g_cyclopeanFromBoost{0}, g_cyclopeanFromPair{0};
bool g_cyclopeanNoEyeLogged = false;
constexpr uint32_t kDepthValid = 1, kDepthReverseZ = 2, kDepthFocus = 4;
// Added 2026-10-12 (existing bits unchanged, struct unchanged):
// bit3: water in the cone (stencil composition WATER/UNDERWATER, written by
//       DCS's water passes); its distances are the water surface's.
// bit4: the depth was read after DCS's water passes (WaterSeaPass), so water
//       surfaces are in it; 0 = read right after the G-buffer (no water pass
//       seen in that view: water would be missing).
// bit5: periphery fallback: the gaze cone was not inside the eye's focus
//       view, so that eye's periphery view was sampled (bit2 clear, `view` =
//       0 left / 1 right) with the cone widened to its texel density.
constexpr uint32_t kDepthWater = 8, kDepthWaterPass = 16, kDepthPeriphery = 32;
// DCS's stencil composition type (Bazar/shaders/common/stencil.hlsl): bits
// 3-5 of the stencil; 2 = water, 6 = underwater.
constexpr uint32_t kStencilWater = 2, kStencilUnderwater = 6;
inline bool IsWaterStencil(uint32_t st) {
  const uint32_t t = (st >> 3) & 7;
  return t == kStencilWater || t == kStencilUnderwater;
}

// Mapping names. R79 (R77c N1): the base names (= dcsvr_perception_shm.h's)
// plus DCSVR_PERCEPTION_SHM_SUFFIX, read at each open attempt like BoostOut,
// StereoAck and the periphery filter's GazeOut (perception_suffix.h). Tests
// may set an override (non-empty: used as it is); empty = the suffixed name.
constexpr const wchar_t* kGazeBase = L"Local\\DcsVrPerceptionGaze_v1";
constexpr const wchar_t* kDepthBase = L"Local\\DcsVrFixationDepth_v1";
constexpr const wchar_t* kGridBase = L"Local\\DcsVrDepthGrid_v1";
std::wstring g_gazeName, g_depthName, g_gridName;  // test overrides ("" = none)
std::wstring GazeName() { return g_gazeName.empty() ? perc_sfx::Name(kGazeBase) : g_gazeName; }
std::wstring DepthName() { return g_depthName.empty() ? perc_sfx::Name(kDepthBase) : g_depthName; }
std::wstring GridName() { return g_gridName.empty() ? perc_sfx::Name(kGridBase) : g_gridName; }

// ---------------------------------------------------------------------------
// Seq guard
// ---------------------------------------------------------------------------

// Seq-guarded copy of a shared record: true with a consistent copy, false
// when the writer stayed busy (odd) or kept changing it for `tries` attempts.
template <class T>
bool SeqRead(const void* shared, T& out, int tries = 64) {
  const volatile uint64_t* seq = static_cast<const volatile uint64_t*>(shared);
  for (int i = 0; i < tries; ++i) {
    const uint64_t s1 = *seq;
    if (s1 & 1) {
      YieldProcessor();
      continue;
    }
    MemoryBarrier();
    const volatile uint8_t* src = static_cast<const volatile uint8_t*>(shared);
    uint8_t* dst = reinterpret_cast<uint8_t*>(&out);
    for (size_t k = 0; k < sizeof(T); ++k) dst[k] = src[k];
    MemoryBarrier();
    const uint64_t s2 = *seq;
    if (s1 == s2) {
      memcpy(&out, &s1, sizeof(s1));
      return true;
    }
  }
  return false;
}

// Seq-guarded write (single writer): seq odd, payload, seq even.
template <class T>
void SeqWrite(void* shared, const T& v) {
  volatile uint64_t* seq = static_cast<volatile uint64_t*>(shared);
  uint64_t s = *seq;
  if (s & 1) ++s;  // a writer that died mid-write
  *seq = s + 1;
  MemoryBarrier();
  volatile uint8_t* dst = static_cast<volatile uint8_t*>(shared);
  const uint8_t* src = reinterpret_cast<const uint8_t*>(&v);
  for (size_t k = sizeof(uint64_t); k < sizeof(T); ++k) dst[k] = src[k];
  MemoryBarrier();
  *seq = s + 2;
}

// ---------------------------------------------------------------------------
// Projection (gProj, row-vector convention: clip = [x y z 1] * P)
// ---------------------------------------------------------------------------

struct Proj {
  double P[4][4] = {};
  bool ok = false, reverse = false, infinite = false;
  double farLimit = 0;  // depth at infinite distance
  double ox = 0, oy = 0;  // P20/P23, P21/P23: the NDC of the view axis
};

bool Finite(double v) { return std::isfinite(v); }

double DepthAtW(const Proj& p, double w) {
  const double z = (w - p.P[3][3]) / p.P[2][3];
  return (z * p.P[2][2] + p.P[3][2]) / w;
}

// m: logical P[r][c] at m[r * 4 + c].
Proj ParseProj(const float* m) {
  Proj p;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      p.P[r][c] = m[r * 4 + c];
      if (!Finite(p.P[r][c])) return p;
    }
  const double p23 = p.P[2][3];
  if (std::fabs(p23) < 1e-6 || std::fabs(p.P[3][3]) > 1e-4 * std::fabs(p23)) return p;  // not perspective
  if (std::fabs(p.P[0][0]) < 1e-6 || std::fabs(p.P[1][1]) < 1e-6) return p;
  if (std::fabs(p.P[0][3]) > 1e-4 || std::fabs(p.P[1][3]) > 1e-4) return p;
  p.ox = p.P[2][0] / p23;
  p.oy = p.P[2][1] / p23;
  const double d1 = DepthAtW(p, 1.0), d2 = DepthAtW(p, 1000.0);
  if (!Finite(d1) || !Finite(d2) || d1 == d2) return p;
  p.reverse = d1 > d2;
  p.farLimit = p.P[2][2] / p23;
  p.infinite = p.reverse ? std::fabs(p.farLimit) < 1e-6 : std::fabs(p.farLimit - 1.0) < 1e-6;
  p.ok = true;
  return p;
}

// Forward distance (clip w, metres) of an NDC depth; +inf for the sky / far plane.
double ForwardDist(const Proj& p, double d) {
  if (p.reverse ? d <= p.farLimit + 1e-9 : d >= p.farLimit - 1e-9) return INFINITY;
  const double den = d * p.P[2][3] - p.P[2][2];
  if (std::fabs(den) < 1e-30) return INFINITY;
  const double z = (p.P[3][2] - d * p.P[3][3]) / den;
  const double w = z * p.P[2][3] + p.P[3][3];
  if (!Finite(w) || w <= 0) return INFINITY;
  return w;
}

// View tangents (x right, y up per unit forward distance) <-> NDC.
void TanToNdc(const Proj& p, double tx, double ty, double& nx, double& ny) {
  nx = tx * p.P[0][0] + ty * p.P[1][0] + p.ox;
  ny = tx * p.P[0][1] + ty * p.P[1][1] + p.oy;
}
void NdcToTan(const Proj& p, double nx, double ny, double& tx, double& ty) {
  const double a = p.P[0][0], b = p.P[1][0], c = p.P[0][1], d = p.P[1][1];
  const double det = a * d - b * c;
  const double x = nx - p.ox, y = ny - p.oy;
  tx = (d * x - b * y) / det;
  ty = (a * y - c * x) / det;
}
// The view's FOV tangents (left, right, up, down; signed like XrFovf).
void DcsFov(const Proj& p, double fov[4]) {
  fov[0] = (-1.0 - p.ox) / p.P[0][0];
  fov[1] = (1.0 - p.ox) / p.P[0][0];
  fov[2] = (1.0 - p.oy) / p.P[1][1];
  fov[3] = (-1.0 - p.oy) / p.P[1][1];
}

struct Viewport {
  double x = 0, y = 0, w = 0, h = 0, minD = 0, maxD = 1;
};
// Pixel position (not rounded) of a view tangent.
void TanToPixel(const Proj& p, const Viewport& vp, double tx, double ty, double& px, double& py) {
  double nx, ny;
  TanToNdc(p, tx, ty, nx, ny);
  px = vp.x + (nx * 0.5 + 0.5) * vp.w;
  py = vp.y + (0.5 - 0.5 * ny) * vp.h;
}
// View tangent of a texel centre.
void TexelToTan(const Proj& p, const Viewport& vp, int ix, int iy, double& tx, double& ty) {
  const double nx = ((ix + 0.5 - vp.x) / vp.w) * 2.0 - 1.0;
  const double ny = 1.0 - ((iy + 0.5 - vp.y) / vp.h) * 2.0;
  NdcToTan(p, nx, ny, tx, ty);
}

// ---------------------------------------------------------------------------
// Window plan, histogram, summary
// ---------------------------------------------------------------------------

constexpr double kConeDeg = 1.0;
constexpr double kRingDeg = 1.5;
constexpr double kNearM = 1.5, kFarM = 3.0;
constexpr double kHistMinM = 0.2, kHistMaxM = 20000.0;
constexpr int kMaxHalf = 63;  // G <= 127
constexpr int kMaxG = 2 * kMaxHalf + 1;
constexpr int kHeader = 32;   // floats before the samples in the readback
constexpr int kMinCone = 4;
constexpr double kDeg = 0.017453292519943295;

struct Plan {
  int half = 0, stride = 1, G = 1;
  double radiusPx = 0;
};

// Grid covering `radiusDeg` (+ margin) around a gaze of tangents (gx, gy)
// at pxPerTan pixels per unit tangent on each axis.
Plan PlanWindow(double pxPerTanX, double pxPerTanY, double gx, double gy, double radiusDeg = kRingDeg + 0.1,
                int maxHalf = kMaxHalf) {
  Plan pl;
  const double g = std::sqrt(gx * gx + gy * gy);
  const double a = std::atan(g);
  // tan(a + r) - tan(a) bounds the tangent extent of the circle along the
  // radial direction (the steepest); the tangential extent is smaller.
  const double dt = std::tan(std::min(a + radiusDeg * kDeg, 89.0 * kDeg)) - g;
  pl.radiusPx = std::max(pxPerTanX, pxPerTanY) * dt + 1.0;
  pl.stride = std::max(1, static_cast<int>(std::ceil(pl.radiusPx / maxHalf)));
  pl.half = std::min(maxHalf, static_cast<int>(std::ceil(pl.radiusPx / pl.stride)));
  pl.G = 2 * pl.half + 1;
  return pl;
}

// The cone radius for a view: 1° unless that holds fewer than kMinConeTexels
// texels at the view's density (periphery: about 3 px per degree), then the
// radius that holds them. The ring is 1.5 times the cone.
constexpr double kMinConeTexels = 40;
double ConeDegFor(double pxPerTan) {
  if (!(pxPerTan > 0)) return kConeDeg;
  const double rPx = std::sqrt(kMinConeTexels / 3.14159265358979);
  return std::max(kConeDeg, std::atan(rPx / pxPerTan) / kDeg);
}

// True when the whole cone (radius coneDeg) around the gaze lies inside the
// view's FOV tangents (left, right, up, down; signed).
bool ConeInside(const float fov[4], double gx, double gy, double coneDeg) {
  if (!(fov[1] > fov[0]) || !(fov[2] > fov[3])) return false;
  const double ax = std::atan(gx), ay = std::atan(gy), r = coneDeg * kDeg;
  return std::tan(ax - r) >= fov[0] && std::tan(ax + r) <= fov[1] && std::tan(ay + r) <= fov[2] &&
         std::tan(ay - r) >= fov[3];
}

int HistBin(double m) {
  if (!(m > kHistMinM)) return 0;
  if (m >= kHistMaxM) return 15;
  const int b = static_cast<int>(std::floor(16.0 * std::log(m / kHistMinM) / std::log(kHistMaxM / kHistMinM)));
  return b < 0 ? 0 : b > 15 ? 15 : b;
}

struct Window {
  float P[16] = {};      // gProj as the shader read it
  int cx = 0, cy = 0;    // centre texel
  int G = 0, half = 0, stride = 1;
  Viewport vp;
  double gx = 0, gy = 0; // gaze tangents
  const float* samples = nullptr;  // G * G raw depth, < 0 = outside
  const float* stencil = nullptr;  // G * G stencil values (optional)
};

struct Summary {
  bool valid = false, reverse = false, infinite = false;
  int cone = 0, ring = 0;
  float nearShare = 0, farShare = 0, edgeNearShare = 0, edgeFarShare = 0;
  float medianM = 0, nearestM = 0, farMedianM = 0;
  uint16_t hist[16] = {};
  double dcsFov[4] = {};
  int water = 0;  // cone samples on water
};

float Median(std::vector<float>& v) {
  if (v.empty()) return 0;
  const size_t m = v.size() / 2;
  std::nth_element(v.begin(), v.begin() + m, v.end());
  float hi = v[m];
  if (v.size() % 2) return hi;
  const float lo = *std::max_element(v.begin(), v.begin() + m);
  return 0.5f * (lo + hi);
}

Summary Summarize(const Window& w, double coneDeg = kConeDeg, double ringDeg = kRingDeg) {
  Summary s;
  const Proj p = ParseProj(w.P);
  if (!p.ok || !w.samples || w.G <= 0 || w.vp.w <= 0 || w.vp.h <= 0) return s;
  s.reverse = p.reverse;
  s.infinite = p.infinite;
  DcsFov(p, s.dcsFov);
  const double gl = std::sqrt(w.gx * w.gx + w.gy * w.gy + 1.0);
  const double cosCone = std::cos(coneDeg * kDeg), cosRing = std::cos(ringDeg * kDeg);
  const double dscale = w.vp.maxD - w.vp.minD;
  std::vector<float> cone, farv;
  cone.reserve(static_cast<size_t>(w.G) * w.G);
  int cn = 0, cf = 0, rn = 0, rf = 0;
  float nearest = static_cast<float>(kHistMaxM);
  uint32_t hist[16] = {};
  for (int j = 0; j < w.G; ++j) {
    const int iy = w.cy + (j - w.half) * w.stride;
    for (int i = 0; i < w.G; ++i) {
      const float raw = w.samples[j * w.G + i];
      if (!(raw >= 0.0f)) continue;  // outside the viewport (or NaN)
      const int ix = w.cx + (i - w.half) * w.stride;
      double tx, ty;
      TexelToTan(p, w.vp, ix, iy, tx, ty);
      const double dl = std::sqrt(tx * tx + ty * ty + 1.0);
      const double c = (tx * w.gx + ty * w.gy + 1.0) / (dl * gl);
      if (c < cosRing) continue;
      const double d = dscale != 0 ? (raw - w.vp.minD) / dscale : raw;
      const double fwd = ForwardDist(p, d);
      double r = fwd * dl;
      if (!(r < kHistMaxM)) r = kHistMaxM;
      const float rf32 = static_cast<float>(r);
      const bool isNear = r < kNearM, isFar = r > kFarM;
      if (c >= cosCone) {
        ++s.cone;
        if (w.stencil && IsWaterStencil(static_cast<uint32_t>(w.stencil[j * w.G + i]))) ++s.water;
        cn += isNear;
        cf += isFar;
        cone.push_back(rf32);
        if (isFar) farv.push_back(rf32);
        nearest = std::min(nearest, rf32);
        ++hist[HistBin(r)];
      } else {
        ++s.ring;
        rn += isNear;
        rf += isFar;
      }
    }
  }
  if (s.cone < kMinCone) return s;
  s.nearShare = static_cast<float>(cn) / s.cone;
  s.farShare = static_cast<float>(cf) / s.cone;
  if (s.ring > 0) {
    s.edgeNearShare = static_cast<float>(rn) / s.ring;
    s.edgeFarShare = static_cast<float>(rf) / s.ring;
  }
  s.nearestM = nearest;
  s.medianM = Median(cone);
  s.farMedianM = Median(farv);
  for (int b = 0; b < 16; ++b) s.hist[b] = static_cast<uint16_t>(std::min<uint32_t>(hist[b], 65535));
  s.valid = true;
  return s;
}

// Which GazeOut view has the FOV DCS rendered with. Tangents compared as
// signed (XrFovf) and, as a second convention, with left/down given as
// magnitudes. best = -1 when nothing is within `tol`.
struct Match {
  int best = -1, convention = 0;
  double err = 1e9, second = 1e9;
  bool decisive = false;
};
Match MatchFov(const GazeOut& g, const double dcs[4], double tol = 0.03, double margin = 0.004) {
  Match m;
  const uint32_t n = std::min<uint32_t>(g.viewCount, 4);
  for (int conv = 0; conv < 2; ++conv) {
    double errs[4];
    for (uint32_t v = 0; v < 4; ++v) {
      errs[v] = 1e9;
      if (v >= n) continue;
      double f[4] = {g.fovTan[v][0], g.fovTan[v][1], g.fovTan[v][2], g.fovTan[v][3]};
      if (conv == 1) {
        f[0] = -f[0];
        f[3] = -f[3];
      }
      double e = 0;
      for (int k = 0; k < 4; ++k) e = std::max(e, std::fabs(f[k] - dcs[k]));
      errs[v] = Finite(e) ? e : 1e9;
    }
    int b = -1;
    double be = 1e9, se = 1e9;
    for (int v = 0; v < 4; ++v) {
      if (errs[v] < be) {
        se = be;
        be = errs[v];
        b = v;
      } else if (errs[v] < se) {
        se = errs[v];
      }
    }
    if (be < m.err) {
      m.err = be;
      m.second = se;
      m.best = b;
      m.convention = conv;
    }
  }
  if (m.err > tol) m.best = -1;
  m.decisive = m.best >= 0 && m.second - m.err > margin;
  return m;
}

// #64 round 5: the FOV the run was rendered with (tangents, MatchFov's convention) against one view of one of DCS's
// own xrLocateViews calls (XrFovf angles). Exact up to float rounding: DCS builds its projection from that FOV.
inline bool FovEqualsLocated(const double dcs[4], const float ang[4], int convention, double tol = 2e-3) {
  for (int k = 0; k < 4; ++k) {
    if (!(ang[k] > -1.5f && ang[k] < 1.5f)) return false;
    double t = std::tan(static_cast<double>(ang[k]));
    if (convention == 1 && (k == 0 || k == 3)) t = -t;
    if (!(std::fabs(t - dcs[k]) <= tol)) return false;
  }
  return true;
}
// Defined after cockpit_mask.h (its xrLocateViews ring): 1 = one of DCS's last located views sets has view `view`
// with the run's FOV (the identity holds: the GazeOut it was checked against belongs to another frame), 0 = none has,
// -1 = no record to tell (the hook not recording: it records only with the cockpit mask export and a reader, i.e.
// frame generation; REVIEW_R3 #3).
int LocatedViewHasFov(uint32_t view, const double dcs[4], int convention);

// ---------------------------------------------------------------------------
// Compute shader
// ---------------------------------------------------------------------------

const char kShader[] = R"(
cbuffer FdParams : register(b0) {
  float2 gGaze; float2 gVpOrg; float2 gVpSize; int2 gTex;
  int gSlice; int gStride; int gHalf; int gG;
};
cbuffer cPerView : register(b1) {
  float4x4 gLocal, gLocalInv;
  float4x4 gView, gViewInv;
  float4x4 gProj, gProjInv;
};
#if FD_MS && FD_ARRAY
Texture2DMSArray<float> gDepth : register(t0);
Texture2DMSArray<uint2> gStencil : register(t1);
#elif FD_MS
Texture2DMS<float> gDepth : register(t0);
Texture2DMS<uint2> gStencil : register(t1);
#elif FD_ARRAY
Texture2DArray<float> gDepth : register(t0);
Texture2DArray<uint2> gStencil : register(t1);
#else
Texture2D<float> gDepth : register(t0);
Texture2D<uint2> gStencil : register(t1);
#endif
RWBuffer<float> gOut : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  float p23 = gProj[2][3];
  float ndcx = gGaze.x * gProj[0][0] + gGaze.y * gProj[1][0] + gProj[2][0] / p23;
  float ndcy = gGaze.x * gProj[0][1] + gGaze.y * gProj[1][1] + gProj[2][1] / p23;
  float cxf = gVpOrg.x + (ndcx * 0.5 + 0.5) * gVpSize.x;
  float cyf = gVpOrg.y + (0.5 - 0.5 * ndcy) * gVpSize.y;
  cxf = clamp(cxf, -100000.0, 100000.0);
  cyf = clamp(cyf, -100000.0, 100000.0);
  int2 c = int2(floor(cxf), floor(cyf));
  if (id.x == 0 && id.y == 0) {
    [unroll] for (int r = 0; r < 4; ++r) [unroll] for (int k = 0; k < 4; ++k) gOut[r * 4 + k] = gProj[r][k];
    gOut[16] = (float)c.x; gOut[17] = (float)c.y; gOut[18] = cxf; gOut[19] = cyf;
    gOut[20] = gViewInv[0][0]; gOut[21] = gViewInv[0][1]; gOut[22] = gViewInv[0][2];
    gOut[23] = gViewInv[3][0]; gOut[24] = gViewInv[3][1]; gOut[25] = gViewInv[3][2];
    gOut[26] = 1.0;
  }
  if ((int)id.x >= gG || (int)id.y >= gG) return;
  int2 p = c + (int2(id.xy) - gHalf) * gStride;
  int2 lo = int2(max(0, (int)floor(gVpOrg.x)), max(0, (int)floor(gVpOrg.y)));
  int2 hi = min(gTex, int2(floor(gVpOrg + gVpSize)));
  float d = -1.0;
  uint st = 0;  // no stencil view bound: reads 0
  if (all(p >= lo) && all(p < hi)) {
#if FD_MS && FD_ARRAY
    d = gDepth.Load(int3(p, gSlice), 0);
    st = gStencil.Load(int3(p, gSlice), 0).g;
#elif FD_MS
    d = gDepth.Load(p, 0);
    st = gStencil.Load(p, 0).g;
#elif FD_ARRAY
    d = gDepth.Load(int4(p, gSlice, 0));
    st = gStencil.Load(int4(p, gSlice, 0)).g;
#else
    d = gDepth.Load(int3(p, 0));
    st = gStencil.Load(int3(p, 0)).g;
#endif
  }
  gOut[32 + id.y * gG + id.x] = d;
  gOut[32 + gG * gG + id.y * gG + id.x] = (float)st;
}
)";

struct Params {
  float gaze[2], vpOrg[2], vpSize[2];
  int32_t tex[2];
  int32_t slice, stride, half, G;
};
static_assert(sizeof(Params) == 48, "FdParams layout");

// The grid reduction: one 16 x 16 group per cell; each thread walks its
// share of the cell's texels (the cell bounds split the viewport evenly),
// converts depth to distance along the ray with gProj as the CPU does for
// the cone (sky and anything at or past the far limit = 20 km), then the
// group reduces min, sum of logs, near count, sample count, water count.
// Output (raw words): nearest[1024], typical[1024], packed[1024] (bits 0-7
// near share 0..255, bit 8 water in the cell, bit 9 has samples), then gProj
// (16 floats) at word 3072.
const char kGridShader[] = R"(
cbuffer GridParams : register(b0) {
  float2 gVpOrg; float2 gVpSize; int2 gTex; float gMinD; float gMaxD;
};
cbuffer cPerView : register(b1) {
  float4x4 gLocal, gLocalInv;
  float4x4 gView, gViewInv;
  float4x4 gProj, gProjInv;
};
#if FD_MS && FD_ARRAY
Texture2DMSArray<float> gDepth : register(t0);
Texture2DMSArray<uint2> gStencil : register(t1);
#define LOADD(p) gDepth.Load(int3(p, 0), 0)
#define LOADS(p) gStencil.Load(int3(p, 0), 0).g
#elif FD_MS
Texture2DMS<float> gDepth : register(t0);
Texture2DMS<uint2> gStencil : register(t1);
#define LOADD(p) gDepth.Load(p, 0)
#define LOADS(p) gStencil.Load(p, 0).g
#elif FD_ARRAY
Texture2DArray<float> gDepth : register(t0);
Texture2DArray<uint2> gStencil : register(t1);
#define LOADD(p) gDepth.Load(int4(p, 0, 0))
#define LOADS(p) gStencil.Load(int4(p, 0, 0)).g
#else
Texture2D<float> gDepth : register(t0);
Texture2D<uint2> gStencil : register(t1);
#define LOADD(p) gDepth.Load(int3(p, 0))
#define LOADS(p) gStencil.Load(int3(p, 0)).g
#endif
RWByteAddressBuffer gOut : register(u0);
groupshared float sMin[256];
groupshared float sLog[256];
groupshared uint sNear[256];
groupshared uint sN[256];
groupshared uint sW[256];
[numthreads(16, 16, 1)]
void main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID, uint gi : SV_GroupIndex) {
  float p22 = gProj[2][2], p23 = gProj[2][3], p32 = gProj[3][2], p33 = gProj[3][3];
  float ox = gProj[2][0] / p23, oy = gProj[2][1] / p23;
  float d1 = ((1.0 - p33) / p23 * p22 + p32);
  float d2 = ((1000.0 - p33) / p23 * p22 + p32) / 1000.0;
  bool rev = d1 > d2;
  float lim = p22 / p23;
  int x0 = max(0, (int)floor(gVpOrg.x + gid.x * gVpSize.x / 32.0));
  int x1 = min(gTex.x, (int)floor(gVpOrg.x + (gid.x + 1) * gVpSize.x / 32.0));
  int y0 = max(0, (int)floor(gVpOrg.y + gid.y * gVpSize.y / 32.0));
  int y1 = min(gTex.y, (int)floor(gVpOrg.y + (gid.y + 1) * gVpSize.y / 32.0));
  float mn = 1e30, sl = 0;
  uint nn = 0, n = 0, nw = 0;
  float dscale = gMaxD - gMinD;
  for (int y = y0 + (int)tid.y; y < y1; y += 16) {
    for (int x = x0 + (int)tid.x; x < x1; x += 16) {
      int2 p = int2(x, y);
      float d = LOADD(p);
      uint st = LOADS(p);
      float dn = dscale != 0 ? (d - gMinD) / dscale : d;
      float r = 20000.0;
      bool sky = rev ? dn <= lim + 1e-9 : dn >= lim - 1e-9;
      if (!sky) {
        float z = (p32 - dn * p33) / (dn * p23 - p22);
        float w = z * p23 + p33;
        if (w > 0) {
          float nx = ((x + 0.5 - gVpOrg.x) / gVpSize.x) * 2.0 - 1.0;
          float ny = 1.0 - ((y + 0.5 - gVpOrg.y) / gVpSize.y) * 2.0;
          float tx = (nx - ox) / gProj[0][0], ty = (ny - oy) / gProj[1][1];
          r = min(w * sqrt(1.0 + tx * tx + ty * ty), 20000.0);
        }
      }
      mn = min(mn, r);
      sl += log(max(r, 0.01));
      nn += r < 1.5 ? 1u : 0u;
      n += 1u;
      uint t = (st >> 3) & 7u;
      nw += (t == 2u || t == 6u) ? 1u : 0u;
    }
  }
  sMin[gi] = mn; sLog[gi] = sl; sNear[gi] = nn; sN[gi] = n; sW[gi] = nw;
  GroupMemoryBarrierWithGroupSync();
  [unroll] for (uint k = 128; k > 0; k >>= 1) {
    if (gi < k) {
      sMin[gi] = min(sMin[gi], sMin[gi + k]);
      sLog[gi] += sLog[gi + k];
      sNear[gi] += sNear[gi + k];
      sN[gi] += sN[gi + k];
      sW[gi] += sW[gi + k];
    }
    GroupMemoryBarrierWithGroupSync();
  }
  if (gi == 0) {
    uint c = gid.y * 32 + gid.x;
    uint cnt = sN[0];
    float nearest = cnt ? sMin[0] : 0.0;
    float typical = cnt ? exp(sLog[0] / cnt) : 0.0;
    uint share = cnt ? (uint)floor(255.0 * sNear[0] / cnt + 0.5) : 0u;
    gOut.Store(c * 4, asuint(nearest));
    gOut.Store((1024 + c) * 4, asuint(typical));
    gOut.Store((2048 + c) * 4, share | (sW[0] ? 256u : 0u) | (cnt ? 512u : 0u));
    if (c == 0) {
      [unroll] for (int r = 0; r < 4; ++r) [unroll] for (int q = 0; q < 4; ++q) gOut.Store((3072 + r * 4 + q) * 4, asuint(gProj[r][q]));
    }
  }
}
)";
constexpr int kGridWords = 3 * kGridN * kGridN + 16;

struct GridParams {
  float vpOrg[2], vpSize[2];
  int32_t tex[2];
  float minD, maxD;
};
static_assert(sizeof(GridParams) == 32, "GridParams layout");

// The published grid from the shader's words (pure; tests use it too).
DepthGrid BuildGrid(const uint32_t* words, int64_t displayTime, uint32_t view, bool afterWater) {
  DepthGrid g{};
  g.displayTime = displayTime;
  g.view = view;
  g.w = g.h = kGridN;
  float P[16];
  memcpy(P, words + 3 * kGridN * kGridN, sizeof(P));
  const Proj pr = ParseProj(P);
  bool water = false, any = false;
  for (int c = 0; c < kGridN * kGridN; ++c) {
    memcpy(&g.nearestM[c], words + c, 4);
    memcpy(&g.typicalM[c], words + kGridN * kGridN + c, 4);
    const uint32_t pk = words[2 * kGridN * kGridN + c];
    g.nearShare[c] = static_cast<uint8_t>(pk & 255);
    water |= (pk & 256) != 0;
    any |= (pk & 512) != 0;
  }
  if (pr.ok) {
    double f[4];
    DcsFov(pr, f);
    for (int k = 0; k < 4; ++k) g.fovTan[k] = static_cast<float>(f[k]);
  }
  g.flags = (pr.ok && any ? kDepthValid : 0) | (pr.ok && pr.reverse ? kDepthReverseZ : 0) | (water ? kDepthWater : 0) |
            (afterWater ? kDepthWaterPass : 0);
  return g;
}

std::vector<uint8_t> g_blob[4];  // variant = ms * 2 + array
std::vector<uint8_t> g_gridBlob[4];
std::atomic<bool> g_blobsReady{false};
std::string g_compileError;
// C5: a failed compile is latched for the session (the source is fixed: retrying each second only loaded
// d3dcompiler_47 again); Install reports it once as the part's status.
std::atomic<bool> g_compileFailed{false};

bool CompileShadersOnce();
bool CompileShaders() {
  if (g_blobsReady.load()) return true;
  if (g_compileFailed.load()) return false;
  if (CompileShadersOnce()) return true;
  g_compileFailed = true;
  return false;
}
bool CompileShadersOnce() {
  wchar_t sys[MAX_PATH];
  const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
  if (!n || n >= MAX_PATH) return false;
  HMODULE m = LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str());
  if (!m) {
    g_compileError = "d3dcompiler_47.dll not loadable";
    return false;
  }
  auto compile = reinterpret_cast<pD3DCompile>(GetProcAddress(m, "D3DCompile"));
  if (!compile) {
    g_compileError = "D3DCompile not exported";
    return false;
  }
  for (int v = 0; v < 4; ++v) {
    const D3D_SHADER_MACRO defs[] = {{"FD_MS", (v & 2) ? "1" : "0"}, {"FD_ARRAY", (v & 1) ? "1" : "0"}, {nullptr, nullptr}};
    ID3DBlob* code = nullptr;
    ID3DBlob* err = nullptr;
    const HRESULT hr = compile(kShader, sizeof(kShader) - 1, "fixation_depth", defs, nullptr, "main", "cs_5_0",
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr) || !code) {
      g_compileError = err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize())
                           : std::string("D3DCompile failed");
      if (err) err->Release();
      if (code) code->Release();
      return false;
    }
    const uint8_t* b = static_cast<const uint8_t*>(code->GetBufferPointer());
    g_blob[v].assign(b, b + code->GetBufferSize());
    code->Release();
    if (err) err->Release();
    code = err = nullptr;
    const HRESULT hg = compile(kGridShader, sizeof(kGridShader) - 1, "depth_grid", defs, nullptr, "main", "cs_5_0",
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hg) || !code) {
      g_compileError = err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize())
                           : std::string("D3DCompile (grid) failed");
      if (err) err->Release();
      if (code) code->Release();
      return false;
    }
    b = static_cast<const uint8_t*>(code->GetBufferPointer());
    g_gridBlob[v].assign(b, b + code->GetBufferSize());
    code->Release();
    if (err) err->Release();
  }
  g_blobsReady = true;
  return true;
}

// SRV format of the stencil plane (UNKNOWN: none).
DXGI_FORMAT StencilSrvFormat(DXGI_FORMAT tex) {
  switch (tex) {
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_X24_TYPELESS_G8_UINT;
    default: return DXGI_FORMAT_UNKNOWN;
  }
}

// SRV format for a typeless depth texture (UNKNOWN: not sampleable).
DXGI_FORMAT SrvFormat(DXGI_FORMAT tex) {
  switch (tex) {
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
    default: return DXGI_FORMAT_UNKNOWN;
  }
}

// ---------------------------------------------------------------------------
// Statistics (any thread)
// ---------------------------------------------------------------------------

std::atomic<uint64_t> g_frames{0}, g_runs{0}, g_dispatches{0}, g_published{0}, g_publishedValid{0},
    g_noGaze{0}, g_staleGaze{0}, g_noTarget{0}, g_ringFull{0}, g_noSrv{0}, g_badProj{0}, g_mismatch{0}, g_mismatchLocated{0},
    g_noMatch{0}, g_matchOk{0}, g_retarget{0}, g_omUnbinds{0}, g_mapLate{0}, g_badCb{0};
// Two bits in one word, so that a draw of DCS's reads both with one load: the latched fault (load / store, as a bool),
// and the uninstall's stop. While the stop is set every hook entry only forwards and nothing is armed or re-armed; it
// is set before the hooks are waited for and cleared when everything they use has been released (Uninstall).
struct FaultWord {
  static constexpr uint8_t kFault = 1, kStop = 2;
  std::atomic<uint8_t> w{0};
  bool load(std::memory_order o = std::memory_order_seq_cst) const { return w.load(o) & kFault; }
  void store(bool v, std::memory_order o = std::memory_order_seq_cst) {
    if (v) w.fetch_or(kFault, o);
    else w.fetch_and(static_cast<uint8_t>(~kFault), o);
  }
  bool operator=(bool v) { return store(v), v; }
  // (acquire: what the hook reads next, g_s.ctx first, is not older; a plain load on x64)
  uint8_t Bits() const { return w.load(std::memory_order_acquire); }
  bool Stopped() const { return Bits() & kStop; }
  void SetStop(bool v) {
    if (v) w.fetch_or(kStop);
    else w.fetch_and(static_cast<uint8_t>(~kStop));
  }
};
FaultWord g_fault;
// R69: the first fault of this load, for the log (fault latched line): the SEH site, the exception code and the
// faulting address as module + offset (Tick resolves the module). A site's number is its line in this file when the sites
// were named, and stays: __LINE__ would change the payload's bytes with every line above it. The log names the site too.
enum FaultSite : int {
  kFaultJob = 1381,         // the worker's summary (ProcessJobSeh)
  kFaultToggle = 2319,      // our entries put back after a table toggle (AfterToggleSeh)
  kFaultRepair = 2394,      // ... and the table made normal again (RepairNormal, TpAfter)
  kFaultDrawPre = 7241,     // before a draw of DCS's (DrawPreSeh)
  kFaultDrawPost = 7249,    // after it (DrawPostSeh)
  kFaultPreOverlay = 7855,  // Far depth's pre-overlay copy (FarPreOverlaySeh)
  kFaultBoundary = 8661,    // a pass boundary (OnBoundaryGuarded)
};
inline const char* FaultSiteName(int site) {
  switch (site) {
    case kFaultJob: return "the worker's summary";
    case kFaultToggle: return "after a table toggle";
    case kFaultRepair: return "the table repair";
    case kFaultDrawPre: return "before a draw";
    case kFaultDrawPost: return "after a draw";
    case kFaultPreOverlay: return "the pre-overlay copy";
    case kFaultBoundary: return "a pass boundary";
  }
  return "unnamed";
}
std::atomic<int> g_faultSite{0};
std::atomic<uint32_t> g_faultCode{0};
std::atomic<uintptr_t> g_faultAddr{0};
inline int FaultNote(EXCEPTION_POINTERS* ep, int site) {
  int none = 0;
  if (ep && ep->ExceptionRecord && g_faultSite.compare_exchange_strong(none, site)) {
    g_faultCode = ep->ExceptionRecord->ExceptionCode;
    g_faultAddr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
  }
  return EXCEPTION_EXECUTE_HANDLER;
}
// Which outputs are on ([Perception] FixationDepth, DepthGrid); either alone
// or both (then they share the boundary callback, the in-pass capture and
// the frame logic).
std::atomic<bool> g_coneOn{true}, g_gridOn{false};
// Whether the cone samples (the worker tick: a gaze reader publishes, a test gaze or GazeDof). Review 2026-11-29 (2):
// apart from g_coneOn and never part of Tick's reinstall test, so a gap of the gaze reader only pauses the sampling
// (before, each flip reinstalled fixation depth, and with it restarted the dual camera).
std::atomic<bool> g_coneReader{true};
inline bool ConeSampling() { return g_coneOn.load() && g_coneReader.load(std::memory_order_relaxed); }
std::atomic<uint64_t> g_gridDispatches{0}, g_gridPublished{0}, g_gridValid{0}, g_gridLate{0}, g_gridRingFull{0};
double g_gridUsSum = 0, g_gridUsMax = 0, g_gridCpuUsSum = 0;  // under g_statMutex
uint64_t g_gridUsN = 0, g_gridCpuN = 0;
std::atomic<int> g_targetK{0};     // size mode: rank among the largest runs
std::atomic<int> g_hmdOffset{0};   // HMD mode: HMD view index - GazeOut view index (learned by the FOV check)
std::atomic<uint64_t> g_periphFrames{0}, g_afterWater{0}, g_waterFrames{0};
std::atomic<int> g_passesMin{0}, g_passesMax{0};  // GBufferPass executions in the sampled run (since the last log)
std::atomic<uint64_t> g_execFrame{0};
std::atomic<int> g_verify{0};
std::atomic<bool> g_dumpWanted{false};
std::wstring g_dumpDir;  // set before g_dumpWanted
std::mutex g_statMutex;
double g_gpuUsSum = 0, g_gpuUsMax = 0, g_cpuUsSum = 0, g_cpuUsMax = 0, g_latSum = 0;
uint64_t g_gpuN = 0, g_cpuN = 0, g_latN = 0;
DepthIn g_last{};
int g_lastConv = -1;
std::string g_lastNote;
// Verify mode: per run rank.
struct RankInfo {
  int w = 0, h = 0, best = -2, dcsSamples = 0;
  double fov[4] = {}, camX = 0;
  float median = 0, nearShare = 0;
};
RankInfo g_rank[16];
// Latest DCS FOV of the sampled run (window sizing, test gaze).
// DCS's FOV per sampled index (HMD view or run rank) from the latest readback
// (window sizing; the test gaze writer's fovTan).
std::atomic<float> g_dcsFov[8][4] = {};
std::atomic<bool> g_haveDcsFov[8] = {};

// ---------------------------------------------------------------------------
// Render-thread state
// ---------------------------------------------------------------------------

struct Slot {
  bool busy = false, gpu = false, timed = false;
  uint64_t frame = 0;
  ID3D11Buffer* staging = nullptr;
  ID3D11Query* ts0 = nullptr;
  ID3D11Query* ts1 = nullptr;
  ID3D11Query* dj = nullptr;
  // meta
  GazeOut gaze{};
  uint32_t view = 0;
  int G = 0, half = 0, stride = 1, rank = 0, w = 0, h = 0;
  Viewport vp;
  double gx = 0, gy = 0, cpuUs = 0;
  bool wantFocus = false;
  bool hmdMode = false;  // rank = HMD view index (else rank among the largest runs)
  bool afterWater = false, periphery = false;
  double coneDeg = kConeDeg, ringDeg = kRingDeg;
};

struct SrvEntry {
  ID3D11Resource* tex = nullptr;  // identity only (the SRV holds the reference)
  UINT slice = 0;
  int variant = 0;
  ID3D11ShaderResourceView* srv = nullptr;
  ID3D11ShaderResourceView* stencil = nullptr;  // may be null (no stencil plane)
  uint64_t lastFrame = 0;
};

struct Run {
  bool open = false;
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11Resource* tex = nullptr;  // identity (held by dsv)
  UINT slice = 0;
  int variant = 0;
  DXGI_FORMAT texFmt = DXGI_FORMAT_UNKNOWN;
  UINT texW = 0, texH = 0;
  D3D11_VIEWPORT vp{};
  ID3D11Buffer* cb = nullptr;
  UINT cbFirst = 0, cbNum = 0;
  D3D11_COMPARISON_FUNC depthFunc = D3D11_COMPARISON_NEVER;
  int passes = 0;  // GBufferPass executions merged into this run so far
  // Far depth export (far_depth.h): DCS's texture as it is (texFmt is
  // UNKNOWN without an SRV bind flag), whether the in-pass arm held, and the
  // CPU copy of this pass's cPerView matrices (logical P[r][c] at r * 4 + c).
  DXGI_FORMAT rawFmt = DXGI_FORMAT_UNKNOWN;
  UINT mipLevels = 1;
  bool armOk = false, cpuProj = false;
  float proj[16] = {}, viewInv[16] = {};
  float origin[3] = {};    // R71: this pass's gOrigin (DCS's floating render origin) when originOk
  bool originOk = false;
};

struct State {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11DeviceContext1* ctx1 = nullptr;
  ID3D11ComputeShader* cs[4] = {};
  ID3D11Buffer* params = nullptr;
  ID3D11Buffer* out = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  Slot ring[3];
  int head = 0, count = 0;
  // Depth grid: shaders, parameters, the raw output buffer and its ring.
  ID3D11ComputeShader* gridCs[4] = {};
  ID3D11Buffer* gridParams = nullptr;
  ID3D11Buffer* gridOut = nullptr;
  ID3D11UnorderedAccessView* gridUav = nullptr;
  Slot gridRing[3];  // staging, queries, frame, gaze, view, afterWater
  int gridHead = 0, gridCount = 0;
  Run gridPending;
  bool hasGridPending = false;
  SrvEntry srv[8];  // R65: 8 (was 4): the cockpit mask samples up to four HMD views' targets besides the cone / grid
  Run run;
  // Frame.
  uint64_t frame = 0;
  int runsThisFrame = 0;
  bool sampled = false;
  std::vector<std::pair<int, int>> sizes, lastSizes;
  uint32_t verifyCounter = 0;
  bool loggedSetup = false;
  int hmdOrd = 0, lastHmdCount = 0;  // CopyToHMDPass ends in this / the last frame
  // The frame's decision (Decide): gaze, GazeOut view to sample, fallback.
  bool decided = false, haveGaze = false, focus = false, periphery = false;
  GazeOut gaze{};
  uint32_t want = 2;
  // The target run waits for DCS's water passes (FlushPending).
  Run pending;
  bool hasPending = false, pendingHmd = false, waterSeen = false;
  int pendingIdx = 0, pendingW = 0, pendingH = 0;
  bool content = false;              // a G-buffer run or an HMD copy since the frame began
  // Far depth export: the focus view waiting for its WaterSeaPass end.
  Run farPending;
  bool hasFarPending = false;
  int farIdx = 0;
  // Gaze freshness.
  uint64_t lastGazeSeq = 0;
  uint64_t gazeSeqFrame = 0;
};
State g_s;
// R51 VrFx (color_pass.h FxViewPre): every HMD view's last G-buffer run (its depth target and cPerView), kept until
// the view's next run; render thread only.
Run g_fxRun[4];
bool g_fxRunValid[4] = {};

#include "far_depth.h"  // [Perception] FarDepthExport: the focus views' depth for Quad Views' Far depth
#include "dxgi_trim.h"  // [Dev] TrimAfterFlySec: one IDXGIDevice3::Trim after a load (f7 vram-engine, item H)

// Shared memory (opened by Tick, used by the render thread and the worker).
HANDLE g_gazeMap = nullptr;
std::atomic<void*> g_gazeView{nullptr};
bool g_gazeOwned = false;  // created by our test writer
uint64_t g_testWriterSeq = 0;                  // the seq our last test write left (render thread)
std::atomic<bool> g_testWriterYielded{false};  // another writer appeared: test writes stopped
HANDLE g_depthMap = nullptr;
std::atomic<void*> g_depthView{nullptr};
HANDLE g_gridMap = nullptr;
std::atomic<void*> g_gridView{nullptr};
std::atomic<bool> g_testGaze{false};
std::atomic<float> g_testGx{0}, g_testGy{0};

// [Perception] CockpitTrueIpd (cockpit_ipd.h, R31 option 3): rides on this
// module's boundary callback, in-pass arm and upload hooks.
void PassName(void* pass, char* out, size_t cap);
bool ForeignTableHooks();
void NoteContextTable(ID3D11DeviceContext* c);  // #61 (below)
ID3D11Resource* PassDepthTexNow();
unsigned HelmetTraceArm(bool repair);
#include "sym_trace.h"  // R94: [Perception] SymbologyTrace (dev, default off): the live HUD trace (ovl_cpu.h reports into it)
#include "cockpit_ipd.h"

// ---------------------------------------------------------------------------
// Worker (summary + publication)
// ---------------------------------------------------------------------------

struct Job {
  Slot meta;  // staging/queries not used
  int kind = 0;  // 0 cone (DepthIn), 1 grid (DepthGrid)
  bool gpu = false;
  std::vector<float> data;
  double latency = 0;
  double gpuUs = -1;
};
std::mutex g_jobMutex;
std::condition_variable g_jobCv;
std::vector<Job> g_jobs;
// R60: jobs queued and jobs finished (processed, or dropped from a full queue): equal once the worker is idle (tests
// wait for that instead of a fixed time after the queue emptied).
std::atomic<uint64_t> g_jobsQueued{0}, g_jobsDone{0};
// A pointer (never destroyed at process exit): a joinable std::thread static destructed by the CRT at ExitProcess
// calls std::terminate, which left DCS.exe lingering at quit (user report). Joined at the stop below.
std::thread* g_worker = nullptr;
std::atomic<bool> g_workerStop{false};
int g_mismatchStreak = 0;  // worker only
// R91 (R90 phase 2, M4): the per-frame readback copies (Poll, PollGrid) reuse their buffers: the render thread takes
// one from this pool (empty: a new one), the worker gives it back after the job. Without it every frame allocated
// and freed one or two vectors (a cone readback ~36 KB, the grid ~16 KB) across the two threads.
std::mutex g_poolMutex;
std::vector<std::vector<float>> g_dataPool;  // under g_poolMutex; at most kDataPoolMax
constexpr size_t kDataPoolMax = 8;
std::atomic<uint64_t> g_poolReuses{0}, g_poolNew{0};
std::vector<float> TakeData() {
  {
    std::lock_guard<std::mutex> lock(g_poolMutex);
    if (!g_dataPool.empty()) {
      std::vector<float> v = std::move(g_dataPool.back());
      g_dataPool.pop_back();
      g_poolReuses++;
      return v;
    }
  }
  g_poolNew++;
  return std::vector<float>();
}
void GiveData(std::vector<float>&& v) {
  if (!v.capacity()) return;
  v.clear();
  std::lock_guard<std::mutex> lock(g_poolMutex);
  if (g_dataPool.size() < kDataPoolMax) g_dataPool.push_back(std::move(v));
}

void Publish(const DepthIn& d) {
  void* v = g_depthView.load();
  if (v) SeqWrite(v, d);
  g_published++;
  if (d.flags & kDepthValid) g_publishedValid++;
}

void WriteDump(const Job& j, const Window& w) {
  std::wstring dir = g_dumpDir;
  if (dir.empty()) return;
  wchar_t name[64];
  swprintf_s(name, L"fixdepth_%llu.pgm", static_cast<unsigned long long>(j.meta.frame));
  FILE* f = nullptr;
  if (_wfopen_s(&f, (dir + name).c_str(), L"wb") || !f) return;
  fprintf(f, "P5\n%d %d\n255\n", w.G, w.G);
  const Proj p = ParseProj(w.P);
  for (int k = 0; k < w.G * w.G; ++k) {
    const float raw = w.samples[k];
    uint8_t px = 0;
    if (raw >= 0 && p.ok) {
      const double fwd = ForwardDist(p, w.vp.maxD != w.vp.minD ? (raw - w.vp.minD) / (w.vp.maxD - w.vp.minD) : raw);
      const double m = std::min(fwd, kHistMaxM);
      px = static_cast<uint8_t>(std::clamp(255.0 * std::log(std::max(m, kHistMinM) / kHistMinM) /
                                               std::log(kHistMaxM / kHistMinM), 1.0, 255.0));
    }
    fputc(px, f);
  }
  fclose(f);
  float lo = 1e30f, hi = -1e30f;
  for (int k = 0; k < w.G * w.G; ++k)
    if (w.samples[k] >= 0) lo = std::min(lo, w.samples[k]), hi = std::max(hi, w.samples[k]);
  const float c = w.samples[w.half * w.G + w.half];
  Log("fixation depth: dump gProj rows %+.4g %+.4g %+.4g %+.4g | %+.4g %+.4g %+.4g %+.4g | %+.4g %+.4g %+.4g %+.4g | "
      "%+.4g %+.4g %+.4g %+.4g; centre texel %d,%d raw %.6g, raw range %.6g..%.6g",
      w.P[0], w.P[1], w.P[2], w.P[3], w.P[4], w.P[5], w.P[6], w.P[7], w.P[8], w.P[9], w.P[10], w.P[11], w.P[12],
      w.P[13], w.P[14], w.P[15], w.cx, w.cy, c, lo, hi);
  Log("fixation depth: window dump %ls%ls (%dx%d, stride %d, log range 0.2 m black .. 20 km white, 0 = outside)",
      dir.c_str(), name, w.G, w.G, w.stride);
}

void ProcessGrid(const Job& j) {
  DepthGrid g{};
  if (j.gpu && j.data.size() >= static_cast<size_t>(kGridWords)) {
    g = BuildGrid(reinterpret_cast<const uint32_t*>(j.data.data()), j.meta.gaze.displayTime, j.meta.view,
                  j.meta.afterWater);
  } else {
    g.displayTime = j.meta.gaze.displayTime;
    g.view = j.meta.view;
    g.w = g.h = kGridN;
  }
  if (void* v = g_gridView.load()) SeqWrite(v, g);
  g_gridPublished++;
  if (g.flags & kDepthValid) g_gridValid++;
  std::lock_guard<std::mutex> lock(g_statMutex);
  if (j.gpuUs >= 0) {
    g_gridUsSum += j.gpuUs;
    g_gridUsMax = std::max(g_gridUsMax, j.gpuUs);
    ++g_gridUsN;
  }
  g_gridCpuUsSum += j.meta.cpuUs;
  ++g_gridCpuN;
}

void ProcessJob(const Job& j) {
  if (j.kind == 1) {
    ProcessGrid(j);
    return;
  }
  DepthIn d{};
  d.displayTime = j.meta.gaze.displayTime;
  d.view = j.meta.view;
  d.coneDeg = static_cast<float>(j.meta.coneDeg);
  d.latencyFrames = static_cast<float>(j.latency);
  if (j.gpu && j.data.size() >= static_cast<size_t>(kHeader) + 2 * static_cast<size_t>(j.meta.G) * j.meta.G) {
    Window w;
    memcpy(w.P, j.data.data(), sizeof(w.P));
    w.cx = static_cast<int>(j.data[16]);
    w.cy = static_cast<int>(j.data[17]);
    w.G = j.meta.G;
    w.half = j.meta.half;
    w.stride = j.meta.stride;
    w.vp = j.meta.vp;
    w.gx = j.meta.gx;
    w.gy = j.meta.gy;
    w.samples = j.data.data() + kHeader;
    w.stencil = j.data.data() + kHeader + static_cast<size_t>(w.G) * w.G;
    const Summary s = Summarize(w, j.meta.coneDeg, j.meta.ringDeg);
    const Proj pr = ParseProj(w.P);
    if (!pr.ok) g_badProj++;
    bool ok = s.valid;
    Match m;
    if (pr.ok) {
      const int fi = j.meta.rank & 7;
      for (int k = 0; k < 4; ++k) g_dcsFov[fi][k] = static_cast<float>(s.dcsFov[k]);
      g_haveDcsFov[fi] = true;
      m = MatchFov(j.meta.gaze, s.dcsFov);
      if (m.best < 0) {
        g_noMatch++;
      } else if (m.decisive && m.best != static_cast<int>(j.meta.view) && j.meta.hmdMode &&
                 LocatedViewHasFov(j.meta.view, s.dcsFov, m.convention) == 1) {
        // #64 round 5: DCS locates the next frame's views (its simulation thread) while the render thread draws
        // this one, so the GazeOut read at the run can be the next frame's; in a fast head turn its focus FOVs move
        // and the run seemed to match the other focus view. The FOV of view `view` that DCS itself located for a
        // recent frame is the run's: no mismatch, no retarget (before, 3 in a row set the HMD offset to -1 for
        // ~4 frames, and the cockpit mask, far depth and the other HMD consumers skipped those frames).
        // REVIEW_R3 #3, the limit: DCS's located views come from the cockpit mask's xrLocateViews ring, which records
        // only while the mask export runs with a reader (frame generation with OFXR). Without it (Depth boost, far depth
        // or cockpit ipd alone) LocatedViewHasFov returns -1 and the rule before applies: a burst of mismatches in a fast
        // head turn can still retarget for a few frames there. Recording the ring for them too would install the mask's
        // xrEndFrame / xrLocateViews hooks without the export: not a small or exact change, so not done.
        // REVIEW_R3 #7: the sample stays valid (`ok` unchanged), although its window was placed with the GazeOut of
        // another frame (N + 1): about one frame of focus motion (~0.004 of tangent, ~0.25 deg), negligible for the
        // fixation depth. Before round 5 a mismatch made the sample invalid.
        g_matchOk++;
        g_mismatchLocated++;
        g_mismatchStreak = 0;
      } else if (m.decisive && m.best != static_cast<int>(j.meta.view)) {
        g_mismatch++;
        ok = false;
        if (!g_verify.load() && ++g_mismatchStreak >= 3) {
          g_mismatchStreak = 0;
          g_retarget++;
          if (j.meta.hmdMode) {
            // HMD view index = GazeOut view index + offset (0 when, as
            // measured, DCS renders the views in GazeOut order).
            const int off = std::clamp(j.meta.rank - m.best, -3, 3);
            g_hmdOffset = off;
            Log("fixation depth: HMD view %d matches GazeOut view %d, not %u; HMD index offset now %d", j.meta.rank,
                m.best, j.meta.view, off);
          } else {
            g_targetK = g_targetK.load() ^ 1;
            Log("fixation depth: the sampled run matches GazeOut view %d, not %u; switching to the other eye's run "
                "(rank %d)",
                m.best, j.meta.view, g_targetK.load());
          }
        }
      } else {
        g_matchOk++;
        g_mismatchStreak = 0;
      }
    }
    if (g_verify.load() && j.meta.rank >= 0 && j.meta.rank < 16) {
      std::lock_guard<std::mutex> lock(g_statMutex);
      RankInfo& r = g_rank[j.meta.rank];
      r.w = j.meta.w;
      r.h = j.meta.h;
      r.best = m.best;
      for (int k = 0; k < 4; ++k) r.fov[k] = s.dcsFov[k];
      r.median = s.medianM;
      r.nearShare = s.nearShare;
      // Camera position along its own right axis (eye separation sign).
      r.camX = static_cast<double>(j.data[20]) * j.data[23] + static_cast<double>(j.data[21]) * j.data[24] +
               static_cast<double>(j.data[22]) * j.data[25];
      ++r.dcsSamples;
    }
    if (g_dumpWanted.exchange(false)) WriteDump(j, w);
    if (s.valid && s.water > 0) g_waterFrames++;
    if (s.valid) {
      d.nearShare = s.nearShare;
      d.farShare = s.farShare;
      d.edgeNearShare = s.edgeNearShare;
      d.edgeFarShare = s.edgeFarShare;
      d.medianM = s.medianM;
      g_lastMedianM.store(s.medianM, std::memory_order_relaxed);
      d.nearestM = s.nearestM;
      d.farMedianM = s.farMedianM;
      memcpy(d.histogram, s.hist, sizeof(d.histogram));
    }
    d.flags = (ok ? kDepthValid : 0) | (pr.ok && pr.reverse ? kDepthReverseZ : 0) |
              (j.meta.wantFocus ? kDepthFocus : 0) | (s.valid && s.water > 0 ? kDepthWater : 0) |
              (j.meta.afterWater ? kDepthWaterPass : 0) | (j.meta.periphery ? kDepthPeriphery : 0);
    std::lock_guard<std::mutex> lock(g_statMutex);
    if (j.gpuUs >= 0) {
      g_gpuUsSum += j.gpuUs;
      g_gpuUsMax = std::max(g_gpuUsMax, j.gpuUs);
      ++g_gpuN;
    }
    g_latSum += j.latency;
    ++g_latN;
    g_lastConv = m.best >= 0 ? m.convention : g_lastConv;
    char note[256];
    snprintf(note, sizeof(note),
             "HMD/run %d, cone %.2f deg: %d samples (water %d), ring %d, %s%s, %s, match view %d err %.4f (2nd %.4f)",
             j.meta.rank, j.meta.coneDeg, s.cone, s.water, s.ring,
             pr.ok ? (pr.reverse ? "reverse-Z" : "forward-Z") : "bad projection",
             pr.ok ? (pr.infinite ? " infinite far" : " finite far") : "",
             j.meta.afterWater ? "after the water passes" : "right after the G-buffer", m.best,
             m.err < 1e8 ? m.err : -1.0, m.second < 1e8 ? m.second : -1.0);
    g_lastNote = note;
  } else {
    d.flags = (j.meta.wantFocus ? kDepthFocus : 0) | (j.meta.periphery ? kDepthPeriphery : 0);
  }
  Publish(d);
  std::lock_guard<std::mutex> lock(g_statMutex);
  g_last = d;
}

void ProcessJobSeh(const Job& j) {
  __try {
    ProcessJob(j);
  } __except (FaultNote(GetExceptionInformation(), kFaultJob)) {
    g_fault = true;
  }
}

void WorkerLoop() {
  for (;;) {
    Job j;
    {
      std::unique_lock<std::mutex> lock(g_jobMutex);
      g_jobCv.wait(lock, [] { return g_workerStop.load() || !g_jobs.empty(); });
      if (g_jobs.empty()) return;  // stop requested and drained
      j = std::move(g_jobs.front());
      g_jobs.erase(g_jobs.begin());
    }
    if (!g_fault.load()) ProcessJobSeh(j);
    GiveData(std::move(j.data));  // R91 (M4)
    g_jobsDone.fetch_add(1, std::memory_order_release);
  }
}

void PushJob(Job&& j) {
  {
    std::lock_guard<std::mutex> lock(g_jobMutex);
    if (g_jobs.size() >= 8) {  // the worker is stuck: keep the newest
      g_jobs.erase(g_jobs.begin());
      g_jobsDone.fetch_add(1, std::memory_order_release);
    }
    g_jobsQueued.fetch_add(1, std::memory_order_release);
    g_jobs.push_back(std::move(j));
  }
  g_jobCv.notify_one();
}

// ---------------------------------------------------------------------------
// Render thread
// ---------------------------------------------------------------------------

namespace cmask {  // R65 cockpit_mask.h (included after RunCs)
void DropPending();
}
namespace tvexp {  // 0.7 three views (after FxKeepRun)
void ReleaseAll();
}
// 0.7 three views, the fill inside the engine (TvOnBind, after tvexp): armed for the periphery views'
// TransparentCockpitPass; the OM entries call it after DCS's first render-target bind in that pass.
bool g_tvArm = false, g_tvOwnArm = false;
int g_tvView = -1;
void TvOnBind(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d);
void TvReleaseFill();
void ReleaseOverlayMaskCs();  // far depth 5f (defined after FarPostOverlay's helpers)
void ReleaseRun(Run& r) {
  if (r.dsv) r.dsv->Release();
  if (r.cb) r.cb->Release();
  r = Run{};
}

void ReleaseD3D() {
  State& s = g_s;
  for (int i = 0; i < 4; ++i) {  // R51
    if (g_fxRunValid[i]) ReleaseRun(g_fxRun[i]);
    g_fxRunValid[i] = false;
    cpass::g_fxView[i] = cpass::FxViewIn{};
  }
  // Far depth: the layer's references first (every generation pushed), then
  // our copies (before the device reference goes).
  fdexport::ReleaseAll();
  ReleaseOverlayMaskCs();  // 5f
  tvexp::ReleaseAll();  // 0.7 three views: the layer's references to our periphery copies, then the copies
  TvReleaseFill();
  cmask::DropPending();  // R65: DCS's targets held for the mask (its own objects: cmask::Uninstall / EnsureBase)
  ReleaseRun(s.farPending);
  ReleaseRun(s.run);
  ReleaseRun(s.pending);
  ReleaseRun(s.gridPending);
  for (Slot& sl : s.gridRing) {
    if (sl.staging) sl.staging->Release();
    if (sl.ts0) sl.ts0->Release();
    if (sl.ts1) sl.ts1->Release();
    if (sl.dj) sl.dj->Release();
    sl = Slot{};
  }
  for (auto*& c : s.gridCs) {
    if (c) c->Release();
    c = nullptr;
  }
  if (s.gridUav) s.gridUav->Release();
  if (s.gridOut) s.gridOut->Release();
  if (s.gridParams) s.gridParams->Release();
  for (Slot& sl : s.ring) {
    if (sl.staging) sl.staging->Release();
    if (sl.ts0) sl.ts0->Release();
    if (sl.ts1) sl.ts1->Release();
    if (sl.dj) sl.dj->Release();
    sl = Slot{};
  }
  s.head = s.count = 0;
  for (SrvEntry& e : s.srv) {
    if (e.srv) e.srv->Release();
    if (e.stencil) e.stencil->Release();
    e = SrvEntry{};
  }
  for (auto*& c : s.cs) {
    if (c) c->Release();
    c = nullptr;
  }
  if (s.uav) s.uav->Release();
  if (s.out) s.out->Release();
  if (s.params) s.params->Release();
  if (s.ctx1) s.ctx1->Release();
  if (s.ctx) s.ctx->Release();
  if (s.dev) s.dev->Release();
  s = State{};
}

bool EnsureDevice(ID3D11Device* dev) {
  State& s = g_s;
  if (s.dev == dev) return s.out != nullptr;
  if (s.dev) {
    Log("fixation depth: device changed, resources recreated");
    ReleaseD3D();
  }
  if (!g_blobsReady.load()) return false;
  dev->AddRef();
  s.dev = dev;
  dev->GetImmediateContext(&s.ctx);
  s.ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&s.ctx1));
  NoteContextTable(s.ctx);  // #61: a wrapper's table is foreign (ForeignTableHooks)
  for (int v = 0; v < 4; ++v)
    if (FAILED(dev->CreateComputeShader(g_blob[v].data(), g_blob[v].size(), nullptr, &s.cs[v]))) return false;
  D3D11_BUFFER_DESC pd{};
  pd.ByteWidth = 256;  // 16 constants: a whole *SetConstantBuffers1 range
  pd.Usage = D3D11_USAGE_DYNAMIC;
  pd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  pd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  if (FAILED(dev->CreateBuffer(&pd, nullptr, &s.params))) return false;
  const UINT bytes = (kHeader + 2 * kMaxG * kMaxG) * 4;  // depth, then stencil
  D3D11_BUFFER_DESC od{};
  od.ByteWidth = bytes;
  od.Usage = D3D11_USAGE_DEFAULT;
  od.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  if (FAILED(dev->CreateBuffer(&od, nullptr, &s.out))) return false;
  D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
  ud.Format = DXGI_FORMAT_R32_FLOAT;
  ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
  ud.Buffer.NumElements = kHeader + 2 * kMaxG * kMaxG;
  if (FAILED(dev->CreateUnorderedAccessView(s.out, &ud, &s.uav))) return false;
  for (Slot& sl : s.ring) {
    D3D11_BUFFER_DESC sd{};
    sd.ByteWidth = bytes;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(dev->CreateBuffer(&sd, nullptr, &sl.staging))) return false;
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP, 0};
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    dev->CreateQuery(&q, &sl.ts0);
    dev->CreateQuery(&q, &sl.ts1);
    dev->CreateQuery(&qd, &sl.dj);
  }
  for (int v = 0; v < 4; ++v)
    if (FAILED(dev->CreateComputeShader(g_gridBlob[v].data(), g_gridBlob[v].size(), nullptr, &s.gridCs[v])))
      return false;
  if (FAILED(dev->CreateBuffer(&pd, nullptr, &s.gridParams))) return false;
  D3D11_BUFFER_DESC gd{};
  gd.ByteWidth = kGridWords * 4;
  gd.Usage = D3D11_USAGE_DEFAULT;
  gd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  gd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
  if (FAILED(dev->CreateBuffer(&gd, nullptr, &s.gridOut))) return false;
  D3D11_UNORDERED_ACCESS_VIEW_DESC gu{};
  gu.Format = DXGI_FORMAT_R32_TYPELESS;
  gu.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
  gu.Buffer.NumElements = kGridWords;
  gu.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
  if (FAILED(dev->CreateUnorderedAccessView(s.gridOut, &gu, &s.gridUav))) return false;
  for (Slot& sl : s.gridRing) {
    D3D11_BUFFER_DESC sd{};
    sd.ByteWidth = kGridWords * 4;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(dev->CreateBuffer(&sd, nullptr, &sl.staging))) return false;
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP, 0};
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    dev->CreateQuery(&q, &sl.ts0);
    dev->CreateQuery(&q, &sl.ts1);
    dev->CreateQuery(&qd, &sl.dj);
  }
  return true;
}

const SrvEntry* FindSrv(const Run& r) {
  State& s = g_s;
  SrvEntry* freeE = nullptr;
  SrvEntry* oldest = &s.srv[0];
  for (SrvEntry& e : s.srv) {
    if (e.srv && e.tex == r.tex && e.slice == r.slice && e.variant == r.variant) {
      e.lastFrame = s.frame;
      return &e;
    }
    if (!e.srv && !freeE) freeE = &e;
    if (e.lastFrame < oldest->lastFrame) oldest = &e;
  }
  const DXGI_FORMAT f = SrvFormat(r.texFmt);
  if (f == DXGI_FORMAT_UNKNOWN) return nullptr;
  D3D11_SHADER_RESOURCE_VIEW_DESC d{};
  d.Format = f;
  switch (r.variant) {
    case 0:
      d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
      d.Texture2D.MipLevels = 1;
      break;
    case 1:
      d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
      d.Texture2DArray.MipLevels = 1;
      d.Texture2DArray.FirstArraySlice = r.slice;
      d.Texture2DArray.ArraySize = 1;
      break;
    case 2:
      d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
      break;
    default:
      d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY;
      d.Texture2DMSArray.FirstArraySlice = r.slice;
      d.Texture2DMSArray.ArraySize = 1;
      break;
  }
  ID3D11ShaderResourceView* srv = nullptr;
  if (FAILED(s.dev->CreateShaderResourceView(r.tex, &d, &srv)) || !srv) return nullptr;
  ID3D11ShaderResourceView* st = nullptr;
  d.Format = StencilSrvFormat(r.texFmt);
  if (d.Format != DXGI_FORMAT_UNKNOWN && FAILED(s.dev->CreateShaderResourceView(r.tex, &d, &st))) st = nullptr;
  SrvEntry* e = freeE ? freeE : oldest;
  if (e->srv) e->srv->Release();
  if (e->stencil) e->stencil->Release();
  *e = SrvEntry{r.tex, r.slice, r.variant, srv, st, s.frame};
  return e;
}

// Drops SRVs (and so DCS's old textures) unused for a while.
void EvictSrvs() {
  State& s = g_s;
  for (SrvEntry& e : s.srv)
    if (e.srv && s.frame - e.lastFrame > 120) {
      e.srv->Release();
      if (e.stencil) e.stencil->Release();
      e = SrvEntry{};
    }
}

// The G-buffer's frame buffer is bound only inside the pass. Measured
// 2026-10-11 (F-4E, DLSS, pass trace): between passes DCS keeps a default
// 816x804 frame buffer bound whose depth is never written (all zero after
// the G-buffer); each view has its own depth target, bound by DepthPass and
// the GBufferPasses (pushFrameBuffer) and replaced by the default one at
// each pass end (popFrameBuffer); the first GBufferPass of a view binds the
// default one first. So while a GBufferPass runs, DCS's immediate context's
// OMSetRenderTargets* entries are redirected (periph_lod.h's ArmDraw
// pattern: the table lives in the context object and d3d11 may rewrite it,
// then the pass is missed and counted) and the DSVs DCS binds are listed;
// the G-buffer's DSV is the last one that differs from the DSV bound before
// the pass (DCS's default frame buffer); see PickPassDsv.
using OmFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*,
                                      ID3D11DepthStencilView*);
using OmUavFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*,
                                         ID3D11DepthStencilView*, UINT, UINT, ID3D11UnorderedAccessView* const*,
                                         const UINT*);
using VpFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, const D3D11_VIEWPORT*);
bool g_lastArmOk = false;  // our entries were still in the table at the pass end
OmFn g_omOrig = nullptr;
OmUavFn g_omUavOrig = nullptr;
VpFn g_vpOrig = nullptr;
// Our own binds past our hooks (never recorded as DCS's): through these.
void STDMETHODCALLTYPE OmPast(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d);
void STDMETHODCALLTYPE VpPast(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v);
int g_omSlot = -1, g_omUavSlot = -1, g_vpSlot = -1;
// Far depth export: DCS's cPerView uploads inside the pass (far_depth.h 3).
using UsFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT,
                                      UINT);
using Us1Fn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext1*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*,
                                       UINT, UINT, UINT);
UsFn g_usOrig = nullptr;
Us1Fn g_us1Orig = nullptr;
bool g_ckRawUpload = false;  // cockpit ipd's helmet switch uploads (render thread): forwarded past every hook
int g_usSlot = -1, g_us1Slot = -1;
bool g_usArmed = false;    // the upload entries are ours in this arm
bool g_lastUsOk = false;   // ... and were still ours at the pass end (diagnostic)
void** g_armTable = nullptr;
// Cockpit ipd's forward-pass arm (ArmUsOnly, below): g_usOnlyArm when it owns
// the arm (upload entries, OM / viewport for the re-arm only); g_fwdNested
// when it runs inside another feature's in-pass arm (far depth HDR / overlay /
// trace, the verify trace) and shares its upload entries (g_fwdAddedUs: it
// added them to an arm that had none; they go again at the forward pass end).
bool g_usOnlyArm = false;
bool g_usOnlyOm = false;  // the forward-pass arm also holds the OM / viewport entries
bool g_fwdNested = false, g_fwdAddedUs = false;
bool g_ovlAddedDraws = false;  // the draw entries were added to another feature's arm for a nested overlay pass
// R32 r3: the arm held is cockpit ipd's (its own forward / overlay arm, its share of another feature's arm, its
// lighting arm). Only such an arm takes R32's Unmap toggle point and the "normal, not ours" repair: with
// CockpitTrueIpd=0 far depth's arms behave exactly as before R32 (Flush / Map / GetData, toggles repaired only
// when the table shows them).
bool g_ckLightArm = false;
inline bool CkArm() { return g_usOnlyArm || g_fwdNested || g_ckLightArm; }
// #61: a hook cycle on DCS's context. Two modules each re-arming over the other's entry (taking it as d3d11's) forward
// to each other until the stack runs out (R47's crash: DCS gone without a usable report). Every upload and draw hook
// of this module counts its nesting on the thread; a legitimate nesting is at most a few levels (an own upload inside
// an upload hook, a three-views fill draw inside a mask replay's OM bind), a cycle grows without bound. At
// kCycleDepth the call is not forwarded (the cycle never reaches d3d11 anyway), the module latches its fault and its
// arms take no further hooks. Below that depth nothing changes: exact in normal operation.
constexpr int kCycleDepth = 16;
thread_local int t_hookDepth = 0;
std::atomic<uint64_t> g_cycleBreaks{0};
std::atomic<bool> g_cycleLatched{false};  // a cycle was broken: no further upload / draw hooks this session
void CycleLatch() {
  g_cycleBreaks.fetch_add(1, std::memory_order_relaxed);
  g_cycleLatched.store(true, std::memory_order_relaxed);
  g_fault.store(true, std::memory_order_relaxed);
}
struct CycleGuard {
  bool broken;
  CycleGuard() : broken(++t_hookDepth > kCycleDepth) {
    if (broken) CycleLatch();
  }
  ~CycleGuard() { --t_hookDepth; }
  CycleGuard(const CycleGuard&) = delete;
  CycleGuard& operator=(const CycleGuard&) = delete;
};
// #62: every slot these arms put over another program's entry (d3ds::Under). Before, a cycle on OM / viewport / Map / Flush / GetData / Unmap ran the
// stack out, and one on an upload or a draw, broken above, went on for as long as the other program's hook held ours: none of DCS's
// uploads or draws reached d3d11 any more.
enum UnderSlot { kUnOm = 0, kUnOmUav, kUnVp, kUnUs, kUnUs1, kUnTp, kUnDraw = kUnTp + 4, kUnCount = kUnDraw + fdexport::kDkCount };
d3ds::Under g_under[kUnCount];
thread_local uint8_t t_below[kUnCount] = {};
std::atomic<uint64_t> g_cameBack{0};  // calls that came back and went to d3d11's entry
void* CameBack(ID3D11DeviceContext* c, int k, int slot) {
  if (c != g_s.ctx || slot < 0) return nullptr;
  void* const own = g_under[k].CameBack(c, slot, t_below[k]);
  if (own) g_cameBack.fetch_add(1, std::memory_order_relaxed);
  return own;
}
// At the top of a hook: a call that came back goes to d3d11's entry, and as long as nobody knows that one back to ORIG as it is, without the hook's
// own work (done already for this call); where it is nowhere to be had the call ends here (as #61), with RET.
#define FD_CAME_BACK(K, SLOT, FN, ORIG, C, RET, ...)                                                                \
  if (g_under[K].foreign && t_below[K]) {                                                                          \
    if (void* const own = CameBack(C, K, SLOT)) return reinterpret_cast<FN>(own)(__VA_ARGS__);                      \
    if (t_below[K] >= d3ds::Under::kDeep) {                                                                        \
      CycleLatch();                                                                                                \
      return RET;                                                                                                  \
    }                                                                                                              \
    const d3ds::Below below(g_under[K], t_below[K]);                                                               \
    return reinterpret_cast<FN>(ORIG)(__VA_ARGS__);                                                                \
  }
void STDMETHODCALLTYPE UsHook(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, const D3D11_BOX* box,
                              const void* src, UINT rp, UINT dp);
void STDMETHODCALLTYPE Us1Hook(ID3D11DeviceContext1* c, ID3D11Resource* r, UINT sub, const D3D11_BOX* box,
                               const void* src, UINT rp, UINT dp, UINT flags);
// d3d11 switches the update/copy entries of the immediate context's table to
// another variant: Flush and ExecuteCommandList toggle the draw/copy/clear
// slots, and the first copy after a Flush rewrites its own slot from inside
// d3d11 (split_filter.h, gpu_pass_timing.h, offline on this PC). That drops
// our upload hooks for the rest of the pass: "arm missed" (live 2026-10-13,
// about 2.7 % of the focus views). Like gpu_pass_timing.h, the current entry
// is taken as the original and the hook put back, after each forwarded
// upload and at each OM / viewport call of the pass (render thread).
// Table writes of the in-pass arms (hundreds per frame since the overlay passes arm their draw and toggle-point
// entries): d3ds::WriteTablePointer asks VirtualQuery for every write (a system call each, ~1 ms per frame
// live 2026-10-13); the context table lives in the context object's writable memory, so the region found
// writable is remembered and written directly. Only a MEM_PRIVATE region (the context's heap; REVIEW_R7 #3, as
// d3ds::WriteTablePointer): an image page (a proxy's vtable made writable for a moment) goes through
// d3ds::WriteTablePointer every time, which has the fault handling this direct write lacks.
uintptr_t g_rwBase = 0, g_rwEnd = 0;
void FdWriteSlot(void** slot, void* value) {
  const uintptr_t a = reinterpret_cast<uintptr_t>(slot);
  if (a >= g_rwBase && a + sizeof(void*) <= g_rwEnd) {
    // [D3D] HookLean kHlLocks: the render thread's writes as plain stores. Only it calls through the table; what an uninstall waits for is the hook's
    // own in-flight count, whose exit comes after the store. Another thread (the uninstall itself) keeps the exchange.
    if (HookLean(kHlLocks) && GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed)) WritePointerRelease(slot, value);
    else InterlockedExchangePointer(slot, value);
    return;
  }
  MEMORY_BASIC_INFORMATION mbi{};
  if (VirtualQuery(slot, &mbi, sizeof(mbi)) && mbi.Type == MEM_PRIVATE &&
      (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) && !(mbi.Protect & PAGE_GUARD)) {
    g_rwBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    g_rwEnd = g_rwBase + mbi.RegionSize;
    InterlockedExchangePointer(slot, value);
    return;
  }
  d3ds::WriteTablePointer(slot, value);  // not plainly writable: the protect / write / restore path
}
// Uninstall (config thread) stops every hook body and re-arm before it disarms: g_fault's stop bit set, then
// g_hookBusy drained, so no render-thread re-arm can write a hook back into the table after the disarm restored
// d3d11's entry, and a call that read our entry from the table but comes in late only forwards.
// g_hookBusy: busy_lanes.h (two locked adds per call, or with [D3D] PayloadLean this thread's lane). The stop bit is the
// stop flag of its ordering argument: written (seq_cst) before the first Count() of the drain, read by every hook
// after it counted itself in (HookMine, the draw bodies).
qvbusy::InFlight g_hookBusy;
struct HookBusy {
  qvbusy::Scope in;
  HookBusy() : in(g_hookBusy, PayloadLean(kPlBusy)) {}
};
// After HookBusy: the call is on DCS's context and no uninstall has begun. Read once per call: a hook that began its
// work before the stop also ends it (the uninstall waits for it, or keeps everything).
inline bool HookMine(const void* c) { return !g_fault.Stopped() && c == static_cast<void*>(g_s.ctx); }
// The uninstall's wait: hooks entered from here on only forward and nothing re-arms, then up to `ms` milliseconds for
// the hooks running now. True: none is inside.
bool StopRearmsAndWait(int ms) {
  g_fault.SetStop(true);
  for (int i = 0; i < ms; ++i) {
    if (g_hookBusy.Count() == 0) return true;
    Sleep(1);
  }
  return g_hookBusy.Count() == 0;
}
// d3d11's own entries of the upload slots in the table's normal state (after
// any call through them), learned after each upload of ours; a slot holding
// something else (neither our hook nor these) is in the after-Flush state.
void* g_usNormal = nullptr;
void* g_us1Normal = nullptr;
bool g_rearmAfterUpload = false;  // UsRearm runs right after our own forwarded upload (a switch there is benign)
// Diagnostics: the last of our hooks DCS's render thread went through (0 none, 1 upload, 2 upload1, 3 draw, 4 OM,
// 5 viewport, 10 + k toggle point k), and per kind how often a toggle was found right after the next one.
int g_lastCall = 0;
std::atomic<uint64_t> g_togglePrev[32] = {};
void UsRearm() {
  void** vt = g_armTable;
  if (g_fault.Stopped()) return;
  if (!g_usArmed || !vt || !g_s.ctx || *reinterpret_cast<void***>(g_s.ctx) != vt) return;
  void* cur = vt[g_usSlot];
  // Found switched at a re-arm point that is not our own upload (OM / viewport / draw / toggle point) inside an
  // overlay pass: uploads since the switch may have gone past the hook (counted per view).
  // (Right after a draw of ours the repair comes before any upload: not counted.)
  if (cur != reinterpret_cast<void*>(&UsHook) && !g_rearmAfterUpload && g_lastCall != 3 && ckipd::t_cls == ckipd::kClsOvl)
    ckipd::NoteOvlMidLoss();
  if (cur != reinterpret_cast<void*>(&UsHook)) {
    g_under[kUnUs].Take(cur);
    g_usOrig = reinterpret_cast<UsFn>(cur);
    FdWriteSlot(&vt[g_usSlot], reinterpret_cast<void*>(&UsHook));
    fdexport::g_usRearms++;
  }
  cur = vt[g_us1Slot];
  if (cur != reinterpret_cast<void*>(&Us1Hook)) {
    g_under[kUnUs1].Take(cur);
    g_us1Orig = reinterpret_cast<Us1Fn>(cur);
    FdWriteSlot(&vt[g_us1Slot], reinterpret_cast<void*>(&Us1Hook));
    fdexport::g_usRearms++;
  }
}
// After each forwarded upload of the pass both the upload and the draw
// entries are put back (InPassRearm, below): the binder's cPerView upload is
// the last call before an effect's draw, so a draw-slot toggle before it (a
// Flush / ExecuteCommandList, or one inside that very upload) no longer lets
// the draw past the draw hooks (cockpit ipd's lighting split, live
// 2026-10-13: ~0.3 % of the patched views lit from the boosted eye).
void InPassRearm();
// Cockpit ipd's upload path: DCS's immediate context on the render thread
// only (its per-pass state is the render thread's); another thread's upload
// on the same context is forwarded untouched (counted).
inline const void* CkUpload(ID3D11Resource* r, UINT sub, const D3D11_BOX* box, const void* src, bool us1) {
  if (!ckipd::g_on.load(std::memory_order_relaxed)) return src;
  // R128: a dormant frame's upload on the render thread outside any class of ours with no restore entry open:
  // OnUploadSeh would forward DCS's pointer (OnUploadImpl) and find nothing to merge (NoteForwarded). Not timed:
  // nothing of ours runs for it.
  const bool render = GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed);
  if (render && ckipd::Dormant() && ckipd::t_cls == ckipd::kClsNone && ckipd::g_restN == 0) return src;
  ckipd::CostScope cost(ckipd::kCostUpload);
  if (!render) {
    ckipd::g_st.usOtherThread++;
    return src;
  }
  return ckipd::OnUploadSeh(r, sub, box, src, us1);
}
void STDMETHODCALLTYPE UsHook(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, const D3D11_BOX* box,
                              const void* src, UINT rp, UINT dp) {
  FD_CAME_BACK(kUnUs, g_usSlot, UsFn, g_usOrig, c, , c, r, sub, box, src, rp, dp)
  CycleGuard cyc;
  if (cyc.broken) return;  // #61: a hook cycle, not forwarded
  HookBusy busy;
  const bool ours = HookMine(c) && !g_ckRawUpload;
  if (ours) fdexport::NoteUpload(r, sub, box, src);  // DCS's original bytes, as before
  if (ours)
    if (auto o = ptiming::g_uploadObserver.load(std::memory_order_relaxed)) o(c, r, sub, box, src);  // R139
  // Cockpit ipd: a patched private copy for a cockpit pass's cPerView; else DCS's pointer.
  const void* fwd = ours ? CkUpload(r, sub, box, src, false) : src;
  {
    const d3ds::Below below(g_under[kUnUs], t_below[kUnUs]);
    g_usOrig(c, r, sub, box, fwd, rp, dp);
  }
  if (ours) {
    g_rearmAfterUpload = true;
    InPassRearm();
    g_rearmAfterUpload = false;
    g_lastCall = 1;
    g_usNormal = reinterpret_cast<void*>(g_usOrig);  // a call went through it: the table is in its normal state
    g_us1Normal = reinterpret_cast<void*>(g_us1Orig);
  }
}
void STDMETHODCALLTYPE Us1Hook(ID3D11DeviceContext1* c, ID3D11Resource* r, UINT sub, const D3D11_BOX* box,
                               const void* src, UINT rp, UINT dp, UINT flags) {
  FD_CAME_BACK(kUnUs1, g_us1Slot, Us1Fn, g_us1Orig, c, , c, r, sub, box, src, rp, dp, flags)
  CycleGuard cyc;
  if (cyc.broken) return;  // #61
  HookBusy busy;
  // NO_OVERWRITE / DISCARD keep the bytes' meaning: the source is the new content of the box.
  const bool ours = HookMine(static_cast<ID3D11DeviceContext*>(c)) && !g_ckRawUpload;
  if (ours) fdexport::NoteUpload(r, sub, box, src);
  if (ours)  // R139 (VRS probe)
    if (auto o = ptiming::g_uploadObserver.load(std::memory_order_relaxed)) o(static_cast<ID3D11DeviceContext*>(c), r, sub, box, src);
  const void* fwd = ours ? CkUpload(r, sub, box, src, true) : src;
  {
    const d3ds::Below below(g_under[kUnUs1], t_below[kUnUs1]);
    g_us1Orig(c, r, sub, box, fwd, rp, dp, flags);
  }
  if (ours) {
    g_rearmAfterUpload = true;
    InPassRearm();
    g_rearmAfterUpload = false;
    g_usNormal = reinterpret_cast<void*>(g_usOrig);
    g_us1Normal = reinterpret_cast<void*>(g_us1Orig);
  }
}
// Cockpit ipd's helmet camera switch (cockpit_ipd.h): an upload into the pass's own cPerView buffer that neither
// the restore entries, far depth's matrices nor the patch may take for DCS's (whichever entry is in the table).
void ckipd::RawUpload(ID3D11Resource* r, const D3D11_BOX* box, const void* src, bool us1) {
  State& s = g_s;
  if (!s.ctx) return;
  g_ckRawUpload = true;
  if (us1 && s.ctx1)
    s.ctx1->UpdateSubresource1(r, 0, box, src, 0, 0, 0);
  else
    s.ctx->UpdateSubresource(r, 0, box, src, 0, 0);
  g_ckRawUpload = false;
}
// Other modules that re-arm their own hooks in the same context table and
// take whatever entry they find as d3d11's: gpu_pass_timing.h (copy / update /
// clear / dispatch slots, incl. UpdateSubresource) and the D3D
// meter (d3dstate.h: draws, OM). Two such re-arms on one slot adopt each
// other's hook as the original: an endless call cycle (stack overflow). While
// one of them holds the table, the upload and draw hooks stay out.
// A hook cycle broken by CycleGuard (#61) also keeps the upload and draw hooks out for the rest of the session.
bool ForeignTableHooks() {
  return gpt::g_opsHooked.load(std::memory_order_relaxed) || d3ds::g_vtblCount.load(std::memory_order_relaxed) > 0 ||
         g_cycleLatched.load(std::memory_order_relaxed);
}
// #61 (GitHub NIGos/dcs-control#61): DCS's context behind a D3D wrapper (ReShade, any proxy: d3d_proxy.h). Only the
// DLSS masks' draw arm stays out of the wrapper's table ([D3D] ProxyGuard=1; MaskHooksRefused): they were never tested
// there and are the suspect of #61. The other in-pass features (cockpit ipd, the colour pass's tone-map draw, far
// depth's uploads) keep hooking the wrapper's table as before (VR users run them under ReShade, e.g. #50).
// g_ctxWrapped: fixation depth's context (EnsureDevice) classified as a wrapper.
std::atomic<bool> g_ctxWrapped{false};
inline bool WrappedTableForMasks() {
  return g_ctxWrapped.load(std::memory_order_relaxed) && d3dproxy::GuardOn();
}
// EnsureDevice: DCS's immediate context (the one every arm patches). Logged once per session (d3d_proxy.h Report).
void NoteContextTable(ID3D11DeviceContext* c) {
  const d3dproxy::Verdict v = d3dproxy::Classify(c);
  g_ctxWrapped = v.kind == d3dproxy::kProxy;
  d3dproxy::Report(v, c, "context", "fixation depth",
                   d3dproxy::GuardOn() ? "the DLSS masks are not drawn in it ([D3D] ProxyGuard=1); the other "
                                         "fixation depth hooks follow the wrapper's table"
                                       : "fixation depth hooks the wrapper's table ([D3D] ProxyGuard=0)");
}

// Far depth 5b: the draw entries, redirected while a focus view's
// OverlayLDRPass is watched for its scene composite (or the overlay trace
// window is open); re-armed like the upload entries. Each hook forwards
// exactly DCS's call; the copy (when due) follows the forwarded draw.
using DrawFnT = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
using DrawIdxFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
using DrawInstFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
using DrawIdxInstFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
using DrawAutoFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
using DrawIndFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, UINT);
void* volatile g_dOrig[fdexport::kDkCount] = {};
// Update-robust F3: the colour pass's identity draws call DCS's Draw past our hook (never through it).
void STDMETHODCALLTYPE DrawPast(ID3D11DeviceContext* c, UINT n, UINT sv) {
  const d3ds::Below below(g_under[kUnDraw + fdexport::kDkDraw], t_below[kUnDraw + fdexport::kDkDraw]);
  reinterpret_cast<DrawFnT>(g_dOrig[fdexport::kDkDraw])(c, n, sv);
}
static const bool g_cpDrawOrigWired =
    (cpass::g_drawOrig = []() { return g_dOrig[fdexport::kDkDraw] ? reinterpret_cast<cpass::DrawFn>(&DrawPast) : nullptr; }, true);
int g_dSlot[fdexport::kDkCount] = {-1, -1, -1, -1, -1, -1, -1};
bool g_drawArmed = false;  // the draw entries are ours in this arm
void* DrawHookOf(int k);
int DrawPreSeh(int kind, UINT count, UINT inst);  // below; 1: copy after the draw
void DrawPostSeh(int act);
void DrawRearm() {
  void** vt = g_armTable;
  if (g_fault.Stopped()) return;
  if (!g_drawArmed || !vt || !g_s.ctx || *reinterpret_cast<void***>(g_s.ctx) != vt) return;
  for (int k = 0; k < fdexport::kDkCount; ++k) {
    void* cur = vt[g_dSlot[k]];
    if (cur == DrawHookOf(k)) continue;
    g_under[kUnDraw + k].Take(cur);
    g_dOrig[k] = cur;
    FdWriteSlot(&vt[g_dSlot[k]], DrawHookOf(k));
    fdexport::g_drawRearms++;
  }
}
void OvlDrawSeh(ID3D11DeviceContext* c);  // below (cockpit ipd: an overlay pass's draw, probe)
extern bool g_mkReplay;  // [DLSS] EdgeRepairLightMask (below)
// RtLeanOff 8192 (E2, MASK_REPLAY.md): the blend state, factor and sample mask MaskDraw read for the draw in flight,
// with its reference, when that draw is to be replayed; MaskReplayBegin takes them instead of reading them again.
// Lives from MaskDraw to the end of the draw hook (FD_DRAW_BODY drops what Begin did not take).
struct MaskCarry {
  ID3D11BlendState* bs = nullptr;
  float bf[4] = {};
  UINT bm = 0;
};
MaskCarry g_mkCarry;
inline void MaskCarryDrop() {
  if (g_mkCarry.bs) g_mkCarry.bs->Release();
  g_mkCarry = MaskCarry{};
}
extern bool g_mkDepthNext;
extern bool g_mkArmOwn;
bool MaskReplayBeginSeh();
void MaskReplayEndSeh();
bool MaskReplayFxDepthSwitchSeh();
int64_t MaskCostStart();                  // [DLSS] Instrument: the replay's CPU time (0: not timed)
void MaskCostAdd(int64_t t0, bool replay);
// An alpha effect's depth replay (g_mkDepthNext) goes into the mask the first replay bound (same RTV, DCS's DSV, no
// UAV): only its blend and pixel shader change, then one MaskReplayEnd puts DCS's state back for both (R1; no draw of
// DCS's in between, so the restore in the middle left nothing). [DLSS] ReplayLegacy=1: the old restore + save between.
#define FD_DRAW_BODY(KIND, FN, COUNT, INST, ...)                      \
  FD_CAME_BACK(kUnDraw + KIND, g_dSlot[KIND], FN, g_dOrig[KIND], c, , __VA_ARGS__) \
  const auto forward = [&] {                                           \
    const d3ds::Below below(g_under[kUnDraw + KIND], t_below[kUnDraw + KIND]); \
    reinterpret_cast<FN>(g_dOrig[KIND])(__VA_ARGS__);                  \
  };                                                                   \
  CycleGuard cyc;                                                      \
  if (cyc.broken) return; /* #61: a hook cycle, not forwarded */      \
  HookBusy busy;                                                       \
  ckipd::CostScopeIf cost(ckipd::kCostDraw, ckipd::g_on.load(std::memory_order_relaxed)); \
  const uint8_t off = g_fault.Bits(); /* one load: the stop and the fault */ \
  const bool mine = !(off & FaultWord::kStop) && c == g_s.ctx;         \
  const bool ours = mine && !off;                                      \
  if (mine) ckipd::LightDrawSeen();                                    \
  if (mine && ckipd::t_cls == ckipd::kClsOvl) OvlDrawSeh(c);           \
  const int act = ours ? DrawPreSeh(KIND, COUNT, INST) : 0;            \
  forward();                                                           \
  if (ours && g_mkReplay) {                                            \
    const int64_t lmT0 = MaskCostStart();                             \
    if (MaskReplayBeginSeh()) {                                       \
      forward();                                                       \
      if (!::dmask::g_replayLegacy.load(std::memory_order_relaxed)) { \
        if (g_mkDepthNext && MaskReplayFxDepthSwitchSeh()) forward();  \
        MaskReplayEndSeh();                                           \
      } else {                                                         \
        MaskReplayEndSeh();                                           \
        if (g_mkDepthNext && MaskReplayBeginSeh()) {                  \
          forward();                                                   \
          MaskReplayEndSeh();                                         \
        }                                                              \
      }                                                                \
    }                                                                  \
    MaskCostAdd(lmT0, true);                                          \
  }                                                                    \
  g_mkReplay = false;                                                  \
  g_mkDepthNext = false;                                               \
  if (mine && g_mkCarry.bs) MaskCarryDrop(); /* E2, DCS's ctx */       \
  if (ours) DrawPostSeh(act);
bool SplitDrawSeh(ID3D11DeviceContext* c, UINT n, UINT sv);  // below (cockpit ipd phase 2)
void STDMETHODCALLTYPE DhDraw(ID3D11DeviceContext* c, UINT n, UINT sv) {
  if (ckipd::t_cls == ckipd::kClsLight && c == g_s.ctx) {
    FD_CAME_BACK(kUnDraw + fdexport::kDkDraw, g_dSlot[fdexport::kDkDraw], DrawFnT, g_dOrig[fdexport::kDkDraw], c, , c, n, sv)
    CycleGuard cyc;
    if (cyc.broken) return;  // #61
    HookBusy busy;
    if (g_fault.Stopped()) return DrawPast(c, n, sv);
    ckipd::LightDrawSeen();
    if (SplitDrawSeh(c, n, sv)) {
      DrawRearm();
      return;
    }
    // Forwarded once as DCS's (seen above: not counted again by the body).
    const bool ours = !g_fault.load(std::memory_order_relaxed);
    const int act = ours ? DrawPreSeh(fdexport::kDkDraw, n, 1) : 0;
    DrawPast(c, n, sv);
    g_mkReplay = false;  // not replayed on this path
    if (g_mkCarry.bs) MaskCarryDrop();
    if (ours) DrawPostSeh(act);
    return;
  }
  FD_DRAW_BODY(fdexport::kDkDraw, DrawFnT, n, 1, c, n, sv)
}
void STDMETHODCALLTYPE DhDrawIndexed(ID3D11DeviceContext* c, UINT n, UINT si, INT bv) {
  FD_DRAW_BODY(fdexport::kDkIndexed, DrawIdxFn, n, 1, c, n, si, bv)
}
void STDMETHODCALLTYPE DhDrawInstanced(ID3D11DeviceContext* c, UINT n, UINT inst, UINT sv, UINT si) {
  FD_DRAW_BODY(fdexport::kDkInstanced, DrawInstFn, n, inst, c, n, inst, sv, si)
}
void STDMETHODCALLTYPE DhDrawIndexedInstanced(ID3D11DeviceContext* c, UINT n, UINT inst, UINT si, INT bv, UINT sin) {
  FD_DRAW_BODY(fdexport::kDkIndexedInstanced, DrawIdxInstFn, n, inst, c, n, inst, si, bv, sin)
}
void STDMETHODCALLTYPE DhDrawAuto(ID3D11DeviceContext* c) { FD_DRAW_BODY(fdexport::kDkAuto, DrawAutoFn, 0, 0, c) }
void STDMETHODCALLTYPE DhDrawIndexedInstancedIndirect(ID3D11DeviceContext* c, ID3D11Buffer* b, UINT o) {
  FD_DRAW_BODY(fdexport::kDkIndexedIndirect, DrawIndFn, 0, 0, c, b, o)
}
void STDMETHODCALLTYPE DhDrawInstancedIndirect(ID3D11DeviceContext* c, ID3D11Buffer* b, UINT o) {
  FD_DRAW_BODY(fdexport::kDkInstancedIndirect, DrawIndFn, 0, 0, c, b, o)
}
#undef FD_DRAW_BODY
void* DrawHookOf(int k) {
  static void* const hooks[fdexport::kDkCount] = {
      reinterpret_cast<void*>(&DhDraw),          reinterpret_cast<void*>(&DhDrawIndexed),
      reinterpret_cast<void*>(&DhDrawInstanced), reinterpret_cast<void*>(&DhDrawIndexedInstanced),
      reinterpret_cast<void*>(&DhDrawAuto),      reinterpret_cast<void*>(&DhDrawIndexedInstancedIndirect),
      reinterpret_cast<void*>(&DhDrawInstancedIndirect)};
  return hooks[k];
}
// Into the current arm (g_armTable); not with another module's hooks in the
// table, and not into the forward cockpit pass's own arm (it wants no draws).
void ArmDraws() {
  void** vt = g_armTable;
  if (g_drawArmed || !vt || g_usOnlyArm || g_fault.Stopped()) return;
  if (ForeignTableHooks()) {
    fdexport::g_drawSkipForeign++;
    return;
  }
  if (g_dSlot[0] < 0)
    for (int k = 0; k < fdexport::kDkCount; ++k) g_dSlot[k] = DcsQv_ContextSlot(fdexport::kDrawNames[k]);
  for (int k = 0; k < fdexport::kDkCount; ++k)
    if (g_dSlot[k] < 0 || vt[g_dSlot[k]] == DrawHookOf(k)) return;  // unknown slot / a stale arm
  for (int k = 0; k < fdexport::kDkCount; ++k) g_under[kUnDraw + k].Take(vt[g_dSlot[k]]), g_dOrig[k] = vt[g_dSlot[k]];
  for (int k = 0; k < fdexport::kDkCount; ++k) FdWriteSlot(&vt[g_dSlot[k]], DrawHookOf(k));
  g_drawArmed = true;
  fdexport::g_drawArms++;
}
void DisarmDraws() {
  void** vt = g_armTable;
  if (!g_drawArmed || !vt) return;
  g_drawArmed = false;
  bool lost = false;
  for (int k = 0; k < fdexport::kDkCount; ++k) {
    if (vt[g_dSlot[k]] == DrawHookOf(k))
      FdWriteSlot(&vt[g_dSlot[k]], g_dOrig[k]);
    else
      lost = true;  // d3d11 switched it after our last re-arm: its entry stays
    g_dOrig[k] = g_under[kUnDraw + k].Rest(g_dOrig[k]);
  }
  if (lost) fdexport::g_drawLost++;
}
void InPassRearm() {
  UsRearm();
  DrawRearm();
}

// d3d11 toggles 24 draw / copy / update / clear entries of the immediate
// context's table whenever it flushes on a call that is not one of them
// (offline, WARP and this PC's hardware driver, 2026-10-13: Flush,
// ExecuteCommandList, GetData, a Map that has to wait; the toggle writes
// "after flush" variants into the 24 slots, the first call through any of
// them writes the normal ones back; command-buffer-full submissions inside a
// draw or upload toggle nothing). Between the toggle and our next re-arm
// point every upload and draw goes past our hooks: the first one after it
// always (it is d3d11's "after flush" entry itself), the rest until an OM /
// viewport call (overlay passes: about 80 effect uploads per pass and almost
// no OM calls). Flush, Map and GetData are not among the 24: they are hooked
// with the OM / viewport entries of every in-pass arm (toggle points), and
// ExecuteCommandList is reported by the split filter's hook (or our recorders
// after their own). After one of them, when the upload entry shows the toggle:
// the table is put back to its normal state right away by one private 16-byte
// upload through d3d11's current entry (the "after flush" variant restores
// the normal 24), then our entries are re-armed on it. An arm taken on a
// table still in the after-flush state (a toggle between passes: DLSS, the
// runtime) is normalized the same way first.
using FlushFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*);
using MapFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT,
                                         D3D11_MAPPED_SUBRESOURCE*);
using GetDataFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Asynchronous*, void*, UINT, UINT);
// Toggle points: Flush, Map, GetData (seen toggling offline and live) in every in-pass arm. In the overlay
// passes also the state calls DCS's effects make between two draws (live 2026-10-13, probed one by one: the
// table was found toggled right after IASetVertexBuffers, PSSetShaderResources, IASetIndexBuffer,
// VSSetShaderResources, GSSetShader, i.e. d3d11 submits inside them; with only the draws and Flush / Map /
// GetData re-arming, ~3 % of the frames still drew symbols at the boosted eye; with those five, view 0's
// overlay pass still lost the arm mid-pass in ~6 % of its frames: every state call an effect makes is hooked
// now, none of them a toggled entry) and the
// draws themselves (CockpitIpdOverlayBegin). Only in the overlay arms: the G-buffer arms make thousands of
// such calls per frame.
enum TogglePoint {
  // Basic (every in-pass arm): Flush, Map, GetData, Unmap (R32: the cpu path's observer reads a mapped
  // constant buffer at its Unmap).
  kTpFlush = 0, kTpMap, kTpGetData, kTpUnmap, kTpBasic,
  kTpPSSetSRV = kTpBasic, kTpVSSetSRV, kTpIASetVB, kTpIASetIB, kTpGSSetShader, kTpBegin, kTpEnd, kTpVSSetCB,
  kTpPSSetCB, kTpPSSetShader, kTpVSSetShader, kTpPSSetSamplers, kTpVSSetSamplers, kTpIASetLayout, kTpIASetTopo,
  kTpGSSetSRV, kTpOMSetBlend, kTpOMSetDepth, kTpRSSetState,
  // R32 4.5: the remaining state calls of an effect between two draws, none of them among d3d11's 22 toggled
  // entries (probed on this PC's driver and on WARP, 2026-10-13: every draw / dispatch / copy / update / clear /
  // resolve / GenerateMips entry toggles, so CopySubresourceRegion and the clears cannot be toggle points: they are
  // toggled entries themselves, and the first call through one writes d3d11's normal entries back, which the next
  // toggle point now repairs).
  kTpVSSetCB1, kTpPSSetCB1, kTpGSSetCB1, kTpRSSetScissor, kTpGSSetCB, kTpGSSetSamplers, kTpCount
};
const char* const kTpNames[kTpCount] = {"Flush",               "Map",                "GetData",
                                        "Unmap",                "PSSetShaderResources", "VSSetShaderResources", "IASetVertexBuffers",
                                        "IASetIndexBuffer",     "GSSetShader",          "Begin",
                                        "End",                  "VSSetConstantBuffers", "PSSetConstantBuffers",
                                        "PSSetShader",          "VSSetShader",          "PSSetSamplers",
                                        "VSSetSamplers",        "IASetInputLayout",     "IASetPrimitiveTopology",
                                        "GSSetShaderResources", "OMSetBlendState",      "OMSetDepthStencilState",
                                        "RSSetState",           "VSSetConstantBuffers1", "PSSetConstantBuffers1",
                                        "GSSetConstantBuffers1", "RSSetScissorRects",   "GSSetConstantBuffers",
                                        "GSSetSamplers"};
void* g_tpOrig[kTpCount] = {};
static_assert(kUnDraw - kUnTp == kTpBasic, "the basic points go over another program's hook, the others over d3d11's entry only");
int g_tpSlot[kTpCount] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
                          -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
static_assert(kTpCount == 29, "g_tpSlot's initializer");
bool g_tpExtended = false;  // the next ArmOmEntries also takes the overlay passes' state-call toggle points
bool g_tpCk = false;        // the next ArmOmEntries is cockpit ipd's: R32's Unmap toggle point too (R32 r3)
bool g_tpAddedUnmap = false;  // the Unmap point added to another feature's arm for a nested cockpit pass
bool g_tpArmed[kTpCount] = {};
std::atomic<uint64_t> g_tpHits[kTpCount] = {};  // the table found toggled right after this call
// R32 4.5: the arm found "normal, not ours" right after this call (d3d11 had toggled the table and the first call
// through a toggled entry wrote its normal entries over our hooks; UsToggled cannot see that state), repaired there.
std::atomic<uint64_t> g_tpNormalRepair[kTpCount] = {};
void* TogglePointHook(int k);  // below
ID3D11Buffer* g_tinyCb = nullptr;   // our 16-byte constant buffer for the normalizing upload
ID3D11Device* g_tinyDev = nullptr;  // its device (identity)
// The table holds d3d11's "after flush" upload entry (neither ours nor the learned normal one).
bool UsToggled(void** vt) {
  void* cur = vt[g_usSlot];
  return g_usNormal && cur != reinterpret_cast<void*>(&UsHook) && cur != g_usNormal;
}
// R32 4.5 (the hole UsToggled leaves): d3d11's toggle writes its "after flush" entries into its 22 toggled slots,
// and the first call through any of them writes the NORMAL entries back into all of them. After that one call the
// table looks normal (UsToggled false) while our upload / draw hooks are gone for the rest of the pass (probe
// r32 tog.cpp, this PC's driver and WARP). True when an entry our current arm holds is not ours any more.
bool ArmNotOurs(void** vt) {
  if (!vt || vt != g_armTable) return false;
  if (g_usArmed && (vt[g_usSlot] != reinterpret_cast<void*>(&UsHook) || vt[g_us1Slot] != reinterpret_cast<void*>(&Us1Hook)))
    return true;
  if (g_drawArmed)
    for (int k = 0; k < fdexport::kDkCount; ++k)
      if (g_dSlot[k] >= 0 && vt[g_dSlot[k]] != DrawHookOf(k)) return true;
  return false;
}
extern int g_cpView;  // R47 (colour pass, below): a ToneMappingPass armed, its tone-map draw still to come
extern int g_szView;  // [Color] StarSize (below): the view of the open star pass, -1 none
// A toggle point found the arm "normal, not ours": put back right there (counted per call, so the live run names
// the call d3d11 submits in).
void RepairNormal(int point) {
  if (point >= 0 && point < kTpCount) g_tpNormalRepair[point]++;
  ckipd::g_st.tpNormalRepair++;
  InPassRearm();
}
// One private upload through d3d11's current UpdateSubresource entry (render thread, DCS's context).
void NormalizeTable(void** vt) {
  State& s = g_s;
  if (!s.ctx || !vt || g_usSlot < 0) return;
  {
    ID3D11Device* dev = nullptr;
    s.ctx->GetDevice(&dev);
    if (dev != g_tinyDev && g_tinyCb) {  // another device (a new DCS device, tests): its own buffer
      g_tinyCb->Release();
      g_tinyCb = nullptr;
    }
    if (!g_tinyCb && dev) {
      D3D11_BUFFER_DESC d{};
      d.ByteWidth = 16;
      d.Usage = D3D11_USAGE_DEFAULT;
      d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      dev->CreateBuffer(&d, nullptr, &g_tinyCb);
    }
    g_tinyDev = g_tinyCb ? dev : nullptr;  // identity only
    if (dev) dev->Release();
    if (!g_tinyCb) return;
  }
  static const float kZero[4] = {};
  void* cur = vt[g_usSlot];
  UsFn fn = cur == reinterpret_cast<void*>(&UsHook) ? g_usOrig : reinterpret_cast<UsFn>(cur);
  if (!fn) return;
  fn(s.ctx, g_tinyCb, 0, nullptr, kZero, 0, 0);
  ckipd::g_st.tblNormalized++;
  // A slot that did not change on a call is d3d11's normal entry (another table set: learned anew).
  if (vt[g_usSlot] == cur && cur != reinterpret_cast<void*>(&UsHook)) {
    g_usNormal = cur;
    g_us1Normal = vt[g_us1Slot];
  }
}
// r2-nodlss5: d3d11 can leave the WHOLE table in a "first call" state. After a SwapDeviceContextState round trip (the
// state save / restore a middleware such as NGX's D3D11 DLSS makes around its work; DCS evaluates its own DLSS on the
// route without the Cheeky layer) each of the context's entries holds a variant whose first call, a getter included,
// writes d3d11's normal entries into all of them (offline probe 2026-11-23, this PC's driver and WARP, unprotected and
// multithread protected: an upload puts back only the 22 toggled draw / copy / update entries, and a draw hook armed
// after it was gone at the pass's first state call; the colour pass's "draw bypassed the hook" on that route). One
// getter through d3d11's current entry re-validates every entry and changes no state. Called before an arm writes
// any entry (ArmOm; early_shaders.h Normalize); counted when it changed the table.
std::atomic<uint64_t> g_tblRevalidated{0};
void RevalidateTable(ID3D11DeviceContext* c) {
  if (!c) return;
  void** vt = *reinterpret_cast<void***>(c);
  static const int ps = DcsQv_ContextSlot("PSSetShaderResources");  // not among the 22 toggled entries
  void* const before = ps >= 0 ? vt[ps] : nullptr;
  D3D11_PRIMITIVE_TOPOLOGY t;
  c->IAGetPrimitiveTopology(&t);
  if (ps >= 0 && vt[ps] != before) g_tblRevalidated.fetch_add(1, std::memory_order_relaxed);
}
// After a toggle point on DCS's context while an arm of ours is held (render
// thread). sure: the call always toggles (Flush, ExecuteCommandList); else
// only a table that shows the toggle is repaired (Map / GetData usually do not).
void AfterToggle(bool sure, int point = -1) {
  void** vt = g_armTable;
  if (!vt || !g_s.ctx || *reinterpret_cast<void***>(g_s.ctx) != vt || g_fault.Stopped()) return;
  const bool toggled = UsToggled(vt);
  if (toggled && point >= 0 && point < kTpCount) g_tpHits[point]++;
  if (toggled) g_togglePrev[g_lastCall < 32 ? g_lastCall : 31]++;
  if (point >= 0) g_lastCall = 10 + point;
  if (!toggled && !(sure && !g_usNormal)) {
    // (Reported twice for one ExecuteCommandList when the split filter's hook and a recorder both report it: the
    // second finds our hook back in the slot and does nothing more.)
    if (sure)
      InPassRearm();
    else if ((CkArm() || g_szView >= 0 || (g_cpView >= 0 && (cpass::g_armRepair.load(std::memory_order_relaxed) & 2))) &&
             ArmNotOurs(vt))  // R47: the colour pass's tone-map arm too; [Color] StarSize
      RepairNormal(point);  // R32 4.5: a toggled entry was called since the toggle: normal entries over our hooks
    return;
  }
  ckipd::g_st.tblToggles++;
  if (ckipd::t_cls == ckipd::kClsOvl) ckipd::g_st.ovlToggles++;
  if (g_usArmed || g_drawArmed) NormalizeTable(vt);
  InPassRearm();
}
// R94 text only. An unobserved table switch can otherwise hide every upload
// through the end of the replay. Only maintain the current pass's own arm.
unsigned HelmetTraceArm(bool repair) {
  symtr::TraceCost cost;
  void** vt = g_armTable;
  if (ckipd::t_cls != ckipd::kClsOvl || !g_usArmed || !g_drawArmed || !vt || !g_s.ctx ||
      *reinterpret_cast<void***>(g_s.ctx) != vt || g_fault.Stopped()) return 0;
  if (!ArmNotOurs(vt)) return 1;
  if (!repair || ForeignTableHooks()) return 0;
  AfterToggle(false, -1);
  return ArmNotOurs(vt) ? 0 : 2;
}
void AfterToggleSeh(bool sure, int point = -1) {
  __try {
    AfterToggle(sure, point);
  } __except (FaultNote(GetExceptionInformation(), kFaultToggle)) {
    g_fault = true;
  }
}
inline bool OnRenderCtx(ID3D11DeviceContext* c) {
  if (!HookMine(c)) return false;
  if (GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed)) return true;
  ckipd::g_st.tpOtherThread++;  // a toggle point on DCS's context from another thread (not repaired here)
  return false;
}
void STDMETHODCALLTYPE FlushHook(ID3D11DeviceContext* c) {
  FD_CAME_BACK(kUnTp + kTpFlush, g_tpSlot[kTpFlush], FlushFn, g_tpOrig[kTpFlush], c, , c)
  HookBusy busy;
  {
    const d3ds::Below below(g_under[kUnTp + kTpFlush], t_below[kUnTp + kTpFlush]);
    reinterpret_cast<FlushFn>(g_tpOrig[kTpFlush])(c);
  }
  if (OnRenderCtx(c)) AfterToggleSeh(true, kTpFlush);
}
void TpAfter(ID3D11DeviceContext* c, int k);  // below
HRESULT STDMETHODCALLTYPE MapHook(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, D3D11_MAP type, UINT flags,
                                  D3D11_MAPPED_SUBRESOURCE* m) {
  FD_CAME_BACK(kUnTp + kTpMap, g_tpSlot[kTpMap], MapFn, g_tpOrig[kTpMap], c, E_FAIL, c, r, sub, type, flags, m)
  HookBusy busy;
  const HRESULT hr = [&] {
    const d3ds::Below below(g_under[kUnTp + kTpMap], t_below[kUnTp + kTpMap]);
    return reinterpret_cast<MapFn>(g_tpOrig[kTpMap])(c, r, sub, type, flags, m);
  }();
  if (OnRenderCtx(c)) {
    if (ckipd::t_cls == ckipd::kClsOvl && SUCCEEDED(hr)) ckipd::OvlNoteMap(r, sub, type, m);  // diagnostic; cpu observer
    AfterToggleSeh(false, kTpMap);
  }
  return hr;
}
// Unmap: a toggle point like the state calls; a constant buffer an open overlay pass mapped for writing is
// observed first (the cpu path's learner: DCS's bytes as written).
void STDMETHODCALLTYPE UnmapHook(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub) {
  FD_CAME_BACK(kUnTp + kTpUnmap, g_tpSlot[kTpUnmap], void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT), g_tpOrig[kTpUnmap], c, , c, r, sub)
  HookBusy busy;
  // Only the render thread's own Unmap (R32 r3: another thread's Unmap of DCS's context, with an overlay pass
  // open on the render thread, must not consume or observe that pass's mapping).
  if (ckipd::t_cls == ckipd::kClsOvl && HookMine(c) &&
      GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed))
    ckipd::OvlNoteUnmap(r, sub);
  {
    const d3ds::Below below(g_under[kUnTp + kTpUnmap], t_below[kUnTp + kTpUnmap]);
    reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT)>(g_tpOrig[kTpUnmap])(c, r, sub);
  }
  if (HookMine(c)) TpAfter(c, kTpUnmap);
}
HRESULT STDMETHODCALLTYPE GetDataHook(ID3D11DeviceContext* c, ID3D11Asynchronous* a, void* d, UINT n, UINT flags) {
  FD_CAME_BACK(kUnTp + kTpGetData, g_tpSlot[kTpGetData], GetDataFn, g_tpOrig[kTpGetData], c, E_FAIL, c, a, d, n, flags)
  HookBusy busy;
  const HRESULT hr = [&] {
    const d3ds::Below below(g_under[kUnTp + kTpGetData], t_below[kUnTp + kTpGetData]);
    return reinterpret_cast<GetDataFn>(g_tpOrig[kTpGetData])(c, a, d, n, flags);
  }();
  if (HookMine(c)) g_lastCall = 10 + kTpGetData;
  if (OnRenderCtx(c)) AfterToggleSeh(false, kTpGetData);
  return hr;
}
// After a state-call toggle point on DCS's context (R32 4.5): a table that shows the toggle is normalized and
// re-armed (AfterToggle); one whose arm is "normal, not ours" (a toggled entry was called since the toggle, which
// wrote d3d11's normal entries over our hooks: UsToggled cannot see it) is re-armed too (RepairNormal). Before
// 2026-10-13 only the first case was repaired, so after one draw or upload the rest of the pass went past us.
void TpAfter(ID3D11DeviceContext* c, int k) {
  void** vt = *reinterpret_cast<void***>(c);
  const bool tog = UsToggled(vt);
  const bool cpRep = g_cpView >= 0 && (cpass::g_armRepair.load(std::memory_order_relaxed) & 2);  // R47
  if ((tog || ((CkArm() || cpRep || g_szView >= 0) && ArmNotOurs(vt))) && OnRenderCtx(c)) {
    if (tog) {
      AfterToggleSeh(false, k);
    } else {
      __try {
        RepairNormal(k);
      } __except (FaultNote(GetExceptionInformation(), kFaultRepair)) {
        g_fault = true;
      }
    }
  }
  g_lastCall = 10 + k;
}
#define FD_TP_HOOK(NAME, K, PARAMS, ARGS)                                              \
  void STDMETHODCALLTYPE NAME PARAMS {                                                \
    HookBusy busy;                                                                    \
    using Fn = void(STDMETHODCALLTYPE*) PARAMS;                                       \
    reinterpret_cast<Fn>(g_tpOrig[K]) ARGS;                                           \
    if (HookMine(c)) TpAfter(c, K);                                                   \
  }
FD_TP_HOOK(TpPSSetSRV, kTpPSSetSRV, (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11ShaderResourceView* const* v),
           (c, s0, n, v))
FD_TP_HOOK(TpVSSetSRV, kTpVSSetSRV, (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11ShaderResourceView* const* v),
           (c, s0, n, v))
FD_TP_HOOK(TpIASetVB, kTpIASetVB,
           (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11Buffer* const* b, const UINT* st, const UINT* of),
           (c, s0, n, b, st, of))
FD_TP_HOOK(TpIASetIB, kTpIASetIB, (ID3D11DeviceContext * c, ID3D11Buffer * b, DXGI_FORMAT f, UINT o), (c, b, f, o))
FD_TP_HOOK(TpBegin, kTpBegin, (ID3D11DeviceContext * c, ID3D11Asynchronous * a), (c, a))
FD_TP_HOOK(TpEnd, kTpEnd, (ID3D11DeviceContext * c, ID3D11Asynchronous * a), (c, a))
FD_TP_HOOK(TpVSSetCB, kTpVSSetCB, (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11Buffer* const* b), (c, s0, n, b))
FD_TP_HOOK(TpPSSetCB, kTpPSSetCB, (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11Buffer* const* b), (c, s0, n, b))
FD_TP_HOOK(TpPSSetShader, kTpPSSetShader,
           (ID3D11DeviceContext * c, ID3D11PixelShader * sh, ID3D11ClassInstance* const* ci, UINT n), (c, sh, ci, n))
FD_TP_HOOK(TpVSSetShader, kTpVSSetShader,
           (ID3D11DeviceContext * c, ID3D11VertexShader * sh, ID3D11ClassInstance* const* ci, UINT n), (c, sh, ci, n))
FD_TP_HOOK(TpPSSetSamplers, kTpPSSetSamplers,
           (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11SamplerState* const* sm), (c, s0, n, sm))
FD_TP_HOOK(TpVSSetSamplers, kTpVSSetSamplers,
           (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11SamplerState* const* sm), (c, s0, n, sm))
FD_TP_HOOK(TpIASetLayout, kTpIASetLayout, (ID3D11DeviceContext * c, ID3D11InputLayout * l), (c, l))
FD_TP_HOOK(TpIASetTopo, kTpIASetTopo, (ID3D11DeviceContext * c, D3D11_PRIMITIVE_TOPOLOGY t), (c, t))
FD_TP_HOOK(TpOMSetBlend, kTpOMSetBlend, (ID3D11DeviceContext * c, ID3D11BlendState * b, const FLOAT f[4], UINT m),
           (c, b, f, m))
FD_TP_HOOK(TpOMSetDepth, kTpOMSetDepth, (ID3D11DeviceContext * c, ID3D11DepthStencilState * d, UINT r), (c, d, r))
FD_TP_HOOK(TpRSSetState, kTpRSSetState, (ID3D11DeviceContext * c, ID3D11RasterizerState * r), (c, r))
FD_TP_HOOK(TpVSSetCB1, kTpVSSetCB1,
           (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11Buffer* const* b, const UINT* f, const UINT* m),
           (c, s0, n, b, f, m))
FD_TP_HOOK(TpPSSetCB1, kTpPSSetCB1,
           (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11Buffer* const* b, const UINT* f, const UINT* m),
           (c, s0, n, b, f, m))
FD_TP_HOOK(TpRSSetScissor, kTpRSSetScissor, (ID3D11DeviceContext * c, UINT n, const D3D11_RECT* r), (c, n, r))
FD_TP_HOOK(TpGSSetSamplers, kTpGSSetSamplers,
           (ID3D11DeviceContext * c, UINT s0, UINT n, ID3D11SamplerState* const* sm), (c, s0, n, sm))
#undef FD_TP_HOOK
// The geometry stage's setters: toggle points as the others, and in an open star pass ([Color] StarSize, star_size.h) where DCS's star
// shader is replaced and our two slots are kept.
inline bool StarHere(ID3D11DeviceContext* c) {
  return g_szView >= 0 && !starsz::g_busy && HookMine(c) && GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed);
}
inline void StarSlots(ID3D11DeviceContext* c, UINT s0, UINT n, UINT slot) {
  if (starsz::g_held.on && s0 <= slot && slot - s0 < n && StarHere(c)) starsz::Guarded([&] { starsz::KeepSlots(c); });
}
void STDMETHODCALLTYPE TpGSSetShader(ID3D11DeviceContext* c, ID3D11GeometryShader* g, ID3D11ClassInstance* const* ci, UINT n) {
  HookBusy busy;
  bool done = false;
  if (StarHere(c)) starsz::Guarded([&] { done = starsz::SetGs(c, g, ci, n, g_szView, g_s.frame); });
  if (!done) reinterpret_cast<decltype(&TpGSSetShader)>(g_tpOrig[kTpGSSetShader])(c, g, ci, n);
  if (HookMine(c)) TpAfter(c, kTpGSSetShader);
}
void STDMETHODCALLTYPE TpGSSetSRV(ID3D11DeviceContext* c, UINT s0, UINT n, ID3D11ShaderResourceView* const* v) {
  HookBusy busy;
  reinterpret_cast<decltype(&TpGSSetSRV)>(g_tpOrig[kTpGSSetSRV])(c, s0, n, v);
  StarSlots(c, s0, n, starsz::kSrvSlot);
  if (HookMine(c)) TpAfter(c, kTpGSSetSRV);
}
void STDMETHODCALLTYPE TpGSSetCB(ID3D11DeviceContext* c, UINT s0, UINT n, ID3D11Buffer* const* b) {
  HookBusy busy;
  reinterpret_cast<decltype(&TpGSSetCB)>(g_tpOrig[kTpGSSetCB])(c, s0, n, b);
  StarSlots(c, s0, n, starsz::kCbSlot);
  if (HookMine(c)) TpAfter(c, kTpGSSetCB);
}
void STDMETHODCALLTYPE TpGSSetCB1(ID3D11DeviceContext* c, UINT s0, UINT n, ID3D11Buffer* const* b, const UINT* f, const UINT* m) {
  HookBusy busy;
  reinterpret_cast<decltype(&TpGSSetCB1)>(g_tpOrig[kTpGSSetCB1])(c, s0, n, b, f, m);
  StarSlots(c, s0, n, starsz::kCbSlot);
  if (HookMine(c)) TpAfter(c, kTpGSSetCB1);
}
void* TogglePointHook(int k) {
  static void* const hooks[kTpCount] = {
      reinterpret_cast<void*>(&FlushHook),  reinterpret_cast<void*>(&MapHook),     reinterpret_cast<void*>(&GetDataHook),
      reinterpret_cast<void*>(&UnmapHook),  reinterpret_cast<void*>(&TpPSSetSRV), reinterpret_cast<void*>(&TpVSSetSRV),  reinterpret_cast<void*>(&TpIASetVB),
      reinterpret_cast<void*>(&TpIASetIB),  reinterpret_cast<void*>(&TpGSSetShader), reinterpret_cast<void*>(&TpBegin),
      reinterpret_cast<void*>(&TpEnd),      reinterpret_cast<void*>(&TpVSSetCB),   reinterpret_cast<void*>(&TpPSSetCB),
      reinterpret_cast<void*>(&TpPSSetShader), reinterpret_cast<void*>(&TpVSSetShader),
      reinterpret_cast<void*>(&TpPSSetSamplers), reinterpret_cast<void*>(&TpVSSetSamplers),
      reinterpret_cast<void*>(&TpIASetLayout), reinterpret_cast<void*>(&TpIASetTopo),
      reinterpret_cast<void*>(&TpGSSetSRV), reinterpret_cast<void*>(&TpOMSetBlend),
      reinterpret_cast<void*>(&TpOMSetDepth), reinterpret_cast<void*>(&TpRSSetState),
      reinterpret_cast<void*>(&TpVSSetCB1), reinterpret_cast<void*>(&TpPSSetCB1), reinterpret_cast<void*>(&TpGSSetCB1),
      reinterpret_cast<void*>(&TpRSSetScissor), reinterpret_cast<void*>(&TpGSSetCB),
      reinterpret_cast<void*>(&TpGSSetSamplers)};
  return hooks[k];
}
// The split filter's ExecuteCommandList hook (or a recorder after its own) on DCS's immediate context.
void AfterEclEntry(void* ctx) {
  HookBusy busy;  // before the stop is read (OnRenderCtx)
  if (!OnRenderCtx(static_cast<ID3D11DeviceContext*>(ctx))) return;
  AfterToggleSeh(true, -1);
}
// Far depth pre-overlay (far_depth.h 5): while an overlay-class pass runs, the
// render target bound (identity) waiting for the viewport that follows it.
bool g_overlayArm = false;
bool g_overlayLdr = false;  // the overlay pass is an OverlayLDRPass (else GUIPass)
ID3D11RenderTargetView* g_ovRtv = nullptr;  // no reference: DCS keeps it bound until the viewport
void FarPreOverlaySeh(ID3D11RenderTargetView* rtv, const D3D11_VIEWPORT& vp);  // below
void OverlayBind(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r) {
  if (c != g_s.ctx) return;
  g_ovRtv = n && r ? r[0] : nullptr;
}
// R74b (cockpit_overlay.h, mask v1.1): while an HMD view's OverlayHDRPass is open with the mask's overlay note, the
// pass's first render target 0 (AddRef'd; cockpit_overlay.h takes it at the pass end) and the first viewport after it.
extern bool g_trOpen;
bool g_cmOvlArm = false;
ID3D11RenderTargetView* g_cmOvlRtv = nullptr;  // reference
D3D11_VIEWPORT g_cmOvlVp{};
bool g_cmOvlWantVp = false;
void CmOvlBind(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r) {
  if (c != g_s.ctx || g_cmOvlRtv || !n || !r || !r[0]) return;
  g_cmOvlRtv = r[0];
  g_cmOvlRtv->AddRef();
  g_cmOvlWantVp = true;
}
void CmOvlViewport(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v) {
  if (c != g_s.ctx || !g_cmOvlWantVp || !n || !v) return;
  g_cmOvlVp = v[0];
  g_cmOvlWantVp = false;
}
void OverlayViewport(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v) {
  if (c != g_s.ctx || !g_ovRtv || !n || !v) return;
  ID3D11RenderTargetView* rtv = g_ovRtv;
  g_ovRtv = nullptr;  // the first viewport after the bind only
  FarPreOverlaySeh(rtv, v[0]);
}
ID3D11DepthStencilView* g_passDsv = nullptr;  // reference
std::atomic<uint64_t> g_armMissed{0}, g_passDsvSeen{0};

ID3D11DepthStencilView* g_traceDsv[4] = {};  // trace: the pass's distinct DSVs in bind order (no references)
int g_traceDsvN = 0;
// DSVs bound during the current GBufferPass, in order, consecutive repeats
// merged (no references: DCS holds them while the pass runs).
ID3D11DepthStencilView* g_seq[8] = {};
D3D11_VIEWPORT g_seqVp[8] = {};  // the first viewport DCS set after each bind (Width 0 = none)
int g_seqN = 0;
// R70: the motion-vector render target (the single R16G16_FLOAT / R16G16B16A16_FLOAT RTV) bound with each recorded DSV,
// while the motion export wants it (g_mvWanted, set by cockpit_mask.h's ConfigureMotion); no references, as g_seq.
std::atomic<bool> g_mvWanted{false};
ID3D11RenderTargetView* g_seqMv[8] = {};
ID3D11RenderTargetView* g_passMv = nullptr;  // reference: the MV RTV of g_passDsv's entry (PickPassDsv)
ID3D11RenderTargetView* g_runMv = nullptr;   // reference: the current run's MV RTV (the latest pass that had one)
std::atomic<uint64_t> g_mvAmbiguous{0};      // a bind with more than one 16-bit float RG / RGBA target
// The MV candidate among a bind's render targets: exactly one R16G16_FLOAT or R16G16B16A16_FLOAT view.
ID3D11RenderTargetView* MvOfBind(UINT n, ID3D11RenderTargetView* const* r) {
  if (!r) return nullptr;
  ID3D11RenderTargetView* found = nullptr;
  int count = 0;
  for (UINT k = 0; k < n && k < 8; ++k) {
    if (!r[k]) continue;
    D3D11_RENDER_TARGET_VIEW_DESC d{};
    r[k]->GetDesc(&d);
    if ((d.Format == DXGI_FORMAT_R16G16_FLOAT || d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) &&
        d.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D && d.Texture2D.MipSlice == 0) {
      found = r[k];
      ++count;
    }
  }
  if (count > 1) {
    g_mvAmbiguous++;
    return nullptr;
  }
  return found;
}
// R69: a GBufferPass begin was seen by this install since the last end. The entries above are DCS's views WITHOUT a
// reference, valid only while that pass runs: a pass end whose begin came before an install (a reinstall mid-pass)
// must not use them (live: an AddRef on a released DSV, 0xc0000005 in PickPassDsv after a CockpitDepthExport toggle).
bool g_gbBegun = false;
void KeepDsv(ID3D11DeviceContext* c, ID3D11DepthStencilView* d) {
  if (!d || c != g_s.ctx) return;
  if (g_traceDsvN < 4 && (!g_traceDsvN || g_traceDsv[g_traceDsvN - 1] != d)) g_traceDsv[g_traceDsvN++] = d;
  if (g_seqN && g_seq[g_seqN - 1] == d) return;
  if (g_seqN == 8) {
    memmove(g_seq, g_seq + 1, sizeof(g_seq) - sizeof(g_seq[0]));
    memmove(g_seqVp, g_seqVp + 1, sizeof(g_seqVp) - sizeof(g_seqVp[0]));
    --g_seqN;
  }
  g_seqVp[g_seqN] = D3D11_VIEWPORT{};
  g_seqMv[g_seqN] = nullptr;
  g_seq[g_seqN++] = d;
}
// R70: the MV target bound with the DSV just recorded (the latest bind of that entry that had one wins).
void KeepMv(ID3D11DeviceContext* c, ID3D11DepthStencilView* d, UINT n, ID3D11RenderTargetView* const* r) {
  if (!d || c != g_s.ctx ||
      !(g_mvWanted.load(std::memory_order_relaxed) ||
        (tvc::g_engaged.load(std::memory_order_relaxed) && !(tvc::g_isolate.load(std::memory_order_relaxed) & 8u))) ||
      !g_seqN || g_seq[g_seqN - 1] != d)
    return;
  if (ID3D11RenderTargetView* mv = MvOfBind(n, r)) g_seqMv[g_seqN - 1] = mv;
}
// With DLSS each view renders at its own resolution (measured: periphery
// 476x468, focus 1176x1164) while the default frame buffer is 816x804, so
// the viewport must be the one set inside the pass.
// false while the OM / viewport entries are in only to re-arm the upload
// entries (the forward cockpit pass's arm, ArmUsOnly): no DSV / viewport
// capture, no pre-overlay bind tracking.
bool g_omCapture = true;
// [Perception] CockpitTrueIpdFrameDump: an HMD view's OverlayLDRPass / GUIPass is open while a dump captures it
// (DumpPassBoundary): the OM / viewport hooks report its render target binds to cockpit_ipd.h, whichever feature
// holds the arm (also an uploads-only arm, whose OM entries are re-arm points only). g_dumpArm: the arm is the
// dump's own (taken when no other feature held one; given back at the pass end).
bool g_dumpPass = false, g_dumpArm = false;
extern bool g_geoActive;  // R41 GeoOnlyProbe (defined with the probes below)
extern uint64_t g_geoVps;
void STDMETHODCALLTYPE OmPast(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d) {
  const d3ds::Below below(g_under[kUnOm], t_below[kUnOm]);
  g_omOrig(c, n, r, d);
}
void STDMETHODCALLTYPE VpPast(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v) {
  const d3ds::Below below(g_under[kUnVp], t_below[kUnVp]);
  g_vpOrig(c, n, v);
}
void STDMETHODCALLTYPE VpHook(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v) {
  FD_CAME_BACK(kUnVp, g_vpSlot, VpFn, g_vpOrig, c, , c, n, v)
  HookBusy busy;
  const bool mine = HookMine(c);
  if (g_dumpPass && mine && n && v) ckipd::DumpVpSet(v[0]);
  if (g_omCapture && mine && n && v && g_seqN && g_seqVp[g_seqN - 1].Width == 0) g_seqVp[g_seqN - 1] = v[0];
  // Pre-overlay: copied before DCS's call (the copy reads the target only;
  // the viewport is not needed bound for it).
  if (mine && g_omCapture && g_overlayArm) OverlayViewport(c, n, v);
  if (mine && g_omCapture && g_cmOvlArm) CmOvlViewport(c, n, v);  // R74b
  if (g_geoActive && mine && n && v) {  // R41 [Suite] GeoOnlyProbe: every triangle set up, no pixel written
    D3D11_VIEWPORT off[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    const UINT m = std::min<UINT>(n, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE);
    for (UINT i = 0; i < m; ++i) off[i] = D3D11_VIEWPORT{-64.0f, -64.0f, 16.0f, 16.0f, v[i].MinDepth, v[i].MaxDepth};
    ++g_geoVps;
    VpPast(c, m, off);
  } else {
    VpPast(c, n, v);
  }
  if (starsz::g_held.on && StarHere(c)) starsz::Guarded([&] { starsz::ViewportNow(c, g_szView); });  // [Color] StarSize
  if (mine) InPassRearm(), g_lastCall = 5;
  if (auto o = ptiming::g_vpObserver.load(std::memory_order_relaxed)) o(c, n, v);  // R140 (DCS's viewports)
}
D3D11_VIEWPORT g_passVp{};  // the viewport that goes with g_passDsv (Width 0 = unknown)
// The DSV bound when the GBufferPass began: DCS's default frame buffer
// (identity only, no reference).
ID3D11DepthStencilView* g_beginDsv = nullptr;
// At a GBufferPass end: the last DSV the pass bound other than the one bound
// before it (DCS's default frame buffer); if the pass bound none other, the
// one it bound last; if it bound none, the one bound now when it is still
// the one from before the pass (the pass drew into it). AddRef'd into
// g_passDsv with its viewport.
void PickPassDsv() {
  g_passVp = D3D11_VIEWPORT{};
  int at = -1;
  for (int i = g_seqN - 1; i >= 0; --i)
    if (g_seq[i] != g_beginDsv) {
      g_passDsv = g_seq[i];
      g_passVp = g_seqVp[i];
      at = i;
      break;
    }
  if (!g_passDsv && g_seqN) {
    g_passDsv = g_seq[g_seqN - 1];
    g_passVp = g_seqVp[g_seqN - 1];
    at = g_seqN - 1;
  }
  if (g_passMv) g_passMv->Release();  // R70
  g_passMv = (at >= 0 && g_passDsv) ? g_seqMv[at] : nullptr;
  if (g_passMv) g_passMv->AddRef();
  if (g_passDsv) {
    g_passDsv->AddRef();
  } else {
    ID3D11DepthStencilView* cur = nullptr;
    g_s.ctx->OMGetRenderTargets(0, nullptr, &cur);
    if (cur && cur == g_beginDsv && g_lastArmOk)
      g_passDsv = cur;  // keeps the reference (seen: the pass bound nothing else)
    else if (cur)
      cur->Release();
  }
  g_seqN = 0;
}
// Cockpit ipd phase 2: the depth texture the current G-buffer pass rendered
// into (as PickPassDsv: the last DSV bound other than the default frame buffer).
ID3D11Resource* PassDepthTexNow() {
  ID3D11DepthStencilView* d = nullptr;
  for (int i = g_seqN - 1; i >= 0; --i)
    if (g_seq[i] != g_beginDsv) {
      d = g_seq[i];
      break;
    }
  if (!d) return nullptr;
  ID3D11Resource* r = nullptr;
  d->GetResource(&r);
  if (r) r->Release();  // identity only
  return r;
}
extern uint64_t g_cenOmBinds;  // [Log] MaskReplayCensus (defined with the census, below)
extern uint64_t g_mkOmEpoch;   // [DLSS] ReplayLean (MaskKeep, below): every bind on DCS's context seen here, every arm
void STDMETHODCALLTYPE OmHook(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r,
                              ID3D11DepthStencilView* d) {
  FD_CAME_BACK(kUnOm, g_omSlot, OmFn, g_omOrig, c, , c, n, r, d)
  HookBusy busy;
  const bool mine = HookMine(c);
  void* const ret = _ReturnAddress();  // R140: for the VRS probe's observer
  if (g_dumpPass && mine) ckipd::DumpOmBind(n && r ? r[0] : nullptr);
  if (g_omCapture && mine) {
    KeepDsv(c, d);
    KeepMv(c, d, n, r);  // R70
    if (g_overlayArm) OverlayBind(c, n, r);
    if (g_cmOvlArm) CmOvlBind(c, n, r);  // R74b
  }
  OmPast(c, n, r, d);
  if (mine) ++g_mkOmEpoch;
  if (mine && ::dmask::g_census.load(std::memory_order_relaxed)) ++g_cenOmBinds;  // [Log] MaskReplayCensus
  if (g_tvArm && mine && n && r && r[0]) TvOnBind(c, n, r, d);  // 0.7 three views
  if (mine) InPassRearm(), g_lastCall = 4;
  if (auto o = ptiming::g_omObserver.load(std::memory_order_relaxed)) o(c, n, r, d, false, ret);  // R140
}
void STDMETHODCALLTYPE OmUavHook(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r,
                                 ID3D11DepthStencilView* d, UINT us, UINT un, ID3D11UnorderedAccessView* const* u,
                                 const UINT* ic) {
  FD_CAME_BACK(kUnOmUav, g_omUavSlot, OmUavFn, g_omUavOrig, c, , c, n, r, d, us, un, u, ic)
  HookBusy busy;
  const bool mine = HookMine(c);
  void* const ret = _ReturnAddress();  // R140: for the VRS probe's observer
  if (g_dumpPass && mine && n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL)
    ckipd::DumpOmBind(n && r ? r[0] : nullptr);
  if (g_omCapture && mine && n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) {
    KeepDsv(c, d);
    KeepMv(c, d, n, r);  // R70
    if (g_overlayArm) OverlayBind(c, n, r);
    if (g_cmOvlArm) CmOvlBind(c, n, r);  // R74b
  }
  {
    const d3ds::Below below(g_under[kUnOmUav], t_below[kUnOmUav]);
    g_omUavOrig(c, n, r, d, us, un, u, ic);
  }
  if (mine) ++g_mkOmEpoch;
  if (mine && ::dmask::g_census.load(std::memory_order_relaxed)) ++g_cenOmBinds;  // [Log] MaskReplayCensus
  if (g_tvArm && mine && n && n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL && r && r[0]) TvOnBind(c, n, r, d);
  if (mine) InPassRearm();
  if (auto o = ptiming::g_omObserver.load(std::memory_order_relaxed)) o(c, n, r, d, true, ret);  // R140
}

// overlay: an overlay-class pass (pre-overlay copy; no upload hook).
std::atomic<uint64_t> g_omSkipForeign{0};
// The OM / viewport slots (resolved once); false when unknown.
bool OmSlots() {
  if (g_omSlot < 0) {
    g_omSlot = DcsQv_ContextSlot("OMSetRenderTargets");
    g_omUavSlot = DcsQv_ContextSlot("OMSetRenderTargetsAndUnorderedAccessViews");
    g_vpSlot = DcsQv_ContextSlot("RSSetViewports");
    for (int k = 0; k < kTpCount; ++k) g_tpSlot[k] = DcsQv_ContextSlot(kTpNames[k]);
  }
  return g_omSlot >= 0 && g_omUavSlot >= 0 && g_vpSlot >= 0;
}
bool UsSlots() {
  if (g_usSlot < 0) {
    g_usSlot = DcsQv_ContextSlot("UpdateSubresource");
    g_us1Slot = DcsQv_ContextSlot("UpdateSubresource1");
  }
  return g_usSlot >= 0 && g_us1Slot >= 0;
}
// The upload entries into vt (DCS's current ones become the originals);
// false when they are ours already (a stale arm, should not happen).
bool ArmUsEntries(void** vt) {
  if (vt[g_usSlot] == reinterpret_cast<void*>(&UsHook) || vt[g_us1Slot] == reinterpret_cast<void*>(&Us1Hook))
    return false;
  // The table still in d3d11's after-Flush state (a Flush since the last call through it): put back to its normal
  // entries first, else the first draw / copy / clear of the pass would replace our hooks with them.
  if (UsToggled(vt) && GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed)) {
    NormalizeTable(vt);
    ckipd::g_st.tblNormArm++;
  }
  g_under[kUnUs].Take(vt[g_usSlot]), g_under[kUnUs1].Take(vt[g_us1Slot]);
  g_usOrig = reinterpret_cast<UsFn>(vt[g_usSlot]);
  g_us1Orig = reinterpret_cast<Us1Fn>(vt[g_us1Slot]);
  FdWriteSlot(&vt[g_usSlot], reinterpret_cast<void*>(&UsHook));
  FdWriteSlot(&vt[g_us1Slot], reinterpret_cast<void*>(&Us1Hook));
  g_usArmed = true;
  return true;
}
// The upload entries back (ours only: an entry d3d11 switched after our last
// re-arm stays d3d11's). True when both were still ours.
bool DisarmUsEntries(void** vt) {
  bool ok = true;
  if (vt[g_usSlot] == reinterpret_cast<void*>(&UsHook))
    FdWriteSlot(&vt[g_usSlot], reinterpret_cast<void*>(g_usOrig));
  else
    ok = false;
  if (vt[g_us1Slot] == reinterpret_cast<void*>(&Us1Hook))
    FdWriteSlot(&vt[g_us1Slot], reinterpret_cast<void*>(g_us1Orig));
  else
    ok = false;
  g_usOrig = reinterpret_cast<UsFn>(g_under[kUnUs].Rest(reinterpret_cast<void*>(g_usOrig)));
  g_us1Orig = reinterpret_cast<Us1Fn>(g_under[kUnUs1].Rest(reinterpret_cast<void*>(g_us1Orig)));
  if (!ok) fdexport::g_usLost++;  // lost after the last re-arm chance (diagnostic)
  g_usArmed = false;
  return ok;
}
bool InD3d11(const void* p);  // below (R47)
// R48: one rule for every toggle-point arm, counted when it leaves a point out (before, R49's skips were silent and
// the basic points and R32's Unmap point took any pointer). The state-call points (kTpBasic..): d3d11's own entry
// only (R47 / R49: the split filter owns several of these slots). The basic points (Flush, Map, GetData, Unmap): not
// over another hook of this payload (gpu_dedup.h's Map / Unmap hooks re-arm after every call they forward, taking
// whatever is there as d3d11's: the same mutual forwarding); a third-party hook there is chained over as before.
std::atomic<uint64_t> g_tpSkipForeign{0};
inline bool TpSlotFree(void** vt, int k) {
  if (g_tpSlot[k] < 0 || vt[g_tpSlot[k]] == TogglePointHook(k)) return false;
  const void* cur = vt[g_tpSlot[k]];
  if (InD3d11(cur) || (k < kTpBasic && !d3ds::InPayload(cur))) return true;
  g_tpSkipForeign.fetch_add(1, std::memory_order_relaxed);
  return false;
}
// The OM / viewport entries into vt; false when unknown or ours already.
bool ArmOmEntries(void** vt) {
  if (!OmSlots()) return false;
  void* om = vt[g_omSlot];
  void* omu = vt[g_omUavSlot];
  void* vp = vt[g_vpSlot];
  if (om == reinterpret_cast<void*>(&OmHook) || omu == reinterpret_cast<void*>(&OmUavHook) ||
      vp == reinterpret_cast<void*>(&VpHook))
    return false;  // a stale arm (should not happen)
  g_under[kUnOm].Take(om), g_under[kUnOmUav].Take(omu), g_under[kUnVp].Take(vp);
  g_omOrig = reinterpret_cast<OmFn>(om);
  g_omUavOrig = reinterpret_cast<OmUavFn>(omu);
  g_vpOrig = reinterpret_cast<VpFn>(vp);
  FdWriteSlot(&vt[g_omSlot], reinterpret_cast<void*>(&OmHook));
  FdWriteSlot(&vt[g_omUavSlot], reinterpret_cast<void*>(&OmUavHook));
  FdWriteSlot(&vt[g_vpSlot], reinterpret_cast<void*>(&VpHook));
  ++g_mkOmEpoch;  // binds before this arm were not seen
  // The toggle points (Flush, Map, GetData: not among d3d11's toggled entries): a toggle repaired right after it.
  for (int k = 0; k < kTpCount; ++k) {
    g_tpArmed[k] = false;
    if (k >= kTpBasic && !g_tpExtended) continue;
    if (k == kTpUnmap && !g_tpCk) continue;  // R32: cockpit ipd's arms only
    // R49: the state-call points (an overlay pass's own arm, cockpit ipd's d3d11 overlay path) only over d3d11's
    // own entry: never into a slot the split filter owns (mutual forwarding, see InD3d11 below). R48: TpSlotFree.
    if (!TpSlotFree(vt, k)) continue;
    if (k < kTpBasic) g_under[kUnTp + k].Take(vt[g_tpSlot[k]]);
    g_tpOrig[k] = vt[g_tpSlot[k]];
    FdWriteSlot(&vt[g_tpSlot[k]], TogglePointHook(k));
    g_tpArmed[k] = true;
  }
  return true;
}
// The overlay passes' state-call toggle points into an arm held by another feature (a nested overlay pass);
// DisarmTpExtended takes them out again at the overlay pass end (DisarmOmEntries too, when it comes first).
// R49: cockpit ipd's nested d3d11 overlay path uses ArmTpExtendedD3d11Only too (the unguarded variant is gone).
bool g_tpAddedExt = false;
// R47: the colour pass's tone-map arm takes only the state-call points whose entry is d3d11's own. The split
// filter (split_filter.h) hooks VS/PS shader, constant buffer, sampler, layout, topology and raster entries and puts
// its hook back whenever it finds another pointer there, taking that pointer as its original: with ours in such a
// slot (ours forwarding to its hook, its hook forwarding to ours) a call recursed until the stack ran out (live
// 2026-10-16 21:24 / 21:42 / 21:45: DCS gone without a crash report as soon as the tone maps were swapped). The
// points d3d11 was seen submitting in (PSSetShaderResources, VSSetShaderResources, IASetVertexBuffers,
// IASetIndexBuffer, GSSetShader) are not among the split filter's.
bool InD3d11(const void* p) {
  static uintptr_t lo = 0, hi = 0;  // d3d11.dll's image (loaded before any context exists; never unloaded under DCS)
  if (!lo) {
    // r2-nodlss5: the system's by full path (a game folder's d3d11.dll of another program must not stand in for it).
    if (const HMODULE d3d = d3ds::SystemD3d11()) {
      const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(d3d);
      const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const uint8_t*>(d3d) + dos->e_lfanew);
      hi = reinterpret_cast<uintptr_t>(d3d) + nt->OptionalHeader.SizeOfImage;
      lo = reinterpret_cast<uintptr_t>(d3d);
    }
  }
  const uintptr_t a = reinterpret_cast<uintptr_t>(p);
  // f7 [D3D] SubmitThread: the private table's stubs stand for d3d11's entries (hooks sit on top of them)
  return (lo && a >= lo && a < hi) || d3dsub::IsBase(p);
}
const bool g_inD3d11Registered = (d3ds::g_inD3d11 = &InD3d11, true);  // F1 (d3dstate.h AdoptableOrig)
void ArmTpExtendedD3d11Only(void** vt) {
  for (int k = kTpBasic; k < kTpCount; ++k) {
    if (g_tpArmed[k] || !TpSlotFree(vt, k)) continue;  // d3d11's own entry only (R48: counted)
    g_tpOrig[k] = vt[g_tpSlot[k]];
    FdWriteSlot(&vt[g_tpSlot[k]], TogglePointHook(k));
    g_tpArmed[k] = true;
    g_tpAddedExt = true;
  }
}
// [Color] StarSize: the geometry stage's setters into the star pass's arm, whoever's it is; out again at the pass end (DisarmOmEntries too,
// when it comes first). True when GSSetShader is our hook's.
uint32_t g_tpAddedGs = 0;  // the points added, bits of TogglePoint
bool ArmTpGs(void** vt) {
  for (int k : {kTpGSSetShader, kTpGSSetCB, kTpGSSetCB1, kTpGSSetSRV}) {
    if (g_tpArmed[k] || !TpSlotFree(vt, k)) continue;
    g_tpOrig[k] = vt[g_tpSlot[k]];
    FdWriteSlot(&vt[g_tpSlot[k]], TogglePointHook(k));
    g_tpArmed[k] = true;
    g_tpAddedGs |= 1u << k;
  }
  return g_tpArmed[kTpGSSetShader];
}
void DisarmTpGs(void** vt) {
  for (int k = 0; k < kTpCount; ++k) {
    if (!(g_tpAddedGs >> k & 1) || !g_tpArmed[k]) continue;
    if (vt && vt[g_tpSlot[k]] == TogglePointHook(k)) FdWriteSlot(&vt[g_tpSlot[k]], g_tpOrig[k]);
    g_tpArmed[k] = false;
  }
  g_tpAddedGs = 0;
}
// R32's Unmap toggle point into another feature's arm while a cockpit pass is nested in it (the cpu path's
// observer reads a mapped effect buffer at its Unmap); out again at the nested pass's end.
void ArmTpUnmap(void** vt) {
  if (!vt || g_tpArmed[kTpUnmap] || !TpSlotFree(vt, kTpUnmap)) return;  // R48: not over a hook of ours
  g_under[kUnTp + kTpUnmap].Take(vt[g_tpSlot[kTpUnmap]]);
  g_tpOrig[kTpUnmap] = vt[g_tpSlot[kTpUnmap]];
  FdWriteSlot(&vt[g_tpSlot[kTpUnmap]], TogglePointHook(kTpUnmap));
  g_tpArmed[kTpUnmap] = true;
  g_tpAddedUnmap = true;
}
void DisarmTpUnmap(void** vt) {
  if (!g_tpAddedUnmap) return;
  g_tpAddedUnmap = false;
  if (g_tpArmed[kTpUnmap] && vt && vt[g_tpSlot[kTpUnmap]] == TogglePointHook(kTpUnmap))
    FdWriteSlot(&vt[g_tpSlot[kTpUnmap]], g_tpOrig[kTpUnmap]);
  if (g_tpArmed[kTpUnmap]) g_tpOrig[kTpUnmap] = g_under[kUnTp + kTpUnmap].Rest(g_tpOrig[kTpUnmap]);
  g_tpArmed[kTpUnmap] = false;
}
void DisarmTpExtended(void** vt) {
  if (!g_tpAddedExt) return;
  g_tpAddedExt = false;
  for (int k = kTpBasic; k < kTpCount; ++k) {
    if (g_tpArmed[k] && vt && vt[g_tpSlot[k]] == TogglePointHook(k)) FdWriteSlot(&vt[g_tpSlot[k]], g_tpOrig[k]);
    g_tpArmed[k] = false;
  }
}
// True when OMSetRenderTargets was still ours (the others are put back when ours).
bool DisarmOmEntries(void** vt) {
  bool missed = false;
  if (vt[g_omSlot] == reinterpret_cast<void*>(&OmHook))
    FdWriteSlot(&vt[g_omSlot], reinterpret_cast<void*>(g_omOrig));
  else
    missed = true;
  if (vt[g_omUavSlot] == reinterpret_cast<void*>(&OmUavHook))
    FdWriteSlot(&vt[g_omUavSlot], reinterpret_cast<void*>(g_omUavOrig));
  if (vt[g_vpSlot] == reinterpret_cast<void*>(&VpHook))
    FdWriteSlot(&vt[g_vpSlot], reinterpret_cast<void*>(g_vpOrig));
  for (int k = 0; k < kTpCount; ++k) {
    if (g_tpArmed[k] && vt[g_tpSlot[k]] == TogglePointHook(k))
      FdWriteSlot(&vt[g_tpSlot[k]], g_tpOrig[k]);
    if (g_tpArmed[k] && k < kTpBasic) g_tpOrig[k] = g_under[kUnTp + k].Rest(g_tpOrig[k]);
    g_tpArmed[k] = false;
  }
  g_omOrig = reinterpret_cast<OmFn>(g_under[kUnOm].Rest(reinterpret_cast<void*>(g_omOrig)));
  g_omUavOrig = reinterpret_cast<OmUavFn>(g_under[kUnOmUav].Rest(reinterpret_cast<void*>(g_omUavOrig)));
  g_vpOrig = reinterpret_cast<VpFn>(g_under[kUnVp].Rest(reinterpret_cast<void*>(g_vpOrig)));
  g_tpAddedExt = false;
  g_tpAddedUnmap = false;
  g_tpAddedGs = 0;
  return !missed;
}

// True when this call armed (false: no context, foreign hooks, unknown slots,
// or an arm is held already, by the caller's own feature or another one).
bool ArmOm(bool overlay = false) {
  State& s = g_s;
  if (!s.ctx || g_armTable || g_fault.Stopped() || g_cycleLatched.load(std::memory_order_relaxed)) return false;
  // The D3D meter re-arms OMSetRenderTargets* itself (ForeignTableHooks; gpu_dedup.h did too until R107):
  // no in-pass arm while it holds the table.
  if (d3ds::g_vtblCount.load(std::memory_order_relaxed) > 0) {
    g_omSkipForeign++;
    return false;
  }
  // r2-nodlss5: a table in d3d11's first-call state is re-validated before any entry of this arm is written.
  if (GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed)) RevalidateTable(s.ctx);
  void** vt = *reinterpret_cast<void***>(s.ctx);
  if (!ArmOmEntries(vt)) return false;
  g_armTable = vt;
  g_omCapture = true;
  // Far depth / cockpit ipd: the cPerView uploads, only while something uses them.
  g_usArmed = false;
  const bool wantUs = !overlay && (fdexport::WantUploads() || ckipd::WantUploads());
  if (wantUs && ForeignTableHooks()) fdexport::g_usSkipForeign++;
  if (wantUs && !ForeignTableHooks() && UsSlots()) ArmUsEntries(vt);
  return true;
}

void DisarmUsOnly();
void DisarmOm() {
  if (g_usOnlyArm) {
    // The forward cockpit pass's own arm: closed at that pass's end
    // (CockpitIpdBoundary), never by another feature's pass end. With no
    // cockpit pass open (uninstall, an end that never came) it goes here.
    if (ckipd::PassOpen()) return;
    return DisarmUsOnly();
  }
  void** vt = g_armTable;
  if (!vt) return;
  if (g_fwdNested && g_usArmed && ckipd::PassOpen()) {
    // The feature whose arm a forward cockpit pass nested in ends first: the
    // arm passes to the forward pass (upload entries kept; OM / viewport kept
    // for the re-arm only; draws out). Its end removes it (DisarmUsOnly).
    DisarmDraws();
    g_ovlAddedDraws = false;
    g_omCapture = false;
    g_usOnlyOm = true;
    g_usOnlyArm = true;
    g_fwdNested = g_fwdAddedUs = false;
    g_ovRtv = nullptr;
    ckipd::g_st.fwdHandover++;
    return;
  }
  g_fwdNested = g_fwdAddedUs = false;
  DisarmDraws();
  const bool missed = !DisarmOmEntries(vt);
  if (missed) fdexport::g_omLost++;
  g_lastUsOk = false;
  if (g_usArmed) g_lastUsOk = DisarmUsEntries(vt);
  if (missed && !g_seqN) g_armMissed++;
  g_lastArmOk = !missed;
  g_armTable = nullptr;
  g_ovRtv = nullptr;
  g_ckLightArm = false;
}

// Cockpit ipd: a pass whose cPerView uploads are wanted without the OM /
// viewport capture (TransparentCockpitPass, watched cockpit passes). Never
// with another module's hooks in the table.
//  - No arm held: its own arm. The upload entries, and the OM / viewport
//    entries only as re-arm points (g_omCapture false: nothing captured).
//    d3d11 switches the update entries after a Flush / ExecuteCommandList
//    (UsRearm); an uploads-only arm with no other entry of ours could only
//    re-arm after an upload it saw, so a switch between the pass begin and
//    the binder's first cPerView upload sent that upload past us (live
//    2026-10-13: 17 of 20776 forward passes, logged "not armed" by a
//    classification slip in PassEnd; the counters showed the arm itself never
//    failed). DCS binds the pass's frame buffer and viewport before its draws,
//    so the OM / viewport hooks put the upload entries back before the upload.
//  - Another feature's in-pass arm held (far depth HDR / overlay arm, the
//    overlay trace, the verify trace; all ArmOm, same table): nested. Its
//    upload entries are shared (or added when it has none, and removed again
//    at the forward pass end); if that feature's pass ends first, the arm
//    passes to the forward pass (DisarmOm), so neither end cuts the other's
//    entries.
// draws: the draw entries too (own arm only; unused today).
bool ArmUsOnly(bool draws = false) {
  State& s = g_s;
  if (!s.ctx || g_usOnlyArm || g_fwdNested || g_fault.Stopped()) return false;
  if (ForeignTableHooks()) {
    fdexport::g_usSkipForeign++;
    return false;
  }
  if (!UsSlots()) return false;
  void** vt = *reinterpret_cast<void***>(s.ctx);
  if (g_armTable) {
    if (draws || g_armTable != vt) return false;
    if (g_usArmed) {
      UsRearm();
    } else {
      if (!ArmUsEntries(vt)) return false;
      g_fwdAddedUs = true;
    }
    ArmTpUnmap(vt);  // R32: the cockpit pass's own toggle point in the shared arm (out again at its end)
    g_fwdNested = true;
    ckipd::g_st.fwdNested++;
    return true;
  }
  if (!ArmUsEntries(vt)) return false;
  g_armTable = vt;
  g_tpExtended = draws;  // an overlay pass's own arm: its state-call toggle points too
  g_tpCk = true;         // cockpit ipd's own arm: R32's Unmap point too
  g_usOnlyOm = ArmOmEntries(vt);
  g_tpExtended = false;
  g_tpCk = false;
  g_omCapture = false;
  if (draws) ArmDraws();  // before g_usOnlyArm: ArmDraws refuses the forward arm to other callers
  g_usOnlyArm = true;
  return true;
}
// The forward cockpit pass's end (and the uninstall through DisarmOm): its own
// arm out, or its share of another feature's arm.
void DisarmUsOnly() {
  if (g_fwdNested) {
    g_fwdNested = false;
    if (g_ovlAddedDraws) DisarmDraws();  // added for a nested overlay pass: the outer arm had none
    g_ovlAddedDraws = false;
    void** vt = g_armTable;
    DisarmTpExtended(vt);
    DisarmTpUnmap(vt);
    if (g_fwdAddedUs && g_usArmed && vt) DisarmUsEntries(vt);  // the outer arm had no upload entries
    g_fwdAddedUs = false;
    return;
  }
  if (!g_usOnlyArm) return;
  g_usOnlyArm = false;
  g_omCapture = true;
  void** vt = g_armTable;
  if (!vt) {
    g_usOnlyOm = false;
    return;
  }
  DisarmDraws();
  if (g_usOnlyOm) DisarmOmEntries(vt);
  g_usOnlyOm = false;
  if (g_usArmed) DisarmUsEntries(vt);
  g_armTable = nullptr;
  g_ovRtv = nullptr;
}

// Captures the G-buffer's depth target (bound inside the pass), viewport and
// cPerView at a GBufferPass end.
bool CaptureRun(Run& r) {
  State& s = g_s;
  ID3D11DeviceContext* c = s.ctx;
  ID3D11DepthStencilView* dsv = g_passDsv;  // reference moves to the run
  g_passDsv = nullptr;
  if (dsv) g_passDsvSeen++;
  if (!dsv) return false;
  r.dsv = dsv;
  D3D11_DEPTH_STENCIL_VIEW_DESC dd{};
  dsv->GetDesc(&dd);
  ID3D11Resource* res = nullptr;
  dsv->GetResource(&res);
  r.tex = res;
  if (res) res->Release();  // dsv keeps it alive
  r.variant = -1;
  switch (dd.ViewDimension) {
    case D3D11_DSV_DIMENSION_TEXTURE2D: r.variant = 0; break;
    case D3D11_DSV_DIMENSION_TEXTURE2DARRAY: r.variant = 1; r.slice = dd.Texture2DArray.FirstArraySlice; break;
    case D3D11_DSV_DIMENSION_TEXTURE2DMS: r.variant = 2; break;
    case D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY: r.variant = 3; r.slice = dd.Texture2DMSArray.FirstArraySlice; break;
    default: break;
  }
  if (r.variant == 1 && dd.Texture2DArray.MipSlice != 0) r.variant = -1;
  if (r.variant == 0 && dd.Texture2D.MipSlice != 0) r.variant = -1;
  ID3D11Texture2D* t = nullptr;
  if (res && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
    D3D11_TEXTURE2D_DESC td{};
    t->GetDesc(&td);
    t->Release();
    r.texFmt = td.Format;
    r.rawFmt = td.Format;
    r.mipLevels = td.MipLevels ? td.MipLevels : 1;
    r.texW = td.Width;
    r.texH = td.Height;
    if (!(td.BindFlags & D3D11_BIND_SHADER_RESOURCE)) r.texFmt = DXGI_FORMAT_UNKNOWN;
  }
  // The viewport set with the G-buffer's DSV; else the whole texture.
  r.vp = g_passVp;
  if (r.vp.Width <= 0 || r.vp.Height <= 0 || r.vp.TopLeftX + r.vp.Width > r.texW + 0.5f ||
      r.vp.TopLeftY + r.vp.Height > r.texH + 0.5f)
    r.vp = D3D11_VIEWPORT{0, 0, static_cast<float>(r.texW), static_cast<float>(r.texH), 0, 1};
  ID3D11Buffer* cb = nullptr;
  UINT first = 0, num = 0;
  if (s.ctx1) {
    s.ctx1->VSGetConstantBuffers1(7, 1, &cb, &first, &num);
    if (!cb) s.ctx1->PSGetConstantBuffers1(7, 1, &cb, &first, &num);
  } else {
    c->VSGetConstantBuffers(7, 1, &cb);
    if (!cb) c->PSGetConstantBuffers(7, 1, &cb);
    num = 4096;
  }
  r.cb = cb;
  r.cbFirst = first;
  r.cbNum = num;
  // Far depth: this pass's matrices on the CPU (far_depth.h 3).
  // The OM entries must have held (the DSV and viewport are this pass's); the
  // upload entries need not: cpuProj requires this pass's upload, and every
  // upload of a view's cPerView in one pass carries the same gViewInv/gProj.
  r.armOk = g_lastArmOk;
  UINT cbBytes = 0;  // R71: a whole-buffer binding's span (gOrigin at byte 0x610 is read only inside it)
  if (cb && fdexport::WantUploads()) {
    D3D11_BUFFER_DESC bd{};
    cb->GetDesc(&bd);
    cbBytes = bd.ByteWidth;
  }
  r.cpuProj = fdexport::WantUploads() &&
              fdexport::TakeProj(cb, first, num, r.proj, r.viewInv, r.origin, &r.originOk, cbBytes);
  ID3D11DepthStencilState* dss = nullptr;
  UINT ref = 0;
  c->OMGetDepthStencilState(&dss, &ref);
  if (dss) {
    D3D11_DEPTH_STENCIL_DESC d{};
    dss->GetDesc(&d);
    r.depthFunc = d.DepthFunc;
    dss->Release();
  }
  r.open = true;
  return true;
}

bool SameTarget(const Run& a, ID3D11Resource* tex, UINT slice, const D3D11_VIEWPORT& vp) {
  return a.tex == tex && a.slice == slice && a.vp.TopLeftX == vp.TopLeftX && a.vp.TopLeftY == vp.TopLeftY &&
         a.vp.Width == vp.Width && a.vp.Height == vp.Height;
}

bool CbBigEnough(const Run& r) {
  if (!r.cb) return false;
  D3D11_BUFFER_DESC d{};
  r.cb->GetDesc(&d);
  if (!(d.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) return false;
  const bool offsets = !(r.cbFirst == 0 && (r.cbNum == 4096 || r.cbNum == 0));
  if (!offsets) return d.ByteWidth >= 384;
  return r.cbNum >= 24 && (static_cast<uint64_t>(r.cbFirst) + 24) * 16 <= d.ByteWidth;
}

// Queues a frame that cannot be sampled (valid = 0), in order.
void QueueInvalid(const GazeOut* g, uint32_t view, bool focus) {
  State& s = g_s;
  if (s.count == 3) {
    g_ringFull++;
    return;
  }
  Slot& sl = s.ring[(s.head + s.count) % 3];
  sl.busy = true;
  sl.gpu = false;
  sl.frame = s.frame;
  sl.gaze = g ? *g : GazeOut{};
  sl.view = view;
  sl.wantFocus = focus;
  sl.periphery = s.periphery;
  sl.afterWater = false;
  sl.coneDeg = kConeDeg;
  sl.ringDeg = kRingDeg;
  ++s.count;
}

// Reads GazeOut; false = no usable gaze (counted).
bool ReadGaze(GazeOut& g) {
  State& s = g_s;
  void* v = g_gazeView.load();
  // Test writer: only while nobody else writes the block. Once a seq we did
  // not write appears (the pupil shift layer started after we created the
  // block), our writes stop for good and its records are read.
  if (g_testGaze.load() && v && g_gazeOwned && !g_testWriterYielded.load()) {
    const uint64_t cur = *static_cast<const volatile uint64_t*>(v);
    if (g_testWriterSeq != 0 && cur != g_testWriterSeq) {
      g_testWriterYielded = true;
      Log("fixation depth: another writer updates %ls (seq %llu, ours %llu): test gaze writes stopped",
          GazeName().c_str(), static_cast<unsigned long long>(cur), static_cast<unsigned long long>(g_testWriterSeq));
    }
  }
  if (g_testGaze.load() && v && g_gazeOwned && !g_testWriterYielded.load()) {
    GazeOut t{};
    t.displayTime = 0;
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    t.displayTime = q.QuadPart;
    t.flags = kGazeValid;
    t.viewCount = 4;
    for (int i = 0; i < 4; ++i) {
      t.gazeTan[i][0] = g_testGx.load();
      t.gazeTan[i][1] = g_testGy.load();
    }
    const float def[4] = {-0.6f, 0.6f, 0.6f, -0.6f};
    for (int i = 0; i < 4; ++i)
      for (int k = 0; k < 4; ++k) t.fovTan[i][k] = g_haveDcsFov[i].load() ? g_dcsFov[i][k].load() : def[k];
    t.vergenceM = -1;
    SeqWrite(v, t);
    g_testWriterSeq = *static_cast<const volatile uint64_t*>(v);
  }
  if (!v) {
    g_noGaze++;
    return false;
  }
  if (!SeqRead(v, g)) {
    g_noGaze++;
    return false;
  }
  if (g.seq != s.lastGazeSeq) {
    s.lastGazeSeq = g.seq;
    s.gazeSeqFrame = s.frame;
  } else if (s.frame - s.gazeSeqFrame > 30) {
    g_staleGaze++;
    return false;
  }
  if (!(g.flags & kGazeValid) || g.viewCount < 1) {
    g_noGaze++;
    return false;
  }
  return true;
}

// Saved CS/OM state.
struct Saved {
  ID3D11ComputeShader* cs = nullptr;
  ID3D11ClassInstance* inst[256] = {};
  UINT nInst = 256;
  ID3D11Buffer* cb[2] = {};
  UINT cbFirst[2] = {}, cbNum[2] = {};
  bool cbOffsets = false;
  ID3D11ShaderResourceView* srv[2] = {};
  ID3D11UnorderedAccessView* uav = nullptr;
  bool om = false;
  ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
  ID3D11DepthStencilView* dsv = nullptr;
};

void SaveState(ID3D11DeviceContext* c, ID3D11DeviceContext1* c1, Saved& sv) {
  c->CSGetShader(&sv.cs, sv.inst, &sv.nInst);
  if (c1) {
    c1->CSGetConstantBuffers1(0, 2, sv.cb, sv.cbFirst, sv.cbNum);
    for (int i = 0; i < 2; ++i)
      if (sv.cb[i] && !(sv.cbFirst[i] == 0 && (sv.cbNum[i] == 4096 || sv.cbNum[i] == 0))) sv.cbOffsets = true;
  } else {
    c->CSGetConstantBuffers(0, 2, sv.cb);
  }
  c->CSGetShaderResources(0, 2, sv.srv);
  c->CSGetUnorderedAccessViews(0, 1, &sv.uav);
}

void RestoreState(ID3D11DeviceContext* c, ID3D11DeviceContext1* c1, Saved& sv) {
  const UINT keep = static_cast<UINT>(-1);
  c->CSSetUnorderedAccessViews(0, 1, &sv.uav, &keep);
  c->CSSetShaderResources(0, 2, sv.srv);
  if (sv.cbOffsets && c1)
    c1->CSSetConstantBuffers1(0, 2, sv.cb, sv.cbFirst, sv.cbNum);
  else
    c->CSSetConstantBuffers(0, 2, sv.cb);
  c->CSSetShader(sv.cs, sv.nInst ? sv.inst : nullptr, sv.nInst);
  if (sv.om) {
    UINT n = 0;
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
      if (sv.rtv[i]) n = i + 1;
    c->OMSetRenderTargetsAndUnorderedAccessViews(n, sv.rtv, sv.dsv, 0, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr,
                                                 nullptr);
  }
  if (sv.cs) sv.cs->Release();
  for (UINT i = 0; i < sv.nInst && i < 256; ++i)
    if (sv.inst[i]) sv.inst[i]->Release();
  for (auto* b : sv.cb)
    if (b) b->Release();
  for (auto* v : sv.srv)
    if (v) v->Release();
  if (sv.uav) sv.uav->Release();
  for (auto* r : sv.rtv)
    if (r) r->Release();
  if (sv.dsv) sv.dsv->Release();
}

// Runs one of our compute shaders on DCS's context: our parameters as b0,
// the run's cPerView as b1 (with its *1 range), `srvs` as t0-t1, `uav` as
// u0. Every binding touched is saved before and put back after (see 5).
// R69: uav1 (optional) is bound as u1 too; DCS's CS UAV 1 is saved and put back exactly.
// R70: srv2 (optional) is bound as t2 too; DCS's CS SRV 2 is saved and put back exactly.
// uav2 (motion contract revision 4: the depth plane) binds u0-u2 (u1 null without uav1); every extra slot is put back.
void RunCs(const Run& r, ID3D11Buffer* params, ID3D11ComputeShader* cs, ID3D11ShaderResourceView* const* srvs,
           ID3D11UnorderedAccessView* uav, UINT groupsX, UINT groupsY, ID3D11UnorderedAccessView* uav1 = nullptr,
           ID3D11ShaderResourceView* srv2 = nullptr, ID3D11UnorderedAccessView* uav2 = nullptr) {
  State& s = g_s;
  ID3D11DeviceContext* c = s.ctx;
  Saved sv;
  SaveState(c, s.ctx1, sv);
  const UINT extraU = uav2 ? 2u : uav1 ? 1u : 0u;  // UAV slots 1.. bound besides u0
  ID3D11UnorderedAccessView* savedU[2] = {};
  if (extraU) c->CSGetUnorderedAccessViews(1, extraU, savedU);
  ID3D11ShaderResourceView* savedT2 = nullptr;
  if (srv2) c->CSGetShaderResources(2, 1, &savedT2);
  // DCS's DSV on the sampled texture would make d3d11 null our SRV: unbind
  // the output targets for the dispatch (OM UAVs kept), put them back after.
  {
    ID3D11DepthStencilView* cur = nullptr;
    ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, &cur);
    bool conflict = false;
    if (cur) {
      ID3D11Resource* res = nullptr;
      cur->GetResource(&res);
      conflict = res == r.tex;
      if (res) res->Release();
    }
    if (conflict) {
      sv.om = true;
      memcpy(sv.rtv, rtv, sizeof(rtv));
      sv.dsv = cur;
      c->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr,
                                                   nullptr);
      g_omUnbinds++;
    } else {
      for (auto* v : rtv)
        if (v) v->Release();
      if (cur) cur->Release();
    }
  }
  ID3D11Buffer* cbs[2] = {params, r.cb};
  const bool cbOffsets = !(r.cbFirst == 0 && (r.cbNum == 4096 || r.cbNum == 0));
  if (cbOffsets && s.ctx1) {
    UINT first[2] = {0, r.cbFirst}, num[2] = {16, r.cbNum};
    s.ctx1->CSSetConstantBuffers1(0, 2, cbs, first, num);
  } else {
    c->CSSetConstantBuffers(0, 2, cbs);
  }
  c->CSSetShader(cs, nullptr, 0);
  c->CSSetShaderResources(0, 2, srvs);
  if (srv2) c->CSSetShaderResources(2, 1, &srv2);
  const UINT keep = static_cast<UINT>(-1);
  {
    ID3D11UnorderedAccessView* all[3] = {uav, uav1, uav2};
    const UINT keep3[3] = {keep, keep, keep};
    c->CSSetUnorderedAccessViews(0, 1 + extraU, all, keep3);
  }
  c->Dispatch(groupsX, groupsY, 1);
  ID3D11ShaderResourceView* nullSrv[2] = {};
  c->CSSetShaderResources(0, 2, nullSrv);  // before OM restore re-binds the DSV
  if (extraU) {
    const UINT keep2[2] = {keep, keep};
    c->CSSetUnorderedAccessViews(1, extraU, savedU, keep2);
    for (ID3D11UnorderedAccessView* u : savedU)
      if (u) u->Release();
  }
  if (srv2) {
    c->CSSetShaderResources(2, 1, &savedT2);
    if (savedT2) savedT2->Release();
  }
  RestoreState(c, s.ctx1, sv);
}

// Verify mode: the bindings we touch, read before and after our work on
// DCS's context (pointers and *1 offsets; no references kept).
struct Bind {
  void* p[24] = {};
  UINT u[8] = {};
  bool operator==(const Bind& o) const { return !memcmp(p, o.p, sizeof(p)) && !memcmp(u, o.u, sizeof(u)); }
};
std::atomic<uint64_t> g_stateChecks{0}, g_stateDiffs{0};
Bind ReadBind(ID3D11DeviceContext* c, ID3D11DeviceContext1* c1) {
  Bind b;
  int n = 0;
  auto put = [&](IUnknown* x) {
    b.p[n++] = x;
    if (x) x->Release();
  };
  ID3D11ComputeShader* cs = nullptr;
  c->CSGetShader(&cs, nullptr, nullptr);
  put(cs);
  ID3D11ShaderResourceView* srv[3] = {};  // t2: the motion copy's MV target (R70)
  c->CSGetShaderResources(0, 3, srv);
  put(srv[0]), put(srv[1]), put(srv[2]);
  ID3D11UnorderedAccessView* uav[3] = {};  // u2: the motion copy's depth plane (revision 4)
  c->CSGetUnorderedAccessViews(0, 3, uav);
  put(uav[0]), put(uav[1]), put(uav[2]);
  ID3D11Buffer* cb[3] = {};
  if (c1)
    c1->CSGetConstantBuffers1(0, 3, cb, b.u, b.u + 3);
  else
    c->CSGetConstantBuffers(0, 3, cb);
  put(cb[0]), put(cb[1]), put(cb[2]);
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  c->OMGetRenderTargets(8, rtv, &dsv);
  for (auto* r : rtv) put(r);
  put(dsv);
  return b;
}

// The dispatch on DCS's context: window of `run` around gaze (gx, gy).
// Returns false (nothing queued on the GPU, state untouched) on any setup
// failure.
bool Dispatch(const Run& r, Slot& sl) {
  State& s = g_s;
  ID3D11DeviceContext* c = s.ctx;
  const SrvEntry* se = FindSrv(r);
  if (!se) {
    g_noSrv++;
    return false;
  }
  ID3D11ShaderResourceView* srvs[2] = {se->srv, se->stencil};
  D3D11_MAPPED_SUBRESOURCE m{};
  if (FAILED(c->Map(s.params, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
  Params p{};
  p.gaze[0] = static_cast<float>(sl.gx);
  p.gaze[1] = static_cast<float>(sl.gy);
  p.vpOrg[0] = r.vp.TopLeftX;
  p.vpOrg[1] = r.vp.TopLeftY;
  p.vpSize[0] = r.vp.Width;
  p.vpSize[1] = r.vp.Height;
  p.tex[0] = static_cast<int32_t>(r.texW);
  p.tex[1] = static_cast<int32_t>(r.texH);
  p.slice = 0;  // the SRV covers only the DSV's slice
  p.stride = sl.stride;
  p.half = sl.half;
  p.G = sl.G;
  memcpy(m.pData, &p, sizeof(p));
  c->Unmap(s.params, 0);

  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  const bool tm = qvcost::On();  // [Log] CostTiming: the dispatch's GPU timestamps (cost line only)
  if (tm && sl.dj) c->Begin(sl.dj);
  if (tm && sl.ts0) c->End(sl.ts0);
  RunCs(r, s.params, s.cs[r.variant], srvs, s.uav, static_cast<UINT>((sl.G + 7) / 8),
        static_cast<UINT>((sl.G + 7) / 8));
  D3D11_BOX box{0, 0, 0, static_cast<UINT>((kHeader + 2 * sl.G * sl.G) * 4), 1, 1};
  c->CopySubresourceRegion(sl.staging, 0, 0, 0, 0, s.out, 0, &box);
  if (tm && sl.ts1) c->End(sl.ts1);
  if (tm && sl.dj) c->End(sl.dj);
  sl.timed = tm && sl.ts0 && sl.ts1 && sl.dj;
  if (check) {
    g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) g_stateDiffs++;
  }
  return true;
}

#include "cockpit_mask.h"  // R65: [Perception] CockpitMaskExport (per-view cockpit mask for a frame-generation layer)

// #64 round 5 (declared above ProcessJob): the last kLocatedLook records of the cockpit mask's xrLocateViews ring.
constexpr int kLocatedLook = 8;
int LocatedViewHasFov(uint32_t view, const double dcs[4], int convention) {
  namespace ct = cmask::ctime;
  if (view > 3) return -1;
  ct::Rec recs[kLocatedLook];
  int n = 0;
  AcquireSRWLockShared(&ct::g_lock);
  const uint32_t total = ct::g_ringN;
  for (uint32_t i = 0; i < static_cast<uint32_t>(kLocatedLook) && i < total; ++i)
    recs[n++] = ct::g_ring[(total - 1 - i) % ct::kRing];
  ReleaseSRWLockShared(&ct::g_lock);
  LARGE_INTEGER now, freq;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&freq);
  int seen = 0;
  for (int i = 0; i < n; ++i) {
    // (calls of the last half second only: the ring keeps old records while the hook does not record)
    if (!recs[i].q0 || recs[i].rc < 0 || recs[i].vn <= view || now.QuadPart - recs[i].q0 > freq.QuadPart / 2) continue;
    ++seen;
    if (FovEqualsLocated(dcs, recs[i].vfov[view], convention)) return 1;
  }
  return seen ? 0 : -1;
}

// Debug (with a dump request): the whole depth texture copied and read back
// right away (one stall), to check the shader's samples against the truth.
void DebugWholeTexture(const Run& r) {
  State& s = g_s;
  ID3D11Texture2D* t = nullptr;
  if (FAILED(r.tex->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || !t) return;
  D3D11_TEXTURE2D_DESC d{};
  t->GetDesc(&d);
  d.Usage = D3D11_USAGE_STAGING;
  d.BindFlags = 0;
  d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  d.MiscFlags = 0;
  ID3D11Texture2D* st = nullptr;
  if (SUCCEEDED(s.dev->CreateTexture2D(&d, nullptr, &st)) && st) {
    s.ctx->CopyResource(st, t);
    D3D11_MAPPED_SUBRESOURCE m{};
    const UINT sub = D3D11CalcSubresource(0, r.slice, d.MipLevels);
    if (SUCCEEDED(s.ctx->Map(st, sub, D3D11_MAP_READ, 0, &m))) {
      uint64_t nonzero = 0;
      uint32_t lo = 0xffffffff, hi = 0;
      for (UINT y = 0; y < d.Height; ++y) {
        const uint32_t* row = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(m.pData) + y * m.RowPitch);
        for (UINT x = 0; x < d.Width; ++x) {
          const uint32_t v = d.Format == DXGI_FORMAT_R32G8X24_TYPELESS ? row[x * 2] : row[x];
          const uint32_t depthBits = d.Format == DXGI_FORMAT_R24G8_TYPELESS ? (v & 0xffffff) : v;
          nonzero += depthBits != 0;
          lo = std::min(lo, depthBits);
          hi = std::max(hi, depthBits);
        }
      }
      s.ctx->Unmap(st, sub);
      Log("fixation depth: debug copy of the depth target %ux%u fmt %u: %llu of %u texels non-zero, depth bits "
          "0x%x..0x%x",
          d.Width, d.Height, static_cast<unsigned>(d.Format), static_cast<unsigned long long>(nonzero),
          d.Width * d.Height, lo, hi);
    }
    st->Release();
  }
  t->Release();
}

// Samples the closed run (the frame's target).
// The frame's sampling decision, taken once (at its first G-buffer run, so
// before the periphery views render): the newest gaze, the GazeOut view to
// sample (2 = left focus with four views, else 0) and the periphery
// fallback: when the 1° cone around the gaze is not inside the left focus
// view's FOV (GazeOut's fovTan when sane, else DCS's own from an earlier
// readback), the left periphery view (0) is sampled instead.
void Decide() {
  State& s = g_s;
  if (s.decided) return;
  s.decided = true;
  s.haveGaze = ReadGaze(s.gaze);
  s.focus = s.haveGaze && s.gaze.viewCount >= 4;
  s.want = s.focus ? 2u : 0u;
  s.periphery = false;
  if (!s.focus || s.lastHmdCount < 4 || g_verify.load()) return;
  const GazeOut& g = s.gaze;
  float fov[4] = {g.fovTan[2][0], g.fovTan[2][1], g.fovTan[2][2], g.fovTan[2][3]};
  if (!(fov[1] > fov[0] && fov[2] > fov[3])) {
    const int hi = std::clamp(2 + g_hmdOffset.load(), 0, 7);
    if (!g_haveDcsFov[hi].load()) return;  // nothing to test against: focus
    for (int k = 0; k < 4; ++k) fov[k] = g_dcsFov[hi][k].load();
  }
  if (!ConeInside(fov, g.gazeTan[2][0], g.gazeTan[2][1], kConeDeg)) {
    s.want = 0;
    s.focus = false;
    s.periphery = true;
    g_periphFrames++;
  }
}

// Half the rendered eye distance for the cyclopean correction (g_eyeBoostView's comment): BoostOut's renderedIpdM when
// its display time is within 1 s of the gaze's (*src 1), else the dual camera's eye pair when fresh (*src 2), else 0
// (*src 0: no correction).
inline double CyclopeanHalfEye(const ckipd::psh::BoostOut* b, int64_t gazeTime, bool pairFresh,
                               const double eye[2][3], int* src) {
  *src = 0;
  if (b && gazeTime != 0 && b->displayTime != 0 && std::llabs(gazeTime - b->displayTime) < 1000000000ll &&
      b->renderedIpdM > 0.03f && b->renderedIpdM < 0.2f) {
    *src = 1;
    return 0.5 * b->renderedIpdM;
  }
  if (pairFresh) {
    double e2 = 0;
    for (int k = 0; k < 3; ++k) e2 += (eye[1][k] - eye[0][k]) * (eye[1][k] - eye[0][k]);
    const double d = std::sqrt(e2);
    if (d > 0.03 && d < 0.2) {
      *src = 2;
      return 0.5 * d;
    }
  }
  return 0;
}

void Sample(const Run& r, int rank, int w, int h, bool hmd, bool afterWater) {
  State& s = g_s;
  LARGE_INTEGER t0{}, t1{};
  const bool timed = qvcost::On();  // [Log] CostTiming: CPU time per sample (cost line only)
  if (timed) QueryPerformanceCounter(&t0);
  Decide();
  const GazeOut& g = s.gaze;
  const bool haveGaze = s.haveGaze;
  const uint32_t view = s.want;
  const bool focus = s.focus;
  if (!haveGaze) {
    QueueInvalid(nullptr, view, focus);
    return;
  }
  if (r.variant < 0 || !CbBigEnough(r)) {
    if (!CbBigEnough(r)) g_badCb++;
    QueueInvalid(&g, view, focus);
    return;
  }
  if (afterWater) g_afterWater++;
  if (s.count == 3) {
    g_ringFull++;
    return;
  }
  Slot& sl = s.ring[(s.head + s.count) % 3];
  sl.gaze = g;
  sl.view = view;
  sl.wantFocus = focus;
  sl.frame = s.frame;
  sl.rank = rank;
  sl.hmdMode = hmd;
  sl.afterWater = afterWater;
  sl.periphery = s.periphery;
  sl.w = w;
  sl.h = h;
  sl.gx = g.gazeTan[view][0];
  sl.gy = g.gazeTan[view][1];
  if (!(g.flags & kGazePerEye)) {  // one combined gaze: sample along the cyclopean ray (audit item 4)
    ckipd::psh::BoostOut b{};
    const void* bv = g_eyeBoostView.load(std::memory_order_relaxed);
    const bool haveBoost = bv && ckipd::psh::seqlock_read(static_cast<const ckipd::psh::BoostOut*>(bv), b, 3);
    int src = 0;
    const double halfEye = CyclopeanHalfEye(haveBoost ? &b : nullptr, g.displayTime, ckipd::DcsEyePairFresh(),
                                            ckipd::g_dcsEye, &src);
    (src == 1 ? g_cyclopeanFromBoost : src == 2 ? g_cyclopeanFromPair : g_cyclopeanNoEye)++;
    const double before = sl.gx;
    sl.gx = CyclopeanTanX(sl.gx, (view & 1u) == 0, halfEye, g_lastMedianM.load(std::memory_order_relaxed));
    if (sl.gx != before) g_cyclopeanSamples++;
  }
  sl.vp = Viewport{r.vp.TopLeftX, r.vp.TopLeftY, r.vp.Width, r.vp.Height, r.vp.MinDepth, r.vp.MaxDepth};
  // Pixels per tangent: DCS's own FOV from the last readback, else GazeOut's.
  double fl = g.fovTan[view][0], fr = g.fovTan[view][1], fu = g.fovTan[view][2], fdn = g.fovTan[view][3];
  if (g_haveDcsFov[rank & 7].load()) {
    fl = g_dcsFov[rank & 7][0];
    fr = g_dcsFov[rank & 7][1];
    fu = g_dcsFov[rank & 7][2];
    fdn = g_dcsFov[rank & 7][3];
  }
  double sx = fr - fl, sy = fu - fdn;
  if (!(sx > 0.05 && sx < 50)) sx = 1.25;
  if (!(sy > 0.05 && sy < 50)) sy = 1.25;
  // Cone and ring for this view's texel density (the periphery has about a
  // third of the focus density at DLSS render size).
  sl.coneDeg = ConeDegFor(std::min(r.vp.Width / sx, r.vp.Height / sy));
  sl.ringDeg = sl.coneDeg * (kRingDeg / kConeDeg);
  const Plan pl = PlanWindow(r.vp.Width / sx, r.vp.Height / sy, sl.gx, sl.gy, sl.ringDeg + 0.1);
  sl.G = pl.G;
  sl.half = pl.half;
  sl.stride = pl.stride;
  if (g_dumpWanted.load()) DebugWholeTexture(r);
  if (!Dispatch(r, sl)) {
    QueueInvalid(&g, view, focus);
    return;
  }
  sl.busy = true;
  sl.gpu = true;
  ++s.count;
  g_dispatches++;
  if (timed) {
    QueryPerformanceCounter(&t1);
    sl.cpuUs = (t1.QuadPart - t0.QuadPart) * g_qpcToUs;
  } else {
    sl.cpuUs = 0;
  }
}

// Maps the oldest slots (in order) with DO_NOT_WAIT.
void Poll() {
  State& s = g_s;
  while (s.count > 0) {
    Slot& sl = s.ring[s.head];
    Job j;
    j.meta = sl;
    j.meta.staging = nullptr;
    j.meta.ts0 = j.meta.ts1 = j.meta.dj = nullptr;
    j.latency = static_cast<double>(s.frame - sl.frame);
    if (sl.gpu) {
      if (s.frame - sl.frame < 2) break;
      D3D11_MAPPED_SUBRESOURCE m{};
      const HRESULT hr = s.ctx->Map(sl.staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
      if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
        g_mapLate++;
        break;
      }
      if (SUCCEEDED(hr)) {
        const size_t n = static_cast<size_t>(kHeader) + 2 * static_cast<size_t>(sl.G) * sl.G;
        const float* f = static_cast<const float*>(m.pData);
        j.data = TakeData();  // R91 (M4): a buffer of an earlier frame
        j.data.assign(f, f + n);
        s.ctx->Unmap(sl.staging, 0);
        j.gpu = true;
      }
      if (sl.timed) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
        UINT64 a = 0, b = 0;
        if (s.ctx->GetData(sl.dj, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && !dj.Disjoint &&
            dj.Frequency && s.ctx->GetData(sl.ts0, &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            s.ctx->GetData(sl.ts1, &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && b >= a)
          j.gpuUs = (b - a) * 1e6 / static_cast<double>(dj.Frequency);
      }
      if (qvcost::On()) {  // [Log] CostTiming: the sample's CPU time (cost line only)
        std::lock_guard<std::mutex> lock(g_statMutex);
        g_cpuUsSum += sl.cpuUs;
        g_cpuUsMax = std::max(g_cpuUsMax, sl.cpuUs);
        ++g_cpuN;
      }
    }
    sl.busy = false;
    sl.gpu = false;
    s.head = (s.head + 1) % 3;
    --s.count;
    PushJob(std::move(j));
  }
}

void PassName(void* pass, char* out, size_t cap) {
  out[0] = 0;
  __try {
    const uint8_t* b = static_cast<const uint8_t*>(pass);
    const uint64_t n = *reinterpret_cast<const uint64_t*>(b + 8);
    if (n > 0 && n < 40) {
      const size_t m = static_cast<size_t>(n) < cap - 1 ? static_cast<size_t>(n) : cap - 1;
      memcpy(out, b + 0x10, m);
      out[m] = 0;
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    out[0] = 0;
  }
}

void FlushPending(bool afterWater, bool seaEnd = false);
void FarCapture(const Run& r, int idx, bool seaEnd);

// R51 VrFx: keeps HMD view idx's run (references) and copies its gProj into the colour pass's state on the GPU.
void FxKeepRun(const Run& r, int idx) {
  if (idx < 0 || idx > 3) return;
  if (g_fxRunValid[idx]) ReleaseRun(g_fxRun[idx]);
  g_fxRun[idx] = r;
  if (r.dsv) r.dsv->AddRef();
  if (r.cb) r.cb->AddRef();
  g_fxRunValid[idx] = true;
  cpass::FxNoteProj(g_s.ctx, idx, r.cb, r.cbFirst);
}

// ---------------------------------------------------------------------------
// 0.7 three views ([Views] ThreeViews; three_views.h decides, tvc in views.inc holds the shared state): the periphery
// views' depth + stencil for Quad Views, which fills the right periphery from the left one where DCS drew neither the
// strip nor the cockpit. Render thread only. Per periphery view (HMD view 0 / 1 by the CopyToHMDPass ordinal, as Far
// depth's focus views): the G-buffer run is kept (TvKeepRun) and copied, whole subresource, into our texture BEFORE the
// view's transparent passes (DCS's transparent cockpit materials write COCKPIT into the stencil: the canopy glass would
// become cockpit), at its WaterSeaPass end or else at the next pass that could change the target (TvFlush). Pushed at
// once through Far depth's export (DcsVr_QuadViewsDepth, hmdView 0 / 1) under a generation of our own; the right view
// carries DCSVR_DEPTH_THREE_VIEWS while the strip is engaged and for kTvTail frames after (a frame culled at collect
// time may still be rendered after the disengage). Quad Views wants these views only when it can fill (bits 0 and 1 of
// DcsVr_QuadViewsDepthWanted, asked once per frame: tvc::g_layerMask); without them nothing is copied or pushed, and
// the worker never engages.
namespace tvexp {
constexpr int kTvTail = 6;
constexpr int kTvSlots = 2;
fdexport::Tex g_tex[2][kTvSlots], g_post[2][kTvSlots];  // pre / post TransparentCockpitPass copies
Run g_pend[2];
// The pre copy's descriptor and DCS's depth (held by the run's DSV) until the post copy: after the view's
// TransparentCockpitPass, else at the next pass that may reuse the target (pushed then, the post copy made there).
DcsVrDepthView g_desc[2];
Run g_postRun[2];
bool g_hasDesc[2] = {};
std::atomic<uint64_t> g_postCopies{0}, g_postFallback{0};
bool g_hasPend[2] = {};
uint32_t g_gen = 0x7e000001u;  // ours; DepthImport releases by generation, and the views 0 / 1 latches are ours alone
bool g_held = false;           // a generation of ours may be held by the layer
int g_tail = 0;                // frames the flag stays after a disengage
uint64_t g_lastFrame = ~0ull;
std::atomic<uint64_t> g_copies{0}, g_pushes{0}, g_accepted{0}, g_rejected{0}, g_flagged{0}, g_skipIdentity{0},
    g_skipFormat{0}, g_skipProj{0}, g_skipArm{0}, g_afterWater{0}, g_texCreates{0}, g_releases{0};
std::atomic<uint32_t> g_lastResult{0};
std::atomic<bool> g_loggedFirst{false};
// The right view's own frame was collected with the strip volume (tvc::g_patched moved since the last right capture):
// only then is it flagged for Quad Views and filled in the engine; a frame collected before an engage or after a
// disengage is DCS's complete view and stays as it is.
uint64_t g_patchedSeen = 0, g_culledFrame = ~0ull;
std::atomic<uint64_t> g_notCulled{0};
// A copy texture (re)made in this frame: nothing of this frame is pushed (Quad Views first sees a texture one frame
// after it was made and filled), counted.
uint64_t g_madeFrame = ~0ull;
std::atomic<uint64_t> g_deferredPushes{0}, g_idleReleases{0}, g_postSkipped{0};

bool Flag() { return tvc::g_engaged.load(std::memory_order_relaxed) || g_tail > 0; }

void ReleaseAll() {
  if (g_held) {
    fdexport::QvRelease(g_gen);
    g_held = false;
  }
  bool any = false;
  for (auto* ring : {&g_tex, &g_post})
    for (auto& v : *ring)
      for (fdexport::Tex& t : v) {
        if (t.t) t.t->Release(), any = true;
        t = fdexport::Tex{};
      }
  for (int i = 0; i < 2; ++i) {
    if (g_hasPend[i]) ReleaseRun(g_pend[i]), g_hasPend[i] = false;
    if (g_hasDesc[i]) ReleaseRun(g_postRun[i]), g_hasDesc[i] = false;
  }
  if (any) {
    g_releases++;
    g_gen = (g_gen + 2) | 1u;
  }
}

// Once per frame (OnBoundaryInner's first boundary of a frame): Quad Views' wanted mask, the flag's tail.
void FrameStart(uint64_t frame) {
  if (frame == g_lastFrame) return;
  g_lastFrame = frame;
  if (tvc::g_engaged.load(std::memory_order_relaxed))
    g_tail = kTvTail;
  else if (g_tail > 0)
    --g_tail;
  tvc::g_layerMask.store(fdexport::QvWanted(), std::memory_order_relaxed);
  // Idle: Quad Views drops its references to our copies, but the copies are kept (made once, remade only when DCS's
  // depth changes size or format; released with the device): a switch-on reuses textures the GPU is long done with.
  if (!tvc::g_engaged.load(std::memory_order_relaxed) && g_tail == 0 && (frame % 240) == 0 && g_held) {
    fdexport::QvRelease(g_gen);
    g_held = false;
    g_gen = (g_gen + 2) | 1u;
    g_idleReleases++;
  }
}

// Our copy texture t matching DCS's depth of run r (made or remade; a remake drops the layer's references first).
bool Ensure(fdexport::Tex& t, const Run& r) {
  State& s = g_s;
  if (t.t && t.fmt == r.rawFmt && t.w == r.texW && t.h == r.texH) return true;
  if (g_held) {  // the layer must not hold a texture of another size under the same generation
    fdexport::QvRelease(g_gen);
    g_held = false;
    g_gen = (g_gen + 2) | 1u;
  }
  if (t.t) t.t->Release();
  t = fdexport::Tex{};
  D3D11_TEXTURE2D_DESC d{};
  d.Width = r.texW;
  d.Height = r.texH;
  d.MipLevels = 1;
  d.ArraySize = 1;
  d.Format = r.rawFmt;
  d.SampleDesc.Count = 1;
  d.Usage = D3D11_USAGE_DEFAULT;
  d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  ID3D11Texture2D* nt = nullptr;
  if (!s.dev || FAILED(s.dev->CreateTexture2D(&d, nullptr, &nt)) || !nt) {
    g_skipFormat++;
    return false;
  }
  g_texCreates++;
  g_madeFrame = s.frame;
  t = fdexport::Tex{nt, r.rawFmt, r.texW, r.texH};
  return true;
}

void Capture(const Run& r, int idx, bool afterWater) {
  State& s = g_s;
  if (!s.ctx || !s.dev || !Flag() || (tvc::g_layerMask.load(std::memory_order_relaxed) & 3u) != 3u) return;
  if (!r.armOk) {
    g_skipArm++;
    return;
  }
  if (s.lastHmdCount != 4 || g_hmdOffset.load() != 0) {
    g_skipIdentity++;
    return;
  }
  if (r.variant < 0 || r.variant == 2 || r.variant == 3 || !fdexport::FormatOk(r.rawFmt) || !r.tex) {
    g_skipFormat++;
    return;
  }
  const Proj p = ParseProj(r.proj);
  if (!r.cpuProj || !p.ok) {
    g_skipProj++;
    return;
  }
  const int slot = static_cast<int>(s.frame % kTvSlots);
  fdexport::Tex& t = g_tex[idx][slot];
  if (!Ensure(t, r)) return;
  s.ctx->CopySubresourceRegion(t.t, 0, 0, 0, 0, r.tex, D3D11CalcSubresource(0, r.slice, r.mipLevels), nullptr);
  g_copies++;
  if (afterWater) g_afterWater++;
  fdexport::CaptureInfo ci;
  ci.hmdView = static_cast<uint32_t>(idx);
  ci.engineFrame = s.frame;
  ci.generation = g_gen;
  ci.format = r.rawFmt;
  ci.texture = t.t;
  ci.texW = r.texW;
  ci.texH = r.texH;
  ci.vp = r.vp;
  memcpy(ci.proj, r.proj, sizeof(ci.proj));
  memcpy(ci.viewInv, r.viewInv, sizeof(ci.viewInv));
  ci.viewInvValid = true;
  ci.afterWater = afterWater;
  ci.fallback = !afterWater;
  DcsVrDepthView d{};
  if (!fdexport::FillView(ci, d)) {
    g_skipProj++;
    return;
  }
  d.stripNdcX = static_cast<float>(tvc::g_stripNdc.load(std::memory_order_relaxed));
  if (idx == 1) {
    const uint64_t pc = tvc::g_patched.load(std::memory_order_relaxed);
    if (pc != g_patchedSeen) {
      d.flags |= DCSVR_DEPTH_THREE_VIEWS;
      g_culledFrame = s.frame;
    } else {
      g_notCulled++;
    }
    g_patchedSeen = pc;
  }
  if (g_hasDesc[idx]) ReleaseRun(g_postRun[idx]);
  g_desc[idx] = d;
  g_postRun[idx] = r;
  if (r.dsv) r.dsv->AddRef();
  if (r.cb) r.cb->AddRef();
  g_hasDesc[idx] = true;
}

// The post copy and the push of view idx (render thread): after its TransparentCockpitPass (post = true), or at a
// later point without one (the copy is made there all the same: what the target holds then).
void Post(int idx, bool afterTransparent) {
  if (!g_hasDesc[idx]) return;
  State& s = g_s;
  DcsVrDepthView d = g_desc[idx];
  const Run& r = g_postRun[idx];
  const int slot = static_cast<int>(s.frame % kTvSlots);
  fdexport::Tex& t = g_post[idx][slot];
  const bool noPost = (tvc::g_isolate.load(std::memory_order_relaxed) & 1u) != 0;  // [Views] ThreeViewsIsolate bit 1
  if (noPost) g_postSkipped++;
  if (s.ctx && !noPost && Ensure(t, r)) {
    s.ctx->CopySubresourceRegion(t.t, 0, 0, 0, 0, r.tex, D3D11CalcSubresource(0, r.slice, r.mipLevels), nullptr);
    d.postTransparent = t.t;
    d.flags |= DCSVR_DEPTH_HAS_POST_TRANSPARENT;
    (afterTransparent ? g_postCopies : g_postFallback)++;
  }
  d.generation = g_gen;  // a remake above may have moved it
  ReleaseRun(g_postRun[idx]);
  g_hasDesc[idx] = false;
  if (idx == 1) g_flagged++;
  if (g_madeFrame == s.frame) {  // a texture of ours was (re)made this frame: the push waits for the next frame
    g_deferredPushes++;
    return;
  }
  const uint32_t res = fdexport::QvPush(d);
  g_lastResult = res;
  if (res == ~0u) return;
  g_pushes++;
  if (res == DCSVR_DEPTH_PUSH_ACCEPTED) {
    g_accepted++;
    g_held = true;
  } else {
    g_rejected++;
  }
  if (!g_loggedFirst.exchange(true))
    Log("three views: first periphery depth push: view %d, depth %ux%u format %u, viewport %.1f,%.1f %.0fx%.0f, flags "
        "0x%x, generation %u, post copy %s; Quad Views result %u",
        idx, d.texWidth, d.texHeight, d.format, d.viewport[0], d.viewport[1], d.viewport[2], d.viewport[3], d.flags,
        d.generation, afterTransparent ? "after TransparentCockpitPass" : "at a later pass", res);
}
void PostAll() {
  for (int i = 0; i < 2; ++i) Post(i, false);
}

// CloseRun: a periphery view's run is kept until its flush point.
void KeepRun(const Run& r, int idx) {
  if (g_hasPend[idx]) ReleaseRun(g_pend[idx]);
  g_hasPend[idx] = false;
  if (!Flag() || (tvc::g_layerMask.load(std::memory_order_relaxed) & 3u) != 3u) return;
  g_pend[idx] = r;
  if (r.dsv) r.dsv->AddRef();
  if (r.cb) r.cb->AddRef();
  g_hasPend[idx] = true;
}
bool HasPending() { return g_hasPend[0] || g_hasPend[1]; }
void Flush(bool afterWater) {
  for (int i = 0; i < 2; ++i) {
    if (!g_hasPend[i]) continue;
    Capture(g_pend[i], i, afterWater);
    ReleaseRun(g_pend[i]);
    g_hasPend[i] = false;
  }
}
}  // namespace tvexp
void TvKeepRun(const Run& r, int idx) { tvexp::KeepRun(r, idx); }

#include "three_views_fill.h"  // 0.7 three views: the fill inside the engine (shaders, pipeline state, the draw)
namespace tvexp {
tvfill::Fill g_fill;
ID3D11Texture2D *g_lcol = nullptr, *g_lmv = nullptr;  // the left view's lit colour / motion at its TransparentCockpitPass
DXGI_FORMAT g_lcolFmt = DXGI_FORMAT_UNKNOWN, g_lmvFmt = DXGI_FORMAT_UNKNOWN;
uint64_t g_leftFrame = ~0ull;
DcsVrDepthView g_leftDesc{};
ID3D11Texture2D* g_leftDepth = nullptr;  // this frame's pre copy of the left view (g_tex, no reference)
D3D11_VIEWPORT g_leftVp{};
std::atomic<uint64_t> g_fills{0}, g_fillSkips{0}, g_leftCopies{0}, g_noLeft{0}, g_badTarget{0}, g_noMv{0};
std::atomic<int> g_fillLog{3};
bool FloatColour(DXGI_FORMAT f) {
  return f == DXGI_FORMAT_R16G16B16A16_FLOAT || f == DXGI_FORMAT_R11G11B10_FLOAT || f == DXGI_FORMAT_R32G32B32A32_FLOAT;
}
// A texture of format f (w x h) at *t, remade when it differs.
bool EnsureCopy(ID3D11Device* dev, ID3D11Texture2D** t, DXGI_FORMAT f, UINT w, UINT h) {
  if (*t) {
    D3D11_TEXTURE2D_DESC d{};
    (*t)->GetDesc(&d);
    if (d.Format == f && d.Width == w && d.Height == h) return true;
    (*t)->Release();
    *t = nullptr;
  }
  D3D11_TEXTURE2D_DESC d{w, h, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
  return SUCCEEDED(dev->CreateTexture2D(&d, nullptr, t)) && *t;
}
// The view-port box of render target view v's resource into *dst (format of the resource). Returns the view format.
bool CopyBox(ID3D11DeviceContext* c, ID3D11RenderTargetView* v, const D3D11_VIEWPORT& vp, ID3D11Texture2D** dst, DXGI_FORMAT* viewFmt) {
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  v->GetDesc(&rd);
  if (rd.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D || rd.Texture2D.MipSlice != 0) return false;
  ID3D11Resource* res = nullptr;
  v->GetResource(&res);
  ID3D11Texture2D* tex = nullptr;
  if (res) res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex)), res->Release();
  if (!tex) return false;
  D3D11_TEXTURE2D_DESC td{};
  tex->GetDesc(&td);
  D3D11_BOX box{};
  bool ok = td.SampleDesc.Count == 1 && fdexport::PreBox(vp, td.Width, td.Height, box);
  ID3D11Device* dev = nullptr;
  c->GetDevice(&dev);
  ok = ok && dev && EnsureCopy(dev, dst, td.Format, box.right - box.left, box.bottom - box.top);
  if (dev) dev->Release();
  if (ok) c->CopySubresourceRegion(*dst, 0, 0, 0, 0, tex, 0, &box);
  tex->Release();
  *viewFmt = rd.Format;
  return ok;
}
}  // namespace tvexp

// DCS's first render-target bind in a periphery view's TransparentCockpitPass (render thread, OM entry, after DCS's own
// call): the left view's lit colour and motion are copied; in the right view the fill runs before DCS's first draw.
void TvOnBind(ID3D11DeviceContext* c, UINT, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView*) {
  using namespace tvexp;
  g_tvArm = false;  // once per pass
  State& s = g_s;
  const int v = g_tvView;
  if ((v != 0 && v != 1) || !g_hasDesc[v]) return;
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  r[0]->GetDesc(&rd);
  if (!FloatColour(rd.Format)) {
    g_badTarget++;
    return;
  }
  const Run& run = g_postRun[v];
  ID3D11RenderTargetView* mv = g_runMv;
  if (v == 0) {
    DXGI_FORMAT cf{}, mf{};
    if (!CopyBox(c, r[0], run.vp, &g_lcol, &cf)) {
      g_badTarget++;
      return;
    }
    g_lcolFmt = cf;
    g_lmvFmt = DXGI_FORMAT_UNKNOWN;
    if (mv && CopyBox(c, mv, run.vp, &g_lmv, &mf)) g_lmvFmt = mf;
    else g_noMv++;
    g_leftDesc = g_desc[0];
    g_leftDepth = g_tex[0][static_cast<int>(s.frame % kTvSlots)].t;
    g_leftVp = run.vp;
    g_leftFrame = s.frame;
    g_leftCopies++;
    return;
  }
  if (g_culledFrame != s.frame) return;  // DCS's complete right view (counted at the capture)
  if (g_leftFrame != s.frame || !g_leftDepth || !g_lcol) {
    g_noLeft++;
    return;
  }
  const DcsVrDepthView& R = g_desc[1];
  tvfill::Inputs in;
  if (!tvfill::Transform(g_leftDesc.proj, g_leftDesc.viewInv, R.proj, R.viewInv, in.M01) ||
      !tvfill::Transform(R.proj, R.viewInv, g_leftDesc.proj, g_leftDesc.viewInv, in.M10)) {
    g_fillSkips++;
    return;
  }
  in.leftCol = g_lcol;
  in.leftColFmt = g_lcolFmt;
  in.leftMv = g_lmvFmt != DXGI_FORMAT_UNKNOWN ? g_lmv : nullptr;
  in.leftMvFmt = g_lmvFmt;
  in.leftDepth = g_leftDepth;
  in.depthFmt = static_cast<DXGI_FORMAT>(g_leftDesc.format);
  in.vpL = D3D11_VIEWPORT{g_leftDesc.viewport[0], g_leftDesc.viewport[1], g_leftDesc.viewport[2], g_leftDesc.viewport[3], 0, 1};
  in.vpR = run.vp;
  in.rCol = r[0];
  in.rMv = mv;  // the run's motion target (bound by the fill itself next to DCS's colour)
  ID3D11Texture2D* rd2 = nullptr;
  if (run.tex) run.tex->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&rd2));
  in.rDepth = rd2;
  in.rSlice = run.slice;
  in.strip = R.stripNdcX;
  in.nearLimit = g_leftDesc.proj[14] > 0 ? g_leftDesc.proj[14] / 1.5f : 0.f;  // samples nearer than 1.5 m: cockpit
  in.omSet = g_omOrig ? &OmPast : nullptr;  // DCS's own entries: our binds are not recorded as DCS's
  in.vpSet = g_vpOrig ? &VpPast : nullptr;
  const bool ok = rd2 && g_fill.Run(c, in);
  if (rd2) rd2->Release();
  if (!ok) {
    g_fillSkips++;
    if (g_fillLog.load() > 0 && g_fillLog.fetch_sub(1) > 0)
      Log("three views: engine fill not run (%s; left colour %u, motion %u, right %u, viewport %.0fx%.0f)",
          g_fill.lastError.empty() ? "inputs" : g_fill.lastError.c_str(), (unsigned)g_lcolFmt, (unsigned)g_lmvFmt,
          (unsigned)rd.Format, run.vp.Width, run.vp.Height);
    return;
  }
  g_desc[1].flags |= DCSVR_DEPTH_FILLED_IN_ENGINE;
  if (g_fills++ == 0)
    Log("three views: first engine fill: colour format %u (left %u), motion %s (left %u), viewport %.0f,%.0f %.0fx%.0f, depth "
        "format %u, strip from NDC x %.3f",
        (unsigned)rd.Format, (unsigned)g_lcolFmt, in.rMv ? "filled" : "NOT filled", (unsigned)g_lmvFmt, run.vp.TopLeftX,
        run.vp.TopLeftY, run.vp.Width, run.vp.Height, g_leftDesc.format, in.strip);
}
void TvReleaseFill() {
  tvexp::g_fill.Release();
  for (ID3D11Texture2D** t : {&tvexp::g_lcol, &tvexp::g_lmv})
    if (*t) (*t)->Release(), *t = nullptr;
  tvexp::g_leftFrame = ~0ull;
  tvexp::g_leftDepth = nullptr;
}

// #64 round 5: the frame-boundary trace. One letter per boundary of the passes that number the views and end the
// frame (begin upper case, end lower case; '^' before a nested one): L/l LightsBuffersPass, M/m HeightMapPass,
// C/c CascadeShadowPass*, G/g GBufferPass, H/h CopyToHMDPass; a digit after 'R' = the closed run's HMD ordinal.
// Logged (rate-limited: 24 lines, then one every 30 s with the count of those not logged) for a frame whose CopyToHMDPass count is not 2 / 4 and for the frame after it, with the
// previous frame's trace: why the cockpit mask's identity rule (NoteRun) skips a frame's views.
namespace hmdtr {
constexpr int kCap = 224;
char g_cur[kCap + 1] = {}, g_prev[kCap + 1] = {};
int g_curN = 0, g_prevN = 0;
int g_depth = 0;  // the boundary's nesting depth (OnBoundaryBody)
uint64_t g_odd = 0, g_logged = 0, g_unlogged = 0;
ULONGLONG g_lastLog = 0;
void Put(char c) {
  if (g_curN < kCap) g_cur[g_curN++] = c;
}
void Boundary(int k, bool begin) {
  static const char kU[] = {0, 'L', 'M', 'C', 'H', 'G'};
  if (k <= 0 || k > 5) return;
  if (g_depth > 0) Put('^');
  Put(begin ? kU[k] : static_cast<char>(kU[k] + ('a' - 'A')));
}
void RunClosed(int idx) {
  Put('R');
  Put(idx >= 0 && idx <= 9 ? static_cast<char>('0' + idx) : '?');
}
// At the frame end (before lastHmdCount takes this frame's count): count = this frame's CopyToHMDPass ends.
void FrameEnd(uint64_t frame, int count, int lastCount, int offset) {
  auto hmd = [](int n) { return n == 2 || n == 4; };
  // (0 after 0: a frame without HMD views, the monitor; not logged)
  const bool odd = (!hmd(count) && (count != 0 || hmd(lastCount))) || (!hmd(lastCount) && lastCount != 0);
  if (odd) {
    ++g_odd;
    const ULONGLONG now = GetTickCount64();
    if (g_logged < 24 || now - g_lastLog >= 30000) {  // (REVIEW_R3 #4: then one every 30 s, was one a second)
      g_cur[g_curN] = 0;
      g_prev[g_prevN] = 0;
      Log("view count: engine frame %llu had %d CopyToHMDPass (the frame before %d, HMD offset %d; %llu odd frames, "
          "%llu not logged since the last line): frame [%s] | before [%s]",
          static_cast<unsigned long long>(frame), count, lastCount, offset, static_cast<unsigned long long>(g_odd),
          static_cast<unsigned long long>(g_unlogged), g_cur, g_prev);
      ++g_logged;
      g_unlogged = 0;
      g_lastLog = now;
    } else {
      ++g_unlogged;
    }
  }
  memcpy(g_prev, g_cur, static_cast<size_t>(g_curN));
  g_prevN = g_curN;
  g_curN = 0;
}
}  // namespace hmdtr

void CloseRun() {
  State& s = g_s;
  Run& r = s.run;
  if (!r.open) return;
  {
    const int w = static_cast<int>(r.vp.Width), h = static_cast<int>(r.vp.Height);
    int k = 0;
    for (auto& z : s.sizes)
      if (z.first == w && z.second == h) ++k;
    const int rank = s.runsThisFrame++;
    s.sizes.emplace_back(w, h);
    g_runs++;
    bool target = false;
    const bool hmd = s.lastHmdCount >= 2;
    int idx = rank;
    if (hmd) {
      // DCS renders the HMD views in order (each ends with a CopyToHMDPass;
      // MFD sensor views come before all of them): view t's G-buffer run is
      // the first run after the t-th CopyToHMDPass. With DLSS all views share
      // one depth target and render size, so the size cannot tell them apart.
      idx = s.hmdOrd;
      Decide();
      int t = std::clamp(static_cast<int>(s.want) + g_hmdOffset.load(), 0, s.lastHmdCount - 1);
      if (g_verify.load()) t = static_cast<int>(s.verifyCounter % static_cast<uint32_t>(s.lastHmdCount));
      target = s.hmdOrd == t;
    } else if (g_verify.load()) {
      const size_t n = s.lastSizes.empty() ? 1 : s.lastSizes.size();
      target = static_cast<size_t>(rank) == s.verifyCounter % n;
    } else if (!s.lastSizes.empty()) {
      std::pair<int, int> big{0, 0};
      for (auto& z : s.lastSizes)
        if (static_cast<int64_t>(z.first) * z.second > static_cast<int64_t>(big.first) * big.second) big = z;
      target = w == big.first && h == big.second && k == g_targetK.load();
    }
    // The grid: the left periphery (HMD view 0 + the learned offset; in the
    // fallback without CopyToHMDPass the frame's first run).
    if (g_gridOn.load() &&
        (hmd ? idx == std::clamp(g_hmdOffset.load(), 0, s.lastHmdCount - 1) : rank == 0)) {
      if (s.hasGridPending) ReleaseRun(s.gridPending);
      s.gridPending = r;
      if (r.dsv) r.dsv->AddRef();
      if (r.cb) r.cb->AddRef();
      s.hasGridPending = true;
      s.waterSeen = false;
    }
    // Far depth export: the focus views (HMD views 2 and 3 by the
    // CopyToHMDPass ordinal), copied at their WaterSeaPass end (FlushPending).
    if (fdexport::Active() && hmd && (idx == 2 || idx == 3)) {
      if (r.cpuProj && fdexport::g_logProjLeft.load() > 0) {
        fdexport::LogProj(s.frame, static_cast<uint32_t>(idx), r.proj, r.vp);
        fdexport::g_loggedThisFrame = true;
      }
      if (fdexport::g_mask & (1u << idx)) {
        if (s.hasFarPending) {  // not expected: the next view's passes flush it first
          s.hasFarPending = false;
          FarCapture(s.farPending, s.farIdx, false);
          ReleaseRun(s.farPending);
        }
        s.farPending = r;
        if (r.dsv) r.dsv->AddRef();
        if (r.cb) r.cb->AddRef();
        s.hasFarPending = true;
        s.farIdx = idx;
        s.waterSeen = false;
      }
    }
    // 0.7 three views: the periphery views' depth for Quad Views, copied before their transparents (TvFlush).
    if (hmd && (idx == 0 || idx == 1) && tvc::g_cfgOn.load(std::memory_order_relaxed)) TvKeepRun(r, idx);
    // R65 cockpit mask: the configured HMD views, sampled at their WaterSeaPass end (or before their transparents).
    if (hmd) hmdtr::RunClosed(idx);  // #64 round 5
    if (hmd && cmask::Active()) cmask::NoteRun(r, idx, s.lastHmdCount, g_runMv);  // R70: with the run's MV target
    // R51 VrFx: every HMD view's run (GazeDof's depth; both effects' projection).
    if (hmd && idx >= 0 && idx <= 3 && vrfx::Wanted()) FxKeepRun(r, idx);
    if (!ConeSampling()) target = false;
    if (target && !s.sampled) {
      s.sampled = true;
      if (!s.loggedSetup) {
        s.loggedSetup = true;
        Log("fixation depth: first target run: depth %ux%u format %u variant %d slice %u, viewport %.0f,%.0f "
            "%.0fx%.0f depth %.2f..%.2f, depth func %d, cPerView %s (first %u num %u), %s %d size rank %d, "
            "%d G-buffer passes, execute frame arg %llu",
            r.texW, r.texH, static_cast<unsigned>(r.texFmt), r.variant, r.slice, r.vp.TopLeftX, r.vp.TopLeftY,
            r.vp.Width, r.vp.Height, r.vp.MinDepth, r.vp.MaxDepth, static_cast<int>(r.depthFunc),
            r.cb ? "bound" : "missing", r.cbFirst, r.cbNum, hmd ? "HMD view" : "run rank", idx, k, r.passes,
            static_cast<unsigned long long>(ptiming::g_execFrame.load(std::memory_order_relaxed)));
      }
      if (!g_passesMin.load() || r.passes < g_passesMin.load()) g_passesMin = r.passes;
      if (r.passes > g_passesMax.load()) g_passesMax = r.passes;
      // Sampled after DCS's water passes (FlushPending): they draw water into
      // this depth target, with depth writes on and the WATER stencil type
      // (Bazar/shaders/enlight/waterCommon.hlsl Water_DepthStencilState).
      if (s.hasPending) ReleaseRun(s.pending);
      s.pending = r;
      r = Run{};
      s.hasPending = true;
      s.pendingIdx = idx;
      s.pendingW = w;
      s.pendingH = h;
      s.pendingHmd = hmd;
      s.waterSeen = false;
    }
  }
  ReleaseRun(r);
}

// Samples the waiting target run: at the end of WaterSeaPass (DCS's last
// water pass of the view; afterWater), or, when the view has none, at the
// next pass that could change or reuse its depth target's meaning
// (GBufferLightingPass, the next view, the frame end).
// The depth grid of the grid's target run (the left periphery: the whole
// field of view), after the water passes like the cone: one 32 x 32-group
// dispatch reading every texel of the viewport once, the 12 KB result copied
// into a 3-slot staging ring, mapped with DO_NOT_WAIT >= 2 frames later.
void SampleGrid(const Run& r, bool afterWater) {
  State& s = g_s;
  LARGE_INTEGER t0, t1;
  QueryPerformanceCounter(&t0);
  Decide();  // the newest gaze's displayTime (no gaze: 0)
  if (s.gridCount == 3) {
    g_gridRingFull++;
    return;
  }
  if (r.variant < 0 || !CbBigEnough(r) || !s.gridOut) return;
  const SrvEntry* se = FindSrv(r);
  if (!se) {
    g_noSrv++;
    return;
  }
  ID3D11DeviceContext* c = s.ctx;
  D3D11_MAPPED_SUBRESOURCE m{};
  if (FAILED(c->Map(s.gridParams, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
  GridParams gp{};
  gp.vpOrg[0] = r.vp.TopLeftX;
  gp.vpOrg[1] = r.vp.TopLeftY;
  gp.vpSize[0] = r.vp.Width;
  gp.vpSize[1] = r.vp.Height;
  gp.tex[0] = static_cast<int32_t>(r.texW);
  gp.tex[1] = static_cast<int32_t>(r.texH);
  gp.minD = r.vp.MinDepth;
  gp.maxD = r.vp.MaxDepth;
  memcpy(m.pData, &gp, sizeof(gp));
  c->Unmap(s.gridParams, 0);
  Slot& sl = s.gridRing[(s.gridHead + s.gridCount) % 3];
  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  if (sl.dj) c->Begin(sl.dj);
  if (sl.ts0) c->End(sl.ts0);
  ID3D11ShaderResourceView* srvs[2] = {se->srv, se->stencil};
  RunCs(r, s.gridParams, s.gridCs[r.variant], srvs, s.gridUav, kGridN, kGridN);
  c->CopyResource(sl.staging, s.gridOut);
  if (sl.ts1) c->End(sl.ts1);
  if (sl.dj) c->End(sl.dj);
  sl.timed = sl.ts0 && sl.ts1 && sl.dj;
  if (check) {
    g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) g_stateDiffs++;
  }
  sl.busy = sl.gpu = true;
  sl.frame = s.frame;
  sl.gaze = s.haveGaze ? s.gaze : GazeOut{};
  sl.view = 0;
  sl.afterWater = afterWater;
  ++s.gridCount;
  g_gridDispatches++;
  QueryPerformanceCounter(&t1);
  sl.cpuUs = (t1.QuadPart - t0.QuadPart) * g_qpcToUs;
}

void PollGrid() {
  State& s = g_s;
  while (s.gridCount > 0) {
    Slot& sl = s.gridRing[s.gridHead];
    if (s.frame - sl.frame < 2) break;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = s.ctx->Map(sl.staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
      g_gridLate++;
      break;
    }
    Job j;
    j.kind = 1;
    j.meta = sl;
    j.meta.staging = nullptr;
    j.meta.ts0 = j.meta.ts1 = j.meta.dj = nullptr;
    j.latency = static_cast<double>(s.frame - sl.frame);
    if (SUCCEEDED(hr)) {
      const float* f = static_cast<const float*>(m.pData);
      j.data = TakeData();  // R91 (M4)
      j.data.assign(f, f + kGridWords);
      s.ctx->Unmap(sl.staging, 0);
      j.gpu = true;
    }
    if (sl.timed) {
      D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
      UINT64 a = 0, b = 0;
      if (s.ctx->GetData(sl.dj, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && !dj.Disjoint &&
          dj.Frequency && s.ctx->GetData(sl.ts0, &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
          s.ctx->GetData(sl.ts1, &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && b >= a)
        j.gpuUs = (b - a) * 1e6 / static_cast<double>(dj.Frequency);
    }
    sl.busy = sl.gpu = false;
    s.gridHead = (s.gridHead + 1) % 3;
    --s.gridCount;
    PushJob(std::move(j));
  }
}

// Far depth export (far_depth.h 2-5): the waiting focus view's depth+stencil
// copied whole into our ring texture, then its descriptor pushed to Quad
// Views. seaEnd: at the view's WaterSeaPass end (else a fallback point). No
// binding is read or changed.
void FarCapture(const Run& r, int idx, bool seaEnd) {
  State& s = g_s;
  if (!fdexport::Active() || !(fdexport::g_mask & (1u << idx)) || !s.ctx || !s.dev) return;
  LARGE_INTEGER t0{}, t1{};
  const bool timed = qvcost::On();  // [Log] CostTiming (cost line only)
  if (timed) QueryPerformanceCounter(&t0);
  // Identity must be certain (FAR_DEPTH.md duty 5).
  if (!r.armOk) {
    fdexport::g_skipArm++;
    return;
  }
  if (s.lastHmdCount != 4 || g_hmdOffset.load() != 0) {
    fdexport::g_skipIdentity++;
    return;
  }
  if (r.variant == 2 || r.variant == 3) {
    fdexport::g_skipMsaa++;
    // GitHub #53: nothing is copied, but Quad Views is told why (a notice push its panel shows as "off with MSAA").
    ID3D11Texture2D* t = nullptr;
    if (r.tex && SUCCEEDED(r.tex->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      D3D11_TEXTURE2D_DESC td{};
      t->GetDesc(&td);
      fdexport::PushMsaaNotice(idx, t, td);
      t->Release();  // the DSV keeps it alive; Quad Views holds no reference to it
    }
    return;
  }
  if (r.variant < 0 || !fdexport::FormatOk(r.rawFmt) || !r.tex) {
    fdexport::g_skipFormat++;
    return;
  }
  const Proj p = ParseProj(r.proj);
  if (!r.cpuProj || !p.ok) {
    fdexport::g_skipNoProj++;
    return;
  }
  if (void* gv = g_gazeView.load()) {
    GazeOut g{};
    if (SeqRead(gv, g) && (g.flags & kGazeValid) && g.viewCount >= 4) {
      double f[4];
      DcsFov(p, f);
      const Match m = MatchFov(g, f);
      if (m.decisive && m.best != idx) {
        fdexport::g_skipMismatch++;
        return;
      }
    }
  }
  const int slots = std::clamp(fdexport::g_slots.load(), 1, fdexport::kMaxSlots);
  const int slot = static_cast<int>(s.frame % static_cast<uint64_t>(slots));
  ID3D11Texture2D* t = fdexport::EnsureTex(s.dev, idx, slot, r.rawFmt, r.texW, r.texH, slots);  // R91: all slots
  if (!t) {
    if (!fdexport::g_deferredNow) fdexport::g_skipFormat++;  // 0.7 fardepth: a deferred remake is counted apart
    return;
  }
  ID3D11DeviceContext* c = s.ctx;
  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  // Whole subresource, no box (D3D11 forbids a source box on depth-stencil);
  // the DSV's slice into our subresource 0.
  c->CopySubresourceRegion(t, 0, 0, 0, 0, r.tex, D3D11CalcSubresource(0, r.slice, r.mipLevels), nullptr);
  fdexport::g_copies++;
  fdexport::g_copiedUnpushed[idx - 2] = true;  // until its push is accepted (fdexport::EndFrame's one-slot guard)
  if (check) {
    fdexport::g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) fdexport::g_stateDiffs++;
  }
  if (seaEnd)
    fdexport::g_afterWater++;
  else
    fdexport::g_fallback++;
  fdexport::CaptureInfo ci;
  ci.hmdView = static_cast<uint32_t>(idx);
  ci.engineFrame = s.frame;
  ci.generation = fdexport::g_gen;
  ci.format = r.rawFmt;
  ci.texture = t;
  ci.texW = r.texW;
  ci.texH = r.texH;
  ci.vp = r.vp;
  memcpy(ci.proj, r.proj, sizeof(ci.proj));
  memcpy(ci.viewInv, r.viewInv, sizeof(ci.viewInv));
  ci.viewInvValid = true;
  ci.afterWater = seaEnd;
  ci.fallback = !seaEnd;
  fdexport::PendingPush& pp = fdexport::g_pend[idx - 2];
  fdexport::ClearPend(pp);
  if (!fdexport::FillView(ci, pp.d)) {
    fdexport::g_skipNoProj++;
    return;
  }
  pp.on = true;
  // Pushed with its pre-overlay colour (FarPreOverlay, at the overlay pass
  // end) or at the view's CopyToHMDPass end; at once without the pre-overlay.
  if (!fdexport::g_preOn.load(std::memory_order_relaxed)) fdexport::DoPush(idx);
  if (!timed) return;  // [Log] CostTiming=0: no CPU time sample
  QueryPerformanceCounter(&t1);
  const double us = (t1.QuadPart - t0.QuadPart) * g_qpcToUs;
  std::lock_guard<std::mutex> lock(fdexport::g_statMutex);
  fdexport::g_cpuUsSum += us;
  fdexport::g_cpuUsMax = std::max(fdexport::g_cpuUsMax, us);
  ++fdexport::g_cpuN;
}

// Copies the viewport box of `rtv` (resource `res`, bound by DCS) into view
// `view`'s pre-overlay texture and marks its waiting descriptor. point: 0 at
// the first viewport after the bind, 1 right after the scene composite draw,
// 2 just before the first draw into the target (not full-screen). Reads the
// target only; no binding changes.
void FarPreCopy(int view, ID3D11RenderTargetView* rtv, ID3D11Resource* res, const D3D11_VIEWPORT& vp, int point) {
  State& s = g_s;
  fdexport::PendingPush& p = fdexport::g_pend[view - 2];
  if (!p.on) return;
  ID3D11Texture2D* t = nullptr;
  if (FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || !t) {
    fdexport::g_preSkipFormat++;
    return;
  }
  D3D11_TEXTURE2D_DESC td{};
  t->GetDesc(&td);
  t->Release();
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  rtv->GetDesc(&rd);
  if (td.SampleDesc.Count != 1 || rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DMS ||
      rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY) {
    fdexport::g_preSkipMsaa++;
    return;
  }
  UINT mip = 0, slice = 0;
  if (rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D) {
    mip = rd.Texture2D.MipSlice;
  } else if (rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY && rd.Texture2DArray.ArraySize == 1) {
    mip = rd.Texture2DArray.MipSlice;
    slice = rd.Texture2DArray.FirstArraySlice;
  } else {
    fdexport::g_preSkipFormat++;
    return;
  }
  const UINT w = std::max(1u, td.Width >> mip), h = std::max(1u, td.Height >> mip);
  D3D11_BOX box{};
  if (!fdexport::PreBox(vp, w, h, box)) {
    fdexport::g_preNoViewport++;
    return;
  }
  const UINT bw = box.right - box.left, bh = box.bottom - box.top;
  const DXGI_FORMAT dstFmt = fdexport::TypelessOf(td.Format);
  const int slots = std::clamp(fdexport::g_slots.load(), 1, fdexport::kMaxSlots);
  const int slot = static_cast<int>(s.frame % static_cast<uint64_t>(slots));
  // 5c: room for the post-overlay copy at (w, 0).
  bool post = fdexport::g_postOn.load(std::memory_order_relaxed);
  if (post && 2 * bw > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
    post = false;
    fdexport::g_postSkipWide++;
  }
  ID3D11Texture2D* pre = fdexport::EnsurePreTex(s.dev, view, slot, dstFmt, post ? 2 * bw : bw, bh, slots);  // R91
  if (!pre) {
    if (!fdexport::g_deferredNow) fdexport::g_preSkipFormat++;  // 0.7 fardepth: as FarCapture
    return;
  }
  ID3D11DeviceContext* c = s.ctx;
  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  c->CopySubresourceRegion(pre, 0, 0, 0, 0, res, D3D11CalcSubresource(mip, slice, td.MipLevels), &box);
  if (check) {
    fdexport::g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) fdexport::g_stateDiffs++;
  }
  if (!(p.d.flags & DCSVR_DEPTH_HAS_PRE_OVERLAY)) fdexport::g_preCopies++;  // one per view and frame
  p.d.preOverlay = pre;
  p.d.preOverlayFormat = static_cast<uint32_t>(rd.Format != DXGI_FORMAT_UNKNOWN ? rd.Format : td.Format);
  p.d.preOverlaySize = bw | (bh << 16);
  p.d.flags |= DCSVR_DEPTH_HAS_PRE_OVERLAY;
  p.d.flags &= ~static_cast<uint32_t>(DCSVR_DEPTH_PRE_POST_OVERLAY);
  if (p.postSrc) p.postSrc->Release();
  p.postSrc = nullptr;
  if (post) {  // the same box of the same target, at the view's CopyToHMDPass begin
    p.postSrc = res;
    res->AddRef();
    p.postSub = D3D11CalcSubresource(mip, slice, td.MipLevels);
    p.postBox = box;
    p.postDst = pre;
  }
  fdexport::g_target[view - 2] = res;
  if (!fdexport::g_preLogged[view - 2]) {
    fdexport::g_preLogged[view - 2] = true;
    static const char* const kPoint[3] = {"the first viewport after the bind", "after the scene composite draw",
                                          "before the first draw into it"};
    Log("far depth: pre-overlay of HMD view %d at %s (%s): target %ux%u format %u (RTV format %u, mip %u slice %u), "
        "viewport %.2f,%.2f %.2fx%.2f -> box %u,%u %ux%u copied as format %u",
        view, g_overlayLdr ? "OverlayLDRPass" : "GUIPass", kPoint[point], td.Width, td.Height,
        static_cast<unsigned>(td.Format), static_cast<unsigned>(rd.Format), mip, slice, vp.TopLeftX, vp.TopLeftY,
        vp.Width, vp.Height, box.left, box.top, bw, bh, static_cast<unsigned>(dstFmt));
  }
}

// 5b: the focus view whose OverlayLDRPass is watched for its scene composite.
struct Cmp {
  int view = -1;                 // 2 or 3 while watched, else -1
  bool pending = false;          // target bound, viewport set: waiting for the first draw into it
  bool learning = false;         // the view's copy point is not decided yet (the viewport copy was made)
  ID3D11Resource* res = nullptr;  // the target (identity; DCS keeps it bound)
  D3D11_VIEWPORT vp{};           // the first viewport after the bind (the copied box)
  int others = 0;                // draws into other targets meanwhile
  ID3D11RenderTargetView* rtv = nullptr;  // AddRef'd from the composite draw's begin to its end
} g_cmp;

// The overlay trace window ([Perception] FarDepthOverlayTrace): a focus
// view's passes from ToneMappingPass begin to OverlayLDRPass end.
bool g_trOpen = false;
int g_trView = -1;
char g_trPass[48] = "";
int g_trDraws = 0, g_trTargetDraws = 0;

// 5d. The HDR source per focus view: the resource ToneMappingPass's first
// draw reads at PS SRV 0 (AddRef'd), its subresource, formats, size and the
// viewport of that draw.
struct HdrSrc {
  ID3D11Resource* res = nullptr;
  UINT sub = 0, texW = 0, texH = 0;
  DXGI_FORMAT texFmt = DXGI_FORMAT_UNKNOWN, viewFmt = DXGI_FORMAT_UNKNOWN;
  D3D11_VIEWPORT vp{};
};
HdrSrc g_hdr[2];
bool g_hdrLogged[2] = {};
// R91 (R90 phase 2, M3): the "HDR source of HMD view" line at most this often per view and install (a source that
// alternates between two resources logged one line per frame on the render thread); the learns stay counted.
constexpr int kHdrSrcLogMax = 8;
int g_hdrLogN[2] = {};
int g_hdrLearnView = -1;  // ToneMappingPass of this view: its first draw's PS SRV 0 is learnt
bool g_hdrArmOwn = false;  // the learning arm is ours (no overlay / trace arm under it)
bool g_dlssSeen[2] = {};   // this frame: the view's DLSSPass ended
// 5g. The cached mask views of DCS's HDR source r (an SRV holds its texture): dropped with our reference to it.
void HdrSourceViewsRelease(ID3D11Resource* r) {
  ID3D11Texture2D* t = nullptr;
  if (!r || FAILED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || !t) return;
  t->Release();  // identity only: r is still referenced by the caller
  fdexport::ReleaseMaskViewsOf(t);
}
void HdrRelease() {
  for (HdrSrc& h : g_hdr) {
    HdrSourceViewsRelease(h.res);
    if (h.res) h.res->Release();
    h = HdrSrc{};
  }
  g_hdrLogged[0] = g_hdrLogged[1] = false;
  g_hdrLogN[0] = g_hdrLogN[1] = 0;  // R91
  g_hdrLearnView = -1;
  g_dlssSeen[0] = g_dlssSeen[1] = false;
}
void HdrLearnDraw(const D3D11_VIEWPORT& vp, UINT nvp);  // below

int g_cmpPassView = -1;          // the view watched in the running OverlayLDRPass (until its end)
bool g_cmpPassObserved = false;  // its first draw into the target was seen

// The watch of this pass ends; the draw hooks go right after the decision.
void CmpFinish() {
  if (g_cmp.rtv) g_cmp.rtv->Release();
  g_cmp = Cmp{};
  if (!g_trOpen) DisarmDraws();
}

void LogCopyPoint(int view, int mode, int kind, UINT count) {
  if (fdexport::g_modeLogged[view - 2] || mode == fdexport::kPreLearn) return;
  fdexport::g_modeLogged[view - 2] = true;
  const int seen = fdexport::g_learnSeen[view - 2], full = fdexport::g_learnFull[view - 2];
  if (mode == fdexport::kPreAfterComposite)
    Log("far depth: pre-overlay copy point of HMD view %d: after the scene composite draw (%s, %u vertices) in "
        "OverlayLDRPass (%d of %d learning passes began with a full-screen draw into the target)",
        view, fdexport::kDrawNames[kind], count, full, seen);
  else if (seen)
    Log("far depth: pre-overlay copy point of HMD view %d: the first viewport after the target bind (first draw "
        "%s, %u vertices; %d of %d learning passes began with a full-screen draw); draw hooks off",
        view, fdexport::kDrawNames[kind], count, full, seen);
  else
    Log("far depth: pre-overlay copy point of HMD view %d: the first viewport after the target bind (no draw into "
        "the target in %d OverlayLDRPasses); draw hooks off",
        view, fdexport::kLearnMaxPasses);
}

// The size of `rtv`'s mip (0 x 0 when not a 2D texture).
void RtvSize(ID3D11RenderTargetView* rtv, ID3D11Resource* res, UINT* w, UINT* h) {
  *w = *h = 0;
  ID3D11Texture2D* t = nullptr;
  if (!rtv || !res || FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || !t)
    return;
  D3D11_TEXTURE2D_DESC td{};
  t->GetDesc(&td);
  t->Release();
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  rtv->GetDesc(&rd);
  UINT mip = 0;
  if (rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D) mip = rd.Texture2D.MipSlice;
  if (rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY) mip = rd.Texture2DArray.MipSlice;
  *w = std::max(1u, td.Width >> mip);
  *h = std::max(1u, td.Height >> mip);
}

void TraceDraw(int kind, UINT count, UINT inst, ID3D11RenderTargetView* rtv, ID3D11Resource* res,
               const D3D11_VIEWPORT& vp, UINT nvp) {
  ++g_trDraws;
  const bool isTarget = res && res == fdexport::g_target[g_trView - 2];
  if (isTarget) ++g_trTargetDraws;
  if (g_trDraws > 16) return;
  State& s = g_s;
  UINT w = 0, h = 0;
  RtvSize(rtv, res, &w, &h);
  D3D11_RENDER_TARGET_VIEW_DESC rdesc{};
  if (rtv) rtv->GetDesc(&rdesc);
  const HdrSrc& hs = g_hdr[g_trView - 2];
  ID3D11PixelShader* ps = nullptr;
  s.ctx->PSGetShader(&ps, nullptr, nullptr);
  if (ps) ps->Release();  // identity
  ID3D11ShaderResourceView* srv = nullptr;
  s.ctx->PSGetShaderResources(0, 1, &srv);
  ID3D11Resource* srvRes = nullptr;
  if (srv) {
    srv->GetResource(&srvRes);
    if (srvRes) srvRes->Release();
    srv->Release();
  }
  const bool full = fdexport::FullScreenDraw(kind, count, inst, vp, w, h);
  char l[400];
  snprintf(l, sizeof(l),
           "frame %llu view %d %s draw %d: %s(%u) x%u; RTV0 res %p %ux%u format %u; viewport %.1f,%.1f %.1fx%.1f "
           "(%u); PS %p; PS SRV0 res %p; full-screen %s; pre-overlay target %s; HDR source %s",
           static_cast<unsigned long long>(s.frame), g_trView, g_trPass, g_trDraws, fdexport::kDrawNames[kind], count,
           inst, static_cast<void*>(res), w, h, static_cast<unsigned>(rdesc.Format), vp.TopLeftX, vp.TopLeftY,
           vp.Width, vp.Height, nvp, static_cast<void*>(ps), static_cast<void*>(srvRes), full ? "yes" : "no",
           !fdexport::g_target[g_trView - 2] ? "unknown" : isTarget ? "YES" : "no",
           !hs.res ? "unknown" : (res && res == hs.res) ? "YES" : "no");
  fdexport::TraceLine(l);
}

// ---------------------------------------------------------------------------
// R41 live probes (dev, measure only; [Color] ToneProbe / SwapProbe, [Suite] GeoOnlyProbe; color_grade.h).
// Nothing here runs while the keys are 0. Each probe reads state at a pass's first draw (the draw entries of an
// arm, as 5d's HDR learning) and reads back through staging copies with a Map wait (dev only: a few frames).
// ---------------------------------------------------------------------------
int g_tpView = -1;            // ToneMappingPass of this view: its first draw is probed
bool g_tpArmOwn = false;
int g_tpFramesLeft = 0;       // probe frames left in the running session
bool g_tpThisFrame = false;   // this frame is probed (decided at view 0's ToneMappingPass)
int g_tpSession = 0;
bool g_tpHdrDone[4] = {};     // one HDR file per view and session
bool g_tpCbDone[4] = {};      // one full cb0 dump per view and session
std::wstring g_tpDir;
// R91 (R90 phase 2): the tone probe's HDR files and folders are written by the config thread (Tick), not the render
// thread (a file write can stall for ms on a filter driver or a reader of the folder).
struct TpFile {
  std::wstring root, dir, name;
  std::vector<float> data;
};
std::mutex g_tpFileMutex;
std::vector<TpFile> g_tpFiles;  // under g_tpFileMutex
std::wstring g_tpRoot;          // render thread: tone_probe\ of this session's g_tpDir
void WriteToneProbeFiles() {
  std::vector<TpFile> files;
  {
    std::lock_guard<std::mutex> lock(g_tpFileMutex);
    files.swap(g_tpFiles);
  }
  for (const TpFile& f : files) {
    CreateDirectoryW(f.root.c_str(), nullptr);
    CreateDirectoryW(f.dir.c_str(), nullptr);
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, (f.dir + f.name).c_str(), L"wb") == 0 && fp) {
      fwrite(f.data.data(), sizeof(float), f.data.size(), fp);
      fclose(fp);
    }
  }
}
int g_spView = -1;            // CopyToHMDPass of this view: its first draw is probed
bool g_spArmOwn = false;
int g_spFramesLeft = 0;
bool g_spThisFrame = false;
struct SwapSeen {
  ID3D11Resource* dst = nullptr;  // the RTV's resource (swapchain image), AddRef'd
  ID3D11Resource* src = nullptr;  // PS SRV 0's resource (the view's LDR image), AddRef'd
  UINT dstSub = 0, srcSub = 0;
  D3D11_VIEWPORT vp{};
};
SwapSeen g_spSeen;
// R71: [Perception] CockpitFgDump: HMD view 0 / 1's CopyToHMDPass, its first draw's target (the swapchain image) and
// PS SRV 0 (its source), kept until the pass end, where cmask::FgNoteColour copies the submitted box.
int g_fgView = -1;
bool g_fgArmOwn = false;
SwapSeen g_fgSeen;
// R71 live: a view's CopyToHMDPass whose draw was not seen (draw arm refused or lost: ~1 frame in 36) takes its copy
// source instead, the view's LDR image as seen in the previous frame (the bytes DCS copies unchanged: R41 verdict A).
int g_fgWant = -1;                         // the CopyToHMDPass (view) that should be captured
ID3D11Resource* g_fgLastSrc[2] = {};       // the view's last copy source (AddRef'd while a dump runs)
UINT g_fgLastSrcSub[2] = {};
uint64_t g_fgLastSrcFrame[2] = {};
std::atomic<uint64_t> g_fgArmMiss{0}, g_fgDrawMiss{0}, g_fgFallback{0};
// GeoOnlyProbe: the focus views' main GBufferPass is open (first GBufferPass of HMD view 2 / 3).
bool g_geoActive = false;
int g_geoLastView = -1;
uint64_t g_geoPasses = 0, g_geoVps = 0;

const char* ProbeFmtName(DXGI_FORMAT f) {
  switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return "R8G8B8A8_TYPELESS";
    case DXGI_FORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "R8G8B8A8_UNORM_SRGB";
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return "B8G8R8A8_TYPELESS";
    case DXGI_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return "B8G8R8A8_UNORM_SRGB";
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return "R16G16B16A16_FLOAT";
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return "R16G16B16A16_TYPELESS";
    case DXGI_FORMAT_R11G11B10_FLOAT: return "R11G11B10_FLOAT";
    case DXGI_FORMAT_R32_FLOAT: return "R32_FLOAT";
    case DXGI_FORMAT_R32G32_FLOAT: return "R32G32_FLOAT";
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return "R32G32B32A32_FLOAT";
    case DXGI_FORMAT_R16_FLOAT: return "R16_FLOAT";
    case DXGI_FORMAT_R10G10B10A2_UNORM: return "R10G10B10A2_UNORM";
    case DXGI_FORMAT_UNKNOWN: return "UNKNOWN";
    default: return "other";
  }
}

// A staging copy of a resource, mapped; Done unmaps and releases.
struct ProbeMap {
  ID3D11Resource* st = nullptr;
  D3D11_MAPPED_SUBRESOURCE m{};
  bool ok = false;
  void Done(ID3D11DeviceContext* c) {
    if (st) {
      if (ok) c->Unmap(st, 0);
      st->Release();
    }
    st = nullptr;
    ok = false;
  }
};
bool ProbeReadTex(ID3D11Texture2D* t, UINT sub, const D3D11_BOX* box, ProbeMap& pm) {
  State& s = g_s;
  D3D11_TEXTURE2D_DESC td{};
  t->GetDesc(&td);
  if (td.SampleDesc.Count != 1 || !s.dev) return false;
  const UINT mip = sub % td.MipLevels;
  D3D11_TEXTURE2D_DESC sd{};
  sd.Width = box ? box->right - box->left : std::max(1u, td.Width >> mip);
  sd.Height = box ? box->bottom - box->top : std::max(1u, td.Height >> mip);
  sd.MipLevels = sd.ArraySize = 1;
  sd.Format = td.Format;
  sd.SampleDesc.Count = 1;
  sd.Usage = D3D11_USAGE_STAGING;
  sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Texture2D* st = nullptr;
  if (FAILED(s.dev->CreateTexture2D(&sd, nullptr, &st)) || !st) return false;
  s.ctx->CopySubresourceRegion(st, 0, 0, 0, 0, t, sub, box);
  pm.st = st;
  pm.ok = SUCCEEDED(s.ctx->Map(st, 0, D3D11_MAP_READ, 0, &pm.m));
  return pm.ok;
}
bool ProbeReadBuf(ID3D11Buffer* b, ProbeMap& pm) {
  State& s = g_s;
  D3D11_BUFFER_DESC bd{};
  b->GetDesc(&bd);
  if (!bd.ByteWidth || !s.dev) return false;
  D3D11_BUFFER_DESC sd{};
  sd.ByteWidth = bd.ByteWidth;
  sd.Usage = D3D11_USAGE_STAGING;
  sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  sd.StructureByteStride = bd.StructureByteStride;
  sd.MiscFlags = bd.MiscFlags & (D3D11_RESOURCE_MISC_BUFFER_STRUCTURED | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
  ID3D11Buffer* st = nullptr;
  if (FAILED(s.dev->CreateBuffer(&sd, nullptr, &st)) || !st) return false;
  s.ctx->CopyResource(st, b);
  pm.st = st;
  pm.ok = SUCCEEDED(s.ctx->Map(st, 0, D3D11_MAP_READ, 0, &pm.m));
  return pm.ok;
}
void ProbeLogFloats(const char* what, const void* p, UINT bytes, bool half) {
  char l[900];
  int n = snprintf(l, sizeof(l), "tone probe:   %s:", what);
  const UINT cnt = std::min<UINT>(half ? bytes / 2 : bytes / 4, 24);
  for (UINT i = 0; i < cnt && n < static_cast<int>(sizeof(l)) - 24; ++i) {
    const float v = half ? cgrade::HalfToFloat(static_cast<const uint16_t*>(p)[i]) : static_cast<const float*>(p)[i];
    n += snprintf(l + n, sizeof(l) - n, " %.6g", v);
  }
  Log("%s", l);
}

// ToneMappingPass's first draw of view g_tpView.
void ToneProbeDraw(const D3D11_VIEWPORT& vp) {
  State& s = g_s;
  const int v = g_tpView;
  g_tpView = -1;
  if (!s.dev) return;
  ID3D11RenderTargetView* rtv = nullptr;
  s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  D3D11_TEXTURE2D_DESC rtd{};
  if (rtv) {
    rtv->GetDesc(&rd);
    ID3D11Resource* r = nullptr;
    rtv->GetResource(&r);
    ID3D11Texture2D* t = nullptr;
    if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      t->GetDesc(&rtd);
      t->Release();
    }
    if (r) r->Release();
    rtv->Release();
  }
  Log("tone probe: session %d view %d ToneMappingPass first draw: target RTV %s (%d) on texture %s (%d) %ux%u, "
      "viewport %.0f,%.0f %.0fx%.0f",
      g_tpSession, v, ProbeFmtName(rd.Format), static_cast<int>(rd.Format), ProbeFmtName(rtd.Format),
      static_cast<int>(rtd.Format), rtd.Width, rtd.Height, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height);
  ID3D11ShaderResourceView* srvs[8] = {};
  s.ctx->PSGetShaderResources(0, 8, srvs);
  for (int i = 0; i < 8; ++i) {
    ID3D11ShaderResourceView* sv = srvs[i];
    if (!sv) continue;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sv->GetDesc(&sd);
    ID3D11Resource* r = nullptr;
    sv->GetResource(&r);
    sv->Release();
    if (!r) continue;
    D3D11_RESOURCE_DIMENSION dim{};
    r->GetType(&dim);
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
      ID3D11Buffer* b = static_cast<ID3D11Buffer*>(r);
      D3D11_BUFFER_DESC bd{};
      b->GetDesc(&bd);
      Log("tone probe:  t%d buffer %u bytes, view %s (%d), stride %u", i, bd.ByteWidth, ProbeFmtName(sd.Format),
          static_cast<int>(sd.Format), bd.StructureByteStride);
      ProbeMap pm;
      if (bd.ByteWidth <= 65536 && ProbeReadBuf(b, pm)) {
        char w[32];
        snprintf(w, sizeof(w), "t%d floats", i);
        ProbeLogFloats(w, pm.m.pData, std::min<UINT>(96, bd.ByteWidth), false);
      }
      pm.Done(s.ctx);
    } else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
      ID3D11Texture2D* t = static_cast<ID3D11Texture2D*>(r);
      D3D11_TEXTURE2D_DESC td{};
      t->GetDesc(&td);
      Log("tone probe:  t%d texture %ux%u mips %u array %u, texture %s (%d), view %s (%d)", i, td.Width, td.Height,
          td.MipLevels, td.ArraySize, ProbeFmtName(td.Format), static_cast<int>(td.Format), ProbeFmtName(sd.Format),
          static_cast<int>(sd.Format));
      const bool f32 = td.Format == DXGI_FORMAT_R32_FLOAT || td.Format == DXGI_FORMAT_R32G32_FLOAT ||
                       td.Format == DXGI_FORMAT_R32G32B32A32_FLOAT || td.Format == DXGI_FORMAT_R32_TYPELESS;
      const bool f16 = td.Format == DXGI_FORMAT_R16_FLOAT || td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
                       td.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS;
      if ((f32 || f16) && td.Width * td.Height <= 64 && td.SampleDesc.Count == 1) {
        ProbeMap pm;
        if (ProbeReadTex(t, 0, nullptr, pm)) {
          char w[32];
          snprintf(w, sizeof(w), "t%d texels", i);
          UINT bpp = 4;
          if (td.Format == DXGI_FORMAT_R32G32B32A32_FLOAT) bpp = 16;
          else if (td.Format == DXGI_FORMAT_R32G32_FLOAT || td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
                   td.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS) bpp = 8;
          else if (td.Format == DXGI_FORMAT_R16_FLOAT) bpp = 2;
          ProbeLogFloats(w, pm.m.pData, std::min<UINT>(td.Width * bpp, pm.m.RowPitch), f16);
        }
        pm.Done(s.ctx);
      }
      const bool hdr = td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || td.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS;
      if (hdr && td.Width >= 256 && td.SampleDesc.Count == 1 && cgrade::g_toneProbeHdr.load() && !g_tpHdrDone[v] &&
          !g_tpDir.empty()) {
        g_tpHdrDone[v] = true;
        ProbeMap pm;
        const UINT sub = sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY
                             ? D3D11CalcSubresource(0, sd.Texture2DArray.FirstArraySlice, td.MipLevels)
                             : 0;
        if (ProbeReadTex(t, sub, nullptr, pm)) {
          const unsigned f = v >= 2 ? 8u : 4u;
          std::vector<float> ds;
          unsigned ow = 0, oh = 0;
          cgrade::DownsampleHalf(static_cast<const uint8_t*>(pm.m.pData), pm.m.RowPitch, td.Width, td.Height, f, ds,
                                 &ow, &oh);
          pm.Done(s.ctx);
          const cgrade::LumStats ls = cgrade::LumStatsOf(ds);
          wchar_t fn[96];
          swprintf_s(fn, L"hdr_s%d_v%d_%ux%u_f%u_%ux%u.f32", g_tpSession, v, td.Width, td.Height, f, ow, oh);
          {  // R91: written by the config thread (fixation_depth.h Tick)
            std::lock_guard<std::mutex> lock(g_tpFileMutex);
            if (g_tpFiles.size() < 16) g_tpFiles.push_back(TpFile{g_tpRoot, g_tpDir, fn, std::move(ds)});
          }
          Log("tone probe:  t%d HDR source of view %d: %ls queued (RGB float32, 1/%u box); luminance over the "
              "texture: mean %.5g, log-avg %.5g, p1 %.5g, p50 %.5g, p99 %.5g, max %.5g",
              i, v, fn, f, ls.mean, ls.logAvg, ls.p1, ls.p50, ls.p99, ls.max);
        }
        pm.Done(s.ctx);
      }
    } else {
      Log("tone probe:  t%d resource dimension %d, view %s (%d)", i, static_cast<int>(dim), ProbeFmtName(sd.Format),
          static_cast<int>(sd.Format));
    }
    r->Release();
  }
  ID3D11Buffer* cbs[4] = {};
  s.ctx->PSGetConstantBuffers(0, 4, cbs);
  for (int i = 0; i < 4; ++i) {
    if (!cbs[i]) continue;
    D3D11_BUFFER_DESC bd{};
    cbs[i]->GetDesc(&bd);
    if (i == 0 && bd.ByteWidth <= 4096) {
      ProbeMap pm;
      if (ProbeReadBuf(cbs[i], pm)) {
        const float* f = static_cast<const float*>(pm.m.pData);
        const UINT rows = std::min<UINT>(bd.ByteWidth / 16, g_tpCbDone[v] ? 11u : 64u);
        for (UINT r = 0; r < rows; ++r)
          Log("tone probe:  b0 view %d +0x%03x: %.6g %.6g %.6g %.6g", v, r * 16, f[r * 4], f[r * 4 + 1],
              f[r * 4 + 2], f[r * 4 + 3]);
        g_tpCbDone[v] = true;
      }
      pm.Done(s.ctx);
    } else {
      Log("tone probe:  b%d %u bytes", i, bd.ByteWidth);
    }
    cbs[i]->Release();
  }
}

// CopyToHMDPass's first draw of view g_spView: the target and the source, kept until the pass end.
void SwapProbeDraw(const D3D11_VIEWPORT& vp) {
  State& s = g_s;
  const int v = g_spView;
  g_spView = -1;
  ID3D11RenderTargetView* rtv = nullptr;
  s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  ID3D11ShaderResourceView* srv = nullptr;
  s.ctx->PSGetShaderResources(0, 1, &srv);
  D3D11_RENDER_TARGET_VIEW_DESC rd{};
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  D3D11_TEXTURE2D_DESC dtd{}, stdd{};
  SwapSeen& w = g_spSeen;
  if (rtv) {
    rtv->GetDesc(&rd);
    rtv->GetResource(&w.dst);
    rtv->Release();
    ID3D11Texture2D* t = nullptr;
    if (w.dst && SUCCEEDED(w.dst->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      t->GetDesc(&dtd);
      t->Release();
      w.dstSub = rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY
                     ? D3D11CalcSubresource(rd.Texture2DArray.MipSlice, rd.Texture2DArray.FirstArraySlice, dtd.MipLevels)
                     : rd.Texture2D.MipSlice;
    }
  }
  if (srv) {
    srv->GetDesc(&sd);
    srv->GetResource(&w.src);
    srv->Release();
    ID3D11Texture2D* t = nullptr;
    if (w.src && SUCCEEDED(w.src->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      t->GetDesc(&stdd);
      t->Release();
      w.srcSub = sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY
                     ? D3D11CalcSubresource(sd.Texture2DArray.MostDetailedMip, sd.Texture2DArray.FirstArraySlice,
                                            stdd.MipLevels)
                     : sd.Texture2D.MostDetailedMip;
    }
  }
  w.vp = vp;
  Log("swap probe: view %d CopyToHMDPass first draw: RTV %s (%d) dim %d on texture %s (%d) %ux%u array %u sub %u; "
      "PS SRV0 %s (%d) on texture %s (%d) %ux%u; viewport %.0f,%.0f %.0fx%.0f",
      v, ProbeFmtName(rd.Format), static_cast<int>(rd.Format), static_cast<int>(rd.ViewDimension),
      ProbeFmtName(dtd.Format), static_cast<int>(dtd.Format), dtd.Width, dtd.Height, dtd.ArraySize, w.dstSub,
      ProbeFmtName(sd.Format), static_cast<int>(sd.Format), ProbeFmtName(stdd.Format), static_cast<int>(stdd.Format),
      stdd.Width, stdd.Height, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height);
}
// CopyToHMDPass end: a 64 x 64 box of the source against the same box of the target (1:1 copy).
void SwapProbeEnd(int v) {
  State& s = g_s;
  SwapSeen& w = g_spSeen;
  if (w.dst && w.src && s.dev) {
    ID3D11Texture2D *dt = nullptr, *st = nullptr;
    w.dst->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&dt));
    w.src->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&st));
    if (dt && st) {
      D3D11_TEXTURE2D_DESC dd{}, sd{};
      dt->GetDesc(&dd);
      st->GetDesc(&sd);
      const UINT cx = static_cast<UINT>(w.vp.TopLeftX + w.vp.Width / 2);
      const UINT cy = static_cast<UINT>(w.vp.TopLeftY + w.vp.Height / 2);
      const bool oneToOne = std::fabs(w.vp.Width - static_cast<float>(sd.Width)) < 1 &&
                            std::fabs(w.vp.Height - static_cast<float>(sd.Height)) < 1;
      const UINT sx = static_cast<UINT>(w.vp.Width / 2), sy = static_cast<UINT>(w.vp.Height / 2);
      const D3D11_BOX db{cx - 32, cy - 32, 0, cx + 32, cy + 32, 1}, sb{sx - 32, sy - 32, 0, sx + 32, sy + 32, 1};
      ProbeMap dm, sm;
      const bool fit = cx >= 32 && cy >= 32 && sx >= 32 && sy >= 32 && cx + 32 <= dd.Width && cy + 32 <= dd.Height &&
                       sx + 32 <= sd.Width && sy + 32 <= sd.Height;
      const bool ok = fit && ProbeReadTex(dt, w.dstSub, &db, dm) && ProbeReadTex(st, w.srcSub, &sb, sm);
      if (ok) {
        std::vector<uint8_t> a(64 * 64 * 4), b(64 * 64 * 4);
        for (int y = 0; y < 64; ++y) {
          memcpy(&a[y * 256], static_cast<const uint8_t*>(sm.m.pData) + y * sm.m.RowPitch, 256);
          memcpy(&b[y * 256], static_cast<const uint8_t*>(dm.m.pData) + y * dm.m.RowPitch, 256);
        }
        const cgrade::CopyClass c = cgrade::ClassifyCopy(a.data(), b.data(), 64 * 64);
        double ma = 0, mb = 0;
        int dark = 0, darkEq = 0;
        for (int i = 0; i < 64 * 64; ++i)
          for (int ch = 0; ch < 3; ++ch) {
            ma += a[i * 4 + ch];
            mb += b[i * 4 + ch];
            if (a[i * 4 + ch] < 40) {
              ++dark;
              if (a[i * 4 + ch] == b[i * 4 + ch]) ++darkEq;
            }
          }
        Log("swap probe: view %d 64x64 box (source %u,%u -> target %u,%u, 1:1 %s): channels %d, equal %d, "
            "sRGB-encoded %d, other %d; mean byte source %.2f target %.2f; source bytes < 40: %d (%d equal); "
            "first px source %u %u %u target %u %u %u; verdict %c (A = bytes copied unchanged, B = encoded again)",
            v, sx, sy, cx, cy, oneToOne ? "yes" : "no", c.n, c.equal, c.srgb, c.other, ma / (64 * 64 * 3),
            mb / (64 * 64 * 3), dark, darkEq, a[0], a[1], a[2], b[0], b[1], b[2], cgrade::CopyVerdict(c));
      } else {
        Log("swap probe: view %d: box readback not possible (target %ux%u, source %ux%u)", v, dd.Width, dd.Height,
            sd.Width, sd.Height);
      }
      dm.Done(s.ctx);
      sm.Done(s.ctx);
    }
    if (dt) dt->Release();
    if (st) st->Release();
  }
  if (w.dst) w.dst->Release();
  if (w.src) w.src->Release();
  w = SwapSeen{};
}

// R71: CopyToHMDPass's first draw of view g_fgView (CockpitFgDump): the target and the source, no log.
void FgDraw(const D3D11_VIEWPORT& vp) {
  State& s = g_s;
  g_fgView = -1;
  SwapSeen& w = g_fgSeen;
  if (w.dst || w.src) return;
  ID3D11RenderTargetView* rtv = nullptr;
  s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  ID3D11ShaderResourceView* srv = nullptr;
  s.ctx->PSGetShaderResources(0, 1, &srv);
  if (rtv) {
    D3D11_RENDER_TARGET_VIEW_DESC rd{};
    rtv->GetDesc(&rd);
    rtv->GetResource(&w.dst);
    rtv->Release();
    ID3D11Texture2D* t = nullptr;
    D3D11_TEXTURE2D_DESC td{};
    if (w.dst && SUCCEEDED(w.dst->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      t->GetDesc(&td);
      t->Release();
      w.dstSub = rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY
                     ? D3D11CalcSubresource(rd.Texture2DArray.MipSlice, rd.Texture2DArray.FirstArraySlice, td.MipLevels)
                     : rd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D ? rd.Texture2D.MipSlice : 0;
    }
  }
  if (srv) {
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    srv->GetDesc(&sd);
    srv->GetResource(&w.src);
    srv->Release();
    ID3D11Texture2D* t = nullptr;
    D3D11_TEXTURE2D_DESC td{};
    if (w.src && SUCCEEDED(w.src->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      t->GetDesc(&td);
      t->Release();
      w.srcSub = sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY
                     ? D3D11CalcSubresource(sd.Texture2DArray.MostDetailedMip, sd.Texture2DArray.FirstArraySlice,
                                            td.MipLevels)
                     : sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D ? sd.Texture2D.MostDetailedMip : 0;
    }
  }
  w.vp = vp;
}
// R71: CopyToHMDPass end of view v: DCS's copy is in the stream; the submitted box goes to the dump's record.
void FgEnd(int v) {
  SwapSeen& w = g_fgSeen;
  cmask::FgNoteColour(v, w.dst, w.dstSub, w.vp, w.src, w.srcSub);
  if (w.src && (v == 0 || v == 1)) {  // the fallback of a later frame whose draw is not seen
    if (g_fgLastSrc[v] != w.src) {
      if (g_fgLastSrc[v]) g_fgLastSrc[v]->Release();
      g_fgLastSrc[v] = w.src;
      w.src->AddRef();
    }
    g_fgLastSrcSub[v] = w.srcSub;
    g_fgLastSrcFrame[v] = g_s.frame;
  }
  if (w.dst) w.dst->Release();
  if (w.src) w.src->Release();
  w = SwapSeen{};
}

void ProbeDisarm(bool& own) {
  if (own && !g_trOpen && !g_overlayArm && !g_hdrArmOwn && !g_dumpPass) DisarmOm();
  own = false;
}

// From OnBoundaryInner, before its own work for the boundary (hmdOrd not yet advanced at a CopyToHMDPass end).
void ProbeBoundary(void* pass, bool begin, int k) {
  State& s = g_s;
  const int v = s.hmdOrd;
  static int geoDbg = 0;
  if (k == plod::kGBuffer && begin && cgrade::g_geoOnlyProbe.load(std::memory_order_relaxed) && geoDbg < 24) {
    ++geoDbg;
    Log("probe: GeoOnlyProbe: GBufferPass begin, HMD ordinal %d, last view %d, ctx %p", v, g_geoLastView,
        static_cast<void*>(s.ctx));
  }
  if (v < 0 || v > 3 || !s.ctx) return;
  if (k == plod::kGBuffer) {
    if (begin) {
      g_geoActive = false;
      if (cgrade::g_geoOnlyProbe.load(std::memory_order_relaxed) && (v == 2 || v == 3) && g_geoLastView != v) {
        g_geoActive = true;  // the view's first GBufferPass: the main pass (the decal pass follows)
        ++g_geoPasses;
      }
      g_geoLastView = v;
    } else {
      if (g_geoActive && g_geoPasses % 600 == 1)
        Log("probe: GeoOnlyProbe: %llu focus main G-buffer passes so far, %llu viewports set off target",
            static_cast<unsigned long long>(g_geoPasses), static_cast<unsigned long long>(g_geoVps));
      g_geoActive = false;
    }
    return;
  }
  if (k == plod::kHmd) {
    // R71: CockpitFgDump: views 0 / 1's submitted image (their CopyToHMDPass's first draw arms, its end copies).
    if (begin) {
      g_fgWant = -1;
      if ((v == 0 || v == 1) && g_fgView < 0 && !g_fgSeen.dst && !g_fgSeen.src && cmask::FgColourWanted()) {
        g_fgWant = v;
        if (!g_armTable) g_fgArmOwn = ArmOm(true);
        ArmDraws();
        if (g_drawArmed) {
          g_fgView = v;
        } else {
          g_fgArmMiss++;
          ProbeDisarm(g_fgArmOwn);
        }
      }
    } else {
      g_fgView = -1;
      if (g_fgSeen.dst || g_fgSeen.src) {
        FgEnd(v);
      } else if (g_fgWant == v && (v == 0 || v == 1)) {
        g_fgDrawMiss++;
        if (g_fgLastSrc[v] && g_s.frame - g_fgLastSrcFrame[v] <= 2) {  // the same image target as in the last frame
          cmask::FgNoteColour(v, nullptr, 0, D3D11_VIEWPORT{}, g_fgLastSrc[v], g_fgLastSrcSub[v]);
          g_fgFallback++;
        }
        static int logged = 0;
        if (logged < 8) {
          ++logged;
          Log("cockpit mask: frame-generation dump: view %d CopyToHMDPass without a seen draw (draw arm %s); colour %s",
              v, g_fgArmMiss.load() ? "refused at least once" : "held", g_fgLastSrc[v] ? "from its copy source" : "missing");
        }
      }
      g_fgWant = -1;
      ProbeDisarm(g_fgArmOwn);
      if (!cmask::FgColourWanted())
        for (int i = 0; i < 2; ++i)
          if (g_fgLastSrc[i]) {
            g_fgLastSrc[i]->Release();
            g_fgLastSrc[i] = nullptr;
          }
    }
    if (begin) {
      if (v == 0) {
        if (g_spFramesLeft <= 0) {
          const int r = cgrade::g_swapProbeReq.exchange(0);
          if (r > 0) g_spFramesLeft = std::min(r, 30);
        }
        g_spThisFrame = g_spFramesLeft > 0;
        if (g_spThisFrame) --g_spFramesLeft;
      }
      if (g_spThisFrame && g_spView < 0) {
        if (!g_armTable) g_spArmOwn = ArmOm(true);
        ArmDraws();
        if (g_drawArmed)
          g_spView = v;
        else
          ProbeDisarm(g_spArmOwn);
      }
    } else {
      g_spView = -1;
      if (g_spSeen.dst || g_spSeen.src) SwapProbeEnd(v);
      ProbeDisarm(g_spArmOwn);
      if (v == 3) g_geoLastView = -1;
    }
    return;
  }
  if (k != plod::kOther) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  if (strcmp(n, "ToneMappingPass") != 0) return;
  if (!begin) {
    g_tpView = -1;
    ProbeDisarm(g_tpArmOwn);
    return;
  }
  if (v == 0) {
    if (g_tpFramesLeft <= 0) {
      const int r = cgrade::g_toneProbeReq.exchange(0);
      if (r > 0) {
        g_tpFramesLeft = std::min(r, 600);
        ++g_tpSession;
        for (int i = 0; i < 4; ++i) g_tpHdrDone[i] = g_tpCbDone[i] = false;
        std::wstring base;
        {
          std::lock_guard<std::mutex> lock(ckipd::g_dumpDirMutex);
          base = ckipd::g_dumpBase;
        }
        const size_t at = base.rfind(L"cockpit_frames\\");
        g_tpDir.clear();
        if (at != std::wstring::npos) {
          SYSTEMTIME st;
          GetLocalTime(&st);
          wchar_t sub[48];
          swprintf_s(sub, L"tone_probe\\%04u%02u%02u_%02u%02u%02u\\", st.wYear, st.wMonth, st.wDay, st.wHour,
                     st.wMinute, st.wSecond);
          g_tpRoot = base.substr(0, at) + L"tone_probe\\";
          g_tpDir = base.substr(0, at) + sub;  // R91: made by the config thread with the session's first file
        }
        Log("tone probe: session %d, %d frames, views mask 0x%x, HDR files %d (%ls)", g_tpSession, g_tpFramesLeft,
            cgrade::g_toneProbeViews.load(), cgrade::g_toneProbeHdr.load(), g_tpDir.c_str());
      }
    }
    g_tpThisFrame = g_tpFramesLeft > 0;
    if (g_tpThisFrame) --g_tpFramesLeft;
  }
  if (g_tpThisFrame && (cgrade::g_toneProbeViews.load() & (1 << v)) && g_tpView < 0) {
    if (!g_armTable) g_tpArmOwn = ArmOm(true);
    ArmDraws();
    if (g_drawArmed)
      g_tpView = v;
    else
      ProbeDisarm(g_tpArmOwn);
  }
}
bool ProbesWanted() {
  return g_tpFramesLeft > 0 || g_tpView >= 0 || g_tpArmOwn || g_spFramesLeft > 0 || g_spView >= 0 || g_spArmOwn ||
         g_spSeen.dst || g_spSeen.src || g_geoActive || g_geoLastView >= 0 ||
         g_fgView >= 0 || g_fgArmOwn || g_fgSeen.dst || g_fgSeen.src || cmask::FgColourWanted() ||  // R71
         g_fgLastSrc[0] || g_fgLastSrc[1] ||
         cgrade::g_toneProbeReq.load(std::memory_order_relaxed) > 0 ||
         cgrade::g_swapProbeReq.load(std::memory_order_relaxed) > 0 ||
         cgrade::g_geoOnlyProbe.load(std::memory_order_relaxed) != 0;
}

// ---------------------------------------------------------------------------
// R42 colour modes ([Color] Mode / Timing; color_pass.h). The draw entries are armed in each HMD view's
// ToneMappingPass (its first draw: DCS's tone map, pixel shader swapped for ours by cpass::ToneDrawPre, put back by
// cpass::ToneDrawPost right after) and, while the views' image sizes are learnt, in their CopyToHMDPass (PS SRV 0 =
// the view's LDR image). Nothing is armed while both keys are 0. A fault in our part turns the colour modes off
// (cpass::g_fault), not fixation depth.
// ---------------------------------------------------------------------------
int g_cpView = -1;         // ToneMappingPass of this HMD view is open with our draw arm: its first draw is the tone map
bool g_cpArmOwn = false;
int g_cpDrawView = -1;     // the draw in flight is that view's tone map (ToneDrawPre ran)
int g_cpAct = 0;
int g_cpLearnView = -1;    // CopyToHMDPass of this view: its first draw's PS SRV 0 is the view's image
bool g_cpLearnArmOwn = false;
bool g_cpTpAdded = false;  // R47: the state-call toggle points were added to the arm for this ToneMappingPass
uint64_t g_cpArmFail = 0;  // arms refused (another module's context hooks hold the table)
// r2-nodlss5: this ToneMappingPass's draw arm was another feature's, held already (ArmDraws took nothing); how often.
bool g_cpInherited = false;
std::atomic<uint64_t> g_cpInheritedN{0};
// r2-nodlss5: who held DCS's draw entries at the end of a ToneMappingPass whose tone map went past our hook (the first
// few in a session): proves on the next flight whether d3d11 (and which state) or another module took them.
int g_cpBypassLogs = 0;
void LogBypassOwners(int v) {
  if (g_cpBypassLogs >= 3 || !g_s.ctx) return;
  ++g_cpBypassLogs;
  void** vt = *reinterpret_cast<void***>(g_s.ctx);
  if (g_dSlot[0] < 0)
    for (int k = 0; k < fdexport::kDkCount; ++k) g_dSlot[k] = DcsQv_ContextSlot(fdexport::kDrawNames[k]);
  std::string b;
  for (int k = 0; k < fdexport::kDkCount; ++k) {
    char d[MAX_PATH + 48];
    void* cur = g_dSlot[k] >= 0 ? vt[g_dSlot[k]] : nullptr;
    d3ds::DescribeAddress(cur, d, sizeof(d));
    b += k ? ", " : "";
    b += fdexport::kDrawNames[k];
    b += " ";
    b += cur == DrawHookOf(k) ? "ours" : d;
  }
  static const int ps = DcsQv_ContextSlot("PSSetShaderResources");
  char p[MAX_PATH + 48];
  d3ds::DescribeAddress(ps >= 0 ? vt[ps] : nullptr, p, sizeof(p));
  Log("colour: tone map of view %d went past the hook (%s arm); at the pass end the draw entries were: %s; "
      "PSSetShaderResources %s; table re-validated at arms so far %llu",
      v, g_cpInherited ? "another feature's" : "its own", b.c_str(), p,
      static_cast<unsigned long long>(g_tblRevalidated.load()));
}

// ---------------------------------------------------------------------------
// R94: [Perception] SymbologyTrace (sym_trace.h; dev, measure only). In each HMD view's ToneMappingPass of a learn or
// traced frame the draw entries are armed (as the R41 tone probe does: its own arm when none is held, else nested);
// the first draw learns the tone map's PS SRV0 / RTV 0 and, in a traced frame, copies the source. Nothing runs while
// no session is active (one bool test per boundary).
// ---------------------------------------------------------------------------
int g_stTmView = -1;     // ToneMappingPass of this HMD view is open with the draw arm: its first draw is traced
bool g_stArmOwn = false;
void SymTraceDisarm() {
  if (g_stArmOwn && !g_trOpen && !g_overlayArm && !g_hdrArmOwn && !g_dumpPass && !g_tpArmOwn && !g_spArmOwn &&
      !g_fgArmOwn && !g_cpArmOwn && !g_cpLearnArmOwn)
    DisarmOm();
  g_stArmOwn = false;
}
void SymTraceBoundary(void* pass, bool begin, int k) {
  State& s = g_s;
  symtr::OnBoundary(pass, begin, k);
  if (k == plod::kGBuffer && begin && (g_stTmView >= 0 || g_stArmOwn)) {  // a ToneMappingPass whose end did not come
    g_stTmView = -1;
    SymTraceDisarm();
    return;
  }
  if (k != plod::kOther) return;
  const int v = s.hmdOrd;
  if (v < 0 || v > 3 || !s.ctx) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  if (strcmp(n, "ToneMappingPass") != 0) return;
  if (!begin) {
    g_stTmView = -1;
    SymTraceDisarm();
    return;
  }
  if (!symtr::g_learn || g_stTmView >= 0) return;
  if (!g_armTable) g_stArmOwn = ArmOm(true);
  ArmDraws();
  if (g_drawArmed)
    g_stTmView = v;
  else
    SymTraceDisarm();
}
// The tone map's first draw of view g_stTmView (DrawPre, before the colour pass's pixel shader swap).
void SymTraceToneDraw(const D3D11_VIEWPORT& vp) {
  const int v = g_stTmView;
  g_stTmView = -1;
  symtr::ToneDraw(v, g_s.ctx, vp);
  if (symtr::g_on.load(std::memory_order_relaxed) && symtr::g_tone && g_tpView < 0) {  // the R41 tone probe's lines
    Log("symtrace: frame %llu view %d tone probe:", static_cast<unsigned long long>(symtr::g_frameNo), v);
    g_tpView = v;
    ToneProbeDraw(vp);
  }
}
// fg-ghosting 2026-11-30: [Perception] SymbologyTraceEffects=K (dev, measure only, default 0). In each traced frame
// of a SymbologyTrace session, one HMD view's passes (the lowest bit of SymbologyTraceViews) from its first pass after GBufferLightingPass up to its
// ToneMappingPass have their draw entries armed; every draw is logged (pass, kind, counts, VS / PS objects, blend RT0,
// depth write, targets), and at each change of draw class (VS, PS, render target) the previous class's target is copied
// after it and the new class's target before it (fxNNNN_post / fxNNNN_pre), at most K copies a frame: the difference of a
// class's pre and post copies is what that class drew. To find the draws of lights, flames, vapour and smoke by what
// they draw, then recognise them by their state. Nothing DCS draws changes.
bool g_etrPass = false;       // a traced effects pass of the traced view (g_etrView) is open with the draw arm
bool g_etrArmOwn = false;
bool g_etrAfterLight = false; // the traced view is past GBufferLightingPass
bool g_etrStop = false;       // the traced view reached ToneMappingPass
int g_etrCopies = 0, g_etrSeq = 0, g_etrDraws = 0;
char g_etrPassName[48] = {};
const void* g_etrKeyVs = nullptr;
const void* g_etrKeyPs = nullptr;
ID3D11Resource* g_etrKeyRes = nullptr;  // AddRef'd while a class is open
UINT g_etrKeySub = 0;
uint64_t g_etrFrame = ~0ull;
int g_etrView = 0;  // the traced HMD view: the lowest bit of SymbologyTraceViews (4 = view 2, the left focus view)
void EffectsTraceDisarm() {
  if (g_etrArmOwn && !g_trOpen && !g_overlayArm && !g_hdrArmOwn && !g_dumpPass && !g_tpArmOwn && !g_spArmOwn &&
      !g_fgArmOwn && !g_cpArmOwn && !g_cpLearnArmOwn && !g_stArmOwn && !g_mkArmOwn)
    DisarmOm();
  g_etrArmOwn = false;
}
// The open class's target copied after its draws (it ends here).
void EffectsTraceCloseClass() {
  if (!g_etrKeyRes) return;
  if (g_etrCopies < symtrcfg::g_fx.load(std::memory_order_relaxed)) {
    char tag[32];
    snprintf(tag, sizeof(tag), "fx%04d_post", g_etrSeq);
    if (symtr::Capture(g_etrView, tag, g_etrKeyRes, g_etrKeySub)) ++g_etrCopies;
  }
  g_etrKeyRes->Release();
  g_etrKeyRes = nullptr;
}
void EffectsTraceBoundary(void* pass, bool begin, int k) {
  State& s = g_s;
  if (s.frame != g_etrFrame) {  // a new frame: the window starts over
    g_etrFrame = s.frame;
    g_etrAfterLight = g_etrStop = false;
    g_etrCopies = 0;
    const int vm = symtr::g_views;
    g_etrView = (vm & 1) ? 0 : (vm & 2) ? 1 : (vm & 4) ? 2 : (vm & 8) ? 3 : 0;
  }
  if (s.hmdOrd != g_etrView || !s.ctx) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  if (!begin) {
    if (strcmp(n, "GBufferLightingPass") == 0) g_etrAfterLight = true;
    if (g_etrPass) {
      EffectsTraceCloseClass();
      symtr::Line("X E %s draws %d", g_etrPassName, g_etrDraws);
      g_etrPass = false;
      EffectsTraceDisarm();
    }
    return;
  }
  if (strcmp(n, "ToneMappingPass") == 0) g_etrStop = true;
  if (!g_etrAfterLight || g_etrStop || g_etrPass || k != plod::kOther) return;
  if (!g_armTable) g_etrArmOwn = ArmOm(true);
  ArmDraws();
  if (!g_drawArmed) {
    EffectsTraceDisarm();
    return;
  }
  g_etrPass = true;
  g_etrDraws = 0;
  g_etrKeyVs = g_etrKeyPs = nullptr;
  strncpy_s(g_etrPassName, n, _TRUNCATE);
  symtr::Line("X B %s", n);
}
// A draw in a traced effects pass of the traced view (DrawPre).
void EffectsTraceDraw(int kind, UINT count, UINT inst, ID3D11RenderTargetView* rtv, const D3D11_VIEWPORT& vp) {
  State& s = g_s;
  ID3D11DeviceContext* c = s.ctx;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  c->VSGetShader(&vs, nullptr, nullptr);
  c->PSGetShader(&ps, nullptr, nullptr);
  ID3D11Resource* res = nullptr;
  UINT sub = 0;
  if (rtv) symtr::RtvSub(rtv, &res, &sub);  // res AddRef'd (or null)
  ++g_etrDraws;
  const bool change = vs != g_etrKeyVs || ps != g_etrKeyPs || res != g_etrKeyRes;
  if (change) {
    EffectsTraceCloseClass();
    ++g_etrSeq;
    g_etrKeyVs = vs, g_etrKeyPs = ps;
    g_etrKeyRes = res, g_etrKeySub = sub;
    if (res) res->AddRef();
    if (res && g_etrCopies < symtrcfg::g_fx.load(std::memory_order_relaxed)) {
      char tag[32];
      snprintf(tag, sizeof(tag), "fx%04d_pre", g_etrSeq);
      if (symtr::Capture(g_etrView, tag, res, sub)) ++g_etrCopies;
    }
    // The class's state at its first draw: blend RT0, depth-stencil (depth write), DSV, all render targets.
    ID3D11BlendState* bs = nullptr;
    float bf[4] = {};
    UINT bm = 0;
    c->OMGetBlendState(&bs, bf, &bm);
    D3D11_BLEND_DESC bd{};
    if (bs) bs->GetDesc(&bd), bs->Release();
    ID3D11DepthStencilState* ds = nullptr;
    UINT sref = 0;
    c->OMGetDepthStencilState(&ds, &sref);
    D3D11_DEPTH_STENCIL_DESC dd{};
    if (ds) ds->GetDesc(&dd), ds->Release();
    ID3D11RenderTargetView* rtvs[8] = {};
    ID3D11DepthStencilView* dsv = nullptr;
    c->OMGetRenderTargets(8, rtvs, &dsv);
    int nrt = 0;
    std::string rts;
    for (auto*& r : rtvs)
      if (r) {
        ID3D11Resource* rr = nullptr;
        UINT rs = 0;
        if (symtr::RtvSub(r, &rr, &rs)) rts += " [" + symtr::Describe(rr, rs) + "]";
        if (rr) rr->Release();
        r->Release();
        ++nrt;
      }
    if (dsv) dsv->Release();
    ID3D11ShaderResourceView* srvs[16] = {};
    c->PSGetShaderResources(0, 16, srvs);
    std::string t0 = "none", tall;
    for (int i = 0; i < 16; ++i) {
      if (!srvs[i]) continue;
      ID3D11Resource* sr = nullptr;
      UINT ss = 0;
      D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
      srvs[i]->GetDesc(&sd);
      std::string d = symtr::SrvSub(srvs[i], &sr, &ss) ? symtr::Describe(sr, ss) : std::string("dim ") + std::to_string(sd.ViewDimension);
      if (i == 0) t0 = d;
      // the slot's view format (a depth read is a typeless depth resource viewed as R24X8 / R32 / R32X8X24)
      char b[48];
      snprintf(b, sizeof(b), " t%d:vf%d:", i, static_cast<int>(sd.Format));
      tall += b + (d.find("fmt") != std::string::npos ? d.substr(d.find("fmt") + 4, d.find(" (") - d.find("fmt") - 4) : d);
      if (sr) sr->Release();
      srvs[i]->Release();
    }
    const D3D11_RENDER_TARGET_BLEND_DESC& b = bd.RenderTarget[0];
    symtr::Line("X C %04d %s vs %p ps %p blend %d src %d dst %d op %d write 0x%x depth %d write %d func %d stencil %d dsv %d "
                "vp %.0fx%.0f rts %d%s t0 %s |%s",
                g_etrSeq, g_etrPassName, static_cast<void*>(vs), static_cast<void*>(ps), b.BlendEnable, b.SrcBlend, b.DestBlend,
                b.BlendOp, b.RenderTargetWriteMask, dd.DepthEnable, dd.DepthWriteMask, dd.DepthFunc, dd.StencilEnable,
                dsv ? 1 : 0, vp.Width, vp.Height, nrt, rts.c_str(), t0.c_str(), tall.c_str());
  }
  symtr::Line("X D %04d %d %u %u", g_etrSeq, kind, count, inst);
  if (res) res->Release();
  if (vs) vs->Release();
  if (ps) ps->Release();
}
// [DLSS] EdgeRepairLightMask (dlss_masks.h): in each HMD view's TransparentDecalPass / TransparentPass the draw
// entries are armed; a draw whose blend RT0 is additive (dest ONE or SRC1_COLOR: DCS's lights, flares, flames) is drawn
// a second time, right after DCS's, into the view's mask (R16G16_FLOAT, cleared at the view's first such pass of a frame)
// with a pixel shader that writes 1 and the draw's own depth (dmask::kLmPsSrc, blended MAX: the nearest emitter of a
// pixel), DCS's vertex stage, depth-stencil state and DSV (depth tested, never written): the coverage of DCS's additive
// draws (whole sprites, depth-tested), nothing guessed from colours; the shaders count only its lit texels. The DLSS
// hook gives those pixels the motion of the object they sit on, the neighbour nearest the emitter's own depth
// (dlss_repair.h, injection). DCS's own draw and image are untouched.
bool g_mkPass = false;     // a transparent pass of an HMD view is open with the draw arm
extern bool g_szArmOwn;
extern bool g_cpSynced;
// #61: the masks refused under a D3D wrapper (Tick, config thread; read by MaskBoundary on the render thread).
std::atomic<bool> g_masksRefused{false};
bool g_masksRefusedLogged = false;  // config thread
// The masks' draw arm refused: a wrapper found by Tick (module or object) or fixation depth's own context wrapped.
inline bool MaskHooksRefused() { return g_masksRefused.load(std::memory_order_relaxed) || WrappedTableForMasks(); }
bool g_cycleLogged = false;         // config thread (Tick: the hook-cycle line)
bool g_mkArmOwn = false;
int g_mkView = -1;
bool g_mkReplay = false;   // DrawPre: the draw in flight is drawn again into a mask (g_mkKind 1..4)
::dmask::ReplayKind g_mkKind = ::dmask::kRkNone;  // emitter (additive), premultiplied / plain alpha effect, cockpit glass
int g_mkFxCh = 0;          // kinds 2 / 3: the transmittance channel, 0 (red) attached to an aircraft, 1 (green) unknown kind
// After a kind 2 / 3 replay, the draw is issued once more into the same mask's blue channel with dmask::kFxDepthPsSrc
// (the effect's own depth, blended MAX); set by MaskReplayBegin when that replay is ready, cleared by the next Begin.
bool g_mkDepthNext = false;
ID3D11PixelShader* g_fxDepthPs = nullptr;
ID3D11BlendState* g_fxDepthBlend = nullptr;
bool g_fxDepthOff = false;  // its shader or blend could not be made: the effects carry no depth (no effect-depth replay)
bool g_mkDecal = false;    // the open pass is TransparentDecalPass (terrain decals: no alpha effects there)
// One mask's textures and views per HMD view (the emitter, alpha-effect and glass masks are one each).
struct MaskSet {
  ID3D11Texture2D* tex[4] = {};
  ID3D11RenderTargetView* rtv[4] = {};
  ID3D11ShaderResourceView* srv[4] = {};
  void Release(int v) {
    if (srv[v]) srv[v]->Release(), srv[v] = nullptr;
    if (rtv[v]) rtv[v]->Release(), rtv[v] = nullptr;
    if (tex[v]) tex[v]->Release(), tex[v] = nullptr;
  }
  void Release() {
    for (int v = 0; v < 4; ++v) Release(v);
  }
  // Forgets the objects without releasing them (a device that went away: fixation depth's undrained stop).
  void Forget() { *this = MaskSet{}; }
  bool Any() const { return tex[0] || tex[1] || tex[2] || tex[3]; }
};
MaskSet g_pmMask;  // [DLSS] EdgeRepairParticles: the alpha effects' transmittance and depth
// transmittance *= the draw's: [0] premultiplied (dest SRC_ALPHA), [1] alpha (INV); + 2: into green (unknown kind)
ID3D11BlendState* g_pmBlend[4] = {};
// [DLSS] EdgeRepairGlass: the cockpit glass's transmittance (kind 4), red *= the glass's dual-source SRC1 colour.
bool g_mkCockpit = false;  // the open pass is TransparentCockpitPass (only the glass is recorded there)
MaskSet g_gmMask;
ID3D11BlendState* g_gmBlend = nullptr;
// A per-view mask target of the given size and format, cleared to `clear` (per channel) whenever it is (re)created:
// {0 0 0 0} the emitter mask (R16G16_FLOAT); {1 1 0 0} the alpha effects' (R11G11B10_FLOAT: transmittance 1 in red /
// green, no effect depth in blue); {1 1 1 1} the glass's (R8_UNORM). The clear is made here, at
// each creation, not by the caller comparing texture addresses (a texture recreated at the same address skipped it).
bool EnsureMaskTarget(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D*& tex, ID3D11RenderTargetView*& rtv,
                      ID3D11ShaderResourceView*& srv, UINT w, UINT h, const float (&clear)[4], DXGI_FORMAT fmt,
                      bool* created = nullptr) {
  if (created) *created = false;
  D3D11_TEXTURE2D_DESC cd{};
  if (tex) tex->GetDesc(&cd);
  if (tex && rtv && srv && cd.Width == w && cd.Height == h && cd.Format == fmt) return true;
  if (srv) srv->Release(), srv = nullptr;
  if (rtv) rtv->Release(), rtv = nullptr;
  if (tex) tex->Release(), tex = nullptr;
  D3D11_TEXTURE2D_DESC md{};
  md.Width = w, md.Height = h, md.MipLevels = 1, md.ArraySize = 1, md.SampleDesc.Count = 1;
  md.Format = fmt;
  md.Usage = D3D11_USAGE_DEFAULT;
  md.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  if (FAILED(dev->CreateTexture2D(&md, nullptr, &tex)) || FAILED(dev->CreateRenderTargetView(tex, nullptr, &rtv)) ||
      FAILED(dev->CreateShaderResourceView(tex, nullptr, &srv))) {
    if (srv) srv->Release(), srv = nullptr;
    if (rtv) rtv->Release(), rtv = nullptr;
    if (tex) tex->Release(), tex = nullptr;
    return false;
  }
  ctx->ClearRenderTargetView(rtv, clear);
  if (created) *created = true;
  return true;
}
// The same, one clear value for every channel.
bool EnsureMaskTarget(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D*& tex, ID3D11RenderTargetView*& rtv,
                      ID3D11ShaderResourceView*& srv, UINT w, UINT h, float clear, DXGI_FORMAT fmt, bool* created = nullptr) {
  const float c[4] = {clear, clear, clear, clear};
  return EnsureMaskTarget(dev, ctx, tex, rtv, srv, w, h, c, fmt, created);
}
// The alpha-effect mask's clear (also its per-frame clear, MaskBoundary): transmittance 1, no effect depth.
constexpr float kPartMaskClear[4] = {1.f, 1.f, 0.f, 0.f};
// The replays' colour target: DCS's RTV 0, its texture's description and the viewport origin,
// resolved at a pass's first replay and kept to the pass's end (MaskTargetDrop at its boundaries). The RTV is held
// so its address cannot come back as another target inside the pass; res is identity only (the RTV keeps it).
struct MaskTarget {
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11Resource* res = nullptr;
  D3D11_TEXTURE2D_DESC td{};
  bool tex2d = false;
  uint32_t vx = 0, vy = 0;
};
MaskTarget g_mkTarget;
void CensusDrop();  // [Log] MaskReplayCensus (below)
// [DLSS] ReplayLean (below MaskSaved): the kept targets given back; the pass's CSSetUnorderedAccessViews hook in / out.
void MaskKeepDrop();
void MaskKeepArm();
void MaskKeepDisarm();
void MaskTargetDrop() {
  if (g_mkTarget.rtv) g_mkTarget.rtv->Release();
  g_mkTarget = MaskTarget{};
}
// [DLSS] Instrument: the replays' CPU time on the render thread (dlss_masks.h ReplayCost), per pass kind.
int64_t MaskCostStart() {
  if (!::dmask::g_instr.load(std::memory_order_relaxed)) return 0;
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return q.QuadPart;
}
void MaskCostAdd(int64_t t0, bool replay) {
  if (!t0) return;
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  ::dmask::ReplayCost& r = ::dmask::g_rc[::dmask::ReplayPassIndex(g_mkDecal, g_mkCockpit)];
  (replay ? r.replays : r.seen).fetch_add(1, std::memory_order_relaxed);
  (replay ? r.replayTicks : r.seenTicks).fetch_add(static_cast<uint64_t>(q.QuadPart - t0), std::memory_order_relaxed);
  if (replay) {  // audit 2026-12-14 O1: by replay class too (g_mkKind: the draw's, kept through Begin / End)
    ::dmask::ClassCost& k = ::dmask::g_rcClass[::dmask::ReplayClassOf(g_mkKind)];
    k.replays.fetch_add(1, std::memory_order_relaxed);
    k.ticks.fetch_add(static_cast<uint64_t>(q.QuadPart - t0), std::memory_order_relaxed);
  }
}
uint64_t g_mkFrame[4] = {~0ull, ~0ull, ~0ull, ~0ull};
uint64_t g_mkSizeFrame[4] = {~0ull, ~0ull, ~0ull, ~0ull};  // the frame whose replays set the view's mask size
bool g_mkSizeLogged = false;
UINT g_mkFirstW = 0, g_mkFirstH = 0;  // view 0's first replay target of a frame, as logged last
int g_mkFirstLogs = 0;
MaskSet g_lmMask;  // the emitter mask
ID3D11PixelShader* g_lmPs = nullptr;
ID3D11BlendState* g_lmBlend = nullptr;
bool g_mkBroken = false;
// Diagnostics only: why the DLSS masks stopped for the session (g_mkBroken) or a mask texture could
// not be made; the first few lines of a session (render thread).
int g_mkFailLogs = 0;
void MaskFailLog(const char* what) {
  if (g_mkFailLogs >= 6) return;
  ++g_mkFailLogs;
  Log("dlss masks: %s", what);
}
void MaskTexFailLog(const char* which, UINT w, UINT h) {
  if (g_mkFailLogs >= 6) return;
  ++g_mkFailLogs;
  Log("dlss masks: the %s mask (%ux%u) could not be created: no %s mask for that view this frame", which, w, h, which);
}
void MaskDisarm() {
  if (g_mkArmOwn && g_szView >= 0) g_szArmOwn = true;  // [Color] StarSize still uses this arm: its end takes it out
  else if (g_mkArmOwn && !g_trOpen && !g_overlayArm && !g_hdrArmOwn && !g_dumpPass && !g_tpArmOwn && !g_spArmOwn &&
      !g_fgArmOwn && !g_cpArmOwn && !g_cpLearnArmOwn && !g_stArmOwn && !g_etrArmOwn)
    DisarmOm();
  g_mkArmOwn = false;
}
void MaskClsCacheRelease();  // R2 (below MaskDraw's helpers)
void MaskClsCachePrune();
void MaskRelease() {
  AcquireSRWLockExclusive(&::dmask::g_masksLock);  // no DLSS evaluation holds a mask view unreferenced now
  for (auto& vm : ::dmask::g_viewMasks) vm = ::dmask::ViewMasks{};
  g_lmMask.Release(), g_pmMask.Release(), g_gmMask.Release();
  ReleaseSRWLockExclusive(&::dmask::g_masksLock);
  for (auto*& b : g_pmBlend) if (b) b->Release(), b = nullptr;
  if (g_gmBlend) g_gmBlend->Release(), g_gmBlend = nullptr;
  if (g_lmPs) g_lmPs->Release(), g_lmPs = nullptr;
  if (g_lmBlend) g_lmBlend->Release(), g_lmBlend = nullptr;
  if (g_fxDepthPs) g_fxDepthPs->Release(), g_fxDepthPs = nullptr;
  if (g_fxDepthBlend) g_fxDepthBlend->Release(), g_fxDepthBlend = nullptr;
  g_fxDepthOff = false;
  MaskClsCacheRelease();  // R2: the classification cache's references
}
// [DLSS] EdgeRepairParticles / EdgeRepairGlass turned 0 (or the injection stopped, dmask::g_fxOn): the
// part's masks are no longer drawn nor cleared (MaskBoundary) and go here, at a pass boundary outside a mask pass,
// under the registry's exclusive lock (no evaluation holds their views unreferenced). Recreated at the part's next draw.
void MaskPartsDrop() {
  if (g_mkPass || g_mkArmOwn) return;
  const bool pmDrop = g_pmMask.Any() && !::dmask::PartMasksOn();
  const bool gmDrop = g_gmMask.Any() && !::dmask::GlassMasksOn();
  if (!pmDrop && !gmDrop) return;
  AcquireSRWLockExclusive(&::dmask::g_masksLock);
  for (int v = 0; v < 4; ++v) {
    if (pmDrop) ::dmask::g_viewMasks[v].psrv = nullptr, g_pmMask.Release(v);
    if (gmDrop) ::dmask::g_viewMasks[v].gsrv = nullptr, g_gmMask.Release(v);
  }
  ReleaseSRWLockExclusive(&::dmask::g_masksLock);
  namespace P = ::dlssv::life::drep::part;
  Log("dlss repair: %s%s%s mask textures released (the part is off)", pmDrop ? P::Name(P::kWingVapour) : "",
      pmDrop && gmDrop ? " and " : "", gmDrop ? P::Name(P::kCockpitGlass) : "");
}
void MaskBoundary(void* pass, bool begin, int k) {
  State& s = g_s;
  MaskKeepDrop();  // ReplayLean: nothing of DCS's targets is kept across any pass boundary
  if (k != plod::kOther) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  const bool cockpit = strcmp(n, "TransparentCockpitPass") == 0;
  const bool transparent = strcmp(n, "TransparentPass") == 0 || strcmp(n, "TransparentDecalPass") == 0 ||
                           (cockpit && (::dmask::GlassMasksOn() || g_mkPass));
  if (!transparent) return;
  MaskTargetDrop();  // the replays' cached target lives within one pass
  MaskKeepDisarm();
  CensusDrop();      // [Log] MaskReplayCensus: consecutive replays of one pass only
  if (begin) g_mkDecal = strcmp(n, "TransparentDecalPass") == 0, g_mkCockpit = cockpit;
  if (!begin) {
    if (g_mkPass) {
      g_mkPass = false;
      g_mkView = -1;
      MaskDisarm();
    }
    return;
  }
  const int v = s.hmdOrd;
  if (v < 0 || v > 3 || !s.ctx || g_mkBroken || !::dmask::g_masksOn.load(std::memory_order_relaxed)) return;
  if (MaskHooksRefused()) return;  // #61: a D3D wrapper
  if (g_mkFrame[v] != s.frame) {  // the view's first transparent pass of this frame: its mask starts empty
    g_mkFrame[v] = s.frame;
    if (v == 0 && (s.frame & 31) == 0) MaskClsCachePrune();  // R2: objects DCS released leave the cache
    if (g_pmMask.rtv[v] && ::dmask::PartMasksOn())  // a part turned off is not cleared (released at a boundary)
      s.ctx->ClearRenderTargetView(g_pmMask.rtv[v], kPartMaskClear);  // transmittance 1 (nothing drawn), no effect depth
    if (g_gmMask.rtv[v] && ::dmask::GlassMasksOn()) {
      const float one[4] = {1.f, 1.f, 1.f, 1.f};
      s.ctx->ClearRenderTargetView(g_gmMask.rtv[v], one);
    }
    if (g_lmMask.rtv[v]) {
      const float z[4] = {};
      s.ctx->ClearRenderTargetView(g_lmMask.rtv[v], z);
      LARGE_INTEGER q;
      QueryPerformanceCounter(&q);
      ::dmask::g_viewMasks[v].qpc = q.QuadPart;
      ::dmask::g_viewMasks[v].frame = s.frame;
      ::dmask::g_frame.store(s.frame, std::memory_order_relaxed);
      ::dmask::g_lmFrames.fetch_add(1, std::memory_order_relaxed);
    }
  }
  if (g_mkPass) return;
  if (!g_armTable) g_mkArmOwn = ArmOm(true);
  ArmDraws();
  if (!g_drawArmed) {
    MaskDisarm();
    return;
  }
  g_mkPass = true;
  g_mkView = v;
  MaskKeepArm();
  if (::dmask::g_instr.load(std::memory_order_relaxed))
    ::dmask::g_rc[::dmask::ReplayPassIndex(g_mkDecal, g_mkCockpit)].passes.fetch_add(1, std::memory_order_relaxed);
}
// DrawPre, in such a pass: is this draw an emitter (additive blend RT0), or, with [DLSS] EdgeRepairParticles, an alpha
// effect (premultiplied ONE / SRC_ALPHA: Bazar\shaders\ParticleSystem2's clusters such as the overwing vapour; plain
// SRC_ALPHA / INV_SRC_ALPHA: model cards such as the F-4E's wing vapour, LERX vortices)? Or a missile's flame
// (ONE / INV_SRC_ALPHA, an emitter). Smoke, exhaust and contrails share those blends but are world-anchored: classified
// and counted, never replayed (below). A full-screen Draw (3 or 4 vertices on triangles, no GS /
// HS: dmask::IsComposeDraw) is a compose, never an effect of its own; TransparentDecalPass is left out (its
// alpha draws are terrain decals: a fg-particles cockpit trace showed one tinting 100k px of ground). An alpha effect
// is replayed only when attached to an aircraft or of an unknown kind (dmask::ClassifyAlphaDraw, each its own channel).
// R2 (perf-ground 2026-12-03): what MaskDraw reads from D3D11 objects that cannot change (a blend state's RT0 blend,
// a VS t0 view's buffer shape), cached per object on the render thread. Each key holds a reference, so its address
// cannot come back as another object while cached: a hit is the value GetDesc would give. At most kCap entries; an
// entry whose only reference is ours (DCS released the object) goes at the next Prune (every 32 frames, at a full
// cache, and with the masks: MaskRelease); a cache still full after a prune is emptied. Open addressing, 2x slots.
template <class K, class V>
struct ClsCache {
  static constexpr int kCap = 256, kSlots = 512;
  K* key[kSlots] = {};
  V val[kSlots] = {};
  int n = 0;
  static int Slot(const void* k) {
    return static_cast<int>((reinterpret_cast<uintptr_t>(k) >> 4) * 0x9e3779b97f4a7c15ull >> 55);  // 9 bits
  }
  bool Find(const K* k, V* v) const {
    for (int i = Slot(k), probe = 0; probe < kSlots; ++probe, i = (i + 1) & (kSlots - 1)) {
      if (!key[i]) return false;
      if (key[i] == k) return *v = val[i], true;
    }
    return false;
  }
  void Put(K* k, const V& v) {
    if (n >= kCap) Prune();
    if (n >= kCap) Release();
    int i = Slot(k);
    while (key[i] && key[i] != k) i = (i + 1) & (kSlots - 1);
    if (key[i]) return;
    k->AddRef();
    key[i] = k, val[i] = v, ++n;
  }
  // Drops the entries DCS no longer holds (our reference the last public one) and rebuilds the table.
  void Prune() {
    K* keep[kCap];
    V kv[kCap];
    int m = 0;
    for (int i = 0; i < kSlots; ++i) {
      if (!key[i]) continue;
      key[i]->AddRef();
      const ULONG refs = key[i]->Release();
      if (refs <= 1) key[i]->Release();
      else if (m < kCap) keep[m] = key[i], kv[m] = val[i], ++m;
      else key[i]->Release();
      key[i] = nullptr;
    }
    n = 0;
    for (int j = 0; j < m; ++j) {
      int i = Slot(keep[j]);
      while (key[i]) i = (i + 1) & (kSlots - 1);
      key[i] = keep[j], val[i] = kv[j], ++n;
    }
  }
  void Release() {
    for (K*& k : key) if (k) k->Release(), k = nullptr;
    n = 0;
  }
  void Forget() {  // the device went away undrained: dropped without a Release (as the masks)
    for (K*& k : key) k = nullptr;
    n = 0;
  }
};
struct T0Shape {
  bool structured = false;
  uint32_t stride = 0;
};
ClsCache<ID3D11BlendState, ::dmask::RtBlend> g_clsBlend;
ClsCache<ID3D11ShaderResourceView, T0Shape> g_clsT0;
void MaskClsCacheRelease() { g_clsBlend.Release(), g_clsT0.Release(); }
void MaskClsCacheForget() { g_clsBlend.Forget(), g_clsT0.Forget(); }
void MaskClsCachePrune() { g_clsBlend.Prune(), g_clsT0.Prune(); }
// The VS t0 view's buffer shape, as AlphaDrawSigNow always read it (a structured buffer and its stride, else none).
T0Shape T0ShapeOf(ID3D11ShaderResourceView* t0) {
  T0Shape sh;
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  t0->GetDesc(&sd);
  if (sd.ViewDimension == D3D11_SRV_DIMENSION_BUFFER || sd.ViewDimension == D3D11_SRV_DIMENSION_BUFFEREX) {
    ID3D11Resource* r = nullptr;
    t0->GetResource(&r);
    D3D11_RESOURCE_DIMENSION dim{};
    if (r) r->GetType(&dim);
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
      D3D11_BUFFER_DESC bd{};
      static_cast<ID3D11Buffer*>(r)->GetDesc(&bd);
      sh.structured = (bd.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) != 0;
      sh.stride = sh.structured ? bd.StructureByteStride : 0u;
    }
    if (r) r->Release();
  }
  return sh;
}
// The bound pipeline's shape for an alpha-blended draw (render thread, in DrawPre): what ClassifyAlphaDraw reads.
::dmask::AlphaDrawSig AlphaDrawSigNow(int blendKind) {
  ID3D11DeviceContext* c = g_s.ctx;
  ::dmask::AlphaDrawSig sg;
  sg.kind = blendKind;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11HullShader* hs = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer* vb = nullptr;
  UINT stride = 0, off = 0;
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  c->GSGetShader(&gs, nullptr, nullptr);
  c->HSGetShader(&hs, nullptr, nullptr);
  c->IAGetInputLayout(&il);
  c->IAGetVertexBuffers(0, 1, &vb, &stride, &off);
  c->IAGetPrimitiveTopology(&topo);
  sg.gs = gs != nullptr, sg.hs = hs != nullptr, sg.inputLayout = il != nullptr;
  sg.stride0 = vb ? stride : 0u;
  sg.topology = static_cast<int>(topo);
  if (gs) gs->Release();
  if (hs) hs->Release();
  if (il) il->Release();
  if (vb) vb->Release();
  // The VS's t0: a model's sbPositions (no GS / HS), a cluster's sbParticles (GS: its stride tells overwing vapour from
  // the other clusters). Read only where the class can depend on it (the GS + HS shapes never do).
  if (!(sg.gs && sg.hs)) {
    ID3D11ShaderResourceView* t0 = nullptr;
    c->VSGetShaderResources(0, 1, &t0);
    if (t0) {
      T0Shape sh;
      if (::dmask::g_replayLegacy.load(std::memory_order_relaxed)) {
        sh = T0ShapeOf(t0);
      } else if (g_clsT0.Find(t0, &sh)) {
        LeanAdd(::dmask::g_clsHits, kHlLocks);
      } else {
        sh = T0ShapeOf(t0);
        g_clsT0.Put(t0, sh);
        LeanAdd(::dmask::g_clsMisses, kHlLocks);
      }
      sg.vsT0Structured = sh.structured;
      sg.vsT0Stride = sh.stride;
      t0->Release();
    }
  }
  return sg;
}
// The RT0 blend as dmask::BlendKindOf reads it (its constants are D3D11's).
static_assert(::dmask::kBlZero == D3D11_BLEND_ZERO && ::dmask::kBlOne == D3D11_BLEND_ONE &&
                  ::dmask::kBlSrcAlpha == D3D11_BLEND_SRC_ALPHA && ::dmask::kBlInvSrcAlpha == D3D11_BLEND_INV_SRC_ALPHA &&
                  ::dmask::kBlSrc1Color == D3D11_BLEND_SRC1_COLOR && ::dmask::kOpAdd == D3D11_BLEND_OP_ADD,
              "dmask blend constants");
static_assert(::dmask::kTopoPointList == D3D11_PRIMITIVE_TOPOLOGY_POINTLIST &&
                  ::dmask::kTopoTriList == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST &&
                  ::dmask::kTopoTriStrip == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP &&
                  ::dmask::kTopoPatch1 == D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST &&
                  ::dmask::kTopoPatch2 == D3D11_PRIMITIVE_TOPOLOGY_2_CONTROL_POINT_PATCHLIST,
              "dmask topology constants");
static_assert(::dmask::kPartMaskFormat == DXGI_FORMAT_R11G11B10_FLOAT, "dmask alpha-effect mask format");
inline ::dmask::RtBlend RtBlendOf(const D3D11_RENDER_TARGET_BLEND_DESC& r) {
  ::dmask::RtBlend b;
  b.enable = r.BlendEnable != FALSE;
  b.src = r.SrcBlend, b.dst = r.DestBlend, b.op = r.BlendOp, b.srcA = r.SrcBlendAlpha, b.dstA = r.DestBlendAlpha;
  return b;
}
// RtLeanOff 8192 (E2 / E3, MASK_REPLAY.md): the replays reuse what this draw's classification read. Off with the bit
// set and with [DLSS] ReplayLegacy (the replays as before R1-R2).
inline bool MaskReuse() { return SmallRt(kSr3MaskReplay) && !::dmask::g_replayLegacy.load(std::memory_order_relaxed); }
void MaskDrawBody(int kind, UINT count, ID3D11BlendState* bs);
// E2: the blend state MaskDraw read goes to MaskReplayBegin (g_mkCarry, with its reference) when the draw is replayed
// with the reuse on; else it is released here as before. Nothing is bound between this read and Begin's use: the rest of
// DrawPre reads only (or swaps a tone map's shader in the colour pass, never a mask pass), then DCS's own draw.
void MaskDraw(int kind, UINT count) {
  g_mkKind = ::dmask::kRkNone;
  g_mkReplay = false;
  g_mkDepthNext = false;
  if (g_mkCarry.bs) MaskCarryDrop();  // (an earlier draw's, should none be left: never carried over)
  ID3D11BlendState* bs = nullptr;
  float f[4];
  UINT m = 0;
  g_s.ctx->OMGetBlendState(&bs, f, &m);
  if (!bs) return;
  MaskDrawBody(kind, count, bs);
  if (g_mkReplay && MaskReuse()) {
    g_mkCarry.bs = bs;  // the reference OMGetBlendState gave, handed on
    g_mkCarry.bf[0] = f[0], g_mkCarry.bf[1] = f[1], g_mkCarry.bf[2] = f[2], g_mkCarry.bf[3] = f[3];
    g_mkCarry.bm = m;
  } else {
    bs->Release();
  }
}
void MaskDrawBody(int kind, UINT count, ID3D11BlendState* bs) {
  ::dmask::RtBlend rb;  // RT0's blend (R2: from the cache of blend states already read)
  if (::dmask::g_replayLegacy.load(std::memory_order_relaxed) || !g_clsBlend.Find(bs, &rb)) {
    D3D11_BLEND_DESC d{};
    bs->GetDesc(&d);
    rb = RtBlendOf(d.RenderTarget[0]);
    if (!::dmask::g_replayLegacy.load(std::memory_order_relaxed)) {
      g_clsBlend.Put(bs, rb);
      LeanAdd(::dmask::g_clsMisses, kHlLocks);
    }
  } else {
    LeanAdd(::dmask::g_clsHits, kHlLocks);
  }
  // (bs: released or handed on by the caller, MaskDraw)
  if (g_mkCockpit) {  // TransparentCockpitPass: only the glass (dmask::IsGlassBlend)
    if (::dmask::IsGlassBlend(rb) && ::dmask::GlassMasksOn()) g_mkKind = ::dmask::kRkGlass;
    g_mkReplay = g_mkKind != ::dmask::kRkNone;
    return;
  }
  // The blend kind (dmask::BlendKindOf: emitters additive or dest SRC1_COLOR without the ship wakes' foam; premultiplied
  // and plain alpha effects; ONE / INV_SRC_ALPHA "over" draws).
  const int bk = ::dmask::BlendKindOf(rb);
  const bool emOn = ::dmask::g_emOn.load(std::memory_order_relaxed);  // neither the repair nor the lights: not drawn
  if (bk == ::dmask::kBkEmitter) {
    g_mkKind = emOn ? ::dmask::kRkEmitter : ::dmask::kRkNone;
  } else if (bk == ::dmask::kBkOver) {
    // A missile's flame (missileFlame.fx, ONE / INV_SRC_ALPHA in TransparentPass) is an emitter; cbuExplosion.fx's
    // puffs share the blend but not the shape (dmask::IsMissileFlame) and stay out.
    if (emOn && !g_mkDecal && ::dmask::IsMissileFlame(AlphaDrawSigNow(bk))) g_mkKind = ::dmask::kRkEmitter;
  } else if ((bk == ::dmask::kBkPremult || bk == ::dmask::kBkAlpha) && !g_mkDecal && ::dmask::PartMasksOn()) {
    const ::dmask::AlphaDrawSig sg = AlphaDrawSigNow(bk);
    // Only a full-screen compose is left out (a Draw of <= 4 vertices on triangles, no GS / HS): a LERX patch draw
    // or a GS draw of a few vapour points is an effect.
    if (!::dmask::IsComposeDraw(kind == fdexport::kDkDraw, count, sg)) {
      // By the draw's pipeline shape (dmask::ClassifyAlphaDraw): world-anchored effects are not replayed (they keep
      // DCS's camera-only motion), attached ones go into red (full reach), unknown kinds into green (short reach).
      const int cls = ::dmask::ClassifyAlphaDraw(sg);
      ::dmask::g_pmClass[cls].fetch_add(1, std::memory_order_relaxed);
      g_mkKind = ::dmask::ReplayKindOfAlphaBlend(bk, cls);
      g_mkFxCh = cls == ::dmask::kFxUnknown ? 1 : 0;
    }
  }
  g_mkReplay = g_mkKind != ::dmask::kRkNone;
}
// Right after DCS's emitter draw: the mask bound in place of DCS's targets (same DSV), our pixel shader, no blend; the
// caller issues the same draw again; MaskReplayEnd puts DCS's state back.
struct MaskSaved {
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  // DCS's output-merger UAVs (OMSetRenderTargetsAndUnorderedAccessViews): the replay's own bind unbinds them, so they
  // are put back with the targets (dlss_validate_test.h). Every slot the device has: 64 on feature level 11.1
  // (D3D11_1_UAV_SLOT_COUNT), else 8 (D3D11_PS_CS_UAV_REGISTER_COUNT); nUav of them were read.
  ID3D11UnorderedAccessView* uav[D3D11_1_UAV_SLOT_COUNT] = {};
  UINT nUav = 0;
  ID3D11BlendState* bs = nullptr;
  float bf[4] = {};
  UINT bm = 0;
  ID3D11PixelShader* ps = nullptr;
  ID3D11ClassInstance* inst[256] = {};
  UINT nInst = 256;
  // E3 (RtLeanOff 8192): false when the pixel shader was not read (the glass replay keeps DCS's): MaskReplayEnd does
  // not set it again. Every save sets it (MaskSavedReset's short path does not clear the block).
  bool psRead = true;
  // [DLSS] ReplayLean: the targets and DSV above are g_mkKeep's (its references: never released from here).
  bool omKept = false;
  // ReplayLean: these targets may be kept for the next replay; the counters as they were before the getter.
  bool omKeep = false;
  uint64_t omEpoch = 0, omTouch = 0;
};
MaskSaved g_mkSaved;
// [DLSS] ReplayVerify with E3: the glass replay's pixel shader and class instances as Begin read them (the read E3
// leaves out), compared with what End finds bound; released in End (or by MaskSavedDrop).
struct MaskPsCheck {
  ID3D11PixelShader* ps = nullptr;
  ID3D11ClassInstance* inst[256] = {};
  UINT nInst = 0;
  bool held = false;
  void Drop() {
    if (ps) ps->Release();
    for (UINT i = 0; i < nInst && i < 256; ++i) if (inst[i]) inst[i]->Release();
    *this = MaskPsCheck{};
  }
};
MaskPsCheck g_mkPsCheck;
bool g_mkBound = false;  // DCS's targets / blend / PS are swapped for the replay (MaskReplayEnd puts them back)
// Small render-thread round, kSrMaskSave (config.inc): true while g_mkSaved holds no reference and every pointer slot of
// it is null (set only where the code has just released and nulled every slot it filled: the end of MaskReplayEnd,
// MaskReplayBegin's two early returns, MaskSavedDropSeh). A replay's save then sets only the scalars MaskSaved{} sets
// instead of clearing the whole 2.7 KB block (256 class-instance slots, 64 UAV slots): the same bytes either way.
bool g_mkSavedClean = true;
uint64_t g_mkSaveFast = 0, g_mkSaveFull = 0;  // saves that took the short reset / the whole clear (tests, bench)
inline void MaskSavedReset(MaskSaved& sv) {
  if (g_mkSavedClean && SmallRt(kSrMaskSave)) {
    sv.nUav = 0;
    sv.bf[0] = sv.bf[1] = sv.bf[2] = sv.bf[3] = 0.f;
    sv.bm = 0;
    sv.nInst = 256;
    sv.omKept = sv.omKeep = false;
    ++g_mkSaveFast;
  } else {
    sv = MaskSaved{};
    ++g_mkSaveFull;
  }
  g_mkSavedClean = false;
}
// [DLSS] ReplayLean: DCS's targets across the replays of one pass (MASK_REPLAY.md E1, with its proof). What a replay
// read and its End bound again is still bound at the next replay unless something changed the output merger in between;
// then the getter (8 RTVs, the DSV, up to 64 UAV slots), its AddRefs and the Releases are left out. The restore is not:
// DCS's targets are set again after every replay, kept or read.
// What changes the output merger on an immediate context, and how a reuse knows it did not happen:
//  - OMSetRenderTargets, OMSetRenderTargetsAndUnorderedAccessViews: OmHook / OmUavHook count them (g_mkOmEpoch), and so
//    does every arm that puts those hooks in. d3d11 rewriting the table takes them out for the rest of the arm, and the
//    reuse looks at the entries themselves: no hook, no reuse.
//  - CSSetUnorderedAccessViews: d3d11 unbinds an output-merger view of the same resource with no OM call. Hooked for the
//    pass (MkCsUavHook), or asub_grid.h's standing hook there counts it.
//  - ClearState, ExecuteCommandList (either restore flag), SwapDeviceContextState: split_filter.h's context table guard,
//    wanted by fixation depth itself, counts them (d3ds::g_omTouch). Not in the table: no reuse.
//  - Shader resource, vertex, index and constant buffer binds never unbind an output: d3d11 binds null there instead
//    (tested: dlss_validate_test.h). SOSetTargets takes buffers only and the kept targets are textures (checked).
//  - A destroyed view or texture: not while bound, and the kept ones hold references.
//  - Output-merger UAVs bound beside the targets: nothing is kept.
// Any pass boundary drops it (nothing survives into another pass, a resize or a mission change).
// ASSUMED, not proven: no call reaches DCS's immediate context past its table inside a transparent pass (d3d11's own
// entries called by a third party that saved them, a DXGI Present of a flip-model back buffer, Direct2D or video
// interop). [DLSS] ReplayVerify reads the targets again at every reuse, counts a difference and puts the fresh ones back.
struct MaskKeep {
  bool have = false;
  ID3D11RenderTargetView* rtv[8] = {};  // references
  ID3D11DepthStencilView* dsv = nullptr;
  uint64_t epoch = 0, touch = 0;
};
MaskKeep g_mkKeep;
uint64_t g_mkOmEpoch = 0;        // render thread
void** g_mkKeepVt = nullptr;     // the context table watched in this pass (null: nothing is kept)
void* g_mkCsUavWant = nullptr;   // the CSSetUnorderedAccessViews entry that counts in this pass
using CsUavFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, ID3D11UnorderedAccessView* const*, const UINT*);
CsUavFn g_mkCsUavOrig = nullptr;
int g_mkCsUavSlot = -1;
bool g_mkCsUavIn = false;        // MkCsUavHook is in g_mkKeepVt
void STDMETHODCALLTYPE MkCsUavHook(ID3D11DeviceContext* c, UINT s, UINT n, ID3D11UnorderedAccessView* const* u, const UINT* ic) {
  HookBusy busy;
  g_mkCsUavOrig(c, s, n, u, ic);
  if (HookMine(c)) ++g_mkOmEpoch;
}
inline bool ReplayLean() { return MaskReuse() && ::dmask::g_replayLean.load(std::memory_order_relaxed); }
// Every entry that can change the output merger is under a hook that counts it, now and (each is lost for good in this
// pass when d3d11 rewrites the table) since the pass's begin.
inline bool MaskKeepWatched() {
  void** const vt = g_mkKeepVt;
  return vt && *reinterpret_cast<void***>(g_s.ctx) == vt && vt[g_omSlot] == reinterpret_cast<void*>(&OmHook) &&
         vt[g_omUavSlot] == reinterpret_cast<void*>(&OmUavHook) && vt[g_mkCsUavSlot] == g_mkCsUavWant &&
         vt[sfilt::g_slot[sfilt::kHClearState]] == sfilt::kHooks[sfilt::kHClearState] &&
         vt[sfilt::g_slot[sfilt::kHExecuteCommandList]] == sfilt::kHooks[sfilt::kHExecuteCommandList] &&
         vt[sfilt::g_slot[sfilt::kHSwap]] == sfilt::kHooks[sfilt::kHSwap];
}
void MaskKeepDrop() {
  if (!g_mkKeep.have) return;
  for (auto*& r : g_mkKeep.rtv) if (r) r->Release(), r = nullptr;
  if (g_mkKeep.dsv) g_mkKeep.dsv->Release(), g_mkKeep.dsv = nullptr;
  g_mkKeep.have = false;
}
// At a transparent pass's begin, after its arm (MaskBoundary), only with the key.
void MaskKeepArm() {
  if (!ReplayLean() || !g_s.ctx || !g_armTable || !sfilt::GuardActive() || g_fault.Stopped()) return;
  void** const vt = *reinterpret_cast<void***>(g_s.ctx);
  if (vt != g_armTable || vt != sfilt::g_table || g_omSlot < 0 || g_omUavSlot < 0) return;
  if (g_mkCsUavSlot < 0) g_mkCsUavSlot = DcsQv_ContextSlot("CSSetUnorderedAccessViews");
  if (g_mkCsUavSlot < 0) return;
  void* const cur = vt[g_mkCsUavSlot];
  g_mkKeepVt = vt;
  if (cur == d3ds::g_csUavHook) {  // asub_grid.h's, over d3d11's: it counts
    g_mkCsUavWant = cur;
  } else if (InD3d11(cur)) {  // never over another hook (R47 / R48)
    g_mkCsUavOrig = reinterpret_cast<CsUavFn>(cur);
    g_mkCsUavWant = reinterpret_cast<void*>(&MkCsUavHook);
    FdWriteSlot(&vt[g_mkCsUavSlot], g_mkCsUavWant);
    g_mkCsUavIn = true;
  } else {
    g_mkKeepVt = nullptr;
  }
}
// The hook out (d3d11's entry stays when it rewrote the table since) and nothing kept any more.
void MaskKeepUnhook() {
  if (g_mkCsUavIn && g_mkKeepVt[g_mkCsUavSlot] == reinterpret_cast<void*>(&MkCsUavHook))
    FdWriteSlot(&g_mkKeepVt[g_mkCsUavSlot], reinterpret_cast<void*>(g_mkCsUavOrig));
  g_mkCsUavIn = false;
  g_mkKeepVt = nullptr;
}
void MaskKeepDisarm() {
  MaskKeepUnhook();
  MaskKeepDrop();
}
// The uninstall's second step, after StopRearmsAndWait: our entries leave the table, then the calls still inside are
// waited for (one that began before the stop runs our code in full: the mask replays use the kept targets, masks and
// shaders), so nothing they can touch goes before this returns true. A call that read our entry and was held up for
// longer than this comes in later and only forwards (the stop bit). False: one is still inside, or an arm stays in
// (DisarmOm: a cockpit pass still open).
bool EntriesOutAndWait(int ms) {
  MaskKeepUnhook();
  DisarmOm();  // a pass that began before the callback went out (draw entries too)
  Sleep(20);   // a call that read our entry from the table before: most are in and out by now
  return StopRearmsAndWait(ms) && !g_armTable;
}
// FinishUninstall, with nothing inside: an entry of ours that a stalled re-arm or arm wrote after EntriesOutAndWait
// had taken them out (no arm knows it any more) goes back to what it forwards to.
void SweepEntries() {
  if (!g_s.ctx) return;
  void** const vt = *reinterpret_cast<void***>(g_s.ctx);
  auto back = [vt](int slot, void* hook, void* orig) {
    if (slot >= 0 && orig && vt[slot] == hook) FdWriteSlot(&vt[slot], orig);
  };
  back(g_usSlot, reinterpret_cast<void*>(&UsHook), reinterpret_cast<void*>(g_usOrig));
  back(g_us1Slot, reinterpret_cast<void*>(&Us1Hook), reinterpret_cast<void*>(g_us1Orig));
  back(g_omSlot, reinterpret_cast<void*>(&OmHook), reinterpret_cast<void*>(g_omOrig));
  back(g_omUavSlot, reinterpret_cast<void*>(&OmUavHook), reinterpret_cast<void*>(g_omUavOrig));
  back(g_vpSlot, reinterpret_cast<void*>(&VpHook), reinterpret_cast<void*>(g_vpOrig));
  back(g_mkCsUavSlot, reinterpret_cast<void*>(&MkCsUavHook), reinterpret_cast<void*>(g_mkCsUavOrig));
  for (int k = 0; k < fdexport::kDkCount; ++k) back(g_dSlot[k], DrawHookOf(k), g_dOrig[k]);
  for (int k = 0; k < kTpCount; ++k) back(g_tpSlot[k], TogglePointHook(k), g_tpOrig[k]);
}
// The save block forgets targets it only borrowed from g_mkKeep.
inline void MaskSavedUnborrow(MaskSaved& sv) {
  if (!sv.omKept) return;
  for (auto*& r : sv.rtv) r = nullptr;
  sv.dsv = nullptr;
  sv.omKept = false;
}
// Releases what g_mkSaved holds without binding anything (a fault before the swap or during the restore).
void MaskSavedDrop() {
  MaskSaved& sv = g_mkSaved;
  MaskSavedUnborrow(sv);
  MaskKeepDrop();
  for (auto*& r : sv.rtv) if (r) r->Release(), r = nullptr;
  if (sv.dsv) sv.dsv->Release(), sv.dsv = nullptr;
  for (auto*& u : sv.uav) if (u) u->Release(), u = nullptr;
  if (sv.bs) sv.bs->Release(), sv.bs = nullptr;
  if (sv.ps) sv.ps->Release(), sv.ps = nullptr;
  for (UINT i = 0; i < sv.nInst && i < 256; ++i) if (sv.inst[i]) sv.inst[i]->Release(), sv.inst[i] = nullptr;
  sv.nInst = 0;
  if (g_mkPsCheck.held) g_mkPsCheck.Drop();
}
// DCS's output-merger UAVs, kept with its targets for MaskReplayEnd (every slot null when none, the usual case).
inline UINT MaskUavSlots() {
  ID3D11Device* d = g_s.dev;  // the context's device (fixation depth's)
  return d && d->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1 ? D3D11_1_UAV_SLOT_COUNT : D3D11_PS_CS_UAV_REGISTER_COUNT;
}
void MaskSaveUavs(ID3D11DeviceContext* c, MaskSaved& sv) {
  sv.nUav = MaskUavSlots();
  c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, sv.nUav, sv.uav);
}
// E1a (RtLeanOff 8192, with E2 / E3; audit-2026-12-14 F3): DCS's 8 render targets, its DSV and its output-merger UAVs
// in ONE getter instead of OMGetRenderTargets and a second OMGetRenderTargetsAndUnorderedAccessViews (MaskSaveUavs)
// later in the same Begin. Exact: between the two old reads Begin only reads descriptions and the viewport, creates
// our own objects and clears our own new mask (ClearRenderTargetView binds nothing), so DCS's OM bindings are the same
// at both points; the values saved, put back and released are the same. The getter's shape (8 RTVs, UAVs from slot
// 0) is the one deferred_rec.h already uses. A Begin that returns before the swap releases the UAVs it read too
// (MaskSavedReleaseRead). The pass-long snapshot of the targets (E1 proper) is NOT this and stays undone: a compute UAV
// bind unbinds an OM target without any OM call (dlss_validate_test.h 2c), so a snapshot cannot be proven current.
void MaskSaveTargetsAndUavs(ID3D11DeviceContext* c, MaskSaved& sv) {
  sv.nUav = MaskUavSlots();
  c->OMGetRenderTargetsAndUnorderedAccessViews(8, sv.rtv, &sv.dsv, 0, sv.nUav, sv.uav);
}
// ReplayLean, in place of the getter above: DCS's targets from g_mkKeep into the (clean) save block, without a
// reference, when nothing can have changed them since they were read; else false and the getter runs (sv.omKeep: what it
// reads may be kept by this replay's End). cls: the census's replay class (-1: no census).
inline void CensusAdd(int cls, int field);
void MaskKeepVerify(ID3D11DeviceContext* c, MaskSaved& sv);
bool MaskKeepTake(MaskSaved& sv, int cls) {
  MaskKeep& k = g_mkKeep;
  const bool watched = MaskKeepWatched();
  const uint64_t touch = d3ds::OmTouches();
  if (k.have && watched && k.epoch == g_mkOmEpoch && k.touch == touch) {
    for (int i = 0; i < 8; ++i) sv.rtv[i] = k.rtv[i];
    sv.dsv = k.dsv;
    sv.omKept = true;
    if (cls >= 0) CensusAdd(cls, ::dmask::kCfKept);
    if (::dmask::g_replayVerify.load(std::memory_order_relaxed)) MaskKeepVerify(g_s.ctx, sv);
    return true;
  }
  if (cls >= 0 && !watched) CensusAdd(cls, ::dmask::kCfKeptUnwatched);
  else if (cls >= 0 && k.have) CensusAdd(cls, ::dmask::kCfKeptMoved);
  MaskKeepDrop();
  sv.omKeep = watched;
  sv.omEpoch = g_mkOmEpoch, sv.omTouch = touch;
  return false;
}
// [DLSS] ReplayVerify: the getter a reuse left out, compared; on a difference the fresh targets (and UAVs) are the ones
// saved and put back, and nothing stays kept.
void MaskKeepVerify(ID3D11DeviceContext* c, MaskSaved& sv) {
  ID3D11RenderTargetView* r[8] = {};
  ID3D11DepthStencilView* d = nullptr;
  ID3D11UnorderedAccessView* u[D3D11_1_UAV_SLOT_COUNT] = {};
  const UINT nu = MaskUavSlots();
  c->OMGetRenderTargetsAndUnorderedAccessViews(8, r, &d, 0, nu, u);
  bool same = d == sv.dsv;
  for (int i = 0; i < 8; ++i) same = same && r[i] == sv.rtv[i];
  for (UINT i = 0; i < nu; ++i) same = same && !u[i];
  ::dmask::g_rvOm.fetch_add(1, std::memory_order_relaxed);
  if (same) {
    for (auto* p : r) if (p) p->Release();
    if (d) d->Release();
    return;
  }
  ::dmask::g_rvOmDiff.fetch_add(1, std::memory_order_relaxed);
  MaskSavedUnborrow(sv);
  MaskKeepDrop();
  for (int i = 0; i < 8; ++i) sv.rtv[i] = r[i];
  sv.dsv = d;
  for (UINT i = 0; i < nu; ++i) sv.uav[i] = u[i];
  sv.nUav = nu;
}
// At a replay's End, DCS's targets bound again: what the getter read is kept for the next replay of the pass, with its
// references (no UAV was bound; every target is a Texture2D, so no stream-output buffer can be one of them).
void MaskKeepStore(MaskSaved& sv) {
  MaskKeep& k = g_mkKeep;
  if (k.have || !sv.rtv[0] || !g_mkTarget.tex2d || g_mkTarget.rtv != sv.rtv[0]) return;
  for (int i = 1; i < 8; ++i) {
    if (!sv.rtv[i]) continue;
    ID3D11Resource* r = nullptr;
    D3D11_RESOURCE_DIMENSION dim{};
    sv.rtv[i]->GetResource(&r);
    if (r) r->GetType(&dim), r->Release();
    if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) return;
  }
  for (int i = 0; i < 8; ++i) k.rtv[i] = sv.rtv[i], sv.rtv[i] = nullptr;
  k.dsv = sv.dsv, sv.dsv = nullptr;
  k.epoch = sv.omEpoch, k.touch = sv.omTouch;
  k.have = true;
}
// A Begin that stops before the swap: what it read (targets, DSV and, after MaskSaveTargetsAndUavs, the UAVs) released
// and nulled; the save block is clean again.
void MaskSavedReleaseRead(MaskSaved& sv) {
  MaskSavedUnborrow(sv);
  for (auto*& r : sv.rtv) if (r) r->Release(), r = nullptr;
  if (sv.dsv) sv.dsv->Release(), sv.dsv = nullptr;
  const UINT nu = sv.nUav <= D3D11_1_UAV_SLOT_COUNT ? sv.nUav : D3D11_1_UAV_SLOT_COUNT;
  for (UINT i = 0; i < nu; ++i) if (sv.uav[i]) sv.uav[i]->Release(), sv.uav[i] = nullptr;
  g_mkSavedClean = true;
}
// [Log] MaskReplayCensus (dlss_masks.h g_census, measure only): the previous replay's state of DCS by identity only
// (addresses, never dereferenced, no reference held: the census changes no object's lifetime), DCS's OM binds since the
// previous replay's End, and the record. An object freed and another created at its address between two replays of one
// pass would count as "same": a miscount of the measure at worst, never a different command.
struct CensusPrev {
  bool have = false;
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11BlendState* bs = nullptr;
  float bf[4] = {};
  UINT bm = 0;
  ID3D11PixelShader* ps = nullptr;
  bool psRead = false;
  ID3D11RasterizerState* rs = nullptr;
  ID3D11DepthStencilState* dss = nullptr;
  UINT sref = 0;
  UINT nvp = 0;
  D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
};
CensusPrev g_cenPrev;
uint64_t g_cenOmBinds = 0;  // DCS's OM binds through OmHook / OmUavHook while the census is on (render thread)
uint64_t g_cenOmAtEnd = 0;  // their count at the previous replay's End
template <class T>
inline void CenRel(T*& p) {
  if (p) p->Release();  // the Get* reference given back at once: the address is kept as the identity
}
// At a transparent pass boundary (and the drained shutdown): the previous replay forgotten.
void CensusDrop() {
  g_cenPrev = CensusPrev{};
}
inline void CensusAdd(int cls, int field) {
  ::dmask::g_cen[cls][field].fetch_add(1, std::memory_order_relaxed);
}
// A replay about to bind its mask (MaskReplayBegin, DCS's state in sv; only with the key): compared with the previous one.
void CensusRecord(int cls, const MaskSaved& sv) {
  ID3D11DeviceContext* const c = g_s.ctx;
  CensusPrev n;
  n.have = true;
  for (int i = 0; i < 8; ++i) n.rtv[i] = sv.rtv[i];
  n.dsv = sv.dsv, n.bs = sv.bs, n.bm = sv.bm, n.ps = sv.ps, n.psRead = sv.psRead;
  for (int i = 0; i < 4; ++i) n.bf[i] = sv.bf[i];
  c->RSGetState(&n.rs);  // census-only reads (the replay never changes them), their references given back at once
  c->OMGetDepthStencilState(&n.dss, &n.sref);
  CenRel(n.rs), CenRel(n.dss);
  n.nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
  c->RSGetViewports(&n.nvp, n.vp);
  bool uav = false;
  for (UINT i = 0; i < sv.nUav && i < D3D11_1_UAV_SLOT_COUNT; ++i) uav = uav || sv.uav[i] != nullptr;
  CensusAdd(cls, ::dmask::kCfReplays);
  if (uav) CensusAdd(cls, ::dmask::kCfUav);
  const CensusPrev& p = g_cenPrev;
  if (!p.have) {
    CensusAdd(cls, ::dmask::kCfFirst);
  } else {
    bool targets = n.dsv == p.dsv;
    for (int i = 0; i < 8; ++i) targets = targets && n.rtv[i] == p.rtv[i];
    const bool om = g_cenOmBinds == g_cenOmAtEnd;
    const bool blend = n.bs == p.bs && n.bm == p.bm && memcmp(n.bf, p.bf, sizeof n.bf) == 0;
    const bool ps = n.psRead && p.psRead && n.ps == p.ps;
    const bool rs = n.rs == p.rs, dss = n.dss == p.dss && n.sref == p.sref;
    const bool vp = n.nvp == p.nvp && memcmp(n.vp, p.vp, sizeof(D3D11_VIEWPORT) * n.nvp) == 0;
    if (targets) CensusAdd(cls, ::dmask::kCfTargets);
    if (om) CensusAdd(cls, ::dmask::kCfOmQuiet);
    if (blend) CensusAdd(cls, ::dmask::kCfBlend);
    if (ps) CensusAdd(cls, ::dmask::kCfPs);
    if (!n.psRead) CensusAdd(cls, ::dmask::kCfPsNotRead);
    if (rs) CensusAdd(cls, ::dmask::kCfRs);
    if (dss) CensusAdd(cls, ::dmask::kCfDss);
    if (vp) CensusAdd(cls, ::dmask::kCfVp);
    // all the same (the pixel shader as far as it was read: the glass with E3 runs DCS's own, nothing to compare)
    if (targets && om && blend && (ps || !n.psRead) && !uav && rs && dss && vp) CensusAdd(cls, ::dmask::kCfAllSame);
  }
  g_cenPrev = n;  // the new previous (identities; sv keeps and releases its own references)
}
// The second replay of an alpha effect: the same mask, blue only, the effect's own depth (MAX). DCS's targets, blend
// and PS are saved as for the first; MaskReplayEnd puts them back.
bool MaskReplayFxDepthBegin() {
  State& s = g_s;
  const int v = g_mkView;
  if (v < 0 || v > 3 || !s.ctx || !g_omOrig || g_mkBroken || !g_fxDepthPs || !g_fxDepthBlend || !g_pmMask.rtv[v]) return false;
  MaskSaved& sv = g_mkSaved;
  MaskSavedReset(sv);
  sv.psRead = true;
  if (MaskReuse()) {
    MaskSaveTargetsAndUavs(s.ctx, sv);  // E1a: one getter
  } else {
    s.ctx->OMGetRenderTargets(8, sv.rtv, &sv.dsv);
    MaskSaveUavs(s.ctx, sv);
  }
  s.ctx->OMGetBlendState(&sv.bs, sv.bf, &sv.bm);
  s.ctx->PSGetShader(&sv.ps, sv.inst, &sv.nInst);
  ID3D11RenderTargetView* mine = g_pmMask.rtv[v];
  g_mkBound = true;
  OmPast(s.ctx, 1, &mine, sv.dsv);
  s.ctx->OMSetBlendState(g_fxDepthBlend, nullptr, 0xffffffffu);
  s.ctx->PSSetShader(g_fxDepthPs, nullptr, 0);
  LeanAdd(::dmask::g_pmDepthDraws, kHlLocks);
  return true;
}
// R1: the same depth replay inside the first replay's swap. The alpha-effect replay left the mask bound (g_pmMask's RTV
// of the view, DCS's DSV, DCS's UAVs unbound) with DCS's own pixel shader: the blend and shader change, nothing else,
// so the depth draw sees exactly the state MaskReplayFxDepthBegin binds. g_mkSaved still holds DCS's state from the
// first Begin; the caller's MaskReplayEnd puts it back.
bool MaskReplayFxDepthSwitch() {
  g_mkDepthNext = false;
  const int v = g_mkView;
  if (!g_mkBound || v < 0 || v > 3 || !g_s.ctx || g_mkBroken || !g_fxDepthPs || !g_fxDepthBlend || !g_pmMask.rtv[v])
    return false;
  g_s.ctx->OMSetBlendState(g_fxDepthBlend, nullptr, 0xffffffffu);
  g_s.ctx->PSSetShader(g_fxDepthPs, nullptr, 0);
  LeanAdd(::dmask::g_pmDepthDraws, kHlLocks);
  return true;
}
bool MaskReplayBegin() {
  g_mkReplay = false;
  if (g_mkDepthNext) {
    g_mkDepthNext = false;
    return MaskReplayFxDepthBegin();
  }
  State& s = g_s;
  const int v = g_mkView;
  if (v < 0 || v > 3 || !s.ctx || !s.dev || !g_omOrig || g_mkBroken) return false;
  MaskSaved& sv = g_mkSaved;
  MaskSavedReset(sv);
  sv.psRead = true;
  const bool oneRead = MaskReuse();  // E1a: the targets, DSV and UAVs in one getter
  const bool census = ::dmask::g_census.load(std::memory_order_relaxed);  // [Log] MaskReplayCensus (measure only)
  const int cls = ::dmask::ReplayClassOf(g_mkKind);
  if (census) CensusAdd(cls, ::dmask::kCfBegins);
  if (!ReplayLean()) {
    MaskKeepDrop();  // the key turned off inside a pass
    if (oneRead)
      MaskSaveTargetsAndUavs(s.ctx, sv);
    else
      s.ctx->OMGetRenderTargets(8, sv.rtv, &sv.dsv);
  } else if (!MaskKeepTake(sv, census ? cls : -1)) {  // ReplayLean: no getter while the targets are proven unchanged
    MaskSaveTargetsAndUavs(s.ctx, sv);
  }
  if (!sv.rtv[0]) {
    MaskSavedReleaseRead(sv);  // what was read (the UAVs too after the one getter): released and nulled
    if (census) CensusAdd(cls, ::dmask::kCfAborted);
    return false;
  }
  MaskTarget& tg = g_mkTarget;
  if (tg.rtv != sv.rtv[0]) {  // the pass's first replay (or DCS bound another target): resolved once, kept
    MaskTargetDrop();
    ID3D11Resource* r = nullptr;
    sv.rtv[0]->GetResource(&r);
    D3D11_RESOURCE_DIMENSION dim{};
    if (r) r->GetType(&dim);
    tg.tex2d = dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D;
    if (tg.tex2d) static_cast<ID3D11Texture2D*>(r)->GetDesc(&tg.td);
    tg.res = r;
    if (r) r->Release();  // identity only: the held RTV keeps the texture
    D3D11_VIEWPORT vp{};
    UINT nvp = 1;
    s.ctx->RSGetViewports(&nvp, &vp);
    tg.vx = nvp ? static_cast<uint32_t>(vp.TopLeftX) : 0, tg.vy = nvp ? static_cast<uint32_t>(vp.TopLeftY) : 0;
    tg.rtv = sv.rtv[0];
    tg.rtv->AddRef();
  }
  ID3D11Resource* const res = tg.res;
  const D3D11_TEXTURE2D_DESC td = tg.td;
  bool ok = tg.tex2d && td.SampleDesc.Count == 1;
  // The emitter mask's pixel shader: the worker compiles it with the repair's shaders, before the masks can turn on
  // (not there yet: no replay this draw, nothing broken).
  if (ok && !g_lmPs && !::dmask::g_masksPsReady.load(std::memory_order_acquire)) ok = false;
  if (ok && (!g_lmPs || !g_lmBlend)) {
    if (!g_lmPs && FAILED(s.dev->CreatePixelShader(::dmask::g_lmPsBlob.data(), ::dmask::g_lmPsBlob.size(), nullptr, &g_lmPs)))
      g_mkBroken = true;
    // MAX on both channels: coverage stays 1, the depth (reversed Z) of the nearest emitter of the pixel stays.
    D3D11_BLEND_DESC bd{};
    D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
    t.BlendEnable = TRUE;
    t.SrcBlend = t.DestBlend = D3D11_BLEND_ONE, t.BlendOp = D3D11_BLEND_OP_MAX;
    t.SrcBlendAlpha = t.DestBlendAlpha = D3D11_BLEND_ONE, t.BlendOpAlpha = D3D11_BLEND_OP_MAX;
    t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN;
    if (!g_lmBlend && FAILED(s.dev->CreateBlendState(&bd, &g_lmBlend))) g_mkBroken = true;
    ok = !g_mkBroken;
    if (!ok) MaskFailLog("off for the session: the emitter mask's pixel shader or blend state could not be created");
  }
  // A view's replays of one frame go into targets of one size, the first one's. A replay into a target
  // of another size in the same frame (a half-size effects buffer, should DCS draw one) is skipped, not given new mask
  // textures (the three would be recreated, and the view's earlier replays of the frame lost, at each switch).
  if (ok && g_lmMask.tex[v] && g_mkSizeFrame[v] == s.frame && (::dmask::g_viewMasks[v].w != td.Width || ::dmask::g_viewMasks[v].h != td.Height)) {
    if (!g_mkSizeLogged) {
      g_mkSizeLogged = true;
      Log("dlss repair: mask replays of view %d skipped into a %ux%u target (the frame's masks are %ux%u; once)", v, td.Width,
          td.Height, ::dmask::g_viewMasks[v].w, ::dmask::g_viewMasks[v].h);
    }
    ok = false;
  }
  if (ok) {
    ::dmask::ViewMasks& lm = ::dmask::g_viewMasks[v];
    // Whether a camera's picture (a targeting pod's) comes before view 0's and takes its masks: the first target's size, at each change.
    if (v == 0 && g_mkSizeFrame[v] != s.frame && (td.Width != g_mkFirstW || td.Height != g_mkFirstH) && g_mkFirstLogs < 8) {
      ++g_mkFirstLogs;
      Log("dlss repair: view 0's first mask target of the frame is %ux%u (before: %ux%u)", td.Width, td.Height, g_mkFirstW, g_mkFirstH);
      g_mkFirstW = td.Width, g_mkFirstH = td.Height;
    }
    g_mkSizeFrame[v] = s.frame;
    if (!g_lmMask.tex[v] || lm.w != td.Width || lm.h != td.Height) {
      lm.srv = lm.psrv = lm.gsrv = nullptr;  // the alpha / glass masks follow at their next draw, at the new size
      lm.qpc = 0;
      if (!EnsureMaskTarget(s.dev, s.ctx, g_lmMask.tex[v], g_lmMask.rtv[v], g_lmMask.srv[v], td.Width, td.Height, 0.f,
                            DXGI_FORMAT_R16G16_FLOAT)) {
        ok = false;
        MaskTexFailLog("emitter", td.Width, td.Height);
      } else {
        lm.w = td.Width, lm.h = td.Height;
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        lm.qpc = q.QuadPart;
        lm.frame = s.frame;
      }
    }
    if (ok) {
      lm.color = res;
      lm.srv = g_lmMask.srv[v];
      lm.vx = tg.vx, lm.vy = tg.vy;
    }
    // [DLSS] EdgeRepairParticles: the transmittance mask, same size (created at the view's first alpha effect). The
    // alpha effects only (kinds 2 and 3), never the glass (kind 4, its own mask below).
    if (ok && ::dmask::IsAlphaEffectKind(g_mkKind)) {
      if (!g_pmBlend[0] || !g_pmBlend[1] || !g_pmBlend[2] || !g_pmBlend[3]) {
        for (int i = 0; i < 4; ++i) {
          if (g_pmBlend[i]) continue;
          D3D11_BLEND_DESC bd{};
          D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
          t.BlendEnable = TRUE;
          t.SrcBlend = D3D11_BLEND_ZERO, t.DestBlend = (i & 1) == 0 ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_INV_SRC_ALPHA;
          t.BlendOp = D3D11_BLEND_OP_ADD;
          t.SrcBlendAlpha = D3D11_BLEND_ZERO, t.DestBlendAlpha = D3D11_BLEND_ONE, t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
          t.RenderTargetWriteMask = i < 2 ? D3D11_COLOR_WRITE_ENABLE_RED : D3D11_COLOR_WRITE_ENABLE_GREEN;
          if (FAILED(s.dev->CreateBlendState(&bd, &g_pmBlend[i]))) g_mkBroken = true;
        }
        ok = !g_mkBroken;
        if (!ok) MaskFailLog("off for the session: the alpha-effect mask's blend states could not be created");
      }
      // The effect-depth replay's shader and blend (MAX into blue). Optional: without them no depth, nothing broken.
      if (ok && !g_fxDepthOff && (!g_fxDepthPs || !g_fxDepthBlend)) {
        if (!g_fxDepthPs && (::dmask::g_fxDepthPsBlob.empty() ||
                             FAILED(s.dev->CreatePixelShader(::dmask::g_fxDepthPsBlob.data(), ::dmask::g_fxDepthPsBlob.size(),
                                                             nullptr, &g_fxDepthPs))))
          g_fxDepthOff = true;
        if (!g_fxDepthBlend) {
          D3D11_BLEND_DESC bd{};
          D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
          t.BlendEnable = TRUE;
          t.SrcBlend = t.DestBlend = D3D11_BLEND_ONE, t.BlendOp = D3D11_BLEND_OP_MAX;
          t.SrcBlendAlpha = t.DestBlendAlpha = D3D11_BLEND_ONE, t.BlendOpAlpha = D3D11_BLEND_OP_MAX;
          t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_BLUE;
          if (FAILED(s.dev->CreateBlendState(&bd, &g_fxDepthBlend))) g_fxDepthOff = true;
        }
      }
      // R11G11B10_FLOAT: transmittance red / green, the effects' depth blue, cleared 1 1 0 at
      // every creation (by EnsureMaskTarget itself, also when the new texture has the old one's address).
      if (ok && !EnsureMaskTarget(s.dev, s.ctx, g_pmMask.tex[v], g_pmMask.rtv[v], g_pmMask.srv[v], td.Width, td.Height, kPartMaskClear,
                                  static_cast<DXGI_FORMAT>(::dmask::kPartMaskFormat))) {
        ok = false;
        MaskTexFailLog("alpha-effect", td.Width, td.Height);
      }
      lm.psrv = ok ? g_pmMask.srv[v] : nullptr;
      g_mkDepthNext = ok && !g_fxDepthOff && g_fxDepthPs && g_fxDepthBlend;
    }
    // [DLSS] EdgeRepairGlass: the cockpit glass's transmittance, same size.
    if (ok && g_mkKind == ::dmask::kRkGlass) {
      if (!g_gmBlend) {
        D3D11_BLEND_DESC bd{};
        D3D11_RENDER_TARGET_BLEND_DESC& t = bd.RenderTarget[0];
        t.BlendEnable = TRUE;
        t.SrcBlend = D3D11_BLEND_ZERO, t.DestBlend = D3D11_BLEND_SRC1_COLOR, t.BlendOp = D3D11_BLEND_OP_ADD;
        t.SrcBlendAlpha = D3D11_BLEND_ZERO, t.DestBlendAlpha = D3D11_BLEND_ONE, t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED;
        if (FAILED(s.dev->CreateBlendState(&bd, &g_gmBlend))) g_mkBroken = true;
        ok = !g_mkBroken;
        if (!ok) MaskFailLog("off for the session: the glass mask's blend state could not be created");
      }
      if (ok && !EnsureMaskTarget(s.dev, s.ctx, g_gmMask.tex[v], g_gmMask.rtv[v], g_gmMask.srv[v], td.Width, td.Height, 1.f,
                                  DXGI_FORMAT_R8_UNORM)) {
        ok = false;
        MaskTexFailLog("glass", td.Width, td.Height);
      }
      lm.gsrv = ok ? g_gmMask.srv[v] : nullptr;
    }
  }
  if (!ok) {
    MaskSavedReleaseRead(sv);  // what was read: released and nulled
    if (census) CensusAdd(cls, ::dmask::kCfAborted);
    return false;
  }
  if (!oneRead) MaskSaveUavs(s.ctx, sv);
  const bool verify = ::dmask::g_replayVerify.load(std::memory_order_relaxed);
  if (g_mkCarry.bs) {
    // E2 (RtLeanOff 8192): the blend state, factor and sample mask MaskDraw read for this draw, with its reference.
    sv.bs = g_mkCarry.bs;
    for (int i = 0; i < 4; ++i) sv.bf[i] = g_mkCarry.bf[i];
    sv.bm = g_mkCarry.bm;
    g_mkCarry = MaskCarry{};
    if (verify) {  // [DLSS] ReplayVerify: the read E2 leaves out, compared; the fresh one is put back on a difference
      ID3D11BlendState* fb = nullptr;
      float ff[4] = {};
      UINT fm = 0;
      s.ctx->OMGetBlendState(&fb, ff, &fm);
      ::dmask::g_rvBlend.fetch_add(1, std::memory_order_relaxed);
      if (fb != sv.bs || memcmp(ff, sv.bf, sizeof ff) != 0 || fm != sv.bm) {
        ::dmask::g_rvBlendDiff.fetch_add(1, std::memory_order_relaxed);
        if (sv.bs) sv.bs->Release();
        sv.bs = fb;
        for (int i = 0; i < 4; ++i) sv.bf[i] = ff[i];
        sv.bm = fm;
      } else if (fb) {
        fb->Release();
      }
    }
  } else {
    s.ctx->OMGetBlendState(&sv.bs, sv.bf, &sv.bm);
  }
  if (g_mkKind == ::dmask::kRkGlass && MaskReuse()) {
    // E3 (RtLeanOff 8192): the glass replay runs DCS's own pixel shader (below): nothing to save, nothing to put back.
    sv.psRead = false;
    sv.ps = nullptr;
    sv.nInst = 0;
    if (verify) {  // [DLSS] ReplayVerify: DCS's shader as Begin finds it, compared in End with what is bound then
      g_mkPsCheck.nInst = 256;
      s.ctx->PSGetShader(&g_mkPsCheck.ps, g_mkPsCheck.inst, &g_mkPsCheck.nInst);
      g_mkPsCheck.held = true;
    }
  } else {
    s.ctx->PSGetShader(&sv.ps, sv.inst, &sv.nInst);
  }
  if (census) CensusRecord(cls, sv);  // DCS's state as saved, before the mask is bound
  if (g_mkKind == ::dmask::kRkGlass) {
    // The cockpit glass: DCS's own pixel shader again (its second output is the glass's transmittance colour).
    ID3D11RenderTargetView* mine = g_gmMask.rtv[v];
    g_mkBound = true;
    OmPast(s.ctx, 1, &mine, sv.dsv);
    s.ctx->OMSetBlendState(g_gmBlend, nullptr, 0xffffffffu);
    LeanAdd(::dmask::g_gmDraws, kHlLocks);
    return true;
  }
  if (::dmask::IsAlphaEffectKind(g_mkKind)) {
    // An alpha effect: DCS's own pixel shader again (its alpha is the coverage), only the transmittance blend changes.
    ID3D11RenderTargetView* mine = g_pmMask.rtv[v];
    g_mkBound = true;
    OmPast(s.ctx, 1, &mine, sv.dsv);
    s.ctx->OMSetBlendState(g_pmBlend[::dmask::AlphaBlendIndex(g_mkKind, g_mkFxCh)], nullptr, 0xffffffffu);
    LeanAdd(::dmask::g_pmDraws, kHlLocks);
    return true;
  }
  ID3D11RenderTargetView* mine = g_lmMask.rtv[v];
  g_mkBound = true;
  OmPast(s.ctx, 1, &mine, sv.dsv);  // DCS's own entry: not recorded as DCS's bind
  s.ctx->OMSetBlendState(g_lmBlend, nullptr, 0xffffffffu);
  s.ctx->PSSetShader(g_lmPs, nullptr, 0);
  LeanAdd(::dmask::g_lmDraws, kHlLocks);
  return true;
}
void MaskReplayEnd() {
  State& s = g_s;
  MaskSaved& sv = g_mkSaved;
  UINT n = 0;
  for (UINT i = 0; i < 8; ++i) if (sv.rtv[i]) n = i + 1;
  // kSrMaskSave: DCS's UAV slots are almost always all null; one OR over them (vectorized) answers that, and only
  // the saved range is released below (every slot outside [u0, u1) is null: the scan's own finding).
  const bool lean = SmallRt(kSrMaskSave);
  UINT u0 = sv.nUav, u1 = 0;  // DCS's UAV slots [u0, u1) (none: the plain targets restore)
  bool anyUav = true;
  if (lean) {
    uintptr_t any = 0;
    const UINT nu = sv.nUav <= D3D11_1_UAV_SLOT_COUNT ? sv.nUav : D3D11_1_UAV_SLOT_COUNT;
    for (UINT i = 0; i < nu; ++i) any |= reinterpret_cast<uintptr_t>(sv.uav[i]);
    anyUav = any != 0;
  }
  if (anyUav)
    for (UINT i = 0; i < sv.nUav; ++i)
      if (sv.uav[i]) u0 = u0 < i ? u0 : i, u1 = i + 1;
  if (u1) {
    UINT keep[D3D11_1_UAV_SLOT_COUNT];  // append / consume counters left as they are
    for (UINT& k : keep) k = ~0u;
    if (const d3ds::Below below(g_under[kUnOmUav], t_below[kUnOmUav]); g_omUavOrig) g_omUavOrig(s.ctx, n, sv.rtv, sv.dsv, u0, u1 - u0, sv.uav + u0, keep);
    else s.ctx->OMSetRenderTargetsAndUnorderedAccessViews(n, sv.rtv, sv.dsv, u0, u1 - u0, sv.uav + u0, keep);
  } else {
    OmPast(s.ctx, n, sv.rtv, sv.dsv);
  }
  s.ctx->OMSetBlendState(sv.bs, sv.bf, sv.bm);
  if (sv.psRead) {
    s.ctx->PSSetShader(sv.ps, sv.nInst ? sv.inst : nullptr, sv.nInst);
  } else if (g_mkPsCheck.held) {
    // E3 with [DLSS] ReplayVerify: the shader bound now must be the one Begin found (the glass replay set none); on a
    // difference Begin's is put back, as the save / restore would have.
    MaskPsCheck& pc = g_mkPsCheck;
    ID3D11PixelShader* now = nullptr;
    ID3D11ClassInstance* nowInst[256] = {};
    UINT nowN = 256;
    s.ctx->PSGetShader(&now, nowInst, &nowN);
    ::dmask::g_rvPs.fetch_add(1, std::memory_order_relaxed);
    bool same = now == pc.ps && nowN == pc.nInst;
    for (UINT i = 0; same && i < nowN && i < 256; ++i) same = nowInst[i] == pc.inst[i];
    if (!same) {
      ::dmask::g_rvPsDiff.fetch_add(1, std::memory_order_relaxed);
      s.ctx->PSSetShader(pc.ps, pc.nInst ? pc.inst : nullptr, pc.nInst);
    }
    if (now) now->Release();
    for (UINT i = 0; i < nowN && i < 256; ++i) if (nowInst[i]) nowInst[i]->Release();
    pc.Drop();
  }
  if (sv.omKept) MaskSavedUnborrow(sv);             // ReplayLean: the references are g_mkKeep's
  else if (sv.omKeep && !u1) MaskKeepStore(sv);  // and go there from the getter's (bound again above, no UAV)
  for (auto*& r : sv.rtv) if (r) r->Release(), r = nullptr;
  if (sv.dsv) sv.dsv->Release(), sv.dsv = nullptr;
  if (lean) {
    for (UINT i = u0; i < u1; ++i) if (sv.uav[i]) sv.uav[i]->Release(), sv.uav[i] = nullptr;
  } else {
    for (auto*& u : sv.uav) if (u) u->Release(), u = nullptr;
  }
  if (sv.bs) sv.bs->Release(), sv.bs = nullptr;
  if (sv.ps) sv.ps->Release(), sv.ps = nullptr;
  for (UINT i = 0; i < sv.nInst && i < 256; ++i) if (sv.inst[i]) sv.inst[i]->Release(), sv.inst[i] = nullptr;
  sv.nInst = 0;
  sv.psRead = true;
  g_mkBound = false;
  g_mkSavedClean = true;  // every slot filled by the save released and nulled above
  g_cenOmAtEnd = g_cenOmBinds;  // [Log] MaskReplayCensus: DCS's OM binds from here on break "om quiet"
}
void MaskSavedDropSeh() {
  __try {
    MaskSavedDrop();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
  g_mkSaved = MaskSaved{};
  g_mkBound = false;
  g_mkSavedClean = true;
}
void MaskReplayEndSeh() {
  __try {
    MaskReplayEnd();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_mkBroken = true;
    d3ds::OmTouched();  // what is bound now is not known: nothing kept across it (late_run.h)
    MaskFailLog("off for the session: a fault while putting DCS's state back after a mask replay");
    MaskSavedDropSeh();  // what the restore did not reach: released, not leaked
  }
}
bool MaskReplayBeginSeh() {
  __try {
    return MaskReplayBegin();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_mkBroken = true;
    MaskFailLog("off for the session: a fault in a mask replay");
  }
  if (g_mkBound) MaskReplayEndSeh();  // DCS's state was swapped: put it back
  else MaskSavedDropSeh();
  return false;
}
// (the caller's MaskReplayEndSeh follows either way: it puts DCS's state back)
bool MaskReplayFxDepthSwitchSeh() {
  __try {
    return MaskReplayFxDepthSwitch();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_mkBroken = true;
    MaskFailLog("off for the session: a fault in a mask replay");
  }
  return false;
}
// R46: s.hmdOrd counts CopyToHMDPass ends since a frame start this install saw (EndFrame). Fixation depth installs
// from the config thread at any point of a frame (it does at each colour mode 0 -> 1/2 switch): until the next frame
// start hmdOrd is stale, and the views of that partial frame were numbered wrongly (the R46 log: view 0 "learnt"
// the focus size 2028x2004, then the focus views' tone maps were rejected as "size not the view's": a grey fovea for
// a frame). Until then a tone map's view is kViewUnknown: swapped all the same, nothing learnt.
bool g_cpSynced = false;
// The colour pass's view for a boundary: 0..3, cpass::kViewUnknown (frame not synced yet), -1: not an HMD view (a
// pass begin after the 4th CopyToHMDPass of a synced frame: left alone, as before R46).
int ColorView(bool synced, int hmdOrd, bool begin) {
  if (!synced) return cpass::kViewUnknown;
  if (hmdOrd >= 0 && hmdOrd <= 3) return hmdOrd;
  return begin ? -1 : cpass::kViewUnknown;  // an end still closes what its begin opened
}

// R51 VrFx: the inputs of HMD view v's tone map (render thread, at its ToneMappingPass begin): the view's depth SRV
// and depth viewport; at view 0 the frame's gaze (GazeOut, newest) and FixationDepth's newest published record.
void FxInputs(int v) {
  if (v < 0 || v > 3) return;
  cpass::FxViewIn& vi = cpass::g_fxView[v];
  vi = cpass::FxViewIn{};
  if (g_fxRunValid[v] && g_fxRun[v].variant == 0 && g_fxRun[v].tex) {  // Texture2D depth only (the PS's fxDepth)
    if (const SrvEntry* e = FindSrv(g_fxRun[v])) {
      vi.depth = e->srv;
      vi.depthTex = g_fxRun[v].tex;
      const D3D11_VIEWPORT& p = g_fxRun[v].vp;
      vi.dv[0] = p.TopLeftX, vi.dv[1] = p.TopLeftY, vi.dv[2] = p.Width, vi.dv[3] = p.Height;
      vi.valid = vi.depth != nullptr && p.Width > 0 && p.Height > 0;
    }
  }
  if (v != 0) return;
  static uint64_t lastGazeSeq = 0, gazeSeqFrame = 0, lastDepthSeq = 0, depthSeqFrame = 0;
  const uint64_t frame = g_s.frame;
  cpass::FxFrameIn& in = cpass::g_fxIn;
  in = cpass::FxFrameIn{};
  GazeOut g{};
  if (void* gv = g_gazeView.load()) {
    if (SeqRead(gv, g)) {
      if (g.seq != lastGazeSeq) lastGazeSeq = g.seq, gazeSeqFrame = frame;
      in.gazeValid = (g.flags & kGazeValid) && frame - gazeSeqFrame <= 30;
      in.saccade = (g.flags & kGazeSaccade) != 0;
      const uint32_t n = std::min<uint32_t>(g.viewCount, 4);
      for (uint32_t i = 0; i < n; ++i) in.gaze[i][0] = g.gazeTan[i][0], in.gaze[i][1] = g.gazeTan[i][1];
      if (n == 2) in.gaze[2][0] = in.gaze[0][0], in.gaze[2][1] = in.gaze[0][1];  // two views: the left eye's
    }
  }
  DepthIn d{};
  if (void* dv = g_depthView.load()) {
    if (SeqRead(dv, d)) {
      if (d.seq != lastDepthSeq) lastDepthSeq = d.seq, depthSeqFrame = frame;
      in.depthValid = (d.flags & kDepthValid) && d.medianM > 0 && frame - depthSeqFrame <= 10;
      in.medianM = d.medianM;
      in.conf = vrfx::HistConf(d.histogram);
    }
  }
}

void ColorBoundary(void* pass, bool begin, int k) {
  State& s = g_s;
  if (!s.ctx) return;
  const int v = ColorView(g_cpSynced, s.hmdOrd, begin);
  if (v < 0) return;
  if (k == plod::kHmd) {
    if (begin) {
      if (v <= 3 && cpass::Wanted() && cpass::NeedLearn() && g_cpLearnView < 0) {
        if (!g_armTable) g_cpLearnArmOwn = ArmOm(true);
        ArmDraws();
        if (g_drawArmed)
          g_cpLearnView = v;
        else
          ProbeDisarm(g_cpLearnArmOwn), g_cpArmFail++;
      }
    } else {
      g_cpLearnView = -1;
      ProbeDisarm(g_cpLearnArmOwn);
      cpass::HmdEnd(v);
    }
    return;
  }
  if (k != plod::kOther) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  if (strcmp(n, "ToneMappingPass") != 0) return;
  if (!begin) {
    g_cpView = -1;
    if (g_cpTpAdded && g_armTable) DisarmTpExtended(g_armTable);  // R47
    g_cpTpAdded = false;
    const int tv = cpass::g_tp.v;
    if (cpass::TonePassEnd() == cpass::kMissBypass) LogBypassOwners(tv);  // R46: a miss when a mode was on, not swapped
    ProbeDisarm(g_cpArmOwn);
    return;
  }
  if (!cpass::Wanted()) return;
  cpass::NoteDevice(s.dev);
  if (g_cpView >= 0) return;
  if (vrfx::Wanted()) FxInputs(v);  // R51
  cpass::TonePassBegin(v);
  if (!g_armTable) g_cpArmOwn = ArmOm(true);
  // R47: this arm has no upload entries, so nothing put a table still in d3d11's "after flush" state (a Flush or a
  // submit since the last call through it, e.g. between two views) back to normal: the first upload / copy of the
  // pass (DCS's cbTonemapParams update) then wrote d3d11's normal draw entries over ours and the tone-map draw went
  // past the hook (live: 1-25 such misses per 10 s in steady Enhanced, none rejected). One private 16-byte upload
  // through the current entry normalizes it (a no-op on a normal table) and teaches UsToggled the normal entry.
  if ((cpass::g_armRepair.load(std::memory_order_relaxed) & 1) && g_armTable && !g_drawArmed && !ForeignTableHooks() &&
      UsSlots() &&
      GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed))
    NormalizeTable(g_armTable);
  g_cpInherited = g_drawArmed;
  if (g_cpInherited) g_cpInheritedN.fetch_add(1, std::memory_order_relaxed);
  ArmDraws();
  if (g_drawArmed) {
    g_cpView = v;
    // R47: the live miss (21:09:11, one focus view, no reject): a state call between this begin and the tone-map draw
    // made d3d11 submit and write its "after flush" draw entries over ours, so DCS's draw went past the hook. The
    // overlay passes' state-call toggle points (PSSetShaderResources, PSSetShader, ...) re-arm right after such a call.
    if (!g_tpAddedExt && g_armTable && (cpass::g_armRepair.load(std::memory_order_relaxed) & 2)) {
      ArmTpExtendedD3d11Only(g_armTable);
      g_cpTpAdded = g_tpAddedExt;
    }
  } else {
    ProbeDisarm(g_cpArmOwn), g_cpArmFail++;
  }
  cpass::TonePassArmed(g_drawArmed);
}
// CopyToHMDPass's first draw of view g_cpLearnView: the size of its PS SRV 0 (the view's tone-mapped image).
void ColorLearnDraw() {
  const int v = g_cpLearnView;
  g_cpLearnView = -1;
  // R95 (Dev's open item: Quad Views' swapchain format): the view's CopyToHMDPass target (DCS's swapchain image) as
  // bound, logged at each change of its view / resource format.
  {
    ID3D11RenderTargetView* rtv = nullptr;
    g_s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
    if (rtv) {
      D3D11_RENDER_TARGET_VIEW_DESC rd{};
      rtv->GetDesc(&rd);
      ID3D11Resource* res = nullptr;
      rtv->GetResource(&res);
      D3D11_TEXTURE2D_DESC td{};
      D3D11_RESOURCE_DIMENSION dim{};
      if (res) res->GetType(&dim);
      if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) static_cast<ID3D11Texture2D*>(res)->GetDesc(&td);
      static int lastView = -1, lastRes = -1;
      if (static_cast<int>(rd.Format) != lastView || static_cast<int>(td.Format) != lastRes) {
        lastView = static_cast<int>(rd.Format), lastRes = static_cast<int>(td.Format);
        Log("colour: HMD view %d CopyToHMDPass target: view format %d, resource format %d (%ux%u)%s", v, lastView, lastRes,
            td.Width, td.Height,
            rd.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || rd.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
                ? ": sRGB view (the swapchain decodes as sRGB)"
                : "");
      }
      if (res) res->Release();
      rtv->Release();
    }
  }
  ID3D11ShaderResourceView* srv = nullptr;
  g_s.ctx->PSGetShaderResources(0, 1, &srv);
  if (!srv) return;
  ID3D11Resource* r = nullptr;
  srv->GetResource(&r);
  srv->Release();
  if (!r) return;
  D3D11_RESOURCE_DIMENSION dim{};
  r->GetType(&dim);
  if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
    D3D11_TEXTURE2D_DESC td{};
    static_cast<ID3D11Texture2D*>(r)->GetDesc(&td);
    cpass::NoteLdr(v, td.Width, td.Height);
  }
  r->Release();
}
int ColorPreSeh(int v) {
  __try {
    return cpass::ToneDrawPre(g_s.ctx, v);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    cpass::g_fault = true;
    return 0;
  }
}
void ColorPostSeh(int v, int act) {
  __try {
    cpass::ToneDrawPost(g_s.ctx, v, act);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    cpass::g_fault = true;
  }
}

// [Color] StarSize (star_size.h): the draw entries armed in each HMD view's TransparentDecalPass, where DCS draws the stars; until they
// are found, one frame in kSearchEvery also in the view's other passes, but for those our other features arm for themselves.
bool PassIs(void* pass, const char* name);
int g_szView = -1;  // the view of the open pass, -1 none
bool g_szArmOwn = false;
void* g_szPass = nullptr;  // the open pass
bool StarPass(void* pass) {
  if (PassIs(pass, starsz::kStarPass) || (starsz::g_passAlso[0] && PassIs(pass, starsz::g_passAlso))) return true;
  if (!starsz::g_search.load(std::memory_order_relaxed) || g_s.frame % starsz::kSearchEvery || g_armTable) return false;
  char n[48];
  PassName(pass, n, sizeof(n));
  for (const char* own : {"ToneMappingPass", "GBufferLightingPass", "TransparentCockpitPass", "GUIPass"})
    if (strcmp(n, own) == 0) return false;
  return n[0] && strncmp(n, "Overlay", 7) != 0;
}
void StarClose() {
  if (starsz::g_held.on && g_s.ctx) starsz::Guarded([] { starsz::GiveBack(g_s.ctx, true); });  // DCS's geometry shader back
  DisarmTpGs(g_armTable);
  g_szView = -1, g_szPass = nullptr;
  if (g_szArmOwn && g_mkPass) g_mkArmOwn = true;  // the masks still use this arm: their end takes it out
  else if (g_szArmOwn && !g_trOpen && !g_overlayArm && !g_hdrArmOwn && !g_dumpPass && !g_tpArmOwn && !g_spArmOwn &&
           !g_fgArmOwn && !g_cpArmOwn && !g_cpLearnArmOwn && !g_stArmOwn && !g_etrArmOwn && !g_mkArmOwn)
    DisarmOm();
  g_szArmOwn = false;
}
void StarBoundary(void* pass, bool begin, int k) {
  if (k != plod::kOther) return;
  State& s = g_s;
  if (begin && !g_armTable && s.ctx && starsz::g_jobStep) starsz::g_jobStep(s.ctx);
  if (!begin) {
    if (pass == g_szPass) StarClose();
    return;
  }
  if (g_szView >= 0 || !StarPass(pass)) return;
  const int v = s.hmdOrd;
  if (g_szView >= 0 || v < 0 || v > 3 || !s.ctx || !g_cpSynced || s.lastHmdCount != 4 || !(starsz::Wanted() || starsz::FrameOn(s.frame))) return;  // a frame begun by angle ends so
  starsz::NoteDevice(s.dev);
  if (!starsz::g_ready.load(std::memory_order_acquire)) return;
  if (starsz::g_refused.load(std::memory_order_relaxed) || WrappedTableForMasks()) return;  // #61: a D3D wrapper
  if (!g_armTable) g_szArmOwn = ArmOm(true);
  ArmDraws();
  bool points = false;
  if (g_drawArmed) UsSlots(), points = ArmTpGs(g_armTable);
  starsz::Guarded([&] { starsz::BeginPass(s.ctx, v, s.frame, g_drawArmed, points); });
  if (g_drawArmed) {
    InPassRearm();  // our own calls above may have met a toggled table
    g_szView = v, g_szPass = pass;
    PassName(pass, starsz::g_passNow, sizeof(starsz::g_passNow));
    starsz::g_passesLooked.fetch_add(1, std::memory_order_relaxed);
  } else {
    starsz::g_noArm.fetch_add(1, std::memory_order_relaxed);
    StarClose();
  }
}

// Before a draw DCS issues while the draw entries are ours. Returns 1 when the
// pre-overlay copy is due right after it.
int DrawPre(int kind, UINT count, UINT inst) {
  State& s = g_s;
  // First: the masks' replay of this draw (MaskDraw, FD_DRAW_BODY) then has the same geometry shader.
  if (g_szView >= 0 && s.ctx) starsz::Guarded([&] { starsz::DrawPre(s.ctx, kind, g_szView, s.frame); });
  if (!s.ctx || (!g_cmp.pending && !g_trOpen && g_hdrLearnView < 0 && g_tpView < 0 && g_spView < 0 && g_cpView < 0 &&
                 g_cpLearnView < 0 && g_fgView < 0 && g_stTmView < 0 && !g_etrPass && !g_mkPass))
    return 0;
  // Render-thread efficiency round, ckipd::kLeanDrawPre: a draw that only the DLSS masks look at (every transparent
  // pass's draw with the repair on, ~2,600 per frame in a heavy cockpit) needs none of the RTV / viewport reads below:
  // MaskDraw reads its own state. The reads set nothing, so the draw sees the same state without them.
  if (g_mkPass && !g_cmp.pending && !g_trOpen && g_hdrLearnView < 0 && g_tpView < 0 && g_spView < 0 && g_cpView < 0 &&
      g_cpLearnView < 0 && g_fgView < 0 && g_stTmView < 0 && !g_etrPass && ckipd::Lean(ckipd::kLeanDrawPre)) {
    ckipd::LeanCount(ckipd::g_leanDrawPreFast);
    const int64_t lmT0 = MaskCostStart();
    MaskDraw(kind, count);
    MaskCostAdd(lmT0, false);
    return 0;
  }
  ID3D11RenderTargetView* rtv = nullptr;
  s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  ID3D11Resource* res = nullptr;
  if (rtv) {
    rtv->GetResource(&res);
    if (res) res->Release();  // identity: the RTV holds it
  }
  D3D11_VIEWPORT vp{};
  UINT nvp = 1;
  s.ctx->RSGetViewports(&nvp, &vp);
  if (!nvp) vp = D3D11_VIEWPORT{};
  if (g_trOpen) TraceDraw(kind, count, inst, rtv, res, vp, nvp);
  if (g_hdrLearnView >= 2) HdrLearnDraw(vp, nvp);
  if (g_tpView >= 0) ToneProbeDraw(vp);
  if (g_stTmView >= 0) SymTraceToneDraw(vp);  // R94: before the colour pass's pixel shader swap below
  if (g_etrPass) EffectsTraceDraw(kind, count, inst, rtv, vp);  // fg-ghosting effects trace
  if (g_mkPass) {  // [DLSS] EdgeRepairLightMask: an emitter is drawn again into the mask after it
    const int64_t lmT0 = MaskCostStart();
    MaskDraw(kind, count);
    MaskCostAdd(lmT0, false);
  }
  if (g_spView >= 0) SwapProbeDraw(vp);
  if (g_fgView >= 0) FgDraw(vp);  // R71: CockpitFgDump
  if (g_cpLearnView >= 0) ColorLearnDraw();  // R42: the view's image size (CopyToHMDPass source)
  if (const int cpv = g_cpView; cpv >= 0) {  // R42: the tone map's pixel shader swapped for this one draw
    // R47: the state-call toggle points have done their job (the draw reached the hook): out before our own state
    // and query calls (the swap, the timing queries), which must not go through them (a DCS crash at the first
    // timed frame with them armed).
    if (g_cpTpAdded && g_armTable) DisarmTpExtended(g_armTable);
    g_cpTpAdded = false;
    g_cpDrawView = cpv;  // R58: the value tested (the config thread's uninstall may clear g_cpView meanwhile)
    g_cpView = -1;
    g_cpAct = ColorPreSeh(g_cpDrawView);
  }
  int act = 0;
  if (g_cmp.pending) {
    if (!res || res != g_cmp.res) {
      if (++g_cmp.others > 64) {  // not this pass's pattern: give up for this frame
        fdexport::g_cmpGaveUp++;
        CmpFinish();
      }
    } else {
      g_cmp.pending = false;
      g_cmpPassObserved = true;
      D3D11_BOX box{};
      UINT tw = 0, th = 0;
      RtvSize(rtv, res, &tw, &th);
      const bool boxOk = fdexport::PreBox(g_cmp.vp, tw, th, box);
      const bool full = boxOk && fdexport::FullScreenDraw(kind, count, inst, vp, box.right - box.left,
                                                           box.bottom - box.top);
      const int view = g_cmp.view;
      int mode = fdexport::g_preMode[view - 2];
      if (g_cmp.learning) {
        mode = fdexport::Learn(view, full);
        LogCopyPoint(view, mode, kind, count);
      }
      if (full) {
        act = 1;  // copied after the forwarded draw
        g_cmp.rtv = rtv;
        rtv->AddRef();
      } else {
        if (!g_cmp.learning) {
          FarPreCopy(view, rtv, res, g_cmp.vp, 2);  // the target as the viewport point saw it
          fdexport::g_cmpMiss++;
        }
        CmpFinish();
      }
    }
  }
  if (rtv) rtv->Release();
  return act;
}

void DrawPost(int act) {
  if (g_cpDrawView >= 0) {  // R42: DCS's pixel shader back first
    ColorPostSeh(g_cpDrawView, g_cpAct);
    g_cpDrawView = -1;
    g_cpAct = 0;
  }
  if (act == 1 && g_cmp.rtv && g_cmp.view >= 2) {
    const int view = g_cmp.view;
    ID3D11Resource* res = nullptr;
    g_cmp.rtv->GetResource(&res);
    if (res) {
      res->Release();  // the RTV holds it
      if (g_cmp.learning) fdexport::g_learnCopies++;
      FarPreCopy(view, g_cmp.rtv, res, g_cmp.vp, 1);  // this frame's scene, before any overlay
      fdexport::g_cmpCopies++;
    }
    // The draw hooks go right below (CmpFinish), before the re-arm at the end: re-arm them here, after our own copy.
    // With d3d11's table still in its after-flush state (a flushing call before the pass), our pre copy goes through
    // d3d11's after-flush copy entry, which writes d3d11's normal entries over all 24 slots, our draw hooks included
    // (5090, QV_FAR_HW: a learning frame's copy). DrawRearm learns those entries, so the disarm puts back exactly what
    // d3d11 wrote; no DCS call runs between the copy and the disarm (was counted as a lost hook).
    g_lastCall = 3;
    DrawRearm();
    CmpFinish();
  }
  g_lastCall = 3;  // (before the re-arm: a toggle found here came from this draw, repaired before any upload)
  InPassRearm();  // the upload entries too: a draw is also a point where d3d11 may have toggled them
}

int DrawPreSeh(int kind, UINT count, UINT inst) {
  __try {
    return DrawPre(kind, count, inst);
  } __except (FaultNote(GetExceptionInformation(), kFaultDrawPre)) {
    g_fault = true;
    return 0;
  }
}
void DrawPostSeh(int act) {
  __try {
    DrawPost(act);
  } __except (FaultNote(GetExceptionInformation(), kFaultDrawPost)) {
    g_fault = true;
  }
}
// Cockpit ipd phase 2: true when the draw was issued (split in two) here.
// After a fault inside the split DCS's state goes back exactly (the capture
// FinishSplit restores) and the references are released; a fault after a
// draw was issued counts as drawn (never DCS's draw a second time on top).
void FinishSplitSeh(ckipd::SplitCap* cap) {
  __try {
    ckipd::FinishSplit(*cap);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    ckipd::t_lightBusy = false;
  }
}
bool SplitDrawGuarded(ID3D11DeviceContext* c, UINT n, UINT sv) {
  ckipd::SplitCap cap;
  __try {
    return ckipd::SplitDraw(
        c, n, sv, [c, n, sv] { DrawPast(c, n, sv); }, &cap);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    ckipd::g_fault = true;
    FinishSplitSeh(&cap);
    return cap.draws > 0;
  }
}
// Counted in ckipd::g_busy before g_on is read: ckipd::Stop clears g_on and
// drains g_busy before it releases the phase-2 objects SplitDraw binds.
bool SplitDrawSeh(ID3D11DeviceContext* c, UINT n, UINT sv) {
  ckipd::g_busy.fetch_add(1);
  const bool r = ckipd::g_on.load() && ckipd::Active() && SplitDrawGuarded(c, n, sv);
  ckipd::g_busy.fetch_sub(1);
  return r;
}
// The lighting pass end (cockpit ipd phase 2): its outcome, then DCS's bytes
// back into the cPerView buffer the arm forwarded at the true eye (before the
// disarm: the restore goes through the still-armed upload entries, forwarded
// unchanged). The class is always closed and the restore always done, also
// after a fault.
void RestoreAllSeh() {
  __try {
    ckipd::RestoreAll();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    ckipd::g_fault = true;
    ckipd::g_restN = 0;
  }
}
void LightEndSeh() {
  ckipd::g_busy.fetch_add(1);
  if (ckipd::g_on.load()) {
    __try {
      ckipd::LightEnd();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      ckipd::g_fault = true;
    }
  }
  ckipd::LightClose();
  if (ckipd::g_on.load()) RestoreAllSeh();
  ckipd::g_busy.fetch_sub(1);
}
// Cockpit ipd: a draw of an open overlay pass (draw entries armed only for the
// draw probe, ckipd::OvlProbeDraws). The upload entries must still be ours: a
// table toggle that nothing repaired would have sent the effect uploads before
// this draw past the hooks (counted, then re-armed); the probe of the bound
// constant buffers (ckipd::OvlDrawProbe).
void OvlDrawSeh(ID3D11DeviceContext* c) {
  if (GetCurrentThreadId() != ptiming::g_topTid.load(std::memory_order_relaxed)) return;
  ckipd::g_busy.fetch_add(1);
  if (ckipd::g_on.load() && ckipd::Active()) {
    __try {
      if (symtr::g_rep.inHelmet) ++symtr::g_rep.calls;
      void** vt = g_armTable;
      if (g_usArmed && vt && *reinterpret_cast<void***>(c) == vt &&
          (vt[g_usSlot] != reinterpret_cast<void*>(&UsHook) || vt[g_us1Slot] != reinterpret_cast<void*>(&Us1Hook))) {
        ckipd::g_st.ovlDrawSlotLost++;
        UsRearm();
      }
      ckipd::OvlDrawProbe(c);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      ckipd::g_fault = true;
    }
  }
  ckipd::g_busy.fetch_sub(1);
}

// Called while an overlay-class pass runs: `rtv` was bound by DCS in that pass
// and `vp` is the first viewport set after it. When it is the colour target of
// a focus view whose depth is waiting this frame, its viewport box is copied
// now (the viewport point), or, in a watched OverlayLDRPass decided "after the
// composite", after the scene composite draw (5b).
void FarPreOverlay(ID3D11RenderTargetView* rtv, const D3D11_VIEWPORT& vp) {
  State& s = g_s;
  if (!fdexport::Active() || !fdexport::g_preOn.load(std::memory_order_relaxed) || !rtv || !s.ctx || !s.dev) return;
  ID3D11Resource* res = nullptr;
  rtv->GetResource(&res);
  if (!res) return;
  res->Release();  // identity: DCS keeps it bound
  int view = -1;
  for (int v = 2; v <= 3 && view < 0; ++v) {
    const fdexport::PendingPush& p = fdexport::g_pend[v - 2];
    if (p.on && !p.copied && !fdexport::ViewHdr(v) &&
        (res == fdexport::g_target[v - 2] || (g_overlayLdr && s.hmdOrd == v)))
      view = v;
  }
  if (view < 0) return;
  fdexport::g_pend[view - 2].copied = true;  // the first overlay-class bind of this view's target: copied now or never
  const int mode = fdexport::g_preMode[view - 2];
  if (g_overlayLdr && g_cmp.view == view && g_drawArmed && mode != fdexport::kPreAtViewport) {
    g_cmp.pending = true;
    g_cmp.res = res;
    g_cmp.vp = vp;
    g_cmp.learning = mode == fdexport::kPreLearn;
    if (!g_cmp.learning) return;  // copied after the scene composite draw
  }
  FarPreCopy(view, rtv, res, vp, 0);
}

// 5f. MaskMain on DCS's device: compiled once (d3dcompiler_47 from System32, as CompileShaders), created per device.
// False (logged once) when it cannot be: the HDR pair is pushed as before.
struct OverlayMaskCs {
  std::vector<uint8_t> blob;
  bool compileFailed = false;
  ID3D11Device* dev = nullptr;  // identity
  ID3D11ComputeShader* cs = nullptr;
  ID3D11Buffer* cb = nullptr;
  bool createFailed = false;
  bool logged = false;
};
OverlayMaskCs g_omc;
void ReleaseOverlayMaskCs() {
  if (g_omc.cs) g_omc.cs->Release();
  if (g_omc.cb) g_omc.cb->Release();
  g_omc.cs = nullptr;
  g_omc.cb = nullptr;
  g_omc.dev = nullptr;
  g_omc.createFailed = false;
}
bool OverlayMaskReady(ID3D11Device* dev) {
  if (!dev) return false;
  if (g_omc.dev == dev) return g_omc.cs && g_omc.cb;
  ReleaseOverlayMaskCs();
  g_omc.dev = dev;
  std::string why;
  if (g_omc.blob.empty() && !g_omc.compileFailed) {
    wchar_t sys[MAX_PATH];
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    HMODULE m = n && n < MAX_PATH ? LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str()) : nullptr;
    auto compile = m ? reinterpret_cast<pD3DCompile>(GetProcAddress(m, "D3DCompile")) : nullptr;
    ID3DBlob* code = nullptr;
    ID3DBlob* err = nullptr;
    if (!compile) {
      why = "d3dcompiler_47.dll / D3DCompile not available";
    } else if (FAILED(compile(fdmask::kMaskHlsl, sizeof(fdmask::kMaskHlsl) - 1, "far_depth_mask", nullptr, nullptr,
                              "MaskMain", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err)) ||
               !code) {
      why = err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize())
                : std::string("D3DCompile failed");
    } else {
      const uint8_t* b = static_cast<const uint8_t*>(code->GetBufferPointer());
      g_omc.blob.assign(b, b + code->GetBufferSize());
    }
    if (code) code->Release();
    if (err) err->Release();
    if (g_omc.blob.empty()) g_omc.compileFailed = true;
  }
  if (!g_omc.blob.empty()) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(fdmask::MaskConstants);
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(dev->CreateComputeShader(g_omc.blob.data(), g_omc.blob.size(), nullptr, &g_omc.cs)) || !g_omc.cs ||
        FAILED(dev->CreateBuffer(&bd, nullptr, &g_omc.cb)) || !g_omc.cb) {
      if (g_omc.cs) g_omc.cs->Release();
      if (g_omc.cb) g_omc.cb->Release();
      g_omc.cs = nullptr;
      g_omc.cb = nullptr;
      why = "CreateComputeShader / CreateBuffer failed";
    }
  } else if (why.empty()) {
    why = "not compiled (earlier failure)";
  }
  const bool ok = g_omc.cs && g_omc.cb;
  if (!ok) g_omc.createFailed = true;
  if (!g_omc.logged) {
    g_omc.logged = true;
    if (ok)
      Log("far depth: overlay mask on (FarDepthOverlayMask=1): each focus view pushes a %s R8 mask instead of the "
          "HDR pair; the pair lives in a scratch shared by both eyes%s",
          "2w x h", fdexport::g_maskInPlace.load() ? " (pre copy only: the post is read in place, FarDepthMaskPostInPlace=1)" : "");
    else
      Log("far depth: overlay mask unavailable (%s): the HDR pair is pushed as before (logged once)", why.c_str());
  }
  return ok;
}

// 5f. MaskMain from the scratch pair `pair` (pre at (0, 0), post at (w, 0), SRV format viewFmt) into the right half
// of `mask` (R8_UNORM, 2w x h). Every CS binding it touches is saved before and put back after (SaveState covers
// t0-t1, u0, b0-b1 and the shader). False when a view cannot be made.
bool RunOverlayMask(ID3D11Texture2D* pair, DXGI_FORMAT viewFmt, ID3D11Texture2D* mask, UINT w, UINT h) {
  State& s = g_s;
  if (!OverlayMaskReady(s.dev) || !pair || !mask || !w || !h) return false;
  auto* srv = static_cast<ID3D11ShaderResourceView*>(fdexport::MaskViewFor(s.dev, pair, viewFmt, false));
  auto* uav = static_cast<ID3D11UnorderedAccessView*>(fdexport::MaskViewFor(s.dev, mask, DXGI_FORMAT_R8_UNORM, true));
  if (!srv || !uav) return false;
  ID3D11DeviceContext* c = s.ctx;
  const fdmask::MaskConstants k = fdmask::MakeMaskConstants(w, h, w, 0, true, fdmask::kSrgbThreshold);
  c->UpdateSubresource(g_omc.cb, 0, nullptr, &k, 0, 0);
  Saved sv;
  SaveState(c, s.ctx1, sv);
  ID3D11Buffer* cbs[2] = {g_omc.cb, nullptr};
  c->CSSetConstantBuffers(0, 2, cbs);
  c->CSSetShader(g_omc.cs, nullptr, 0);
  ID3D11ShaderResourceView* srvs[2] = {srv, srv};
  c->CSSetShaderResources(0, 2, srvs);
  const UINT keep = static_cast<UINT>(-1);
  c->CSSetUnorderedAccessViews(0, 1, &uav, &keep);
  c->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
  ID3D11ShaderResourceView* nullSrv[2] = {};
  c->CSSetShaderResources(0, 2, nullSrv);
  RestoreState(c, s.ctx1, sv);
  return true;
}

// 5g. MaskMain with the pre copy in `pre` (w x h at (0, 0)) and the post read in place: DCS's HDR source p.postSrc,
// subresource p.postSub, box p.postBox, through an SRV in viewFmt (ToneMappingPass's own). When D3D11 refuses that
// SRV (the source still bound as an output: the bound slot reads back null) or it cannot be made, the post box is
// copied into the post scratch and read at (0, 0), as the copy path. Same bindings saved and restored as
// RunOverlayMask. inPlace: the source was read in place.
bool RunOverlayMaskInPlace(const fdexport::PendingPush& p, ID3D11Texture2D* pre, ID3D11Texture2D* mask, UINT w,
                           UINT h, bool& inPlace) {
  State& s = g_s;
  inPlace = false;
  if (!OverlayMaskReady(s.dev) || !pre || !mask || !p.postSrc || !w || !h) return false;
  const DXGI_FORMAT viewFmt = p.maskViewFmt;
  auto* srvPre = static_cast<ID3D11ShaderResourceView*>(fdexport::MaskViewFor(s.dev, pre, viewFmt, false));
  auto* uav = static_cast<ID3D11UnorderedAccessView*>(fdexport::MaskViewFor(s.dev, mask, DXGI_FORMAT_R8_UNORM, true));
  if (!srvPre || !uav) return false;
  ID3D11Texture2D* src = nullptr;  // identity only below (p.postSrc holds the reference)
  if (SUCCEEDED(p.postSrc->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&src))) && src)
    src->Release();
  auto* srvSrc =
      src ? static_cast<ID3D11ShaderResourceView*>(fdexport::MaskViewFor(s.dev, src, viewFmt, false, p.postSub))
          : nullptr;
  ID3D11DeviceContext* c = s.ctx;
  Saved sv;
  SaveState(c, s.ctx1, sv);
  ID3D11Buffer* cbs[2] = {g_omc.cb, nullptr};
  c->CSSetConstantBuffers(0, 2, cbs);
  c->CSSetShader(g_omc.cs, nullptr, 0);
  ID3D11ShaderResourceView* srvs[2] = {srvPre, srvSrc};
  c->CSSetShaderResources(0, 2, srvs);
  if (srvSrc) {
    ID3D11ShaderResourceView* got = nullptr;
    c->CSGetShaderResources(1, 1, &got);
    inPlace = got == srvSrc;
    if (got) got->Release();
  }
  bool ok = true;
  if (!inPlace) {
    fdexport::g_maskPostBound++;
    D3D11_TEXTURE2D_DESC pd{};
    pre->GetDesc(&pd);
    ID3D11Texture2D* post = fdexport::TakePostScratch(s.dev, pd.Format, w, h);
    auto* srvPost =
        post ? static_cast<ID3D11ShaderResourceView*>(fdexport::MaskViewFor(s.dev, post, viewFmt, false)) : nullptr;
    if (srvPost) {
      c->CopySubresourceRegion(post, 0, 0, 0, 0, p.postSrc, p.postSub, &p.postBox);
      c->CSSetShaderResources(1, 1, &srvPost);
    } else {
      ok = false;
    }
  }
  if (ok) {
    const fdmask::MaskConstants k = fdmask::MakeMaskConstants(w, h, inPlace ? p.postBox.left : 0,
                                                              inPlace ? p.postBox.top : 0, true, fdmask::kSrgbThreshold);
    c->UpdateSubresource(g_omc.cb, 0, nullptr, &k, 0, 0);
    const UINT keep = static_cast<UINT>(-1);
    c->CSSetUnorderedAccessViews(0, 1, &uav, &keep);
    c->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
  }
  ID3D11ShaderResourceView* nullSrv[2] = {};
  c->CSSetShaderResources(0, 2, nullSrv);
  RestoreState(c, s.ctx1, sv);
  if (ok && inPlace) fdexport::g_maskInPlaceRuns++;
  return ok;
}

// 5c. At view `view`'s CopyToHMDPass begin: the post-overlay copy of the
// pre-overlay box to (w, 0) of the same texture, then the push.
void FarPostOverlay(int view) {
  State& s = g_s;
  fdexport::PendingPush& p = fdexport::g_pend[view - 2];
  if (!p.on || !p.postSrc || !p.postDst || !(p.d.flags & DCSVR_DEPTH_HAS_PRE_OVERLAY) || !s.ctx ||
      fdexport::g_stopping.load(std::memory_order_relaxed))
    return;
  ID3D11DeviceContext* c = s.ctx;
  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  const UINT w = p.postBox.right - p.postBox.left;
  bool masked = true;
  if (p.maskDst && p.maskInPlace) {
    // 5g: the pre copy in the scratch, the post read in place (or copied when the source is still an output).
    bool inPlace = false;
    masked = RunOverlayMaskInPlace(p, p.postDst, p.maskDst, w, p.postBox.bottom - p.postBox.top, inPlace);
    if (p.scratch >= 0) fdexport::g_scratchOwner[p.scratch] = -1;
    p.scratch = -1;
  } else {
    c->CopySubresourceRegion(p.postDst, 0, w, 0, 0, p.postSrc, p.postSub, &p.postBox);
    zerotiles::NoteHdr(view - 2, p.postDst, w, p.postSrc, p.postSub, p.postBox);  // GPU map plan line "hdr" only
    if (p.maskDst) {
      // 5f: the overlay mask from the scratch pair into the view's ring texture; the scratch is free again after it.
      masked = RunOverlayMask(p.postDst, p.maskViewFmt, p.maskDst, w, p.postBox.bottom - p.postBox.top);
      if (p.scratch >= 0) fdexport::g_scratchOwner[p.scratch] = -1;
      p.scratch = -1;
    }
  }
  if (check) {
    fdexport::g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) fdexport::g_stateDiffs++;
  }
  if (!masked) {  // no mask: no coverage this frame (as a pre copy that could not be made)
    p.d.flags &= ~static_cast<uint32_t>(DCSVR_DEPTH_HAS_PRE_OVERLAY | DCSVR_DEPTH_PRE_POST_OVERLAY);
    fdexport::g_maskFails++;
    return;
  }
  if (p.maskDst) fdexport::g_maskRuns++;
  p.d.flags |= DCSVR_DEPTH_PRE_POST_OVERLAY;
  fdexport::g_postCopies++;
}

// 5d. ToneMappingPass's first draw (view g_hdrLearnView): its PS SRV 0 is
// the HDR source. A change voids this frame's HDR colour of the view.
void HdrLearnDraw(const D3D11_VIEWPORT& vp, UINT nvp) {
  State& s = g_s;
  const int view = g_hdrLearnView;
  g_hdrLearnView = -1;
  ID3D11ShaderResourceView* srv = nullptr;
  s.ctx->PSGetShaderResources(0, 1, &srv);
  ID3D11Resource* res = nullptr;
  if (srv) srv->GetResource(&res);
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  if (srv) srv->GetDesc(&sd);
  ID3D11Texture2D* t = nullptr;
  D3D11_TEXTURE2D_DESC td{};
  if (res && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
    t->GetDesc(&td);
    t->Release();
  }
  UINT sub = ~0u;
  if (t && td.SampleDesc.Count == 1) {
    if (sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D)
      sub = D3D11CalcSubresource(sd.Texture2D.MostDetailedMip, 0, td.MipLevels);
    else if (sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY)
      sub = D3D11CalcSubresource(sd.Texture2DArray.MostDetailedMip, sd.Texture2DArray.FirstArraySlice, td.MipLevels);
  }
  HdrSrc& h = g_hdr[view - 2];
  const bool same = res && h.res == res && h.sub == sub && sub != ~0u;
  fdexport::PendingPush& p = fdexport::g_pend[view - 2];
  if (!same) {
    // This frame's HDR copies (if any) came from another resource: voided.
    if (fdexport::ViewHdr(view) && (p.d.flags & DCSVR_DEPTH_HAS_PRE_OVERLAY)) {
      p.d.flags &= ~static_cast<uint32_t>(DCSVR_DEPTH_HAS_PRE_OVERLAY | DCSVR_DEPTH_PRE_POST_OVERLAY);
      fdexport::g_hdrMismatch++;
    }
    HdrSourceViewsRelease(h.res);  // 5g
    if (h.res) h.res->Release();
    h = HdrSrc{};
    if (res && sub != ~0u) {
      h.res = res;
      res->AddRef();
      h.sub = sub;
      h.texFmt = td.Format;
      h.viewFmt = sd.Format != DXGI_FORMAT_UNKNOWN ? sd.Format : td.Format;
      const UINT mip = sd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D ? sd.Texture2D.MostDetailedMip
                                                                         : sd.Texture2DArray.MostDetailedMip;
      h.texW = std::max(1u, td.Width >> mip);
      h.texH = std::max(1u, td.Height >> mip);
      fdexport::g_hdrLearns++;
    }
  }
  if (h.res) h.vp = nvp ? vp : D3D11_VIEWPORT{0, 0, static_cast<float>(h.texW), static_cast<float>(h.texH), 0, 1};
  if (h.res && (!g_hdrLogged[view - 2] || !same)) {
    g_hdrLogged[view - 2] = true;
    int& n = g_hdrLogN[view - 2];  // R91 (M3)
    if (n < kHdrSrcLogMax) {
      ++n;
      Log("far depth: HDR source of HMD view %d (ToneMappingPass PS SRV0): res %p %ux%u format %u (SRV format %u), "
          "subresource %u, draw viewport %.1f,%.1f %.1fx%.1f%s",
          view, static_cast<void*>(h.res), h.texW, h.texH, static_cast<unsigned>(h.texFmt),
          static_cast<unsigned>(h.viewFmt), h.sub, h.vp.TopLeftX, h.vp.TopLeftY, h.vp.Width, h.vp.Height,
          n == kHdrSrcLogMax ? "; further changes of this view are counted (HDR source learns), not logged" : "");
    }
  }
  if (g_trOpen && g_trView == view) {
    char l[260];
    snprintf(l, sizeof(l), "frame %llu view %d ToneMappingPass PS SRV0: res %p %ux%u format %u (SRV format %u)%s",
             static_cast<unsigned long long>(s.frame), view, static_cast<void*>(res), td.Width, td.Height,
             static_cast<unsigned>(td.Format), static_cast<unsigned>(sd.Format), same ? "" : " (new)");
    fdexport::TraceLine(l);
  }
  if (res) res->Release();
  if (srv) srv->Release();
  if (!g_trOpen && g_cmp.view < 2) DisarmDraws();
}

// 5d. Pre: the HDR source's box of view `view` into (0, 0) of its 2w texture
// (DLSSPass end, or the fallback pass begin).
void FarHdrPre(int view) {
  State& s = g_s;
  fdexport::PendingPush& p = fdexport::g_pend[view - 2];
  if (!fdexport::Active() || !fdexport::g_preOn.load(std::memory_order_relaxed) || !p.on || p.copied || !s.ctx ||
      !s.dev)
    return;
  const HdrSrc& h = g_hdr[view - 2];
  if (!h.res) {
    fdexport::g_hdrNoSource++;
    return;
  }
  p.copied = true;
  if (!fdexport::HdrFloatFormat(h.viewFmt)) {  // 5e: not an HDR buffer; no colour (the fallback follows)
    fdexport::g_hdrBadFormat++;
    return;
  }
  D3D11_BOX box{};
  if (!fdexport::PreBox(h.vp, h.texW, h.texH, box) &&
      !fdexport::PreBox(D3D11_VIEWPORT{0, 0, static_cast<float>(h.texW), static_cast<float>(h.texH), 0, 1}, h.texW,
                        h.texH, box)) {
    fdexport::g_preNoViewport++;
    return;
  }
  const UINT bw = box.right - box.left, bh = box.bottom - box.top;
  if (2 * bw > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
    fdexport::g_postSkipWide++;
    return;
  }
  const int slots = std::clamp(fdexport::g_slots.load(), 1, fdexport::kMaxSlots);
  const int slot = static_cast<int>(s.frame % static_cast<uint64_t>(slots));
  const DXGI_FORMAT dstFmt = fdexport::TypelessOf(h.texFmt);
  // 5f: with the overlay mask the pair goes into a shared scratch and the ring holds the R8 mask the push names.
  const bool mask = fdexport::g_maskOn.load(std::memory_order_relaxed) &&
                    fdexport::g_postOn.load(std::memory_order_relaxed) && OverlayMaskReady(s.dev);
  if (!mask) {  // the mask was turned off: the free scratch pairs go, and every cached mask view (5g: DCS's source too)
    fdexport::ReleaseScratch();
    fdexport::ReleaseMaskViews();
  }
  if (fdexport::g_maskOn.load(std::memory_order_relaxed) && !mask) fdexport::g_maskNoCs++;
  ID3D11Texture2D* pre = nullptr;
  ID3D11Texture2D* scratch = nullptr;
  int scratchIndex = -1;
  // 5g: the post read in place needs a scratch for the pre copy only.
  const bool inPlace = mask && fdexport::g_maskInPlace.load(std::memory_order_relaxed);
  if (mask) {
    pre = fdexport::EnsurePreTex(s.dev, view, slot, DXGI_FORMAT_R8_UNORM, 2 * bw, bh, slots, true);
    if (pre) {
      scratch = fdexport::TakeScratch(s.dev, view, dstFmt, inPlace ? bw : 2 * bw, bh, scratchIndex);
      if (!scratch) {  // both held, or the texture refused: its own count, not the format's (REVIEW_R5 #8)
        fdexport::g_scratchFails++;
        return;
      }
    }
  } else {
    pre = fdexport::EnsurePreTex(s.dev, view, slot, dstFmt, 2 * bw, bh, slots);  // R91
  }
  if (!pre) {
    if (!fdexport::g_deferredNow) fdexport::g_preSkipFormat++;  // 0.7 fardepth: as FarCapture
    return;
  }
  ID3D11Texture2D* pairTex = mask ? scratch : pre;
  ID3D11DeviceContext* c = s.ctx;
  const bool check = g_verify.load(std::memory_order_relaxed) != 0;
  Bind before;
  if (check) before = ReadBind(c, s.ctx1);
  c->CopySubresourceRegion(pairTex, 0, 0, 0, 0, h.res, h.sub, &box);
  if (check) {
    fdexport::g_stateChecks++;
    if (!(ReadBind(c, s.ctx1) == before)) fdexport::g_stateDiffs++;
  }
  fdexport::g_hdrPre++;
  fdexport::g_preCopies++;
  p.d.preOverlay = pre;
  p.d.preOverlayFormat = static_cast<uint32_t>(mask ? DXGI_FORMAT_R8_UNORM : h.viewFmt);
  p.d.preOverlaySize = bw | (bh << 16);
  p.d.flags |= DCSVR_DEPTH_HAS_PRE_OVERLAY;
  p.d.flags &= ~static_cast<uint32_t>(DCSVR_DEPTH_PRE_POST_OVERLAY);
  if (p.postSrc) p.postSrc->Release();
  p.postSrc = h.res;
  h.res->AddRef();
  p.postSub = h.sub;
  p.postBox = box;
  p.postDst = pairTex;
  if (p.scratch >= 0) fdexport::g_scratchOwner[p.scratch] = -1;
  p.scratch = scratchIndex;
  p.maskDst = mask ? pre : nullptr;
  p.maskViewFmt = h.viewFmt;
  p.maskInPlace = inPlace;
  if (!fdexport::g_preLogged[view - 2]) {
    fdexport::g_preLogged[view - 2] = true;
    Log("far depth: HDR coverage of HMD view %d: pre at the %s, post at the ToneMappingPass begin: source %ux%u "
        "format %u (SRV format %u) -> box %u,%u %ux%u copied as format %u into %ux%u",
        view, g_dlssSeen[view - 2] ? "DLSSPass end" : "first pass after it (no DLSSPass)", h.texW, h.texH,
        static_cast<unsigned>(h.texFmt), static_cast<unsigned>(h.viewFmt), box.left, box.top, bw, bh,
        static_cast<unsigned>(dstFmt), 2 * bw, bh);
  }
}

// 5d. The HDR-interval pass boundaries of the focus view being rendered.
void HdrBoundary(void* pass, bool begin) {
  State& s = g_s;
  const int v = s.hmdOrd;
  if ((v != 2 && v != 3) || !fdexport::Active()) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  const bool hdr = fdexport::ViewHdr(v);  // this view's copies follow 5d (not fallen back, 5e)
  fdexport::HdrWatch& hw = fdexport::g_hw[v - 2];
  if (!begin) {
    if (strcmp(n, "DLSSPass") == 0) {
      g_dlssSeen[v - 2] = true;
      hw.pre = true;
      if (hdr) FarHdrPre(v);
    } else if (strcmp(n, "ToneMappingPass") == 0 && (g_hdrLearnView >= 0 || g_hdrArmOwn)) {
      g_hdrLearnView = -1;
      if (g_hdrArmOwn && !g_trOpen && !g_overlayArm) DisarmOm();
      g_hdrArmOwn = false;
    }
    return;
  }
  const bool preClass = strcmp(n, "OverlayHDRPass") == 0 || strcmp(n, "HistogramPass") == 0;
  if (preClass) hw.pre = true;
  if (hdr && !g_dlssSeen[v - 2] && !fdexport::g_pend[v - 2].copied && preClass) {
    const uint64_t n0 = fdexport::g_hdrPre.load();
    FarHdrPre(v);
    if (fdexport::g_hdrPre.load() != n0) fdexport::g_hdrFallback++;
  }
  if (strcmp(n, "ToneMappingPass") != 0) return;
  if (hw.pre) hw.tone = true;
  // Post: the same box right before ToneMappingPass reads it.
  fdexport::PendingPush& p = fdexport::g_pend[v - 2];
  if (hdr && p.on && p.postSrc) {
    FarPostOverlay(v);
    if (p.d.flags & DCSVR_DEPTH_PRE_POST_OVERLAY) fdexport::g_hdrPost++;
    p.postSrc->Release();
    p.postSrc = nullptr;
  }
  // Learn / re-check the source at this pass's first draw (hdr mode, also
  // while fallen back so the source can return (5e), or the trace).
  if ((fdexport::HdrMode() && (fdexport::g_mask & (1u << v))) || g_trOpen) {
    if (!g_armTable) g_hdrArmOwn = ArmOm(true);  // (a forward cockpit pass's arm is never taken as ours)
    ArmDraws();
    if (g_drawArmed) g_hdrLearnView = v;
  }
}

// 5e. At the frame end (after fdexport::EndFrame: nothing waits to be
// pushed): each focus view that was wanted and rendered this frame had a
// usable HDR pair or not; a sustained miss switches it to the overlay-mode
// copies, a sustained pair back to hdr.
void HdrWatchFrame() {
  const bool eval = fdexport::Active() && fdexport::HdrMode() && fdexport::g_preOn.load(std::memory_order_relaxed);
  static const char* const kWhy[4] = {"no ToneMappingPass source learnt",
                                      "no DLSSPass / OverlayHDRPass / HistogramPass pre point",
                                      "no ToneMappingPass after the pre point", "source format not a float HDR format"};
  for (int v = 2; v <= 3; ++v) {
    fdexport::HdrWatch& w = fdexport::g_hw[v - 2];
    const bool counted = eval && w.rendered && (fdexport::g_mask & (1u << v));
    const bool pre = w.pre, tone = w.tone;
    w.rendered = w.pre = w.tone = false;
    if (!counted) continue;
    if (w.fb) fdexport::g_hdrOverlayFrames++;
    const HdrSrc& h = g_hdr[v - 2];
    const int why = !h.res ? 0 : !pre ? 1 : !tone ? 2 : !fdexport::HdrFloatFormat(h.viewFmt) ? 3 : -1;
    if (why >= 0) {
      fdexport::g_hdrNoPair[why]++;
      w.ok = 0;
      if (w.fb || ++w.miss < fdexport::kHdrMissFallback) continue;
      w.fb = true;
      w.miss = 0;
      fdexport::ReleasePreView(v);
      fdexport::g_preLogged[v - 2] = false;
      fdexport::g_hdrToOverlay++;
      if (!w.fbLogged) {
        w.fbLogged = true;
        Log("far depth: HMD view %d: no usable HDR pair for %d frames (%s, format %u): overlay-mode coverage copies "
            "for this view until the HDR source returns",
            v, fdexport::kHdrMissFallback, kWhy[why], static_cast<unsigned>(h.viewFmt));
      }
    } else {
      w.miss = 0;
      if (!w.fb || ++w.ok < fdexport::kHdrOkReturn) continue;
      w.fb = false;
      w.ok = 0;
      fdexport::ReleasePreView(v);
      fdexport::g_preLogged[v - 2] = false;
      fdexport::g_hdrToHdr++;
      if (!w.backLogged) {
        w.backLogged = true;
        Log("far depth: HMD view %d: HDR pair back for %d frames (source format %u): hdr coverage again", v,
            fdexport::kHdrOkReturn, static_cast<unsigned>(h.viewFmt));
      }
    }
  }
}

void FarPreOverlaySeh(ID3D11RenderTargetView* rtv, const D3D11_VIEWPORT& vp) {
  __try {
    FarPreOverlay(rtv, vp);
  } __except (FaultNote(GetExceptionInformation(), kFaultPreOverlay)) {
    g_fault = true;
  }
}

// Overlay-class passes (far_depth.h 5): armed only while a focus view's
// depth is waiting for its pre-overlay colour.
bool IsOverlayPass(void* pass, bool* ldr) {
  char n[48];
  PassName(pass, n, sizeof(n));
  *ldr = strcmp(n, "OverlayLDRPass") == 0;
  return *ldr || strcmp(n, "GUIPass") == 0;
}
bool PreOverlayWaiting() {
  if (!fdexport::Active() || !fdexport::g_preOn.load(std::memory_order_relaxed)) return false;
  for (int v = 2; v <= 3; ++v) {  // views in hdr mode (5d) take their colour elsewhere
    const fdexport::PendingPush& p = fdexport::g_pend[v - 2];
    if (p.on && !p.copied && !fdexport::ViewHdr(v)) return true;
  }
  return false;
}
void OverlayPassBoundary(void* pass, bool begin) {
  if (begin) {
    bool ldr = false;
    if (g_overlayArm || !PreOverlayWaiting() || !IsOverlayPass(pass, &ldr)) return;
    ArmOm(true);  // (already armed by the overlay trace window: kept)
    // No context yet, the slots are unknown, or a forward cockpit pass holds
    // its own arm (no capture in it; not expected around an overlay pass).
    if (!g_armTable || g_usOnlyArm) return;
    g_overlayArm = true;
    g_overlayLdr = ldr;
    g_ovRtv = nullptr;
    fdexport::g_preArms++;
    // 5b: the view's OverlayLDRPass, watched for its scene composite while
    // its copy point is learnt or decided "after the composite".
    const int v = g_s.hmdOrd;
    if (ldr && (v == 2 || v == 3) && fdexport::g_pend[v - 2].on && !fdexport::g_pend[v - 2].copied &&
        !fdexport::ViewHdr(v) && fdexport::g_preMode[v - 2] != fdexport::kPreAtViewport) {
      ArmDraws();
      if (g_drawArmed) {
        g_cmp = Cmp{};
        g_cmp.view = v;
        g_cmpPassView = v;
        g_cmpPassObserved = false;
      }
    }
    return;
  }
  if (!g_overlayArm) return;
  bool ldr = false;
  if (!IsOverlayPass(pass, &ldr)) return;  // a nested pass
  if (g_cmpPassView >= 2) {
    const int v = g_cmpPassView;
    // Decided "after the composite" and no draw into the target came: the
    // depth goes without its pre-overlay colour (counted).
    if (g_cmp.view == v && g_cmp.pending && !g_cmp.learning) fdexport::g_cmpNoDraw++;
    if (!g_cmpPassObserved && fdexport::g_preMode[v - 2] == fdexport::kPreLearn) {
      const int m = fdexport::LearnEmpty(v);
      if (m != fdexport::kPreLearn) LogCopyPoint(v, m, 0, 0);
    }
    CmpFinish();
    g_cmpPassView = -1;
  }
  if (!g_trOpen) DisarmOm();  // the trace window keeps its arm to its own end
  g_overlayArm = false;
  for (int v = 2; v <= 3; ++v)  // with a post copy due: pushed after it, at the view's CopyToHMDPass begin
    if (fdexport::g_pend[v - 2].on && fdexport::g_pend[v - 2].copied && !fdexport::g_pend[v - 2].postSrc)
      fdexport::DoPush(v);
}

// [Perception] FarDepthOverlayTrace (far_depth.h 5b): a focus view's passes
// from ToneMappingPass begin to OverlayLDRPass end, with the draw entries
// redirected (only while tracing).
bool TraceIsTarget(ID3D11Resource* r) { return r && g_trView >= 2 && r == fdexport::g_target[g_trView - 2]; }
void TracePassEnd(const char* name) {
  State& s = g_s;
  ID3D11RenderTargetView* rtv = nullptr;
  s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  bool rtvT = false;
  if (rtv) {
    ID3D11Resource* r = nullptr;
    rtv->GetResource(&r);
    rtvT = TraceIsTarget(r);
    if (r) r->Release();
    rtv->Release();
  }
  ID3D11UnorderedAccessView* uav[8] = {};
  s.ctx->CSGetUnorderedAccessViews(0, 8, uav);
  int uavT = -1;
  for (int i = 0; i < 8; ++i)
    if (uav[i]) {
      ID3D11Resource* r = nullptr;
      uav[i]->GetResource(&r);
      if (uavT < 0 && TraceIsTarget(r)) uavT = i;
      if (r) r->Release();
      uav[i]->Release();
    }
  char l[300];
  snprintf(l, sizeof(l),
           "frame %llu view %d %s end: draws %d, into the pre-overlay target %d; left bound: RTV0 %s, CS UAV %s",
           static_cast<unsigned long long>(s.frame), g_trView, name, g_trDraws, g_trTargetDraws,
           rtvT ? "= target" : "other/none", uavT >= 0 ? "= target" : "other/none");
  fdexport::TraceLine(l);
}
void TraceClose() {
  if (!g_trOpen) return;
  g_trOpen = false;
  g_trView = -1;
  if (!g_overlayArm)
    DisarmOm();
  else if (g_cmp.view < 2)
    DisarmDraws();
}
void TraceOpen(int v, const char* where) {
  State& s = g_s;
  g_trOpen = true;
  g_trView = v;
  fdexport::g_tracedThisFrame = true;
  if (!g_armTable) ArmOm(true);
  ArmDraws();
  // What the DLSS pass left bound (its output, if DCS leaves it).
  ID3D11RenderTargetView* rtv = nullptr;
  s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  ID3D11Resource* rr = nullptr;
  if (rtv) {
    rtv->GetResource(&rr);
    rtv->Release();
  }
  ID3D11UnorderedAccessView* uav = nullptr;
  s.ctx->CSGetUnorderedAccessViews(0, 1, &uav);
  ID3D11Resource* ur = nullptr;
  if (uav) {
    uav->GetResource(&ur);
    uav->Release();
  }
  ID3D11ShaderResourceView* srv = nullptr;
  s.ctx->CSGetShaderResources(0, 1, &srv);
  ID3D11Resource* sr = nullptr;
  if (srv) {
    srv->GetResource(&sr);
    srv->Release();
  }
  static const char* const kMode[3] = {"learning", "first viewport after the bind", "after the scene composite"};
  char l[420];
  snprintf(l, sizeof(l),
           "frame %llu view %d: window opens at %s; left bound: RTV0 res %p, CS UAV0 res %p, CS SRV0 res %p; HDR "
           "source %p; pre-overlay target %p; LDR copy point %s; coverage mode %s; draw hooks %s",
           static_cast<unsigned long long>(s.frame), v, where, static_cast<void*>(rr), static_cast<void*>(ur),
           static_cast<void*>(sr), static_cast<void*>(g_hdr[v - 2].res), static_cast<void*>(fdexport::g_target[v - 2]),
           kMode[fdexport::g_preMode[v - 2]],
           fdexport::ViewHdr(v) ? "hdr" : fdexport::HdrMode() ? "overlay (hdr fallback)" : "overlay",
           g_drawArmed ? "in" : "NOT in (another module holds the table)");
  if (rr) rr->Release();
  if (ur) ur->Release();
  if (sr) sr->Release();
  fdexport::TraceLine(l);
}
void TraceBoundary(void* pass, bool begin) {
  State& s = g_s;
  char n[48];
  PassName(pass, n, sizeof(n));
  const int v = s.hmdOrd;
  const bool can = !g_trOpen && fdexport::g_ovTraceLeft.load(std::memory_order_relaxed) > 0 && fdexport::Active() &&
                   s.ctx && (v == 2 || v == 3);
  if (begin) {
    if (can && (strcmp(n, "OverlayHDRPass") == 0 || strcmp(n, "HistogramPass") == 0 ||
                strcmp(n, "ToneMappingPass") == 0)) {
      char where[80];
      snprintf(where, sizeof(where), "%s begin (no DLSSPass)", n);
      TraceOpen(v, where);
    }
    if (!g_trOpen) return;
    strncpy_s(g_trPass, n, _TRUNCATE);
    g_trDraws = g_trTargetDraws = 0;
    return;
  }
  if (g_trOpen) {
    TracePassEnd(n);
    return;  // closed at the view's CopyToHMDPass begin
  }
  if (can && strcmp(n, "DLSSPass") == 0) {
    TraceOpen(v, "DLSSPass end");
    strncpy_s(g_trPass, "(after DLSSPass)", _TRUNCATE);
    g_trDraws = g_trTargetDraws = 0;
  }
}

void FlushPending(bool afterWater, bool seaEnd) {
  State& s = g_s;
  if (s.hasFarPending) {
    s.hasFarPending = false;
    FarCapture(s.farPending, s.farIdx, seaEnd);
    ReleaseRun(s.farPending);
  }
  if (s.hasGridPending) {
    s.hasGridPending = false;
    SampleGrid(s.gridPending, afterWater);
    ReleaseRun(s.gridPending);
  }
  if (!s.hasPending) return;
  s.hasPending = false;
  Sample(s.pending, s.pendingIdx, s.pendingW, s.pendingH, s.pendingHmd, afterWater);
  ReleaseRun(s.pending);
}

// Small render-thread round, kSrPassIs (config.inc): the name compared where it lies, with PassName + strcmp's answer in
// every case. PassName copies the n bytes (0 < n < 40, else "") and strcmp stops at the copy's first NUL: so the name
// (length len, no NUL inside) is equal iff len <= n, the first len bytes are the name's, and the byte after them is a
// NUL or the end (len == n). The first and the last of the n bytes are read as the copy reads them (the n bytes span at
// most two pages): an unreadable name faults exactly when the copy did, and the answer is then the copy's "" (len 0).
uint64_t g_passIsInPlace = 0;  // tests, bench
bool PassIsInPlace(void* pass, const char* name, size_t len) {
  __try {
    const uint8_t* b = static_cast<const uint8_t*>(pass);
    const uint64_t n = *reinterpret_cast<const uint64_t*>(b + 8);
    if (n == 0 || n >= 40) return len == 0;
    (void)*reinterpret_cast<const volatile uint8_t*>(b + 0x10);
    (void)*reinterpret_cast<const volatile uint8_t*>(b + 0x10 + n - 1);
    if (len > n || memcmp(b + 0x10, name, len) != 0) return false;
    return len == n || b[0x10 + len] == 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return len == 0;
  }
}
inline bool PassIs(void* pass, const char* name) {
  if (SmallRt(kSrPassIs)) {
    ++g_passIsInPlace;
    return PassIsInPlace(pass, name, strlen(name));
  }
  char n[48];
  PassName(pass, n, sizeof(n));
  return strcmp(n, name) == 0;
}

// R46: hmdOrd is stale until the next frame start after an install from the config thread (g_cpSynced false).
// R48: a re-install (Depth boost off and on again while flying) also kept the previous install's hmdOrd and
// lastHmdCount: the rest of that frame's views were numbered from the old count and cockpit ipd (its guard:
// lastHmdCount >= 2, hmdOrd <= 3) took a pass for another HMD view (another eye's shift) for a frame. Now every
// install starts from the counts of the first one (no HMD view known until a frame start).
void UnsyncViewCount() {
  g_cpSynced = false;
  g_s.hmdOrd = 0;
  g_s.lastHmdCount = 0;
}

void EndFrame() {
  State& s = g_s;
  CloseRun();
  FlushPending(s.waterSeen);
  for (int i = 0; i < 2; ++i) {  // three views: a periphery copy not flushed by now would be read with the next frame
    if (tvexp::g_hasPend[i]) ReleaseRun(tvexp::g_pend[i]), tvexp::g_hasPend[i] = false;
    if (tvexp::g_hasDesc[i]) ReleaseRun(tvexp::g_postRun[i]), tvexp::g_hasDesc[i] = false;
  }
  if (!s.sampled && ConeSampling()) {
    g_noTarget++;
    QueueInvalid(nullptr, 2, false);
  }
  // The cone paused (no gaze reader): one record that is not valid, so the block never holds a stale depth meanwhile.
  static bool pausedInvalid = false;
  if (g_coneOn.load() && !ConeSampling()) {
    if (!pausedInvalid && s.count < 3) {  // (the ring full: tried again next frame)
      QueueInvalid(nullptr, 2, false);
      pausedInvalid = true;
    }
  } else {
    pausedInvalid = false;
  }
  s.decided = false;
  s.periphery = false;
  s.lastSizes.swap(s.sizes);
  s.sizes.clear();
  s.runsThisFrame = 0;
  s.sampled = false;
  hmdtr::FrameEnd(s.frame, s.hmdOrd, s.lastHmdCount, g_hmdOffset.load(std::memory_order_relaxed));  // #64 round 5
  s.lastHmdCount = s.hmdOrd;
  s.hmdOrd = 0;
  g_cpSynced = true;  // R46: hmdOrd counts from a frame start from here on
  s.content = false;
  g_dlssSeen[0] = g_dlssSeen[1] = false;
  if (fdexport::g_on.load(std::memory_order_relaxed)) {
    zerotiles::HdrEnd(g_s.ctx);  // GPU map plan line "hdr" only
    fdexport::EndFrame();
    HdrWatchFrame();
  }
  if (ckipd::g_on.load(std::memory_order_relaxed)) ckipd::EndFrame();
  if (cmask::g_on.load(std::memory_order_relaxed)) cmask::OnEndFrame();  // R65: a frame xrEndFrame did not commit
  ++s.verifyCounter;
  ++s.frame;
  ::dmask::g_frame.store(s.frame, std::memory_order_relaxed);  // [DLSS] masks: last frame's no longer match (FindViewMasks)
  g_frames++;
  dxtrim::OnFrameEnd(s.dev, g_quadFrame.load(std::memory_order_relaxed));  // [Dev] TrimAfterFlySec (0: returns)
  symtr::EndFrame();  // R94: the traced frame's text out, its copies polled, the next frame's role (cheap while idle)
  Poll();
  PollGrid();
  if ((s.frame & 63) == 0) EvictSrvs();
}

// [Perception] FixationDepthVerify=2: one trace of the top-level passes
// (name, begin/end, at a GBufferPass end the bound DSV and viewport), logged
// by Tick.
std::atomic<int> g_traceLeft{0};
std::vector<std::string> g_trace;  // render thread fills, Tick reads after g_traceDone
std::atomic<bool> g_traceDone{false};


void TraceStep(void* pass, bool begin, int depth) {
  State& s = g_s;
  char name[48];
  PassName(pass, name, sizeof(name));
  char line[300];
  const bool gb = plod::KindRaw(pass) == plod::kGBuffer;
  if (begin && depth == 0) {
    g_traceDsvN = 0;
    if (!gb) {
      if (g_passDsv) g_passDsv->Release();
      g_passDsv = nullptr;
      ArmOm();
    }
  }
  char binds[160] = "";
  if (!begin && depth == 0) {
    if (!gb) DisarmOm();
    for (int i = 0; i < g_traceDsvN; ++i) {
      ID3D11Resource* res = nullptr;
      g_traceDsv[i]->GetResource(&res);
      char one[40];
      snprintf(one, sizeof(one), " %p(tex %p)", static_cast<void*>(g_traceDsv[i]), static_cast<void*>(res));
      if (res) res->Release();
      strncat_s(binds, one, _TRUNCATE);
    }
  }
  if (!begin && gb && s.ctx) {
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    s.ctx->OMGetRenderTargets(1, &rtv, &dsv);
    D3D11_VIEWPORT vp{};
    UINT n = 1;
    s.ctx->RSGetViewports(&n, &vp);
    snprintf(line, sizeof(line), "%d end   %s dsv %p rtv %p vp %.0fx%.0f, DSVs bound in the pass:%s", depth, name,
             static_cast<void*>(dsv), static_cast<void*>(rtv), vp.Width, vp.Height, binds);
    if (dsv) dsv->Release();
    if (rtv) rtv->Release();
  } else {
    snprintf(line, sizeof(line), "%d %s %s%s%s", depth, begin ? "begin" : "end  ", name, binds[0] ? " DSVs:" : "",
             binds);
    if (!begin && depth == 0 && !gb && g_passDsv) {
      g_passDsv->Release();
      g_passDsv = nullptr;
    }
  }
  g_trace.emplace_back(line);
  if (g_traceLeft.fetch_sub(1) == 1) g_traceDone = true;
}

bool ArmUsOnly(bool draws);
void DisarmUsOnly();
// The forward cockpit pass's arm (its own, or its share of another feature's)
// still holds both upload entries of the table DCS's context uses at the pass
// end (no d3d11 switch took them after the last re-arm point).
bool UsOnlyArmIntact() {
  void** vt = g_armTable;
  if (!(g_usOnlyArm || g_fwdNested) || !g_usArmed || !vt || !g_s.ctx || *reinterpret_cast<void***>(g_s.ctx) != vt)
    return false;
  return vt[g_usSlot] == reinterpret_cast<void*>(&UsHook) && vt[g_us1Slot] == reinterpret_cast<void*>(&Us1Hook);
}
// Cockpit ipd (cockpit_ipd.h): the forward cockpit passes (ArmUsOnly: their
// own arm or nested in another feature's) and, in phase 2,
// GBufferLightingPass of a patched view (the in-pass arm with the draw
// entries: the OM / viewport calls re-arm them after a d3d11 table switch).
// The begin paths start nothing unless ckipd::Active(); the end paths run
// regardless (also after a fault), so a pass of ours is always closed:
// restore, class, arm. Order at a forward pass end: PassEnd (its restore
// uploads go through the still-armed hooks, forwarded unchanged), then the
// arm; this runs before far depth's boundary work for the same boundary
// (OnBoundaryInner), so a far depth arm ending at the same boundary finds
// the forward share already gone.
void CockpitIpdBoundary(void* pass, bool begin, int k) {
  ckipd::CostScope cost(ckipd::kCostBoundary);
  // Another pass's boundary inside an open forward cockpit pass: one more
  // re-arm point (never at the pass's own end: its intact check must see a loss).
  if ((g_usOnlyArm || g_fwdNested) && ckipd::PassOpen() && !ckipd::PassOwns(pass)) UsRearm();
  if (k != plod::kOther) return;
  // R32 (ovl_cpu.h): which overlay pass of which HMD view is open (the record replay's view); at its end the
  // backstop restore of DCS's camera bytes.
  if (ckipd::ocpu::Installed()) ckipd::ocpu::PassBoundary(pass, begin, g_s.hmdOrd);
  if (begin) {
    if (ckipd::PassBegin(pass)) {
      ckipd::PassArmed(ArmUsOnly(false));
    } else if (!ckipd::Dormant() && PassIs(pass, "GBufferLightingPass") && ckipd::LightBegin(pass)) {  // R128: no moved view
      bool ok = false;
      if (!g_armTable) {
        g_tpCk = true;  // cockpit ipd's lighting arm: R32's Unmap point too
        ArmOm();
        g_tpCk = false;
        g_ckLightArm = g_armTable != nullptr;
        ok = g_armTable && g_usArmed;
        if (ok) ArmDraws();
        ok = ok && g_drawArmed;
        if (!ok) DisarmOm();
      }
      if (!ok) ckipd::LightArmFailed();
    }
  } else if (ckipd::PassOwns(pass)) {
    ckipd::PassEnd(pass, UsOnlyArmIntact());
    DisarmUsOnly();
  } else if (ckipd::LightOwns(pass)) {
    LightEndSeh();  // before the disarm: a repair draw goes through the still-armed draw entries
    DisarmOm();
  }
}
// The cockpit ipd boundary as OnBoundaryInner calls it. Dual camera on: CockpitIpdBoundary (it also passes the overlay
// pass boundaries on to ovl_cpu.h). 0.7 Sharp HUD without the dual camera (ckipd::TickSymbologyOnly): ovl_cpu.h's hooks
// are in but g_on stays false, so only the overlay pass boundary goes on. Which overlay pass of which HMD view is open
// is what lets the record render point report records and replay ends to the symbology export (without it the export
// saw none: views present 0, live 2026-11-21).
void CockpitIpdGate(void* pass, bool begin, int k) {
  if (ckipd::g_on.load(std::memory_order_relaxed))
    CockpitIpdBoundary(pass, begin, k);
  else if (k == plod::kOther && ckipd::ocpu::Installed())
    ckipd::ocpu::PassBoundary(pass, begin, g_s.hmdOrd);
}
// Cockpit ipd's overlay passes (OverlayHDRPass, OverlayLDRPass, GUIPass of an
// HMD view): begun after far depth's own begin work for the same boundary, so
// far depth's overlay / trace arm (ArmOm, no upload entries) is already held
// and ours nests in it (ArmUsOnly adds the upload entries and removes them at
// our end, which comes first at the shared end boundary: CockpitIpdBoundary
// runs before far depth's end work). With no arm held, its own arm.
// The draw entries and the state-call toggle points (kTpBasic..: IASetVertexBuffers, PSSetShaderResources, ...)
// are armed in every overlay pass of a moved view (live 2026-10-13: a draw or state call that makes d3d11
// submit its command buffer leaves the table in the "after flush" state, and the next effect upload went past
// the hook: one frame of HUD / MFD symbols at the boosted eye, every few seconds). Each of these hooks puts the
// upload entries back right after the call (DrawPost -> InPassRearm, AfterToggle). The
// draw probe (OvlDrawProbe: the diagnostics of the bound constant buffers) runs for a budget of passes only.
void CockpitIpdOverlayBegin(void* pass) {
  ckipd::CostScope cost(ckipd::kCostBoundary);
  if (!ckipd::OvlBegin(pass)) return;
  const bool ovl = ckipd::t_cls == ckipd::kClsOvl;
  const bool own = !g_armTable;
  // The cpu path (R32): the arm only observes the effect uploads (the learner's samples): the upload entries and
  // the basic toggle points; no draw entries, no state-call toggle points (no image depends on them).
  // A text burst needs the actual D3D draw count and the state-call repairs
  // even at scale 1. Leave the normal CPU learner and LDR arm alone.
  const bool full = ovl && (!ckipd::PathCpu() || (!ckipd::t_ovlLdr && symtr::Helmet()));
  const bool ok = ArmUsOnly(full && own);
  ckipd::PassArmed(ok);
  if (!full) {
    if (ok && g_fwdNested && ovl) ckipd::g_st.ovlNested++;
    return;
  }
  if (ok && ovl && !own && g_fwdNested && !g_drawArmed) {  // nested in far depth's arm: its draw entries too
    ArmDraws();
    g_ovlAddedDraws = g_drawArmed;
  }
  if (ok && ovl && !own && g_fwdNested && g_armTable) ArmTpExtendedD3d11Only(g_armTable);  // its state-call points (R49: d3d11's own only)
  if (ok && ovl && !ckipd::PathCpu() && g_drawArmed && ckipd::OvlProbeDraws()) ckipd::OvlProbePassArmed();
  if (ok && g_fwdNested && ovl) ckipd::g_st.ovlNested++;
}

// [Perception] CockpitTrueIpdFrameDump: an HMD view's OverlayLDRPass / GUIPass while a dump captures that view.
// Its render target binds are the view's own image (between passes DCS has its default frame buffer bound, the
// desktop mirror, the same for every view). Begun after far depth's begin work and before cockpit ipd's overlay
// begin for the same boundary: an arm already held (far depth's) is used as it is, else the dump takes its own
// (OM / viewport entries only, as far depth's overlay arm), and cockpit ipd's overlay arm nests in it as it nests
// in far depth's. Ended after cockpit ipd's and far depth's end work (their shares are gone by then).
void DumpPassBoundary(void* pass, bool begin) {
  State& s = g_s;
  if (begin) {
    if (g_dumpPass) return;  // (nested: the outer watched pass keeps it)
    char n[48];
    PassName(pass, n, sizeof(n));
    if (!ckipd::DumpPassWanted(s.hmdOrd, n)) return;
    ckipd::DumpPassOpen(s.hmdOrd);
    g_dumpPass = true;
    if (!g_armTable) g_dumpArm = ArmOm(true);
    return;
  }
  if (!g_dumpPass) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  if (strcmp(n, "OverlayLDRPass") != 0 && strcmp(n, "GUIPass") != 0) return;  // a nested pass
  ckipd::DumpPassClose();
  g_dumpPass = false;
  if (g_dumpArm) {
    g_dumpArm = false;
    DisarmOm();
  }
}

void OnBoundaryInner(void* pass, bool begin) {
  State& s = g_s;
  const int k = plod::KindRaw(pass);
  // #64 round 5: the boundary trace (a frame-ending pass goes into the next frame's trace, after EndFrame)
  const bool endsFrame = begin && (k == plod::kCascade || k == plod::kHeight) && s.content;
  if (!endsFrame) hmdtr::Boundary(k, begin);
  // 0.7 three views: the frame's wanted mask, the right periphery's passes (three_views.h narrows their terrain
  // chain), and the periphery depth copies (after the water, before the transparents, at the latest at the next view).
  if (tvc::g_cfgOn.load(std::memory_order_relaxed)) {
    tvexp::FrameStart(s.frame);
    if (const auto f = tvc::g_onPass.load(std::memory_order_relaxed)) f(begin, s.lastHmdCount == 4 && s.hmdOrd == 1);
    if (tvexp::HasPending()) {
      if (!begin && PassIs(pass, "WaterSeaPass")) {
        tvexp::Flush(true);
      } else if (begin && (k == plod::kGBuffer || k == plod::kLights || k == plod::kHmd || k == plod::kCascade ||
                           k == plod::kHeight)) {
        tvexp::Flush(s.waterSeen);
      } else if (begin && k == plod::kOther) {
        char pn[48];
        PassName(pass, pn, sizeof(pn));
        if (strstr(pn, "Transparent")) tvexp::Flush(s.waterSeen);
      }
    }
    // The post copy (after the pre copy above): after the view's TransparentCockpitPass (glass), else at the next view's or HMD pass begin.
    if (!begin && (s.hmdOrd == 0 || s.hmdOrd == 1) && tvexp::g_hasDesc[s.hmdOrd] && PassIs(pass, "TransparentCockpitPass"))
      tvexp::Post(s.hmdOrd, true);
    else if (begin && (k == plod::kGBuffer || k == plod::kLights || k == plod::kHmd) && (tvexp::g_hasDesc[0] || tvexp::g_hasDesc[1]))
      tvexp::PostAll();
    // The fill inside the engine: the OM entries armed for the periphery views' TransparentCockpitPass (TvOnBind).
    if (k == plod::kOther &&
        (g_tvArm || g_tvOwnArm || (begin && tvexp::Flag() && !(tvc::g_isolate.load(std::memory_order_relaxed) & 2u))) &&
        PassIs(pass, "TransparentCockpitPass")) {
      if (begin && (s.hmdOrd == 0 || s.hmdOrd == 1) && s.lastHmdCount == 4 && tvexp::g_hasDesc[s.hmdOrd]) {
        if (!g_armTable) g_tvOwnArm = ArmOm(true);
        if (g_armTable && !g_usOnlyArm) g_tvArm = true, g_tvView = s.hmdOrd;
      } else if (!begin) {
        g_tvArm = false;
        if (g_tvOwnArm) {
          g_tvOwnArm = false;
          if (!g_overlayArm && !g_trOpen && !g_cmOvlArm) DisarmOm();
        }
      }
    }
  }
  // R74b: mask v1.1 overlay symbology, an HMD view's OverlayHDRPass begin: its pre signature and its arm, before any
  // other work of this boundary (no arm held yet; far depth's and cockpit ipd's overlay arms nest in ours).
  if (begin && k == plod::kOther && cmask::covl::Wanted()) cmask::covl::Boundary(pass, true, s.hmdOrd);
  // R95: the symbology export's view windows (OverlayHDRPass begin, before any arm of this boundary: its constant
  // uploads), its pass watch until the tone map, the overlay pass's end (an open run closes).
  if (k == plod::kOther && cmask::SymWanted() && cmask::Active()) cmask::sym::Boundary(pass, begin, s.hmdOrd);
  if (ProbesWanted()) ProbeBoundary(pass, begin, k);  // R41 live probes (dev, measure only)
  if (symtr::Busy() || g_stTmView >= 0 || g_stArmOwn) SymTraceBoundary(pass, begin, k);  // R94 (dev, measure only)
  if ((symtr::g_on.load(std::memory_order_relaxed) && symtrcfg::g_fx.load(std::memory_order_relaxed) > 0) || g_etrPass ||
      g_etrArmOwn)
    EffectsTraceBoundary(pass, begin, k);  // fg-ghosting effects trace (dev, measure only)
  if (::dmask::g_masksOn.load(std::memory_order_relaxed) || g_mkPass || g_mkArmOwn)
    MaskBoundary(pass, begin, k);  // [DLSS] EdgeRepairLightMask
  if (starsz::Wanted() || g_szView >= 0 || g_szArmOwn || starsz::FrameOn(s.frame)) StarBoundary(pass, begin, k);  // [Color] StarSize
  if (cpass::Wanted() || g_cpView >= 0 || g_cpLearnView >= 0 || g_cpArmOwn || g_cpLearnArmOwn || cpass::g_tp.open)
    ColorBoundary(pass, begin, k);  // R42 colour modes
  if (ckipd::g_dumpActive && k == plod::kOther && s.hmdOrd >= 0 && s.hmdOrd <= 3) {  // CockpitTrueIpdFrameDump
    char pn[48];
    PassName(pass, pn, sizeof(pn));
    ckipd::DumpNotePass(s.hmdOrd, pn, begin);
  }
  CockpitIpdGate(pass, begin, k);  // (0.7: also the Sharp HUD alone's overlay pass boundaries)
  // [Perception] CockpitTrueIpdFrameDump: the views' final image at their CopyToHMDPass begin.
  if (begin && k == plod::kHmd && ckipd::g_on.load(std::memory_order_relaxed) && ckipd::Active())
    ckipd::DumpAtHmd(s.hmdOrd);
  // Far depth export: Quad Views' wanted views, once per frame at its first boundary.
  if (fdexport::g_on.load(std::memory_order_relaxed)) {
    fdexport::DecideFrame();
    if (k == plod::kOther) {
      if (begin) TraceBoundary(pass, true);
      HdrBoundary(pass, begin);
      OverlayPassBoundary(pass, begin);
      if (!begin) TraceBoundary(pass, false);
    } else if (begin && g_trOpen && (k == plod::kGBuffer || k == plod::kHmd)) {
      TraceClose();  // the window's OverlayLDRPass end did not come
    }
    // 5c: after the view's last overlay pass, before CopyToHMDPass: the
    // post-overlay copy, then the push (same frame, before xrEndFrame).
    if (begin && k == plod::kHmd && (s.hmdOrd == 2 || s.hmdOrd == 3) && fdexport::g_pend[s.hmdOrd - 2].postSrc) {
      fdexport::PendingPush& p = fdexport::g_pend[s.hmdOrd - 2];
      if (fdexport::ViewHdr(s.hmdOrd)) {  // 5d: no ToneMappingPass came after the pre copy: no colour this frame
        p.d.flags &= ~static_cast<uint32_t>(DCSVR_DEPTH_HAS_PRE_OVERLAY | DCSVR_DEPTH_PRE_POST_OVERLAY);
        p.postSrc->Release();
        p.postSrc = nullptr;
        fdexport::g_hdrNoPost++;
      } else {
        FarPostOverlay(s.hmdOrd);
      }
      fdexport::DoPush(s.hmdOrd);
    }
  }
  // R74b: the OverlayHDRPass end, after cockpit ipd's and far depth's end work: post signature and the 128 texels.
  if (!begin && k == plod::kOther && (g_cmOvlArm || cmask::covl::g_passView >= 0)) cmask::covl::Boundary(pass, false, s.hmdOrd);
  // [Perception] CockpitTrueIpdFrameDump: the views' overlay pass render targets (their own images).
  if (k == plod::kOther &&
      (g_dumpPass || (begin && (ckipd::g_dumpActive || ckipd::g_dumpReq.load(std::memory_order_relaxed) > 0) &&
                      ckipd::g_on.load(std::memory_order_relaxed) && ckipd::Active())))
    DumpPassBoundary(pass, begin);
  if (begin && k == plod::kOther && ckipd::g_on.load(std::memory_order_relaxed)) CockpitIpdOverlayBegin(pass);
  if (s.hasPending || s.hasGridPending || s.hasFarPending || cmask::HasPending()) {
    // The water passes of the target view: depth with water after WaterSeaPass.
    if (!begin && (PassIs(pass, "WaterSeaPass") || PassIs(pass, "RiversPass"))) {
      s.waterSeen = true;
      if (PassIs(pass, "WaterSeaPass")) {
        cmask::Flush(0);  // R65
        FlushPending(true, true);
      }
    } else if (begin && (k == plod::kGBuffer || k == plod::kLights || k == plod::kHmd || k == plod::kCascade ||
                         k == plod::kHeight || PassIs(pass, "GBufferLightingPass"))) {
      if (cmask::HasPending()) cmask::Flush(PassIs(pass, "GBufferLightingPass") ? 1 : 3);  // R65
      FlushPending(s.waterSeen);
    } else if (begin && k == plod::kOther && cmask::HasPending()) {
      // R65: never after a transparent pass of the view (DCS's transparent cockpit materials write COCKPIT into the
      // stencil: the canopy glass would become cockpit).
      char pn[48];
      PassName(pass, pn, sizeof(pn));
      if (strstr(pn, "Transparent")) cmask::Flush(2);
    }
  }
  if (begin) {
    if (k == plod::kGBuffer) {
      cmask::covl::Abort();  // R74b: an OverlayHDRPass whose end did not come
      cmask::sym::Abort();   // R95: the same for the symbology's runs
      if (g_hdrArmOwn || g_hdrLearnView >= 0) {  // a ToneMappingPass whose end did not come
        g_hdrLearnView = -1;
        if (g_hdrArmOwn && !g_overlayArm && !g_trOpen) DisarmOm();
        g_hdrArmOwn = false;
      }
      if (g_overlayArm) {  // an overlay pass whose end did not come
        CmpFinish();
        g_cmpPassView = -1;
        g_trOpen = false;
        DisarmOm();
        g_overlayArm = false;
      }
      if (g_cpView >= 0 || g_cpLearnView >= 0 || g_cpArmOwn || g_cpLearnArmOwn) {  // R42: a pass whose end did not come
        if (g_cpTpAdded && g_armTable) DisarmTpExtended(g_armTable);  // R47
        g_cpTpAdded = false;
        g_cpView = g_cpLearnView = -1;
        if ((g_cpArmOwn || g_cpLearnArmOwn) && !g_overlayArm && !g_trOpen && !g_hdrArmOwn) DisarmOm();
        g_cpArmOwn = g_cpLearnArmOwn = false;
      }
      if (g_tvArm || g_tvOwnArm) {  // 0.7 three views: a TransparentCockpitPass whose end did not come
        g_tvArm = false;
        if (g_tvOwnArm) {
          g_tvOwnArm = false;
          if (!g_overlayArm && !g_trOpen && !g_cmOvlArm && !g_hdrArmOwn) DisarmOm();
        }
      }
      if (g_dumpPass || g_dumpArm) {  // a frame dump's watched pass whose end did not come
        ckipd::DumpPassClose();
        g_dumpPass = false;
        if (g_dumpArm) DisarmOm();
        g_dumpArm = false;
      }
      if (g_szView >= 0 || g_szArmOwn) StarClose();  // [Color] StarSize: a pass whose end did not come
      if (g_mkPass || g_mkArmOwn) {  // [DLSS] EdgeRepair's masks: a transparent pass whose end did not come
        g_mkPass = false;
        g_mkView = -1;
        g_mkReplay = false;
        g_mkDepthNext = false;
        MaskCarryDrop();
        MaskKeepDisarm();
        MaskDisarm();
        MaskTargetDrop();
        CensusDrop();
      }
      if (g_etrPass || g_etrArmOwn) {  // the effects trace: the same
        EffectsTraceCloseClass();
        g_etrPass = false;
        EffectsTraceDisarm();
      }
      if (g_passDsv) g_passDsv->Release();
      g_passDsv = nullptr;
      if (g_passMv) g_passMv->Release();  // R70
      g_passMv = nullptr;
      g_seqN = 0;
      g_gbBegun = true;  // R69
      g_beginDsv = nullptr;
      if (s.ctx) {
        s.ctx->OMGetRenderTargets(0, nullptr, &g_beginDsv);
        if (g_beginDsv) g_beginDsv->Release();  // identity only: DCS keeps it bound
      }
      fdexport::BeginGBufferPass();
      ArmOm();
      return;
    }
    if (s.run.open) CloseRun();
    if ((k == plod::kCascade || k == plod::kHeight) && s.content) {
      EndFrame();
      hmdtr::Boundary(k, true);  // #64 round 5
    }
    return;
  }
  if (k == plod::kHmd) {
    // Far depth: the view's last chance before xrEndFrame (no pre-overlay copy came).
    if (fdexport::g_on.load(std::memory_order_relaxed) && (s.hmdOrd == 2 || s.hmdOrd == 3)) {
      fdexport::DoPush(s.hmdOrd);
      fdexport::g_hw[s.hmdOrd - 2].rendered = true;  // 5e: this frame counts for the view
    }
    ++s.hmdOrd;
    s.content = true;
    return;
  }
  if (k != plod::kGBuffer) return;
  DisarmOm();
  if (s.ctx && !g_passDsv && g_gbBegun) PickPassDsv();  // R69: only for a pass whose begin this install saw
  if (!g_gbBegun) g_seqN = 0;
  g_gbBegun = false;
  if (!s.ctx) {
    // DCS's device (shadow instancing or the split filter found it); its
    // immediate context is the one the passes run on.
    ID3D11Device* dev = shadowinst::g_device;
    if (dev)
      dev->AddRef();
    else if (sfilt::Ctx* c = sfilt::g_ctx.load())
      c->GetDevice(&dev);
    else
      dev = pdev::Device();  // [General] PerceptionOnly: neither of them is installed
    if (!dev) return;
    const bool ok = EnsureDevice(dev);
    dev->Release();
    if (!ok) {
      g_fault = true;
      Log("fixation depth: D3D resources could not be created; off");
      return;
    }
  }
  Run nr;
  ID3D11RenderTargetView* mv = g_passMv;  // R70: this pass's MV target (reference), with its DSV
  g_passMv = nullptr;
  if (!CaptureRun(nr)) {
    if (mv) mv->Release();
    return;
  }
  if (const fcttap::DepthFn ct = fcttap::g_depth.load(std::memory_order_relaxed)) ct(nr.tex, nr.texW);  // contract
  s.content = true;
  if (s.run.open && !SameTarget(s.run, nr.tex, nr.slice, nr.vp)) CloseRun();
  nr.passes = 1;
  if (s.run.open) {
    // Same view: keep the latest pass's state (the main pass after the cockpit).
    nr.passes = s.run.passes + 1;
    ReleaseRun(s.run);
  } else if (g_runMv) {  // R70: a new run; the previous run's MV target goes
    g_runMv->Release();
    g_runMv = nullptr;
  }
  if (mv) {  // R70: the latest pass of the run that had an MV target
    if (g_runMv) g_runMv->Release();
    g_runMv = mv;
  }
  s.run = nr;
}

qvbusy::InFlight g_busy;  // OnBoundary: two locked adds a pass boundary, or with [D3D] HookLean (kHlLocks) this thread's lane
std::atomic<bool> g_installed{false};  // written before g_busy is asked, read after a boundary counted itself in (busy_lanes.h)

// Uninstall (config thread): a cockpit ipd pass of ours still open is closed
// on the render thread at its next pass boundary (its restore and its arm),
// so no patched bytes stay in a buffer DCS does not upload again.
std::atomic<bool> g_ckCloseReq{false}, g_ckCloseDone{false};
void CkCloseOnRenderThread() {
  if (ckipd::PassOpen()) {
    if (ckipd::t_cls == ckipd::kClsLight) {
      LightEndSeh();
      DisarmOm();
    } else {
      void* pass = ckipd::t_pass;
      ckipd::PassEnd(pass, UsOnlyArmIntact());
      DisarmUsOnly();
    }
  }
  if (ckipd::g_restN) RestoreAllSeh();
}

// The boundary work (OnBoundary's __try).
void OnBoundaryBody(void* pass, bool begin, int depth) {
  // Far depth export, uninstall: the layer's references and our copies
  // are released here, on the thread Quad Views reads them on.
  if (g_ckCloseReq.load()) {
    CkCloseOnRenderThread();
    g_ckCloseReq = false;
    g_ckCloseDone = true;
  }
  if (fdexport::g_releaseReq.load()) {
    fdexport::ReleaseAll();
    if (g_s.hasFarPending) {
      g_s.hasFarPending = false;
      ReleaseRun(g_s.farPending);
    }
    fdexport::g_releaseReq = false;
    fdexport::g_releaseDone = true;
  }
  // The DLSS masks after a latched injection fault (dlss_masks.h g_masksReleaseReq): outside a mask pass only.
  if (::dmask::g_masksReleaseReq.load(std::memory_order_acquire) && !g_mkPass && !g_mkArmOwn &&
      !::dmask::g_masksOn.load(std::memory_order_relaxed)) {
    MaskRelease();
    ::dmask::g_masksReleaseReq.store(false, std::memory_order_release);
    Log("dlss repair: mask textures released (the injection is off for this session)");
  }
  MaskPartsDrop();  // B5: an alpha-effect / glass mask whose part is off (cheap: four pointer tests each)
  if (g_traceLeft.load(std::memory_order_relaxed) > 0 && depth <= 1) TraceStep(pass, begin, depth);
  if (depth == 0 && ckipd::Active()) ckipd::Poll();  // BoostOut / GazeOut records
  hmdtr::g_depth = depth;  // #64 round 5
  OnBoundaryInner(pass, begin);
}

// Its own function: no destructor beside a __try (OnBoundary's Scope).
void OnBoundaryGuarded(void* pass, bool begin, int depth, bool faulted) {
  __try {
    if (faulted)
      CockpitIpdBoundary(pass, begin, plod::KindRaw(pass));
    else
      OnBoundaryBody(pass, begin, depth);
  } __except (FaultNote(GetExceptionInformation(), kFaultBoundary)) {
    g_fault = true;
  }
}

void OnBoundary(void* pass, bool begin, int depth) {
  if (GetCurrentThreadId() != ptiming::g_topTid.load(std::memory_order_relaxed)) return;
  // After a fault only a cockpit ipd pass that is still open is closed (its
  // restore, its class and its arm); everything else stops as before.
  const bool faulted = g_fault.load(std::memory_order_relaxed);
  if (faulted && !(ckipd::g_on.load(std::memory_order_relaxed) && ckipd::PassOpen())) return;
  const qvbusy::Scope in(g_busy, HookLean(kHlLocks));
  // A pass that loaded the callback before Uninstall took it out (its end
  // still arrives here): nothing may be created or bound any more.
  if (!g_installed.load()) return;
  OnBoundaryGuarded(pass, begin, depth, faulted);
}
// ---------------------------------------------------------------------------
// Control (config thread)
// ---------------------------------------------------------------------------

bool g_faultLogged = false;
ULONGLONG g_lastLog = 0, g_lastOpen = 0;

void OpenMappings() {
  if (!g_gridMap && g_gridOn.load()) {
    g_gridMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 16384, GridName().c_str());
    if (g_gridMap) {
      void* v = MapViewOfFile(g_gridMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(DepthGrid));
      if (!v) {
        CloseHandle(g_gridMap);
        g_gridMap = nullptr;
      } else {
        g_gridView = v;
      }
    }
  }
  if (!g_depthMap && g_coneOn.load()) {
    g_depthMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, DepthName().c_str());
    if (g_depthMap) {
      void* v = MapViewOfFile(g_depthMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(DepthIn));
      if (!v) {
        CloseHandle(g_depthMap);
        g_depthMap = nullptr;
      } else {
        g_depthView = v;
      }
    }
  }
  if (!g_gazeMap) {
    const std::wstring gazeName = GazeName();
    HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, gazeName.c_str());
    bool owned = false;
    if (!h && g_testGaze.load()) {
      h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, gazeName.c_str());
      owned = h != nullptr;
    }
    if (h) {
      void* v = MapViewOfFile(h, owned ? FILE_MAP_ALL_ACCESS : FILE_MAP_READ, 0, 0, sizeof(GazeOut));
      if (v) {
        g_gazeMap = h;
        g_gazeOwned = owned;
        g_gazeView = v;
        Log("fixation depth: %ls %s", gazeName.c_str(),
            owned ? "created by the test gaze writer (no pupil shift layer)" : "opened (pupil shift layer)");
      } else {
        CloseHandle(h);
      }
    }
  }
}

// The last records say "not valid" (the views stay mapped).
void InvalidateRecords() {
  if (void* v = g_gridView.load()) SeqWrite(v, DepthGrid{});
  if (void* v = g_depthView.load()) SeqWrite(v, DepthIn{});
}
void CloseMappings() {
  if (void* v = g_gridView.exchange(nullptr)) {
    DepthGrid g{};  // a last record: not valid
    SeqWrite(v, g);
    UnmapViewOfFile(v);
  }
  if (g_gridMap) CloseHandle(g_gridMap);
  g_gridMap = nullptr;
  if (void* v = g_depthView.exchange(nullptr)) {
    DepthIn d{};  // a last record: not valid
    SeqWrite(v, d);
    UnmapViewOfFile(v);
  }
  if (g_depthMap) CloseHandle(g_depthMap);
  g_depthMap = nullptr;
  if (void* v = g_gazeView.exchange(nullptr)) UnmapViewOfFile(v);
  if (g_gazeMap) CloseHandle(g_gazeMap);
  g_gazeMap = nullptr;
  if (void* v = g_eyeBoostView.exchange(nullptr)) UnmapViewOfFile(v);
  if (g_eyeBoostMap) CloseHandle(g_eyeBoostMap);
  g_eyeBoostMap = nullptr;
  g_lastEyeBoostOpen = 0;
  g_gazeOwned = false;
  g_testWriterSeq = 0;
  g_testWriterYielded = false;
}

bool g_ckWith = false;  // installed with the cockpit ipd option wanted
bool g_maskWith = false;  // R65: installed with the cockpit mask export wanted
bool g_depthWith = false;  // R69: installed with the cockpit depth companion wanted
bool g_motionWith = false;  // R70: installed with the motion-vector companion wanted
bool g_symWith = false;  // R95: installed with the symbology companion wanted
bool FinishUninstall(bool keepExports);  // below
bool Install() {
  if (g_installed.load()) return true;
  if (!FinishUninstall(true)) return false;  // a call of DCS's is still inside since the last uninstall: tried again
  if (!CompileShaders()) {
    static bool logged = false;
    if (!logged) {
      Log("fixation depth: compute shader not compiled (%s); not retried this session", g_compileError.c_str());
      static PartStatus status{"fixation depth"};  // C5: the latched failure as a part status
      status.Set("off (safety: compute shader not compiled)");
    }
    logged = true;
    return false;
  }
  ptiming::Install();
  if (!ptiming::g_orig) return false;
  g_fault = false;
  g_seqN = 0;          // R69: nothing recorded by a previous install is used (no references held on them)
  if (g_passMv) g_passMv->Release();  // R70
  g_passMv = nullptr;
  if (g_runMv) g_runMv->Release();
  g_runMv = nullptr;
  g_traceDsvN = 0;
  g_gbBegun = false;
  g_faultSite = 0;  // R69: the next fault of this install is reported
  g_faultLogged = false;
  g_workerStop = false;
  fdexport::g_stopping = false;
  fdexport::g_releaseReq = false;
  fdexport::SeedGeneration();
  fdexport::ResetFrameState();
  if (g_worker) {  // a stop always joins first; a leftover object here is finished
    if (g_worker->joinable()) g_worker->join();
    delete g_worker;
  }
  g_worker = new std::thread([] { qvexit::RunVoid(&WorkerLoop); });
  OpenMappings();
  // D3D objects created here when DCS's device is known (CreateComputeShader
  // can take milliseconds in the driver: not on the render thread); else the
  // render thread creates them at the first GBufferPass.
  {
    ID3D11Device* dev = shadowinst::g_device;
    if (dev)
      dev->AddRef();
    else if (sfilt::Ctx* c = sfilt::g_ctx.load())
      c->GetDevice(&dev);
    else
      dev = pdev::Device();  // [General] PerceptionOnly: neither of them is installed
    if (dev) {
      if (!EnsureDevice(dev)) ReleaseD3D();
      dev->Release();
    }
  }
  UnsyncViewCount();  // R46 / R48: the render thread may be mid-frame (before the boundary callback goes in)
  cpass::g_tp.open = false;
  ptiming::g_depthBoundary = &OnBoundary;
  g_fault.SetStop(false);
  sfilt::g_afterEcl = &AfterEclEntry;
  // Called from split_filter.h's ExecuteCommandList hook: its context table guard keeps that hook in with
  // [D3D] SplitFilter off (an engine part: the worker's engine tick installs it, never in PerceptionOnly).
  sfilt::GuardWant(sfilt::kGuardFixDepth);
  g_maskWith = cmask::Wanted();
  g_depthWith = cmask::DepthWanted();
  g_motionWith = cmask::MotionWanted();
  g_symWith = cmask::SymWanted();  // R95
  cmask::Install();  // R65: block mapped, xrEndFrame hooked (before the callback goes in: nothing to commit yet)
  g_installed = true;
  g_ckWith = ckipd::Wanted();
  if (g_ckWith) ckipd::Start();
  Log("fixation depth: on (%ls%ls%ls, reads %ls)%s", g_coneOn.load() ? DepthName().c_str() : L"",
      g_coneOn.load() && g_gridOn.load() ? L" and " : L"", g_gridOn.load() ? GridName().c_str() : L"",
      GazeName().c_str(),
      fdexport::g_on.load() ? "; far depth export on (focus views to Quad Views' DcsVr_QuadViewsDepth)" : "");
  return true;
}

// Far depth export at uninstall: the render thread releases the layer's
// references and our copies at its next pass boundary (bounded wait). When it
// does not come (DCS not rendering), ReleaseD3D does it on this thread.
void FarReleaseOnRenderThread() {
  fdexport::g_stopping = true;  // no new copy or push from now on
  if (!fdexport::g_on.load()) return;
  fdexport::g_releaseDone = false;
  fdexport::g_releaseReq = true;
  const ULONGLONG deadline = GetTickCount64() + 300;
  while (!fdexport::g_releaseDone.load() && GetTickCount64() < deadline) Sleep(1);
  fdexport::g_releaseReq = false;
  if (!fdexport::g_releaseDone.load())
    Log("far depth: the render thread did not reach a pass boundary within 300 ms; Quad Views' references are "
        "released from the uninstall");
}

// Callback out and drained, worker joined, D3D objects released, mappings
// closed. Safe to call when not installed. R85: keepExports (an export key
// switched, Tick) keeps the cockpit exports' shared set held (cockpit_mask.h
// top, 11.); false (Shutdown: the payload stop or reload) releases it.
// The last uninstall left a call of DCS's inside a hook or the boundary callback: everything it uses stays as it is
// (the colour pass's objects too) and the hooks keep forwarding only, until FinishUninstall finds it gone (the next
// Install or Uninstall, once a second from Tick; at a payload stop never: a leak, never a use after free).
std::atomic<bool> g_keptInside{false};
// The uninstall's last step: everything the hooks and the boundary callback use. Only with none of them inside, our
// entries out of the table and the stop bit set; the stop bit goes last (g_s.ctx is null then: a call later still
// only forwards too).
void ReleaseAfterUninstall(bool keepExports) {
  // Slots never mapped: nothing outstanding on our side (queries and copies
  // complete on their own). Unmap is never pending: we unmap at once.
  {
    std::lock_guard<std::mutex> lock(g_jobMutex);
    g_jobs.clear();
  }
  g_trOpen = false;
  g_hdrArmOwn = false;
  g_cpView = g_cpLearnView = -1;  // R42
  g_cpTpAdded = false;  // R47 (the entries went with the arm)
  g_cpSynced = false;  // R46
  cpass::g_tp.open = false;
  g_cpArmOwn = g_cpLearnArmOwn = false;
  g_cpDrawView = -1;  // R58: a draw between its ToneDrawPre and DrawPost restores by it
  g_cpAct = 0;
  g_stTmView = -1;  // R94
  g_stArmOwn = false;
  g_mkArmOwn = false;   // [DLSS] EdgeRepairLightMask
  g_szView = -1, g_szArmOwn = false, g_szPass = nullptr, g_tpAddedGs = 0;  // [Color] StarSize
  starsz::DropHeld();
  g_etrArmOwn = false;  // the effects trace
  MaskKeepDrop();
  auto drop = [](auto*& p) {
    if (p) p->Release();
    p = nullptr;
  };
  drop(g_cmp.rtv);  // DCS's RTV, AddRef'd by DrawPre and released by DrawPost's CmpFinish
  g_cmp = Cmp{};
  g_cmpPassView = -1;
  drop(g_tinyCb);
  g_tinyDev = nullptr;
  g_usNormal = g_us1Normal = nullptr;
  HdrRelease();
  g_overlayArm = false;
  drop(g_passDsv);
  cmask::Uninstall(keepExports);  // R65: the block inactive; R85: the shared set held or released
  fdexport::DropFrameModule();  // R91: a frame's Quad Views module reference whose frame end did not come
  drop(g_passMv);  // R70: the MV targets of DCS held for the motion export
  drop(g_runMv);
  g_maskWith = false;
  g_depthWith = false;
  g_motionWith = false;
  g_symWith = false;  // R95
  g_mkPass = false;  // [DLSS] EdgeRepairLightMask: the masks, their views and the pixel shader (registry cleared first)
  g_mkReplay = false;
  g_mkDepthNext = false;
  g_mkView = -1;
  g_mkCockpit = g_mkDecal = false;
  for (auto& fr : g_mkFrame) fr = ~0ull;
  MaskTargetDrop(), MaskCarryDrop(), g_mkPsCheck.Drop(), CensusDrop();  // the replays' held colour target
  EffectsTraceCloseClass();  // the effects trace: its open class's target reference
  g_etrPass = false;
  MaskRelease();
  symtr::Reset();  // R94: its copies and the targets it holds (before the device reference goes)
  ReleaseD3D();
  CloseMappings();
  g_fault.SetStop(false);
  Log("fixation depth: off");
}
// The latched fault, once per install.
void LogFaultOnce() {
  if (!g_fault.load() || g_faultLogged) return;
  // R69: where (the site by number and name; the address as module + offset).
  const uintptr_t at = g_faultAddr.load();
  HMODULE mod = nullptr;
  wchar_t name[MAX_PATH] = L"?";
  if (at && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(at), &mod) && mod) {
    wchar_t full[MAX_PATH] = {};
    if (GetModuleFileNameW(mod, full, MAX_PATH)) {
      const wchar_t* sl = wcsrchr(full, L'\\');
      wcsncpy_s(name, sl ? sl + 1 : full, _TRUNCATE);
    }
  }
  Log("fixation depth: fault latched (SEH at site %d, %s; code 0x%08x, address %ls+0x%llx); "
      "publishing stopped until the payload reloads",
      g_faultSite.load(), FaultSiteName(g_faultSite.load()), g_faultCode.load(), name,
      static_cast<unsigned long long>(mod ? at - reinterpret_cast<uintptr_t>(mod) : at));
  g_faultLogged = true;
}
// What an uninstall kept for a call still inside goes once that call has left. True: nothing is kept.
bool FinishUninstall(bool keepExports) {
  if (!g_keptInside.load()) return true;
  if (g_busy.Count() || cmask::XrInside() || !ckipd::NoneInside() || !StopRearmsAndWait(0)) return false;
  // Again: the first one kept what the call may have been using, and its open pass.
  if (!ckipd::Stop(true)) return false;
  // A callback that was inside may have armed since (it had read the stop bit before it was set).
  if (!EntriesOutAndWait(0) || g_busy.Count()) return false;
  SweepEntries();
  LogFaultOnce();  // one latched since the uninstall: the next install clears it
  Log("fixation depth: the call still running at the uninstall has ended: its objects released");
  ReleaseAfterUninstall(keepExports);
  g_keptInside = false;
  return true;
}
void Uninstall(bool keepExports = true) {
  if (!g_installed.load()) {
    FinishUninstall(keepExports);
    return;
  }
  cmask::UninstallHook();  // R65: xrEndFrame hook out and drained; no new capture or commit
  FarReleaseOnRenderThread();  // while the callback is still in
  if (ckipd::g_on.load()) {
    // A cockpit ipd pass still open is closed on the render thread (restore, arm), bounded like far depth's.
    g_ckCloseDone = false;
    g_ckCloseReq = true;
    const ULONGLONG deadline = GetTickCount64() + 300;
    while (!g_ckCloseDone.load() && GetTickCount64() < deadline) Sleep(1);
    g_ckCloseReq = false;
  }
  if (!g_installed.exchange(false)) return;
  sfilt::g_afterEcl = nullptr;
  sfilt::GuardDrop(sfilt::kGuardFixDepth);
  ckipd::g_on = false;  // the upload hooks forward DCS's bytes from now on
  ptiming::BoundaryFn me = &OnBoundary;
  ptiming::g_depthBoundary.compare_exchange_strong(me, nullptr);
  for (int i = 0; i < 200 && g_busy.Count(); ++i) Sleep(5);
  const bool cbDrained = !g_busy.Count();
  if (!cbDrained) Log("fixation depth: the boundary callback was still running at the uninstall (1 s)");
  Sleep(50);  // a callback that loaded the pointer but had not entered yet (one later still finds g_installed false)
  const bool ckOut = ckipd::Stop(cbDrained);  // gbpass observer out and drained, BoostOut unmapped, phase-2 objects released (C4: if drained)
  g_ckWith = false;
  {
    std::lock_guard<std::mutex> lock(g_jobMutex);
    g_workerStop = true;
  }
  g_jobCv.notify_all();
  if (g_worker) {
    if (g_worker->joinable()) g_worker->join();
    delete g_worker;
    g_worker = nullptr;
  }
  // The stop bit: a hook entered from here on only forwards, nothing arms or re-arms. A hook running now is waited for
  // (bounded); then our entries go (draw entries too), also when one is still inside.
  bool drained = StopRearmsAndWait(200);
  if (!drained) {
    Log("fixation depth: a context hook was still running at the uninstall (200 ms); waiting up to 2 s");
    drained = StopRearmsAndWait(1800);
  }
  if (!EntriesOutAndWait(drained ? 2000 : 0)) drained = false;
  // The boundary callback uses the same objects and is not counted in g_hookBusy. One that outlasted its wait may have
  // armed until it left, so it takes this way too when it has ended since. Nor are cockpit ipd's observer and overlay
  // replays, and the xrEndFrame commit of the cockpit exports (its hook is out since the first line above).
  const bool xrInside = cmask::XrInside();
  if (!drained || !cbDrained || !ckOut || xrInside) {
    // Nothing is cleared or released under the call that is still inside: a draw of DCS's in the middle of a mask
    // replay or a tone-map swap still puts DCS's targets and shaders back.
    g_keptInside = true;
    AcquireSRWLockExclusive(&::dmask::g_masksLock);
    for (auto& vm : ::dmask::g_viewMasks) vm = ::dmask::ViewMasks{};  // no DLSS evaluation takes them any more
    ReleaseSRWLockExclusive(&::dmask::g_masksLock);
    if (cbDrained) InvalidateRecords();
    Log("fixation depth: %s still running at the uninstall: its objects are kept until it has ended",
        !cbDrained ? "the boundary callback was"
        : !drained ? "a context hook was"
        : xrInside ? "the xrEndFrame commit was"
                   : "a cockpit ipd hook was");
    FinishUninstall(keepExports);
    return;
  }
  ReleaseAfterUninstall(keepExports);
}

void FarLogStats() {
  double avg = 0, mx = 0;
  {
    std::lock_guard<std::mutex> lock(fdexport::g_statMutex);
    avg = fdexport::g_cpuN ? fdexport::g_cpuUsSum / fdexport::g_cpuN : 0.0;
    mx = fdexport::g_cpuUsMax;
    fdexport::g_cpuUsSum = fdexport::g_cpuUsMax = 0;
    fdexport::g_cpuN = 0;
  }
  auto u = [](const std::atomic<uint64_t>& a) { return static_cast<unsigned long long>(a.load()); };
  Log("far depth: frames %llu (wanted %llu, mask 0x%x), copies %llu (after WaterSeaPass %llu, fallback %llu), pushes "
      "%llu accepted %llu, rejected null/size %llu device %llu format %llu MSAA %llu not wanted %llu thread %llu "
      "layout %llu; layer missing %llu, export missing %llu, API version %llu",
      u(fdexport::g_frames), u(fdexport::g_wantedFrames), fdexport::g_lastMask.load(), u(fdexport::g_copies), u(fdexport::g_afterWater), u(fdexport::g_fallback),
      u(fdexport::g_pushes), u(fdexport::g_accepted), u(fdexport::g_rejected[0]), u(fdexport::g_rejected[2]), u(fdexport::g_rejected[3]), u(fdexport::g_rejected[4]),
      u(fdexport::g_rejected[5]), u(fdexport::g_rejected[6]), u(fdexport::g_rejected[7]), u(fdexport::g_noLayer), u(fdexport::g_noExport), u(fdexport::g_badApi));
  Log("far depth: skipped: no CPU projection %llu, arm missed %llu, identity %llu, FOV mismatch %llu, MSAA %llu "
      "(notices pushed %llu), format %llu; cPerView uploads seen %llu; textures created %llu, released %llu (layer release calls %llu), "
      "generation %u, %d slot(s); state checks %llu, differences %llu; render thread %.1f us avg / %.1f max per view",
      u(fdexport::g_skipNoProj), u(fdexport::g_skipArm), u(fdexport::g_skipIdentity), u(fdexport::g_skipMismatch), u(fdexport::g_skipMsaa), u(fdexport::g_msaaNotices), u(fdexport::g_skipFormat),
      u(fdexport::g_uploadsSeen), u(fdexport::g_texCreates), u(fdexport::g_releases), u(fdexport::g_releaseCalls), fdexport::g_gen, fdexport::g_slots.load(), u(fdexport::g_stateChecks),
      u(fdexport::g_stateDiffs), avg, mx);
  // 0.7 fardepth: copies remade only where they no longer fit, never without a flight frame (far_depth.h RemakeRing).
  Log("far depth: remakes: depth %llu, HDR %llu (only the copies that no longer fit; %llu kept through them); "
      "view-frames deferred without a flight frame %llu, backstop %llu",
      u(fdexport::g_remakesDepth), u(fdexport::g_remakesPre), u(fdexport::g_texKept), u(fdexport::g_deferredViews),
      u(fdexport::g_holdTimeouts));
  Log("far depth: in-pass hooks: upload entries switched by d3d11 and re-armed %llu, still lost at a pass end %llu, "
      "OM entries lost %llu; pre-overlay %s: overlay arms %llu, copies %llu, pushed with %llu / without %llu, skipped "
      "MSAA %llu, format %llu, no viewport %llu; dropped at the frame end %llu; post-overlay %s: copies %llu, "
      "pushed without %llu, too wide %llu",
      u(fdexport::g_usRearms), u(fdexport::g_usLost), u(fdexport::g_omLost),
      fdexport::g_preOn.load() ? "on" : "off", u(fdexport::g_preArms), u(fdexport::g_preCopies),
      u(fdexport::g_prePushed), u(fdexport::g_preMissing), u(fdexport::g_preSkipMsaa), u(fdexport::g_preSkipFormat),
      u(fdexport::g_preNoViewport), u(fdexport::g_dropped), fdexport::g_postOn.load() ? "on" : "off",
      u(fdexport::g_postCopies), u(fdexport::g_postMissing), u(fdexport::g_postSkipWide));
  Log("far depth: coverage mode %s; HDR: pre %llu (after no DLSSPass %llu), post %llu, no source yet %llu, source "
      "changed (frame voided) %llu, no ToneMappingPass after the pre %llu, sources learnt %llu, not a float format "
      "%llu; fallback to overlay: view 2 %s, view 3 %s, switches to overlay %llu, back to hdr %llu, view-frames on "
      "overlay %llu; view-frames without a pair: no source %llu, no pre point %llu, no ToneMappingPass after it %llu, "
      "format %llu",
      fdexport::HdrMode() ? "hdr" : "overlay", u(fdexport::g_hdrPre), u(fdexport::g_hdrFallback),
      u(fdexport::g_hdrPost), u(fdexport::g_hdrNoSource), u(fdexport::g_hdrMismatch), u(fdexport::g_hdrNoPost),
      u(fdexport::g_hdrLearns), u(fdexport::g_hdrBadFormat), fdexport::g_hw[0].fb ? "yes" : "no",
      fdexport::g_hw[1].fb ? "yes" : "no", u(fdexport::g_hdrToOverlay), u(fdexport::g_hdrToHdr),
      u(fdexport::g_hdrOverlayFrames), u(fdexport::g_hdrNoPair[0]), u(fdexport::g_hdrNoPair[1]),
      u(fdexport::g_hdrNoPair[2]), u(fdexport::g_hdrNoPair[3]));
  // 5f: the R8 overlay mask's own counters (FarDepthOverlayMask), only once it ran or was wanted.
  if (fdexport::g_maskOn.load() || fdexport::g_maskRuns.load() || fdexport::g_maskNoCs.load() || fdexport::g_scratchFails.load())
    Log("far depth: overlay mask %s: runs %llu, failed %llu, without its shader %llu; scratch pairs made %llu (a second "
        "one %llu times), scratch not available %llu; post read in place %llu (%s), source still an output %llu, post "
        "scratch made %llu",
        fdexport::g_maskOn.load() ? "on" : "off", u(fdexport::g_maskRuns), u(fdexport::g_maskFails),
        u(fdexport::g_maskNoCs), u(fdexport::g_scratchCreates), u(fdexport::g_scratchSecond),
        u(fdexport::g_scratchFails), u(fdexport::g_maskInPlaceRuns), fdexport::g_maskInPlace.load() ? "on" : "off",
        u(fdexport::g_maskPostBound), u(fdexport::g_postScratchCreates));
  static const char* const kMode[3] = {"learning", "viewport", "after composite"};
  // In hdr coverage the copy point is not used (the colour comes from the DLSS output): "learning" read as a
  // learning that never ends (regress-07).
  auto modeName = [&](int v) { return fdexport::ViewHdr(v) ? "not used (hdr coverage)" : kMode[fdexport::g_preMode[v - 2]]; };
  Log("far depth: pre-overlay copy point: view 2 %s, view 3 %s (learning passes with a draw into the target %d/%d, "
      "full-screen first %d/%d); copies after the composite %llu (while learning %llu), before a non-full-screen "
      "first draw %llu, composite expected but no draw into the target %llu, gave up %llu; draw hooks armed %llu, "
      "re-armed %llu, lost %llu, not armed (other module's table hooks) %llu; upload hook not armed (same) %llu",
      modeName(2), modeName(3), fdexport::g_learnSeen[0],
      fdexport::g_learnSeen[1], fdexport::g_learnFull[0], fdexport::g_learnFull[1], u(fdexport::g_cmpCopies),
      u(fdexport::g_learnCopies), u(fdexport::g_cmpMiss), u(fdexport::g_cmpNoDraw), u(fdexport::g_cmpGaveUp),
      u(fdexport::g_drawArms), u(fdexport::g_drawRearms), u(fdexport::g_drawLost), u(fdexport::g_drawSkipForeign),
      u(fdexport::g_usSkipForeign));
}

void LogStats() {
  if (fdexport::g_on.load()) FarLogStats();
  cmask::LogStats();  // R65 (nothing when off)
  {  // the context-table toggle points: the table found toggled right after each
    char b[600] = "";
    for (int k = 0; k < kTpCount; ++k) {
      const size_t n = strlen(b);
      snprintf(b + n, sizeof(b) - n, "%s%s %llu", k ? ", " : "", kTpNames[k], static_cast<unsigned long long>(g_tpHits[k].load()));
    }
    Log("fixation depth: context table found toggled right after: %s; toggle points left out (slot not d3d11's "
        "own entry / held by another hook of ours) %llu",
        b, static_cast<unsigned long long>(g_tpSkipForeign.load()));
    b[0] = 0;
    for (int k = 0; k < 32; ++k)
      if (const uint64_t v = g_togglePrev[k].load()) {
        const size_t n = strlen(b);
        snprintf(b + n, sizeof(b) - n, " [%d] %llu", k, static_cast<unsigned long long>(v));
      }
    Log("fixation depth: ... and the hook passed before it (1 upload, 3 draw, 4 OM, 5 viewport, 10+ point):%s", b);
    // r2-nodlss5
    Log("fixation depth: table found in d3d11's first-call state at an arm and re-validated %llu; tone-map arms "
        "inside another feature's draw arm %llu",
        static_cast<unsigned long long>(g_tblRevalidated.load()), static_cast<unsigned long long>(g_cpInheritedN.load()));
  }
  if (!g_coneOn.load() && !g_gridOn.load()) return;
  // R91 (R90 phase 2): what g_statMutex guards is copied (and reset) under it, then logged without it: the render
  // thread (Poll's timing) and the worker take it every frame, and Log can stall on the file for ms.
  DepthIn d{};
  std::string note;
  int conv = -1;
  double gridGpuAvg = 0, gridGpuMax = 0, gridCpuAvg = 0, gpuAvg = 0, gpuMax = 0, cpuAvg = 0, cpuMax = 0, latAvg = 0;
  uint64_t gridGpuN = 0, gpuN = 0;
  RankInfo rank[16];
  {
    std::lock_guard<std::mutex> lock(g_statMutex);
    d = g_last;
    note = g_lastNote;
    conv = g_lastConv;
    gridGpuAvg = g_gridUsN ? g_gridUsSum / g_gridUsN : 0.0;
    gridGpuMax = g_gridUsMax;
    gridGpuN = g_gridUsN;
    gridCpuAvg = g_gridCpuN ? g_gridCpuUsSum / g_gridCpuN : 0.0;
    g_gridUsSum = g_gridUsMax = g_gridCpuUsSum = 0;
    g_gridUsN = g_gridCpuN = 0;
    gpuAvg = g_gpuN ? g_gpuUsSum / g_gpuN : 0.0;
    gpuMax = g_gpuUsMax;
    gpuN = g_gpuN;
    cpuAvg = g_cpuN ? g_cpuUsSum / g_cpuN : 0.0;
    cpuMax = g_cpuUsMax;
    latAvg = g_latN ? g_latSum / g_latN : 0.0;
    g_gpuUsSum = g_gpuUsMax = g_cpuUsSum = g_cpuUsMax = g_latSum = 0;
    g_gpuN = g_cpuN = g_latN = 0;
    for (int i = 0; i < 16; ++i) rank[i] = g_rank[i];
  }
  Log("fixation depth: frames %llu, runs %llu, dispatches %llu, published %llu (valid %llu); no gaze %llu, stale "
      "%llu, no target %llu, ring full %llu, map late %llu, no SRV %llu, bad cPerView %llu, bad projection %llu; "
      "view check ok %llu (of which %llu confirmed by DCS's located views against a GazeOut of another frame) / "
      "mismatch %llu / no match %llu (convention %d), retargets %llu, OM unbinds %llu",
      static_cast<unsigned long long>(g_frames.load()), static_cast<unsigned long long>(g_runs.load()),
      static_cast<unsigned long long>(g_dispatches.load()), static_cast<unsigned long long>(g_published.load()),
      static_cast<unsigned long long>(g_publishedValid.load()), static_cast<unsigned long long>(g_noGaze.load()),
      static_cast<unsigned long long>(g_staleGaze.load()), static_cast<unsigned long long>(g_noTarget.load()),
      static_cast<unsigned long long>(g_ringFull.load()), static_cast<unsigned long long>(g_mapLate.load()),
      static_cast<unsigned long long>(g_noSrv.load()), static_cast<unsigned long long>(g_badCb.load()),
      static_cast<unsigned long long>(g_badProj.load()), static_cast<unsigned long long>(g_matchOk.load()),
      static_cast<unsigned long long>(g_mismatchLocated.load()), static_cast<unsigned long long>(g_mismatch.load()), static_cast<unsigned long long>(g_noMatch.load()),
      conv, static_cast<unsigned long long>(g_retarget.load()),
      static_cast<unsigned long long>(g_omUnbinds.load()));
  if (g_gridOn.load())
    Log("fixation depth: grid dispatches %llu, published %llu (valid %llu), ring full %llu, map late %llu; cost GPU %.1f "
        "us avg / %.1f max (%llu timed), render thread %.1f us avg",
        static_cast<unsigned long long>(g_gridDispatches.load()), static_cast<unsigned long long>(g_gridPublished.load()),
        static_cast<unsigned long long>(g_gridValid.load()), static_cast<unsigned long long>(g_gridRingFull.load()),
        static_cast<unsigned long long>(g_gridLate.load()), gridGpuAvg, gridGpuMax,
        static_cast<unsigned long long>(gridGpuN), gridCpuAvg);
  Log("fixation depth: sampled after the water passes %llu, water in the cone %llu, periphery fallback %llu",
      static_cast<unsigned long long>(g_afterWater.load()), static_cast<unsigned long long>(g_waterFrames.load()),
      static_cast<unsigned long long>(g_periphFrames.load()));
  Log("fixation depth: G-buffer depth targets seen in the pass %llu, passes missed (table rewritten) %llu, not "
      "armed (GPU dedup / D3D meter hooks) %llu; state checks %llu, differences %llu",
      static_cast<unsigned long long>(g_passDsvSeen.load()), static_cast<unsigned long long>(g_armMissed.load()),
      static_cast<unsigned long long>(g_omSkipForeign.load()),
      static_cast<unsigned long long>(g_stateChecks.load()), static_cast<unsigned long long>(g_stateDiffs.load()));
  Log("fixation depth: cost GPU %.1f us avg / %.1f max (%llu timed), render thread %.1f us avg / %.1f max; latency "
      "%.2f frames; sampled runs had %d..%d G-buffer passes",
      gpuAvg, gpuMax, static_cast<unsigned long long>(gpuN), cpuAvg, cpuMax, latAvg, g_passesMin.load(),
      g_passesMax.load());
  Log("fixation depth: readback buffers reused %llu, made %llu (R91)", static_cast<unsigned long long>(g_poolReuses.load()),
      static_cast<unsigned long long>(g_poolNew.load()));
  g_passesMin = 0;
  g_passesMax = 0;
  Log("fixation depth: last flags %u view %u near %.2f far %.2f edge %.2f/%.2f median %.2f m nearest %.2f m far "
      "median %.1f m; %s",
      d.flags, d.view, d.nearShare, d.farShare, d.edgeNearShare, d.edgeFarShare, d.medianM, d.nearestM,
      d.farMedianM, note.c_str());
  if (g_verify.load())
    for (int i = 0; i < 16; ++i) {
      const RankInfo& r = rank[i];
      if (!r.dcsSamples) continue;
      Log("fixation depth verify: run rank %d %dx%d fov L %+.3f R %+.3f U %+.3f D %+.3f -> GazeOut view %d, camera "
          "x %.4f, median %.2f m near %.2f (%d samples)",
          i, r.w, r.h, r.fov[0], r.fov[1], r.fov[2], r.fov[3], r.best, r.camX, r.median, r.nearShare, r.dcsSamples);
    }
}

// Once per second from the config loop.
void Tick(bool coneOn, bool gridOn, int verify, const wchar_t* testGaze, bool dump, const std::wstring& dumpDir,
          bool farOn = false, int farSlots = 2, int farLogProj = 0, bool farPreOverlay = true,
          int farOverlayTrace = 0, bool farPostOverlay = true, int farCoverageMode = 1, bool farOverlayMask = false) {
  ckipd::DrainTick();  // a CockpitTrueIpd 1 -> 0 drain may end here
  const bool ckOn = ckipd::Wanted();  // [Perception] CockpitTrueIpd (ckipd::Configure, before this call)
  const bool maskOn = cmask::Wanted();  // R65: [Perception] CockpitMaskExport (cmask::Configure, before this call)
  const bool depthOn = cmask::DepthWanted();  // R69: [Perception] CockpitDepthExport (cmask::ConfigureDepth)
  const bool motionOn = cmask::MotionWanted();  // R70: [Perception] CockpitMotionExport (cmask::ConfigureMotion)
  const bool symOn = cmask::SymWanted();  // R95: [Perception] SymbologyExport (cmask::ConfigureSymbology)
  const bool tvOn = tvc::g_cfgOn.load();  // 0.7 three views: the periphery depth capture and the pass callback
  // The DLSS injection's masks ([DLSS] EdgeRepairLightMask) need the pass hooks too. Their configuration, not the run state: a fault that stops the
  // injection only stops the drawing (MaskBoundary checks g_masksOn), it does not reinstall fixation depth.
  // #61: never under a D3D wrapper ([D3D] ProxyGuard=1; d3d_proxy.h MasksRefused): the masks' draw hooks would go
  // into the wrapper's table. The DLSS parts that need no mask (edge repair, presets, auto exposure, the lights'
  // brightness fallback) stay on in dlss_views.h.
  const bool lmCfg = ::dmask::g_masksCfg.load(std::memory_order_relaxed);
  const bool lmRefused = lmCfg && d3dproxy::MasksRefused(GetTickCount64());
  g_masksRefused.store(lmRefused, std::memory_order_relaxed);
  if (starsz::Wanted()) starsz::g_refused.store(d3dproxy::MasksRefused(GetTickCount64()), std::memory_order_relaxed);
  if (lmRefused && !g_masksRefusedLogged) {
    g_masksRefusedLogged = true;
    const std::wstring name = d3dproxy::WrapperName();
    Log("fixation depth: masks skipped: D3D wrapper %ls ([D3D] ProxyGuard=1); the DLSS light, wing vapour and cockpit "
        "glass masks are not drawn, the other DLSS parts stay on",
        name.empty() ? L"(unnamed)" : name.c_str());
  }
  const bool lmOn = lmCfg && !lmRefused;
  const bool on = coneOn || gridOn || farOn || ckOn || maskOn || cpass::Wanted() || tvOn || lmOn ||
                  starsz::Wanted();  // R42: the colour modes use the pass hooks too; [Color] StarSize
  // A change of which outputs are on: reinstall (mappings and state follow).
  static bool tvWith = false;
  static bool lmWith = false;  // [DLSS] EdgeRepair's masks
  if (g_installed.load() &&
      (coneOn != g_coneOn.load() || gridOn != g_gridOn.load() || farOn != fdexport::g_on.load() || ckOn != g_ckWith ||
       maskOn != g_maskWith || depthOn != g_depthWith || motionOn != g_motionWith || symOn != g_symWith ||
       tvOn != tvWith || lmOn != lmWith))
    Uninstall();  // (lmOn going off: MaskRelease frees the masks)
  tvWith = tvOn;
  lmWith = lmOn;
  g_coneOn = coneOn;
  g_gridOn = gridOn;
  fdexport::g_on = farOn;
  fdexport::g_slots = std::clamp(farSlots, 1, fdexport::kMaxSlots);
  fdexport::g_preOn = farPreOverlay;
  fdexport::g_postOn = farPreOverlay && farPostOverlay;
  fdexport::g_maskOn = farOverlayMask;
  fdexport::g_covMode = farCoverageMode == fdexport::kCovHdr ? fdexport::kCovHdr : fdexport::kCovOverlay;
  // [Perception] FarDepthLogProj: a new value (re)starts the projection log.
  static int lastLogProj = 0;
  if (farLogProj != lastLogProj) {
    lastLogProj = farLogProj;
    fdexport::g_logProjLeft = farOn ? std::max(0, farLogProj) : 0;
  }
  // [Perception] FarDepthOverlayTrace: a new value (re)starts the overlay trace.
  static int lastOvTrace = 0;
  if (farOverlayTrace != lastOvTrace) {
    lastOvTrace = farOverlayTrace;
    fdexport::g_ovTraceLeft = farOn ? std::clamp(farOverlayTrace, 0, 600) : 0;
  }
  {
    std::vector<std::string> tl;
    {
      std::lock_guard<std::mutex> lock(fdexport::g_statMutex);
      tl.swap(fdexport::g_ovTrace);
    }
    for (const std::string& l : tl) Log("far depth overlay trace: %s", l.c_str());
  }
  WriteToneProbeFiles();  // R91: [Color] ToneProbe's HDR files, off the render thread
  symtr::WriteFiles();    // R94: [Perception] SymbologyTrace's frame texts and target copies
  {
    std::vector<fdexport::ProjLog> pl;
    {
      std::lock_guard<std::mutex> lock(fdexport::g_statMutex);
      pl.swap(fdexport::g_projLog);
    }
    for (const fdexport::ProjLog& e : pl)
      Log("far depth proj: frame %llu view %u P20 %+.7f P21 %+.7f P23 %+.3f P00 %.6f P11 %.6f; viewport "
          "origin %.4f,%.4f width %.1f (P20/P23 in px %+.4f)",
          static_cast<unsigned long long>(e.frame), e.view, e.p20, e.p21, e.p23, e.p00, e.p11, e.vx, e.vy, e.vw,
          e.p23 != 0 ? 0.5 * e.vw * e.p20 / e.p23 : 0.0);
  }
  float tx = 0, ty = 0;
  const bool test = testGaze && testGaze[0] && swscanf_s(testGaze, L"%f , %f", &tx, &ty) == 2;
  g_testGx = tx;
  g_testGy = ty;
  g_testGaze = test;
  g_verify = verify;
  cmask::CloseBuried(false);  // R76: the mask export's old NT handles, closed after their grace (also while it is off)
  // R85: a held set whose device was removed is released. R86: also while installed for other features with the mask
  // export off (the cockpit mask not installed: its render-thread paths do not run).
  if ((!g_installed.load() || !g_maskWith) && !g_keptInside.load()) cmask::CheckHeld();
  if (!on) {
    Uninstall();
    return;
  }
  if (!g_installed.load()) {
    Install();
    return;
  }
  if (ckOn) ckipd::TickCfg();
  else if (symOn && maskOn) ckipd::TickSymbologyOnly();  // 0.7: Sharp HUD without the dual camera (its render point)
  if (maskOn) cmask::Tick();
  static bool cameBackSaid = false;
  if (g_cameBack.load(std::memory_order_relaxed) && !cameBackSaid) {
    cameBackSaid = true;
    Log("fixation depth: another program hooked DCS's context over our entries and hands DCS's calls back to them; they go to d3d11 from there (%llu so far)",
        static_cast<unsigned long long>(g_cameBack.load()));
  }
  if (g_cycleLatched.load() && !g_cycleLogged) {
    g_cycleLogged = true;
    Log("fixation depth: a hook cycle on DCS's context was broken (%llu calls not forwarded): another module re-arms "
        "over our entries; upload and draw hooks off until the payload reloads",
        static_cast<unsigned long long>(g_cycleBreaks.load()));
  }
  if (g_fault.load()) {
    LogFaultOnce();
    return;
  }
  const ULONGLONG now = GetTickCount64();
  if (!g_gazeView.load() && now - g_lastOpen >= 1000) {
    g_lastOpen = now;
    OpenMappings();
  }
  // The cyclopean correction's eye distance (g_eyeBoostView): Depth boost's BoostOut, read-only, retried once a second.
  if (g_coneOn.load() && !g_eyeBoostView.load() && (!g_lastEyeBoostOpen || now - g_lastEyeBoostOpen >= 1000)) {
    g_lastEyeBoostOpen = now;
    if (HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, ckipd::BoostName().c_str())) {
      if (void* v = MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(ckipd::psh::BoostOut))) {
        g_eyeBoostMap = h;
        g_eyeBoostView = v;
      } else {
        CloseHandle(h);
      }
    }
  }
  if (g_cyclopeanNoEye.load(std::memory_order_relaxed) && !g_cyclopeanNoEyeLogged) {
    g_cyclopeanNoEyeLogged = true;
    Log("fixation depth: one combined gaze but no eye distance (neither Depth boost nor the dual camera is on): each "
        "view samples along its own ray");
  }
  if (dump && !dumpDir.empty() && g_dumpDir.empty()) {
    g_dumpDir = dumpDir;
    g_dumpWanted = true;
  }
  if (!dump) g_dumpDir.clear();
  static bool traced = false;
  if (verify >= 2 && !traced && g_s.ctx) {
    traced = true;
    g_trace.clear();
    g_traceDone = false;
    g_traceLeft = 600;
  }
  if (g_traceDone.exchange(false)) {
    Log("fixation depth trace (depth, begin/end, pass):");
    for (const std::string& l : g_trace) Log("  %s", l.c_str());
  }
  if (now - g_lastLog >= 30000) {
    if (g_lastLog) LogStats();
    g_lastLog = now;
  }
}

void Shutdown() {
  Uninstall(false);  // R85: the stop releases the cockpit exports' shared set (R76's records: a new generation, flags 0)
  // R85: a set held while the exports were off. Not under a commit still inside: it may be making the next set's handles.
  if (!g_keptInside.load()) cmask::ReleaseHeld("payload stop");
  cmask::CloseBuried(true);  // R76: the unload: no later Tick
  cmask::StopBuilder(g_keptInside.load());  // R91: the export's builder thread ends (a set it made and nobody took is released)
}

}  // namespace fixdepth
