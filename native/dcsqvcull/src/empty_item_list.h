// The list for [RtMeasure] EmptyItemsSkip (empty_item_skip.h): which places of DCS's draw arguments a proof calls empty, and for which cameras and
// blocks that proof holds. Made by tools/empty_items (EmptyItemsCount.exe <recordings> --list <file>) from recordings of the same start, read by the
// engine's worker. Pure code, no Windows.
//
// File, 32-bit words: magic, version, recording, places, cameras, words of a block set, types, producers seen (kSubSeen, kGroundSeen); places x [place, bucket, reach]; cameras x [10 words of
// the camera, the parser's layout, the path (3 floats, version 5), the set of blocks the proof knew]; a bit for each object type that can fill no proven place, with any of its levels or
// children ("harmless"); the words of the tables of objects, levels and sub-objects, and these tables: with them a block DCS writes later is judged
// by the proof's own test (Fits). reach (version 5): 0 = not proven, else the float of the metres around the camera's path the proof holds for this place
// (the tiers of notes/empty-items-flight.md); version 4 had 1 = proven at the list's one radius. path: the camera may be anywhere within reach of the
// segment lodZero .. lodZero + path (0 0 0: of the point). recording: the number the write watch had (empty_item_guard.h); 0 = recorded without it, and then never used live. Version 6, written only for a way that
// turns: behind each camera's path and slack the number of further pieces and room for eregion::kBends ends (3 floats each, from lodZero). A place is proven only if the proof of EVERY recorded chain calls its bucket empty (the CPU's object list taken as
// able to fill every level of its types), so one set serves the cascades, the flat shadow and the views.
#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "empty_region.h"
#include "empty_item_view.h"
#include "empty_item_cells.h"

