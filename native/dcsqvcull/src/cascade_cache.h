// Far shadow cascade cache, PROTOTYPE ([Shadows] CascadeCache, default 0 =
// off; R33). The coarse cascades (CascadeShadowPass2: about 70-370 m,
// CascadeShadowPass3: about 370-1500 m) keep their static casters (terrain,
// forest, buildings: the GPU-driven edterrainGraphics41 items) in a cached
// depth slice that is re-rendered only every few frames or when the light,
// the window or the scene changes; the dynamic casters (every NGModel caster:
// aircraft, vehicles, ships, parked objects) are drawn on top every frame.
// With the key at 0 nothing is installed.
//
// Mechanism [V GraphicsCore.dll 2.9.30, static; M census 2026-10-11 03:13; R33 §2]:
// - enlight::Shadows::parseShadowMap (GC 0x6c3a0) fits each cascade's
//   light-space box (impl+0x70+0x38*i: lo[3], hi[3]; the texel quantum at
//   +0x30/+0x34), snaps it, builds the ortho projection P_i and writes
//   ShadowMatrix[i] = V*P_i*B (impl+0x244+64*i, row-major; transposed and
//   inverted in place after the loop), then calls
//   ShadowMapModule::parseShadowMap(i - first, V, P_i) through the
//   SceneRender vtable (GC 0xd98d0 slot 1 = 0xa8180). That call builds the
//   cascade's culling volume and the SceneRenderContext the pass copies
//   (0x588 bytes at pass+0x60+0x10; the proj is stored verbatim, GC 0x93a05).
//   The per-view ShadowParams copies (lighting, SSLR, water, transparents)
//   are taken after the loop (GC 0xa4c60).
// - So one hook on that vtable slot sees V and DCS's fresh P_i, can hand
//   DCS another P' (DCS then culls, binds b7 and renders with P') and can
//   write ShadowMatrix[i] = V*P'*B before DCS transposes it: the pass and
//   every receiver use the same P'. [This hook: ParseHook.]
// - The pass execute (shadow_pass.h, GC 0xa5500) clears the slice, binds the
//   context and calls item->vt[1](item, data+0x10) for each caster of the
//   vector. Our innermost stand-in (shadowpass::g_inner) swaps the vector for
//   the call: refresh frames [static..., snap, dynamic...] (snap copies the
//   static-only slice into our cache texture), reuse frames [restore,
//   dynamic...] (restore copies the cache back into the slice). Depth-only
//   GREATER with writes and no blending: the order inside a cascade does not
//   change the result (R17 §4), so a refresh frame is texel-identical to
//   DCS's pass with the same P', and a reuse frame differs only where a
//   static caster changed since the capture (tree wind, LOD switches).
//
// Window: on a refresh, P' covers DCS's fresh box expanded by MarginPct of
// its extent on each side (xy) and ZMarginPct in z, so the held window keeps
// covering the cascade's slice for a few frames of motion. A reuse needs:
// the cache captured with this exact P' (generation), the same light view V
// (DCS updates the sun direction only past 0.028 deg, GC 0x686fa), the same
// map size, DCS's fresh unsnapped box of this frame inside the held window
// (xyz), no camera-anchor jump (origin shift, teleport, view change), no
// mission event, no render gap, the held texel no coarser than DCS's fresh
// one by more than the margin plus ScaleTolPct, and age < MaxAge frames
// (the later cascade defers its age refresh by one frame when another one
// refreshed this frame, so the refresh cost is spread).
//
// Near form ([Shadows] CascadeCacheNear=1, default 0): with a free head DCS computes the light view a hair differently
// every frame (round 20261206-0909: 3,393 of 3,434 refusals at most 2e-7 per rotation element, 12 real sun steps of
// 3e-4), so the bitwise test above refuses nearly every reuse. The near form asks instead how far a point of the held
// window moves on the map between the light view of the CAPTURE (never the last frame's, so drift adds up) and this
// frame's (SunShift, exact at the window's corners). It reuses up to 1/256 texel and one D16 step: the grid the
// rasterizer snaps vertices to and the comparison sampler its positions, so no finer shift can be told apart. On a
// reuse DCS gets the capture's light view as well as its projection: held and fresh casters and the receivers' matrix
// all use one and the same sun.
// NOT EXACT, in either form, and not because of the sun: the terrain item holds casters that MOVE. DCS's cascade
// vertex shaders animate trees (wind), parts of buildings (varyhouselod5.1: material bit 64 turns, bit 128 swings,
// by TerrainContext_time) and blendanimation.fx objects. On a reuse their shadows are up to MaxAge - 1 frames old
// (3 by default; 4 with the frame of grace). The flags are per vertex material, so no draw can be sorted out by its
// shader. An open defect: this form is for measuring and looking, not for a release.
//
// Safety: unknown item classes are drawn every frame (dynamic); a pass whose
// stored proj is not one of our recent plans, a missing cache or a failed
// copy draws every caster (DCS's list) with that pass's own P', which is the
// P' its ShadowMatrix holds. A fault while reading DCS memory latches the
// feature off. Included once from main.cpp after shadow_pass.h,
// gpu_pass_timing.h and periph_lod.h.
#pragma once

namespace cascache {

// ---------------------------------------------------------------------------
// DCS layout [V GraphicsCore.dll 2.9.30]
// ---------------------------------------------------------------------------
// Found and verified by content (update-robust S3; resolve/manifest_gen.h GC_*, lever kLeverCascadeCache; the RVAs
// in this file are the analysed builds' and oracles only):
//   - ShadowMapModule's SceneRender vtable by RTTI (0xd98d0), its slot 1 = ShadowMapModule::parseShadowMap (0xa8180
//     on 2.9.30 / 2.9.31, 0xa8170 on 2.9.32 / 2.9.33), the whole function by its .pdata extent and masked hash;
//   - ShadowMapModule's constructor (0xa4870 on 2.9.33) by its masked hash, unique: it stores that same vtable, the
//     cascade count (also read by parseShadowMap) and the Shadows pointer, so both offsets are learnt from the code;
//   - enlight::Shadows::parseShadowMap (0x6c3a0) by its masked hash, unique: it calls SceneRender slot 1 per cascade
//     ([rax+8]) and holds every impl offset the hook reads and the ShadowMatrix it writes (first cascade, texel
//     size, box base and stride, view, ShadowMatrix); all learnt from its instructions, every use agreeing.
// The constants below are those values on the analysed builds: the defaults of Layout (tests build fakes with them).
// The anchor (+0x20c) is read only to notice a camera jump (a forced refresh); it is not in these functions.
constexpr int kParseSlot = 1;
constexpr uint32_t kModCount = 0x1a74;   // cascade count (data index = count - 1 - idx, GC 0xa8748)
constexpr uint32_t kModShadows = 0x1ab0; // enlight::Shadows; its impl pointer at +0
constexpr uint32_t kImplSize = 0x30, kImplBox = 0x70, kBoxStride = 0x38, kImplView = 0x150, kImplAnchor = 0x20c,
                   kImplFirst = 0x1d4, kImplSM = 0x244;
constexpr uint32_t kPassData = 0x60, kDataCtx = 0x10, kCtxBytes = 0x588;
constexpr uint32_t kSmrVtblRva = 0x59828;  // NGModel ShadowMapRenderable (R17 2)

// What the hook reads and writes in DCS's objects: the analysed values, replaced at Install by the values learnt from
// this GraphicsCore's code (LayoutFrom).
struct Layout {
  uint32_t count = kModCount, shadows = kModShadows, implFirst = kImplFirst, implSize = kImplSize, implBox = kImplBox,
           boxStride = kBoxStride, implSM = kImplSM;
};
Layout g_layout;

constexpr int kMax = 8;  // pass data indices handled

// ---------------------------------------------------------------------------
// Pure math (unit-tested)
// ---------------------------------------------------------------------------
struct Box {
  double lo[3], hi[3];
};

// DCS's cascade projection [V GC 0x6c5b1-0x6c69c]: row-major, row vectors,
// x' = sx x + tx, y' = sy y + ty (sy < 0), z' = sz z + tz (sz < 0: hi.z -> 0,
// lo.z -> 1). False when P is not of that form.
bool BoxFromOrtho(const float* P, Box* b) {
  for (int i : {1, 2, 3, 4, 6, 7, 8, 9, 11})
    if (P[i] != 0.0f) return false;
  if (P[15] != 1.0f || P[0] == 0.0f || P[5] == 0.0f || P[10] == 0.0f) return false;
  const double s[3] = {P[0], P[5], P[10]}, t[3] = {P[12], P[13], P[14]};
  const double ndc0[3] = {-1, -1, 0}, ndc1[3] = {1, 1, 1};
  for (int a = 0; a < 3; ++a) {
    const double u = (ndc0[a] - t[a]) / s[a], v = (ndc1[a] - t[a]) / s[a];
    b->lo[a] = (std::min)(u, v);
    b->hi[a] = (std::max)(u, v);
    if (!(b->hi[a] > b->lo[a]) || !std::isfinite(b->lo[a]) || !std::isfinite(b->hi[a])) return false;
  }
  return true;
}

// The same formulas as DCS, in float.
void OrthoFromBox(const Box& b, float* P) {
  const float lx = static_cast<float>(b.lo[0]), hx = static_cast<float>(b.hi[0]);
  const float ly = static_cast<float>(b.lo[1]), hy = static_cast<float>(b.hi[1]);
  const float lz = static_cast<float>(b.lo[2]), hz = static_cast<float>(b.hi[2]);
  const float sx = 2.0f / (hx - lx), sy = -2.0f / (hy - ly), sz = 1.0f / (lz - hz);
  for (int i = 0; i < 16; ++i) P[i] = 0.0f;
  P[0] = sx;
  P[5] = sy;
  P[10] = sz;
  P[12] = (lx + hx) * -0.5f * sx;
  P[13] = (hy + ly) * -0.5f * sy;
  P[14] = -hz * sz;
  P[15] = 1.0f;
}

Box Expand(const Box& b, double mxy, double mz) {
  Box r = b;
  for (int a = 0; a < 3; ++a) {
    const double m = (a < 2 ? mxy : mz) * (b.hi[a] - b.lo[a]);
    r.lo[a] -= m;
    r.hi[a] += m;
  }
  return r;
}

bool Inside(const Box& outer, const Box& inner) {
  for (int a = 0; a < 3; ++a)
    if (inner.lo[a] < outer.lo[a] || inner.hi[a] > outer.hi[a]) return false;
  return true;
}

double Extent(const Box& b, int a) { return b.hi[a] - b.lo[a]; }

// ShadowMatrix = V * P * B (row vectors; B maps NDC to texture space:
// u = 0.5 x + 0.5, v = -0.5 y + 0.5) [M census: equals the per-view
// ShadowMatrix to float precision].
void ShadowMatrixOf(const float* V, const float* P, float* out) {
  double vp[16];
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      double s = 0;
      for (int k = 0; k < 4; ++k) s += static_cast<double>(V[r * 4 + k]) * P[k * 4 + c];
      vp[r * 4 + c] = s;
    }
  for (int r = 0; r < 4; ++r) {
    const double x = vp[r * 4 + 0], y = vp[r * 4 + 1], z = vp[r * 4 + 2], w = vp[r * 4 + 3];
    out[r * 4 + 0] = static_cast<float>(0.5 * x + 0.5 * w);
    out[r * 4 + 1] = static_cast<float>(-0.5 * y + 0.5 * w);
    out[r * 4 + 2] = static_cast<float>(z);
    out[r * 4 + 3] = static_cast<float>(w);
  }
}

