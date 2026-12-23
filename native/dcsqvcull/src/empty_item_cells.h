// Terrain items of the shadow cascades that draw nothing because all they could draw lies outside the cascade ([D3D] EmptyItemSkipCascade,
// notes/empty-items-cascade.md). Pure code, no Windows.
//
// empty_item_view.h asks for the direction an object is seen in, which says nothing of a cascade: its box is not seen from the camera's place. Here the
// objects are put into cells by their place around P0 (the camera of the proof): 64 directions, 16 rings, small and large ones apart. Each cell has the box
// of the balls in it, each bucket the set of cells with an object that could land in it at any level its distance allows. For the planes of the chain that has just
// run, the render thread works out once which boxes one plane throws out whole. All cells of a bucket thrown out: it is empty.
//
// Why that is exact. The planes are the ones DCS uploaded for this very chain and its parser tests (TerrainContext_FrustumPlanes), so whatever DCS does for casters between
// the sun and the picture, a near plane drawn back or none, is in them: nothing here knows of the visible slice. The parser drops an object when n.c + d < -r for ONE of them
// (empty_oracle.h). With C, H the middle and half size of a box that holds every centre c of a cell, and r <= R for all in it:
//   n.c + d <= n.C + |n|.H + d (absolute values by axis), so n.C + |n|.H + d < -R drops each of them. One plane for the whole box, as in empty_item_view.h.
// The places are the world's: where the camera is matters to the levels alone, and those are taken within a tier of metres around P0's path (empty_region.h).
// So a turn, a step of the sun within sunLen, and flight along the path need no new list. A child exists only where its parent was kept: it has the
// parent's cells, at all its levels. Wind moves vertices, not the parser's ball, and only that ball decides whether a draw has an instance.
#pragma once
#include <emmintrin.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>
#include "empty_region.h"
#include "empty_item_view.h"

