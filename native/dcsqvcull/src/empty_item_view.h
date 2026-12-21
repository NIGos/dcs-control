// Terrain items that draw nothing because all they could draw is out of view ([D3D] EmptyItemSkipView, notes/empty-items-view.md). Pure code, no Windows.
//
// empty_item_proof.h uses distance only, so its proof holds for any view direction and a head turn costs nothing. This adds the direction and keeps that:
// the directions around a point P0 (the camera of the proof) are cut into cells of azimuth and elevation. Each bucket gets a set of (cell, size): an object
// that could land in it, at any level the distance allows, has its centre in that cell and looks no larger than that size from P0. For the frustum of the
// chain that has just run, the render thread works out once which (cell, size) a single plane throws out whole. All of a bucket's thrown out: it is empty.
//
// Why that is exact. The kernel drops an object when n.c + d < -r for ONE of the frustum's planes (empty_oracle.h; r: its radius). Let E be the chain's
// lodZeroPos, |E - P0| <= move, e = d + n.E the plane's offset at E, v = c - P0. If the object is kept, then for every plane
//   n.v = n.c + d - e + n.(E - P0) >= -(r + e + |n| move) >= -B,   B = kLen (r + move) + kSigma + the rounding, as long as e <= kSigma and |n| <= kLen.
// v / |v| lies in the object's cell and B / |v| <= s, its size class, so the largest n.w over the cell's directions w is at least -s. Hence: one usable plane
// with max n.w < -s over the cell drops every object of (cell, s). It must be one plane for the whole (cell, s): an object is not dropped because two
// planes each cut off a part of it (Codex review 2026-12-21: a first form with the cells an object's ball meets was wrong there).
#pragma once
#include <emmintrin.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>
#include "empty_region.h"