// ---------------------------------------------------------------------------
// Decision (unit-tested)
// ---------------------------------------------------------------------------
enum Mode : uint8_t { kNone = 0, kRefresh = 1, kReuse = 2 };
enum Reason : uint8_t {
  kRReuse = 0,   // reused (not a refresh reason)
  kRNoCache,     // nothing captured yet, or the capture was dropped
  kRForced,      // mission event, anchor jump, render gap, first frame
  kRLight,       // the light view V changed (DCS's sun hysteresis stepped)
  kRSize,        // the map size changed
  kRNoTight,     // DCS's unsnapped box of this frame was not seen
  kROutside,     // DCS's box of this frame leaves the held window
  kRScale,       // the held texel is too coarse for DCS's box of this frame
  kRAge,         // MaxAge reached
  kReasons
};
const char* const kReasonName[kReasons] = {"reuse", "no cache", "forced", "light moved", "map size",
                                           "no box",  "outside",  "scale",  "age"};

struct Params {
  double margin = 0.03;    // window margin per side, fraction of DCS's extent (xy)
  double zMargin = 0.05;   // the same in z
  double scaleTol = 0.15;  // held texel may be (1 + 2 margin)(1 + scaleTol) times DCS's fresh one
  uint32_t maxAge = 4;     // frames a capture may serve, the capture frame included
  bool nearSun = false;    // [Shadows] CascadeCacheNear: the light view may differ by less than the map can show
};

// What a capture holds (render thread writes after a snap; the parse reads).
struct Tag {
  bool valid = false;
  uint32_t gen = 0;
  uint32_t frame = 0;  // parse frame of the refresh that produced it
  int size = 0;
  float V[16] = {};
  float P[16] = {};
  Box win{};
  float anchor[3] = {};  // the camera anchor at that parse (the light-view diagnostic only; Decide never reads it)
};

struct In {
  const float* V;    // this frame's light view
  Box fresh;         // DCS's snapped box of this frame (from its proj)
  bool tightValid;   // DCS's unsnapped box of this frame was read
  Box tight;
  int size;
  uint32_t frame;
  bool forced;
  bool otherRefreshed;  // an earlier cascade refreshed in this frame
};

// The near form's bounds (header): one step of the 8 bits below the texel that D3D11 rasterizers and samplers keep, and
// one step of DCS's D16 map.
constexpr double kSunTexels = 1.0 / 256.0, kSunDepthSteps = 1.0;
struct SunMove {
  double m[3] = {};                 // largest move of a point of the window along each light axis (m)
  double texels = 0, depthSteps = 0;
  bool Below() const { return texels <= kSunTexels && depthSteps <= kSunDepthSteps; }  // false for NaN
};
// How far the points of `win` (light space of Vc) move on the map when the light view becomes Vn. Row vectors,
// l = p R + t with R a rotation: the move p (Rn - Rc) + (tn - tc) is linear in l, so its largest value over the box is
// at a corner. R's own rounding (1e-7) only shifts p, not the difference.
SunMove SunShift(const float* Vc, const float* Vn, const Box& win, int size) {
  SunMove s;
  const double inf = std::numeric_limits<double>::infinity();
  for (int r = 0; r < 4; ++r)
    if (Vc[r * 4 + 3] != Vn[r * 4 + 3]) s.texels = inf;  // no light view of DCS's form
  if (size <= 0) s.texels = inf;
  if (s.texels != 0) return s;
  for (int k = 0; k < 8; ++k) {
    double l[3], p[3];
    for (int c = 0; c < 3; ++c) l[c] = ((k >> c) & 1 ? win.hi[c] : win.lo[c]) - Vc[12 + c];
    for (int r = 0; r < 3; ++r) p[r] = l[0] * Vc[r * 4] + l[1] * Vc[r * 4 + 1] + l[2] * Vc[r * 4 + 2];
    for (int c = 0; c < 3; ++c) {
      double d = double(Vn[12 + c]) - Vc[12 + c];
      for (int r = 0; r < 3; ++r) d += p[r] * (double(Vn[r * 4 + c]) - Vc[r * 4 + c]);
      d = std::fabs(d);
      if (!(d <= s.m[c])) s.m[c] = d;  // a NaN stays
    }
  }
  const double tx = s.m[0] * size / Extent(win, 0), ty = s.m[1] * size / Extent(win, 1);
  s.texels = tx >= ty ? tx : ty;
  if (std::isnan(tx) || std::isnan(ty)) s.texels = inf;
  s.depthSteps = s.m[2] * 65535.0 / Extent(win, 2);
  return s;
}

Mode Decide(const Tag& t, const In& in, const Params& p, Reason* why, SunMove* sun = nullptr) {
  auto refresh = [&](Reason r) {
    *why = r;
    return kRefresh;
  };
  if (in.forced) return refresh(kRForced);
  if (!t.valid) return refresh(kRNoCache);
  Box tight = in.tight;
  if (memcmp(t.V, in.V, sizeof(t.V)) != 0) {
    if (!p.nearSun) return refresh(kRLight);
    const SunMove s = SunShift(t.V, in.V, t.win, t.size);
    if (sun) *sun = s;
    if (!s.Below()) return refresh(kRLight);
    // DCS's box is in this frame's light space, the window in the capture's.
    for (int a = 0; a < 3; ++a) tight.lo[a] -= s.m[a], tight.hi[a] += s.m[a];
  }
  if (t.size != in.size) return refresh(kRSize);
  if (!in.tightValid) return refresh(kRNoTight);
  if (!Inside(t.win, tight)) return refresh(kROutside);
  const double k = (1.0 + 2.0 * p.margin) * (1.0 + p.scaleTol);
  for (int a = 0; a < 2; ++a)
    if (Extent(t.win, a) > Extent(in.fresh, a) * k) return refresh(kRScale);
  const uint32_t age = in.frame - t.frame;  // the capture frame is age 0
  if (age >= p.maxAge) {
    // One frame of grace when another cascade already refreshed in this frame.
    if (!(in.otherRefreshed && age == p.maxAge)) return refresh(kRAge);
  }
  *why = kRReuse;
  return kReuse;
}

