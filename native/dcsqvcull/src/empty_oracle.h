// Empty indirect draws: a conservative CPU proof that a terrain instancer bucket gets no instance (rt-audit 2026-12-05
// lever L2, artifacts\empty-draws). Pure code: no D3D, no hooks. The live read-only oracle (rt_measure.h EmptyOracle)
// and its tests (test\empty_oracle_test.h, DCS's own Parse kernels on WARP) use it.
//
// What DCS does [V disassembly of metashaders/terrain/compute/computemanager.fx technique Parse, the two variants in the
// PC's metashaders2 cache: INSTANCER50 (5e048db0, DXBC 3d661783, "simple" input) and INSTANCER52 (276b8575, DXBC
// 81772a2e, "packed" input)]: one thread group per entry of the per-camera block list (t9 parse_indices, uploaded by the
// CPU before each chain), one thread per instance of the block (t8 parse_blocks: square position, lightsEnabled,
// instancesCount; t7 parse_input: 32 bytes per instance at (block << 7) | thread). For each instance:
//   type < 0 -> nothing.
//   p = inst.pos + (block.pos - TerrainContext_Origin); s = |X axis| (decoded); O = objects[type].
//   dist = ortho ? orthoCameraDistance : |lodZeroPos - p|.
//   gate: distanceCalculationOffset * max(s,1) + s * lodsMaxFarDistance * instancerFactor >= dist, else nothing.
//   realtime lights on (SharedParams word 198) and O.lightIndex >= 0: light records only, no instance.
//   sphere: centre p + bs.x*Xv + bs.y*Yv + bs.z*Zv (|Xv| = |Yv| = s, |Zv| = zlen), radius s * (ortho ? bs.w :
//     max(bs.w, |maxY / max(|sun.y|,0.2)| * |sun.xz|)); kept iff plane0 >= -r and no plane 1-5 < -r.
//   q = dist / (clamp(s, 1e-4, 1) * instancerFactor); opts = options | (lightsEnabled == 0 ? 2 : 0) | modelOptions.
//   LOD l < min(lodCount, 14), L = objectLods[lodStart + l]: skipped when (opts & 8) and !L.last; lo = (opts & 8 and
//     L.last) ? 0 : L.d.x; appended to mainBuffer with type = L.iFragment (the bucket: counts, offsets, fillindirect's
//     draw arguments) iff lo < q < L.d.w and (opts & L.mask) != 0 (and the buffer is not full).
//   parent (subObjectCount > 0 and q - objectRadius / (clamp(s) * f) < subObjectsMaxDistance): appended to the parents
//     buffer; addsubobjects makes one child per sub-object (subObjectData[subStart + k].subobject = child type) and
//     ParseChilds (not in a readable archive) culls the children into the same mainBuffer.
// The proof: a bucket is "possible" when some (listed block, type) record can pass every test above for some value
// inside its bounds; children: every LOD bucket of every sub-object type (transitively) of a type that can be a
// parent, which assumes ParseChilds emits a child only into its own LOD buckets (the per-frame check verifies it).
// Every comparison is widened by a float slack. Anything not finite or out of range counts as possible.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <algorithm>

