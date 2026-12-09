// Left + right periphery pairing, stream S5 (src/lrp_cull.h): one collect for the pair.
//   - the union of two fake periphery frusta (DCS's mirrored layout, 64 mm apart): exact (hull of L u R from their own
//     planes), every point and every sphere that touches L or R is inside it, no point outside both is inside it;
//   - canted views (5 degrees out each) and one apex: the enclosing pyramid holds both, its excess is printed;
//   - Prepare on a fake CollectionInfo array with the switch on: L's paired collections cull with the union and the
//     intersection of the two focus cores, R's paired ones with the null volume (R's pyramid byte for byte), both views'
//     unpaired ones with R3's own exclusion, the focus views untouched; off: nothing changes; every refusal = stock;
//   - kTerrain: the union pyramid holds both frusta, DCS's corner order kept, the chain frame published;
//   - the chain widening on the census pair of TerrainContexts (s2b_low_f2, one frame, left 0d2108 / right 0e9356):
//     the CPU reference turns L's inner side into R's own row and holds both frusta; R's buffer is left alone; the
//     kernel on WARP gives the CPU reference's bytes (to float rounding) and puts DCS's compute state back;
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

// The census pair's rows 28..33 (exact bytes, s2b_low_f2 census_engine gdd_cb.csv): left 0d2108, right 0e9356.
const uint32_t kTcL[24] = {0x3f6ca3e8, 0xbdbe570e, 0x3ebd6f16, 0xc21e6895, 0x3f0ec7e8, 0xbdd30986, 0xbf52d72e, 0x40afb1ef,
                           0x3f55fd3f, 0x3f0475f4, 0xbe3b9038, 0xc1b400b4, 0x3f30796c, 0xbf368b41, 0xbe02e01a, 0xc187d000,
                           0x3f78e647, 0xbdfe2d0d, 0xbe4b0007, 0xc1c92972, 0x3f78e647, 0xbdfe2d0d, 0xbe4b0007, 0xc1c97b5d};
const uint32_t kTcR[24] = {0x3f56c91c, 0xbd9a19da, 0x3f09f4f7, 0xc226c340, 0x3f33fe6e, 0xbdeb1ece, 0xbf33a6a0, 0xc01f3d3b,
                           0x3f55fd3f, 0x3f0475f4, 0xbe3b9038, 0xc1b400b5, 0x3f30796c, 0xbf368b41, 0xbe02e01a, 0xc187d001,
                           0x3f78e647, 0xbdfe2d0d, 0xbe4b0007, 0xc1c92973, 0x3f78e647, 0xbdfe2d0d, 0xbe4b0007, 0xc1c97b5e};
// A frustum in "world" (the buffer's frame moved by O) from a TerrainContext's rows: sides 28..31, near row 33,
// far 2 km along the near plane's normal.
Frustum TcFrustum(const uint32_t* rows, Vec3 O) {
  float f[24];
  memcpy(f, rows, sizeof(f));
  auto pl = [&](int r) {
    const Vec3 n{f[r * 4], f[r * 4 + 1], f[r * 4 + 2]};
    const double l = Len(n);
    const Plane p{n * (1.0 / l), f[r * 4 + 3] / l};
    return Plane{p.n, p.d - Dot(p.n, O)};
  };
  Plane s[4] = {pl(0), pl(1), pl(2), pl(3)};
  Vec3 apex;
  SolveApex(s, 4, apex);
  const Plane nearP = pl(5);
  const Plane farP{nearP.n * -1.0, Dot(nearP.n, apex) + 2000.0};
  alignas(64) static uint8_t vol[0x700];
  memset(vol, 0, sizeof(vol));
  WritePlane(vol, 0, nearP);
  WritePlane(vol, 1, farP);
  for (int i = 0; i < 4; ++i) WritePlane(vol, 2 + i, s[i]);
  *reinterpret_cast<int32_t*>(vol + kPlaneCount) = 6;
  return DecodeFrustum(vol);
}

