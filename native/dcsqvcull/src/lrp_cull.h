// Left + right periphery in one pass, stream S5: ONE collect for the pair (artifacts\audit-2026-12-09\lr-periphery\
// PLAN.md). The paired build draws the left and the right periphery's world with one draw per object (single-pass
// stereo, S1/S6/S9), so the object lists must hold everything either eye sees, and the right view's own lists must not
// be drawn a second time. At collect time (views.inc Prepare, the hook line next to TvPatch):
//   - the left periphery's PAIRED collections (shading models in g_pairModels, default none; never 0) cull with the
//     UNION volume of the two periphery views: its plane block contains both frusta (exact: the facets of hull(L u R)
//     taken from L's and R's own planes, which for the parallel views DCS uses is L u R itself from the overlap depth
//     ~IPD/2 on, so nothing outside both is collected; canted views: the enclosing pyramid, a measured superset);
//   - its exclusion volume (QvCull's focus core, R3) is the INTERSECTION of the two eyes' cores (an object is left out
//     only when it is inside both focus cores): the four side planes of each core, eight planes (near / far are
//     dropped: what they cut is clipped by the views' own near / far planes anyway);
//   - with kSkipRight the right periphery's paired collections get the NULL volume (R's own planes with the near plane
//     pushed 1e9 m past the far plane): Scene.dll collects no object for them. Its pyramid (+0x1b0) is kept byte for byte, so
//     the right view's terrain parse is DCS's own; without kSkipRight the right view is left entirely to DCS / R3;
//   - both views' UNPAIRED collections keep DCS's volume with R3's own exclusion, exactly as the loop after the hook
//     would have built it (the hook returns the left view's index and the loop skips it, as it skips TvPatch's view);
// Refusal = stock: any view that does not decode, a volume shared with another view, DCS's own exclusion list, too few
// patch slots, the debug hole or a union that does not build leave every collection as DCS / R3 have it (counted per
// reason). Nothing is dropped: the null volume is only ever set together with the union on the left view.
//
// Zone check (edterrainGraphics41 visitor +0x6eae0, range +0x6e050..+0x72f7f, decoder +0x61050, zone check
// +0x6ef35): never patched, hooked, timed, cached, skipped or fed different inputs here. Both views' pyramids (+0x1b0,
// what the terrain parse rebuilds its planes from) are DCS's byte for byte, and the collections of shading model 0 (the
// main pass: the terrain object is one of its items) are never paired: g_pairModels with bit 0 is refused (kRModels),
// so the terrain object of each view is collected with that view's own volume (R3's, as without this file). The terrain
// stays per eye. (A "kTerrain" mode that widened the left view's pyramid and the GPU chain's planes to the union was
// removed on 2026-12-10: it fed the left view's visit a different frustum.)
//
// Off by default: g_on false = OnCollect returns -1 before reading anything (the collect is byte for byte the old one).
// The switches are written by S9's wiring from S6's ini keys; this file owns no key.
// Included from views.inc before Prepare (uses ViewInfo, Patch, Frustum, AcquireVolume, BuildExclusionBlock, ...).
#pragma once