// ---------------------------------------------------------------------------
// Light-view diagnostic (measure only; rt-audit 2026-12-05 B L1-A, [RtMeasure] LightDiag, default 0). When Decide
// refuses for "light moved", which parts of the light view V changed between the capture and this frame: the 3x3
// rotation (rows 0-2, columns 0-2), the translation (row 3, columns 0-2) or column 3; the largest change of each; and
// whether the translation's change is the camera anchor's change seen through the capture's rotation (row vectors:
// p' = p R + t, so a light view whose origin follows the camera moves t by dA R, either sign). An exact repair
// (compare the rotation only, carry the window by the translation's change) is possible only when the rotation never
// changes. Pure (unit-tested); the counters below are the parse thread's.
// ---------------------------------------------------------------------------
// Distance in units in the last place between two floats (0 = bitwise equal; +0 and -0 are 0 apart).
inline uint32_t UlpDist(float a, float b) {
  int32_t ia, ib;
  memcpy(&ia, &a, 4);
  memcpy(&ib, &b, 4);
  const int64_t oa = ia < 0 ? int64_t(INT32_MIN) - ia : ia, ob = ib < 0 ? int64_t(INT32_MIN) - ib : ib;
  const int64_t d = oa > ob ? oa - ob : ob - oa;
  return d > int64_t(UINT32_MAX) ? UINT32_MAX : static_cast<uint32_t>(d);
}
struct LightDelta {
  bool rot = false, trans = false, col3 = false;
  double maxRot = 0, maxTrans = 0;  // largest |change| of a rotation element, of a translation element (m)
  uint32_t maxRotUlp = 0, maxTransUlp = 0;  // the same in units in the last place
  double dt[3] = {}, pred[3] = {};  // translation change, anchor change through the capture's rotation
  double transLen = 0, anchorLen = 0;
  double residPlus = 0, residMinus = 0;  // |dt - pred|, |dt + pred|
};
inline LightDelta CompareLight(const float* Vold, const float* Vnew, const float* aOld, const float* aNew) {
  LightDelta d;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      const int i = r * 4 + c;
      if (memcmp(&Vold[i], &Vnew[i], 4) == 0) continue;
      const double v = std::fabs(double(Vnew[i]) - double(Vold[i]));
      const uint32_t u = UlpDist(Vold[i], Vnew[i]);
      if (c == 3) d.col3 = true;
      else if (r < 3) d.rot = true, d.maxRot = (std::max)(d.maxRot, v), d.maxRotUlp = (std::max)(d.maxRotUlp, u);
      else d.trans = true, d.maxTrans = (std::max)(d.maxTrans, v), d.maxTransUlp = (std::max)(d.maxTransUlp, u);
    }
  double da[3], pp = 0, pm = 0;
  for (int a = 0; a < 3; ++a) da[a] = double(aNew[a]) - double(aOld[a]);
  for (int c = 0; c < 3; ++c) {
    d.dt[c] = double(Vnew[12 + c]) - double(Vold[12 + c]);
    d.pred[c] = da[0] * Vold[0 * 4 + c] + da[1] * Vold[1 * 4 + c] + da[2] * Vold[2 * 4 + c];
    d.transLen += d.dt[c] * d.dt[c];
    pp += (d.dt[c] - d.pred[c]) * (d.dt[c] - d.pred[c]);
    pm += (d.dt[c] + d.pred[c]) * (d.dt[c] + d.pred[c]);
  }
  d.transLen = std::sqrt(d.transLen);
  d.anchorLen = std::sqrt(da[0] * da[0] + da[1] * da[1] + da[2] * da[2]);
  d.residPlus = std::sqrt(pp);
  d.residMinus = std::sqrt(pm);
  return d;
}
// The translation change "tracks the camera" when one sign's residual is within 1 % of the change plus 1 mm.
inline int TracksCamera(const LightDelta& d) {
  const double tol = 0.01 * d.transLen + 1e-3;
  if (d.residPlus <= tol) return 1;
  if (d.residMinus <= tol) return -1;
  return 0;
}
// Histogram buckets (v2 2026-12-06, NOGO_AUDIT section 4a: the first round printed only the window's maximum, which
// could not tell a 1-ULP jitter in every frame from a sun step every few seconds). Per refusal: the largest change of
// the rotation and of the translation, in ULP and in absolute size.
constexpr int kUlpB = 8, kRotAbsB = 7, kTrAbsB = 8;
const char* const kUlpName[kUlpB] = {"0", "1", "2", "3-4", "5-16", "17-256", "257-65536", ">65536"};
const char* const kRotAbsName[kRotAbsB] = {"0", "<=2e-7", "<=1e-6", "<=1e-5", "<=1e-4", "<=1e-3", ">1e-3"};
const char* const kTrAbsName[kTrAbsB] = {"0", "<=1e-6", "<=1e-5", "<=1e-4", "<=1e-3", "<=1e-2", "<=0.1", ">0.1"};
inline int UlpBucket(uint32_t u) {
  return u == 0 ? 0 : u == 1 ? 1 : u == 2 ? 2 : u <= 4 ? 3 : u <= 16 ? 4 : u <= 256 ? 5 : u <= 65536 ? 6 : 7;
}
inline int AbsBucket(double v, const double* edges, int nEdges) {  // 0 = exactly 0, then <= each edge, then above
  if (v == 0) return 0;
  for (int k = 0; k < nEdges; ++k)
    if (v <= edges[k]) return k + 1;
  return nEdges + 1;
}
constexpr double kRotAbsEdge[5] = {2e-7, 1e-6, 1e-5, 1e-4, 1e-3};
constexpr double kTrAbsEdge[6] = {1e-6, 1e-5, 1e-4, 1e-3, 1e-2, 0.1};
struct LightDiagStats {
  uint64_t n = 0, rot = 0, transOnly = 0, col3 = 0, none = 0, tracksPlus = 0, tracksMinus = 0, tracksNot = 0,
           anchorStill = 0;
  double maxRot = 0, maxTrans = 0, sumTrans = 0, maxResid = 0, sumAnchor = 0;
  uint64_t rotUlp[kUlpB] = {}, rotAbs[kRotAbsB] = {}, trUlp[kUlpB] = {}, trAbs[kTrAbsB] = {};
  void Add(const LightDelta& d) {
    ++n;
    rotUlp[UlpBucket(d.maxRotUlp)]++;
    rotAbs[AbsBucket(d.maxRot, kRotAbsEdge, 5)]++;
    trUlp[UlpBucket(d.maxTransUlp)]++;
    trAbs[AbsBucket(d.maxTrans, kTrAbsEdge, 6)]++;
    if (d.rot) ++rot;
    else if (d.trans) ++transOnly;
    if (d.col3) ++col3;
    if (!d.rot && !d.trans && !d.col3) ++none;
    maxRot = (std::max)(maxRot, d.maxRot);
    maxTrans = (std::max)(maxTrans, d.maxTrans);
    sumTrans += d.transLen;
    sumAnchor += d.anchorLen;
    if (d.trans) {
      if (d.anchorLen == 0) ++anchorStill;
      const int t = TracksCamera(d);
      (t > 0 ? tracksPlus : t < 0 ? tracksMinus : tracksNot)++;
      if (t == 0) maxResid = (std::max)(maxResid, (std::min)(d.residPlus, d.residMinus));
    }
  }
};
// Light steps (v2): the light view frame to frame, every parse of a cascade while the diagnostic is on (not only at
// refusals). A step is a frame whose largest rotation change exceeds kStepRot; the time between consecutive steps
// separates a periodic sun update (DCS: about every 7 s, R33) from float jitter (every frame, 1 ULP).
constexpr double kStepRot = 1e-5;
constexpr int kIvB = 9;
const char* const kIvName[kIvB] = {"<0.5", "0.5-2", "2-5", "5-6", "6-7", "7-8", "8-10", "10-15", ">=15"};
constexpr double kIvEdge[kIvB - 1] = {0.5, 2, 5, 6, 7, 8, 10, 15};
inline int IvBucket(double s) {
  for (int k = 0; k < kIvB - 1; ++k)
    if (s < kIvEdge[k]) return k;
  return kIvB - 1;
}
struct LightSteps {
  // window counters
  uint64_t parses = 0, changed = 0, steps = 0, iv[kIvB] = {}, ivN = 0, f2fUlp[kUlpB] = {};
  double maxStep = 0, sumStep = 0, ivMin = 0, ivMax = 0, ivSum = 0;
  // state across windows (reset when the diagnostic starts or the block changes)
  bool havePrev = false;
  float prevV[16] = {};
  int64_t lastStepQpc = 0;
  void ClearWindow() {
    const bool h = havePrev;
    float pv[16];
    memcpy(pv, prevV, sizeof(pv));
    const int64_t ls = lastStepQpc;
    *this = LightSteps{};
    havePrev = h, lastStepQpc = ls;
    memcpy(prevV, pv, sizeof(pv));
  }
  // one parse's light view (pure apart from this; unit-tested)
  void Add(const float* V, int64_t qpc, int64_t qpcHz) {
    ++parses;
    if (havePrev) {
      double mx = 0;
      uint32_t mu = 0;
      for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
          const int i = r * 4 + c;
          mx = (std::max)(mx, std::fabs(double(V[i]) - double(prevV[i])));
          mu = (std::max)(mu, UlpDist(prevV[i], V[i]));
        }
      f2fUlp[UlpBucket(mu)]++;
      if (mu) ++changed;
      if (mx > kStepRot) {
        ++steps;
        maxStep = (std::max)(maxStep, mx);
        sumStep += mx;
        if (lastStepQpc && qpcHz > 0) {
          const double s = double(qpc - lastStepQpc) / double(qpcHz);
          iv[IvBucket(s)]++;
          ivMin = ivN ? (std::min)(ivMin, s) : s;
          ivMax = ivN ? (std::max)(ivMax, s) : s;
          ivSum += s;
          ++ivN;
        }
        lastStepQpc = qpc;
      }
    }
    memcpy(prevV, V, sizeof(prevV));
    havePrev = true;
  }
};
std::atomic<bool> g_lightDiag{false};
std::mutex g_diagLock;
LightDiagStats g_diag[4];  // per CascadeShadowPass number, under g_diagLock
LightSteps g_steps[4];     // per CascadeShadowPass number, under g_diagLock

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
std::atomic<int> g_state{0};        // 0 not installed, 1 installed, -1 unavailable
std::atomic<bool> g_on{false};      // route through us (config)
std::atomic<bool> g_disabled{false};// latched off after a fault
std::atomic<uint32_t> g_mask{0xc};  // cascades by CascadeShadowPass number (bit k)
std::atomic<uint32_t> g_maxAge{4};
std::atomic<uint32_t> g_marginPm{30}, g_zMarginPm{50}, g_scaleTolPm{150};
std::atomic<bool> g_near{false};     // [Shadows] CascadeCacheNear (live)
std::atomic<uint32_t> g_verifyEvery{0};  // compare every Nth reuse against a full redraw (0 = never)
std::atomic<uint32_t> g_missionGen{0};
std::atomic<int> g_insideParse{0}, g_insideExec{0};

using ParseFn = void(__fastcall*)(void* self, int idx, const float* view, const float* proj);
ParseFn g_parseOrig = nullptr;
void** g_parseSlot = nullptr;
void* g_expectVtbl = nullptr;  // *self must be this (the SceneRender vtable); tests set it
uintptr_t g_staticLo = 0, g_staticHi = 0;  // module whose items are static (edterrainGraphics41.dll)
void* g_smrVtbl = nullptr;                 // NGModel ShadowMapRenderable (statistics only)
double g_anchorJump = 30.0;                // m: per-frame anchor change that forces a refresh
int64_t g_gapQpc = 0;                      // render gap that forces a refresh (250 ms; set at install)

struct Plan {
  Mode mode = kNone;
  bool used = true;
  uint32_t frame = 0, gen = 0;
  int size = 0;
  float V[16] = {};
  float P[16] = {};
  Box win{};
  float anchor[3] = {};  // the camera anchor of this parse (copied into the capture's tag; the diagnostic only)
};

struct Slot {
  Tag tag;
  Plan plans[2];  // the two most recent parses
  int newest = 0;
  ID3D11Texture2D* tex = nullptr;
  D3D11_TEXTURE2D_DESC desc{};
};
std::mutex g_lock;  // g_slot (parse thread vs render thread)
Slot g_slot[kMax];
uint32_t g_genNext = 0;

// Parse-thread frame state.
struct FrameState {
  uint32_t frame = 0;
  int lastI = 1 << 20;
  bool tightValid[4] = {};
  Box tight[4]{};
  bool refreshed = false;
  bool forced = true;
  bool haveAnchor = false;
  float anchor[3] = {};
  int64_t lastQpc = 0;
  uint32_t missionSeen = 0;
};
FrameState g_fs;
// The ShadowMapModule whose cascades are held (the first one seen; another
// module takes over when this one has not parsed for a second). Parse thread.
std::atomic<void*> g_module{nullptr};
int64_t g_moduleQpc = 0;