namespace eiview {

constexpr double kPi = 3.14159265358979323846;
constexpr double kSigma = 2.0;   // metres a plane may lie behind lodZeroPos and still be used (0.03 in all recordings)
constexpr double kLen = 1.001;   // the most length of a plane's normal
constexpr double kMove = 100;    // metres from P0 the masks hold for
constexpr float kEps = 1e-4f;    // of a direction's product, on the safe side: the floats of Touched
constexpr int kAz = 64, kBands = 8, kSizes = 5, kCells = kAz * kBands, kWords = kCells / 64 * kSizes;
constexpr double kEdge[kBands + 1] = {-90, -45, -20, -8, 0, 8, 20, 45, 90};  // of the elevation, degrees
constexpr float kSize[kSizes] = {0.02f, 0.06f, 0.15f, 0.35f, 0.7f};
struct Mask {
  uint64_t w[kWords] = {};
  void All() { memset(w, 0xff, sizeof(w)); }
  bool None() const {
    uint64_t x = 0;
    for (uint64_t y : w) x |= y;
    return !x;
  }
  bool Whole() const {
    uint64_t x = ~0ull;
    for (uint64_t y : w) x &= y;
    return x == ~0ull;
  }
  void Or(const Mask& b) {
    for (int i = 0; i < kWords; ++i) w[i] |= b.w[i];
  }
  bool Meets(const Mask& b) const {
    for (int i = 0; i < kWords; ++i)
      if (w[i] & b.w[i]) return true;
    return false;
  }
  bool Within(const Mask& b) const {  // every bit is one of b's
    for (int i = 0; i < kWords; ++i)
      if (w[i] & ~b.w[i]) return false;
    return true;
  }
  bool operator==(const Mask& b) const { return !memcmp(w, b.w, sizeof(w)); }
};

// Adds an object whose centre is v from P0 and that needs B metres (above). Larger than every size, or no number: every bit.
inline void Add(const double v[3], double B, Mask& m) {
  const double D = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  const double s = B / D;
  int k = 0;
  while (k < kSizes && !(s <= kSize[k] * 0.9999)) ++k;
  if (k == kSizes || !std::isfinite(D) || !(B >= 0)) return m.All();
  // a direction on an edge: the cells on both sides
  const double el = std::atan2(v[1], std::sqrt(v[0] * v[0] + v[2] * v[2])) * 180 / kPi, az = std::atan2(v[2], v[0]) * kAz / (2 * kPi);
  const int a0 = static_cast<int>(std::floor(az - 1e-6)), a1 = static_cast<int>(std::floor(az + 1e-6));
  for (int b = 0; b < kBands; ++b) {
    if (el < kEdge[b] - 1e-6 || el > kEdge[b + 1] + 1e-6) continue;
    for (int a = a0; a <= a1; ++a) {
      const int c = b * kAz + ((a % kAz) + kAz) % kAz;
      m.w[k * (kCells / 64) + (c >> 6)] |= 1ull << (c & 63);
    }
  }
}

struct Trig {
  float ca[kAz + 1], sa[kAz + 1], ce[kBands + 1], se[kBands + 1];
  Trig() {
    for (int i = 0; i <= kAz; ++i) ca[i] = static_cast<float>(std::cos(2 * kPi * i / kAz)), sa[i] = static_cast<float>(std::sin(2 * kPi * i / kAz));
    for (int i = 0; i <= kBands; ++i) ce[i] = static_cast<float>((std::max)(std::cos(kEdge[i] * kPi / 180), 0.0)), se[i] = static_cast<float>(std::sin(kEdge[i] * kPi / 180));
  }
};
inline const Trig kTrig;
// The (cell, size) no single plane of this frustum throws out (planes n.p + d >= 0, p as lodZeroPos: from the origin).
inline void Touched(const float planes[6][4], const float lodZero[3], Mask& m) {
  const Trig& t = kTrig;
  alignas(16) float least[kCells];  // over the planes: the largest n.w over the cell
  std::fill(least, least + kCells, 2.0f);
  for (int i = 0; i < 6; ++i) {
    const double x = planes[i][0], y = planes[i][1], z = planes[i][2];
    const double n2 = x * x + y * y + z * z, e = planes[i][3] + x * lodZero[0] + y * lodZero[1] + z * lodZero[2];
    if (!(n2 > 0.25 && n2 <= kLen * kLen) || !(e <= kSigma)) continue;  // it proves nothing here
    const float nx = planes[i][0], ny = planes[i][1], nz = planes[i][2], h = std::sqrt(nx * nx + nz * nz);
    alignas(16) float at[kAz + 1], H[kAz];
    for (int a = 0; a <= kAz; ++a) at[a] = nx * t.ca[a] + nz * t.sa[a];
    // the horizontal part's largest value in the cell: at an edge, or h inside; inside only when an edge is above 0 (a cell is far narrower than 180 degrees)
    for (int a = 0; a < kAz; ++a) {
      const float g = at[a] > at[a + 1] ? at[a] : at[a + 1];
      H[a] = g > 0 ? h : g;
    }
    // H cos e + ny sin e has its largest value at an edge of the band too, or inside where it is not below 0, and then an edge is not below 0 either
    for (int b = 0; b < kBands; ++b) {
      const __m128 c0 = _mm_set1_ps(t.ce[b]), c1 = _mm_set1_ps(t.ce[b + 1]), s0 = _mm_set1_ps(ny * t.se[b]), s1 = _mm_set1_ps(ny * t.se[b + 1]);
      float* const l = least + b * kAz;
      for (int a = 0; a < kAz; a += 4) {
        const __m128 g = _mm_load_ps(H + a);
        _mm_store_ps(l + a, _mm_min_ps(_mm_load_ps(l + a), _mm_max_ps(_mm_add_ps(_mm_mul_ps(g, c0), s0), _mm_add_ps(_mm_mul_ps(g, c1), s1))));
      }
    }
  }
  for (int k = 0; k < kSizes; ++k) {
    const __m128 line = _mm_set1_ps(-kSize[k] - kEps);
    for (int w = 0; w < kCells / 64; ++w) {
      uint64_t bits = 0;
      const float* const l = least + w * 64;
      for (int b = 0; b < 64; b += 4) bits |= static_cast<uint64_t>(_mm_movemask_ps(_mm_cmpnlt_ps(_mm_load_ps(l + b), line))) << b;
      m.w[k * (kCells / 64) + w] = bits;
    }
  }
}

// What EvalRecRegion and MarkAllLods write into: every mark carries the mask of the record that is looked at.
constexpr size_t kBuckets = 1 << 18;  // far above any recording (20,740)
struct Masks {
  std::vector<Mask> bucket, parent;  // by bucket, by type
  Mask cur;
  bool all = false;  // something unbounded: nothing is hidden
  uint64_t recs = 0, recsPassed = 0, lodTests = 0;
  void Mark(int32_t f) {
    const size_t b = static_cast<uint32_t>(f) & 0xffffffu;
    if (b >= kBuckets) return void(all = true);  // not a bucket (a level without one is negative): nothing is hidden, and no gigabytes are asked for
    if (b >= bucket.size()) bucket.resize(b + 1);
    bucket[b].Or(cur);
  }
  void MarkParent(int32_t t) {
    if (static_cast<size_t>(t) >= parent.size()) parent.resize(t + 1);
    parent[t].Or(cur);
  }
};
// How far a shadow reaches for each metre of an object's height, as the kernel's radius has it.
inline double SunLen(const float sun[3]) {
  return std::sqrt(static_cast<double>(sun[0]) * sun[0] + static_cast<double>(sun[2]) * sun[2]) / (std::max)(std::fabs(static_cast<double>(sun[1])), 0.2);
}
// The records of one block into m. cam: lodZeroPos is P0. slack: metres the frame's origin may differ from cam's on each axis (rounding only).
inline void AddRecs(const eoracle::Tables& t, const eoracle::Cam& cam, double sunLen, double slack, const eoracle::Block& blk, const std::vector<eoracle::Rec>& recs, Masks& m) {
  eregion::Tests band;
  band.frustum = false;
  eregion::Region g{kMove, 0, 0};
  g.originSlack = slack;
  for (const eoracle::Rec& r : recs) {
    if (r.type < 0 || static_cast<size_t>(r.type) >= t.nObj) continue;
    const eoracle::Obj& o = t.obj[r.type];
    m.cur = Mask{};
    double v[3], half = 0, mag = kMove + 2 * slack, rel = kMove;  // mag: of the places in the world; rel: of what the planes are multiplied with
    for (int k = 0; k < 3; ++k) {
      const double lo = r.pMin[k], hi = r.pMax[k];
      v[k] = 0.5 * (lo + hi) + (static_cast<double>(blk.pos[k]) - cam.origin[k]) - cam.lodZero[k];
      half += 0.25 * (hi - lo) * (hi - lo);
      mag += std::fabs(static_cast<double>(blk.pos[k])) + std::fabs(static_cast<double>(cam.origin[k])) + (std::max)(std::fabs(lo), std::fabs(hi)) + std::fabs(static_cast<double>(cam.lodZero[k]));
      rel += std::fabs(v[k]) + (hi - lo) + 2 * std::fabs(static_cast<double>(cam.lodZero[k])) + 2 * slack;
    }
    const double R = r.sMax * (std::max)(std::fabs(static_cast<double>(o.maxY)) * sunLen, std::fabs(static_cast<double>(o.bs[3])));
    const double rho = (std::fabs(static_cast<double>(o.bs[0])) + std::fabs(static_cast<double>(o.bs[1]))) * r.sMax + std::fabs(static_cast<double>(o.bs[2])) * r.zMax;
    // the rounding: of the places and of the plane's sum, as EvalRecRegion has them
    const double B = kLen * (std::sqrt(half) + (R + rho) * 1.0001 + kMove) + kSigma + mag * 8e-7 + rel * eoracle::kRel + 0.1;
    if (r.bad) m.cur.All();
    else Add(v, B, m.cur);
    eregion::EvalRecRegion(t, cam, g, blk, r, m, band);
  }
}
// One instance at a time for the near blocks: the box around all of a type's in a block is as large as the block.
constexpr double kNear = 8000;
inline void AddBlock(const eoracle::Tables& t, const eoracle::Cam& cam, int layout, double sunLen, double slack, const eoracle::Block& blk, const uint32_t* w, Masks& m) {
  const auto v = layout == 1 ? eoracle::kPacked : eoracle::kSimple;
  std::vector<eoracle::Rec> recs, one;
  double d2 = 0;
  for (int k = 0; k < 3; k += 2) d2 += std::pow(static_cast<double>(blk.pos[k]) - cam.origin[k] - cam.lodZero[k], 2);
  if (!(d2 < kNear * kNear)) eoracle::BuildBlockW(v, w, blk, recs);
  else
    for (uint32_t i = 0; i < (std::min)(blk.count, 128u); ++i) {
      eoracle::Block x = blk;
      x.count = 1, eoracle::BuildBlockW(v, w + static_cast<size_t>(i) * 8, x, one);
      recs.insert(recs.end(), one.begin(), one.end());
    }
  AddRecs(t, cam, sunLen, slack, blk, recs, m);
}
// Children lie wherever their parent does: its mask goes to all levels of each, and on to theirs.
inline void Children(const eoracle::Tables& t, Masks& m) {
  std::vector<std::pair<int32_t, Mask>> todo;
  std::unordered_map<int32_t, Mask> had;  // by type: what it got as a child (as an instance of its own it got the near levels only)
  for (size_t i = 0; i < m.parent.size(); ++i)
    if (!m.parent[i].None()) todo.push_back({static_cast<int32_t>(i), m.parent[i]});
  if (!todo.empty() && !t.sub) m.all = true;
  while (!todo.empty() && !m.all) {
    const auto [ty, from] = todo.back();
    todo.pop_back();
    if (static_cast<size_t>(ty) >= t.nObj) continue;
    const eoracle::Obj& o = t.obj[ty];
    for (int32_t k = 0; k < o.subCount; ++k) {
      const int64_t si = static_cast<int64_t>(o.subStart) + k;
      if (si < 0 || static_cast<size_t>(si) >= t.nSub) continue;
      const int32_t c = t.sub[si].subobject;
      if (c < 0 || static_cast<size_t>(c) >= t.nObj) continue;
      Mask& h = had[c];
      if (from.Within(h)) continue;
      h.Or(from), m.cur = from;
      eoracle::MarkAllLods(t, c, m);
      todo.push_back({c, from});
    }
  }
}

// The view part of a list (empty_item_list.h List::view), made by empty_item_proof.h MakeView.
struct Place {
  uint32_t place = 0, bucket = 0;
};
struct View {
  std::vector<Place> places;       // not proven by distance as far as kMove, and hidden in some direction
  std::vector<Mask> mask;          // of each
  std::vector<uint32_t> index;     // by place / 8: 1 + its number here; 0: none
  std::vector<uint32_t> harmless;  // a bit for each object type that, with its children, fills none of them
  eoracle::Cam p0;                 // where the masks were made: origin and lodZeroPos
  std::vector<eoracle::Cam> cams;  // P0 with each zoom of the recordings: what a block that comes later is judged for
  std::vector<int> layouts;
  double sunLen = 0, slack = 0;
  bool On() const { return !places.empty(); }
  uint32_t At(uint32_t place) const { return place % 8 == 0 && place / 8 < index.size() ? index[place / 8] : 0; }
  bool Harmless(uint32_t type) const { return (type >> 5) < harmless.size() && (harmless[type >> 5] >> (type & 31) & 1); }
};
// Do the masks hold for a chain with this camera? nullptr, or why not. Its zoom, lights, layout and blocks are the list's own test (eilist::Usable).
inline const char* Holds(const View& v, const eoracle::Cam& c) {
  if (c.ortho) return "cascade";
  double d2 = 0;
  for (int i = 0; i < 3; ++i) {
    const double o = static_cast<double>(c.origin[i]) - v.p0.origin[i], d = static_cast<double>(c.lodZero[i]) + o - v.p0.lodZero[i];
    if (!(std::fabs(o) <= v.slack)) return "origin";
    d2 += d * d;
  }
  if (!(d2 <= kMove * kMove)) return "place";
  return SunLen(c.sun) <= v.sunLen ? nullptr : "sun";
}
// May a block with this content stand in the frame's list and the masks still hold? (eilist::Fits asks the same of the distance.)
inline bool Fits(const View& v, const eoracle::Tables& t, const eoracle::Block& blk, const uint32_t* w, size_t words) {
  if (!blk.count) return true;
  if (!w || words < static_cast<size_t>((std::min)(blk.count, 128u)) * 8) return false;
  Masks m;
  for (size_t i = 0; i < v.cams.size(); ++i) AddBlock(t, v.cams[i], v.layouts[i], v.sunLen, v.slack, blk, w, m);
  Children(t, m);
  if (m.all) return false;
  for (size_t i = 0; i < v.places.size(); ++i)
    if (v.places[i].bucket < m.bucket.size() && !m.bucket[v.places[i].bucket].Within(v.mask[i])) return false;
  return true;
}
}  // namespace eiview
