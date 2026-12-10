// Left + right periphery pairing, stream S5 (src/lrp_cull.h): one collect for the pair.
//   - the union of two fake periphery frusta (DCS's mirrored layout, 64 mm apart): exact (hull of L u R from their own
//     planes), every point and every sphere that touches L or R is inside it, no point outside both is inside it;
//   - canted views (5 degrees out each) and one apex: the enclosing pyramid holds both, its excess is printed;
//   - Prepare on a fake CollectionInfo array with the switch on: L's paired collections cull with the union and the
//     intersection of the two focus cores, R's paired ones with the null volume (R's pyramid byte for byte), both views'
//     unpaired ones with R3's own exclusion, the focus views untouched; the shading model 0 collections (the terrain
//     object's) keep their own eye's volume, both pyramids DCS's; off: nothing changes; every refusal = stock, and
//     g_pairModels with bit 0 (the terrain's collections) is a refusal;
//   - the LOD check's helpers (CompareLod, CountDistanceFlips).
#pragma once

namespace lrpcultest {
using namespace lrpcull;

// The 8 corners' convex combination (s, t on the image, w between near and far): a point inside the frustum.
Vec3 InFrustum(const Vec3 v[8], double s, double t, double w) {
  auto face = [&](int o) {
    return v[o] * ((1 - s) * (1 - t)) + v[o + 1] * (s * (1 - t)) + v[o + 2] * (s * t) + v[o + 3] * ((1 - s) * t);
  };
  return face(0) * (1 - w) + face(4) * w;
}
bool InFr(const Frustum& f, Vec3 q, double tol) {
  Plane p[6];
  Planes6(f, p);
  return InsidePlanes(p, 6, q, tol);
}
// Signed distance outside a frustum (<= 0 inside): the worst plane.
double Outside(const Frustum& f, Vec3 q) {
  Plane p[6];
  Planes6(f, p);
  double w = -1e300;
  for (const Plane& x : p) w = (std::max)(w, -Eval(x, q));
  return w;
}
double OutsideU(const Union& u, Vec3 q) {
  double w = -1e300;
  for (int i = 0; i < u.n; ++i) w = (std::max)(w, -Eval(u.planes[i], q));
  return w;
}

struct Geo {
  int inMissed = 0, sphMissed = 0, outInside = 0, outTested = 0, inU = 0, inUnotLR = 0;
};
// Containment both ways on N random samples. Margin for "outside both": 1e-7 of the distance from the apex.
Geo Sample(const Frustum& L, const Frustum& R, const Union& u, int n, uint32_t seed) {
  Geo g;
  std::mt19937 rng(seed);
  std::uniform_real_distribution<double> U01(0.0, 1.0);
  Vec3 vl[8], vr[8];
  Verts(L, vl), Verts(R, vr);
  for (int i = 0; i < n; ++i) {
    // Inside L or R (depth biased towards the eye: w^4), and a sphere touching that point.
    const Frustum& f = (i & 1) ? R : L;
    const Vec3* v = (i & 1) ? vr : vl;
    const double w = std::pow(U01(rng), 4.0);
    const Vec3 q = InFrustum(v, U01(rng), U01(rng), w);
    if (OutsideU(u, q) > 1e-9 * (1.0 + Len(q - f.apex))) ++g.inMissed;
    // A sphere whose centre is outside f by up to its radius (it still touches f): it must pass the union's test.
    const double r = 0.01 + U01(rng) * 5.0;
    Vec3 dir{U01(rng) - 0.5, U01(rng) - 0.5, U01(rng) - 0.5};
    dir = Normalize(dir);
    const Vec3 c = q + dir * (r * 0.999);
    for (int k = 0; k < u.n; ++k)
      if (Eval(u.planes[k], c) <= -r) {
        ++g.sphMissed;
        break;
      }
  }
  // Points around both views (a box in L's frame, depth -1 m .. far, biased near), outside both by a margin.
  const Vec3 A = (L.apex + R.apex) * 0.5, F = Normalize(L.forward + R.forward);
  Vec3 X = R.apex - L.apex;
  X = Len(X - F * Dot(X, F)) > 1e-6 ? Normalize(X - F * Dot(X, F)) : Normalize(Cross(F, Vec3{0, 1, 0}));
  const Vec3 Y = Cross(F, X);
  const double farZ = Dot(vl[4] - L.apex, L.forward);
  for (int i = 0; i < n; ++i) {
    const double z = -1.0 + std::pow(U01(rng), 4.0) * (farZ + 1.0);
    const double h = 3.0 * std::fabs(z) + 0.2;
    const Vec3 q = A + F * z + X * ((U01(rng) * 2 - 1) * h) + Y * ((U01(rng) * 2 - 1) * h);
    const double m = 1e-7 * (1.0 + std::fabs(z));
    const bool outL = Outside(L, q) > m, outR = Outside(R, q) > m;
    const bool inU = OutsideU(u, q) <= 0;
    if (inU) ++g.inU;
    if (outL && outR) {
      ++g.outTested;
      if (inU) ++g.outInside, ++g.inUnotLR;
    }
  }
  return g;
}

Frustum Decode(const uint8_t* vol) { return DecodeFrustum(vol); }

// A ClippingVolume-like buffer with a 4-corner perspective pyramid at +0x1b0 matching its frustum (what DCS stores).
void AddPyramid(uint8_t* v, Vec3 eye, Vec3 fwd, Vec3 up, double l, double r, double b, double t, double zn, double zf) {
  const Vec3 rr{fwd.y * up.z - fwd.z * up.y, fwd.z * up.x - fwd.x * up.z, fwd.x * up.y - fwd.y * up.x};  // MakeFrustum's right
  v[0x1b0] = 1;
  const double ap[3] = {eye.x, eye.y, eye.z};
  memcpy(v + 0x1b8, ap, sizeof(ap));
  const double nf[2] = {zn, zf};
  memcpy(v + 0x1e8, nf, sizeof(nf));
  const uint32_t n = 4;
  memcpy(v + 0x1f8, &n, 4);
  const double xy[4][2] = {{l, b}, {r, b}, {r, t}, {l, t}};
  for (int k = 0; k < 4; ++k) {
    const Vec3 c = eye + (fwd + rr * xy[k][0] + up * xy[k][1]) * 100.0;
    const double d[3] = {c.x, c.y, c.z};
    memcpy(v + 0x200 + k * 0x18, d, sizeof(d));
  }
}

Vec3 Rot(Vec3 v, Vec3 axis, double deg) {  // Rodrigues
  const double a = deg * 0.017453292519943295, c = std::cos(a), s = std::sin(a);
  axis = Normalize(axis);
  return v * c + Cross(axis, v) * s + axis * (Dot(axis, v) * (1 - c));
}

void Run() {
  printf("-- lr pairing S5: one collect for the pair (union L+R, null right view, terrain per eye, LOD helpers) --\n");
  const Vec3 eye{1000.0, 50.0, -2000.0}, fwd{0, 0, 1}, up{0, 1, 0};
  const Vec3 right{fwd.y * up.z - fwd.z * up.y, fwd.z * up.x - fwd.x * up.z, fwd.x * up.y - fwd.y * up.x};
  const Vec3 eyeR = eye + right * 0.064;
  constexpr int kN = 200000;

  // 1. The union of DCS's parallel periphery pair: exact, contains both, nothing outside both.
  alignas(64) static uint8_t vols[4][0x700];
  MakeFrustum(vols[0], eye, fwd, up, -1.2, 1.0, -1.1, 1.0, 0.05, 20000);
  MakeFrustum(vols[1], eyeR, fwd, up, -1.0, 1.2, -1.1, 1.0, 0.05, 20000);
  MakeFrustum(vols[2], eye, fwd, up, -0.3, 0.3, -0.28, 0.3, 0.05, 20000);
  MakeFrustum(vols[3], eyeR, fwd, up, -0.3, 0.3, -0.28, 0.3, 0.05, 20000);
  AddPyramid(vols[0], eye, fwd, up, -1.2, 1.0, -1.1, 1.0, 0.05, 20000);
  AddPyramid(vols[1], eyeR, fwd, up, -1.0, 1.2, -1.1, 1.0, 0.05, 20000);
  const Frustum fL = Decode(vols[0]), fR = Decode(vols[1]);
  Union u;
  const bool built = BuildUnion(fL, fR, u);
  Check(built && u.exact && u.n == 6, "lr pairing cull: the parallel pair's union is exact (6 planes of L and R)");
  {
    const Geo g = Sample(fL, fR, u, kN, 1);
    printf("     parallel: %d points in L or R missed, %d spheres touching L or R refused, %d of %d points outside both "
           "inside the union\n", g.inMissed, g.sphMissed, g.outInside, g.outTested);
    Check(g.inMissed == 0 && g.sphMissed == 0, "lr pairing cull: the union holds every point and sphere of L and R");
    Check(g.outTested > kN / 4 && g.outInside == 0, "lr pairing cull: nothing outside both views is inside the union");
  }
  // The pyramid encloses both (all 16 corners inside its planes).
  {
    Plane pp[6];
    PyramidPlanes(u, pp);
    Vec3 vl[8], vr[8];
    Verts(fL, vl), Verts(fR, vr);
    bool all = true;
    for (int k = 0; k < 8; ++k)
      all = all && InsidePlanes(pp, 6, vl[k], 1e-9 * 20000) && InsidePlanes(pp, 6, vr[k], 1e-9 * 20000);
    printf("     enclosing pyramid: apex %.4f m behind the eyes' midpoint, near %.4f far %.3f\n",
           Dot((eye + eyeR) * 0.5 - u.apex, fwd), u.nearD, u.farD);
    Check(all && Dot((eye + eyeR) * 0.5 - u.apex, fwd) > 0, "lr pairing cull: the enclosing pyramid holds every corner of both");
  }
  // 2. Canted views (5 degrees outward each, IPD 64 mm) and one apex (no IPD): the pyramid, a measured superset.
  for (int c = 0; c < 2; ++c) {
    alignas(64) static uint8_t cv[2][0x700];
    const Vec3 fl = c == 0 ? Rot(fwd, up, 5.0) : fwd, fr = c == 0 ? Rot(fwd, up, -5.0) : fwd;
    const Vec3 eR = c == 0 ? eyeR : eye;
    MakeFrustum(cv[0], eye, fl, up, -1.2, 1.0, -1.1, 1.0, 0.05, 20000);
    MakeFrustum(cv[1], eR, fr, up, -1.0, 1.2, -1.1, 1.0, 0.05, 20000);
    const Frustum a = Decode(cv[0]), b = Decode(cv[1]);
    Union uc;
    const bool ok = BuildUnion(a, b, uc);
    const Geo g = Sample(a, b, uc, kN, 7 + c);
    printf("     %s: exact %d, excess %.3f deg, %d / %d points in L or R missed, %d spheres refused; %d of %d points "
           "outside both inside the union\n", c == 0 ? "canted 5 deg" : "one apex", uc.exact ? 1 : 0, uc.excessDeg,
           g.inMissed, kN, g.sphMissed, g.outInside, g.outTested);
    char what[160];
    snprintf(what, sizeof(what), "lr pairing cull: %s: the union holds both (every point and sphere of L and R)",
             c == 0 ? "canted views" : "one apex");
    Check(a.valid && b.valid && ok && g.inMissed == 0 && g.sphMissed == 0, what);
    if (c == 1) Check(uc.exact && g.outInside == 0, "lr pairing cull: one apex: exact, nothing outside both");
    else Check(!uc.exact && uc.excessDeg < 6.0, "lr pairing cull: canted views: the pyramid fallback, excess under the cant");
  }

  // 3. Prepare with the switch: a fake CollectionInfo array. 0..3 the views (L, R, focus L, focus R; shading model 0,
  //    the main pass with the terrain object: never paired), 4 L shading 8 (paired by model), 5 R shading 8 (paired),
  //    6 L shading 0 aux-free second collection (tag 600, cockpit-like: unpaired), 7 R shading 0 second (unpaired).
  static uint8_t infos[8 * kCollectionInfoStride];
  auto at = [&](int i) { return infos + i * kCollectionInfoStride; };
  auto vol = [&](int i) { return *reinterpret_cast<uint8_t**>(at(i) + kCiClipVolume); };
  auto fill = [&]() {
    memset(infos, 0, sizeof(infos));
    for (int i = 0; i < 4; ++i) *reinterpret_cast<uint8_t**>(at(i) + kCiClipVolume) = vols[i];
    const int src[4] = {0, 1, 0, 1};
    const uint16_t sm[4] = {8, 8, 0, 0};
    for (int i = 0; i < 4; ++i) {
      *reinterpret_cast<uint8_t**>(at(4 + i) + kCiClipVolume) = vols[src[i]];
      *reinterpret_cast<uint16_t*>(at(4 + i) + kCiShadingModel) = sm[i];
      *reinterpret_cast<void**>(at(4 + i) + kCiAuxCallback) = reinterpret_cast<void*>(0x1);  // not a view of its own
    }
    *reinterpret_cast<uint32_t*>(at(6) + kCiViewportTag) = 600;
  };
  const double keep0 = g_keepOverride.load();
  const bool en0 = g_enabled.load();
  g_keepOverride = 0.35;
  g_enabled = true;
  g_on = false;
  g_flags = kSkipRight;
  const uint64_t kModels = 1ull << 8;  // shading model 8 paired
  g_pairModels = kModels;
  std::vector<ViewInfo> views;
  Patch patches[32];
  int pairs = 0, patched = 0;
  // Saccade hold (UpdateGazeAndCheckHold) from earlier tests' cameras: settled on this array's gaze first.
  fill();
  Classify(8, infos, views);
  for (int i = 0; i < 1000 && UpdateGazeAndCheckHold(views); ++i) {
  }
  // Off: OnCollect returns -1 and touches nothing; Prepare does R3 only (both periphery views excluded).
  fill();
  {
    static uint8_t before[sizeof(infos)];
    memcpy(before, infos, sizeof(infos));
    Classify(8, infos, views);
    const uint64_t c0 = g_collects.load();
    int n = 0;
    const int r = OnCollect(8, infos, patches, 32, &n, views, false);
    Check(r == -1 && n == 0 && memcmp(before, infos, sizeof(infos)) == 0 && g_collects.load() == c0,
          "lr pairing cull: off: the hook returns -1 and reads / writes nothing");
    Prepare(8, infos, patches, 32, &pairs, &patched, views);
    bool r3 = pairs == 2 && patched == 6;
    for (int i : {0, 4, 6}) r3 = r3 && vol(i) == vol(0) && vol(0) != vols[0];
    for (int i : {1, 5, 7}) r3 = r3 && vol(i) == vol(1) && vol(1) != vols[1];
    r3 = r3 && vol(2) == vols[2] && vol(3) == vols[3];
    Check(r3, "lr pairing cull: off: Prepare is R3 alone (each periphery view's collections share its exclusion volume)");
    for (int i = patched - 1; i >= 0; --i) *reinterpret_cast<uint8_t**>(patches[i].slot) = patches[i].original;
    Check(memcmp(before, infos, sizeof(infos)) == 0, "lr pairing cull: off: restore gives DCS's array back");
  }
  // On, kSkipRight.
  g_on = true;
  fill();
  {
    static uint8_t before[sizeof(infos)];
    memcpy(before, infos, sizeof(infos));
    pairs = 0, patched = 0;
    const uint64_t e0 = g_exact.load(), x0 = g_pairExcl.load();
    Prepare(8, infos, patches, 32, &pairs, &patched, views);
    uint8_t* uni = vol(4);
    uint8_t* nul = vol(5);
    const bool shapes = uni != vols[0] && nul != vols[1] && vol(0) != vols[0] && vol(6) == vol(0) && vol(0) != uni &&
                        vol(1) != vols[1] && vol(7) == vol(1) && vol(1) != nul && vol(2) == vols[2] && vol(3) == vols[3];
    Check(pairs == 2 && shapes && g_exact.load() == e0 + 1,
          "lr pairing cull: on: L's paired collections get the union, R's the null volume, the unpaired (shading model 0, "
          "the terrain's) their own eye's R3 volume, the focus views untouched");
    // The terrain's collections (shading model 0): each eye's own planes and pyramid, byte for byte (R3 adds only its
    // exclusion list, as without this hook).
    const bool terrain = memcmp(vol(0), vols[0], kVolExclPtr) == 0 && memcmp(vol(1), vols[1], kVolExclPtr) == 0;
    Check(terrain, "lr pairing cull: on: the shading model 0 collections keep each eye's own planes and pyramid (terrain per eye)");
    // The union volume: its plane block holds L and R; one exclusion block = both cores' sides (8 planes).
    const Frustum fu = Decode(uni);
    bool holds = true;
    Vec3 vl[8], vr[8];
    Verts(fL, vl), Verts(fR, vr);
    for (int k = 0; k < 8; ++k) holds = holds && InsideBlock(uni, vl[k], -1e-6) && InsideBlock(uni, vr[k], -1e-6);
    const uint8_t* ex = *reinterpret_cast<uint8_t* const*>(uni + kVolExclPtr);
    const bool exOk = *reinterpret_cast<const uint64_t*>(uni + kVolExclSize) == 1 && ex == uni + kVolExclInline &&
                      *reinterpret_cast<const int32_t*>(ex + kPlaneCount) == 8 && g_pairExcl.load() == x0 + 1;
    // A point straight ahead far away is in both cores; one in L's core only (left of R's) is not; R's core only neither.
    const Vec3 both = (eye + eyeR) * 0.5 + fwd * 500.0;
    const Vec3 lCore = eye + (fwd + right * -0.09) * 0.5;    // L core half-width 0.3 * 0.35 = 0.105 per unit depth
    const Vec3 rCore = eyeR + (fwd + right * 0.09) * 0.5;
    const bool inter = InsideBlock(ex, both, 0.0) && !InsideBlock(ex, lCore, 0.0) && !InsideBlock(ex, rCore, 0.0);
    const bool coresAlone = InsideBlock(*reinterpret_cast<uint8_t* const*>(vol(0) + kVolExclPtr), lCore, 0.0) &&
                            InsideBlock(*reinterpret_cast<uint8_t* const*>(vol(1) + kVolExclPtr), rCore, 0.0);
    Check(fu.valid && holds && exOk && inter && coresAlone,
          "lr pairing cull: on: the union's plane block holds both; its exclusion is the cores' intersection (a point in "
          "one eye's core only is kept); the unpaired keep their own eye's core");
    if (!(fu.valid && holds && exOk && inter && coresAlone))
      printf("     fu %d holds %d exOk %d inter %d coresAlone %d\n", fu.valid, holds, exOk, inter, coresAlone);
    // The null volume: nothing passes, R's pyramid and far plane byte for byte; the union keeps L's pyramid.
    bool none = true;
    {
      std::mt19937 rng(3);
      std::uniform_real_distribution<double> U01(0.0, 1.0);
      for (int i = 0; i < 20000; ++i) {
        const Vec3 q = InFrustum(vr, U01(rng), U01(rng), std::pow(U01(rng), 4.0));
        if (InsideBlock(nul, q, -1e5)) none = false;  // even a 100 km sphere does not pass
      }
    }
    const bool pyrR = memcmp(nul + 0x1b0, vols[1] + 0x1b0, kVolExclPtr - 0x1b0) == 0 &&
                      memcmp(nul + kPlaneStride, vols[1] + kPlaneStride, kPlaneStride) == 0;  // far plane
    const bool pyrL = memcmp(uni + 0x1b0, vols[0] + 0x1b0, kVolExclPtr - 0x1b0) == 0;
    Check(none && pyrR && pyrL,
          "lr pairing cull: on: the null volume passes nothing; R's pyramid and L's (in the union) are DCS's");
    for (int i = patched - 1; i >= 0; --i) *reinterpret_cast<uint8_t**>(patches[i].slot) = patches[i].original;
    Check(memcmp(before, infos, sizeof(infos)) == 0, "lr pairing cull: on: restore gives DCS's array back");
  }
  // On without kSkipRight: R is left to R3 (stock), L paired.
  g_flags = 0;
  fill();
  {
    pairs = 0, patched = 0;
    Prepare(8, infos, patches, 32, &pairs, &patched, views);
    const bool ok = vol(4) != vols[0] && vol(4) != vol(0) && vol(6) == vol(0) && vol(0) != vols[0] &&
                    vol(1) != vols[1] && vol(5) == vol(1) && vol(7) == vol(1) &&
                    *reinterpret_cast<const uint64_t*>(vol(1) + kVolExclSize) == 1 &&
                    memcmp(vol(1), vols[1], kPlaneBlockSize) == 0;
    Check(ok, "lr pairing cull: without kSkipRight the right view is R3's (DCS's planes, its own core), L paired");
    for (int i = patched - 1; i >= 0; --i) *reinterpret_cast<uint8_t**>(patches[i].slot) = patches[i].original;
  }
  // Refusals = stock (the array after the hook alone is DCS's).
  {
    g_flags = kSkipRight;
    struct Case {
      const char* what;
      int why;
    };
    int okCount = 0, total = 0;
    for (int c = 0; c < 5; ++c) {
      fill();
      uint64_t models = kModels;
      size_t cap = 32;
      bool hole = false;
      if (c == 0) *reinterpret_cast<uint8_t**>(at(2) + kCiClipVolume) = vols[0];  // focus shares L's volume
      if (c == 1) *reinterpret_cast<uint64_t*>(vols[1] + kVolExclSize) = 1;      // DCS's own exclusion on R
      if (c == 2) cap = 3;                                                      // too few patch slots
      if (c == 3) hole = true;
      if (c == 4) models = kModels | 1;  // shading model 0 (the terrain's collections) asked for: refused
      g_pairModels = models;
      g_debugHole = hole;
      static uint8_t before[sizeof(infos)];
      memcpy(before, infos, sizeof(infos));
      Classify(8, infos, views);
      const Refusal why[5] = {kRShared, kRDcsExcl, kRSlots, kRHole, kRModels};
      const uint64_t r0 = g_refused[why[c]].load();
      int n = 0;
      const int r = OnCollect(8, infos, patches, cap, &n, views, false);
      ++total;
      if (r == -1 && n == 0 && memcmp(before, infos, sizeof(infos)) == 0 && g_refused[why[c]].load() == r0 + 1) ++okCount;
      else printf("     refusal case %d: r %d n %d\n", c, r, n);
      *reinterpret_cast<uint64_t*>(vols[1] + kVolExclSize) = 0;
      g_debugHole = false;
      g_pairModels = kModels;
    }
    Check(okCount == total, "lr pairing cull: refusals (shared volume, DCS's exclusion, patch slots, debug hole, shading "
                            "model 0 asked for) leave every collection DCS's, counted by reason");
  }
  g_on = false;
  g_flags = kSkipRight;
  g_pairModels = 0;
  g_keepOverride = keep0;
  g_enabled = en0;

  // 4. The LOD check's helpers.
  {
    const uint64_t kl[6] = {1, 2, 3, 5, 8, 9}, kr[5] = {2, 3, 4, 8, 9};
    const uint8_t ll[6] = {0, 1, 2, 0, 3, 1}, lr[5] = {1, 3, 0, 3, 1};
    const LodCount c = CompareLod(kl, ll, 6, kr, lr, 5);
    const double xyz[9] = {0, 0, 100.03, 0, 0, 50, 100, 0, 0};
    const uint16_t ty[3] = {0, 0, 1};
    const std::vector<std::vector<double>> sw = {{100.0, 400.0}, {100.0}};
    const uint64_t flips = CountDistanceFlips(xyz, ty, 3, Vec3{-0.032, 0, 0.0}, Vec3{0.032, 0, 0.06}, sw);
    Check(c.both == 4 && c.differ == 1 && c.onlyL == 2 && c.onlyR == 1 && std::fabs(c.Share() - 0.25) < 1e-12 && flips == 2,
          "lr pairing cull: LOD check helpers (instances in both lists, LOD differs; distance flips across a switch)");
  }
}

}  // namespace lrpcultest