namespace eoracle {

constexpr int kMaxLods = 14;  // LOD_COUNT=14: the kernel unrolls l = 0..13

#pragma pack(push, 4)
struct Obj {  // instancer2_objects, 64 bytes
  float lodsMaxFar, lodsMaxFarBlend, distOff, bs[4], maxY;
  int32_t lodCount, lodStart, subCount, subStart;
  float subMaxDist, objRadius;
  int32_t lightIndex, modelOptions;
};
struct Lod {  // instancer2_objectLods, 48 bytes
  float d[4];
  int32_t iFragment, gIndex, gStartVertex, gPrimCount, mask, last, d1, d2;
};
struct Block {  // parse_blocks, 20 bytes
  float pos[3];
  float lightsEnabled;
  uint32_t count;
};
struct SubObj {  // instancer2_subObjectData, 76 bytes
  float m[16];
  int32_t subobject;
  float farDist;
  int32_t isTraffic;
};
#pragma pack(pop)
static_assert(sizeof(Obj) == 64 && sizeof(Lod) == 48 && sizeof(Block) == 20 && sizeof(SubObj) == 76, "layouts");

enum Variant : int { kSimple = 0, kPacked = 1 };  // INSTANCER50 / INSTANCER52 input layouts

// One decoded instance (what the oracle needs of it).
struct Inst {
  int32_t type = -1;
  float pos[3] = {};
  float s = 0, zlen = 0;
  uint32_t options = 0;
};

inline float AsF(uint32_t u) {
  float f;
  memcpy(&f, &u, 4);
  return f;
}
inline float F16(uint32_t h) {  // f16tof32 of the low 16 bits
  h &= 0xffff;
  const uint32_t s = (h >> 15) << 31, e = (h >> 10) & 31, m = h & 1023;
  uint32_t u;
  if (e == 0) {
    if (!m) u = s;
    else {
      float v = std::ldexp(static_cast<float>(m), -24);
      return (h >> 15) ? -v : v;
    }
  } else if (e == 31) u = s | 0x7f800000u | (m << 13);
  else u = s | ((e + 112) << 23) | (m << 13);
  return AsF(u);
}

// The kernel's decode of t7 element w[8] (line by line after the disassembly; register names in comments).
inline Inst Decode(Variant v, const uint32_t* w) {
  Inst r;
  if (v == kSimple) {
    // type@0 pos@4 Xaxis@16 seed@24 options@28
    r.type = static_cast<int32_t>(w[0]);
    if (r.type < 0) return r;
    r.pos[0] = AsF(w[1]), r.pos[1] = AsF(w[2]), r.pos[2] = AsF(w[3]);
    const float xax = AsF(w[4]), xay = AsF(w[5]), seed = AsF(w[6]);
    r.options = w[7];
    const float h = (r.options & 1) ? seed : 0.0f;  // r3.x
    r.s = std::sqrt(h * h + xay * xay + xax * xax);   // |(r3.x, r3.y, r3.z)|
    r.zlen = std::sqrt(xay * xay + xax * xax);        // Z = (-Xaxis.y, 0, Xaxis.x)
    return r;
  }
  // packed: pos@0 typeOptions@12 seedScale@16 axis@20..28
  const uint32_t to = w[3];
  const uint32_t t = to & 0xffff;
  r.type = t == 0xffff ? -1 : static_cast<int32_t>(t);
  if (r.type < 0) return r;
  r.pos[0] = AsF(w[0]), r.pos[1] = AsF(w[1]), r.pos[2] = AsF(w[2]);
  const uint32_t seedScale = w[4], ax = w[5], ay = w[6], az = w[7];
  const float k = AsF(0x38000080u);
  // r0.xyw = lo16(ax, ay, az) - 0.5; r4.xzw = hi16(ax, ay, az) - 0.5
  const float axl = (static_cast<float>(ax & 0xffff) - 0.5f) * k - 1.0f;  // r6.x
  const float ayl = (static_cast<float>(ay & 0xffff) - 0.5f) * k - 1.0f;  // r6.y
  const float azl = (static_cast<float>(az & 0xffff) - 0.5f) * k - 1.0f;  // r6.z
  const float axh = (static_cast<float>(ax >> 16) - 0.5f) * k - 1.0f;     // r5.x
  const float ayh = (static_cast<float>(ay >> 16) - 0.5f) * k - 1.0f;     // r5.y
  const float azh = (static_cast<float>(az >> 16) - 0.5f) * k - 1.0f;     // r5.z
  const float sc = F16(seedScale >> 16) + 1.0f;                           // r0.x
  const bool flag = ((to >> 16) & 1) != 0;                                // r0.y
  r.options = to >> 16;
  const float r4x = sc * axl, r4z = sc * ayl;  // mul r4.xz, r0.xxxx, r6.xxyx
  // r7.xyz = (-r4.z, 0, r4.x); r8.xyz = sc * (axl, axh, ayl); r5.yzw = sc * (ayh, azl, azh) (swizzle yywz after
  // r5.w = azl); r4.y = raw az bits; r4.w = r7.x; r8.w = r5.y
  const float r7x = -r4z;
  const float r8y = sc * axh, r8z = sc * ayl, r8w = sc * ayh;
  // r6 = flag ? (r4.y, r4.z, r4.w, r4.x) : (r8.y, r8.z, r8.w, r8.x); s = |r6.xyw|; X axis = r6.wxy
  float x6, y6, z6, w6;
  if (flag) x6 = AsF(az), y6 = r4z, z6 = r7x, w6 = r4x;
  else x6 = r8y, y6 = r8z, z6 = r8w, w6 = sc * axl;
  r.s = std::sqrt(x6 * x6 + y6 * y6 + w6 * w6);
  // third axis r3.wyz: r3.w = r6.z; r3.yz = flag ? (r7.y = 0, r7.z = r4.x) : (r5.z = sc*azl, r5.w = sc*azh)
  float zy, zz;
  if (flag) zy = 0.0f, zz = r4x;
  else zy = sc * azl, zz = sc * azh;
  r.zlen = std::sqrt(z6 * z6 + zy * zy + zz * zz);
  return r;
}

// Bounds of the instances of one type inside one block.
struct Rec {
  int32_t type = -1;
  float sMin = 0, sMax = 0, zMax = 0;
  float pMin[3] = {}, pMax[3] = {};
  uint32_t optOr = 0;
  bool anyNo8 = false, any8 = false, bad = false;  // bad: a non-finite value (counts as everything)
};

// Records of one block's instances: w = the block's slice of t7 (min(count, 128) elements of 8 words; null = zeros).
inline void BuildBlockW(Variant v, const uint32_t* w128, const Block& blk, std::vector<Rec>& out) {
  out.clear();
  const uint32_t n = (std::min)(blk.count, 128u);
  for (uint32_t i = 0; i < n; ++i) {
    // out of range the GPU reads zeros: an instance of type 0 at the block's origin
    static const uint32_t zero[8] = {};
    const Inst in = Decode(v, w128 ? w128 + static_cast<size_t>(i) * 8 : zero);
    if (in.type < 0) continue;
    Rec* r = nullptr;
    for (Rec& x : out)
      if (x.type == in.type) {
        r = &x;
        break;
      }
    const bool fin = std::isfinite(in.s) && std::isfinite(in.zlen) && std::isfinite(in.pos[0]) &&
                     std::isfinite(in.pos[1]) && std::isfinite(in.pos[2]);
    if (!r) {
      out.push_back(Rec{});
      r = &out.back();
      r->type = in.type;
      r->sMin = r->sMax = in.s, r->zMax = in.zlen;
      for (int k = 0; k < 3; ++k) r->pMin[k] = r->pMax[k] = in.pos[k];
    } else {
      r->sMin = (std::min)(r->sMin, in.s), r->sMax = (std::max)(r->sMax, in.s), r->zMax = (std::max)(r->zMax, in.zlen);
      for (int k = 0; k < 3; ++k) r->pMin[k] = (std::min)(r->pMin[k], in.pos[k]), r->pMax[k] = (std::max)(r->pMax[k], in.pos[k]);
    }
    r->optOr |= in.options;
    (in.options & 8) ? (r->any8 = true) : (r->anyNo8 = true);
    if (!fin) r->bad = true;
  }
}
// Block b's slice of a whole t7 copy (count clamped to 128: the kernel's thread count); tmp holds a zero-padded slice
// when the block runs past the buffer's end.
inline const uint32_t* SliceOf(const uint32_t* t7, size_t t7Elems, uint32_t b, uint32_t count, std::vector<uint32_t>& tmp) {
  const size_t e0 = static_cast<size_t>(b) << 7, n = (std::min)(count, 128u);
  if (e0 + n <= t7Elems) return t7 + e0 * 8;
  tmp.assign(n * 8, 0);
  for (size_t i = 0; i < n && e0 + i < t7Elems; ++i) memcpy(&tmp[i * 8], t7 + (e0 + i) * 8, 32);
  return tmp.data();
}
inline void BuildBlock(Variant v, const uint32_t* t7, size_t t7Elems, const Block& blk, uint32_t b,
                       std::vector<Rec>& out) {
  std::vector<uint32_t> tmp;
  BuildBlockW(v, SliceOf(t7, t7Elems, b, blk.count, tmp), blk, out);
}

// The camera constants the kernel reads.
struct Cam {
  float lodZero[3] = {};    // SharedParams_lodZeroPos (cb10 byte 144)
  float sun[3] = {};        // SharedParams_sunDirectionWS (cb10 byte 704)
  uint32_t rtLights = 0;    // SharedParams_terrainRealtimeLights (cb10 byte 792)
  float planes[6][4] = {};  // TerrainContext_FrustumPlanes (cb11 byte 448)
  float origin[3] = {};     // TerrainContext_Origin (cb11 byte 560)
  int32_t ortho = 0;        // TerrainContext_orthoCamera (cb11 byte 704)
  float orthoDist = 0;      // TerrainContext_orthoCameraDistance (cb11 byte 708)
  float factor = 0;         // TerrainContext_instancerFactor (cb11 byte 992)
};
constexpr size_t kCb10Bytes = 796, kCb11Bytes = 996;
inline bool CamFrom(const uint8_t* cb10, size_t n10, const uint8_t* cb11, size_t n11, Cam& c) {
  if (n10 < kCb10Bytes || n11 < kCb11Bytes) return false;
  memcpy(c.lodZero, cb10 + 144, 12);
  memcpy(c.sun, cb10 + 704, 12);
  memcpy(&c.rtLights, cb10 + 792, 4);
  memcpy(c.planes, cb11 + 448, 96);
  memcpy(c.origin, cb11 + 560, 12);
  memcpy(&c.ortho, cb11 + 704, 4);
  memcpy(&c.orthoDist, cb11 + 708, 4);
  memcpy(&c.factor, cb11 + 992, 4);
  return true;
}

// Float slack: relative and absolute, applied to every bound before a comparison.
constexpr double kRel = 1e-5, kAbs = 1e-3;

struct Tables {
  const Obj* obj = nullptr;
  size_t nObj = 0;
  const Lod* lod = nullptr;
  size_t nLod = 0;
  const SubObj* sub = nullptr;  // may be null: then a possible parent makes every bucket possible
  size_t nSub = 0;
};

// Output of one camera's evaluation.
struct Result {
  std::vector<uint8_t> bucket;  // 1 = possibly non-empty (index = iFragment)
  std::vector<uint8_t> parent;  // 1 = this type can be a parent (index = type)
  bool all = false;             // something unbounded: every bucket possible
  const char* why = nullptr;    // ... what (empty_item_proof.h names its first; for the log)
  uint64_t recs = 0, recsPassed = 0, lodTests = 0;
  // mainBuffer.type = iFragment | 0xff000000; calccounters counts type & 0xffffff (below countsBufferSize)
  void Mark(int32_t f) {
    const size_t b = static_cast<uint32_t>(f) & 0xffffffu;
    if (b >= bucket.size()) bucket.resize(b + 1, 0);
    bucket[b] = 1;
  }
  void MarkParent(int32_t type) {
    if (parent.size() <= static_cast<size_t>(type)) parent.resize(type + 1, 0);
    parent[type] = 1;
  }
  bool Possible(uint32_t b) const { return all || (b < bucket.size() && bucket[b]); }
};

template <class R>  // Result, or what else keeps marks (empty_item_view.h)
inline void MarkAllLods(const Tables& t, int32_t type, R& out) {
  if (type < 0 || static_cast<size_t>(type) >= t.nObj) return;
  const Obj& o = t.obj[type];
  const int n = (std::min)(o.lodCount, kMaxLods);
  for (int l = 0; l < n; ++l) {
    const int64_t li = static_cast<int64_t>(o.lodStart) + l;
    if (li < 0 || static_cast<size_t>(li) >= t.nLod) continue;
    out.Mark(t.lod[li].iFragment);
  }
}

// Evaluates one record against the camera. Adds its possible buckets and parent flag.
inline void EvalRec(const Tables& t, const Cam& c, const Block& blk, const Rec& r, Result& out) {
  ++out.recs;
  if (r.type < 0 || static_cast<size_t>(r.type) >= t.nObj) return;  // zeros read: lodCount 0, subCount 0: nothing
  const Obj& o = t.obj[r.type];
  if (c.rtLights != 0 && o.lightIndex >= 0) return;  // light records only
  if (r.bad || !std::isfinite(c.factor) || c.factor <= 0) {
    ++out.recsPassed;
    MarkAllLods(t, r.type, out);
    if (o.subCount > 0) {
      if (out.parent.size() <= static_cast<size_t>(r.type)) out.parent.resize(r.type + 1, 0);
      out.parent[r.type] = 1;
    }
    return;
  }
  // world box of the pivots
  double lo[3], hi[3], mag = 0;
  for (int k = 0; k < 3; ++k) {
    const double rel = static_cast<double>(blk.pos[k]) - c.origin[k];
    lo[k] = r.pMin[k] + rel, hi[k] = r.pMax[k] + rel;
    mag = (std::max)(mag, std::fabs(static_cast<double>(blk.pos[k])) + std::fabs(c.origin[k]) + (std::max)(std::fabs(static_cast<double>(r.pMin[k])), std::fabs(static_cast<double>(r.pMax[k]))) +
                              std::fabs(c.lodZero[k]));
  }
  const double padP = mag * 4e-7 + 1e-4;  // the GPU's float adds
  for (int k = 0; k < 3; ++k) lo[k] -= padP, hi[k] += padP;
  // distance range from lodZero to the box
  double dMin, dMax;
  if (c.ortho == 1) {
    dMin = dMax = c.orthoDist;
  } else {
    double n2 = 0, f2 = 0;
    for (int k = 0; k < 3; ++k) {
      const double z = c.lodZero[k];
      const double dn = z < lo[k] ? lo[k] - z : (z > hi[k] ? z - hi[k] : 0.0);
      const double df = (std::max)(std::fabs(z - lo[k]), std::fabs(z - hi[k]));
      n2 += dn * dn, f2 += df * df;
    }
    dMin = std::sqrt(n2), dMax = std::sqrt(f2);
  }
  dMin = dMin * (1 - kRel) - kAbs, dMax = dMax * (1 + kRel) + kAbs;
  const double f = c.factor;
  const double sLo = r.sMin, sHi = r.sMax;
  // gate: max over s of distOff * max(s,1) + s * lodsMaxFar * f (piecewise linear in s: ends and the kink)
  auto gateAt = [&](double s) { return o.distOff * (std::max)(s, 1.0) + s * o.lodsMaxFar * f; };
  double gMax = (std::max)(gateAt(sLo), gateAt(sHi));
  if (sLo < 1 && sHi > 1) gMax = (std::max)(gMax, gateAt(1.0));
  if (std::isfinite(gMax) && gMax + std::fabs(gMax) * kRel + kAbs < dMin) return;
  // sphere test
  double R;
  if (c.ortho == 1) R = std::fabs(static_cast<double>(o.bs[3]));
  else {
    const double sy = (std::max)(std::fabs(static_cast<double>(c.sun[1])), 0.2);
    const double a = std::fabs(o.maxY / sy);
    const double ext = std::sqrt(a * c.sun[0] * a * c.sun[0] + a * c.sun[2] * a * c.sun[2]);
    R = (std::max)(ext, static_cast<double>(o.bs[3]));
  }
  // the kernel's radius is s * R (R may be negative: then a smaller keep region; |.| is the larger bound)
  const double rMax = (std::max)(sHi * R, sLo * R);
  const double rho = std::fabs(o.bs[0]) * sHi + std::fabs(o.bs[1]) * sHi + std::fabs(o.bs[2]) * r.zMax;
  if (std::isfinite(rMax) && std::isfinite(rho)) {
    for (int i = 0; i < 6; ++i) {
      const float* P = c.planes[i];
      double m = P[3], scale = std::fabs(P[3]);
      for (int k = 0; k < 3; ++k) {
        m += (std::max)(P[k] * lo[k], P[k] * hi[k]);
        scale += std::fabs(P[k]) * (std::max)(std::fabs(lo[k]), std::fabs(hi[k]));
      }
      const double pn = std::sqrt(static_cast<double>(P[0]) * P[0] + static_cast<double>(P[1]) * P[1] + static_cast<double>(P[2]) * P[2]);
      m += pn * rho;
      // kept needs dot >= -r for this plane; impossible when even the maximum is below -rMax
      if (std::isfinite(m) && m + rMax + scale * kRel + pn * rMax * kRel + kAbs * (1 + pn) < 0) return;
    }
  }
  ++out.recsPassed;
  // q range
  const double cLo = (std::min)((std::max)(sLo, 1e-4), 1.0) * f, cHi = (std::min)((std::max)(sHi, 1e-4), 1.0) * f;
  const double qMin = (std::max)(dMin, 0.0) / cHi * (1 - kRel) - 1e-6, qMax = dMax / cLo * (1 + kRel) + 1e-6;
  const uint32_t opts = r.optOr | 2u | static_cast<uint32_t>(o.modelOptions);
  const bool mod8 = (o.modelOptions & 8) != 0;
  const bool canNo8 = r.anyNo8 && !mod8, can8 = r.any8 || mod8;
  const int n = (std::min)(o.lodCount, kMaxLods);
  for (int l = 0; l < n; ++l) {
    const int64_t li = static_cast<int64_t>(o.lodStart) + l;
    if (li < 0 || static_cast<size_t>(li) >= t.nLod) continue;
    const Lod& L = t.lod[li];
    ++out.lodTests;
    if ((opts & static_cast<uint32_t>(L.mask)) == 0) continue;
    const double hiD = L.d[3];
    bool ok = false;
    if (canNo8 && qMax > L.d[0] && qMin < hiD) ok = true;
    if (can8 && L.last != 0) {
      const double lo8 = 0.0;
      if (qMax > lo8 && qMin < hiD) ok = true;
    }
    if (!std::isfinite(hiD) || !std::isfinite(L.d[0])) ok = true;
    if (ok) out.Mark(L.iFragment);
  }
  // parent
  if (o.subCount > 0) {
    const double rq = static_cast<double>(o.objRadius) / cLo;  // largest subtraction... q - rq < subMaxDist
    const double rqMin = static_cast<double>(o.objRadius) / cHi;
    const double qq = qMin - (std::max)(rq, rqMin);
    if (!std::isfinite(qq) || !(qq - std::fabs(qq) * kRel - kAbs >= o.subMaxDist)) {
      if (out.parent.size() <= static_cast<size_t>(r.type)) out.parent.resize(r.type + 1, 0);
      out.parent[r.type] = 1;
    }
  }
}

// Children: every LOD bucket of every sub-object type reachable from a possible parent type (transitively).
inline void CloseChildren(const Tables& t, Result& out) {
  std::vector<int32_t> stack;
  std::vector<uint8_t> seen(t.nObj, 0);
  for (size_t ty = 0; ty < out.parent.size(); ++ty)
    if (out.parent[ty]) stack.push_back(static_cast<int32_t>(ty));
  if (!stack.empty() && !t.sub) {
    out.all = true;
    return;
  }
  while (!stack.empty()) {
    const int32_t ty = stack.back();
    stack.pop_back();
    if (ty < 0 || static_cast<size_t>(ty) >= t.nObj) continue;
    const Obj& o = t.obj[ty];
    for (int32_t k = 0; k < o.subCount; ++k) {
      const int64_t si = static_cast<int64_t>(o.subStart) + k;
      if (si < 0 || static_cast<size_t>(si) >= t.nSub) continue;
      const int32_t ch = t.sub[si].subobject;
      if (ch < 0 || static_cast<size_t>(ch) >= t.nObj || seen[ch]) continue;
      seen[ch] = 1;
      MarkAllLods(t, ch, out);
      stack.push_back(ch);  // a child can have sub-objects of its own
    }
  }
}

// One Parse dispatch: groups = the dispatch's X; t9 = block list; t8 = blocks; slice(b, count) = block b's t7 slice
// (min(count, 128) elements of 8 words). A null slice = the instances are not known (not fetched, or fetched with a
// smaller count than t8's now): everything possible (levers audit E3; the GPU's zeros past t7's end are SliceOf's job).
template <class Slice>
inline void EvalDispatchS(Variant v, const Tables& t, const Cam& c, const uint32_t* t9, size_t n9, uint32_t groups,
                          const Block* t8, size_t n8, Slice slice, Result& out) {
  std::vector<Rec> recs;
  for (uint32_t g = 0; g < groups; ++g) {
    const uint32_t b = g < n9 ? t9[g] : 0u;
    Block blk{};
    if (b < n8) blk = t8[b];
    if (blk.count == 0) continue;
    const uint32_t* w = slice(b, blk.count);
    if (!w) {
      out.all = true;
      return;
    }
    BuildBlockW(v, w, blk, recs);
    for (const Rec& r : recs) EvalRec(t, c, blk, r, out);
  }
}
// The same over a whole t7 copy (instances, 8 words each).
inline void EvalDispatch(Variant v, const Tables& t, const Cam& c, const uint32_t* t9, size_t n9, uint32_t groups,
                         const Block* t8, size_t n8, const uint32_t* t7, size_t t7Elems, Result& out) {
  std::vector<uint32_t> tmp;
  EvalDispatchS(v, t, c, t9, n9, groups, t8, n8,
                [&](uint32_t b, uint32_t count) { return SliceOf(t7, t7Elems, b, count, tmp); }, out);
}

// Tables-only proof for an orthographic camera (the shadow cascades): no instance data at all. There dist =
// orthoCameraDistance for every instance, so q = dist / (clamp(s, 1e-4, 1) * f) lies in [D / f, D / (1e-4 f)] (D >= 0)
// whatever the instance, the block or the Parse-family kernel that applies the same LOD rule. A LOD can receive an
// instance only if that range meets (lo, d.w) with lo = d.x, or 0 for a last LOD (option 8). The distance gate, the
// sphere test and the mask depend on the instance and are taken as passed. Types with a light index are excluded when
// realtime lights are on. Parents: q - objRadius / (c f) = (D - objRadius) / (c f) < subMaxDist for some c in [1e-4, 1]
// (monotone in c: its ends decide). Children: CloseChildren after this. Not ortho (or no usable factor): out.all.
inline bool EvalTablesOrtho(const Tables& t, const Cam& c, Result& out) {
  if (c.ortho != 1 || !std::isfinite(c.factor) || c.factor <= 0 || !std::isfinite(c.orthoDist)) {
    out.all = true;
    return false;
  }
  const double f = c.factor, D = c.orthoDist;
  const double q1 = D / f, q2 = D / (1e-4 * f);
  const double qMin = (std::min)(q1, q2), qMax = (std::max)(q1, q2);
  const double qLo = qMin - std::fabs(qMin) * kRel - 1e-6, qHi = qMax + std::fabs(qMax) * kRel + 1e-6;
  for (size_t ty = 0; ty < t.nObj; ++ty) {
    const Obj& o = t.obj[ty];
    ++out.recs;
    if (c.rtLights != 0 && o.lightIndex >= 0) continue;
    ++out.recsPassed;
    const int n = (std::min)(o.lodCount, kMaxLods);
    for (int l = 0; l < n; ++l) {
      const int64_t li = static_cast<int64_t>(o.lodStart) + l;
      if (li < 0 || static_cast<size_t>(li) >= t.nLod) continue;
      const Lod& L = t.lod[li];
      ++out.lodTests;
      const double lo = L.last != 0 ? (std::min)(static_cast<double>(L.d[0]), 0.0) : static_cast<double>(L.d[0]);
      const bool ok = !std::isfinite(L.d[3]) || !std::isfinite(L.d[0]) || (qLo < L.d[3] && qHi > lo);
      if (ok) out.Mark(L.iFragment);
    }
    if (o.subCount > 0) {
      const double r1 = (D - o.objRadius) / f, r2 = (D - o.objRadius) / (1e-4 * f);
      const double qq = (std::min)(r1, r2);
      if (!std::isfinite(qq) || !(qq - std::fabs(qq) * kRel - kAbs >= o.subMaxDist)) {
        if (out.parent.size() <= ty) out.parent.resize(ty + 1, 0);
        out.parent[ty] = 1;
      }
    }
  }
  return true;
}

}  // namespace eoracle