namespace eicell {

constexpr int kAz = 64, kRings = 16, kSizes = 2, kCells = kAz * kRings * kSizes, kWords = kCells / 64, kTiers = 3;
constexpr double kTier[kTiers] = {25, 100, 250};  // metres around the path: a place's set is made for each, the least that holds is asked
constexpr double kRing[kRings - 1] = {15, 30, 50, 75, 110, 160, 230, 330, 480, 700, 1000, 1500, 2500, 5000, 12000};
constexpr double kLarge = 25;  // metres of radius: an object above it has a cell of its own kind, or it would blow up the box of the small ones
constexpr double kLen2 = 1.002;  // the most length of a plane's normal, squared

struct Set {
  uint64_t w[kWords] = {};
  bool Or(const Set& b) {  // did it add any?
    uint64_t d = 0;
    for (int i = 0; i < kWords; ++i) d |= b.w[i] & ~w[i], w[i] |= b.w[i];
    return d != 0;
  }
};
struct Box {  // of the centres, from P0; r: the largest radius with its rounding. lo > hi: nothing in it
  double lo[3] = {HUGE_VAL, HUGE_VAL, HUGE_VAL}, hi[3] = {-HUGE_VAL, -HUGE_VAL, -HUGE_VAL}, r = 0;
  bool Has() const { return lo[0] <= hi[0]; }
  bool Holds(const Box& b) const {
    for (int k = 0; k < 3; ++k)
      if (!(b.lo[k] >= lo[k] && b.hi[k] <= hi[k])) return false;
    return b.r <= r;
  }
};

// What the evaluation of the objects writes into. Only the buckets asked for (want: bucket -> its number) are kept.
struct Marks {
  std::shared_ptr<const std::vector<int32_t>> want;
  size_t n = 0;                                // buckets asked for
  std::vector<int32_t> at[kTiers], parentAt[kTiers];  // number, type -> its set in `sets`; -1: none
  std::vector<Set> sets;
  std::vector<uint8_t> every, everyParent;     // could be filled from anywhere
  Box box[kCells];
  int tier = 0, cell = 0;
  bool anywhere = false, hit = false;
  bool all = false;  // a parent without its children: nothing is hidden
  uint64_t recs = 0, recsPassed = 0, lodTests = 0;
  void Begin(std::shared_ptr<const std::vector<int32_t>> w, size_t count, size_t types) {
    want = std::move(w), n = count;
    for (int t = 0; t < kTiers; ++t) at[t].assign(n, -1), parentAt[t].assign(types, -1);
    every.assign(n, 0), everyParent.assign(types, 0), sets.clear();
    for (Box& b : box) b = Box{};
  }
  int32_t Of(int32_t f) const {
    const size_t b = static_cast<uint32_t>(f) & 0xffffffu;
    return b < want->size() ? (*want)[b] : -1;
  }
  Set& SetOf(std::vector<int32_t>& v, size_t i) {
    if (v[i] < 0) v[i] = static_cast<int32_t>(sets.size()), sets.emplace_back();
    return sets[static_cast<size_t>(v[i])];
  }
  void Mark(int32_t f) {
    const int32_t i = Of(f);
    if (i < 0) return;
    hit = true;
    if (anywhere) every[static_cast<size_t>(i)] = 1;
    else SetOf(at[tier], static_cast<size_t>(i)).w[cell >> 6] |= 1ull << (cell & 63);
  }
  void MarkParent(int32_t t) {
    if (t < 0 || static_cast<size_t>(t) >= everyParent.size()) return;
    hit = true;
    if (anywhere) everyParent[static_cast<size_t>(t)] = 1;
    else SetOf(parentAt[tier], static_cast<size_t>(t)).w[cell >> 6] |= 1ull << (cell & 63);
  }
};
inline int RingOf(double d) {
  int r = 0;
  while (r < kRings - 1 && d >= kRing[r]) ++r;
  return r;
}
// The records of one block. cam: the zoom, projection and lights of a chain, with P0's origin and lodZeroPos. useful: by type, whether it or a child of it has a bucket
// asked for. way: the path of lodZeroPos from P0.
inline void AddRecs(const eoracle::Tables& t, const eoracle::Cam& cam, const eregion::Way& way, double sunLen, double slack, const std::vector<uint8_t>& useful, const eoracle::Block& blk,
                    const std::vector<eoracle::Rec>& recs, Marks& m) {
  eregion::Tests band;
  band.frustum = false;
  eregion::Region g;
  g.originSlack = slack;
  g.Along(way);
  for (const eoracle::Rec& r : recs) {
    if (r.type < 0 || static_cast<size_t>(r.type) >= t.nObj || !useful[static_cast<size_t>(r.type)]) continue;
    const eoracle::Obj& o = t.obj[r.type];
    // centre of the ball: the pivot, and the ball's own place turned any way (rho)
    const double rho = (std::fabs(static_cast<double>(o.bs[0])) + std::fabs(static_cast<double>(o.bs[1]))) * r.sMax + std::fabs(static_cast<double>(o.bs[2])) * r.zMax;
    const double R = r.sMax * (std::max)(std::fabs(static_cast<double>(o.maxY)) * sunLen, std::fabs(static_cast<double>(o.bs[3])));
    Box b;
    double mag = 2 * slack, rel = 0, sum = 0;  // mag: of the places in the world; rel: of what the planes are multiplied with
    for (int k = 0; k < 3; ++k) {
      const double off = static_cast<double>(blk.pos[k]) - cam.origin[k] - cam.lodZero[k], lo = r.pMin[k], hi = r.pMax[k];
      b.lo[k] = lo + off - rho, b.hi[k] = hi + off + rho;
      const double far1 = (std::max)(std::fabs(b.lo[k]), std::fabs(b.hi[k]));
      mag += std::fabs(static_cast<double>(blk.pos[k])) + std::fabs(static_cast<double>(cam.origin[k])) + (std::max)(std::fabs(lo), std::fabs(hi)) + std::fabs(static_cast<double>(cam.lodZero[k]));
      rel += far1 + std::fabs(static_cast<double>(cam.lodZero[k])) + 2 * slack, sum += b.lo[k] + b.hi[k];
    }
    b.r = R * 1.0001 + mag * 8e-7 + rel * eoracle::kRel + 0.1;
    m.anywhere = r.bad || !std::isfinite(sum) || !std::isfinite(b.r);
    if (!m.anywhere) {
      const double x = 0.5 * (b.lo[0] + b.hi[0]), z = 0.5 * (b.lo[2] + b.hi[2]);
      const int a = static_cast<int>(std::floor(std::atan2(z, x) * kAz / (2 * eiview::kPi)));
      m.cell = ((R > kLarge) * kRings + RingOf(std::sqrt(x * x + z * z))) * kAz + ((a % kAz) + kAz) % kAz;  // whichever: its box says where they are
    }
    m.hit = false;
    for (m.tier = kTiers - 1; m.tier >= 0; --m.tier) {  // from the widest: what fills nothing there fills nothing nearer
      const bool before = m.hit;
      m.hit = false, g.move = kTier[m.tier];
      eregion::EvalRecRegion(t, cam, g, blk, r, m, band);
      const bool now = m.hit;
      m.hit = now || before;
      if (!now) break;
    }
    if (!m.hit || m.anywhere) continue;
    Box& c = m.box[m.cell];
    for (int k = 0; k < 3; ++k) c.lo[k] = (std::min)(c.lo[k], b.lo[k]), c.hi[k] = (std::max)(c.hi[k], b.hi[k]);
    c.r = (std::max)(c.r, b.r);
  }
}
// The near blocks one instance at a time: the box around all of a type's in a block is as large as the block.
inline void AddBlock(const eoracle::Tables& t, const eoracle::Cam& cam, const eregion::Way& way, int layout, double sunLen, double slack, const std::vector<uint8_t>& useful, const eoracle::Block& blk,
                     const uint32_t* w, Marks& m) {
  const auto v = layout == 1 ? eoracle::kPacked : eoracle::kSimple;
  std::vector<eoracle::Rec> recs, one;
  double a[3], lo[3];
  for (int k = 0; k < 3; ++k) a[k] = cam.lodZero[k], lo[k] = k == 1 ? cam.lodZero[1] : static_cast<double>(blk.pos[k]) - cam.origin[k];
  eregion::Way flat = way;
  flat.seg[1] = 0;
  for (auto& e : flat.bend.at) e[1] = 0;
  if (!(eregion::WayBoxMin(a, flat.seg, flat.bend, lo, lo) < eiview::kNear)) eoracle::BuildBlockW(v, w, blk, recs);
  else
    for (uint32_t i = 0; i < (std::min)(blk.count, 128u); ++i) {
      eoracle::Block x = blk;
      x.count = 1, eoracle::BuildBlockW(v, w + static_cast<size_t>(i) * 8, x, one);
      recs.insert(recs.end(), one.begin(), one.end());
    }
  AddRecs(t, cam, way, sunLen, slack, useful, blk, recs, m);
}
struct OrInto {  // eoracle::MarkAllLods into every level's bucket: the parent's cells
  Marks& m;
  const Set* from;  // null: from anywhere
  void Mark(int32_t f) {
    const int32_t i = m.Of(f);
    if (i < 0) return;
    if (!from) m.every[static_cast<size_t>(i)] = 1;
    else m.SetOf(m.at[m.tier], static_cast<size_t>(i)).Or(*from);
  }
};
// To the children, and on to theirs. A child had the parent's set before: not walked again unless there is more in it.
inline void Children(const eoracle::Tables& t, Marks& m) {
  const auto each = [&](int32_t ty, auto f) {
    if (static_cast<size_t>(ty) >= t.nObj) return;
    const eoracle::Obj& o = t.obj[ty];
    for (int32_t k = 0; k < o.subCount; ++k) {
      const int64_t si = static_cast<int64_t>(o.subStart) + k;
      if (si < 0 || static_cast<size_t>(si) >= t.nSub) continue;
      const int32_t c = t.sub[si].subobject;
      if (c >= 0 && static_cast<size_t>(c) < t.nObj) f(c);
    }
  };
  std::vector<int32_t> todo;
  std::vector<uint8_t> had(t.nObj, 0);
  const auto start = [&](int32_t i) {
    if (!t.sub) m.all = true;
    todo.push_back(i);
  };
  for (size_t i = 0; i < m.everyParent.size(); ++i)
    if (m.everyParent[i]) start(static_cast<int32_t>(i));
  while (!todo.empty() && !m.all) {
    const int32_t ty = todo.back();
    todo.pop_back();
    each(ty, [&](int32_t c) {
      if (std::exchange(had[static_cast<size_t>(c)], uint8_t{1})) return;
      OrInto o{m, nullptr};
      eoracle::MarkAllLods(t, c, o), todo.push_back(c);
    });
  }
  for (m.tier = 0; m.tier < kTiers && !m.all; ++m.tier) {
    std::vector<std::pair<int32_t, Set>> next;
    std::unordered_map<int32_t, Set> got;  // as a child: as an instance of its own it may have had the near levels only
    for (size_t i = 0; i < m.parentAt[m.tier].size(); ++i)
      if (m.parentAt[m.tier][i] >= 0) {
        if (!t.sub) m.all = true;
        next.push_back({static_cast<int32_t>(i), m.sets[static_cast<size_t>(m.parentAt[m.tier][i])]});
      }
    while (!next.empty() && !m.all) {
      const int32_t ty = next.back().first;
      const Set from = next.back().second;
      next.pop_back();
      each(ty, [&](int32_t c) {
        if (!got[c].Or(from)) return;
        OrInto o{m, &from};
        eoracle::MarkAllLods(t, c, o), next.push_back({c, from});
      });
    }
  }
}

// The cascade part of a list (empty_item_list.h List::cells), made by empty_item_proof.h MakeCells.
struct Bits {
  uint32_t word;
  uint64_t b;
};
struct Cells {
  size_t places = 0;
  std::vector<uint32_t> index;      // by place / 8: 1 + its bucket's number here; 0: none
  std::vector<uint32_t> buckets;    // by number
  std::shared_ptr<const std::vector<int32_t>> want;  // bucket -> number
  std::vector<uint32_t> first[kTiers];  // by number, one more at the end: where its words begin in bits; the near rings first
  std::vector<Bits> bits[kTiers];
  mutable std::vector<uint8_t> gone;   // by number: a block DCS wrote later could fill it from elsewhere (Take); never back
  std::vector<uint8_t> useful;         // by type: it, or a child of it, has one of these buckets
  std::vector<Box> box;                // kCells of them
  // ... and as the render thread reads them: those with something in, padded to four
  std::vector<uint16_t> cell;
  std::vector<float> c[3], h[3], r;
  eoracle::Cam p0;
  eregion::Way way;
  std::vector<eoracle::Cam> cams;  // P0 with the zoom of each cascade recorded: what a later block is judged for
  std::vector<int> layouts;
  double sunLen = 0, slack = 0;
  bool On() const { return places != 0; }
  uint32_t At(uint32_t place) const { return place % 8 == 0 && place / 8 < index.size() ? index[place / 8] : 0; }
  bool Harmless(uint32_t type) const { return type < useful.size() && !useful[type]; }
  bool Gone(size_t i) const { return *static_cast<const volatile uint8_t*>(&gone[i]) != 0; }
  void Pack() {  // from box
    cell.clear(), r.clear();
    for (int k = 0; k < 3; ++k) c[k].clear(), h[k].clear();
    for (int i = 0; i < kCells; ++i) {
      if (!box[static_cast<size_t>(i)].Has()) continue;
      const Box& b = box[static_cast<size_t>(i)];
      double sum = 0;
      for (int k = 0; k < 3; ++k) {
        const double mid = 0.5 * (b.lo[k] + b.hi[k]), half = 0.5 * (b.hi[k] - b.lo[k]);
        c[k].push_back(static_cast<float>(mid)), h[k].push_back(static_cast<float>(half)), sum += std::fabs(mid) + half;
      }
      cell.push_back(static_cast<uint16_t>(i)), r.push_back(static_cast<float>(b.r * 1.00001 + sum * 2e-6));  // the floats here and in Seen
    }
    while (r.size() % 4) {
      for (int k = 0; k < 3; ++k) c[k].push_back(0), h[k].push_back(0);
      r.push_back(0);
    }
  }
};
// What the objects gave, into v: the buckets something could fill from anywhere go, the rest in order, their words with the nearest cells first. v.useful and v.index are the caller's.
inline void Fill(Cells& v, const Marks& all, const std::vector<uint32_t>& buckets) {
  auto now = std::make_shared<std::vector<int32_t>>(all.want->size(), -1);
  v.buckets.clear();
  for (int i = 0; i < kTiers; ++i) v.first[i].assign(1, 0), v.bits[i].clear();
  for (size_t i = 0; i < buckets.size(); ++i) {
    if (all.every[i]) continue;
    (*now)[buckets[i]] = static_cast<int32_t>(v.buckets.size()), v.buckets.push_back(buckets[i]);
    for (int tier = 0; tier < kTiers; ++tier) {
      if (const int32_t at = all.at[tier][i]; at >= 0)
        for (int ring = 0; ring < kRings; ++ring)
          for (int size = 0; size < kSizes; ++size) {
            const uint32_t w = static_cast<uint32_t>((size * kRings + ring) * (kAz / 64));
            if (const uint64_t b = all.sets[static_cast<size_t>(at)].w[w]) v.bits[tier].push_back({w, b});
          }
      v.first[tier].push_back(static_cast<uint32_t>(v.bits[tier].size()));
    }
  }
  v.want = std::move(now), v.gone.assign(v.buckets.size(), 0);
  v.box.assign(all.box, all.box + kCells), v.Pack();
}
// Do the cells hold for a chain with this camera, and for which tier? nullptr, or why not. Its zoom, lights, layout and blocks are the list's own test (eilist::Usable).
inline const char* Holds(const Cells& v, const eoracle::Cam& c, int* tier) {
  if (!c.ortho) return "no cascade";
  double at[3], a[3];
  for (int i = 0; i < 3; ++i) {
    const double o = static_cast<double>(c.origin[i]) - v.p0.origin[i];
    if (!(std::fabs(o) <= v.slack)) return "origin";
    at[i] = static_cast<double>(c.lodZero[i]) + o, a[i] = v.p0.lodZero[i];
    if (!std::isfinite(at[i])) return "place";
  }
  const double d = eregion::WayBoxMin(a, v.way.seg, v.way.bend, at, at);
  for (*tier = 0; *tier < kTiers && !(d <= kTier[*tier]); ++*tier) {
  }
  if (*tier == kTiers) return "place";
  return eiview::SunLen(c.sun) <= v.sunLen ? nullptr : "sun";
}
// The cells no single plane of this chain throws out whole (n.p + d >= 0, p from the chain's own origin).
inline void Seen(const Cells& v, const eoracle::Cam& c, Set& see) {
  const size_t n = v.r.size();
  static thread_local std::vector<uint8_t> out;
  out.assign(n / 4, 0);  // by four boxes: a bit for each that one plane threw out
  for (int i = 0; i < 6; ++i) {
    const float* const P = c.planes[i];
    double n2 = 0, d = P[3], size = std::fabs(static_cast<double>(P[3]));
    for (int k = 0; k < 3; ++k) {
      const double s = static_cast<double>(v.p0.origin[k]) - c.origin[k] + v.p0.lodZero[k];  // P0 from this chain's origin
      n2 += static_cast<double>(P[k]) * P[k], d += P[k] * s, size += std::fabs(P[k] * s);
    }
    if (!(n2 > 0.25 && n2 <= kLen2) || !std::isfinite(d)) continue;  // it proves nothing here
    const __m128 e = _mm_set1_ps(static_cast<float>(d + size * 1.1 * eoracle::kRel + 4 * eoracle::kAbs));
    const __m128 abs = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff)), zero = _mm_setzero_ps();
    __m128 p[3], q[3];
    for (int k = 0; k < 3; ++k) p[k] = _mm_set1_ps(P[k]), q[k] = _mm_and_ps(p[k], abs);
    for (size_t j = 0; j < n; j += 4) {
      __m128 far1 = _mm_add_ps(e, _mm_loadu_ps(&v.r[j]));
      for (int k = 0; k < 3; ++k) far1 = _mm_add_ps(far1, _mm_add_ps(_mm_mul_ps(p[k], _mm_loadu_ps(&v.c[k][j])), _mm_mul_ps(q[k], _mm_loadu_ps(&v.h[k][j]))));
      out[j / 4] |= static_cast<uint8_t>(_mm_movemask_ps(_mm_cmplt_ps(far1, zero)));
    }
  }
  see = Set{};
  for (size_t j = 0; j < v.cell.size(); ++j)
    if (!(out[j / 4] >> (j % 4) & 1)) see.w[v.cell[j] >> 6] |= 1ull << (v.cell[j] & 63);
}
inline bool Hides(const Cells& v, int tier, size_t i, const Set& see) {
  if (v.Gone(i)) return false;
  for (uint32_t k = v.first[tier][i]; k < v.first[tier][i + 1]; ++k)
    if (v.bits[tier][k].b & see.w[v.bits[tier][k].word]) return false;
  return true;
}
// A block DCS writes later: the buckets it could fill from a cell that has none of their objects, or from outside the cell's box, go back to DCS for good. False: nothing can be
// said of the block. One thread at a time; a chain that lists the block uses the cells only after the caller has marked it as taken (as eilist::Lower).
inline bool Take(const Cells& v, const eoracle::Tables& t, const eoracle::Block& blk, const uint32_t* w, size_t words) {
  if (!blk.count) return true;
  if (!w || words < static_cast<size_t>((std::min)(blk.count, 128u)) * 8) return false;
  const auto m = std::make_unique<Marks>();
  m->Begin(v.want, v.buckets.size(), t.nObj);
  for (size_t i = 0; i < v.cams.size(); ++i) AddBlock(t, v.cams[i], v.way, v.layouts[i], v.sunLen, v.slack, v.useful, blk, w, *m);
  Children(t, *m);
  if (m->all) return false;
  Set in;  // cells whose new objects lie within what is there already
  for (int i = 0; i < kCells; ++i)
    if (m->box[i].Has() && v.box[static_cast<size_t>(i)].Holds(m->box[i])) in.w[i >> 6] |= 1ull << (i & 63);
  for (size_t i = 0; i < v.buckets.size(); ++i) {
    bool good = !m->every[i];
    for (int tier = 0; tier < kTiers && good; ++tier) {
      if (m->at[tier][i] < 0) continue;
      Set can;
      for (uint32_t k = v.first[tier][i]; k < v.first[tier][i + 1]; ++k) can.w[v.bits[tier][k].word] = v.bits[tier][k].b;
      const Set& s = m->sets[static_cast<size_t>(m->at[tier][i])];
      for (int k = 0; k < kWords; ++k) good = good && !(s.w[k] & ~(can.w[k] & in.w[k]));
    }
    if (!good) *static_cast<volatile uint8_t*>(&v.gone[i]) = 1;
  }
  return true;
}
}  // namespace eicell