// Counters.
struct Stats {
  std::atomic<uint64_t> parses{0}, frames{0}, planRefresh[4]{}, planReuse[4]{}, reason[4][kReasons]{}, badProj{0},
      readFault{0}, smWrite{0}, sunHeld[4]{};
  std::atomic<double> sunMaxTexels{0};  // the largest shift a near reuse accepted (parse thread writes)
  std::atomic<uint64_t> passes{0}, noPlan{0}, noVec{0}, captured{0}, restored{0}, restoreFallback{0}, reuseMiss{0},
      snapFail{0}, staticItems{0}, dynamicItems{0}, smrItems{0}, otherItems{0}, noStaticPasses{0};
  std::atomic<uint64_t> verifyPasses{0}, verifyTexels{0}, verifyBad{0}, verifyErrors{0}, verifySkipped{0},
      otherModule{0};
  std::atomic<uint32_t> verifyMaxDiffBits{0};
};
Stats g_st;

// Item classes seen (diagnostic): vtable -> static?, count.
struct SeenClass {
  void* vt;
  bool isStatic;
  uint64_t n;
};
std::mutex g_seenLock;
std::vector<SeenClass> g_seen;

Params CurParams() {
  Params p;
  p.margin = g_marginPm.load() / 1000.0;
  p.zMargin = g_zMarginPm.load() / 1000.0;
  p.scaleTol = g_scaleTolPm.load() / 1000.0;
  p.maxAge = (std::max)(1u, g_maxAge.load());
  p.nearSun = g_near.load(std::memory_order_relaxed);
  return p;
}

int64_t QpcNow() {
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return q.QuadPart;
}

void Disable(const char* why) {
  if (!g_disabled.exchange(true)) Log("cascade cache: %s; off for this session", why);
}

// ---------------------------------------------------------------------------
// Parse hook (ShadowMapModule::parseShadowMap)
// ---------------------------------------------------------------------------
struct Raw {
  uint8_t* impl;
  int first, count, size;
  float anchor[3];
  float V[16], P[16];
  bool boxValid[4];
  Box box[4];
};

