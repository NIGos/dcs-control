// The list for [RtMeasure] EmptyItemsSkip (empty_item_skip.h): which places of DCS's draw arguments a proof calls empty, and for which cameras and
// blocks that proof holds. Made by tools/empty_items (EmptyItemsCount.exe <recordings> --list <file>) from recordings of the same start, read by the
// engine's worker. Pure code, no Windows.
//
// File, 32-bit words: magic, version, recording, places, cameras, words of a block set, types, producers seen (kSubSeen, kGroundSeen); places x [place, bucket, 1 = proven]; cameras x [10 words of
// the camera, the parser's layout, the set of blocks the proof knew]; a bit for each object type that can fill no proven place, with any of its levels or
// children ("harmless"); the words of the tables of objects, levels and sub-objects, and these tables: with them a block DCS writes later is judged
// by the proof's own test (Fits). recording: the number the write watch had (empty_item_guard.h); 0 = recorded without it, and then never used live. A place is proven only if the proof of EVERY recorded chain calls its bucket empty (the CPU's object list taken as
// able to fill every level of its types), so one set serves the cascades, the flat shadow and the views.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "empty_region.h"

namespace eilist {

constexpr uint32_t kMagic = 0x4B534945, kVersion = 4, kHead = 8;
constexpr uint32_t kSubSeen = 1, kGroundSeen = 2;  // the recordings had such a producer, so its tables are in the proof
constexpr uint32_t kMaxPlaces = 1u << 20, kMaxCams = 256, kMaxBlockWords = 1u << 16, kMaxTypes = 1u << 24;
constexpr uint32_t kMaxTabWords = 16u << 20;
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
};
struct List {
  std::vector<uint32_t> bits;     // by place: proven
  std::vector<uint32_t> bucket;   // by place / kStep: bucket + 1, 0 = unknown
  std::vector<Cam> cams;
  std::vector<uint32_t> harmless;  // by type
  std::vector<uint32_t> tab[3];    // DCS's objects, levels, sub-objects, as the recordings had them
  std::vector<uint32_t> buckets;   // of the proven places
  uint32_t places = 0, proven = 0, gen = 0, types = 0, roles = 0;
  float move = kMove;  // the proof holds this far from a recorded camera; the same radius made it (tools/empty_items, empty_item_proof.h MakeList)
  uint64_t id = 0;     // the lever's: which proof the guard's judgments of rewritten blocks belong to (empty_item_guard.h Judge)
  static constexpr uint32_t kStep = 8;  // the words of one draw's arguments
  bool Proven(uint32_t place) const { return (place >> 5) < bits.size() && (bits[place >> 5] >> (place & 31) & 1); }
  bool Harmless(uint32_t type) const { return type < types && (harmless[type >> 5] >> (type & 31) & 1); }
  uint32_t Bucket(uint32_t place) const { return place % kStep == 0 && place / kStep < bucket.size() ? bucket[place / kStep] - 1 : ~0u; }
};
struct Place {
  uint32_t place, bucket, proven;
};

