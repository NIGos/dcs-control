// F9 water-sample merge (pilot's decision 2026-12-09, artifacts\audit-2026-12-09\terrain-visits\STUDY.md items 1-4, 8):
// fewer terrain quadtree visits UPSTREAM of edterrainGraphics41, through DCS's own sample merge in Visualizer.dll.
// Three parts, all default off, all for Visualizer.dll of DCS 2.9.32.30490 only (PE stamp, image size and the code of
// every location used, byte for byte by FNV-1a 64; anything else: nothing installed, nothing read, one log line):
//
//   1. [Water] FrustumLogEvery N (measure only, default 0): every N quad frames, per HMD view, the water camera's
//      frustum against the view's main camera's, from the ClippingVolumes DCS already built for the frame (the collect
//      hook's CollectionInfos; no new hook): "water frustum:" (verdict and clearances), "water planes:" (both plane
//      blocks at %.17g), "water proj:" (both CollectionInfos' projection and view-projection floats at %.9g, the
//      jitter read-out). With the merge hook installed (any MergeWaterSample mode) also "water sample:" every N parses:
//      the same test on the terrain cameras the hook sees (the walk's own inputs).
//   2. [Water] MergeWaterSample (live key, hot-reloaded; default 0): 0 off (pass-through), 1 merge a view's water
//      sample into its main sample when the water frustum is inside the main one with a margin, 2 merge only in views
//      W1's no-submit mode leaves out this frame (fallback; inherits W1's dry check, see below), 3 observe (every
//      decision taken and counted, DCS untouched). "water merge:" window line every [Water] MergeLogSec (default 10 s).
//   3. [Log] LogicWait (measure only, default 0): DCS's own "render waits for logic" timer, read through Visualizer's
//      sync pointer: one "logic wait:" line after every perf line.
//
// HARD LINE (zone-check-protection): nothing here touches edterrainGraphics41. The quadtree visitor and the zone check
// are never patched, hooked or timed, their inputs per visit are never changed and their result is never reused or
// faked. The merge acts before edterrainGraphics41 receives its sample list: a merged water collection makes DCS's own
// merge (OR its pass flags into an existing sample, return that index), exactly what DCS does for two collections that
// share a ClippingVolume. Each remaining walk gets the sample DCS built, unchanged; there is one walk fewer per merged
// sample and level, as when the head turns so that two views see the same thing. The Visualizer excluded ranges
// (+0x973f0, +0x199ef0..+0x19abd1, +0x1a3740, +0x1a3f50, +0x1a4920, +0x1a77c0) are not touched.
//
// DCS's merge, as 2.9.32 runs it [P Visualizer +0xcb6e0, the only callers +0x12cfda and +0x12d0e3 in +0x12cd80; both
// pass the CollectionInfo as the 6th argument, so the camera-compare branch of +0xcb6e0 is never taken]: for each
// existing sample (render::TerrainParseContext +8..+0x10, stride 0x58) in order: when byte 0 of the 5th argument is
// set, the sample's own byte +0x10 must be set and its collection's tag (+0x690) equal the new one's (not -1); then,
// when byte 1 is clear, merge; else merge when the sample's collection has the same ClippingVolume pointer (+8). Merge
// = OR the flags (3rd argument) into the sample's +0x18 and return its index; else append a sample and return its index.
// The water collections (shading models 0x1e WaterWaveMask, 0x1f, 0x20 WaterRefraction) come with their own 50 km
// ClippingVolume, so DCS appends one water sample per view (16 of the ~49.5 walks per frame on Afghanistan).
//
// Mode 1's merge condition (every part checked, else DCS runs as is, the reason counted):
//   - DCS itself would append (its own rule above finds no sample);
//   - an earlier sample of a non-water collection has the same terrain camera kind (+0x6d8), world matrix (+0x38, 16
//     doubles, bit for bit) and position (+0x1b8, 3 floats): the same view's main sample;
//   - that sample has the water collection's distance factor (+0x28 vs params +8), option (+0x38 vs +0x18), the two
//     ints (+0x30 / +0x34 vs +0x10 / +0x14), semantic list (DCS's own list rule), the 5th argument's three bytes and
//     the params' bytes +0 / +0x30: everything DCS's camera rule compares except the projection;
//   - containment: the water camera's polytope is inside the main camera's in all three plane blocks the camera
//     carries (+0x1c8, +0x378, +0x528; each moved to the main frustum's near face first, so the vertices are solved in
//     small coordinates): every vertex of the water polytope (all plane triples that meet inside it) satisfies every
//     main plane that is not also a water plane by at least kAbsMarginM + kRelMarginRad x its distance from there.
//     Planes the two share bit for bit (the near plane) need no margin: the water polytope lies inside them by
//     construction.
// Exactness [P, STUDY.md section 2]: every per-item test of a perspective walk is monotone in the frustum and the
// distance bands come from the distance factor, which is equal; the zone check's answer per item does not depend on
// the sample. A contained water frustum therefore gets a superset list from the main sample, the extra items clipped by
// the rasterizer in the 50 km passes. What stays for the flight: the image (depth clip / blend of the two water passes,
// STUDY point 2) and the instancer chains (point 4).
//
// Mode 2 (fallback): the view's water sample is merged (the same identity checks, no containment) only while W1
// ([Water] SkipHiddenWater 3) left that view's water passes out in its last decision (not submitted, or probed with the
// GPU work under a FALSE predicate), no older than 100 ms. Then nothing the water passes draw is seen, whatever list
// they get. It INHERITS W1's dry check: its spatial guard and the open R3 regression apply unchanged; and W1 decides at
// pass time, after the parse: a view merged while dry that W1 then draws (water came in) is drawn from the main list
// (the superset, as mode 1), counted as "merged-drawn" in the window line.
//
// Lines (stable, readout_water.py parses them):
//   water frustum: f=<quad frame> qpc=<QPC> v=<0..3> main=<ci> water=<ci> sh=<shading> share=<0|1> inside=<0|1>
//     clr_deg=<min clearance, degrees> clr_m=<min clearance, metres> side_deg=<h1>,<h2>,<v1>,<v2> near_eq=<0|1>
//     far=<main far>/<water far> lod=<main>/<water> lodflag=<main>/<water>
//   water planes: f=<..> v=<..> which=<main|water> n=<count> p0=<nx>,<ny>,<nz>,<d> p1=...           (%.17g)
//   water proj: f=<..> v=<..> pm=<16 floats> pw=<16> vpm=<16> vpw=<16>                                 (%.9g)
//   water sample: parse=<n> qpc=<QPC> idx=<main sample> sh=<shading> why=<reason> inside=<0|1> clr_deg=<b0>,<b1>,<b2>
//     clr_m=<b0>,<b1>,<b2> differ=<bits> proj_sx=<ratio> proj_sy=<ratio> df=<distance factor>
//   water merge: mode=<m> qpc=<from>..<to> sec=<s> parses=<n> water=<n> dcs_merged=<n> engaged=<n> merge_ok=<decided to
//     merge (mode 3: would merge)> merged=<n> samples_saved=<n> per_parse=<x> kept: no_main=<n> differ=<n> outside=<n> decode=<n> not_dry=<n> no_view=<n>
//     fault=<n> clr_deg_min=<x> merged_drawn=<v0>/<v1>/<v2>/<v3>
//   logic wait: frames=<n> waited=<n> (<pct>%) ms mean/p50/p95/max=<a>/<b>/<c>/<d> dcs calls=<n> waits=<n>
//     total_ms=<x> per_frame_ms=<x> mean_all_ms=<x>
// Included once from main.cpp (main/features.inc) inside its anonymous namespace, after w1_water.h and dlss_views.h and
// before perf_mon.h.
#pragma once

