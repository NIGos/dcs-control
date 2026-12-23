// The proof of whole terrain items that a cell of camera positions calls empty (notes/empty-items.md step 0), and the list made from it. Pure code.
// Used by tools/empty_items (the offline count of the recordings of [RtMeasure] EmptyItemsCount, src/empty_count.h has the files, and the list for
// [RtMeasure] EmptyItemsSkip), by test/empty_oracle_test.h, and by the engine itself for the lever [D3D] EmptyItemSkip (empty_item_lever.h), which fills
// a Session and its Chains in memory from the same captures instead of files: one proof, one list maker.
//
// The proof of a chain: no level of any type that could land in a draw's bucket can be chosen, from any camera within `move` metres, for
//   - every instance of every block around the camera (distance bands only: the view is not used, so the head may turn);
//   - every object of the CPU's list (S15 / S71, 52 bytes), tested one by one;
//   - every type of the ground detail pattern (S125): all its levels count as possible, its places are not bounded;
//   - the birds (t7 of 24 bytes, t8 of 36): one type for the whole dispatch, in b0; all its levels, its places are not bounded;
//   - every child of a possible parent: all levels.
// A producer of another shape, or one whose inputs are not whole: everything is possible.
//
// The shrink of S15 / S71 (cb0[0].w) makes no difference here [S, the four variants of 2.9.31]: the level is chosen by the distance divided
// by the size BEFORE the shrink; only the drawn axes get smaller.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "empty_region.h"
#include "empty_item_list.h"

namespace eitems {
using namespace eoracle;
constexpr int kPasses = 6;

inline bool ReadBin(const std::string& p, std::vector<uint8_t>& v) {
  v.clear();
  FILE* f = nullptr;
  if (fopen_s(&f, p.c_str(), "rb") || !f) return false;
  _fseeki64(f, 0, SEEK_END);
  const long long n = _ftelli64(f);
  _fseeki64(f, 0, SEEK_SET);
  v.resize(n > 0 ? static_cast<size_t>(n) : 0);
  const bool ok = v.empty() || fread(v.data(), 1, v.size(), f) == v.size();
  fclose(f);
  return ok;
}
inline std::vector<uint32_t> Words(const std::vector<uint8_t>& b) {
  std::vector<uint32_t> w(b.size() / 4);
  if (!w.empty()) memcpy(w.data(), b.data(), w.size() * 4);
  return w;
}

struct Aux {
  uint32_t x = 0, snap = 0, stride = 0;
  std::vector<uint8_t> cb0, list;
};
struct Item {
  uint32_t draw0, n, ticks;
};
struct Draw {
  uint32_t pass, count, bucket, off;
};
struct Chain {
  std::string name;
  std::map<std::string, std::string> meta;
  int chain = -1, layout = -1;
  long long num(const char* k) const {
    auto it = meta.find(k);
    return it == meta.end() ? -1 : atoll(it->second.c_str());
  }
  Cam cam;
  std::vector<uint32_t> t9;
  std::vector<int32_t> open;  // types of objects uploaded before its first draw, their dispatch not seen
  std::vector<std::pair<uint32_t, uint64_t>> near3;  // block, fetch
  std::vector<Item> items;
  std::vector<Draw> draws;
  std::unordered_map<uint32_t, uint32_t> recs;  // bucket -> records of all producers
  std::unordered_set<uint32_t> auxB, childB;    // buckets the producers without blocks / the children wrote
  std::vector<Aux> aux;
  std::string unfit;  // why nothing can be proven from it (MakeList leaves it out; asked once), empty: it can, or was not asked yet
  bool sane = false;  // MakeList asked its own proof about its own draws once: a list along a path made again from it asks no more
};
struct Session {
  std::string dir;
  std::unordered_map<std::string, std::vector<uint8_t>> tab;               // by hash
  std::unordered_map<uint64_t, std::vector<uint32_t>> pool;                // by fetch
  std::unordered_map<uint64_t, std::pair<Block, std::vector<Rec>>> built[2];  // by layout and fetch, with the table entry it was built for