namespace lrpcull {

// ---------------------------------------------------------------------------
// Switches (S9's wiring writes them; default: off)
// ---------------------------------------------------------------------------
constexpr uint32_t kSkipRight = 1;  // the right periphery's paired collections get the null volume
constexpr uint32_t kFlagsKnown = kSkipRight;  // any other bit is ignored
constexpr uint64_t kTerrainModels = 1;        // shading model 0: its collection holds the terrain object (never paired)
std::atomic<bool> g_on{false};
std::atomic<uint32_t> g_flags{kSkipRight};
std::atomic<uint64_t> g_pairModels{0};  // bit m: collections of shading model m (1..63) are paired; bit 0 refused

// ---------------------------------------------------------------------------
// Counters (status line / tests)
// ---------------------------------------------------------------------------
enum Refusal {
  kRViews,     // not exactly two periphery views, or one without a volume / frustum
  kRShared,    // a periphery volume shared with another view (or L's = R's)
  kRDcsExcl,   // DCS's own exclusion list on a periphery volume
  kRUnion,     // the union did not build (no far plane, degenerate apex, depth <= 0)
  kRSlots,     // not enough patch slots for every collection of the two views
  kRHole,      // [Debug] hole: the loop's focus-view mode is not replicated
  kRModels,    // no model in g_pairModels, or bit 0 (the main pass: holds the terrain object) in it
  kRAlloc,     // AcquireVolume failed
  kRCount
};
std::atomic<uint64_t> g_refused[kRCount] = {};
std::atomic<uint64_t> g_collects{0}, g_exact{0}, g_hull{0}, g_pairedL{0}, g_nulledR{0}, g_unpairedExcl{0},
    g_pairExcl{0}, g_pairNoExcl{0};
std::atomic<double> g_lastExcessDeg{0.0};  // enclosing-pyramid fallback: largest angle a side plane stands off hull(L u R)

// ---------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------
// The 8 corners of a decoded frustum: near (0..3) and far (4..7) in the decoded corners' winding order.
bool Verts(const Frustum& f, Vec3 v[8]) {
  if (!f.valid || !f.hasFar) return false;
  for (int i = 0; i < 4; ++i) {
    const Vec3 c = f.corners[i];  // direction at unit depth along forward
    const double dn = Dot(f.nearP.n, c), df = Dot(f.farP.n, c);
    if (std::fabs(dn) < 1e-12 || std::fabs(df) < 1e-12) return false;
    const double tn = -(Dot(f.nearP.n, f.apex) + f.nearP.d) / dn, tf = -(Dot(f.farP.n, f.apex) + f.farP.d) / df;
    if (!(tn > 0) || !(tf > tn) || !std::isfinite(tf)) return false;
    v[i] = f.apex + c * tn;
    v[4 + i] = f.apex + c * tf;
  }
  return true;
}

// The six planes of a decoded frustum: near, far, 4 sides (unit, inward).
void Planes6(const Frustum& f, Plane p[6]) {
  p[0] = f.nearP, p[1] = f.farP;
  for (int i = 0; i < 4; ++i) p[2 + i] = f.sides[i];
}

inline double Eval(const Plane& p, Vec3 q) { return Dot(p.n, q) + p.d; }

struct Union {
  bool ok = false, exact = false;
  int n = 0;
  Plane planes[6];  // the plane block: near, far, 4 sides (unit, inward)
  // The enclosing pyramid (+0x1b0): apex, axis, corner directions at unit depth along fwd (quadrants: -r-u, +r-u,
  // +r+u, -r+u), near / far depths along fwd.
  Vec3 apex{}, fwd{}, rt{}, up{};
  Vec3 dir[4]{};
  double nearD = 0, farD = 0;
  double excessDeg = 0;  // pyramid fallback only
};

// Enclosing pyramid of the 16 corners, apex where the two outer side planes would meet (parallel views: exactly on
// both), sides through the apex and the extreme corners. Every corner is inside (min / max over them), so the convex
// hull of L u R is too.
bool EnclosingPyramid(const Frustum& L, const Frustum& R, const Vec3 vl[8], const Vec3 vr[8], Union& u) {
  Vec3 fwd = L.forward + R.forward;
  if (Len(fwd) < 1e-9) return false;
  fwd = Normalize(fwd);
  Vec3 d = R.apex - L.apex;
  d = d - fwd * Dot(d, fwd);
  const double ipd = Len(d);
  Vec3 rt;
  if (ipd > 1e-5) {
    rt = d * (1.0 / ipd);
  } else {  // one apex: the image's horizontal from L's corners (0 -> 1 is an edge; take the longer of two edges)
    Vec3 e0 = L.corners[1] - L.corners[0], e1 = L.corners[2] - L.corners[1];
    Vec3 e = Len(e0) > Len(e1) ? e0 : e1;
    e = e - fwd * Dot(e, fwd);
    if (Len(e) < 1e-9) return false;
    rt = Normalize(e);
  }
  const Vec3 up = Cross(rt, fwd) * -1.0;  // rt x up = fwd ... any right-handed choice; quadrants follow it
  // Outer slopes: how far L reaches to -rt and R to +rt per unit depth (from their own apexes).
  double sL = -1e30, sR = -1e30;
  for (int i = 0; i < 4; ++i) {
    sL = (std::max)(sL, -Dot(L.corners[i], rt) / (std::max)(1e-9, Dot(L.corners[i], fwd)));
    sR = (std::max)(sR, Dot(R.corners[i], rt) / (std::max)(1e-9, Dot(R.corners[i], fwd)));
  }
  Vec3 A = L.apex;
  if (ipd > 1e-5 && sL + sR > 1e-6) {
    const double t = ipd / (sL + sR);
    A = L.apex + rt * (sL * t) - fwd * t;
  } else {
    A = (L.apex + R.apex) * 0.5;
  }
  double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30, z0 = 1e30, z1 = -1e30;
  for (int k = 0; k < 16; ++k) {
    const Vec3 q = (k < 8 ? vl[k] : vr[k - 8]) - A;
    const double z = Dot(q, fwd);
    if (!(z > 1e-6)) return false;
    const double x = Dot(q, rt) / z, y = Dot(q, up) / z;
    x0 = (std::min)(x0, x), x1 = (std::max)(x1, x), y0 = (std::min)(y0, y), y1 = (std::max)(y1, y);
    z0 = (std::min)(z0, z), z1 = (std::max)(z1, z);
  }
  u.apex = A, u.fwd = fwd, u.rt = rt, u.up = up;
  u.dir[0] = fwd + rt * x0 + up * y0;
  u.dir[1] = fwd + rt * x1 + up * y0;
  u.dir[2] = fwd + rt * x1 + up * y1;
  u.dir[3] = fwd + rt * x0 + up * y1;
  u.nearD = z0, u.farD = z1;
  return std::isfinite(x0 + x1 + y0 + y1 + z0 + z1);
}

// The pyramid as a plane block's planes: near, far, 4 sides through the apex (unit, inward).
void PyramidPlanes(const Union& u, Plane p[6]) {
  p[0] = Plane{u.fwd, -(Dot(u.fwd, u.apex) + u.nearD)};
  p[1] = Plane{u.fwd * -1.0, Dot(u.fwd, u.apex) + u.farD};
  const Vec3 c = (u.dir[0] + u.dir[1] + u.dir[2] + u.dir[3]) * 0.25;
  for (int k = 0; k < 4; ++k) {
    Vec3 n = Normalize(Cross(u.dir[k], u.dir[(k + 1) & 3]));
    if (Dot(n, c) < 0) n = n * -1.0;
    p[2 + k] = Plane{n, -Dot(n, u.apex)};
  }
}

// The union of two decoded frusta. Exact when the planes of L and R that hold every corner of the other view make up a
// frustum (near, far, 4 sides) on their own: that is hull(L u R), which for DCS's parallel periphery views is L u R
// beyond the depth where the two overlap. Otherwise the enclosing pyramid (a superset, excessDeg says by how much).
bool BuildUnion(const Frustum& L, const Frustum& R, Union& u) {
  u = Union{};
  Vec3 vl[8], vr[8];
  if (!Verts(L, vl) || !Verts(R, vr)) return false;
  if (!EnclosingPyramid(L, R, vl, vr, u)) return false;
  // Tolerance for "holds the other's corners": 1e-9 of the far depth (corners on a shared plane differ by rounding).
  double scale = 1.0;
  for (int k = 0; k < 8; ++k) scale = (std::max)(scale, (std::max)(Len(vl[k] - L.apex), Len(vr[k] - R.apex)));
  const double tol = 1e-9 * scale;
  Plane cand[12], keep[12];
  Planes6(L, cand);
  Planes6(R, cand + 6);
  int nk = 0;
  for (int i = 0; i < 12; ++i) {
    const Vec3* other = i < 6 ? vr : vl;
    double worst = 0;
    for (int k = 0; k < 8; ++k) worst = (std::min)(worst, Eval(cand[i], other[k]));
    if (worst < -tol) continue;
    Plane p = cand[i];
    p.d -= worst;  // relaxed by the rounding it missed by: holds both exactly
    bool dup = false;
    for (int j = 0; j < nk; ++j)
      if (Dot(keep[j].n, p.n) > 1.0 - 1e-12) {  // the same plane from both views: keep the tighter (both hold both)
        if (p.d < keep[j].d) keep[j] = p;
        dup = true;
        break;
      }
    if (!dup) keep[nk++] = p;
  }
  if (nk == 6) {
    uint8_t block[kPlaneBlockSize];
    memset(block, 0, sizeof(block));
    for (int i = 0; i < 6; ++i) WritePlane(block, i, keep[i]);
    *reinterpret_cast<int32_t*>(block + kPlaneCount) = 6;
    const Frustum f = DecodeFrustum(block);
    if (f.valid) {
      Planes6(f, u.planes);  // DCS's order: near, far, sides
      u.n = 6;
      u.exact = true;
      u.ok = true;
      return true;
    }
  }
  // Fallback: the pyramid's own planes. Excess: the largest angle between a pyramid side and the nearest side plane of
  // L or R that holds the other view (0 when a side lies on one).
  PyramidPlanes(u, u.planes);
  u.n = 6;
  double ex = 0;
  for (int k = 2; k < 6; ++k) {
    double best = 0;
    for (int i = 0; i < 12; ++i) best = (std::max)(best, Dot(u.planes[k].n, cand[i].n));
    ex = (std::max)(ex, std::acos(Clamp(best, -1.0, 1.0)) * 57.29577951308232);
  }
  u.excessDeg = ex;
  u.ok = true;
  return true;
}

// Is q inside every plane (n.q + d >= -tol)?
bool InsidePlanes(const Plane* p, int n, Vec3 q, double tol) {
  for (int i = 0; i < n; ++i)
    if (Eval(p[i], q) < -tol) return false;
  return true;
}

// The intersection of the two eyes' focus cores (QvCull's exclusion, BuildExclusionBlock with `keep`): the four side
// planes of each (near / far dropped: what they would cut lies before the views' near or past their far plane, where
// nothing is drawn). An object fully inside it is inside both eyes' opaque focus core: hidden in both peripheries.
void IntersectionExclusion(uint8_t* block, const Frustum& fl, const Frustum& fr, double keep) {
  uint8_t a[kPlaneBlockSize], b[kPlaneBlockSize];
  BuildExclusionBlock(a, fl, keep);
  BuildExclusionBlock(b, fr, keep);
  memset(block, 0, kPlaneBlockSize);
  const int fa = fl.hasFar ? 2 : 1, fb = fr.hasFar ? 2 : 1;  // the sides follow near (and far)
  for (int i = 0; i < 4; ++i) memcpy(block + i * kPlaneStride, a + (fa + i) * kPlaneStride, kPlaneStride);
  for (int i = 0; i < 4; ++i) memcpy(block + (4 + i) * kPlaneStride, b + (fb + i) * kPlaneStride, kPlaneStride);
  *reinterpret_cast<int32_t*>(block + kPlaneCount) = 8;
  *reinterpret_cast<int32_t*>(block + kPlaneExtraCount) = 0;
}

// ---------------------------------------------------------------------------
// The collect hook (views.inc Prepare; render thread)
// ---------------------------------------------------------------------------
// Returns the left periphery's view index when it engaged (Prepare's exclusion loop then leaves that view alone, as it
// does TvPatch's), -1 when off or refused (every collection as it was).
int OnCollect(uint32_t count, uint8_t* infos, Patch* patches, size_t maxPatches, int* patchedOut,
              const std::vector<ViewInfo>& views, bool hold) {
  if (!g_on.load(std::memory_order_relaxed)) return -1;
  if (g_faulted.load() || g_perceptionOnly.load(std::memory_order_relaxed)) return -1;  // engine off: DCS's volumes
  g_collects.fetch_add(1, std::memory_order_relaxed);
  auto refuse = [](Refusal r) {
    g_refused[r].fetch_add(1, std::memory_order_relaxed);
    return -1;
  };
  const uint64_t models = g_pairModels.load(std::memory_order_relaxed);
  if (!models || (models & kTerrainModels)) return refuse(kRModels);  // the terrain stays per eye with DCS's inputs
  if (g_debugHole.load()) return refuse(kRHole);
  const ViewInfo* p[2] = {};
  int np = 0;
  for (const ViewInfo& v : views)
    if (v.role == 1 && np < 2) p[np++] = &v;
  if (np != 2 || !p[0]->fr.valid || !p[1]->fr.valid) return refuse(kRViews);
  const ViewInfo &L = *p[0], &R = *p[1];  // collect order = HMD order: left, right (TvPatch, w1cam)
  auto volAt = [&](uint32_t i) { return *reinterpret_cast<uint8_t**>(infos + i * kCollectionInfoStride + kCiClipVolume); };
  uint8_t* srcL = volAt(L.index);
  uint8_t* srcR = volAt(R.index);
  if (!srcL || !srcR) return refuse(kRViews);
  if (srcL == srcR) return refuse(kRShared);
  for (const ViewInfo& o : views)
    if (o.index != L.index && o.index != R.index && (volAt(o.index) == srcL || volAt(o.index) == srcR))
      return refuse(kRShared);
  if (*reinterpret_cast<const uint64_t*>(srcL + kVolExclSize) != 0 || *reinterpret_cast<const uint64_t*>(srcR + kVolExclSize) != 0)
    return refuse(kRDcsExcl);
  int need = 0;
  for (uint32_t i = 0; i < count; ++i)
    if (volAt(i) == srcL || volAt(i) == srcR) ++need;
  if (static_cast<size_t>(*patchedOut) + need > maxPatches) return refuse(kRSlots);
  Union u;
  if (!BuildUnion(L.fr, R.fr, u)) return refuse(kRUnion);
  const uint32_t flags = g_flags.load(std::memory_order_relaxed) & kFlagsKnown;
  const bool skipR = (flags & kSkipRight) != 0;

  // QvCull's exclusion, under the conditions of Prepare's loop (which this view's collections no longer reach).
  const double keep = EffectiveKeep();
  const bool exclOn = g_enabled.load() && !g_faulted.load() && !g_perceptionOnly.load(std::memory_order_relaxed) &&
                      !hold && keep > 0.0;
  const Frustum* fL = exclOn && L.partner >= 0 && views[L.partner].fr.valid ? &views[L.partner].fr : nullptr;
  const Frustum* fR = exclOn && R.partner >= 0 && views[R.partner].fr.valid ? &views[R.partner].fr : nullptr;

  // Volumes (keys apart from R3's (tag << 8 | index) and TvPatch's 0xE...).
  const uint64_t tagL = *reinterpret_cast<const uint32_t*>(infos + L.index * kCollectionInfoStride + kCiViewportTag);
  const uint64_t tagR = *reinterpret_cast<const uint32_t*>(infos + R.index * kCollectionInfoStride + kCiViewportTag);
  uint8_t* uni = AcquireVolume(0xD100000000000000ull ^ (tagL << 8) ^ static_cast<uint64_t>(L.index));
  uint8_t* nul = skipR ? AcquireVolume(0xD200000000000000ull ^ (tagR << 8) ^ static_cast<uint64_t>(R.index)) : nullptr;
  uint8_t* exL = fL ? AcquireVolume(0xD300000000000000ull ^ (tagL << 8) ^ static_cast<uint64_t>(L.index)) : nullptr;
  uint8_t* exR = skipR && fR ? AcquireVolume(0xD400000000000000ull ^ (tagR << 8) ^ static_cast<uint64_t>(R.index)) : nullptr;
  if (!uni || (skipR && !nul) || (fL && !exL) || (skipR && fR && !exR)) return refuse(kRAlloc);

  // The union: L's volume (its pyramid byte for byte) with the union's plane block, the intersection exclusion.
  memcpy(uni, srcL, kVolExclPtr);
  {
    uint8_t block[kPlaneBlockSize];
    memset(block, 0, sizeof(block));
    for (int i = 0; i < u.n; ++i) WritePlane(block, i, u.planes[i]);
    *reinterpret_cast<int32_t*>(block + kPlaneCount) = u.n;
    *reinterpret_cast<int32_t*>(block + kPlaneExtraCount) = 0;
    memcpy(uni, block, kPlaneBlockSize);
  }
  *reinterpret_cast<uint8_t**>(uni + kVolExclPtr) = uni + kVolExclInline;
  *reinterpret_cast<uint64_t*>(uni + kVolExclCap) = kVolExclInlineCap;
  *reinterpret_cast<uint64_t*>(uni + kVolExclSize) = 0;
  if (fL && fR) {
    IntersectionExclusion(uni + kVolExclInline, *fL, *fR, keep);
    *reinterpret_cast<uint64_t*>(uni + kVolExclSize) = 1;
    g_pairExcl.fetch_add(1, std::memory_order_relaxed);
  } else {
    g_pairNoExcl.fetch_add(1, std::memory_order_relaxed);
  }
  // The null volume: R's with its near plane pushed 1e9 m past its far plane (no object passes); pyramid untouched.
  if (nul) {
    memcpy(nul, srcR, kVolExclPtr);
    *reinterpret_cast<uint8_t**>(nul + kVolExclPtr) = nul + kVolExclInline;
    *reinterpret_cast<uint64_t*>(nul + kVolExclCap) = kVolExclInlineCap;
    *reinterpret_cast<uint64_t*>(nul + kVolExclSize) = 0;
    const Frustum& f = R.fr;
    const double farDepth = Eval(f.farP, f.apex);  // the far plane's distance in front of the apex
    // 1e9 m past the far plane: a plane-by-plane sphere test passes both only for a radius over 5e8 m.
    WritePlane(nul, 0, Plane{f.forward, -(Dot(f.forward, f.apex) + farDepth + 1e9)});
    for (int i = 1; i < 6; ++i) WritePlane(nul, i, i == 1 ? f.farP : f.sides[i - 2]);
    *reinterpret_cast<int32_t*>(nul + kPlaneCount) = 6;
    *reinterpret_cast<int32_t*>(nul + kPlaneExtraCount) = 0;
  }
  // The unpaired collections: R3's own exclusion volume, as Prepare's loop builds it (DCS's list is empty: checked).
  if (exL) {
    uint8_t b[kPlaneBlockSize];
    BuildExclusionBlock(b, *fL, keep);
    MakeVolumeWithExclusion(exL, srcL, b);
  }
  if (exR) {
    uint8_t b[kPlaneBlockSize];
    BuildExclusionBlock(b, *fR, keep);
    MakeVolumeWithExclusion(exR, srcR, b);
  }

  int& n = *patchedOut;
  for (uint32_t i = 0; i < count; ++i) {
    uint8_t* ci = infos + i * kCollectionInfoStride;
    uint8_t*& slot = *reinterpret_cast<uint8_t**>(ci + kCiClipVolume);
    const uint16_t sm = *reinterpret_cast<const uint16_t*>(ci + kCiShadingModel);
    const bool paired = sm < 64 && ((models >> sm) & 1);
    uint8_t* to = nullptr;
    if (slot == srcL) {
      to = paired ? uni : exL;
      if (paired) g_pairedL.fetch_add(1, std::memory_order_relaxed);
    } else if (slot == srcR && skipR) {
      to = paired ? nul : exR;
      if (paired) g_nulledR.fetch_add(1, std::memory_order_relaxed);
    }
    if (!to) continue;
    if (!paired) g_unpairedExcl.fetch_add(1, std::memory_order_relaxed);
    patches[n].slot = ci + kCiClipVolume;
    patches[n].original = slot;
    slot = to;
    ++n;
  }
  (u.exact ? g_exact : g_hull).fetch_add(1, std::memory_order_relaxed);
  if (!u.exact) g_lastExcessDeg = u.excessDeg;
  return L.index;
}

// ---------------------------------------------------------------------------
// The LOD check (S9's census half): "LOD differs < 0.01 % of instances"
// ---------------------------------------------------------------------------
// The pairing draws every instance once for both eyes with the LOD the left view's chain selected; stock draws the
// right eye with its own. Given each instance list of one stock frame as (instance key, LOD) sorted by key, for the
// left and the right periphery: of the instances in both lists, how many carry another LOD.
struct LodCount {
  uint64_t both = 0, differ = 0, onlyL = 0, onlyR = 0;
  double Share() const { return both ? static_cast<double>(differ) / static_cast<double>(both) : 0.0; }
};
LodCount CompareLod(const uint64_t* keyL, const uint8_t* lodL, size_t nL, const uint64_t* keyR, const uint8_t* lodR,
                    size_t nR) {
  LodCount c;
  size_t i = 0, j = 0;
  while (i < nL && j < nR) {
    if (keyL[i] < keyR[j]) ++c.onlyL, ++i;
    else if (keyR[j] < keyL[i]) ++c.onlyR, ++j;
    else c.both++, c.differ += lodL[i] != lodR[j] ? 1 : 0, ++i, ++j;
  }
  c.onlyL += nL - i, c.onlyR += nR - j;
  return c;
}
// The same from positions and LOD switch distances (when S9 captures those instead): an instance flips when the two
// eyes' distances straddle one of its type's switch distances.
uint64_t CountDistanceFlips(const double* xyz, const uint16_t* type, size_t n, Vec3 eyeL, Vec3 eyeR,
                            const std::vector<std::vector<double>>& switchDist) {
  uint64_t flips = 0;
  for (size_t k = 0; k < n; ++k) {
    const Vec3 p{xyz[3 * k], xyz[3 * k + 1], xyz[3 * k + 2]};
    const double a = Len(p - eyeL), b = Len(p - eyeR);
    const double lo = (std::min)(a, b), hi = (std::max)(a, b);
    if (type[k] >= switchDist.size()) continue;
    for (double s : switchDist[type[k]])
      if (lo < s && s <= hi) {
        ++flips;
        break;
      }
  }
  return flips;
}

// The status line (S9's worker): one greppable "lr pairing: cull" line.
void LogStatus() {
  if (!g_on.load()) return;
  Log("lr pairing: cull collects %llu exact %llu hull %llu (excess %.3f deg); paired L %llu, R nulled %llu, unpaired "
      "with R3 %llu; pair exclusion %llu / none %llu; refused views %llu shared %llu dcs-excl %llu union %llu slots %llu "
      "hole %llu models %llu alloc %llu",
      (unsigned long long)g_collects.load(), (unsigned long long)g_exact.load(), (unsigned long long)g_hull.load(),
      g_lastExcessDeg.load(), (unsigned long long)g_pairedL.load(), (unsigned long long)g_nulledR.load(),
      (unsigned long long)g_unpairedExcl.load(), (unsigned long long)g_pairExcl.load(),
      (unsigned long long)g_pairNoExcl.load(), (unsigned long long)g_refused[kRViews].load(), (unsigned long long)g_refused[kRShared].load(),
      (unsigned long long)g_refused[kRDcsExcl].load(), (unsigned long long)g_refused[kRUnion].load(),
      (unsigned long long)g_refused[kRSlots].load(), (unsigned long long)g_refused[kRHole].load(),
      (unsigned long long)g_refused[kRModels].load(), (unsigned long long)g_refused[kRAlloc].load());
}

}  // namespace lrpcull