namespace wmerge {

// ---------------------------------------------------------------------------------------------------------------------
// Visualizer.dll of DCS 2.9.32.30490: the build and its code, byte for byte
// ---------------------------------------------------------------------------------------------------------------------
constexpr uint32_t kVisStamp = 0x6afec037u, kVisImage = 0x340000u;
struct CodeRange {
  const char* what;
  uint32_t rva, len;
  uint64_t fnv;
};
// [cb6e0 + 21, cbc32): DCS's sample add after the 21-byte prologue our detour replaces (the prologue is checked apart:
// stock bytes, or our own detour's jump). [12cd80, 12d3ca): the TerrainParser function whose two calls pass the
// CollectionInfo as the 6th argument. [babc0, bad38): the logic / render barrier that writes the wait timer.
// [185f8f, 185f9b): RenderThreadHandler's load of the sync pointer (+0x2ef508) and its call of the barrier.
constexpr uint32_t kMergeRva = 0xcb6e0, kPrologueLen = 21;
constexpr uint8_t kPrologue[kPrologueLen] = {0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56,
                                             0x41, 0x57, 0x48, 0x8d, 0xac, 0x24, 0x78, 0xff, 0xff, 0xff};
constexpr CodeRange kCode[] = {
    {"sample add body (Visualizer+0xcb6f5)", kMergeRva + kPrologueLen, 0xcbc32 - (kMergeRva + kPrologueLen),
     0x0ed9c30331793d38ull},
    {"terrain parser add (Visualizer+0x12cd80)", 0x12cd80, 0x12d3ca - 0x12cd80, 0xa68db0bf9e076547ull},
};
constexpr CodeRange kSyncCode[] = {
    {"logic/render barrier (Visualizer+0xbabc0)", 0xbabc0, 0xbad38 - 0xbabc0, 0xc8c468446dc8f31cull},
    {"render thread sync load (Visualizer+0x185f8f)", 0x185f8f, 0x185f9b - 0x185f8f, 0x5c0736767d34baa7ull},
};
constexpr uint32_t kSyncPtrRva = 0x2ef508;

// The build check on a mapped image (base = the module's handle, or a test buffer laid out as one). Empty: it is the
// analysed build. Else the first reason (for the one log line).
inline std::string CheckImage(const uint8_t* base, size_t mapped, const CodeRange* ranges, size_t n) {
  if (!base || mapped < 0x1000) return "not loaded";
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
      static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > mapped)
    return "not a PE image";
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  char why[160];
  if (nt->FileHeader.TimeDateStamp != kVisStamp || nt->OptionalHeader.SizeOfImage != kVisImage) {
    snprintf(why, sizeof(why), "PE stamp 0x%08lx image 0x%lx, not DCS 2.9.32.30490's (0x%08x, 0x%x)",
             static_cast<unsigned long>(nt->FileHeader.TimeDateStamp),
             static_cast<unsigned long>(nt->OptionalHeader.SizeOfImage), kVisStamp, kVisImage);
    return why;
  }
  for (size_t i = 0; i < n; ++i) {
    const CodeRange& r = ranges[i];
    if (static_cast<size_t>(r.rva) + r.len > mapped) return std::string(r.what) + " outside the image";
    if (qvfnv::Fnv64(base + r.rva, r.len) != r.fnv) {
      snprintf(why, sizeof(why), "the code of %s differs from the analysed build", r.what);
      return why;
    }
  }
  return std::string();
}
// The sample add's first 21 bytes: stock, or a detour of ours (FF 25 00000000 + an absolute page address; InstallDetour
// checks that page itself). Anything else: another program's patch, refused.
inline bool PrologueOk(const uint8_t* p) {
  if (memcmp(p, kPrologue, kPrologueLen) == 0) return true;
  return p[0] == 0xFF && p[1] == 0x25 && !p[2] && !p[3] && !p[4] && !p[5];
}