void Run() {
  printf("-- lr pairing S5: one collect for the pair (union L+R, null right view, chain widening, LOD helpers) --\n");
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

  // 3. Prepare with the switch: a fake CollectionInfo array. 0..3 the views (L, R, focus L, focus R), 4 L shading 8
  //    (unpaired), 5 R shading 8 (unpaired), 6 L shading 0 aux-free second paired collection (shading 0 + tag 600
  //    cockpit-like, paired by model), 7 R shading 0 second.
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
  g_pairModels = 1;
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
    uint8_t* uni = vol(0);
    uint8_t* nul = vol(1);
    const bool shapes = uni != vols[0] && vol(6) == uni && nul != vols[1] && vol(7) == nul && vol(4) != vols[0] &&
                        vol(4) != uni && vol(5) != vols[1] && vol(5) != nul && vol(2) == vols[2] && vol(3) == vols[3];
    Check(pairs == 2 && shapes && g_exact.load() == e0 + 1,
          "lr pairing cull: on: L's paired collections share the union, R's the null volume, the unpaired their own, "
          "the focus views untouched");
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
    const bool coresAlone = InsideBlock(*reinterpret_cast<uint8_t* const*>(vol(4) + kVolExclPtr), lCore, 0.0) &&
                            InsideBlock(*reinterpret_cast<uint8_t* const*>(vol(5) + kVolExclPtr), rCore, 0.0);
    Check(fu.valid && holds && exOk && inter && coresAlone,
          "lr pairing cull: on: the union's plane block holds both; its exclusion is the cores' intersection (a point in "
          "one eye's core only is kept); the unpaired keep their own eye's core");
    if (!(fu.valid && holds && exOk && inter && coresAlone))
      printf("     fu %d holds %d exOk %d inter %d coresAlone %d\n", fu.valid, holds, exOk, inter, coresAlone);
    // The null volume: nothing passes, R's pyramid and far / sides byte for byte; L's pyramid kept without kTerrain.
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
          "lr pairing cull: on: the null volume passes nothing; R's pyramid (terrain parse) and L's (no kTerrain) are DCS's");
    for (int i = patched - 1; i >= 0; --i) *reinterpret_cast<uint8_t**>(patches[i].slot) = patches[i].original;
    Check(memcmp(before, infos, sizeof(infos)) == 0, "lr pairing cull: on: restore gives DCS's array back");
  }
  // On without kSkipRight: R is left to R3 (stock), L paired.
  g_flags = 0;
  fill();
  {
    pairs = 0, patched = 0;
    Prepare(8, infos, patches, 32, &pairs, &patched, views);
    const bool ok = vol(6) == vol(0) && vol(0) != vols[0] && vol(1) != vols[1] && vol(5) == vol(1) && vol(7) == vol(1) &&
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
      uint64_t models = 1;
      size_t cap = 32;
      bool hole = false;
      if (c == 0) *reinterpret_cast<uint8_t**>(at(2) + kCiClipVolume) = vols[0];  // focus shares L's volume
      if (c == 1) *reinterpret_cast<uint64_t*>(vols[1] + kVolExclSize) = 1;      // DCS's own exclusion on R
      if (c == 2) cap = 3;                                                      // too few patch slots
      if (c == 3) hole = true;
      if (c == 4) models = 2;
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
      g_pairModels = 1;
    }
    Check(okCount == total, "lr pairing cull: refusals (shared volume, DCS's exclusion, patch slots, debug hole, no main "
                            "pass) leave every collection DCS's, counted by reason");
  }
  // kTerrain: the union pyramid on L, DCS's corner order kept by quadrant, the chain frame published.
  g_flags = kSkipRight | kTerrain;
  fill();
  {
    pairs = 0, patched = 0;
    const uint64_t p0 = g_pyramid.load();
    Prepare(8, infos, patches, 32, &pairs, &patched, views);
    uint8_t* uni = vol(0);
    const double* pa = reinterpret_cast<const double*>(uni + 0x1b8);
    const Vec3 A{pa[0], pa[1], pa[2]};
    const double nearD = *reinterpret_cast<const double*>(uni + 0x1e8), farD = *reinterpret_cast<const double*>(uni + 0x1f0);
    Union pu;
    pu.apex = A, pu.fwd = u.fwd, pu.nearD = nearD, pu.farD = farD;
    bool order = true;
    for (int k = 0; k < 4; ++k) {
      const double* q = reinterpret_cast<const double*>(uni + 0x200 + k * 0x18);
      const double* o = reinterpret_cast<const double*>(vols[0] + 0x200 + k * 0x18);
      const Vec3 d = Vec3{q[0], q[1], q[2]} - A, e = Vec3{o[0], o[1], o[2]} - eye;
      pu.dir[k] = d * (1.0 / Dot(d, u.fwd));
      order = order && (Dot(d, right) > 0) == (Dot(e, right) > 0) && (Dot(d, up) > 0) == (Dot(e, up) > 0);
    }
    Plane pp[6];
    PyramidPlanes(pu, pp);
    Vec3 vl[8], vr[8];
    Verts(fL, vl), Verts(fR, vr);
    bool all = true;
    for (int k = 0; k < 8; ++k) all = all && InsidePlanes(pp, 6, vl[k], 1e-6) && InsidePlanes(pp, 6, vr[k], 1e-6);
    ChainFrame cf;
    const bool pub = ReadChain(cf) && cf.ok == 1;
    Check(g_pyramid.load() == p0 + 1 && order && all && pub && memcmp(vol(1) + 0x1b0, vols[1] + 0x1b0, 0x110) == 0,
          "lr pairing cull: kTerrain: L's pyramid is the union's (holds both, DCS's corner order), R's stays DCS's, the "
          "chain frame is published");
    for (int i = patched - 1; i >= 0; --i) *reinterpret_cast<uint8_t**>(patches[i].slot) = patches[i].original;
  }
  g_on = false;
  g_flags = kSkipRight;
  g_keepOverride = keep0;
  g_enabled = en0;

  // 4. The chain widening on the census pair (the TerrainContext's frame = world moved by O).
  const Vec3 O{-5123.25, 812.5, 30411.75};
  const Frustum tL = TcFrustum(kTcL, O), tR = TcFrustum(kTcR, O);
  Union tu;
  const bool tub = tL.valid && tR.valid && BuildUnion(tL, tR, tu);
  ChainFrame cf;
  const bool cfb = tub && MakeChainFrame(tL, tu, cf);
  static float inL[544], inR[544], outL[544], outR[544];
  memset(inL, 0, sizeof(inL)), memset(inR, 0, sizeof(inR));
  for (int i = 0; i < 544; ++i) inL[i] = inR[i] = static_cast<float>(i % 7) * 0.25f;  // other rows: any bytes
  memcpy(inL + 28 * 4, kTcL, sizeof(kTcL));
  memcpy(inR + 28 * 4, kTcR, sizeof(kTcR));
  const uint32_t mL = cfb ? WidenTcCpu(inL, outL, cf) : 0, mR = cfb ? WidenTcCpu(inR, outR, cf) : 0;
  {
    // R's outer side in L's widened rows: one of L's rows now equals one of R's (float rounding: 2e-5 of 1 + |value|),
    // the other five are L's own (the rewritten sides to the same rounding, the near rows byte for byte).
    auto close = [](const float* a, const float* b) {
      for (int c = 0; c < 4; ++c)
        if (std::fabs(a[c] - b[c]) > 2e-5f * (1.0f + std::fabs(b[c]))) return false;
      return true;
    };
    int equalR = 0, changed = 0;
    for (int j = 0; j < 6; ++j) {
      if (close(outL + (28 + j) * 4, inL + (28 + j) * 4)) continue;
      ++changed;
      for (int i = 0; i < 6; ++i)
        if (close(outL + (28 + j) * 4, inR + (28 + i) * 4)) ++equalR;
    }
    const bool rest = memcmp(outL, inL, 28 * 16) == 0 && memcmp(outL + 34 * 4, inL + 34 * 4, (136 - 34) * 16) == 0;
    // Both frusta (in the buffer's frame) inside the widened rows 28..33.
    Vec3 vl[8], vr[8];
    Verts(tL, vl), Verts(tR, vr);
    double worst = 0;
    for (int k = 0; k < 16; ++k) {
      const Vec3 q = (k < 8 ? vl[k] : vr[k - 8]) - O;  // to the buffer's frame
      for (int j = 0; j < 6; ++j) {
        const float* p = outL + (28 + j) * 4;
        const double l = Len(Vec3{p[0], p[1], p[2]});
        worst = (std::min)(worst, (p[0] * q.x + p[1] * q.y + p[2] * q.z + p[3]) / l);
      }
    }
    printf("     census pair: union exact %d, L rows matched 0x%x (changed %d, = R's row %d), R's buffer 0x%x, worst corner "
           "%.2e m outside the widened rows\n", tu.exact ? 1 : 0, mL, changed, equalR, mR, worst);
    Check(tub && tu.exact && cfb && mL != 0 && changed == 1 && equalR == 1 && rest && mR == 0 && worst > -2e-3,
          "lr pairing cull: chain (CPU): the census L TerrainContext's inner side becomes R's own row, both frusta inside, "
          "the other rows untouched; R's buffer is not matched (left alone)");
  }
  // The kernel on WARP: the CPU reference's bytes (float rounding), R's buffer unchanged, DCS's compute state back.
  {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
      QvSkip("lr pairing cull: chain kernel on WARP: no WARP device\n");
    } else {
      auto mk = [&](const float* data) {
        D3D11_BUFFER_DESC d{2176, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        D3D11_SUBRESOURCE_DATA s{data, 0, 0};
        ID3D11Buffer* b = nullptr;
        dev->CreateBuffer(&d, &s, &b);
        return b;
      };
      auto read = [&](ID3D11Buffer* b, float* out) {
        D3D11_BUFFER_DESC d{2176, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
        ID3D11Buffer* st = nullptr;
        dev->CreateBuffer(&d, nullptr, &st);
        ctx->CopyResource(st, b);
        D3D11_MAPPED_SUBRESOURCE m{};
        ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
        memcpy(out, m.pData, 2176);
        ctx->Unmap(st, 0);
        st->Release();
      };
      ID3D11Buffer* bL = mk(inL);
      ID3D11Buffer* bR = mk(inR);
      // DCS's state stand-ins: a compute shader, t0, u0, b0 of its own.
      ID3D11ComputeShader* dcsCs = nullptr;
      std::vector<uint8_t> code;
      std::string err;
      chainfast::Compile("RWByteAddressBuffer o : register(u0); [numthreads(1,1,1)] void main() { o.Store(0, 7); }",
                         "lrpc_stub", code, &err);
      if (!code.empty()) dev->CreateComputeShader(code.data(), code.size(), nullptr, &dcsCs);
      D3D11_BUFFER_DESC rd{256, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, 0,
                           D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
      ID3D11Buffer* raw = nullptr;
      dev->CreateBuffer(&rd, nullptr, &raw);
      D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};
      uv.Format = DXGI_FORMAT_R32_TYPELESS;
      uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
      uv.Buffer.NumElements = 64;
      uv.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
      ID3D11UnorderedAccessView* dcsUav = nullptr;
      dev->CreateUnorderedAccessView(raw, &uv, &dcsUav);
      ID3D11Buffer* dcsCb = mk(inR);
      ctx->CSSetShader(dcsCs, nullptr, 0);
      ctx->CSSetUnorderedAccessViews(0, 1, &dcsUav, nullptr);
      ctx->CSSetConstantBuffers(0, 1, &dcsCb);
      const uint64_t ok0 = chain::g_ok.load(), nm0 = chain::g_notMatched.load();
      const bool aL = chain::Apply(ctx, bL, cf, &chainfast::Compile, nullptr, 1);
      const bool aR = chain::Apply(ctx, bR, cf, &chainfast::Compile, nullptr, 1);
      static float gL[544], gR[544];
      read(bL, gL);
      read(bR, gR);
      double maxDiff = 0;
      for (int i = 0; i < 544; ++i)
        maxDiff = (std::max)(maxDiff, std::fabs(static_cast<double>(gL[i]) - outL[i]) / (1.0 + std::fabs(outL[i])));
      ID3D11ComputeShader* cs = nullptr;
      ID3D11ClassInstance* ci[1] = {};
      UINT nci = 1;
      ctx->CSGetShader(&cs, ci, &nci);
      ID3D11UnorderedAccessView* u0 = nullptr;
      ctx->CSGetUnorderedAccessViews(0, 1, &u0);
      ID3D11Buffer* b0 = nullptr;
      ctx->CSGetConstantBuffers(0, 1, &b0);
      const bool state = cs == dcsCs && u0 == dcsUav && b0 == dcsCb;
      if (cs) cs->Release();
      if (u0) u0->Release();
      if (b0) b0->Release();
      printf("     WARP: kernel vs CPU reference max relative difference %.2e; diag ok %llu not matched %llu\n", maxDiff,
             (unsigned long long)(chain::g_ok.load() - ok0), (unsigned long long)(chain::g_notMatched.load() - nm0));
      Check(aL && aR && maxDiff < 2e-5 && memcmp(gR, inR, 2176) == 0 && chain::g_ok.load() == ok0 + 1 &&
                chain::g_notMatched.load() == nm0 + 1 && state && dcsCs,
            "lr pairing cull: chain kernel on WARP = the CPU reference; R's buffer byte for byte; DCS's compute state back");
      chain::Release();
      for (IUnknown* p : std::initializer_list<IUnknown*>{bL, bR, dcsCs, raw, dcsUav, dcsCb})
        if (p) p->Release();
      ctx->Release();
      dev->Release();
    }
  }

  // 5. The LOD check's helpers.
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