// DCS memory, guarded. False on a fault or an unexpected object.
bool ReadRaw(void* self, const float* view, const float* proj, Raw* r) {
  __try {
    auto* s = static_cast<uint8_t*>(self);
    if (g_expectVtbl && *reinterpret_cast<void**>(s) != g_expectVtbl) return false;
    const Layout& l = g_layout;
    r->impl = *reinterpret_cast<uint8_t**>(s + l.shadows);
    if (!r->impl) return false;
    int count = *reinterpret_cast<int32_t*>(s + l.count);
    if (count < 1 || count > kMax) count = *reinterpret_cast<uint16_t*>(s + l.count);
    r->count = count;
    r->first = *reinterpret_cast<int32_t*>(r->impl + l.implFirst);
    r->size = *reinterpret_cast<int32_t*>(r->impl + l.implSize);
    memcpy(r->anchor, r->impl + kImplAnchor, sizeof(r->anchor));
    memcpy(r->V, view, sizeof(r->V));
    memcpy(r->P, proj, sizeof(r->P));
    for (int j = 0; j < 4; ++j) {
      const float* f = reinterpret_cast<const float*>(r->impl + l.implBox + l.boxStride * j);
      bool ok = true;
      for (int a = 0; a < 3; ++a) {
        r->box[j].lo[a] = f[a];
        r->box[j].hi[a] = f[3 + a];
        ok = ok && f[3 + a] >= f[a] && std::isfinite(f[a]) && std::isfinite(f[3 + a]);
      }
      r->boxValid[j] = ok;
    }
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool WriteSM(uint8_t* impl, int i, const float* sm) {
  __try {
    memcpy(impl + g_layout.implSM + 64 * i, sm, 64);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// The plan for one cascade; returns the proj to hand DCS (proj or `sub`). *useView: the light view to hand DCS, `view` or
// (a near reuse) the capture's, in subV.
const float* PlanCascade(void* self, int idx, const float* view, const float* proj, float* sub, const float** useView,
                         float* subV) {
  Raw r;
  if (!ReadRaw(self, view, proj, &r)) {
    g_st.readFault++;
    Disable("the cascade setup could not be read (unexpected object)");
    return proj;
  }
  g_st.parses++;
  {
    const int64_t now = QpcNow();
    void* held = g_module.load();
    if (self != held) {
      LARGE_INTEGER f;
      QueryPerformanceFrequency(&f);
      if (held && now - g_moduleQpc < f.QuadPart) {
        g_st.otherModule++;  // a second cascade set (another render graph): DCS's own
        return proj;
      }
      g_module = self;
      g_fs = FrameState{};
    }
    g_moduleQpc = now;
  }
  const int i = idx + r.first;
  const int di = r.count - 1 - idx;
  if (i < 0 || i >= 4 || di < 0 || di >= kMax) return proj;
  FrameState& fs = g_fs;
  // A new frame: the cascade index did not grow.
  if (i <= fs.lastI) {
    fs.frame++;
    g_st.frames++;
    fs.refreshed = false;
    for (bool& v : fs.tightValid) v = false;
    const int64_t now = QpcNow();
    bool forced = fs.lastQpc == 0 || (g_gapQpc && now - fs.lastQpc > g_gapQpc);
    fs.lastQpc = now;
    const uint32_t mg = g_missionGen.load();
    if (mg != fs.missionSeen) forced = true;
    fs.missionSeen = mg;
    if (fs.haveAnchor)
      for (int a = 0; a < 3; ++a)
        if (!(std::fabs(r.anchor[a] - fs.anchor[a]) <= g_anchorJump)) forced = true;
    memcpy(fs.anchor, r.anchor, sizeof(fs.anchor));
    fs.haveAnchor = true;
    fs.forced = forced;
  }
  fs.lastI = i;
  // Boxes not yet snapped in this frame: every cascade after this one.
  for (int j = i + 1; j < 4; ++j) {
    fs.tightValid[j] = r.boxValid[j];
    fs.tight[j] = r.box[j];
  }
  Slot& sl = g_slot[di];
  if (!(g_mask.load() & (1u << i))) {
    std::lock_guard<std::mutex> lock(g_lock);
    sl.plans[0].mode = sl.plans[1].mode = kNone;
    return proj;
  }
  Box fresh;
  if (!BoxFromOrtho(r.P, &fresh)) {
    g_st.badProj++;
    return proj;
  }
  const Params p = CurParams();
  In in{r.V, fresh, fs.tightValid[i], fs.tight[i], r.size, fs.frame, fs.forced, fs.refreshed};
  Plan plan;
  Reason why;
  SunMove sun;
  bool sunHeld = false;
  const bool diag = g_lightDiag.load(std::memory_order_relaxed);
  float diagV[16] = {}, diagA[3] = {};
  {
    std::lock_guard<std::mutex> lock(g_lock);
    const Mode m = Decide(sl.tag, in, p, &why, &sun);
    if (diag && why == kRLight) {
      memcpy(diagV, sl.tag.V, sizeof(diagV));
      memcpy(diagA, sl.tag.anchor, sizeof(diagA));
    }
    plan.mode = m;
    plan.used = false;
    plan.frame = fs.frame;
    plan.size = r.size;
    memcpy(plan.V, r.V, sizeof(plan.V));
    memcpy(plan.anchor, r.anchor, sizeof(plan.anchor));
    if (m == kReuse) {
      plan.gen = sl.tag.gen;
      sunHeld = memcmp(plan.V, sl.tag.V, sizeof(plan.V)) != 0;
      memcpy(plan.V, sl.tag.V, sizeof(plan.V));
      memcpy(plan.P, sl.tag.P, sizeof(plan.P));
      plan.win = sl.tag.win;
    } else {
      plan.gen = ++g_genNext;
      plan.win = Expand(fresh, p.margin, p.zMargin);
      OrthoFromBox(plan.win, plan.P);
      fs.refreshed = true;
    }
    sl.newest ^= 1;
    sl.plans[sl.newest] = plan;
  }
  g_st.reason[i][why]++;
  (plan.mode == kReuse ? g_st.planReuse : g_st.planRefresh)[i]++;
  if (diag) {
    static const int64_t qpcHz = [] {
      LARGE_INTEGER f;
      QueryPerformanceFrequency(&f);
      return static_cast<int64_t>(f.QuadPart);
    }();
    const int64_t now = QpcNow();
    std::lock_guard<std::mutex> lock(g_diagLock);
    g_steps[i].Add(r.V, now, qpcHz);
    if (why == kRLight) g_diag[i].Add(CompareLight(diagV, r.V, diagA, r.anchor));
  }
  float sm[16];
  ShadowMatrixOf(plan.V, plan.P, sm);
  if (!WriteSM(r.impl, i, sm)) {
    g_st.readFault++;
    Disable("ShadowMatrix could not be written");
    // DCS's own proj and matrix stay: both consistent.
    std::lock_guard<std::mutex> lock(g_lock);
    sl.plans[sl.newest].mode = kNone;
    return proj;
  }
  g_st.smWrite++;
  if (sunHeld) {
    g_st.sunHeld[i]++;
    if (sun.texels > g_st.sunMaxTexels.load(std::memory_order_relaxed)) g_st.sunMaxTexels = sun.texels;
    memcpy(subV, plan.V, sizeof(plan.V));
    *useView = subV;
  }
  memcpy(sub, plan.P, sizeof(plan.P));
  return sub;
}

void __fastcall ParseHook(void* self, int idx, const float* view, const float* proj) {
  g_insideParse.fetch_add(1);
  const float* use = proj;
  const float* useView = view;
  float sub[16], subV[16];
  if (g_on.load(std::memory_order_relaxed) && !g_disabled.load(std::memory_order_relaxed) && !qvexit::Exiting())
    use = PlanCascade(self, idx, view, proj, sub, &useView, subV);
  g_parseOrig(self, idx, useView, use);
  g_insideParse.fetch_sub(1);
}

// ---------------------------------------------------------------------------
// Pass (innermost execute)
// ---------------------------------------------------------------------------
std::atomic<int> g_projOff{-1};  // where the pass context stores the proj (learned)

int DataIdx(void* pass) {
  __try {
    return *reinterpret_cast<int32_t*>(static_cast<uint8_t*>(pass) + kPassData);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}

// True when the pass's context holds P (bitwise).
bool PassHasProj(void* pass, const float* P) {
  __try {
    const uint8_t* c = static_cast<uint8_t*>(pass) + kPassData + kDataCtx;
    const int off = g_projOff.load(std::memory_order_relaxed);
    if (off >= 0) return memcmp(c + off, P, 64) == 0;
    for (int o = 0; o + 64 <= static_cast<int>(kCtxBytes); o += 4)
      if (memcmp(c + o, P, 64) == 0) {
        g_projOff = o;
        Log("cascade cache: the pass context holds its proj at +0x%x", o);
        return true;
      }
    return false;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// The object DCS's loop calls for our steps: vt[1](self, data).
struct Step {
  void** vt;
};
void __fastcall StepNoop(void*, void*) {}
void __fastcall SnapStep(void*, void*);
void __fastcall RestoreStep(void*, void*);
void* g_snapVt[8] = {};
void* g_restoreVt[8] = {};
Step g_snapItem{g_snapVt};
Step g_restoreItem{g_restoreVt};

void InitSteps() {
  for (int i = 0; i < 8; ++i) g_snapVt[i] = g_restoreVt[i] = reinterpret_cast<void*>(&StepNoop);
  g_snapVt[1] = reinterpret_cast<void*>(&SnapStep);
  g_restoreVt[1] = reinterpret_cast<void*>(&RestoreStep);
}

// The current pass (render thread, one at a time).
struct Cur {
  int di = -1;
  Plan plan;
  void* data = nullptr;
  std::vector<void*> statics;  // drawn by RestoreStep itself when the restore fails
  bool captured = false, restored = false;
  ID3D11Texture2D* arr = nullptr;  // the slice written (AddRef'd while set)
  UINT sub = 0;
};
Cur g_cur;
std::vector<void*> g_list;
ID3D11DeviceContext* g_ctx = nullptr;

enum ItemClass { kStatic, kDynamic };
bool VtableOf(void* item, void** vt) {
  __try {
    *vt = *reinterpret_cast<void**>(item);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void NoteClass(void* vt, bool isStatic) {
  std::lock_guard<std::mutex> lock(g_seenLock);
  for (SeenClass& s : g_seen)
    if (s.vt == vt) {
      s.n++;
      return;
    }
  if (g_seen.size() < 32) g_seen.push_back({vt, isStatic, 1});
}

// R49: in DCS 2.9.30 the terrain caster of each cascade pass (terrain, buildings and forest, drawn through
// edterrainGraphics41's GPU chain) is Visualizer.dll's TerrainParser::TerrainObject (live R45: one item per pass,
// Visualizer.dll+0x20ec08), not an edterrainGraphics41 class. It is recognised by its MSVC RTTI type name (the
// complete object locator at vt[-1]), so a Visualizer rebuild that moves the vtable still matches.
const char kTerrainRtti[] = ".?AVTerrainObject@TerrainParser@@";
bool RttiNameIs(void* vt, const char* name) {
  __try {
    const uint8_t* col = reinterpret_cast<const uint8_t* const*>(vt)[-1];
    if (!col || *reinterpret_cast<const uint32_t*>(col) != 1) return false;  // x64 locator signature
    const uint32_t tdRva = *reinterpret_cast<const uint32_t*>(col + 12);
    const uint32_t selfRva = *reinterpret_cast<const uint32_t*>(col + 20);
    const uint8_t* base = col - selfRva;
    const char* n = reinterpret_cast<const char*>(base + tdRva + 16);
    for (size_t i = 0;; ++i) {
      if (n[i] != name[i]) return false;
      if (!name[i]) return true;
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
// Classes already looked up (render thread; a few per pass).
struct RttiMemo {
  void* vt;
  bool terrain;
};
RttiMemo g_rttiMemo[16];
int g_rttiMemoN = 0;
bool IsTerrainObject(void* vt) {
  for (int i = 0; i < g_rttiMemoN; ++i)
    if (g_rttiMemo[i].vt == vt) return g_rttiMemo[i].terrain;
  const bool t = RttiNameIs(vt, kTerrainRtti);
  if (g_rttiMemoN < 16) g_rttiMemo[g_rttiMemoN++] = {vt, t};
  return t;
}

ItemClass Classify(void* item) {
  void* vt = nullptr;
  if (!item || !VtableOf(item, &vt)) return kDynamic;
  const uintptr_t v = reinterpret_cast<uintptr_t>(vt);
  if (vt == g_smrVtbl) {
    g_st.smrItems++;
    return kDynamic;
  }
  const bool st = (g_staticLo && v >= g_staticLo && v < g_staticHi) || IsTerrainObject(vt);
  if (!st) g_st.otherItems++;
  NoteClass(vt, st);
  return st ? kStatic : kDynamic;
}

// Our list for the pass: refresh [static..., snap, dynamic...]; reuse
// [restore, dynamic...] with the statics kept aside for the fallback.
// Returns the number of static items.
size_t BuildList(void* const* b, void* const* e, Mode m, std::vector<void*>& out, std::vector<void*>& statics) {
  out.clear();
  statics.clear();
  std::vector<void*> dyn;
  dyn.reserve(static_cast<size_t>(e - b));
  for (void* const* p = b; p < e; ++p) {
    if (Classify(*p) == kStatic)
      statics.push_back(*p);
    else
      dyn.push_back(*p);
  }
  if (m == kRefresh) {
    out.insert(out.end(), statics.begin(), statics.end());
    out.push_back(&g_snapItem);
  } else {
    out.push_back(&g_restoreItem);
  }
  out.insert(out.end(), dyn.begin(), dyn.end());
  g_st.staticItems += statics.size();
  g_st.dynamicItems += dyn.size();
  return statics.size();
}

// The depth slice bound right now (DCS's framebuffer of the cascade).
struct Bound {
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
  D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
  UINT nvp = 0;
  ID3D11Texture2D* tex = nullptr;
  UINT sub = 0;
  D3D11_TEXTURE2D_DESC desc{};
  void Release() {
    if (dsv) dsv->Release();
    for (auto*& r : rtv)
      if (r) r->Release(), r = nullptr;
    if (tex) tex->Release();
    dsv = nullptr;
    tex = nullptr;
  }
};

bool GetBound(ID3D11DeviceContext* c, Bound* b) {
  c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, b->rtv, &b->dsv);
  b->nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
  c->RSGetViewports(&b->nvp, b->vp);
  if (!b->dsv) return false;
  D3D11_DEPTH_STENCIL_VIEW_DESC vd;
  b->dsv->GetDesc(&vd);
  ID3D11Resource* res = nullptr;
  b->dsv->GetResource(&res);
  if (!res) return false;
  if (FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&b->tex)))) b->tex = nullptr;
  res->Release();
  if (!b->tex) return false;
  b->tex->GetDesc(&b->desc);
  if (b->desc.SampleDesc.Count != 1) return false;
  switch (vd.ViewDimension) {
    case D3D11_DSV_DIMENSION_TEXTURE2D:
      b->sub = D3D11CalcSubresource(vd.Texture2D.MipSlice, 0, b->desc.MipLevels);
      return true;
    case D3D11_DSV_DIMENSION_TEXTURE2DARRAY:
      if (vd.Texture2DArray.ArraySize != 1) return false;
      b->sub = D3D11CalcSubresource(vd.Texture2DArray.MipSlice, vd.Texture2DArray.FirstArraySlice, b->desc.MipLevels);
      return true;
    default:
      return false;
  }
}

// Copies with the depth target unbound, then binds exactly what was bound.
void CopyUnbound(ID3D11DeviceContext* c, Bound& b, ID3D11Resource* dst, UINT dstSub, ID3D11Resource* src, UINT srcSub) {
  UINT nrtv = 0;
  for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
    if (b.rtv[i]) nrtv = i + 1;
  c->OMSetRenderTargets(0, nullptr, nullptr);
  c->CopySubresourceRegion(dst, dstSub, 0, 0, 0, src, srcSub, nullptr);
  c->OMSetRenderTargets(nrtv, nrtv ? b.rtv : nullptr, b.dsv);
  if (b.nvp) c->RSSetViewports(b.nvp, b.vp);
}

// The slot's cache texture for this subresource's size and format.
bool EnsureTex(Slot& sl, const Bound& b) {
  const UINT mip = b.sub % b.desc.MipLevels;
  const UINT w = (std::max)(1u, b.desc.Width >> mip), h = (std::max)(1u, b.desc.Height >> mip);
  if (sl.tex && sl.desc.Width == w && sl.desc.Height == h && sl.desc.Format == b.desc.Format) return true;
  if (sl.tex) sl.tex->Release();
  sl.tex = nullptr;
  D3D11_TEXTURE2D_DESC d = b.desc;
  d.Width = w;
  d.Height = h;
  d.MipLevels = 1;
  d.ArraySize = 1;
  d.Usage = D3D11_USAGE_DEFAULT;
  d.CPUAccessFlags = 0;
  d.MiscFlags = 0;
  d.BindFlags &= (D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE);
  ID3D11Device* dev = nullptr;
  b.tex->GetDevice(&dev);
  if (!dev) return false;
  HRESULT hr = dev->CreateTexture2D(&d, nullptr, &sl.tex);
  if (FAILED(hr) || !sl.tex) {  // a format the copy target cannot be bound with: no bind flags
    d.BindFlags = 0;
    hr = dev->CreateTexture2D(&d, nullptr, &sl.tex);
  }
  dev->Release();
  if (FAILED(hr) || !sl.tex) {
    sl.tex = nullptr;
    return false;
  }
  sl.desc = d;
  return true;
}

void KeepTarget(const Bound& b) {
  if (g_cur.arr) return;
  g_cur.arr = b.tex;
  g_cur.arr->AddRef();
  g_cur.sub = b.sub;
}

void __fastcall SnapStep(void*, void*) {
  if (!g_ctx) return;
  Bound b;
  if (!GetBound(g_ctx, &b)) {
    b.Release();
    g_st.snapFail++;
    return;
  }
  KeepTarget(b);
  Slot& sl = g_slot[g_cur.di];
  if (EnsureTex(sl, b)) {
    CopyUnbound(g_ctx, b, sl.tex, 0, b.tex, b.sub);
    g_cur.captured = true;
  } else {
    g_st.snapFail++;
  }
  b.Release();
}

void __fastcall RestoreStep(void*, void* data) {
  bool ok = false;
  Bound b;
  if (g_ctx && GetBound(g_ctx, &b)) {
    KeepTarget(b);
    Slot& sl = g_slot[g_cur.di];
    const UINT mip = b.sub % b.desc.MipLevels;
    if (sl.tex && sl.desc.Format == b.desc.Format && sl.desc.Width == (std::max)(1u, b.desc.Width >> mip) &&
        sl.desc.Height == (std::max)(1u, b.desc.Height >> mip)) {
      CopyUnbound(g_ctx, b, b.tex, b.sub, sl.tex, 0);
      ok = true;
    }
  }
  b.Release();
  if (ok) {
    g_cur.restored = true;
    return;
  }
  // No cache to put back: DCS's static casters drawn right here (order-free).
  g_st.restoreFallback++;
  using ItemFn = void(__fastcall*)(void*, void*);
  for (void* it : g_cur.statics) (*reinterpret_cast<ItemFn**>(it))[1](it, data);
}

// Staging copy of one subresource (verify).
ID3D11Texture2D* ToStaging(ID3D11Texture2D* src, UINT sub) {
  D3D11_TEXTURE2D_DESC d;
  src->GetDesc(&d);
  const UINT mip = sub % d.MipLevels;
  d.Width = (std::max)(1u, d.Width >> mip);
  d.Height = (std::max)(1u, d.Height >> mip);
  d.MipLevels = d.ArraySize = 1;
  d.Usage = D3D11_USAGE_STAGING;
  d.BindFlags = 0;
  d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  d.MiscFlags = 0;
  ID3D11Device* dev = nullptr;
  src->GetDevice(&dev);
  ID3D11Texture2D* st = nullptr;
  if (dev) {
    dev->CreateTexture2D(&d, nullptr, &st);
    dev->Release();
  }
  if (st) g_ctx->CopySubresourceRegion(st, 0, 0, 0, 0, src, sub, nullptr);
  return st;
}

// Texels that differ between two depth staging copies (-1: error); the
// largest absolute difference in depth units (0..1) in *maxDiff. DCS's
// cascade array is R16_TYPELESS (D16_UNORM) [M gdd_res.csv resource 162:
// 4096 x 4096 x 4, format 53, bind DS | SRV]; 32-bit float is accepted too.
int64_t CompareDepth(ID3D11DeviceContext* c, ID3D11Texture2D* a, ID3D11Texture2D* b, uint64_t* texels, float* maxDiff) {
  D3D11_TEXTURE2D_DESC d;
  a->GetDesc(&d);
  int bpt = 0;
  if (d.Format == DXGI_FORMAT_R32_TYPELESS || d.Format == DXGI_FORMAT_D32_FLOAT || d.Format == DXGI_FORMAT_R32_FLOAT)
    bpt = 4;
  else if (d.Format == DXGI_FORMAT_R16_TYPELESS || d.Format == DXGI_FORMAT_D16_UNORM || d.Format == DXGI_FORMAT_R16_UNORM)
    bpt = 2;
  if (!bpt) return -1;
  D3D11_MAPPED_SUBRESOURCE ma, mb;
  if (FAILED(c->Map(a, 0, D3D11_MAP_READ, 0, &ma))) return -1;
  if (FAILED(c->Map(b, 0, D3D11_MAP_READ, 0, &mb))) {
    c->Unmap(a, 0);
    return -1;
  }
  int64_t bad = 0;
  for (UINT y = 0; y < d.Height; ++y) {
    const uint8_t* ra = static_cast<const uint8_t*>(ma.pData) + size_t(y) * ma.RowPitch;
    const uint8_t* rb = static_cast<const uint8_t*>(mb.pData) + size_t(y) * mb.RowPitch;
    if (memcmp(ra, rb, size_t(d.Width) * bpt) == 0) continue;
    for (UINT x = 0; x < d.Width; ++x) {
      if (memcmp(ra + size_t(x) * bpt, rb + size_t(x) * bpt, bpt) == 0) continue;
      ++bad;
      float va, vb;
      if (bpt == 4) {
        memcpy(&va, ra + size_t(x) * 4, 4);
        memcpy(&vb, rb + size_t(x) * 4, 4);
      } else {
        uint16_t ua, ub;
        memcpy(&ua, ra + size_t(x) * 2, 2);
        memcpy(&ub, rb + size_t(x) * 2, 2);
        va = ua / 65535.0f;
        vb = ub / 65535.0f;
      }
      *maxDiff = (std::max)(*maxDiff, std::fabs(va - vb));
    }
  }
  *texels += uint64_t(d.Width) * d.Height;
  c->Unmap(b, 0);
  c->Unmap(a, 0);
  return bad;
}

bool SwapCall(void** vec, void* pass, void* ctx) {
  void* b0 = vec[0];
  void* e0 = vec[1];
  bool swapped = false;
  __try {
    vec[0] = g_list.data();
    vec[1] = g_list.data() + g_list.size();
    swapped = true;
    shadowpass::g_orig(pass, ctx);
  } __finally {
    if (swapped) {
      vec[0] = b0;
      vec[1] = e0;
    }
  }
  return true;
}

bool ReadVec(void** vec, void*** b, void*** e) {
  __try {
    *b = static_cast<void**>(vec[0]);
    *e = static_cast<void**>(vec[1]);
    return *b && *e >= *b && *e - *b < 1000000;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void ExecInner(void* pass, void* ctx) {
  const int di = DataIdx(pass);
  if (di < 0 || di >= kMax) return shadowpass::g_orig(pass, ctx);
  // The plan this pass was parsed with: the oldest unused one whose P' it holds.
  Plan plan;
  int pick = -1;
  bool any = false;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    Slot& sl = g_slot[di];
    for (int k = 0; k < 2; ++k) {
      const int n = sl.newest ^ 1 ^ k;  // older first
      const Plan& p = sl.plans[n];
      if (p.mode == kNone || p.used) continue;
      any = true;
      if (PassHasProj(pass, p.P)) {
        pick = n;
        break;
      }
    }
    if (pick >= 0) {
      plan = sl.plans[pick];
      sl.plans[pick].used = true;
      if (plan.mode == kReuse && !(sl.tag.valid && sl.tag.gen == plan.gen && sl.tex)) plan.mode = kNone;
    }
  }
  if (pick < 0) {  // not a cached cascade, or parsed with something else: DCS's pass as is
    if (any) g_st.noPlan++;
    return shadowpass::g_orig(pass, ctx);
  }
  if (plan.mode == kNone) {  // a reuse whose capture is gone: every caster, this pass's P'
    g_st.reuseMiss++;
    return shadowpass::g_orig(pass, ctx);
  }
  void** vec = shadowpass::CasterVector(pass, ctx);
  void **b = nullptr, **e = nullptr;
  if (!vec || !ReadVec(vec, &b, &e)) {
    g_st.noVec++;
    return shadowpass::g_orig(pass, ctx);
  }
  if (!g_ctx) {
    ID3D11Device* dev = shadowinst::g_device;
    if (dev) {
      dev->GetImmediateContext(&g_ctx);
    } else if (sfilt::Ctx* c = sfilt::g_ctx.load()) {
      c->GetDevice(&dev);
      if (dev) {
        dev->GetImmediateContext(&g_ctx);
        dev->Release();
      }
    }
    if (!g_ctx) return shadowpass::g_orig(pass, ctx);
  }
  g_st.passes++;
  g_cur.di = di;
  g_cur.plan = plan;
  g_cur.data = static_cast<uint8_t*>(pass) + kPassData + kDataCtx;
  g_cur.captured = g_cur.restored = false;
  const size_t nStatic = BuildList(b, e, plan.mode, g_list, g_cur.statics);
  if (!nStatic) g_st.noStaticPasses++;
  SwapCall(vec, pass, ctx);
  if (plan.mode == kRefresh && g_cur.captured) {
    g_st.captured++;
    std::lock_guard<std::mutex> lock(g_lock);
    Tag& t = g_slot[di].tag;
    t.valid = true;
    t.gen = plan.gen;
    t.frame = plan.frame;
    t.size = plan.size;
    memcpy(t.V, plan.V, sizeof(t.V));
    memcpy(t.P, plan.P, sizeof(t.P));
    t.win = plan.win;
    memcpy(t.anchor, plan.anchor, sizeof(t.anchor));
  }
  if (plan.mode == kReuse && g_cur.restored) {
    g_st.restored++;
    static uint32_t n = 0;
    const uint32_t every = g_verifyEvery.load(std::memory_order_relaxed);
    // The full redraw runs DCS's loop a second time: not with shadow batching
    // or the shadow recorder in the chain (their per-pass plans expect one run).
    // R49: the recorder counts only while it works (shrec::Active: [Model] ShadowRecorder on now); switched off at
    // runtime its wrap passes every pass through, so a second run is safe (R45: Ready() stayed true and every
    // verify was skipped after a runtime ShadowRecorder=0).
    const bool chained = (shadowbatch::g_on.load() && shadowbatch::g_state.load() == 1) || shrec::Active();
    if (every && chained) g_st.verifySkipped++;
    if (every && !chained && g_cur.arr && ++n % every == 0) {
      // Same frame, same P': the cached composite vs every caster drawn.
      ID3D11Texture2D* a = ToStaging(g_cur.arr, g_cur.sub);
      shadowpass::g_orig(pass, ctx);  // DCS's own list: the slice ends up stock for this frame
      ID3D11Texture2D* s = ToStaging(g_cur.arr, g_cur.sub);
      if (a && s) {
        uint64_t texels = 0;
        float md = 0;
        const int64_t bad = CompareDepth(g_ctx, a, s, &texels, &md);
        if (bad < 0) {
          g_st.verifyErrors++;
        } else {
          g_st.verifyPasses++;
          g_st.verifyTexels += texels;
          g_st.verifyBad += static_cast<uint64_t>(bad);
          uint32_t bits;
          memcpy(&bits, &md, 4);
          uint32_t cur = g_st.verifyMaxDiffBits.load();
          while (bits > cur && !g_st.verifyMaxDiffBits.compare_exchange_weak(cur, bits)) {
          }
        }
      } else {
        g_st.verifyErrors++;
      }
      if (a) a->Release();
      if (s) s->Release();
    }
  }
  if (g_cur.arr) g_cur.arr->Release();
  g_cur.arr = nullptr;
  g_cur.di = -1;
}

void __fastcall Exec(void* pass, void* ctx) {
  g_insideExec.fetch_add(1);
  if (!g_on.load(std::memory_order_relaxed) || g_disabled.load(std::memory_order_relaxed) || qvexit::Exiting())
    shadowpass::g_orig(pass, ctx);
  else
    ExecInner(pass, ctx);
  g_insideExec.fetch_sub(1);
}

// ---------------------------------------------------------------------------
// Control (config / suite thread)
// ---------------------------------------------------------------------------
void ModuleRange(const wchar_t* name, uintptr_t* lo, uintptr_t* hi) {
  *lo = *hi = 0;
  HMODULE m = GetModuleHandleW(name);
  if (!m) return;
  auto* base = reinterpret_cast<uint8_t*>(m);
  auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
  *lo = reinterpret_cast<uintptr_t>(base);
  *hi = *lo + nt->OptionalHeader.SizeOfImage;
}

// The layout the hook relies on, from a resolution where the cascade cache lever is Ready: nullptr, or why not.
// Beyond the resolver's checks: the constructor stores the very SceneRender vtable found by RTTI (so the count and
// Shadows offsets are that class's), Shadows::parseShadowMap calls slot kParseSlot, and the values are sane.
inline const char* LayoutFrom(const resolve::Engine& e, Layout* out) {
  namespace rg = resolve::gen;
  auto v = [&](uint16_t dep) { return e.Dep(dep).value; };
  if (e.Dep(rg::GC_shadowMapModuleCtorVtbl).rva != e.Dep(rg::GC_shadowMapSceneRenderVtbl).rva)
    return "ShadowMapModule's constructor stores another vtable";
  if (v(rg::GC_shSceneRenderCall) != kParseSlot * 8) return "Shadows::parseShadowMap calls another SceneRender slot";
  const int64_t box = v(rg::GC_shBoxHi) + v(rg::GC_shBoxLoFromHi);
  const int64_t vals[] = {v(rg::GC_smCascadeCount), v(rg::GC_smShadows), v(rg::GC_shFirst), v(rg::GC_shTexelSize),
                          box, v(rg::GC_shBoxStride), v(rg::GC_shShadowMatrix)};
  for (int64_t x : vals)
    if (x < 0 || x >= 0x10000) return "a learnt offset is out of range";
  if (v(rg::GC_shBoxLoFromHi) != -12 || v(rg::GC_shBoxStride) < 24) return "the cascade box is not lo[3], hi[3]";
  Layout l;
  l.count = static_cast<uint32_t>(vals[0]), l.shadows = static_cast<uint32_t>(vals[1]);
  l.implFirst = static_cast<uint32_t>(vals[2]), l.implSize = static_cast<uint32_t>(vals[3]);
  l.implBox = static_cast<uint32_t>(vals[4]), l.boxStride = static_cast<uint32_t>(vals[5]);
  l.implSM = static_cast<uint32_t>(vals[6]);
  if (out) *out = l;
  return nullptr;
}

// parseShadowMap through ShadowMapModule's SceneRender vtable, found and verified by content with everything the
// hook relies on (update-robust F6 / S3: no stamp, no fixed RVA; the old 2.9.31 path checked only a 16-byte generic
// prologue before writing matrices). nullptr: refused, *why the resolver's line (or LayoutFrom's).
uint8_t* ParseTarget(uint8_t* base, void*** vtblOut = nullptr, resolve::Grant* slotGrant = nullptr,
                     Layout* layout = nullptr, std::string* why = nullptr) {
  namespace rg = resolve::gen;
  std::lock_guard<std::mutex> lock(resolve::payload::Mu());
  resolve::Engine& e = resolve::payload::Get();
  e.ResolveModule(rg::kGraphicsCore, base);
  const resolve::Engine::Decision d = e.Lever(rg::kLeverCascadeCache);
  if (!d.ready) {
    if (why) *why = d.line;
    return nullptr;
  }
  if (const char* bad = LayoutFrom(e, layout)) {
    if (why) *why = std::string("resolve: cascade cache off: ") + bad;
    return nullptr;
  }
  if (vtblOut) *vtblOut = reinterpret_cast<void**>(base + e.Dep(rg::GC_shadowMapSceneRenderVtbl).rva);
  if (slotGrant) *slotGrant = e.GrantFor(rg::GC_shadowMapSceneRenderVtbl, kParseSlot * 8, 8);
  return base + e.Dep(rg::GC_parseShadowMap).rva;
}

bool Install() {
  if (g_state.load() != 0) return g_state.load() > 0;
  HMODULE gc = GetModuleHandleW(L"GraphicsCore.dll");
  if (!gc || !GetModuleHandleW(L"edterrainGraphics41.dll")) return false;  // retried
  auto* base = reinterpret_cast<uint8_t*>(gc);
  void** vtbl = nullptr;
  resolve::Grant slotGrant;
  Layout layout;
  std::string why;
  auto* parse = ParseTarget(base, &vtbl, &slotGrant, &layout, &why);
  if (!parse) {
    Log("%s", why.c_str());  // the resolver's reason; the next line is the one the app reads
    Log("cascade cache: GraphicsCore.dll is not the analysed build (SceneRender slot 1 / parseShadowMap); unavailable");
    g_state = -1;
    return false;
  }
  shadowpass::Install();
  if (!shadowpass::g_orig) return false;  // retried
  InitSteps();
  ModuleRange(L"edterrainGraphics41.dll", &g_staticLo, &g_staticHi);
  if (HMODULE ng = GetModuleHandleW(L"NGModel.dll")) g_smrVtbl = reinterpret_cast<uint8_t*>(ng) + ngb::At(reinterpret_cast<uint8_t*>(ng), kSmrVtblRva);
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  g_gapQpc = f.QuadPart / 4;
  g_expectVtbl = vtbl;
  g_layout = layout;
  g_parseOrig = reinterpret_cast<ParseFn>(parse);
  resolve::ledger::Register(slotGrant);
  if (!resolve::ledger::HookSlot(slotGrant, reinterpret_cast<void*>(&ParseHook), nullptr)) {
    Log("cascade cache: the SceneRender slot could not be hooked; unavailable");
    g_state = -1;
    return false;
  }
  g_parseSlot = &vtbl[kParseSlot];
  shadowpass::g_inner = &Exec;
  g_state = 1;
  Log("cascade cache: ready (GraphicsCore SceneRender slot 1 and the cascade execute; static items: "
      "Visualizer's TerrainParser::TerrainObject (by RTTI) and edterrainGraphics41.dll %p-%p)",
      reinterpret_cast<void*>(g_staticLo), reinterpret_cast<void*>(g_staticHi));
  return true;
}

void ResetCaches() {
  g_module = nullptr;  // the next parse adopts its module again
  std::lock_guard<std::mutex> lock(g_lock);
  for (Slot& s : g_slot) {
    s.tag = Tag{};
    s.plans[0] = s.plans[1] = Plan{};
  }
}

void ReleaseTextures() {
  std::lock_guard<std::mutex> lock(g_lock);
  for (Slot& s : g_slot) {
    if (s.tex) s.tex->Release();
    s.tex = nullptr;
    s.desc = {};
    s.tag = Tag{};
  }
}

bool Quiet(int ms) {
  for (int t = 0; t < ms; t += 5) {
    if (g_insideParse.load() == 0 && g_insideExec.load() == 0) return true;
    Sleep(5);
  }
  return false;
}

// Config: on with the given parameters (installs on first use; false = not
// now, retried), or off (pass-through; the textures go once nothing runs).
bool Apply(bool on, uint32_t mask, uint32_t maxAge, uint32_t marginPct, uint32_t verifyEvery) {
  g_mask = mask & 0xf;
  g_maxAge = (std::max)(1u, (std::min)(64u, maxAge));
  g_marginPm = (std::min)(250u, marginPct * 10);
  g_verifyEvery = verifyEvery;
  if (!on) {
    if (g_on.exchange(false)) {
      ResetCaches();
      Sleep(50);
      if (Quiet(500)) ReleaseTextures();
      Log("cascade cache: off");
    }
    return true;
  }
  if (g_disabled.load()) {
    // f7 vram-engine: latched off after a fault, the cache copies (33.5 MB per cascade at 4096^2 D16) are never read
    // again: freed once nothing runs inside the hooks (entries after this see g_disabled and pass through).
    bool held = false;
    {
      std::lock_guard<std::mutex> lock(g_lock);
      for (const Slot& s : g_slot) held = held || s.tex;
    }
    if (held && Quiet(5)) {
      ReleaseTextures();
      Log("cascade cache: latched off: its cache textures released");
    }
    return true;
  }
  if (!Install()) return false;
  if (!g_on.exchange(true)) {
    ResetCaches();
    Log("cascade cache: on (mask 0x%x, max age %u frames, margin %.1f %% per side, verify every %u reuse)",
        g_mask.load(), g_maxAge.load(), g_marginPm.load() / 10.0, g_verifyEvery.load());
  }
  return true;
}

// [Shadows] CascadeCacheNear, live: read at every decision, so a switch needs no new capture.
void SetNear(bool on) {
  if (g_near.exchange(on) != on)
    Log("cascade cache: near form %s", on ? "on (not exact: shadows of trees in the wind and of turning or swinging parts of the "
                                            "scenery can be up to MaxAge frames old)"
                                          : "off (the light view must be bitwise equal)");
}

void OnMissionEvent() { g_missionGen.fetch_add(1); }

// The light-view diagnostic's line (worker, every [RtMeasure] LogSec while LightDiag is on), one per cascade with
// refusals: then the counters start again. block: [RtMeasure] Block.
std::string LightDiagLine(int k, const LightDiagStats& s, double sec, int block) {
  char b[640];
  const double n = s.n ? double(s.n) : 1.0;
  const uint64_t tr = s.tracksPlus + s.tracksMinus + s.tracksNot;
  snprintf(b, sizeof(b),
           "cascade light diag %.1f s block=%d CascadeShadowPass%d: light-moved refusals=%llu | rotation changed=%llu "
           "(%.1f %%) translation only=%llu column3=%llu bitwise-equal=%llu | max rotation delta=%.3g max translation "
           "delta=%.4g m mean |dt|=%.4g m mean |d anchor|=%.4g m | translation tracks camera: +%llu -%llu no=%llu of "
           "%llu (anchor still %llu, worst residual %.4g m)",
           sec, block, k, (unsigned long long)s.n, (unsigned long long)s.rot, 100.0 * s.rot / n,
           (unsigned long long)s.transOnly, (unsigned long long)s.col3, (unsigned long long)s.none, s.maxRot,
           s.maxTrans, s.sumTrans / n, s.sumAnchor / n, (unsigned long long)s.tracksPlus,
           (unsigned long long)s.tracksMinus, (unsigned long long)s.tracksNot, (unsigned long long)tr,
           (unsigned long long)s.anchorStill, s.maxResid);
  return b;
}
// The histogram line (v2) after each diag line: per refusal, largest rotation / translation change in ULP and size.
std::string LightHistLine(int k, const LightDiagStats& s, double sec, int block) {
  std::string o;
  char b[96];
  snprintf(b, sizeof(b), "cascade light hist %.1f s block=%d CascadeShadowPass%d: refusals=%llu", sec, block, k,
           (unsigned long long)s.n);
  o = b;
  auto put = [&](const char* title, const uint64_t* h, const char* const* names, int n) {
    o += " | ";
    o += title;
    for (int j = 0; j < n; ++j) {
      snprintf(b, sizeof(b), " %s:%llu", names[j], (unsigned long long)h[j]);
      o += b;
    }
  };
  put("rot_ulp", s.rotUlp, kUlpName, kUlpB);
  put("rot_abs", s.rotAbs, kRotAbsName, kRotAbsB);
  put("trans_ulp", s.trUlp, kUlpName, kUlpB);
  put("trans_abs_m", s.trAbs, kTrAbsName, kTrAbsB);
  return o;
}
// The step line (v2): frame-to-frame changes of the light view's rotation over every parse, steps above kStepRot and
// the seconds between consecutive steps.
std::string LightStepLine(int k, const LightSteps& s, double sec, int block) {
  std::string o;
  char b[256];
  snprintf(b, sizeof(b),
           "cascade light steps %.1f s block=%d CascadeShadowPass%d: parses=%llu f2f rot changed=%llu steps=%llu "
           "(> %.0e) max step=%.3g mean step=%.3g | f2f_rot_ulp",
           sec, block, k, (unsigned long long)s.parses, (unsigned long long)s.changed, (unsigned long long)s.steps,
           kStepRot, s.maxStep, s.steps ? s.sumStep / s.steps : 0.0);
  o = b;
  for (int j = 0; j < kUlpB; ++j) {
    snprintf(b, sizeof(b), " %s:%llu", kUlpName[j], (unsigned long long)s.f2fUlp[j]);
    o += b;
  }
  snprintf(b, sizeof(b), " | interval_s n=%llu min=%.2f mean=%.2f max=%.2f", (unsigned long long)s.ivN, s.ivMin,
           s.ivN ? s.ivSum / s.ivN : 0.0, s.ivMax);
  o += b;
  for (int j = 0; j < kIvB; ++j) {
    snprintf(b, sizeof(b), " %s:%llu", kIvName[j], (unsigned long long)s.iv[j]);
    o += b;
  }
  return o;
}
void LightDiagTick(bool on, int logSec, int block) {
  static ULONGLONG t0 = 0;
  static int lastBlock = 0;
  const ULONGLONG now = GetTickCount64();
  const bool was = g_lightDiag.exchange(on);
  if (on && (!was || block != lastBlock)) {
    std::lock_guard<std::mutex> lock(g_diagLock);
    for (auto& s : g_diag) s = LightDiagStats{};
    for (auto& s : g_steps) s = LightSteps{};
    t0 = now;
    lastBlock = block;
    return;
  }
  if (!on || now - t0 < static_cast<ULONGLONG>((std::max)(2, logSec)) * 1000) return;
  LightDiagStats copy[4];
  LightSteps steps[4];
  {
    std::lock_guard<std::mutex> lock(g_diagLock);
    for (int k = 0; k < 4; ++k) {
      copy[k] = g_diag[k], g_diag[k] = LightDiagStats{};
      steps[k] = g_steps[k];
      g_steps[k].ClearWindow();
    }
  }
  const double sec = (now - t0) / 1000.0;
  t0 = now;
  bool any = false;
  for (int k = 0; k < 4; ++k) {
    if (copy[k].n) {
      any = true;
      Log("%s", LightDiagLine(k, copy[k], sec, block).c_str());
      Log("%s", LightHistLine(k, copy[k], sec, block).c_str());
    }
    if (steps[k].parses) Log("%s", LightStepLine(k, steps[k], sec, block).c_str());
  }
  if (!any) Log("cascade light diag %.1f s block=%d: no light-moved refusal (cache %s)", sec, block,
                g_on.load() ? "on" : "off");
}

void LogCounters(const char* when) {
  Log("cascade cache counters (%s): state %d%s, parses %llu in %llu frames, matrix writes %llu, bad proj %llu, faults "
      "%llu",
      when, g_state.load(), g_disabled.load() ? " (latched off)" : "", (unsigned long long)g_st.parses.load(),
      (unsigned long long)g_st.frames.load(), (unsigned long long)g_st.smWrite.load(),
      (unsigned long long)g_st.badProj.load(), (unsigned long long)g_st.readFault.load());
  for (int k = 0; k < 4; ++k) {
    const uint64_t rf = g_st.planRefresh[k].load(), ru = g_st.planReuse[k].load();
    if (!rf && !ru) continue;
    char why[256];
    int n = 0;
    why[0] = 0;
    for (int r = 1; r < kReasons; ++r)
      if (uint64_t v = g_st.reason[k][r].load())
        n += snprintf(why + n, sizeof(why) - n, "%s%s %llu", n ? ", " : "", kReasonName[r], (unsigned long long)v);
    Log("  CascadeShadowPass%d: %llu reuse, %llu refresh (%.1f %% reused; refresh reasons: %s)", k,
        (unsigned long long)ru, (unsigned long long)rf, 100.0 * ru / double(ru + rf), n ? why : "-");
    if (const uint64_t h = g_st.sunHeld[k].load())
      Log("  near form, CascadeShadowPass%d: %llu of the reuses kept the capture's sun (largest shift so far %.5f texel, limit "
          "%.5f)",
          k, (unsigned long long)h, g_st.sunMaxTexels.load(), kSunTexels);
  }
  Log("  passes %llu: captured %llu, restored %llu, restore fallback %llu, reuse without capture %llu, no plan %llu, no "
      "vector %llu, snap failures %llu",
      (unsigned long long)g_st.passes.load(), (unsigned long long)g_st.captured.load(),
      (unsigned long long)g_st.restored.load(), (unsigned long long)g_st.restoreFallback.load(),
      (unsigned long long)g_st.reuseMiss.load(), (unsigned long long)g_st.noPlan.load(),
      (unsigned long long)g_st.noVec.load(), (unsigned long long)g_st.snapFail.load());
  Log("  items: static %llu, dynamic %llu (NGModel casters %llu, other classes %llu), passes without a static item %llu; "
      "proj offset in the pass context %d",
      (unsigned long long)g_st.staticItems.load(), (unsigned long long)g_st.dynamicItems.load(),
      (unsigned long long)g_st.smrItems.load(), (unsigned long long)g_st.otherItems.load(),
      (unsigned long long)g_st.noStaticPasses.load(), g_projOff.load());
  {
    std::lock_guard<std::mutex> lock(g_seenLock);
    for (const SeenClass& s : g_seen) {
      HMODULE m = nullptr;
      wchar_t name[MAX_PATH] = L"?";
      if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                             static_cast<LPCWSTR>(s.vt), &m) &&
          m) {
        GetModuleFileNameW(m, name, MAX_PATH);
      }
      const wchar_t* slash = wcsrchr(name, L'\\');
      Log("  item class %ls+0x%llx: %s, %llu seen", slash ? slash + 1 : name,
          (unsigned long long)(reinterpret_cast<uintptr_t>(s.vt) - reinterpret_cast<uintptr_t>(m)),
          s.isStatic ? "static (cached)" : "dynamic (every frame)", (unsigned long long)s.n);
    }
  }
  if (g_st.otherModule.load()) Log("  parses of another cascade set left to DCS: %llu", (unsigned long long)g_st.otherModule.load());
  if (g_st.verifySkipped.load())
    Log("  verify skipped %llu times (shadow batching or the shadow recorder is on)",
        (unsigned long long)g_st.verifySkipped.load());
  if (g_st.verifyPasses.load() || g_st.verifyErrors.load()) {
    uint32_t bits = g_st.verifyMaxDiffBits.load();
    float md;
    memcpy(&md, &bits, 4);
    Log("  verify: %llu reuse passes compared with a full redraw, %llu of %llu texels differ (largest depth difference "
        "%.3g), %llu errors",
        (unsigned long long)g_st.verifyPasses.load(), (unsigned long long)g_st.verifyBad.load(),
        (unsigned long long)g_st.verifyTexels.load(), md, (unsigned long long)g_st.verifyErrors.load());
  }
}

// Suite: GPU timing OFF / ON / OFF / ON / OFF (5 s each) with the configured
// parameters, then the configured state back.
void TimingPhase(bool cfgOn, uint32_t mask, uint32_t maxAge, uint32_t marginPct, std::atomic<uint64_t>& frameCounter) {
  for (int i = 0; i < 5; ++i) {
    const bool on = (i & 1) != 0;
    if (!Apply(on, mask ? mask : 0xc, maxAge, marginPct, 0) && on) {
      Log("  cascade cache: not installed (GraphicsCore not ready or another build); phase skipped");
      break;
    }
    Sleep(1500);
    Log("  cascade cache timing run %d: %s", i + 1, on ? "ON (far cascades cached)" : "OFF (stock)");
    gpt::Measure(5000, frameCounter);
    if (on) LogCounters("timing run");
  }
  Apply(cfgOn, mask, maxAge, marginPct, g_verifyEvery.load());
}

void Shutdown() {
  g_on = false;
  if (g_state.load() != 1) return;
  shadowpass::ExecFn me = &Exec;
  shadowpass::g_inner.compare_exchange_strong(me, nullptr);
  if (g_parseSlot) {
    UnhookSlot(g_parseSlot, reinterpret_cast<void*>(g_parseOrig));
    g_parseSlot = nullptr;
  }
  if (Quiet(2000)) {
    ReleaseTextures();
    if (g_ctx) g_ctx->Release();
    g_ctx = nullptr;
  }
  g_state = 0;
}

}  // namespace cascache