// ---------------------------------------------------------------------------------------------------------------------
// Geometry (pure): plane blocks, polytope vertices, containment with a margin
// ---------------------------------------------------------------------------------------------------------------------
constexpr double kAbsMarginM = 1e-6;     // metres, in apex-relative coordinates (doubles: rounding ~1e-10 m at 300 km)
constexpr double kRelMarginRad = 1e-6;   // radians (0.2 arcsec) times the vertex's distance from the camera
constexpr double kRad2Deg = 57.29577951308232;
struct V3 {
  double x = 0, y = 0, z = 0;
};
struct Pl {
  V3 n;  // unit, pointing inside
  double d = 0;
  double raw[4] = {};  // as stored (shared-plane test)
};
constexpr int kMaxPl = 10, kMaxVerts = 64;
inline double Dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double Len(const V3& a) { return std::sqrt(Dot(a, a)); }
inline V3 Sub(const V3& a, const V3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 Cross(const V3& a, const V3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline double Eval(const Pl& p, const V3& v) { return Dot(p.n, v) + p.d; }

// A DCS plane block (render::ClippingVolume's first 0x1b0 bytes: n[3], d, pmask, nmask per 0x28; count at +0x1a8).
// Returns the plane count (4..10) or 0 when the block is not a usable convex volume. shift: the frame's origin moved to
// it (d + n.shift): world blocks become camera-relative before the vertices are solved.
inline int ReadPlanes(const uint8_t* block, Pl* out, const V3& shift = V3{}) {
  const int count = *reinterpret_cast<const int32_t*>(block + kPlaneCount);
  if (count < 4 || count > kMaxPl) return 0;
  for (int i = 0; i < count; ++i) {
    const double* p = reinterpret_cast<const double*>(block + i * kPlaneStride);
    for (int k = 0; k < 4; ++k) {
      if (!std::isfinite(p[k])) return 0;
      out[i].raw[k] = p[k];
    }
    const V3 n{p[0], p[1], p[2]};
    const double l = Len(n);
    if (!(l > 1e-12)) return 0;
    out[i].n = {n.x / l, n.y / l, n.z / l};
    out[i].d = (p[3] + Dot(n, shift)) / l;
  }
  return count;
}

// Vertices of the convex polytope {v : n.v + d >= 0 for every plane}: every plane triple that meets in a point inside
// all planes (within rounding), duplicates merged. 0 when the polytope is empty, unbounded or degenerate.
inline int PolyVerts(const Pl* p, int n, V3* out, int maxOut) {
  int nv = 0;
  for (int i = 0; i < n; ++i)
    for (int j = i + 1; j < n; ++j)
      for (int k = j + 1; k < n; ++k) {
        const V3 a = p[i].n, b = p[j].n, c = p[k].n;
        const V3 bc = Cross(b, c);
        const double det = Dot(a, bc);
        if (std::fabs(det) < 1e-12) continue;
        // a.v = -da, b.v = -db, c.v = -dc  ->  v = (-da (b x c) - db (c x a) - dc (a x b)) / det
        const V3 ca = Cross(c, a), ab = Cross(a, b);
        const double s = 1.0 / det;
        const V3 v{(-p[i].d * bc.x - p[j].d * ca.x - p[k].d * ab.x) * s, (-p[i].d * bc.y - p[j].d * ca.y - p[k].d * ab.y) * s,
                   (-p[i].d * bc.z - p[j].d * ca.z - p[k].d * ab.z) * s};
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) continue;
        const double tol = 1e-9 * (std::max)(1.0, Len(v));
        bool inside = true;
        for (int m = 0; m < n && inside; ++m) inside = Eval(p[m], v) >= -tol;
        if (!inside) continue;
        bool dup = false;
        for (int m = 0; m < nv && !dup; ++m) dup = Len(Sub(out[m], v)) <= tol;
        if (dup) continue;
        if (nv == maxOut) return 0;
        out[nv++] = v;
      }
  return nv >= 4 ? nv : 0;
}

// The frustum's small end: the centroid of the vertices of its face with the smallest extent (the near face, a few cm
// from the apex). ok: false when the polytope does not decode.
inline V3 LocalOrigin(const Pl* p, int n, bool* ok) {
  *ok = false;
  V3 v[kMaxVerts];
  const int nv = PolyVerts(p, n, v, kMaxVerts);
  if (!nv) return V3{};
  double best = 1e300;
  V3 o{};
  for (int i = 0; i < n; ++i) {
    V3 c{};
    int k = 0;
    int on[kMaxVerts];
    for (int j = 0; j < nv; ++j)
      if (std::fabs(Eval(p[i], v[j])) <= 1e-7 * (std::max)(1.0, Len(v[j]))) on[k++] = j, c = {c.x + v[j].x, c.y + v[j].y, c.z + v[j].z};
    if (k < 3) continue;
    c = {c.x / k, c.y / k, c.z / k};
    double spread = 0;
    for (int j = 0; j < k; ++j) spread = (std::max)(spread, Len(Sub(v[on[j]], c)));
    if (spread < best) best = spread, o = c;
  }
  *ok = best < 1e300;
  return o;
}

// The two blocks hold this plane bit for bit (the near plane DCS gives both cameras).
inline bool SamePlane(const Pl& a, const Pl& b) { return memcmp(a.raw, b.raw, sizeof(a.raw)) == 0; }

struct Fit {
  int verts = 0;          // vertices of the inner polytope (0: no verdict, not decodable)
  bool inside = false;    // every vertex inside every non-shared outer plane by the margin
  double clrM = 1e300;    // min over (vertex, non-shared outer plane) of n.v + d (metres)
  double clrDeg = 1e300;  // min of that over the vertex's distance from the origin, as an angle (degrees)
  int plane = -1;         // the outer plane of the minimum (index in the outer block)
};
// Is the inner polytope inside the outer one? origin: the camera (angles and the relative margin are measured from it).
inline Fit Contain(const Pl* outer, int no, const Pl* inner, int ni, const V3& origin = V3{},
                   double absM = kAbsMarginM, double relRad = kRelMarginRad) {
  Fit f;
  if (no < 4 || ni < 4) return f;
  V3 v[kMaxVerts];
  f.verts = PolyVerts(inner, ni, v, kMaxVerts);
  if (!f.verts) return f;
  bool ok = true;
  for (int j = 0; j < no; ++j) {
    bool shared = false;
    for (int i = 0; i < ni && !shared; ++i) shared = SamePlane(outer[j], inner[i]);
    if (shared) continue;
    for (int k = 0; k < f.verts; ++k) {
      const double e = Eval(outer[j], v[k]);
      const double r = Len(Sub(v[k], origin));
      if (e < absM + relRad * r) ok = false;
      if (e < f.clrM) f.clrM = e;
      const double deg = r > 1e-9 ? std::asin((std::max)(-1.0, (std::min)(1.0, e / r))) * kRad2Deg : (e >= 0 ? 90.0 : -90.0);
      if (deg < f.clrDeg) f.clrDeg = deg, f.plane = j;
    }
  }
  f.inside = ok;
  return f;
}

// Per side plane of the outer block (the four planes through the camera, not the near / far pair): the clearance of
// the inner polytope from it in degrees (positive: inside). Sides ordered h1, h2 (normals most across `up`), v1, v2,
// each pair by the sign of the normal's component on `right` / `up`. Returns false when there are not four sides.
inline bool SideClearances(const Pl* outer, int no, const Pl* inner, int ni, const V3& origin, const V3& fwd,
                           const V3& up, double outDeg[4]) {
  V3 v[kMaxVerts];
  const int nv = PolyVerts(inner, ni, v, kMaxVerts);
  if (!nv) return false;
  int side[kMaxPl], ns = 0;
  for (int j = 0; j < no; ++j)
    if (std::fabs(Dot(outer[j].n, fwd)) < 0.95 && ns < kMaxPl) side[ns++] = j;  // near / far are along fwd
  if (ns != 4) return false;
  V3 right = Cross(fwd, up);
  const double rl = Len(right);
  if (!(rl > 1e-9)) return false;
  right = {right.x / rl, right.y / rl, right.z / rl};
  const V3 upo = Cross(right, fwd);
  int h[4], nh = 0, w[4], nw = 0;
  for (int s = 0; s < 4; ++s)
    (std::fabs(Dot(outer[side[s]].n, right)) >= std::fabs(Dot(outer[side[s]].n, upo)) ? h[nh++] : w[nw++]) = side[s];
  if (nh != 2 || nw != 2) return false;
  if (Dot(outer[h[0]].n, right) < Dot(outer[h[1]].n, right)) std::swap(h[0], h[1]);
  if (Dot(outer[w[0]].n, upo) < Dot(outer[w[1]].n, upo)) std::swap(w[0], w[1]);
  const int order[4] = {h[0], h[1], w[0], w[1]};
  for (int s = 0; s < 4; ++s) {
    double best = 1e300;
    for (int k = 0; k < nv; ++k) {
      const double r = Len(Sub(v[k], origin));
      if (r < 1e-6) continue;  // the apex itself lies on every side plane
      const double e = Eval(outer[order[s]], v[k]);
      const double deg = std::asin((std::max)(-1.0, (std::min)(1.0, e / r))) * kRad2Deg;
      if (deg < best) best = deg;
    }
    outDeg[s] = best;
  }
  return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// DCS's sample list (Visualizer 2.9.32 layout) and the merge decision (pure over memory; tests build the layout)
// ---------------------------------------------------------------------------------------------------------------------
constexpr size_t kSampleStride = 0x58;
constexpr size_t kCtxBegin = 0x8, kCtxEnd = 0x10;
constexpr size_t kSmCam = 0x0, kSmCi = 0x8, kSmP5 = 0x10, kSmFlags = 0x18, kSmP4b0 = 0x20, kSmDist = 0x28,
                 kSmI0 = 0x30, kSmI1 = 0x34, kSmOpt = 0x38, kSmSem = 0x40, kSmP4b30 = 0x50;
constexpr size_t kPrB0 = 0x0, kPrDist = 0x8, kPrI0 = 0x10, kPrI1 = 0x14, kPrOpt = 0x18, kPrSem = 0x20, kPrB30 = 0x30;
constexpr size_t kCamCi = 0x0, kCamWorld = 0x38, kCamInv = 0xb8, kCamProj = 0x138, kCamPos = 0x1b8, kCamKind = 0x6d8;
constexpr size_t kCamBlocks[3] = {0x1c8, 0x378, 0x528};
constexpr size_t kCiTag = 0x690, kCiVol = 0x8, kCiProj = 0x114, kCiLod = 0x650, kCiLodFlag = 0x5b8;

inline bool IsWater(uint16_t shading) { return shading == 0x1e || shading == 0x1f || shading == 0x20; }

struct Call {
  uint8_t* ctx;
  uint8_t* cam;
  uint64_t flags;
  uint8_t* params;
  const uint8_t* p5;
  uint8_t* ci;
};
inline size_t SampleCount(const uint8_t* ctx) {
  const uint8_t* b = *reinterpret_cast<uint8_t* const*>(ctx + kCtxBegin);
  const uint8_t* e = *reinterpret_cast<uint8_t* const*>(ctx + kCtxEnd);
  return b && e > b ? static_cast<size_t>(e - b) / kSampleStride : 0;
}
inline uint8_t* Sample(const uint8_t* ctx, size_t i) {
  return *reinterpret_cast<uint8_t* const*>(ctx + kCtxBegin) + i * kSampleStride;
}
template <class T>
inline T At(const uint8_t* p, size_t off) {
  T v;
  memcpy(&v, p + off, sizeof(T));
  return v;
}

// DCS's own rule with a collection (the form 2.9.32 calls): the index DCS merges into, or -1 (it appends).
inline int64_t DcsMergeIndex(const Call& c) {
  const size_t n = SampleCount(c.ctx);
  for (size_t i = 0; i < n; ++i) {
    const uint8_t* s = Sample(c.ctx, i);
    const uint8_t* sci = At<uint8_t*>(s, kSmCi);
    if (c.p5[0]) {
      if (!s[kSmP5] || !sci) continue;
      const int32_t tag = At<int32_t>(c.ci, kCiTag);
      if (tag != At<int32_t>(sci, kCiTag) || tag == -1) continue;
    }
    if (!c.p5[1]) return static_cast<int64_t>(i);
    if (sci && At<uint8_t*>(sci, kCiVol) == At<uint8_t*>(c.ci, kCiVol)) return static_cast<int64_t>(i);
  }
  return -1;
}

// DCS's semantic-list rule (+0xcb9a3): equal when either list is missing; else the same count and every string of the
// sample's list found in the new one. MSVC std::string: 32 bytes, inline buffer below 16 characters, size at +0x10.
inline bool SemanticsEqual(const uint8_t* sampleList, const uint8_t* newList) {
  if (!sampleList || !newList) return true;
  const uint8_t* sb = At<uint8_t*>(sampleList, 0);
  const uint8_t* se = At<uint8_t*>(sampleList, 8);
  const uint8_t* nb = At<uint8_t*>(newList, 0);
  const uint8_t* ne = At<uint8_t*>(newList, 8);
  if (((se - sb) ^ (ne - nb)) & ~static_cast<intptr_t>(0x1f)) return false;
  if (sb == se) return true;
  if (nb == ne) return false;
  for (const uint8_t* a = sb; a != se; a += 32) {
    const uint64_t la = At<uint64_t>(a, 0x10), ca = At<uint64_t>(a, 0x18);
    const uint8_t* da = ca > 15 ? At<uint8_t*>(a, 0) : a;
    bool found = false;
    for (const uint8_t* b = nb; b != ne && !found; b += 32) {
      const uint64_t lb = At<uint64_t>(b, 0x10), cb = At<uint64_t>(b, 0x18);
      const uint8_t* db = cb > 15 ? At<uint8_t*>(b, 0) : b;
      found = la == lb && (la == 0 || memcmp(da, db, la) == 0);
    }
    if (!found) return false;
  }
  return true;
}

enum Why : uint8_t {
  kMerge = 0,     // merged (mode 3: would merge)
  kNotWater,      // not a water collection: DCS as is (never counted)
  kDcsMerges,     // DCS's own rule merges it somewhere: DCS as is
  kNoMain,        // no earlier non-water sample with the same camera kind, world matrix and position
  kDiffer,        // the main sample differs in a field DCS compares (bits in Decision::differ)
  kOutside,       // the water polytope is not inside the main one by the margin
  kDecode,        // a plane block is not a usable convex volume
  kNotDry,        // mode 2: W1 did not leave the view out in its last decision
  kNoView,        // mode 2: the view could not be matched to one of W1's four
  kFault,         // an access faulted (SEH): DCS as is
  kWhyCount
};
inline const char* WhyName(int w) {
  static const char* const k[kWhyCount] = {"merge", "not_water", "dcs_merges", "no_main", "differ",
                                           "outside", "decode", "not_dry", "no_view", "fault"};
  return w >= 0 && w < kWhyCount ? k[w] : "?";
}
// Decision::differ bits.
enum : uint32_t {
  kDfDist = 1, kDfOpt = 2, kDfInts = 4, kDfSem = 8, kDfP5 = 16, kDfB0 = 32, kDfB30 = 64
};
struct Decision {
  Why why = kNotWater;
  int64_t index = -1;  // the main sample (kMerge, kDiffer, kOutside, kDecode, kNotDry, kNoView)
  uint32_t differ = 0;
  Fit fit[3];
  bool inside = false;
};

// The view's main sample: the first earlier sample of a non-water collection with the same camera kind, world matrix
// and position (bit for bit). -1: none.
inline int64_t FindMain(const Call& c) {
  const size_t n = SampleCount(c.ctx);
  const int32_t kind = At<int32_t>(c.cam, kCamKind);
  for (size_t i = 0; i < n; ++i) {
    const uint8_t* s = Sample(c.ctx, i);
    const uint8_t* scam = At<uint8_t*>(s, kSmCam);
    const uint8_t* sci = At<uint8_t*>(s, kSmCi);
    if (!scam || !sci || IsWater(At<uint16_t>(sci, 0))) continue;
    if (At<int32_t>(scam, kCamKind) != kind) continue;
    if (memcmp(scam + kCamWorld, c.cam + kCamWorld, 16 * sizeof(double)) != 0) continue;
    if (memcmp(scam + kCamPos, c.cam + kCamPos, 3 * sizeof(float)) != 0) continue;
    return static_cast<int64_t>(i);
  }
  return -1;
}
inline uint32_t DifferBits(const uint8_t* s, const Call& c) {
  uint32_t d = 0;
  if (At<double>(s, kSmDist) != At<double>(c.params, kPrDist)) d |= kDfDist;
  if (At<int32_t>(s, kSmOpt) != At<int32_t>(c.params, kPrOpt)) d |= kDfOpt;
  if (At<int32_t>(s, kSmI0) != At<int32_t>(c.params, kPrI0) || At<int32_t>(s, kSmI1) != At<int32_t>(c.params, kPrI1))
    d |= kDfInts;
  if (!SemanticsEqual(At<uint8_t*>(s, kSmSem), At<uint8_t*>(c.params, kPrSem))) d |= kDfSem;
  if (memcmp(s + kSmP5, c.p5, 3) != 0) d |= kDfP5;
  if (s[kSmP4b0] != c.params[kPrB0]) d |= kDfB0;
  if (s[kSmP4b30] != c.params[kPrB30]) d |= kDfB30;
  return d;
}
// Containment of the water camera in the main camera, on the camera's three plane blocks. The world block (+0x1c8) is
// moved to the camera position first (both cameras share it: FindMain).
inline void FitBlocks(const uint8_t* mainCam, const uint8_t* waterCam, Fit out[3], bool* inside, bool* decoded) {
  *inside = true, *decoded = true;
  for (int b = 0; b < 3; ++b) {
    Pl po[kMaxPl], pw[kMaxPl];
    // Each block in its own frame (world, position-relative or camera space): moved to the main frustum's apex first,
    // so the vertices are solved without the large coordinates' rounding.
    bool ok = false;
    const int n0 = ReadPlanes(mainCam + kCamBlocks[b], po);
    const V3 o = n0 ? LocalOrigin(po, n0, &ok) : V3{};
    const int no = ok ? ReadPlanes(mainCam + kCamBlocks[b], po, o) : 0;
    const int nw = ok ? ReadPlanes(waterCam + kCamBlocks[b], pw, o) : 0;
    out[b] = Contain(po, no, pw, nw);
    if (!out[b].verts) *decoded = false;
    if (!out[b].inside) *inside = false;
  }
}

// The decision for one call (modes 1 and 3: containment; mode 2: dryView = W1 left the view out). No write.
inline Decision Decide(const Call& c, int mode, bool dryView, bool viewKnown) {
  Decision d;
  if (!c.ci || !c.p5 || !c.cam || !c.params || !IsWater(At<uint16_t>(c.ci, 0))) return d;
  if (DcsMergeIndex(c) >= 0) {
    d.why = kDcsMerges;
    return d;
  }
  d.index = FindMain(c);
  if (d.index < 0) {
    d.why = kNoMain;
    return d;
  }
  const uint8_t* s = Sample(c.ctx, static_cast<size_t>(d.index));
  d.differ = DifferBits(s, c);
  bool decoded = true;
  FitBlocks(At<uint8_t*>(s, kSmCam), c.cam, d.fit, &d.inside, &decoded);
  if (d.differ) {
    d.why = kDiffer;
    return d;
  }
  if (mode == 2) {
    d.why = !viewKnown ? kNoView : dryView ? kMerge : kNotDry;
    return d;
  }
  d.why = !decoded ? kDecode : d.inside ? kMerge : kOutside;
  return d;
}
// DCS's merge, as +0xcbb93 does it: the flags into the sample, its index returned.
inline int ApplyMerge(const Call& c, int64_t index) {
  uint8_t* s = Sample(c.ctx, static_cast<size_t>(index));
  uint64_t f = At<uint64_t>(s, kSmFlags) | c.flags;
  memcpy(s + kSmFlags, &f, sizeof(f));
  return static_cast<int>(index);
}

// ---------------------------------------------------------------------------------------------------------------------
// The hook (TerrainParser's thread)
// ---------------------------------------------------------------------------------------------------------------------
using AddFn = int(__fastcall*)(uint8_t* ctx, uint8_t* cam, uint64_t flags, uint8_t* params, const uint8_t* p5, uint8_t* ci);
std::atomic<int> g_mode{0};             // 0 off (pass-through), 1 merge if contained, 2 dry views (W1), 3 observe
std::atomic<int> g_wanted{0};           // the key (kill switch applied)
std::atomic<int> g_logEvery{0};         // [Water] FrustumLogEvery
std::atomic<int> g_logSec{10};          // [Water] MergeLogSec
std::atomic<bool> g_installed{false};
std::atomic<bool> g_refused{false};     // the build check failed: never again this session
// InstallDetour sets the trampoline before it points the slot at the hook (one interlocked exchange): the hook reads it.
dlssv::Detour g_detour{"water merge"};
inline AddFn Orig() { return reinterpret_cast<AddFn>(g_detour.tramp); }

// Counters (window: the worker takes and logs the differences).
std::atomic<uint64_t> g_cParses{0}, g_cWater{0}, g_cWhy[kWhyCount]{}, g_cMerged{0}, g_cSaved{0}, g_cDiffer[8]{};
std::atomic<int64_t> g_clrMinMicroDeg{INT64_MAX};  // window min of the merge test's clearance (micro-degrees)

// Per parse: the water volumes already merged (the 0x1f / 0x20 collections of a view share the 0x1e one's volume:
// one sample saved per volume) and the decision per volume (the same camera: decided once).
struct ParseState {
  const uint8_t* ctx = nullptr;
  uint64_t parse = 0;
  struct E {
    const uint8_t* vol;
    Decision d;
    bool merged;
  };
  E e[16];
  int n = 0;
};
std::mutex g_parseMu;
ParseState g_ps[4];  // a few contexts at once (main, mirrors)

// Mode 2: the HMD view (W1's order) whose camera matches the water volume's (corner directions, any order).
int MatchView(const uint8_t* waterVol) {
  if (!waterVol) return -1;
  const Frustum f = DecodeFrustum(waterVol);
  if (!f.valid) return -1;
  w1cam::Cam cams[4];
  if (!w1cam::ReadLatest(cams)) return -1;
  double best = 1e9, second = 1e9;
  int bv = -1;
  for (int v = 0; v < 4; ++v) {
    if (!cams[v].ok) continue;
    double err = 0;
    for (int i = 0; i < 4; ++i) {
      double m = 1e9;
      for (int k = 0; k < 4; ++k) {
        const double dx = f.corners[i].x - cams[v].c[k][0], dy = f.corners[i].y - cams[v].c[k][1],
                     dz = f.corners[i].z - cams[v].c[k][2];
        m = (std::min)(m, std::sqrt(dx * dx + dy * dy + dz * dz));
      }
      err += m;
    }
    if (err < best) second = best, best = err, bv = v;
    else if (err < second) second = err;
  }
  return best < 0.1 && second > 3 * best ? bv : -1;
}
bool DryView(int v) {
  if (v < 0 || v >= w1::kViews || w1::g_mode.load(std::memory_order_relaxed) != 3) return false;
  if (!w1::g_leftOut[v].load(std::memory_order_acquire)) return false;
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  const int64_t at = w1::g_leftOutQpc[v].load(std::memory_order_relaxed);
  return at && (q.QuadPart - at) * g_qpcToUs < 100000.0;
}

void LogSample(uint64_t parse, const Call& c, const Decision& d) {
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  double sx = 0, sy = 0, df = At<double>(c.params, kPrDist);
  if (d.index >= 0) {
    const uint8_t* mc = At<uint8_t*>(Sample(c.ctx, static_cast<size_t>(d.index)), kSmCam);
    const double* pm = reinterpret_cast<const double*>(mc + kCamProj);
    const double* pw = reinterpret_cast<const double*>(c.cam + kCamProj);
    sx = pm[0] != 0 ? pw[0] / pm[0] : 0, sy = pm[5] != 0 ? pw[5] / pm[5] : 0;
  }
  auto deg = [](const Fit& f) { return f.verts ? f.clrDeg : 0.0; };
  auto met = [](const Fit& f) { return f.verts ? f.clrM : 0.0; };
  Log("water sample: parse=%llu qpc=%lld idx=%lld sh=0x%x why=%s inside=%d clr_deg=%.6f,%.6f,%.6f clr_m=%.4f,%.4f,%.4f "
      "differ=%u proj_sx=%.9f proj_sy=%.9f df=%.9g",
      static_cast<unsigned long long>(parse), static_cast<long long>(q.QuadPart), static_cast<long long>(d.index),
      At<uint16_t>(c.ci, 0), WhyName(d.why), d.inside ? 1 : 0, deg(d.fit[0]), deg(d.fit[1]), deg(d.fit[2]),
      met(d.fit[0]), met(d.fit[1]), met(d.fit[2]), d.differ, sx, sy, df);
}

// The decision under SEH (no C++ objects with destructors here): a fault leaves DCS as is.
int GuardedDecide(const Call& c, int mode, bool dry, bool known, Decision* out) {
  __try {
    *out = Decide(c, mode, dry, known);
    return 1;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}
int GuardedLogSample(uint64_t parse, const Call& c, const Decision& d) {
  __try {
    LogSample(parse, c, d);
    return 1;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}
int GuardedCount(const uint8_t* ctx, size_t* n) {
  __try {
    *n = SampleCount(ctx);
    return 1;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

int __fastcall Hook(uint8_t* ctx, uint8_t* cam, uint64_t flags, uint8_t* params, const uint8_t* p5, uint8_t* ci) {
  const AddFn orig = Orig();
  const int mode = g_mode.load(std::memory_order_relaxed);
  if (!mode || !ci || !ctx) return orig(ctx, cam, flags, params, p5, ci);
  size_t count = 0;
  if (!GuardedCount(ctx, &count)) return orig(ctx, cam, flags, params, p5, ci);
  // A parse starts with an empty sample list: the per-parse state restarts.
  uint16_t shading = 0;
  if (!dlssv::SafeRead(ci, &shading, sizeof(shading))) return orig(ctx, cam, flags, params, p5, ci);
  if (count == 0) {
    g_cParses.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(g_parseMu);
    ParseState* slot = nullptr;
    for (ParseState& p : g_ps)
      if (p.ctx == ctx) slot = &p;
    if (!slot)
      for (ParseState& p : g_ps)
        if (!slot || p.parse < slot->parse) slot = &p;
    slot->ctx = ctx, slot->n = 0, slot->parse = g_cParses.load(std::memory_order_relaxed);
  }
  if (!IsWater(shading)) return orig(ctx, cam, flags, params, p5, ci);
  g_cWater.fetch_add(1, std::memory_order_relaxed);
  const Call c{ctx, cam, flags, params, p5, ci};
  uint8_t* vol = nullptr;
  dlssv::SafeRead(ci + kCiVol, &vol, sizeof(vol));
  // The same water volume earlier in this parse (0x1f / 0x20 after 0x1e): the camera is the same, so is the decision;
  // DCS's own rule is checked again (when the first was not merged, DCS merges these into its sample).
  Decision d;
  bool cached = false, seenMerged = false;
  uint64_t parse = 0;
  {
    std::lock_guard<std::mutex> lock(g_parseMu);
    for (ParseState& p : g_ps) {
      if (p.ctx != ctx) continue;
      parse = p.parse;
      for (int i = 0; i < p.n; ++i)
        if (p.e[i].vol == vol) d = p.e[i].d, cached = true, seenMerged = p.e[i].merged;
    }
  }
  int view = -1;
  if (mode == 2) view = MatchView(vol);
  if (!cached || !seenMerged) {
    const int ok = GuardedDecide(c, mode, DryView(view), view >= 0, &d);
    if (!ok) {
      d = Decision();
      d.why = kFault;
    }
  }
  g_cWhy[d.why].fetch_add(1, std::memory_order_relaxed);
  for (int b = 0; b < 8; ++b)
    if (d.differ & (1u << b)) g_cDiffer[b].fetch_add(1, std::memory_order_relaxed);
  if (d.fit[0].verts && d.why != kDcsMerges) {
    double m = d.fit[0].clrDeg;
    for (const Fit& f : d.fit)
      if (f.verts) m = (std::min)(m, f.clrDeg);
    const int64_t micro = static_cast<int64_t>(m * 1e6);
    int64_t cur = g_clrMinMicroDeg.load(std::memory_order_relaxed);
    while (micro < cur && !g_clrMinMicroDeg.compare_exchange_weak(cur, micro, std::memory_order_relaxed)) {
    }
  }
  const int every = g_logEvery.load(std::memory_order_relaxed);
  if (every > 0 && !cached && (parse % static_cast<uint64_t>(every)) == 0) GuardedLogSample(parse, c, d);
  const bool doMerge = d.why == kMerge && mode != 3;
  if (!cached) {
    std::lock_guard<std::mutex> lock(g_parseMu);
    for (ParseState& p : g_ps)
      if (p.ctx == ctx && p.n < 16) p.e[p.n++] = {vol, d, doMerge};
  }
  if (!doMerge) return orig(ctx, cam, flags, params, p5, ci);
  g_cMerged.fetch_add(1, std::memory_order_relaxed);
  if (!seenMerged) g_cSaved.fetch_add(1, std::memory_order_relaxed);
  if (mode == 2 && view >= 0) w1::g_mergedDry[view].store(1, std::memory_order_release);
  return ApplyMerge(c, d.index);
}

// Worker / config thread. The build check and the detour, once; refused builds are never tried again.
bool Install() {
  if (g_installed.load()) return true;
  if (g_refused.load()) return false;
  auto* vis = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"Visualizer.dll"));
  if (!vis) return false;  // not loaded yet: the worker tries again
  std::string why = CheckImage(vis, kVisImage, kCode, sizeof(kCode) / sizeof(kCode[0]));
  uint8_t first[kPrologueLen] = {};
  if (why.empty() && (!dlssv::SafeRead(vis + kMergeRva, first, sizeof(first)) || !PrologueOk(first)))
    why = "the sample add's first bytes are not stock (another program's patch)";
  if (!why.empty()) {
    g_refused = true;
    Log("water merge: not installed: Visualizer.dll %s; DCS's terrain samples run as usual", why.c_str());
    return false;
  }
  const int r = dlssv::InstallDetour(vis + kMergeRva, reinterpret_cast<void*>(&Hook), &g_detour);
  if (r < 0) {
    g_refused = true;
    Log("water merge: not installed: Visualizer+0x%x %s; DCS's terrain samples run as usual", kMergeRva,
        dlssv::DetourError(r));
    return false;
  }
  g_installed = true;
  Log("water merge: hook in at Visualizer+0x%x (%s; DCS 2.9.32.30490 checked byte for byte)", kMergeRva,
      r == 1 ? "patched" : "an earlier payload's patch taken up");
  return true;
}

inline int SanitizeMode(int m) { return m >= 1 && m <= 3 ? m : 0; }
inline const char* ModeText(int m) {
  return m == 0 ? "off"
       : m == 1 ? "merge a view's water sample into its main sample when the water frustum is inside the main one"
       : m == 2 ? "merge a view's water sample only while W1's no-submit mode leaves the view out (fallback)"
                : "observe: every decision taken and counted, DCS untouched";
}
// Worker / config thread (live: every ini reload and the worker's tick). mode: the key, kill switch applied.
void Apply(int mode, int logEvery, int logSec) {
  mode = SanitizeMode(mode);
  g_logEvery = (std::max)(0, logEvery);
  g_logSec = (std::max)(1, logSec);
  g_wanted = mode;
  if (mode && !Install()) mode = 0;  // not loaded yet (tried again next tick) or refused (logged once)
  const int was = g_mode.exchange(mode);
  if (mode == was) return;
  Log("water merge: [Water] MergeWaterSample=%d (%s)", mode, ModeText(mode));
  if (mode == 2 && w1::g_mode.load() != 3)
    Log("water merge: mode 2 merges only views W1 leaves out: [Water] SkipHiddenWater is %d, not 3: nothing merges",
        w1::g_mode.load());
}

// Worker: the window line every MergeLogSec while installed.
struct Snap {
  uint64_t parses = 0, water = 0, why[kWhyCount] = {}, merged = 0, saved = 0, drawn[4] = {};
  int64_t qpc = 0;
};
Snap Take() {
  Snap s;
  s.parses = g_cParses.load(), s.water = g_cWater.load(), s.merged = g_cMerged.load(), s.saved = g_cSaved.load();
  for (int i = 0; i < kWhyCount; ++i) s.why[i] = g_cWhy[i].load();
  for (int v = 0; v < 4; ++v) s.drawn[v] = w1::g_cMergedDrawn[v].load();
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  s.qpc = q.QuadPart;
  return s;
}
std::string WindowLine(int mode, const Snap& a, const Snap& b, double sec, double clrMinDeg) {
  const uint64_t parses = b.parses - a.parses;
  uint64_t w[kWhyCount];
  for (int i = 0; i < kWhyCount; ++i) w[i] = b.why[i] - a.why[i];
  const uint64_t engaged = w[kMerge] + w[kDiffer] + w[kOutside] + w[kDecode] + w[kNotDry] + w[kNoView];
  char t[640];
  snprintf(t, sizeof(t),
           "water merge: mode=%d qpc=%lld..%lld sec=%.1f parses=%llu water=%llu dcs_merged=%llu engaged=%llu merge_ok=%llu "
           "merged=%llu samples_saved=%llu per_parse=%.2f kept: no_main=%llu differ=%llu outside=%llu decode=%llu "
           "not_dry=%llu no_view=%llu fault=%llu clr_deg_min=%.6f merged_drawn=%llu/%llu/%llu/%llu",
           mode, static_cast<long long>(a.qpc), static_cast<long long>(b.qpc), sec, static_cast<unsigned long long>(parses),
           static_cast<unsigned long long>(b.water - a.water), static_cast<unsigned long long>(w[kDcsMerges]),
           static_cast<unsigned long long>(engaged), static_cast<unsigned long long>(w[kMerge]),
           static_cast<unsigned long long>(b.merged - a.merged),
           static_cast<unsigned long long>(b.saved - a.saved),
           parses ? static_cast<double>(b.saved - a.saved) / static_cast<double>(parses) : 0.0,
           static_cast<unsigned long long>(w[kNoMain]), static_cast<unsigned long long>(w[kDiffer]),
           static_cast<unsigned long long>(w[kOutside]), static_cast<unsigned long long>(w[kDecode]),
           static_cast<unsigned long long>(w[kNotDry]), static_cast<unsigned long long>(w[kNoView]),
           static_cast<unsigned long long>(w[kFault]), clrMinDeg,
           static_cast<unsigned long long>(b.drawn[0] - a.drawn[0]), static_cast<unsigned long long>(b.drawn[1] - a.drawn[1]),
           static_cast<unsigned long long>(b.drawn[2] - a.drawn[2]), static_cast<unsigned long long>(b.drawn[3] - a.drawn[3]));
  return t;
}
void WorkerTick() {
  static Snap last;
  static bool have = false;
  static ULONGLONG lastTick = 0;
  if (!g_installed.load()) return;
  const ULONGLONG now = GetTickCount64();
  if (!have) {
    last = Take(), have = true, lastTick = now;
    return;
  }
  if (now - lastTick < static_cast<ULONGLONG>(g_logSec.load()) * 1000) return;
  const Snap s = Take();
  const double sec = (now - lastTick) / 1000.0;
  lastTick = now;
  const int64_t mn = g_clrMinMicroDeg.exchange(INT64_MAX);
  if (s.water != last.water || s.parses != last.parses)
    Log("%s", WindowLine(g_mode.load(), last, s, sec, mn == INT64_MAX ? 0.0 : mn / 1e6).c_str());
  last = s;
}
void Shutdown() {
  g_mode = 0;
  g_waterTap.store(nullptr, std::memory_order_release);
  dlssv::Release(&g_detour);  // pass-through; the patch and pages stay for the next payload
}

// ---------------------------------------------------------------------------------------------------------------------
// 1. The exactness instrument on the collect hook (no hook of its own)
// ---------------------------------------------------------------------------------------------------------------------
uint64_t g_tapFrames = 0;  // collect calls with four views (the tap's own frame count)

// The water volumes of one HMD view: the shading 0x1e collection whose volume's frustum has the main view's apex
// (within 1 mm) and direction (forward dot > 0.99999).
struct WaterOf {
  int ci = -1;
  uint16_t shading = 0;
  bool share = true;  // 0x1f / 0x20 collections of the view use the same volume pointer
};
std::string Floats(const float* m, int n) {
  std::string s;
  char b[24];
  for (int i = 0; i < n; ++i) {
    snprintf(b, sizeof(b), i ? ",%.9g" : "%.9g", m[i]);
    s += b;
  }
  return s;
}
std::string PlaneText(const uint8_t* block) {
  std::string s;
  const int n = *reinterpret_cast<const int32_t*>(block + kPlaneCount);
  char b[160];
  snprintf(b, sizeof(b), "n=%d", n);
  s += b;
  for (int i = 0; i < n && i < kMaxPl; ++i) {
    const double* p = reinterpret_cast<const double*>(block + i * kPlaneStride);
    snprintf(b, sizeof(b), " p%d=%.17g,%.17g,%.17g,%.17g", i, p[0], p[1], p[2], p[3]);
    s += b;
  }
  return s;
}
// One view: the three lines. mainCi / waterCi: CollectionInfo pointers.
void LogView(uint64_t f, int v, int mainIdx, const uint8_t* mainCi, int waterIdx, const uint8_t* waterCi, bool share) {
  const uint8_t* mv = *reinterpret_cast<uint8_t* const*>(mainCi + kCiVol);
  const uint8_t* wv = *reinterpret_cast<uint8_t* const*>(waterCi + kCiVol);
  const Frustum fm = DecodeFrustum(mv);
  if (!fm.valid) return;
  const V3 apex{fm.apex.x, fm.apex.y, fm.apex.z};
  Pl po[kMaxPl], pw[kMaxPl];
  const int no = ReadPlanes(mv, po, apex), nw = ReadPlanes(wv, pw, apex);
  const Fit fit = Contain(po, no, pw, nw);
  double side[4] = {0, 0, 0, 0};
  SideClearances(po, no, pw, nw, V3{}, V3{fm.forward.x, fm.forward.y, fm.forward.z}, V3{0, 1, 0}, side);
  bool nearEq = false;
  for (int j = 0; j < no; ++j)
    for (int i = 0; i < nw; ++i)
      if (SamePlane(po[j], pw[i]) && Dot(po[j].n, V3{fm.forward.x, fm.forward.y, fm.forward.z}) > 0.95) nearEq = true;
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  Log("water frustum: f=%llu qpc=%lld v=%d main=%d water=%d sh=0x%x share=%d inside=%d clr_deg=%.6f clr_m=%.4f "
      "side_deg=%.6f,%.6f,%.6f,%.6f near_eq=%d far=%.1f/%.1f lod=%.9g/%.9g lodflag=%u/%u",
      static_cast<unsigned long long>(f), static_cast<long long>(q.QuadPart), v, mainIdx, waterIdx,
      *reinterpret_cast<const uint16_t*>(waterCi), share ? 1 : 0, fit.inside ? 1 : 0, fit.verts ? fit.clrDeg : 0.0,
      fit.verts ? fit.clrM : 0.0, side[0], side[1], side[2], side[3], nearEq ? 1 : 0,
      *reinterpret_cast<const double*>(mv + kVolDistanceMax), *reinterpret_cast<const double*>(wv + kVolDistanceMax),
      *reinterpret_cast<const float*>(mainCi + kCiLod), *reinterpret_cast<const float*>(waterCi + kCiLod),
      mainCi[kCiLodFlag], waterCi[kCiLodFlag]);
  Log("water planes: f=%llu v=%d which=main %s", static_cast<unsigned long long>(f), v, PlaneText(mv).c_str());
  Log("water planes: f=%llu v=%d which=water %s", static_cast<unsigned long long>(f), v, PlaneText(wv).c_str());
  Log("water proj: f=%llu v=%d pm=%s pw=%s vpm=%s vpw=%s", static_cast<unsigned long long>(f), v,
      Floats(reinterpret_cast<const float*>(mainCi + kCiProj), 16).c_str(),
      Floats(reinterpret_cast<const float*>(waterCi + kCiProj), 16).c_str(),
      Floats(reinterpret_cast<const float*>(mainCi + kCiViewProj), 16).c_str(),
      Floats(reinterpret_cast<const float*>(waterCi + kCiViewProj), 16).c_str());
}
// The collect tap (views.inc Prepare, before any volume of ours is swapped in). HMD view order as w1cam: the two
// periphery views in collect order, then their focus partners.
void OnCollect(uint32_t count, const uint8_t* infos, const std::vector<ViewInfo>& views) {
  const int every = g_logEvery.load(std::memory_order_relaxed);
  if (every <= 0 || views.size() < 4) return;
  const uint64_t f = ++g_tapFrames;
  if (f % static_cast<uint64_t>(every)) return;
  const ViewInfo* per[2] = {};
  int np = 0;
  for (const ViewInfo& v : views)
    if (v.role == 1 && v.partner >= 0 && np < 2) per[np++] = &v;
  if (np != 2) return;
  const ViewInfo* hmd[4] = {per[0], per[1], &views[per[0]->partner], &views[per[1]->partner]};
  for (int k = 0; k < 4; ++k) {
    if (!hmd[k]->fr.valid) continue;
    const uint8_t* mci = infos + static_cast<size_t>(hmd[k]->index) * kCollectionInfoStride;
    int best = -1;
    double bestDist = 1e-3;
    const uint8_t* bestVol = nullptr;
    for (uint32_t i = 0; i < count; ++i) {
      const uint8_t* ci = infos + static_cast<size_t>(i) * kCollectionInfoStride;
      if (*reinterpret_cast<const uint16_t*>(ci) != 0x1e) continue;
      const uint8_t* vol = *reinterpret_cast<uint8_t* const*>(ci + kCiVol);
      if (!vol) continue;
      const Frustum fw = DecodeFrustum(vol);
      if (!fw.valid || Dot(fw.forward, hmd[k]->fr.forward) < 0.99999) continue;
      const double dist = ::Len(fw.apex - hmd[k]->fr.apex);
      if (dist <= bestDist) bestDist = dist, best = static_cast<int>(i), bestVol = vol;
    }
    if (best < 0) continue;
    bool share = true;
    for (uint32_t i = 0; i < count; ++i) {
      const uint8_t* ci = infos + static_cast<size_t>(i) * kCollectionInfoStride;
      const uint16_t sh = *reinterpret_cast<const uint16_t*>(ci);
      if (sh != 0x1f && sh != 0x20) continue;
      const uint8_t* vol = *reinterpret_cast<uint8_t* const*>(ci + kCiVol);
      const Frustum fw = vol && vol != bestVol ? DecodeFrustum(vol) : Frustum();
      if (fw.valid && Dot(fw.forward, hmd[k]->fr.forward) > 0.99999 && ::Len(fw.apex - hmd[k]->fr.apex) < 1e-3)
        share = false;  // a water collection of this view with a volume of its own
    }
    LogView(f, k, hmd[k]->index, mci, best, infos + static_cast<size_t>(best) * kCollectionInfoStride, share);
  }
}
void ApplyTap(int every) {
  g_logEvery = (std::max)(0, every);
  g_waterTap.store(every > 0 ? &OnCollect : nullptr, std::memory_order_release);
}

// ---------------------------------------------------------------------------------------------------------------------
// 3. DCS's "render waits for logic" timer ([Log] LogicWait)
// ---------------------------------------------------------------------------------------------------------------------
// The sync object (Visualizer static +0x2ef508, null without multithreading.syncLogicRenderThreads) [P +0xbabc0]:
// +0x46c calls (u32, every frame), +0x474 waits (u32, frames the render thread waited), +0x47c the last wait (float,
// seconds; 0 when it did not wait), +0x480 / +0x488 the mean wait of the waited frames (float / double).
namespace lwait {
constexpr size_t kCalls = 0x46c, kWaits = 0x474, kLast = 0x47c, kMeanF = 0x480, kMeanD = 0x488;
std::atomic<const uint8_t* const*> g_slot{nullptr};  // &static (in Visualizer.dll), set by Install
std::atomic<int> g_state{0};                   // 0 off, 1 on, -1 refused (logged once)
constexpr uint32_t kRing = 4096;
float g_ring[kRing];                           // ms per sampled frame (the collect hook's main frames)
std::atomic<uint64_t> g_n{0};
uint32_t g_lastCalls = 0;                       // collect hook thread only

struct Raw {
  bool ok = false;
  uint32_t calls = 0, waits = 0;
  float last = 0;
  double mean = 0;
};
Raw ReadRaw(const uint8_t* const* slot) {
  Raw r;
  __try {
    const uint8_t* p = slot ? *slot : nullptr;
    if (!p) return r;
    r.calls = *reinterpret_cast<const volatile uint32_t*>(p + kCalls);
    r.waits = *reinterpret_cast<const volatile uint32_t*>(p + kWaits);
    r.last = *reinterpret_cast<const volatile float*>(p + kLast);
    r.mean = *reinterpret_cast<const volatile double*>(p + kMeanD);
    r.ok = true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    r.ok = false;
  }
  return r;
}
uint64_t g_from = 0;  // the ring position and DCS's counters at the last line (worker)
Raw g_prev;
inline void Begin(const uint8_t* const* slot) {
  g_prev = ReadRaw(slot);
  g_from = g_n.load(std::memory_order_acquire);
  g_slot = slot;
  g_state = 1;
}
// The build check (on any build but 2.9.32.30490's: nothing read, one line). slotOverride: tests.
bool Install(const uint8_t* const* slotOverride = nullptr) {
  if (slotOverride) {
    Begin(slotOverride);
    return true;
  }
  if (g_state.load() == 1) return true;
  if (g_state.load() < 0) return false;
  auto* vis = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"Visualizer.dll"));
  if (!vis) return false;
  static bool checked = false;  // the code is checked once; a key toggled off and on only starts reading again
  if (!checked) {
    const std::string why = CheckImage(vis, kVisImage, kSyncCode, sizeof(kSyncCode) / sizeof(kSyncCode[0]));
    if (!why.empty()) {
      g_state = -1;
      Log("logic wait: not read: Visualizer.dll %s", why.c_str());
      return false;
    }
    checked = true;
    Log("logic wait: reading DCS's render-waits-for-logic timer (Visualizer+0x%x, DCS 2.9.32.30490 checked)", kSyncPtrRva);
  }
  Begin(reinterpret_cast<uint8_t* const*>(vis + kSyncPtrRva));
  return true;
}
// The collect hook, every main frame: the last wait once per DCS frame (its call counter moved).
inline void OnFrame() {
  if (g_state.load(std::memory_order_relaxed) != 1) return;
  const Raw r = ReadRaw(g_slot.load(std::memory_order_relaxed));
  if (!r.ok || r.calls == g_lastCalls) return;
  g_lastCalls = r.calls;
  const uint64_t n = g_n.fetch_add(1, std::memory_order_acq_rel);
  g_ring[n % kRing] = r.last * 1000.0f;
}
struct Window {
  uint64_t frames = 0, waited = 0;
  double mean = 0, p50 = 0, p95 = 0, max = 0;
  uint32_t calls = 0, waits = 0;
  double totalMs = 0, perFrameMs = 0, meanAllMs = 0;
  bool dcs = false;
};
// From the ring (frames [from, to)) and DCS's counters at both ends.
inline Window Compute(const std::vector<float>& ms, const Raw& a, const Raw& b) {
  Window w;
  std::vector<float> v(ms);
  w.frames = v.size();
  double sum = 0;
  for (float x : v) sum += x, w.waited += x > 0 ? 1 : 0;
  if (!v.empty()) {
    std::sort(v.begin(), v.end());
    w.mean = sum / v.size();
    w.p50 = v[(std::min)(v.size() - 1, v.size() / 2)];
    w.p95 = v[(std::min)(v.size() - 1, static_cast<size_t>(0.95 * v.size()))];
    w.max = v.back();
  }
  if (a.ok && b.ok && b.calls >= a.calls && b.waits >= a.waits) {
    w.dcs = true;
    w.calls = b.calls - a.calls, w.waits = b.waits - a.waits;
    w.totalMs = (b.mean * b.waits - a.mean * a.waits) * 1000.0;
    w.perFrameMs = w.calls ? w.totalMs / w.calls : 0;
    w.meanAllMs = b.mean * 1000.0;
  }
  return w;
}
inline std::string Line(const Window& w) {
  char t[400];
  snprintf(t, sizeof(t),
           "logic wait: frames=%llu waited=%llu (%.0f%%) ms mean/p50/p95/max=%.3f/%.3f/%.3f/%.3f dcs calls=%u waits=%u "
           "total_ms=%.1f per_frame_ms=%.3f mean_all_ms=%.3f%s",
           static_cast<unsigned long long>(w.frames), static_cast<unsigned long long>(w.waited),
           w.frames ? 100.0 * w.waited / w.frames : 0.0, w.mean, w.p50, w.p95, w.max, w.calls, w.waits, w.totalMs,
           w.perFrameMs, w.meanAllMs, w.dcs ? "" : " (DCS counters not read)");
  return t;
}
// perf_mon.h, right after each perf line.
void PerfTail() {
  if (g_state.load() != 1) return;
  const uint64_t to = g_n.load(std::memory_order_acquire);
  uint64_t from = g_from;
  if (to - from > kRing - 64) from = to - (kRing - 64);
  std::vector<float> ms;
  ms.reserve(static_cast<size_t>(to - from));
  for (uint64_t k = from; k < to; ++k) ms.push_back(g_ring[k % kRing]);
  g_from = to;
  const Raw now = ReadRaw(g_slot.load());
  if (!ms.empty()) Log("%s", Line(Compute(ms, g_prev, now)).c_str());
  g_prev = now;
}
// Worker / config thread.
void Apply(bool on) {
  if (on) Install();
  else if (g_state.load() == 1) g_state = 0;
}
}  // namespace lwait

}  // namespace wmerge