  bool Open(const std::string& d) {
    dir = d;
    std::vector<uint8_t> b;
    if (!ReadBin(d + "\\pool.bin", b)) return false;
    const std::vector<uint32_t> w = Words(b);
    for (size_t o = 0; o + 4 <= w.size();) {
      const size_t n = w[o + 3];
      if (o + 4 + n > w.size()) return false;  // cut off
      pool[w[o + 1] | static_cast<uint64_t>(w[o + 2]) << 32].assign(w.begin() + o + 4, w.begin() + o + 4 + n);
      o += 4 + n;
    }
    return true;
  }
  const std::vector<uint8_t>* Tab(const std::string& h) {
    auto it = tab.find(h);
    if (it == tab.end()) {
      std::vector<uint8_t> b;
      if (!ReadBin(dir + "\\t_" + h + ".bin", b)) return nullptr;
      it = tab.emplace(h, std::move(b)).first;
    }
    return &it->second;
  }
  bool TabsOf(const Chain& c, Tables& t, const Block*& t8, size_t& n8) {
    const auto *a = Tab(c.meta.at("t3")), *b = Tab(c.meta.at("t4")), *d = Tab(c.meta.at("t8")), *e = Tab(c.meta.at("sub"));
    if (!a || !b || !d || !e) return false;
    t.obj = reinterpret_cast<const Obj*>(a->data()), t.nObj = a->size() / 64;
    t.lod = reinterpret_cast<const Lod*>(b->data()), t.nLod = b->size() / 48;
    t.sub = reinterpret_cast<const SubObj*>(e->data()), t.nSub = e->size() / 76;
    t8 = reinterpret_cast<const Block*>(d->data()), n8 = d->size() / 20;
    return true;
  }
  // The recording's summary per type of one block; nullptr: its instances are not whole.
  const std::vector<Rec>* Recs(int layout, uint64_t fetch, const Block& blk) {
    auto& made = built[layout == 1];
    auto it = made.find(fetch);
    if (it != made.end() && !memcmp(&it->second.first, &blk, sizeof blk)) return &it->second.second;
    auto p = pool.find(fetch);
    if (p == pool.end() || p->second.size() < static_cast<size_t>((std::min)(blk.count, 128u)) * 8) return nullptr;
    auto& e = made[fetch];
    e.first = blk;
    BuildBlockW(static_cast<Variant>(layout), p->second.data(), blk, e.second);
    return &e.second;
  }
};

// "" or what is wrong with the recording.
inline std::string Load(Session& s, const std::string& name, Chain& c) {
  const std::string d = s.dir + "\\" + name + "\\";
  std::vector<uint8_t> b, b2;
  if (!ReadBin(d + "meta.txt", b)) return "no meta.txt";
  c.name = name;
  std::string m(b.begin(), b.end());
  for (size_t i = 0; i < m.size();) {
    size_t e = m.find_first_of(" \n", i);
    if (e == std::string::npos) e = m.size();
    const std::string kv = m.substr(i, e - i);
    const size_t q = kv.find('=');
    if (q != std::string::npos) c.meta[kv.substr(0, q)] = kv.substr(q + 1);
    i = e + 1;
  }
  for (const char* k : {"v", "chain", "chains", "day_ms", "foreign", "layout", "parse", "asub", "t3", "t4", "t8", "sub", "near", "near_all"})
    if (!c.meta.count(k)) return std::string("meta.txt has no ") + k;
  if (c.num("v") != 1) return "another file version";
  c.chain = static_cast<int>(c.num("chain")), c.layout = static_cast<int>(c.num("layout"));
  if (!ReadBin(d + "cb10.bin", b) || !ReadBin(d + "cb11.bin", b2) || !CamFrom(b.data(), b.size(), b2.data(), b2.size(), c.cam)) return "no camera";
  auto words = [&](const char* n, size_t per, std::vector<uint32_t>& w) {
    if (!ReadBin(d + n, b) || b.size() % (4 * per)) return false;
    w = Words(b);
    return true;
  };
  std::vector<uint32_t> w;
  if (!words("t9.bin", 1, c.t9)) return "no t9.bin";
  if (c.meta.count("open")) {  // recordings before 2026-12-17 have none
    if (!words("open.bin", 1, w) || w.size() != static_cast<size_t>(c.num("open"))) return "no open.bin";
    c.open.assign(w.begin(), w.end());
  }
  if (!words("near.bin", 3, w)) return "no near.bin";
  for (size_t i = 0; i < w.size(); i += 3) c.near3.push_back({w[i], w[i + 1] | static_cast<uint64_t>(w[i + 2]) << 32});
  if (!words("items.bin", 3, w)) return "no items.bin";
  for (size_t i = 0; i < w.size(); i += 3) c.items.push_back({w[i], w[i + 1], w[i + 2]});
  if (!words("draws.bin", 4, w)) return "no draws.bin";
  for (size_t i = 0; i < w.size(); i += 4) c.draws.push_back({w[i], w[i + 1], w[i + 2] & 0xffffff, w[i + 3]});
  if (!words("recs.bin", 1, w)) return "no recs.bin";
  const size_t parse = static_cast<size_t>(c.num("parse")), asub = static_cast<size_t>(c.num("asub"));
  for (size_t i = 0; i < w.size(); ++i) {
    ++c.recs[w[i]];
    if (i >= parse) (i >= asub ? c.childB : c.auxB).insert(w[i]);
  }
  for (long long k = 0; k < c.num("aux"); ++k) {
    if (!ReadBin(d + "aux" + std::to_string(k) + ".bin", b) || b.size() < 24) return "an aux file is missing";
    uint32_t h[6];
    memcpy(h, b.data(), 24);
    if (b.size() != 24ull + h[4] + h[5]) return "an aux file is cut";
    Aux a;
    a.x = h[1], a.snap = h[2], a.stride = h[3];
    a.cb0.assign(b.begin() + 24, b.begin() + 24 + h[4]);
    a.list.assign(b.begin() + 24 + h[4], b.end());
    c.aux.push_back(std::move(a));
  }
  return "";
}

// A block of a list along a path: its entry and which instances (Session::pool), whoever they come from: a recording, or DCS's writes since (NewBlock).
struct UBlock {
  uint32_t b;
  uint64_t fetch;
  Block blk;
};
struct Use {
  bool around = true;      // every block around the camera; false: only the view's own list
  bool list52 = true;      // the CPU's list is tested object by object; false: all levels of its types count as possible
  bool aux = true;         // false: the producers without blocks are left out (an upper bound, no proof)
  bool ground = true;      // false: only S125 is left out (what its missing bound costs, no proof)
  bool rest = false;       // every entry recorded of the ground details' list, not only the ones in use
  double move = 25;
};
inline void All(Result& r, const char* why) {
  r.all = true;
  if (!r.why) r.why = why;
}
inline void MarkType(const Tables& t, int32_t type, Result& r) {
  if (type < 0 || static_cast<size_t>(type) >= t.nObj) return;
  MarkAllLods(t, type, r);
  if (t.obj[type].subCount > 0) {
    if (r.parent.size() <= static_cast<size_t>(type)) r.parent.resize(type + 1, 0);
    r.parent[type] = 1;
  }
}
// What the blocks of chain c can fill, children not yet closed. cam / path: another camera than the recorded one, the region a path around it
// (notes/empty-items-flight.md: the lever's lists for an aircraft in flight are proven along its way, from the same recordings).
inline void FromBlocks(Session& s, const Chain& c, const Tables& t, const Block* t8, size_t n8, const Use& u, Result& r, const Cam* cam = nullptr, const eregion::Way* path = nullptr,
                       const std::vector<UBlock>* blocks = nullptr) {
  eregion::Tests band;
  band.frustum = false;
  eregion::Region g{u.move, 0, 0};
  if (path) g.Along(*path), g.originSlack = eilist::kOriginSlack;
  const Cam& at = cam ? *cam : c.cam;
  if (blocks) {  // along a path the frame's own list is asked live (eilist::Usable)
    for (const UBlock& e : *blocks) {
      const std::vector<Rec>* recs = s.Recs(c.layout, e.fetch, e.blk);
      if (!recs) return All(r, "a block whose instances are not whole");
      for (const Rec& rec : *recs) eregion::EvalRecRegion(t, at, g, e.blk, rec, r, band);
    }
    return;
  }
  std::unordered_set<uint32_t> listed(c.t9.begin(), c.t9.end());
  size_t seen = 0, want = 0;
  for (uint32_t b : listed) want += b < n8 && t8[b].count;
  for (const auto& e : c.near3) {
    if (!u.around && !listed.count(e.first)) continue;
    if (e.first >= n8) continue;
    const std::vector<Rec>* recs = s.Recs(c.layout, e.second, t8[e.first]);
    if (!recs) return All(r, "a block whose instances are not whole");
    seen += listed.count(e.first);
    for (const Rec& rec : *recs) eregion::EvalRecRegion(t, at, g, t8[e.first], rec, r, band);
  }
  if (seen != want) All(r, "a block of its list was not recorded");
}
// The birds' producer (12 kernels of 2.9.31, all with birdRoute): t7 of 24 bytes, t8 of 36. The type is parseInstance__object, word 2 of b0, for the whole
// dispatch: every record it writes is one of that type's levels (t4 from lodStart to lodCount), every parent that type [S, all 12].
using eilist::kBirdStride;
constexpr uint32_t kBirdType = 8;
// What the producers without blocks of chain c can fill, for a camera near `cam` (or near its path).
inline void FromAux(const Chain& c, const Cam& cam, const Tables& t, const Use& u, Result& r, const eregion::Way* path = nullptr) {
  eregion::Tests band;
  band.frustum = false;
  for (const Aux& a : c.aux) {
    uint32_t n = 0;
    if (a.stride == 52 && a.cb0.size() >= 16) {
      memcpy(&n, a.cb0.data() + 8, 4);
      n = (std::min)(n, a.x * 128);
      if (a.list.size() < n * 52ull) return All(r, "the CPU's object list (52 bytes) is cut");
      for (uint32_t i = 0; i < n; ++i) {
        float f[13];
        memcpy(f, a.list.data() + i * 52ull, 52);
        Rec rec{};
        memcpy(&rec.type, &f[9], 4);
        if (rec.type < 0) continue;
        if (!u.list52) {
          MarkType(t, rec.type, r);
          continue;
        }
        const float s = std::sqrt(f[3] * f[3] + f[4] * f[4] + f[5] * f[5]);
        rec.sMin = rec.sMax = s, rec.zMax = s;
        for (int k = 0; k < 3; ++k) rec.pMin[k] = rec.pMax[k] = f[k];
        memcpy(&rec.optOr, &f[11], 4);
        (rec.optOr & 8) ? (rec.any8 = true) : (rec.anyNo8 = true);
        if (!std::isfinite(s) || !std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2])) rec.bad = true;
        Block blk{};  // its places are already relative to the origin
        memcpy(blk.pos, cam.origin, 12);
        eregion::Region g{u.move, 0, 0};
        if (path) g.Along(*path), g.originSlack = eilist::kOriginSlack;
        eregion::EvalRecRegion(t, cam, g, blk, rec, r, band);
      }
    } else if (a.stride == 32 && !u.ground) {
      continue;
    } else if (a.stride == 32 && a.cb0.size() >= 52) {
      memcpy(&n, a.cb0.data() + 48, 4);
      if (a.list.size() < n * 32ull) return All(r, "the ground details' list (32 bytes) is cut");
      if (u.rest) n = static_cast<uint32_t>(a.list.size() / 32);
      for (uint32_t i = 0; i < n; ++i) {
        int32_t type;
        memcpy(&type, a.list.data() + i * 32ull + 24, 4);
        MarkType(t, type, r);
      }
    } else if (a.stride == kBirdStride && a.cb0.size() >= 16) {
      int32_t type;
      memcpy(&type, a.cb0.data() + kBirdType, 4);
      if (type < 0 || static_cast<size_t>(type) >= t.nObj) return All(r, "the birds' type is not in the table");
      MarkType(t, type, r);
    } else {
      return All(r, a.stride ? "a producer of a shape nobody has read" : "a producer with another camera, other tables or a list read from its middle");
    }
  }
}
inline void Join(Result& a, const Result& b) {
  a.all = a.all || b.all;
  if (!a.why) a.why = b.why;
  auto orv = [](std::vector<uint8_t>& x, const std::vector<uint8_t>& y) {
    if (x.size() < y.size()) x.resize(y.size(), 0);
    for (size_t i = 0; i < y.size(); ++i) x[i] |= y[i];
  };
  orv(a.bucket, b.bucket), orv(a.parent, b.parent);
}