namespace eilist {

constexpr uint32_t kMagic = 0x4B534945, kVersion = 5, kVersionBent = 6, kHead = 8;
constexpr uint32_t kSubSeen = 1, kGroundSeen = 2;  // the recordings had such a producer, so its tables are in the proof
constexpr uint32_t kBirdStride = 24, kBirdRoute = 36;  // the birds' producer by its t7 and t8 (empty_item_proof.h FromAux; notes/empty-items-flight.md)
constexpr uint32_t kMaxPlaces = 1u << 20, kMaxCams = 256, kMaxBlockWords = 1u << 16, kMaxTypes = 1u << 24;
constexpr uint32_t kMaxTabWords = 16u << 20;
constexpr float kOriginSlack = 20000;  // a list along a path (version 5, empty_item_proof.h Path): the frame's origin within 20 km of the list's on each axis
constexpr float kMove = 25;  // metres from the recorded camera: the measurement's lists (the file has no radius); the lever's ([D3D] EmptyItemSkipMove) carry their own
struct CamKey {
  float lodZero[3] = {};
  uint32_t rtLights = 0;  // only zero or not is used (the cascades' word is not initialised)
  float origin[3] = {};
  int32_t ortho = 0;
  float orthoDist = 0, factor = 0;
};
static_assert(sizeof(CamKey) == 40);
struct Cam {
  CamKey k;
  int32_t layout = -1;           // of the instances, as the parser reads them
  std::vector<uint32_t> blocks;  // a bit for each block the proof knew
  float path[3] = {};            // the segment lodZero .. lodZero + path the proof was made for (version 5; a point before)
  eregion::Bends bend;           // ... and on in these pieces, when the way turns (version 6)
  float slack = 0;               // version 5: the origin may differ by this much on each axis (kOriginSlack for a list along a path); 0: equal to the bit
};
// Distance of p from the segment a .. a + d (the camera of a chain from a list camera's path), all relative to one origin.
inline double PathDistD(const double p[3], const float a[3], const float d[3]) {
  double dd = 0, pd = 0;
  for (int i = 0; i < 3; ++i) dd += static_cast<double>(d[i]) * d[i], pd += (p[i] - a[i]) * d[i];
  const double t = dd > 0 ? (std::min)(1.0, (std::max)(0.0, pd / dd)) : 0.0;
  double s = 0;
  for (int i = 0; i < 3; ++i) {
    const double e = p[i] - (static_cast<double>(a[i]) + t * d[i]);
    s += e * e;
  }
  return std::sqrt(s);  // NaN in, NaN out: no comparison holds
}
inline double PathDist(const float p[3], const float a[3], const float d[3]) {
  const double q[3] = {p[0], p[1], p[2]};
  return PathDistD(q, a, d);
}
// ... from one piece of a way that turns, from .. to. at: how far along it the nearest place is, len: its length.
inline double PieceDist(const double p[3], const float from[3], const float to[3], double* at = nullptr, double* len = nullptr) {
  double d[3], dd = 0, pd = 0, s = 0;
  for (int i = 0; i < 3; ++i) d[i] = static_cast<double>(to[i]) - from[i], dd += d[i] * d[i], pd += (p[i] - from[i]) * d[i];
  const double t = dd > 0 ? (std::min)(1.0, (std::max)(0.0, pd / dd)) : 0.0;
  for (int i = 0; i < 3; ++i) s += (p[i] - (from[i] + t * d[i])) * (p[i] - (from[i] + t * d[i]));
  if (len) *len = std::sqrt(dd), *at = t * *len;
  return std::sqrt(s);
}
// The frame's camera k against list camera c: the distance from c's path, with k's lodZeroPos moved to c's origin; NaN when the origins differ by more
// than c allows (or are no numbers).
inline double CamDist(const CamKey& k, const Cam& c) {
  double q[3];
  for (int i = 0; i < 3; ++i) {
    const double o = static_cast<double>(k.origin[i]) - c.k.origin[i];
    if (!(std::fabs(o) <= c.slack)) return std::nan("");
    q[i] = static_cast<double>(k.lodZero[i]) + o;
  }
  double best = PathDistD(q, c.k.lodZero, c.path);
  float from[3] = {c.path[0], c.path[1], c.path[2]};
  const double p[3] = {q[0] - c.k.lodZero[0], q[1] - c.k.lodZero[1], q[2] - c.k.lodZero[2]};
  for (int i = 0; i < c.bend.n; ++i) {
    if (const double d = PieceDist(p, from, c.bend.at[i]); !(d >= best)) best = d;  // the nearest of all pieces; no number stays none
    memcpy(from, c.bend.at[i], 12);
  }
  return best;
}
// How long c's way is, and how much of it lies behind the place nearest to k (0 .. 1; of two pieces as near the later one: a turn that comes round again).
inline double WayGone(const CamKey& k, const Cam& c, double* whole = nullptr) {
  double p[3], best = HUGE_VAL, gone = 0, sum = 0;
  for (int i = 0; i < 3; ++i) p[i] = static_cast<double>(k.lodZero[i]) + (static_cast<double>(k.origin[i]) - c.k.origin[i]) - c.k.lodZero[i];
  float from[3] = {};
  for (int i = -1; i < c.bend.n; ++i) {
    const float* const to = i < 0 ? c.path : c.bend.at[i];
    double at = 0, len = 0;
    if (const double d = PieceDist(p, from, to, &at, &len); d <= best) best = d, gone = sum + at;
    sum += len;
    memcpy(from, to, 12);
  }
  if (whole) *whole = sum;
  return sum > 0 ? gone / sum : 0;
}
inline double WayLen(const Cam& c) {
  double len = 0;
  WayGone(c.k, c, &len);
  return len;
}
struct List {
  std::vector<uint32_t> bits;     // by place: proven
  std::vector<uint32_t> bucket;   // by place / kStep: bucket + 1, 0 = unknown
  std::vector<Cam> cams;
  std::vector<uint32_t> harmless;  // by type
  std::vector<uint32_t> tab[3];    // DCS's objects, levels, sub-objects, as the recordings had them
  std::vector<uint32_t> buckets;   // of the proven places
  mutable std::vector<float> reach;  // by place / kStep: metres around the path the place is proven for (0 = not); Lower takes it down while the list is in use
  mutable std::vector<std::pair<uint32_t, float>> bucketReach;  // of the proven places: bucket, reach (whoever judges blocks only)
  std::vector<uint32_t> reachAt;   // ... and place / kStep of each
  std::vector<float> tiers;        // a list along a way: the radii it was proven for, from the least up (Lower)
  bool lower = false;              // ... and a new block takes down the reach of the places it could fill (Lower) instead of refusing its chain
  std::shared_ptr<const std::vector<uint32_t>> newFits;  // a bit for each block DCS wrote to since the recordings and whose new content is in this proof
  size_t markAt = 0;               // ... of the writes up to here (empty_item_guard.h Marked)
  uint32_t places = 0, proven = 0, gen = 0, types = 0, roles = 0;
  float move = kMove;  // the proof holds this far from a recorded camera's path, for the places of the largest reach; the same radius made it (tools/empty_items, empty_item_proof.h MakeList)
  eiview::View view;   // the lever's with [D3D] EmptyItemSkipView: places that are empty only where the view does not reach (not in the file); empty: none
  eicell::Cells cells;  // the lever's with [D3D] EmptyItemSkipCascade: places that are empty only where the cascade's box does not reach (not in the file); empty: none
  uint64_t id = 0;     // the lever's: which proof the guard's judgments of rewritten blocks belong to (empty_item_guard.h Judge)
  uint32_t vertFrom = kMaxPlaces;  // the lever's with [D3D] EmptyItemSkipVert: from here on the places are records of the third class (empty_item_skip.h kVertAt)
  static constexpr uint32_t kStep = 8;  // the words of one draw's arguments
  bool Proven(uint32_t place) const { return (place >> 5) < bits.size() && (bits[place >> 5] >> (place & 31) & 1); }
  // Proven for a camera d metres from the path of the list camera Usable chose (d <= move there).
  // A reach of 0 is a place taken back (Lower): not proven on the path either.
  bool ProvenAt(uint32_t place, double d) const {
    if (!Proven(place) || place / kStep >= reach.size()) return false;
    const float r = *static_cast<const volatile float*>(&reach[place / kStep]);
    return r > 0 && d <= r;
  }
  // The same answer without the bits: only a proven place has a reach (Read), and Lower only takes it down.
  bool ProvenBy(uint32_t place, double d) const {
    if (place % kStep || place / kStep >= reach.size()) return false;
    const float r = *static_cast<const volatile float*>(&reach[place / kStep]);
    return r > 0 && d <= r;
  }
  bool Harmless(uint32_t type) const { return type < types && (harmless[type >> 5] >> (type & 31) & 1); }
  uint32_t Bucket(uint32_t place) const { return place % kStep == 0 && place / kStep < bucket.size() ? bucket[place / kStep] - 1 : ~0u; }
};
struct Place {
  uint32_t place, bucket, proven;  // proven: 0, or 1 = at the list's radius
  float reach = 0;                 // > 0: proven this far from the path (tiers); 0 with proven 1: the list's radius
};
inline uint32_t AsU(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  return u;
}
inline float AsF(uint32_t u) {
  float f;
  memcpy(&f, &u, 4);
  return f;
}

inline std::vector<uint32_t> Write(uint32_t gen, const std::vector<Place>& p, const std::vector<Cam>& c, const std::vector<uint8_t>& harmless, uint32_t roles,
                                   const std::vector<uint32_t> (&tab)[3], float move = kMove) {
  size_t bw = 0;
  for (const Cam& x : c) bw = x.blocks.size() > bw ? x.blocks.size() : bw;
  const bool bent = std::any_of(c.begin(), c.end(), [](const Cam& x) { return x.bend.n != 0; });
  std::vector<uint32_t> w = {kMagic, bent ? kVersionBent : kVersion, gen, static_cast<uint32_t>(p.size()), static_cast<uint32_t>(c.size()), static_cast<uint32_t>(bw), static_cast<uint32_t>(harmless.size()), roles};
  // a list proven at its camera only (move 0) is used to 1 mm: the proof's own slack (eoracle::kAbs) covers that much
  for (const Place& x : p) w.insert(w.end(), {x.place, x.bucket, x.proven ? AsU((std::max)(x.reach > 0 ? x.reach : move, 1e-3f)) : 0u});
  for (const Cam& x : c) {
    uint32_t k[10];
    memcpy(k, &x.k, 40);
    w.insert(w.end(), k, k + 10);
    w.push_back(static_cast<uint32_t>(x.layout));
    for (float f : x.path) w.push_back(AsU(f));
    w.push_back(AsU(x.slack));
    if (bent) {
      w.push_back(static_cast<uint32_t>(x.bend.n));
      for (const auto& e : x.bend.at)
        for (float f : e) w.push_back(AsU(f));
    }
    w.insert(w.end(), x.blocks.begin(), x.blocks.end());
    w.resize(w.size() + bw - x.blocks.size());
  }
  const size_t at = w.size();
  w.resize(at + (harmless.size() + 31) / 32);
  for (size_t i = 0; i < harmless.size(); ++i) w[at + (i >> 5)] |= static_cast<uint32_t>(harmless[i] != 0) << (i & 31);
  for (const auto& t : tab) w.push_back(static_cast<uint32_t>(t.size()));
  for (const auto& t : tab) w.insert(w.end(), t.begin(), t.end());
  return w;
}
// nullptr, or what is wrong with it: then nothing of it is used. move: the radius of a version 4 list (it has none of its own).
inline const char* Read(const std::vector<uint32_t>& w, List& l, float move = kMove) {
  l = List{};
  if (w.size() < kHead || w[0] != kMagic) return "not a list";
  const bool bent = w[1] == kVersionBent;
  if (w[1] != kVersion && w[1] != 4 && !bent) return "another version";
  const bool v5 = w[1] != 4;
  const size_t cw = bent ? 16 + 3 * eregion::kBends : v5 ? 15 : 11;  // words of a camera before its block set
  const size_t np = w[3], nc = w[4], bw = w[5], nt = w[6];
  if (np > kMaxPlaces || !nc || nc > kMaxCams || !bw || bw > kMaxBlockWords || !nt || nt > kMaxTypes || w[7] > 3) return "sizes out of range";
  const size_t tabs = kHead + np * 3 + nc * (cw + bw) + (nt + 31) / 32;
  if (w.size() < tabs + 3) return "cut";
  const size_t nw[3] = {w[tabs], w[tabs + 1], w[tabs + 2]};
  if (nw[0] != nt * 16 || nw[1] > kMaxTabWords || nw[1] % 12 || nw[2] > kMaxTabWords || nw[2] % 19) return "tables of another size";
  if (w.size() != tabs + 3 + nw[0] + nw[1] + nw[2]) return "cut";
  if (!v5 && !(move > 0 && move <= 1e5f)) return "a radius out of range";
  float most = 0;
  for (size_t i = 0; i < np; ++i) {
    const uint32_t place = w[kHead + i * 3], b = w[kHead + 1 + i * 3], ok = w[kHead + 2 + i * 3];
    const float reach = v5 ? AsF(ok) : (ok ? move : 0.0f);
    if (place >= kMaxPlaces || place % List::kStep || b >= 0xffffffu || (!v5 && ok > 1) || !(reach == 0 || (reach >= 1e-3f && reach <= 1e5f))) return "a place out of range";
    if (l.bits.size() <= place >> 5) l.bits.resize((place >> 5) + 1, 0);
    if (l.bucket.size() <= place / List::kStep) l.bucket.resize(place / List::kStep + 1, 0), l.reach.resize(place / List::kStep + 1, 0.0f);
    if (l.bucket[place / List::kStep]) return "a place twice";
    l.bucket[place / List::kStep] = b + 1;
    if (reach > 0)
      l.bits[place >> 5] |= 1u << (place & 31), ++l.proven, l.buckets.push_back(b), l.bucketReach.push_back({b, reach}), l.reachAt.push_back(place / List::kStep), l.reach[place / List::kStep] = reach, most = (std::max)(most, reach);
  }
  l.places = static_cast<uint32_t>(np), l.gen = w[2], l.roles = w[7], l.types = static_cast<uint32_t>(nt);
  l.move = v5 ? most : move;
  const uint32_t* c = w.data() + kHead + np * 3;
  for (size_t i = 0; i < nc; ++i, c += cw + bw) {
    Cam x;
    memcpy(&x.k, c, 40);
    x.layout = static_cast<int32_t>(c[10]);
    if (x.layout < 0) return "a camera without a layout";
    if (v5) {
      for (int k = 0; k < 3; ++k)
        if (x.path[k] = AsF(c[11 + k]); !std::isfinite(x.path[k]) || std::fabs(x.path[k]) > 1e5f) return "a path out of range";
      if (x.slack = AsF(c[14]); !(x.slack >= 0 && x.slack <= kOriginSlack)) return "an origin slack out of range";
    }
    if (bent) {
      if (c[15] > static_cast<uint32_t>(eregion::kBends)) return "a way of too many pieces";
      x.bend.n = static_cast<int>(c[15]);
      for (int e = 0; e < x.bend.n; ++e)
        for (int k = 0; k < 3; ++k)
          if (x.bend.at[e][k] = AsF(c[16 + e * 3 + k]); !std::isfinite(x.bend.at[e][k]) || std::fabs(x.bend.at[e][k]) > 1e5f) return "a path out of range";
    }
    x.blocks.assign(c + cw, c + cw + bw);
    l.cams.push_back(std::move(x));
  }
  l.harmless.assign(c, c + (nt + 31) / 32);
  size_t at = tabs + 3;
  for (int i = 0; i < 3; at += nw[i++]) l.tab[i].assign(w.begin() + static_cast<ptrdiff_t>(at), w.begin() + static_cast<ptrdiff_t>(at + nw[i]));
  return nullptr;
}
// May a block with this entry and these instances (8 words each) stand in DCS's list and the proof still hold, for every recorded camera's path and each
// proven place's reach around it? The proof's own test of a block (empty_item_proof.h FromBlocks, CloseChildren), once for each reach the list has: a
// place is used only up to its reach (ProvenAt), so the block must not fill it from there. Fewer instances than the entry counts: no.
inline eoracle::Tables TablesOf(const List& l) {
  eoracle::Tables t;
  t.obj = reinterpret_cast<const eoracle::Obj*>(l.tab[0].data()), t.nObj = l.tab[0].size() / 16;
  t.lod = reinterpret_cast<const eoracle::Lod*>(l.tab[1].data()), t.nLod = l.tab[1].size() / 12;
  if (!l.tab[2].empty()) t.sub = reinterpret_cast<const eoracle::SubObj*>(l.tab[2].data()), t.nSub = l.tab[2].size() / 19;
  return t;
}
// found(index into bucketReach, tier): a place the block could fill from within that tier; tiers from the least up. False from it ends the walk. The walk's
// own result: false when the block's instances are not whole or nothing can be said of them.
template <class F>
inline bool WalkBlock(const List& l, const std::vector<float>& tiers, const eoracle::Block& blk, const uint32_t* w, size_t words, F found) {
  const size_t n = blk.count < 128 ? blk.count : 128;
  if (!n) return true;  // an empty block
  if (!w || words < n * 8 || l.tab[0].empty()) return false;
  const eoracle::Tables t = TablesOf(l);
  eregion::Tests band;
  band.frustum = false;
  std::vector<eoracle::Rec> recs;
  int built = -1;
  for (size_t i = 0; i < l.cams.size(); ++i) {
    const Cam& c = l.cams[i];
    bool had = false;  // recordings of one view differ in their blocks only; and what a camera without lights lets through holds all another one does (EvalRecRegion)
    for (size_t k = 0; k < l.cams.size() && !had; ++k) {
      CamKey a = l.cams[k].k, b = c.k;
      const bool dark = !a.rtLights && b.rtLights;
      a.rtLights = b.rtLights = 0;
      had = (dark || (k < i && (l.cams[k].k.rtLights != 0) == (c.k.rtLights != 0))) && l.cams[k].layout == c.layout && !memcmp(&a, &b, sizeof(CamKey)) &&
            !memcmp(l.cams[k].path, c.path, sizeof c.path) && eregion::Same(l.cams[k].bend, c.bend) && l.cams[k].slack == c.slack;
    }
    if (had) continue;
    eoracle::Cam cam;
    memcpy(cam.lodZero, c.k.lodZero, 12), memcpy(cam.origin, c.k.origin, 12);
    cam.rtLights = c.k.rtLights, cam.ortho = c.k.ortho, cam.orthoDist = c.k.orthoDist, cam.factor = c.k.factor;
    if (built != (c.layout == 1)) eoracle::BuildBlockW(c.layout == 1 ? eoracle::kPacked : eoracle::kSimple, w, blk, recs), built = c.layout == 1;
    for (float tier : tiers) {
      eregion::Region g{tier, 0, 0};
      for (int k = 0; k < 3; ++k) g.seg[k] = c.path[k];
      g.bend = c.bend;
      g.originSlack = c.slack;
      eoracle::Result r;
      for (const eoracle::Rec& x : recs) eregion::EvalRecRegion(t, cam, g, blk, x, r, band);
      eoracle::CloseChildren(t, r);
      if (r.all) return false;
      for (size_t e = 0; e < l.bucketReach.size(); ++e)
        if (l.bucketReach[e].second >= tier && r.Possible(l.bucketReach[e].first) && !found(e, tier)) return false;
    }
  }
  return true;
}
inline bool Fits(const List& l, const eoracle::Block& blk, const uint32_t* w, size_t words) {
  std::vector<float> tiers;  // those it has
  for (const auto& e : l.bucketReach)
    if (e.second > 0) tiers.push_back(e.second);
  std::sort(tiers.begin(), tiers.end());
  tiers.erase(std::unique(tiers.begin(), tiers.end()), tiers.end());
  return WalkBlock(l, tiers, blk, w, words, [](size_t, float) { return false; });
}
// The block could fill places of the list from where they are used: each of them goes back to DCS from there on (its reach becomes the tier below, 0: never
// left out again), and then the block fits. This is what a list made anew with the block would say of them; nothing is ever raised. False: nothing can be
// said of the block, and it does not fit. One thread at a time; a render call reads the reaches beside it (ProvenAt), and a chain that lists the block is
// used only after the caller has marked it as fitting.
inline bool Lower(const List& l, const eoracle::Block& blk, const uint32_t* w, size_t words) {
  std::vector<std::pair<size_t, float>> down;
  const bool said = WalkBlock(l, l.tiers, blk, w, words, [&](size_t e, float tier) {
    const auto at = std::lower_bound(l.tiers.begin(), l.tiers.end(), tier);
    down.push_back({e, at == l.tiers.begin() ? 0.0f : *(at - 1)});
    return true;
  });
  if (!said || l.tiers.empty()) return false;
  for (const auto& d : down)
    if (d.second < l.bucketReach[d.first].second) {
      l.bucketReach[d.first].second = d.second;
      *static_cast<volatile float*>(&l.reach[l.reachAt[d.first]]) = d.second;
    }
  return true;
}

// ... and may the view part of the list (empty_item_view.h) still be used with it?
inline bool FitsView(const List& l, const eoracle::Block& blk, const uint32_t* w, size_t words) {
  return l.view.On() && !l.tab[0].empty() && eiview::Fits(l.view, TablesOf(l), blk, w, words);
}

// ... and the cascade part? It gives the places such a block could fill from elsewhere back to DCS (eicell::Take): no only when nothing can be said of the block.
inline bool FitsCells(const List& l, const eoracle::Block& blk, const uint32_t* w, size_t words) {
  return l.cells.On() && !l.tab[0].empty() && eicell::Take(l.cells, TablesOf(l), blk, w, words);
}

// kWritten: a block written to since the recordings began. kTables: the guard does not stand (a table written to or exchanged, another recording).
// kProducer: another writer of the chain that the proof does not cover.
enum Why : int { kOk = 0, kNoInput, kLayout, kZoom, kOrigin, kCell, kBlock, kWritten, kTables, kProducer, kWhys };
const char* const kWhyNames[kWhys] = {"ok", "no input", "layout", "zoom", "origin", "cell", "block", "written", "tables", "producer"};
// Is each of these blocks one the camera's proof knows and that was not written to since, or one whose new content fits? A word of 32 blocks at a time first,
// then a look at each: no branch on what a block is.
inline bool AllGood(const std::vector<uint32_t>& set, const std::vector<uint32_t>& bad, const std::vector<uint32_t>& fits, const uint32_t* blocks, size_t n) {
  static thread_local std::vector<uint32_t> good;
  const size_t both = (std::min)(set.size(), bad.size()), words = (std::max)(both, fits.size());
  good.resize(words);
  for (size_t w = 0; w < both; ++w) good[w] = set[w] & ~bad[w];
  for (size_t w = both; w < words; ++w) good[w] = 0;
  for (size_t w = 0; w < fits.size(); ++w) good[w] |= fits[w];
  const uint32_t* const g = good.data();
  uint32_t all = 1;
  for (size_t i = 0; i < n; ++i) {
    const uint32_t b = blocks[i];
    if (b >> 5 >= words) return false;
    all &= g[b >> 5] >> (b & 31);
  }
  return all & 1;
}
// May the list be used for a chain with this camera, this layout and this list of blocks? bad: a bit for each block written to; fits: for each whose new
// content was judged since (Fits). dist: with kOk, how far the camera is from the path of the list camera that holds (the least of them); a place is used
// only up to its reach (List::ProvenAt).
inline std::atomic<bool> g_lean{false};  // [D3D] EmptyItemSkipLean (worker): the same answers for less, here and in the guard
inline Why Usable(const List& l, const CamKey& k, int layout, const uint32_t* blocks, size_t n, const std::vector<uint32_t>& bad, const std::vector<uint32_t>& fits,
                  double* dist = nullptr) {
  double best = HUGE_VAL;
  Why why = kLayout;
  const auto up = [&](Why w) { why = why != kOk && w > why ? w : why; };  // the reason of the camera that came nearest; kOk stays
  for (const Cam& c : l.cams) {
    if (c.layout != layout) continue;
    up(kZoom);
    if ((c.k.rtLights != 0) != (k.rtLights != 0) || c.k.ortho != k.ortho || memcmp(&c.k.orthoDist, &k.orthoDist, 4) || memcmp(&c.k.factor, &k.factor, 4)) continue;
    if (c.slack == 0 && memcmp(c.k.origin, k.origin, 12)) {
      up(kOrigin);
      continue;
    }
    const double d = CamDist(k, c);
    if (std::isnan(d) && c.slack > 0) {
      up(kOrigin);
      continue;
    }
    if (!(d <= static_cast<double>(l.move))) {  // also when it is no number
      up(kCell);
      continue;
    }
    if (why == kOk && !(d < best) && g_lean.load(std::memory_order_relaxed)) continue;  // it could change neither the answer nor the distance
    if (AllGood(c.blocks, bad, fits, blocks, n)) {  // nearly always: a third of the time of the walk below, which finds the reason
      if (!dist) return kOk;
      why = kOk, best = (std::min)(best, d);
      continue;
    }
    if (why == kOk) continue;  // another camera holds: no reason is asked for
    const size_t bits = c.blocks.size() * 32;
    const uint32_t* set = c.blocks.data();
    uint32_t known = 1, written = 0;
    for (size_t i = 0; i < n; ++i) {
      const uint32_t b = blocks[i];
      if (b >> 5 < fits.size() && fits[b >> 5] >> (b & 31) & 1) continue;
      if (b >= bits || b >> 5 >= bad.size()) {
        known = 0;
        break;
      }
      known &= set[b >> 5] >> (b & 31), written |= bad[b >> 5] >> (b & 31);
    }
    up(known & 1 && written & 1 ? kWritten : kBlock);
  }
  if (why == kOk && dist) *dist = best;
  return why;
}

}  // namespace eilist