inline std::vector<uint32_t> Write(uint32_t gen, const std::vector<Place>& p, const std::vector<Cam>& c, const std::vector<uint8_t>& harmless, uint32_t roles,
                                   const std::vector<uint32_t> (&tab)[3]) {
  size_t bw = 0;
  for (const Cam& x : c) bw = x.blocks.size() > bw ? x.blocks.size() : bw;
  std::vector<uint32_t> w = {kMagic, kVersion, gen, static_cast<uint32_t>(p.size()), static_cast<uint32_t>(c.size()), static_cast<uint32_t>(bw), static_cast<uint32_t>(harmless.size()), roles};
  for (const Place& x : p) w.insert(w.end(), {x.place, x.bucket, x.proven});
  for (const Cam& x : c) {
    uint32_t k[10];
    memcpy(k, &x.k, 40);
    w.insert(w.end(), k, k + 10);
    w.push_back(static_cast<uint32_t>(x.layout));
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
// nullptr, or what is wrong with it: then nothing of it is used.
inline const char* Read(const std::vector<uint32_t>& w, List& l) {
  l = List{};
  if (w.size() < kHead || w[0] != kMagic) return "not a list";
  if (w[1] != kVersion) return "another version";
  const size_t np = w[3], nc = w[4], bw = w[5], nt = w[6];
  if (np > kMaxPlaces || !nc || nc > kMaxCams || !bw || bw > kMaxBlockWords || !nt || nt > kMaxTypes || w[7] > 3) return "sizes out of range";
  const size_t tabs = kHead + np * 3 + nc * (11 + bw) + (nt + 31) / 32;
  if (w.size() < tabs + 3) return "cut";
  const size_t nw[3] = {w[tabs], w[tabs + 1], w[tabs + 2]};
  if (nw[0] != nt * 16 || nw[1] > kMaxTabWords || nw[1] % 12 || nw[2] > kMaxTabWords || nw[2] % 19) return "tables of another size";
  if (w.size() != tabs + 3 + nw[0] + nw[1] + nw[2]) return "cut";
  for (size_t i = 0; i < np; ++i) {
    const uint32_t place = w[kHead + i * 3], b = w[kHead + 1 + i * 3], ok = w[kHead + 2 + i * 3];
    if (place >= kMaxPlaces || place % List::kStep || b >= 0xffffffu || ok > 1) return "a place out of range";
    if (l.bits.size() <= place >> 5) l.bits.resize((place >> 5) + 1, 0);
    if (l.bucket.size() <= place / List::kStep) l.bucket.resize(place / List::kStep + 1, 0);
    if (l.bucket[place / List::kStep]) return "a place twice";
    l.bucket[place / List::kStep] = b + 1;
    if (ok) l.bits[place >> 5] |= 1u << (place & 31), ++l.proven, l.buckets.push_back(b);
  }
  l.places = static_cast<uint32_t>(np), l.gen = w[2], l.roles = w[7], l.types = static_cast<uint32_t>(nt);
  const uint32_t* c = w.data() + kHead + np * 3;
  for (size_t i = 0; i < nc; ++i, c += 11 + bw) {
    Cam x;
    memcpy(&x.k, c, 40);
    x.layout = static_cast<int32_t>(c[10]);
    if (x.layout < 0) return "a camera without a layout";
    x.blocks.assign(c + 11, c + 11 + bw);
    l.cams.push_back(std::move(x));
  }
  l.harmless.assign(c, c + (nt + 31) / 32);
  size_t at = tabs + 3;
  for (int i = 0; i < 3; at += nw[i++]) l.tab[i].assign(w.begin() + static_cast<ptrdiff_t>(at), w.begin() + static_cast<ptrdiff_t>(at + nw[i]));
  return nullptr;
}
// May a block with this entry and these instances (8 words each) stand in DCS's list and the proof still hold, for every recorded camera and l.move metres
// around it? The proof's own test of a block (tools/empty_items/count.h FromBlocks, CloseChildren). Fewer instances than the entry counts: no.
inline bool Fits(const List& l, const eoracle::Block& blk, const uint32_t* w, size_t words) {
  const size_t n = blk.count < 128 ? blk.count : 128;
  if (!n) return true;  // an empty block
  if (!w || words < n * 8 || l.tab[0].empty()) return false;
  eoracle::Tables t;
  t.obj = reinterpret_cast<const eoracle::Obj*>(l.tab[0].data()), t.nObj = l.tab[0].size() / 16;
  t.lod = reinterpret_cast<const eoracle::Lod*>(l.tab[1].data()), t.nLod = l.tab[1].size() / 12;
  if (!l.tab[2].empty()) t.sub = reinterpret_cast<const eoracle::SubObj*>(l.tab[2].data()), t.nSub = l.tab[2].size() / 19;
  eregion::Tests band;
  band.frustum = false;
  std::vector<eoracle::Rec> recs;
  for (size_t i = 0; i < l.cams.size(); ++i) {
    const Cam& c = l.cams[i];
    bool had = false;  // recordings of one view differ in their blocks only
    for (size_t k = 0; k < i && !had; ++k) had = l.cams[k].layout == c.layout && !memcmp(&l.cams[k].k, &c.k, sizeof(CamKey));
    if (had) continue;
    eoracle::Cam cam;
    memcpy(cam.lodZero, c.k.lodZero, 12), memcpy(cam.origin, c.k.origin, 12);
    cam.rtLights = c.k.rtLights, cam.ortho = c.k.ortho, cam.orthoDist = c.k.orthoDist, cam.factor = c.k.factor;
    eoracle::BuildBlockW(c.layout == 1 ? eoracle::kPacked : eoracle::kSimple, w, blk, recs);
    eoracle::Result r;
    for (const eoracle::Rec& x : recs) eregion::EvalRecRegion(t, cam, eregion::Region{l.move, 0, 0}, blk, x, r, band);
    eoracle::CloseChildren(t, r);
    for (uint32_t b : l.buckets)
      if (r.Possible(b)) return false;
  }
  return true;
}

// kWritten: a block written to since the recordings began. kTables: the guard does not stand (a table written to or exchanged, another recording).
// kProducer: another writer of the chain that the proof does not cover.
enum Why : int { kOk = 0, kNoInput, kLayout, kZoom, kOrigin, kCell, kBlock, kWritten, kTables, kProducer, kWhys };
const char* const kWhyNames[kWhys] = {"ok", "no input", "layout", "zoom", "origin", "cell", "block", "written", "tables", "producer"};
// May the list be used for a chain with this camera, this layout and this list of blocks? bad: a bit for each block written to; fits: for each whose new
// content was judged since (Fits).
inline Why Usable(const List& l, const CamKey& k, int layout, const uint32_t* blocks, size_t n, const std::vector<uint32_t>& bad, const std::vector<uint32_t>& fits) {
  Why why = kLayout;
  const auto up = [&](Why w) { why = w > why ? w : why; };
  for (const Cam& c : l.cams) {
    if (c.layout != layout) continue;
    up(kZoom);
    if ((c.k.rtLights != 0) != (k.rtLights != 0) || c.k.ortho != k.ortho || memcmp(&c.k.orthoDist, &k.orthoDist, 4) || memcmp(&c.k.factor, &k.factor, 4)) continue;
    if (memcmp(c.k.origin, k.origin, 12)) {
      up(kOrigin);
      continue;
    }
    double d2 = 0;
    for (int i = 0; i < 3; ++i) d2 += (static_cast<double>(c.k.lodZero[i]) - k.lodZero[i]) * (static_cast<double>(c.k.lodZero[i]) - k.lodZero[i]);
    if (!(d2 <= static_cast<double>(l.move) * l.move)) {  // also when it is no number
      up(kCell);
      continue;
    }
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
    if (known & ~written & 1) return kOk;
    up(known & 1 ? kWritten : kBlock);
  }
  return why;
}

}  // namespace eilist