struct PassCount {
  uint32_t draws = 0, emptyDraws = 0, provenDraws = 0, items = 0, emptyItems = 0, provenItems = 0;
  uint32_t wrong = 0, wrongAux = 0, wrongChild = 0;  // called empty, count not 0; the bucket was also written by those producers
  uint32_t full = 0;                                 // draws with a count, each a chance to be wrong
  uint64_t emptyTicks = 0, provenTicks = 0;
};
struct Count {
  PassCount p[kPasses];
  bool all = false;
  uint32_t badCount = 0;  // a draw's count is not the number of its bucket's records: the recording is not trusted
};
inline Count CountOf(const Chain& c, const Result& r) {
  Count o;
  o.all = r.all;
  for (const Draw& d : c.draws) {
    if (d.pass >= kPasses) continue;
    PassCount& p = o.p[d.pass];
    const bool proven = !r.Possible(d.bucket);
    ++p.draws;
    if (!d.count) ++p.emptyDraws, p.provenDraws += proven;
    else {
      ++p.full;
      if (proven) ++p.wrong, p.wrongAux += c.auxB.count(d.bucket) ? 1 : 0, p.wrongChild += c.childB.count(d.bucket) ? 1 : 0;
    }
    auto it = c.recs.find(d.bucket);
    o.badCount += (it == c.recs.end() ? 0u : it->second) != d.count;
  }
  for (const Item& i : c.items) {
    if (!i.n || static_cast<size_t>(i.draw0) + i.n > c.draws.size()) continue;  // drew nothing in a counted pass
    const uint32_t pass = c.draws[i.draw0].pass;
    if (pass >= kPasses) continue;
    bool empty = true, proven = true;
    for (uint32_t k = i.draw0; k < i.draw0 + i.n; ++k) {
      empty = empty && !c.draws[k].count;
      proven = proven && !r.Possible(c.draws[k].bucket);
    }
    PassCount& p = o.p[pass];
    ++p.items;
    if (empty) ++p.emptyItems, p.emptyTicks += i.ticks;
    if (empty && proven) ++p.provenItems, p.provenTicks += i.ticks;
  }
  return o;
}
// cam / path: as FromBlocks; nullptr = the recorded camera, a point.
inline Result Prove(Session& s, const Chain& c, const Use& u, const Cam* cam = nullptr, const eregion::Way* path = nullptr) {
  Result r;
  Tables t;
  const Block* t8 = nullptr;
  size_t n8 = 0;
  if (!s.TabsOf(c, t, t8, n8)) {
    All(r, "the tables cannot be read");
    return r;
  }
  if (u.aux && c.num("foreign")) All(r, "a kernel nobody knows wrote into it");  // a producer nobody knows wrote into this chain
  FromBlocks(s, c, t, t8, n8, u, r, cam, path);
  if (u.aux) FromAux(c, cam ? *cam : c.cam, t, u, r, path);
  if (!r.all) CloseChildren(t, r);
  if (r.all && !r.why) r.why = "a parent without its children";
  return r;
}
// The shapes of a chain's other producers, for the log: stride x groups.
inline std::string AuxOf(const Chain& c) {
  std::string o;
  for (const Aux& a : c.aux) o += (o.empty() ? "" : " ") + std::to_string(a.stride) + "x" + std::to_string(a.x);
  return o.empty() ? "none" : o;
}
// May the proof made for chain a answer for chain b? "" or why not.
inline const char* Usable(Session& s, const Chain& a, const Chain& b, double move) {
  if (a.cam.ortho != b.cam.ortho || a.cam.rtLights != b.cam.rtLights || memcmp(&a.cam.factor, &b.cam.factor, 4) ||
      memcmp(&a.cam.orthoDist, &b.cam.orthoDist, 4))
    return "zoom";
  if (memcmp(a.cam.origin, b.cam.origin, 12)) return "origin";
  double d2 = 0;
  for (int k = 0; k < 3; ++k) d2 += (static_cast<double>(a.cam.lodZero[k]) - b.cam.lodZero[k]) * (static_cast<double>(a.cam.lodZero[k]) - b.cam.lodZero[k]);
  if (!(d2 <= move * move)) return "cell";
  for (const char* k : {"t3", "t4", "sub"})
    if (a.meta.at(k) != b.meta.at(k)) return "tables";
  if (a.layout != b.layout) return "layout";
  Tables t;
  const Block *ta = nullptr, *tb = nullptr;
  size_t na = 0, nb = 0;
  if (!s.TabsOf(a, t, ta, na) || !s.TabsOf(b, t, tb, nb)) return "tables";
  std::unordered_map<uint32_t, uint64_t> fa(a.near3.begin(), a.near3.end()), fb(b.near3.begin(), b.near3.end());
  for (uint32_t x : b.t9) {
    if (x >= nb || !tb[x].count) continue;
    auto i = fa.find(x), j = fb.find(x);
    if (i == fa.end() || j == fb.end()) return "block";
    if (x >= na || memcmp(&ta[x], &tb[x], sizeof(Block)) || (i->second != j->second && s.pool[i->second] != s.pool[j->second])) return "changed";
  }
  return "";
}
// The list for [RtMeasure] EmptyItemsSkip. A place counts as proven only if the proof of every recording says so, with the CPU's object list refused
// (every level of its types is possible: the objects may move). "" or why there is no list.
constexpr size_t kCut = 16u << 20;  // empty_live.h kAuxListMax: a list of this size may go on
struct Made {
  float move = eilist::kMove;  // the radius the list was proven for
  std::vector<eilist::Place> places;
  std::vector<eilist::Cam> cams;
  std::vector<uint8_t> harmless;  // by type
  std::vector<uint32_t> tab[3];   // the tables
  uint32_t gen = 0, roles = 0;
  size_t used = 0;       // the recordings it is made from
  std::string left;      // those left out, and why
  eiview::View view;    // MakeView; empty: none
  std::string noView;   // ... and why
  eicell::Cells cells;  // MakeCells; empty: none
  std::string noCells;  // ... and why
  std::vector<uint32_t> newFits;             // along a path: a bit for each block of Path::news that is in the proof
  size_t newIn = 0, newOut = 0, blocks = 0;  // ... how many are, and how many are not known whole; the blocks proven over
  // Path::explain: the draws of the recordings, those without an instance, those of them the list calls empty at some reach, and what could fill each of the
  // others within the least reach (the first that applies): an instance of the blocks, an object of the CPU's list, a ground detail, a child of one of them;
  // other: nothing in this chain, but in another one that draws from the same place.
  struct {
    uint32_t drawn = 0, empty = 0, proven = 0, blocks = 0, objects = 0, ground = 0, children = 0, other = 0;
  } why;
};
// The types none of whose levels, nor any of their children's, fills a proven bucket.
inline std::vector<uint8_t> Harmless(const Tables& t, const std::unordered_set<uint32_t>& proven) {
  std::vector<uint8_t> ok(t.nObj, 1);
  for (size_t i = 0; i < t.nObj; ++i) {
    Result r;
    MarkAllLods(t, static_cast<int32_t>(i), r);
    for (uint32_t b : proven)
      if (r.Possible(b)) ok[i] = 0;
  }
  for (bool more = true; more;) {
    more = false;
    for (size_t i = 0; i < t.nObj; ++i) {
      const Obj& o = t.obj[i];
      for (int32_t k = 0; ok[i] && k < o.subCount; ++k) {
        const int64_t si = static_cast<int64_t>(o.subStart) + k;
        if (si < 0 || static_cast<size_t>(si) >= t.nSub) continue;
        const int32_t c = t.sub[si].subobject;
        if (c >= 0 && static_cast<size_t>(c) < t.nObj && !ok[c]) ok[i] = 0, more = true;
      }
    }
  }
  return ok;
}
inline eilist::Cam CamOf(const Chain& c) {
  eilist::Cam k;
  memcpy(k.k.lodZero, c.cam.lodZero, 12), memcpy(k.k.origin, c.cam.origin, 12);
  k.k.rtLights = c.cam.rtLights, k.k.ortho = c.cam.ortho, k.k.orthoDist = c.cam.orthoDist, k.k.factor = c.cam.factor, k.layout = c.layout;
  return k;
}
// The view part of a list (empty_item_view.h): the places the distance does not prove as far as eiview::kMove, with the directions something could fill them
// from. For the chains with a perspective only, around P0: the first such recording's lodZeroPos, or `at` (origin, lodZero) for a list along a path, whose
// blocks are `uni`. Every input that is not whole ends it: then the list has no view part. m.places is made.
inline void MakeView(Session& s, const std::vector<std::unique_ptr<Chain>>& ch, Made& m, const float* origin = nullptr, const float* lodZero = nullptr,
                     const std::vector<UBlock>* uni = nullptr) {
  m.view = eiview::View{}, m.noView.clear();
  eiview::View v;
  eiview::Masks all;
  std::vector<const Chain*> per;
  for (const auto& c : ch)
    if (!c->cam.ortho && c->unfit.empty()) per.push_back(c.get());
  const auto no = [&](const std::string& why) { m.noView = why; };
  if (per.empty()) return no("no view was recorded");
  Cam p0 = per[0]->cam;
  if (origin) memcpy(p0.origin, origin, 12), memcpy(p0.lodZero, lodZero, 12), v.slack = eilist::kOriginSlack;
  for (const Chain* c : per) v.sunLen = (std::max)(v.sunLen, eiview::SunLen(c->cam.sun));
  v.sunLen = v.sunLen * 1.1 + 0.05;  // the sun may go on for some minutes
  if (!std::isfinite(v.sunLen)) return no("a sun that is no number");
  std::vector<std::unordered_set<uint64_t>> did;  // by camera of v.cams: the blocks' contents it has (a fetch is one block's instances)
  Use u;
  u.list52 = false, u.rest = true;
  for (const Chain* c : per) {
    Tables t;
    const Block* t8 = nullptr;
    size_t n8 = 0;
    if (c->num("foreign") || !s.TabsOf(*c, t, t8, n8)) return no(c->name + ": a producer or a table nobody can read");
    if (!uni && memcmp(c->cam.origin, p0.origin, 12)) return no(c->name + ": another origin");
    Cam at = p0;
    at.factor = c->cam.factor, at.rtLights = c->cam.rtLights, at.ortho = c->cam.ortho, at.orthoDist = c->cam.orthoDist;
    size_t k = 0;
    while (k < v.cams.size() && !(v.layouts[k] == c->layout && !memcmp(&v.cams[k].factor, &at.factor, 4) && (v.cams[k].rtLights != 0) == (at.rtLights != 0))) ++k;
    if (k == v.cams.size()) v.cams.push_back(at), v.layouts.push_back(c->layout), did.emplace_back();

    std::vector<UBlock> own;
    if (!uni)
      for (const auto& e : c->near3) {
        if (e.first >= n8) return no(c->name + ": a block outside the table");
        own.push_back({e.first, e.second, t8[e.first]});
      }
    for (const UBlock& e : uni ? *uni : own) {
      uint64_t key = e.fetch * 0x9E3779B97F4A7C15ull ^ e.b;  // with the entry it is read by
      for (uint32_t w = 0, x; w < 5; ++w) memcpy(&x, reinterpret_cast<const uint8_t*>(&e.blk) + w * 4, 4), key = (key ^ x) * 0x100000001b3ull;
      if (!did[k].insert(key).second) continue;
      const auto p = s.pool.find(e.fetch);
      const size_t n = (std::min)(e.blk.count, 128u);
      if (n && (p == s.pool.end() || p->second.size() < n * 8)) return no(c->name + ": a block whose instances are not whole");
      if (n) eiview::AddBlock(t, v.cams[k], c->layout, v.sunLen, v.slack, e.blk, p->second.data(), all);
    }
    Result a;
    FromAux(*c, at, t, u, a);  // the CPU's objects may move, the ground details' places are not bounded: anywhere
    if (a.all) return no(c->name + ": nothing can be proven of another producer");
    all.cur.All();
    for (size_t i = 0; i < a.bucket.size(); ++i)
      if (a.bucket[i]) all.Mark(static_cast<int32_t>(i));
    for (size_t i = 0; i < a.parent.size(); ++i)
      if (a.parent[i]) all.MarkParent(static_cast<int32_t>(i));
  }
  Tables t;
  const Block* t8 = nullptr;
  size_t n8 = 0;
  if (!s.TabsOf(*per[0], t, t8, n8)) return no("the tables cannot be read");
  v.p0 = p0;
  eiview::Children(t, all);
  if (all.all) return no("a parent without its children");
  std::unordered_map<uint32_t, size_t> of;  // bucket -> its place here
  std::unordered_set<uint32_t> buckets;
  for (const eilist::Place& p : m.places) {
    if (p.proven && (p.reach > 0 ? p.reach : m.move) >= eiview::kMove) continue;
    const eiview::Mask mask = p.bucket < all.bucket.size() ? all.bucket[p.bucket] : eiview::Mask{};
    if (mask.Whole()) continue;
    if (v.index.size() <= p.place / 8) v.index.resize(p.place / 8 + 1, 0);
    of[p.bucket] = v.places.size();
    v.places.push_back({p.place, p.bucket}), v.mask.push_back(mask), buckets.insert(p.bucket);
    v.index[p.place / 8] = static_cast<uint32_t>(v.places.size());
  }
  // each recording is asked first: no draw it has may be called hidden for its own view
  for (const Chain* c : per) {
    eiview::Mask see;
    double d2 = 0;
    for (int i = 0; i < 3; ++i) d2 += std::pow(static_cast<double>(c->cam.lodZero[i]) + c->cam.origin[i] - p0.lodZero[i] - p0.origin[i], 2);
    if (!(d2 <= eiview::kMove * eiview::kMove)) continue;  // it was made elsewhere
    eiview::Touched(c->cam.planes, c->cam.lodZero, see);
    for (const Draw& d : c->draws) {
      const auto i = of.find(d.bucket);
      if (d.count && i != of.end() && !v.mask[i->second].Meets(see)) return no(c->name + ": a draw out of its view is not empty");
    }
  }
  const std::vector<uint8_t> ok = Harmless(t, buckets);
  v.harmless.assign((ok.size() + 31) / 32, 0);
  for (size_t i = 0; i < ok.size(); ++i) v.harmless[i >> 5] |= static_cast<uint32_t>(ok[i] != 0) << (i & 31);
  m.view = std::move(v);
}
// The cascade part of a list (empty_item_cells.h): the places the distance does not prove as far as the widest tier, with the cells around P0 that hold something that could fill
// them. For the chains of the cascades only, around P0: the first such recording's lodZeroPos, or `at` (origin, lodZero) and the way ahead for a list along a path, whose
// blocks are `uni`. Every input that is not whole ends it. A place the CPU's objects (of any chain) or the ground details could fill is none of it. m.places is made (the third class's too).
inline void MakeCells(Session& s, const std::vector<std::unique_ptr<Chain>>& ch, Made& m, const float* origin = nullptr, const float* lodZero = nullptr, const eregion::Way* way = nullptr,
                      const std::vector<UBlock>* uni = nullptr) {
  m.cells = eicell::Cells{}, m.noCells.clear();
  eicell::Cells v;
  std::vector<const Chain*> per;
  for (const auto& c : ch)
    if (c->cam.ortho && c->unfit.empty()) per.push_back(c.get());
  const auto no = [&](const std::string& why) { m.noCells = why; };
  if (per.empty()) return no("no cascade was recorded");
  Cam p0 = per[0]->cam;
  p0.rtLights = 0;  // see Dark (MakeList)
  if (origin) memcpy(p0.origin, origin, 12), memcpy(p0.lodZero, lodZero, 12), v.slack = eilist::kOriginSlack;
  if (way) v.way = *way;
  for (const Chain* c : per) v.sunLen = (std::max)(v.sunLen, eiview::SunLen(c->cam.sun));
  v.sunLen = v.sunLen * 1.1 + 0.05;  // the sun may go on for some minutes
  if (!std::isfinite(v.sunLen)) return no("a sun that is no number");
  v.p0 = p0;
  Use u;
  u.list52 = false, u.rest = true;
  // what the other producers could fill, from anywhere
  Tables t;
  const Block* t8 = nullptr;
  size_t n8 = 0;
  Result far1;
  for (const Chain* c : per) {
    if (c->num("foreign") || !s.TabsOf(*c, t, t8, n8)) return no(c->name + ": a producer or a table nobody can read");
    if (!uni && memcmp(c->cam.origin, p0.origin, 12)) return no(c->name + ": another origin");
    FromAux(*c, p0, t, u, far1);
    if (far1.all) return no(c->name + ": nothing can be proven of another producer");
  }
  if (!s.TabsOf(*per[0], t, t8, n8)) return no("the tables cannot be read");
  // DCS uploads the objects of all of a frame's chains before the first of them draws: while a cascade draws, the later chains' stand there without their dispatch, and the
  // guard cannot tell them from this chain's own gone past it (Unjudged). So what any chain's objects could fill is none of the part (flight 20261223-0633: it was never on).
  for (const auto& c : ch) {
    std::vector<int32_t> types = c->open;
    for (const Aux& a : c->aux) {
      if (a.stride != 52) continue;
      if (a.list.size() >= kCut) return no(c->name + ": the objects of a chain are cut");
      for (size_t at = 0; at + 52 <= a.list.size(); at += 52) types.push_back(0), memcpy(&types.back(), &a.list[at + 36], 4);  // the whole list, as the guard: also what an earlier, longer one left
    }
    for (int32_t type : types) {
      if (type == INT32_MIN) return no(c->name + ": objects nobody could read");
      MarkType(t, type, far1);
    }
  }
  CloseChildren(t, far1);
  if (far1.all) return no("a parent without its children");
  std::vector<uint32_t> buckets;
  auto want = std::make_shared<std::vector<int32_t>>();
  const auto useful = [&] {  // the types that could fill one of `buckets`, by themselves or by their children
    std::vector<uint8_t> x = Harmless(t, std::unordered_set<uint32_t>(buckets.begin(), buckets.end()));
    for (uint8_t& b : x) b = !b;
    return x;
  };
  for (const eilist::Place& p : m.places) {
    if ((p.proven && (p.reach > 0 ? p.reach : m.move) >= eicell::kTier[eicell::kTiers - 1]) || far1.Possible(p.bucket) || p.bucket >= eiview::kBuckets || p.place % 8) continue;
    if (want->size() <= p.bucket) want->resize(p.bucket + 1, -1);
    if ((*want)[p.bucket] < 0) (*want)[p.bucket] = static_cast<int32_t>(buckets.size()), buckets.push_back(p.bucket);
  }
  if (buckets.empty()) return no("no place");
  const auto marks = std::make_unique<eicell::Marks>();
  eicell::Marks& all = *marks;
  all.Begin(want, buckets.size(), t.nObj);
  v.useful = useful();
  std::vector<std::unordered_set<uint64_t>> did;  // by camera of v.cams: the blocks' contents it has
  for (const Chain* c : per) {
    Tables own;
    if (!s.TabsOf(*c, own, t8, n8)) return no(c->name + ": the tables cannot be read");
    Cam at = p0;
    at.factor = c->cam.factor, at.ortho = c->cam.ortho, at.orthoDist = c->cam.orthoDist;
    size_t k = 0;  // the parser reads the constant distance for 1 only
    while (k < v.cams.size() && !(v.layouts[k] == c->layout && !memcmp(&v.cams[k].factor, &at.factor, 4) && (v.cams[k].ortho == 1) == (at.ortho == 1) && (at.ortho != 1 || !memcmp(&v.cams[k].orthoDist, &at.orthoDist, 4)))) ++k;
    if (k == v.cams.size()) v.cams.push_back(at), v.layouts.push_back(c->layout), did.emplace_back();
    std::vector<UBlock> mine;
    if (!uni)
      for (const auto& e : c->near3) {
        if (e.first >= n8) return no(c->name + ": a block outside the table");
        mine.push_back({e.first, e.second, t8[e.first]});
      }
    for (const UBlock& e : uni ? *uni : mine) {
      uint64_t key = e.fetch * 0x9E3779B97F4A7C15ull ^ e.b;
      for (uint32_t w = 0, x; w < 5; ++w) memcpy(&x, reinterpret_cast<const uint8_t*>(&e.blk) + w * 4, 4), key = (key ^ x) * 0x100000001b3ull;
      if (!did[k].insert(key).second) continue;
      const auto p = s.pool.find(e.fetch);
      const size_t n = (std::min)(e.blk.count, 128u);
      if (n && (p == s.pool.end() || p->second.size() < n * 8)) return no(c->name + ": a block whose instances are not whole");
      if (n) eicell::AddBlock(own, v.cams[k], v.way, c->layout, v.sunLen, v.slack, v.useful, e.blk, p->second.data(), all);
    }
  }
  eicell::Children(t, all);
  if (all.all) return no("a parent without its children");
  eicell::Fill(v, all, buckets);
  if (v.buckets.empty()) return no("no place");
  buckets = v.buckets, v.useful = useful();
  for (const eilist::Place& p : m.places) {
    const int32_t i = p.bucket < v.want->size() ? (*v.want)[p.bucket] : -1;
    if (i < 0 || p.place % 8) continue;
    if (v.index.size() <= p.place / 8) v.index.resize(p.place / 8 + 1, 0);
    v.index[p.place / 8] = static_cast<uint32_t>(i) + 1, ++v.places;
  }
  // each recording is asked first: no draw it has may be called hidden for its own cascade
  for (const Chain* c : per) {
    int tier;
    if (eicell::Holds(v, c->cam, &tier)) continue;  // it was made elsewhere
    eicell::Set see;
    eicell::Seen(v, c->cam, see);
    for (const Draw& d : c->draws)
      if (const uint32_t i = v.At(d.off / 4); d.count && i && d.bucket == v.buckets[i - 1] && eicell::Hides(v, tier, i - 1, see)) return no(c->name + ": a draw outside its cascade is not empty");
  }
  m.cells = std::move(v);
}
inline uint32_t WatchOf(const Chain& c) { return static_cast<uint32_t>((std::max)(0ll, c.num("watch"))); }
// A list for an aircraft in flight (notes/empty-items-flight.md): proven not around the recorded cameras but along a path from a camera of now, with the
// zoom, layout and blocks of each recording, in tiers: each place carries the largest of `tiers` (metres around the path, ascending) at which the proof
// of every recording calls its bucket empty, and that of every smaller tier too.
struct Path : eregion::Way {              // the way ahead (seg, bend): the proof holds for lodZeroPos within a tier of lodZero .. lodZero + seg and the pieces behind it
  float origin[3] = {}, lodZero[3] = {};  // TerrainContext_Origin and SharedParams_lodZeroPos of now
  std::vector<double> tiers;
  // What DCS wrote into the blocks since the recordings (empty_item_guard.h Marked): it stands in the place of what a recording had, and a block that came
  // since is one of the list's. Of one whose content is not known whole nothing is said: it is no block of the list, and a chain that lists it is DCS's.
  const std::unordered_map<uint32_t, struct NewBlock>* news = nullptr;
  bool explain = false;  // Made::why
  double viewAt = -1;    // the view part's place P0 (MakeView): so many metres ahead along the way; below 0: none. The render thread asks each chain for eiview::kMove of it (Holds)
  const std::map<uint32_t, struct UBlock>* carry = nullptr;  // blocks no recording here has, as earlier ones under the same watch had them: they stand unless DCS wrote to them (news)
  const std::map<uint32_t, uint32_t>* places = nullptr;  // more places (place -> bucket) than the recordings drew: those made while a list was in use have none of its items
};
struct NewBlock {
  Block blk{};
  std::shared_ptr<const std::vector<uint32_t>> w;
  bool entry = false, entryW = false, instW = false;  // its entry is known; its entry, its instances were written to
  uint64_t ver = 0;                                   // never the same twice
  uint64_t instVer = 0;                               // of its instances: the pool has them by it, and then w may be empty
};
constexpr uint64_t kNewFetch = 1ull << 63;  // Session::pool and built: instances DCS wrote, by their version; a recording's fetches count from 1
// A recording nothing can be proven from is left out whole: its places, camera, blocks and producers, as if that chain had not been recorded. Sound,
// because no part of a list speaks of a chain by its number: the live guard takes a chain only by what it reads (empty_item_guard.h, eilist::Usable: the
// zoom, layout, origin and distance of a kept recording's camera, only blocks a kept recording had or that were judged since, the tables of the watch,
// and every other producer by its shape and types: OnAux, OnSub, GuardOther), and that is all the kept proofs rest on. So such a chain is DCS's while it
// has what the proof could not read, and may be used without it, by a proof that covers it. Two things of it still count: a place it had with another
// bucket, and a ground details' list that is cut (the guard knows that producer by its shape alone): both end the whole list, as before.
// A recording whose own draws or counts contradict its proof still ends the list: that speaks against the proof.
// Dark: the word for the realtime lights in a cascade's constants is not initialised by DCS (3 of 40 recordings of cascade 0 had a 0 there, the others
// numbers like a58fe768; notes/empty-items-flight.md): zero in one frame and not in the next. The parser reads it only to pass over objects that are
// lights when it is not 0, so a proof with a 0 covers both (eregion::EvalRecRegion). A cascade is proven with 0, and its list holds for either word.
// move: metres from each recorded camera the proof must hold for (the measurement's lists: 25, eilist::kMove). path: the list is made for it instead
// (each recording is still asked first whether its own proof, at its own camera, is right about its own draws).
inline std::string MakeList(Session& s, const std::vector<std::unique_ptr<Chain>>& ch, Made& m, double move = eilist::kMove, const Path* path = nullptr, bool view = false,
                            const std::map<uint32_t, uint32_t>* more = nullptr, bool cells = false) {  // more: places no recording has draws of, with their buckets ([D3D] EmptyItemSkipVert)
  auto& places = m.places;
  auto& cams = m.cams;
  Use u;
  u.list52 = false, u.rest = true;
  if (!(move >= 0 && move <= 1e5)) return "a radius out of range";
  u.move = move, m.move = static_cast<float>(move);
  if (path) {
    if (path->tiers.empty() || path->tiers.size() > 16) return "no tiers";
    for (size_t i = 0; i < path->tiers.size(); ++i)
      if (!(path->tiers[i] > 0 && path->tiers[i] <= 1e5) || (i && !(path->tiers[i] > path->tiers[i - 1]))) return "tiers out of order";
    double len = 0;
    for (int k = 0; k < 3; ++k) {
      if (!std::isfinite(path->seg[k]) || !std::isfinite(path->lodZero[k]) || !std::isfinite(path->origin[k])) return "a path that is no number";
      len += path->seg[k] * path->seg[k];
    }
    if (std::sqrt(len) > 1e5) return "a path out of range";
    if (path->bend.n < 0 || path->bend.n > eregion::kBends) return "a way of too many pieces";
    for (int i = 0; i < path->bend.n; ++i)
      for (float x : path->bend.at[i])
        if (!(std::fabs(x) <= 1e5f)) return "a path out of range";
    m.move = static_cast<float>(path->tiers.back());
  }
  // Which recordings can be used at all: each is asked by its own proof at its own camera, once for lists along a path.
  std::vector<Chain*> keep;
  std::vector<Result> r;
  for (const auto& c : ch) {
    for (const char* k : {"t3", "t4", "sub"})
      if (c->meta.at(k) != ch[0]->meta.at(k)) return "the tables changed between the recordings";
    if (WatchOf(*c) != WatchOf(*ch[0])) return "recordings of two watches";
    for (const Aux& a : c->aux) {
      uint32_t n = 0;
      if (a.stride == 32 && a.cb0.size() >= 52) memcpy(&n, a.cb0.data() + 48, 4);
      if (a.stride == 32 && (a.list.size() >= kCut || a.cb0.size() < 52 || a.list.size() < n * 32ull)) return "the ground details' list is cut";
    }
    if (!path || (!c->sane && c->unfit.empty())) {
      Cam dark = c->cam;
      if (dark.ortho) dark.rtLights = 0;
      Result x = Prove(s, *c, u, &dark);
      c->unfit = x.all ? std::string(x.why ? x.why : "every bucket is possible") : "";
      if (!x.all) {
        const Count n = CountOf(*c, x);
        if (n.badCount) return c->name + ": counts and records do not agree";
        for (const PassCount& p : n.p)
          if (p.wrong) return c->name + ": a draw its proof calls empty is not";
        c->sane = true;
        r.push_back(std::move(x));
      }
    }
    if (c->unfit.empty()) keep.push_back(c.get());
    else m.left += (m.left.empty() ? "" : "; ") + c->name + ": " + c->unfit + " (producers " + AuxOf(*c) + ")";
  }
  m.used = keep.size();
  if (keep.empty()) return ch.empty() ? "no recording" : "nothing can be proven: " + m.left;
  std::vector<std::vector<Result>> tiered;  // by recording: the proof at each tier of the path
  std::map<std::string, std::vector<Result>> blockPart;
  // Along a path every recording is proven over the blocks of all of them (a cascade's recording has only those of its 40 km; in flight it lists
  // others soon): a block is taken when every recording's table has the same entry for it and every recording that read it read the same instances.
  // One DCS wrote to since is taken as it is now.
  std::vector<UBlock> uni;
  if (path) {
    std::map<uint32_t, uint64_t> pick;
    std::unordered_set<uint32_t> bad;
    const Block* ref = nullptr;
    size_t nRef = 0;
    if (path->carry)
      for (const auto& e : *path->carry) pick.emplace(e.first, e.second.fetch);
    const auto isNew = [&](uint32_t b) { return path->news && path->news->count(b); };
    for (Chain* c : keep) {
      Tables t;
      const Block* t8 = nullptr;
      size_t n8 = 0;
      if (!s.TabsOf(*c, t, t8, n8)) return c->name + ": the tables cannot be read";
      if (!ref) {
        ref = t8, nRef = n8;
        if (path->carry)
          for (const auto& e : *path->carry)
            if (!isNew(e.first) && (e.first >= n8 || memcmp(&e.second.blk, &t8[e.first], sizeof(Block)))) bad.insert(e.first);
      }
      for (const auto& e : c->near3) {
        const auto [it, fresh] = pick.emplace(e.first, e.second);
        if (fresh || it->second == e.second || isNew(e.first)) continue;
        const auto a = s.pool.find(it->second), b = s.pool.find(e.second);
        if (a == s.pool.end() || b == s.pool.end() || a->second != b->second) bad.insert(e.first);
      }
    }
    for (Chain* c : keep) {
      Tables t;
      const Block* t8 = nullptr;
      size_t n8 = 0;
      s.TabsOf(*c, t, t8, n8);
      if (t8 == ref) continue;
      for (const auto& e : pick)
        if (!isNew(e.first) && (e.first >= n8 || e.first >= nRef || memcmp(&t8[e.first], &ref[e.first], sizeof(Block)))) bad.insert(e.first);
    }
    for (const auto& e : pick)
      if (!isNew(e.first) && !bad.count(e.first) && e.first < nRef) uni.push_back({e.first, e.second, ref[e.first]});
    if (path->news) {
      std::unordered_set<uint64_t> have;
      for (const auto& e : *path->news) {
        const NewBlock& x = e.second;
        UBlock nb{e.first, kNewFetch | x.instVer, x.blk};
        if (x.instW) have.insert(nb.fetch);  // it may be all there is of them (NewBlock::w), whatever is known of the entry now
        bool ok = true;
        if (!x.entryW) ok = e.first < nRef, nb.blk = ok ? ref[e.first] : Block{};  // the entry stands since the watch began: every recording has it
        else ok = x.entry;
        const size_t words = (std::min)(nb.blk.count, 128u) * size_t{8};
        if (ok && words) {
          if (x.instW) {
            auto p = s.pool.find(nb.fetch);
            if (p == s.pool.end() && x.w && x.w->size() >= words) p = s.pool.emplace(nb.fetch, *x.w).first;
            ok = p != s.pool.end() && p->second.size() >= words;
          } else {  // its instances stand: as a recording read them
            const auto it = pick.find(e.first);
            const auto p = it == pick.end() ? s.pool.end() : s.pool.find(it->second);
            ok = p != s.pool.end() && p->second.size() >= words;
            if (ok) nb.fetch = it->second;
          }
        }
        ok ? ++m.newIn : ++m.newOut;
        if (!ok) continue;
        if (m.newFits.size() <= e.first >> 5) m.newFits.resize((e.first >> 5) + 1, 0);
        m.newFits[e.first >> 5] |= 1u << (e.first & 31);
        if (!words) continue;  // an empty block
        have.insert(nb.fetch), uni.push_back(nb);
      }
      const auto old = [&](uint64_t f) { return (f & kNewFetch) && !have.count(f); };  // overwritten since
      for (auto it = s.pool.begin(); it != s.pool.end();) it = old(it->first) ? s.pool.erase(it) : std::next(it);
      for (auto& made : s.built)
        for (auto it = made.begin(); it != made.end();) it = old(it->first) ? made.erase(it) : std::next(it);
    }
    m.blocks = uni.size();
  }
  std::vector<std::array<Result, 3>> input;  // Path::explain, by recording: what the blocks, the CPU's objects, the ground details fill within the least tier
  std::map<uint32_t, uint32_t> at;  // place -> bucket
  for (Chain* c : keep) {
    for (const Aux& a : c->aux)
      if (a.stride == 32) m.roles |= eilist::kGroundSeen;
    if (c->meta.at("sub").find_first_not_of('0') != std::string::npos) m.roles |= eilist::kSubSeen;
    if (path) {
      Cam at = c->cam;  // the recording's zoom, projection, lights and sun; the place of now
      memcpy(at.origin, path->origin, 12), memcpy(at.lodZero, path->lodZero, 12);
      if (at.ortho) at.rtLights = 0;  // see Dark
      Tables t;
      const Block* t8 = nullptr;
      size_t n8 = 0;
      if (!s.TabsOf(*c, t, t8, n8)) return c->name + ": the tables cannot be read";
      // the blocks' part is the same for recordings of one camera with the same blocks: made once (all that differs is the other producers)
      // (what of the camera the proof reads without the view: the path's place, the zoom, the projection and the lights)
      std::string sig(reinterpret_cast<const char*>(&at.factor), 4);
      sig.append(reinterpret_cast<const char*>(&at.ortho), 4).append(reinterpret_cast<const char*>(&at.orthoDist), 4).append(reinterpret_cast<const char*>(&at.rtLights), 4);
      sig.append(reinterpret_cast<const char*>(&c->layout), sizeof c->layout);
      for (const char* k : {"t3", "t4", "sub"}) sig += "|" + c->meta.at(k);  // not t8: each block carries its entry
      std::vector<Result>& part = blockPart[sig];
      Use v = u;
      if (part.empty())
        for (double tier : path->tiers) {
          v.move = tier;
          part.emplace_back();
          FromBlocks(s, *c, t, t8, n8, v, part.back(), &at, path, &uni);
        }
      if (path->explain) {
        input.emplace_back();
        input.back()[0] = part[0], v.move = path->tiers[0], v.ground = false;
        FromAux(*c, at, t, v, input.back()[1], path);
        v.ground = true;
        FromAux(*c, at, t, v, input.back()[2], path);
      }
      tiered.emplace_back();
      for (size_t i = 0; i < path->tiers.size(); ++i) {
        Result x = part[i], a;
        v.move = path->tiers[i];
        if (!x.all) FromAux(*c, at, t, v, a, path), Join(x, a);
        if (!x.all) CloseChildren(t, x);
        if (x.all) return c->name + ": nothing can be proven along the path: " + (x.why ? x.why : "a parent without its children");
        tiered.back().push_back(std::move(x));
      }
    }
    for (const Draw& d : c->draws) {
      if (d.off % 32) return "a place that is no draw's";
      const uint32_t place = d.off / 4;  // DCS counts in words, the recording in bytes
      if (!at.emplace(place, d.bucket).second && at[place] != d.bucket) return "one place with two buckets";
    }
    eilist::Cam k = CamOf(*c);
    if (path) {
      memcpy(k.k.lodZero, path->lodZero, 12), memcpy(k.k.origin, path->origin, 12);
      for (int i = 0; i < 3; ++i) k.path[i] = static_cast<float>(path->seg[i]);
      k.bend = path->bend;
      k.slack = eilist::kOriginSlack;
    }
    const auto knows = [&](uint32_t b) {
      if (k.blocks.size() <= b >> 5) k.blocks.resize((b >> 5) + 1, 0);
      k.blocks[b >> 5] |= 1u << (b & 31);
    };
    if (path) for (const UBlock& b : uni) knows(b.b);
    else for (const auto& b : c->near3) knows(b.first);
    bool have = false;
    for (const eilist::Cam& x : cams) have = have || (x.layout == k.layout && x.k.ortho == k.k.ortho && (x.k.rtLights != 0) == (k.k.rtLights != 0) && !memcmp(x.k.lodZero, k.k.lodZero, 12) &&
                                                     !memcmp(x.k.origin, k.k.origin, 12) && !memcmp(&x.k.orthoDist, &k.k.orthoDist, 8) && !memcmp(x.path, k.path, 12) && eregion::Same(x.bend, k.bend) && x.slack == k.slack && x.blocks == k.blocks);
    if (have) continue;
    const bool dark = k.k.ortho != 0;
    cams.push_back(k);
    if (dark) k.k.rtLights = !k.k.rtLights, cams.push_back(std::move(k));  // see Dark
  }
  if (path && path->places)
    for (const auto& e : *path->places)
      if (!at.insert(e).second && at[e.first] != e.second) return "one place with two buckets";
  if (at.empty()) return "no recording";
  if (more)
    for (const auto& e : *more)
      if (!at.insert(e).second) return "a place of the third class is taken";
  for (const auto& c : ch)
    for (const Draw& d : c->draws)
      if (const auto i = at.find(d.off / 4); !c->unfit.empty() && i != at.end() && i->second != d.bucket) return "one place with two buckets";
  for (const auto& e : at) {
    bool ok = true;
    for (const Result& x : r) ok = ok && !x.Possible(e.second);
    float reach = 0;
    if (path) {  // the largest tier up to which every recording's proof along the path calls it empty
      for (size_t i = 0; i < path->tiers.size(); ++i) {
        bool all = true;
        for (const auto& x : tiered) all = all && !x[i].Possible(e.second);
        if (!all) break;
        reach = static_cast<float>(path->tiers[i]);
      }
      ok = reach > 0;
    }
    places.push_back({e.first, e.second, ok ? 1u : 0u, reach});
  }
  if (path && path->explain) {
    std::unordered_map<uint32_t, bool> is;
    for (const eilist::Place& p : places) is[p.place] = p.proven != 0;
    for (size_t i = 0; i < keep.size(); ++i)
      for (const Draw& d : keep[i]->draws) {
        auto& y = m.why;
        ++y.drawn;
        if (d.count) continue;
        ++y.empty;
        if (is[d.off / 4]) ++y.proven;
        else if (input[i][0].Possible(d.bucket)) ++y.blocks;
        else if (input[i][1].Possible(d.bucket)) ++y.objects;
        else if (input[i][2].Possible(d.bucket)) ++y.ground;
        else if (tiered[i][0].Possible(d.bucket)) ++y.children;
        else ++y.other;
      }
  }
  std::unordered_set<uint32_t> proven;
  for (const eilist::Place& p : places)
    if (p.proven) proven.insert(p.bucket);
  Tables t;
  const Block* t8 = nullptr;
  size_t n8 = 0;
  if (!s.TabsOf(*ch[0], t, t8, n8)) return "the tables cannot be read";
  m.harmless = Harmless(t, proven), m.gen = WatchOf(*ch[0]);
  const char* const names[3] = {"t3", "t4", "sub"};
  const size_t each[3] = {16, 12, 19};
  for (int i = 0; i < 3; ++i) m.tab[i] = Words(*s.Tab(ch[0]->meta.at(names[i]))), m.tab[i].resize(m.tab[i].size() / each[i] * each[i]);
  if (view) {
    if (!path) MakeView(s, ch, m);
    else if (!(path->viewAt >= 0)) m.noView = "too fast: the camera is past what the masks hold for before their check is through";
    else {  // any P0 is right: the masks are made for it, over the blocks of the whole list, and used only within eiview::kMove of it
      float p0[3];
      double from[3] = {}, left = path->viewAt;
      for (int j = -1; j < path->bend.n; ++j) {
        double d[3], len = 0;
        for (int i = 0; i < 3; ++i) d[i] = (j < 0 ? path->seg[i] : static_cast<double>(path->bend.at[j][i])) - from[i], len += d[i] * d[i];
        len = std::sqrt(len);
        const double part = len > 0 ? (std::min)(left / len, 1.0) : 0;
        for (int i = 0; i < 3; ++i) from[i] += d[i] * part;
        if ((left -= len) <= 0) break;
      }
      for (int i = 0; i < 3; ++i) p0[i] = static_cast<float>(path->lodZero[i] + from[i]);
      MakeView(s, ch, m, path->origin, p0, &uni);
    }
  }
  if (cells) path ? MakeCells(s, ch, m, path->origin, path->lodZero, path, &uni) : MakeCells(s, ch, m);
  return "";
}
// The list as the engine reads it (the file's words, so that the same checks of eilist::Read stand), with the radius it was proven for.
inline const char* ListOf(const Made& m, eilist::List& l) {
  const char* why = eilist::Read(eilist::Write(m.gen, m.places, m.cams, m.harmless, m.roles, m.tab, m.move), l);
  if (!why) l.view = m.view, l.cells = m.cells;
  if (!why && !m.newFits.empty()) l.newFits = std::make_shared<const std::vector<uint32_t>>(m.newFits);
  return why;
}
// Does a list still hold for these recordings (made later in the same start)? Counts of its proven places that a recording's own proof does not call
// empty (unproven), and of draws at them with a count (wrong). A chain the live guard would refuse for its camera, layout, blocks or other producers is counted for
// itself (refused*): nothing is left out there.
// The live guard's rule for a chain's other producers (empty_item_guard.h OnAux): every type in a list of 52-byte objects is harmless.
// Ground details or sub-objects the list's recordings did not have are refused as well.
inline bool OthersOk(const Chain& c, const eilist::List& l) {
  if (c.num("foreign")) return false;  // a kernel nobody knows writes into it
  for (int32_t t : c.open)  // objects uploaded and not seen dispatched (empty_item_guard.h Unjudged)
    if (t == INT32_MIN || (t >= 0 && !l.Harmless(static_cast<uint32_t>(t)))) return false;
  if (const auto sub = c.meta.find("sub"); sub != c.meta.end() && sub->second.find_first_not_of('0') != std::string::npos && !(l.roles & eilist::kSubSeen)) return false;
  for (const Aux& a : c.aux) {
    if (a.stride == 32 && !(l.roles & eilist::kGroundSeen)) return false;
    if (a.stride == 32) continue;
    if (a.stride == kBirdStride && a.cb0.size() >= 16) {
      int32_t t;
      memcpy(&t, a.cb0.data() + kBirdType, 4);
      if (t < 0 || !l.Harmless(static_cast<uint32_t>(t))) return false;
      continue;
    }
    if (a.stride != 52 || a.list.size() >= kCut) return false;
    for (size_t at = 0; at + 52 <= a.list.size(); at += 52) {
      int32_t t;
      memcpy(&t, &a.list[at + 36], 4);
      if (t >= 0 && !l.Harmless(static_cast<uint32_t>(t))) return false;
    }
  }
  return true;
}
struct ListCheck {
  uint64_t chains = 0, draws = 0, unproven = 0, wrong = 0, unknown = 0, otherBucket = 0, refusedUnproven = 0, refusedWrong = 0, bad = 0, why[eilist::kWhys] = {};  // bad: counts and records do not agree, nothing of it is used
  std::map<int, int> per, perUsable;  // recordings of each chain of the frame; those of them the list may be used for
};
inline ListCheck CheckList(Session& s, const std::vector<std::unique_ptr<Chain>>& ch, const eilist::List& l) {
  Use u;
  u.list52 = false;
  ListCheck o;
  for (const auto& c : ch) {
    const Result r = Prove(s, *c, u);
    if (CountOf(*c, r).badCount) {
      ++o.bad;
      continue;
    }
    ++o.chains, ++o.per[c->chain];
    const std::vector<uint32_t> none(eilist::kMaxBlockWords, 0);  // writes since are known to the live guard only
    std::vector<uint32_t> fits;  // blocks that came later, judged as the live guard judges them
    Tables t;
    const Block* t8 = nullptr;
    size_t n8 = 0;
    if (s.TabsOf(*c, t, t8, n8)) {
      const std::unordered_map<uint32_t, uint64_t> near3(c->near3.begin(), c->near3.end());
      for (uint32_t b : c->t9) {
        bool known = b >= n8;
        for (const eilist::Cam& x : l.cams) known = known || (b >> 5 < x.blocks.size() && x.blocks[b >> 5] >> (b & 31) & 1);
        if (known) continue;
        const auto at = near3.find(b);
        const auto p = at == near3.end() ? s.pool.end() : s.pool.find(at->second);
        if (!eilist::Fits(l, t8[b], p == s.pool.end() ? nullptr : p->second.data(), p == s.pool.end() ? 0 : p->second.size())) continue;
        if (fits.size() <= b >> 5) fits.resize((b >> 5) + 1, 0);
        fits[b >> 5] |= 1u << (b & 31);
      }
    }
    eilist::Why why = eilist::Usable(l, CamOf(*c).k, c->layout, c->t9.data(), c->t9.size(), none, fits);
    if (why == eilist::kOk && !OthersOk(*c, l)) why = eilist::kProducer;
    ++o.why[why], o.perUsable[c->chain] += why == eilist::kOk;
    for (const Draw& d : c->draws) {
      const uint32_t b = l.Bucket(d.off / 4);
      if (b == ~0u) ++o.unknown;
      else if (b != d.bucket) {  // another table: the list says nothing of it
        ++o.otherBucket;
        continue;
      }
      if (!l.Proven(d.off / 4)) continue;
      ++o.draws;
      (why ? o.refusedWrong : o.wrong) += d.count != 0, (why ? o.refusedUnproven : o.unproven) += r.Possible(d.bucket);
    }
  }
  return o;
}
}  // namespace eitems
