// Terrain items across the views of one frame, the census (measure only; notes/terrain-workers-lifetime.md). One question: what
// share of the commands DCS issues for the terrain items of the later G-buffer views is the same as in an earlier view of the same
// frame, in runs a replay could use. DCS draws every item itself: nothing is recorded, replayed or skipped, no DCS memory is written.
// Developer ini only, [TerrainHold], a section DCS Control never writes; live; off under the kill switch:
//   On=1          hooks in while 1, out at 0 (default 0: nothing installed, the tick returns at once)
//   Sample=N      one frame in N is captured whole (16..4096, default 64); N/8 others are timed, N/8 looked up
//   LogSec=N      seconds per report (default 10)
//   Block=N       a number printed in the lines; a change closes the window
//
// Six vtable slots, each found by content and each holding exactly DCS's verified function, or nothing is installed: the terrain render
// call and the two materials' item call (through their one shared hook, terrain_slots.h, as its observer), FX Apply, the renderer's draw
// and indirect draw. [D3D] TerrainPrefetch and its timer must be off: frames with either are counted (prefetch=) and make the flight
// INVALID. Besides them the payload's own frame boundary (diag_kit.h)
// and its own streaming request hook (tex_bind.h), both there without this. The terrain zone check and the functions next
// to the decoder are not read, hooked or called. No virtual function of DCS's is called, no address kept from an earlier call is
// followed: what is read hangs on the arguments of the call that is running.
//
// The views are told by the identity of their depth texture (terrain_items.h ViewMap): 0 periphery L, 1 periphery R, 2 focus L, 3 focus R.
// A frame counts only as a whole: the four known textures seen for the first time in that order, nothing cut, no mission event. Every
// other frame is dropped with its reason. Judged at the frame boundary (Close), from what the hooks wrote down.
//
// Kinds of frames, in random order, a fixed number of each per N (Schedule):
//   idle   the hooks only pass on
//   time   DCS's item call is timed, the item is looked up afterwards
//   keys   the item is looked up first, as a replay would, and that is timed
//   shots  every item's commands are written down: whole runs, no sample with edges
// Two ways to look (Mode): `pair`, the right eye's view against the left eye's of the same kind; `any`, against every earlier view.
//
// What an item is (Key): material, geometry and the item's own numbers. Patches share them (8 % of a view on the Germany ramp, 2026-12-15): DCS
// tells such twins apart by what it passes with the item, its place and height range. So twins are paired by the most equal words of those (Tell),
// the best pair first, when the frame is whole (Twins). Left over are pairs as good as another (tie); they matter where the commands
// differ, or where one of them is left without a partner (clash).
// The key only says which item of the earlier view to compare with. It holds less than a replay's own check would: its price is a lower bound.
//
// The witness compares the commands one by one, every binding with its stage and register (Tok). Results (Res):
//   strict   all equal, or different constant words that equal an input of the item's call, the same input in every item of
//            both views that binds the buffer (and only values that do not turn up by chance: Telling)
//   words    also words of UNKNOWN origin with one value in all items of the view that bind that buffer: the view's own constants,
//            perhaps. Never counted as equal
//   differ   anything else
//   none     not captured whole; unsup: the pass uses something this does not read (UAV, tbuffer, compute, its own targets, a shader left
//            bound by an earlier pass)
// Runs, three readings (Read): strict, and no item of the earlier view left out; words, the same with the unknown words allowed; loose,
// words with up to kMaxSkip items left out (a replay could only do that if it can empty recorded draws: not shown).
//
// NOT observed, stated by the reader: what constants held before the item, DCS's tasks and gc requests between the views, uploads.
// Included once from main.cpp (main/features.inc) after terrain_slots.h and terrain_items.h, inside its anonymous namespace.
#pragma once

namespace thold {

constexpr int kViews = 4, kCls = 2;  // cls: 0 patch (MetaMaterial), 1 Instancer2
enum Mode : int { kPair, kAny, kModes };
enum Kind : int { kIdle, kTime, kKeys, kShots, kKinds };
enum Read : int { kStrictRuns, kWordRuns, kLooseRuns, kReads };
enum Res : int { kStrict, kWords, kDiffer, kNone, kUnsup, kResults };
enum Why : int { kWhole, kMissing, kOrder, kFull, kMission, kLeft, kWhys };  // why a frame was dropped (printed in this order)
const char* const kModeNames[kModes] = {"pair", "any"};
const char* const kFamNames[kCls] = {"patch", "inst"};
constexpr int kMinRun = 30, kMaxRuns = 12;  // gb_rec.h's own limits: the longest lists of a call
constexpr uint32_t kMaxSkip = 8;
constexpr uint32_t kFewItems = 20;  // a buffer bound by fewer items of a view says little about its words

// ---------------------------------------------------------------------------
// What the hooks write down
// ---------------------------------------------------------------------------
enum TokKind : uint32_t {
  kTNone, kTApply, kTDraw, kTShader, kTSampler, kTSrv, kTCb, kTCbUser, kTCbSize, kTBlend, kTBlendF, kTMask, kTDepth, kTStencil, kTRaster,
  kTCbBound, kTLayout, kTVb, kTVbAt, kTIb, kTIbAt, kTTopo, kTArg, kTokKinds
};
const char* const kTokNames[kTokKinds] = {"", "apply", "draw", "shader", "sampler", "srv", "cb", "userbuf", "cbsize", "blend", "blendfactor", "samplemask",
                                          "depth", "stencilref", "raster", "cbbound", "layout", "vb", "vboffset", "ib", "ibformat", "topology", "arg"};
struct Tok {  // one thing a command sets, where it sets it
  uint32_t tag;
  uint64_t v;
};
constexpr uint32_t Tag(uint32_t kind, uint32_t stage = 0, uint32_t reg = 0) { return kind << 24 | stage << 16 | reg; }
struct CbShot {
  void* fxcb;
  uint32_t size, off;  // bytes in Frame::blob
  uint16_t stage, reg;
};
// The call's inputs as DCS's loop leaves them in the pass object: transform, heights, origin.
constexpr int kInWords = 27;
struct InPart {
  uint16_t off, words;
};
constexpr InPart kInParts[] = {{0x98, 16}, {0x358, 2}, {0x378, 2}, {0x1a0, 3}, {0x330, 4}};
enum Unset : uint8_t { kNoBlend = 1, kNoDepth = 2, kNoRaster = 4 };
struct Shot {
  uint32_t tok = 0, nTok = 0, cb = 0, nCb = 0;
  uint16_t applies = 0, draws = 0, reqs = 0, pass = 0;  // pass: the requests that were no repeat for [Texture] StreamDedupe
  bool fault = false, unsup = false;
  bool open = false;      // an Apply without its draw yet
  uint8_t unset = 0;      // state blocks the last Apply does not set: read from the context at the draw
  uint8_t noStage = 0;    // stages it does not set
  uint32_t in[kInWords] = {};
  bool Whole() const { return !fault && !unsup && applies && draws && !open; }
};
constexpr int kTellWords = 16;
struct Tell {  // what tells two items with the same key apart; words that change from view to view count for none of them
  uint32_t w[kTellWords] = {};
};
struct Rec {  // one item call of a recorded frame, in DCS's order
  uint64_t key = 0, id = 0;  // twins have one key and an id each
  uint32_t call = 0;  // counted over the frame, from 1
  int32_t ref[kModes] = {-1, -1};  // the item of an earlier view, an index here
  bool doubt[kModes] = {};  // it could as well be another item: Frame::alt says which, in a captured frame
  bool lost[kModes] = {};  // new, but as much like an earlier item as the one that was paired with it
  int32_t shot = -1;
  uint32_t ticks = 0;
  uint8_t view = 0, cls = 0;
  bool ok = false, twice = false, timed = false, added[kModes] = {};
};
// id -> a number, for one frame. Begin() empties it without touching the memory.
struct Tab {
  struct E {
    uint64_t id;
    uint32_t gen;
    int32_t at;
  };
  static constexpr uint32_t kSlots = 1u << 15, kMax = 24000;  // never full: Slot ends
  std::vector<E> e;
  uint32_t gen = 0, n = 0;
  void Begin() {
    if (e.empty() || gen == ~0u) e.assign(kSlots, E{0, 0, 0}), gen = 0;
    ++gen, n = 0;
  }
  E* Slot(uint64_t id) {
    for (uint32_t h = static_cast<uint32_t>((id * 0x9E3779B97F4A7C15ull) >> 49);; h = (h + 1) & (kSlots - 1))
      if (e[h].gen != gen || e[h].id == id) return &e[h];
  }
  int32_t Find(uint64_t id) const {
    const E* s = const_cast<Tab*>(this)->Slot(id);
    return s->gen == gen ? s->at : -1;
  }
  bool Add(uint64_t id, int32_t at) {  // an id that is not there yet
    if (n >= kMax) return false;
    ++n, *Slot(id) = E{id, gen, at};
    return true;
  }
};
constexpr size_t kMaxBlob = 96u << 20;
struct Frame {
  Kind kind = kIdle;
  Why why = kWhole;
  int next = 0;  // the view expected to be seen first next: 4 when all were
  uint32_t calls = 0;
  std::vector<Rec> rec;
  std::vector<Tell> tell;  // one for each record, in the same order
  std::vector<std::pair<int32_t, int32_t>> alt[kModes];  // captured frames: a record, and each item it could as well be (-1: more than kMaxAlts)
  std::vector<Shot> shot;
  std::vector<Tok> tok;
  std::vector<CbShot> cb;
  std::vector<uint8_t> blob;
  std::unordered_map<void*, std::pair<uint32_t, uint32_t>> lastCb;  // buffer -> offset and size of the bytes written down last
  Tab any, pair[2], count;
  void Begin(Kind k) {
    kind = k, why = kWhole, next = 0, calls = 0;
    rec.clear(), tell.clear(), alt[0].clear(), alt[1].clear(), shot.clear(), tok.clear(), cb.clear(), blob.clear(), lastCb.clear();
    if (k != kIdle) any.Begin(), pair[0].Begin(), pair[1].Begin(), count.Begin();
  }
};

inline uint64_t Mix(uint64_t x) {
  x = (x ^ x >> 30) * 0xBF58476D1CE4E5B9ull;
  x = (x ^ x >> 27) * 0x94D049BB133111EBull;
  return x ^ x >> 31;
}
// The id of the n-th item with this key.
inline uint64_t Nth(uint64_t key, int n) { return n ? Mix(key ^ static_cast<uint64_t>(n) << 40) : key; }
inline uint64_t InView(uint64_t key, int view) { return Mix(key + view + 1); }
// Finds the item in the earlier views' tables and puts it in those a later view will look in. `r` is the next record. The n-th twin of a view is
// taken for the n-th here; Twins() settles them when the frame is whole.
void Look(Frame& f, Rec& r, uint64_t key) {
  const int32_t me = static_cast<int32_t>(f.rec.size());
  const uint64_t seen = InView(key, r.view);
  bool room = true;
  Tab::E* c = f.count.Slot(seen);
  r.key = key;
  if (c->gen == f.count.gen) r.twice = true, r.id = Nth(key, ++c->at);
  else r.id = key, room = f.count.Add(seen, 0);
  const int32_t at = f.any.Find(r.id);
  if (at >= 0 && f.rec[at].view < r.view) r.ref[kAny] = at;
  if (at < 0 && r.view < kViews - 1) room &= r.added[kAny] = f.any.Add(r.id, me);  // after the last view nobody looks
  Tab& p = f.pair[r.view >> 1];
  if (r.view & 1) r.ref[kPair] = p.Find(r.id);
  else if (p.Find(r.id) < 0) room &= r.added[kPair] = p.Add(r.id, me);
  if (!room) f.why = kFull;
}
// The records in `of`, one key and one reading of it, put together into items: the two with the most equal words first, never two of one view.
// So neither a better partner nor a wrong one of an earlier view stands in the way.
constexpr size_t kMaxAlts = 8;
void Group(Frame& f, const std::vector<int32_t>& of, int mode) {
  struct Fit {
    int same, a, b;
  };
  const int n = static_cast<int>(of.size());
  auto rec = [&](int a) -> Rec& { return f.rec[of[a]]; };
  std::vector<Fit> fit;
  for (int a = 0; a < n; ++a)
    for (int b = a + 1; b < n; ++b) {
      if (rec(a).view == rec(b).view) continue;
      int same = 0;
      for (int k = 0; k < kTellWords; ++k) same += f.tell[of[a]].w[k] == f.tell[of[b]].w[k];
      fit.push_back({same, a, b});
    }
  std::stable_sort(fit.begin(), fit.end(), [](const Fit& x, const Fit& y) { return x.same > y.same; });
  struct One {  // an item: its record in each view, -1 where it was not drawn
    int at[kViews] = {-1, -1, -1, -1};
  };
  std::vector<One> one(n);
  std::vector<int> in(n), how(n, -1), own(n, -1);  // the most equal words with an earlier, with a later record of its item
  for (int a = 0; a < n; ++a) in[a] = a, one[a].at[rec(a).view] = a;
  for (const Fit& x : fit) {
    const int to = in[x.a], from = in[x.b];
    bool free = to != from;
    for (int v = 0; v < kViews; ++v) free = free && (one[to].at[v] < 0 || one[from].at[v] < 0);
    if (!free) continue;
    for (int v = 0; v < kViews; ++v)
      if (const int a = one[from].at[v]; a >= 0) one[to].at[v] = a, in[a] = to;
  }
  auto first = [&](int of1) {  // views come in order, so the first record is the earliest
    for (int v = 0; v < kViews; ++v)
      if (one[of1].at[v] >= 0) return one[of1].at[v];
    return -1;
  };
  for (int a = 0; a < n; ++a) {
    Rec& r = rec(a);
    const int was = first(in[a]);
    r.ref[mode] = was == a ? -1 : of[was], r.doubt[mode] = r.lost[mode] = false;
    r.added[mode] = mode == kPair ? !(r.view & 1) : was == a && r.view < kViews - 1;
  }
  std::vector<int> best(static_cast<size_t>(n) * kViews, -1);  // of a record: the most equal words with its own item's record of a view
  for (const Fit& x : fit)
    if (in[x.a] == in[x.b]) how[x.b] = (std::max)(how[x.b], x.same), own[x.a] = (std::max)(own[x.a], x.same), best[x.a * kViews + rec(x.b).view] = x.same;
  std::vector<std::vector<int>> other(f.kind == kShots ? n : 0);
  for (const Fit& x : fit) {  // as good, and not taken by a better one: it could as well be that
    const int held = best[x.a * kViews + rec(x.b).view];
    if (in[x.a] == in[x.b] || held > x.same) continue;
    if (how[x.b] >= 0) {
      if (x.same < how[x.b]) continue;
      rec(x.b).doubt[mode] = true;
      if (other.empty()) continue;
      std::vector<int>& o = other[x.b];
      if (o.size() <= kMaxAlts && std::find(o.begin(), o.end(), in[x.a]) == o.end()) o.push_back(in[x.a]);
    } else if (held >= 0 || x.same >= own[x.b]) rec(x.b).lost[mode] = true;
  }
  for (size_t b = 0; b < other.size(); ++b)
    for (size_t k = 0; k < other[b].size(); ++k) f.alt[mode].push_back({of[b], k < kMaxAlts ? of[first(other[b][k])] : -1});
}
// The items of a whole frame that share their key with another of their view: for the pairs each two views by themselves, for the views all.
constexpr size_t kMaxTwins = 1024;  // of one key in all views
void Twins(Frame& f) {
  std::unordered_map<uint64_t, std::vector<int32_t>> by;
  for (const Rec& r : f.rec)
    if (r.twice) by[r.key];
  if (by.empty()) return;
  for (size_t i = 0; i < f.rec.size(); ++i)
    if (f.rec[i].ok)
      if (auto q = by.find(f.rec[i].key); q != by.end()) q->second.push_back(static_cast<int32_t>(i));
  for (const auto& q : by) {
    if (q.second.size() > kMaxTwins) {
      f.why = kFull;
      return;
    }
    std::vector<int32_t> two[2];
    for (int32_t i : q.second) two[f.rec[i].view >> 1].push_back(i);
    Group(f, two[0], kPair), Group(f, two[1], kPair), Group(f, q.second, kAny);
  }
}

// ---------------------------------------------------------------------------
// Counters
// ---------------------------------------------------------------------------
struct Row {  // [mode][class][view]
  // every whole recorded frame: mixed: calls with items of the other class too; items == refused + repeat + fresh; taken: the fresh ones put in for a later view
  uint64_t calls = 0, mixed = 0, items = 0, refused = 0, twice = 0, tie = 0, repeat = 0, fresh = 0, taken = 0;
  uint64_t lookN = 0, lookTicks = 0;                                                    // keys frames
  uint64_t firstN = 0, firstTicks = 0, repN = 0, repTicks = 0;  // time frames
  uint64_t runN[kReads] = {}, runTicks[kReads] = {};  // time frames: the items that were in the last captured frame's lists (g_good)
  // shots frames; pairs == the sum of res == the sum of the signatures == the repeats of these frames
  uint64_t sItems = 0, sRepeat = 0, pairs = 0, res[kResults] = {}, reqs = 0, pass = 0, hooks = 0;
  uint64_t sTie = 0;   // of the captured frames alone: a doubt seen in one of them breaks runs there
  uint64_t clash = 0;  // pairs whose item of the earlier view could as well be another one, with other commands; and new items that could as well be paired
  uint64_t lists[kReads] = {}, in[kReads] = {}, skip[kReads] = {}, runReqs[kReads] = {}, runPass[kReads] = {}, runHooks[kReads] = {};  // the last three: of the items in runs
};
constexpr size_t kMaxSigs = 24;
struct WordKey {
  int mode, view;
  uint32_t stage, reg, size, word;
  char kind;  // i: an input of the call, v: one value in the view, o: the item's own
  bool operator<(const WordKey& o) const {
    return std::tie(mode, view, stage, reg, size, word, kind) < std::tie(o.mode, o.view, o.stage, o.reg, o.size, o.word, o.kind);
  }
};
struct Window {
  uint64_t frames = 0, kind[kKinds] = {}, bad[kWhys] = {}, other = 0, missions = 0, spikes = 0, prefetch = 0, selfTicks = 0;
  Row row[kModes][kCls][kViews];
  std::map<std::string, uint64_t> sig[kModes][kCls][kViews];
  std::map<WordKey, uint64_t> word;
};

uint64_t g_rdTicks = 0;    // one timer read
uint64_t g_spike = ~0ull;  // an interval above this holds an interrupt or a switch of threads: not counted
inline uint64_t Net(uint64_t dt) { return dt - (std::min)(dt, g_rdTicks); }

// ---------------------------------------------------------------------------
// The frame judged, from its records alone
// ---------------------------------------------------------------------------
struct Run {
  uint32_t n = 0, skip = 0, reqs = 0, pass = 0, hooks = 0;
  size_t first = 0, last = 0;  // its records; those of other views between them are no part of it
};
// The runs of one later view: items that follow each other there and, with at most `gap` left out, in one call of the earlier view. At most
// kMaxRuns lists of a call: kAny both classes together, kPair each for itself (its lever replays patches alone).
template <typename F>
void Runs(const Frame& f, int mode, int view, uint32_t gap, F good, std::vector<Run> (&out)[kCls], uint32_t least = kMinRun, int lists = kMaxRuns) {
  std::vector<std::pair<int, Run>> got;
  Run now;
  int32_t last = -1;
  int cls = 0;
  uint32_t call = 0;
  auto close = [&] {
    if (now.n >= least) got.push_back({cls, now});
    now = Run{};
  };
  auto endCall = [&] {
    close();
    std::sort(got.begin(), got.end(), [](const auto& a, const auto& b) { return a.second.n > b.second.n; });
    int n[kCls] = {};
    for (const auto& q : got)
      if (n[mode == kAny ? 0 : q.first]++ < lists) out[q.first].push_back(q.second);
    got.clear();
  };
  for (size_t i = 0; i < f.rec.size(); ++i) {
    const Rec& r = f.rec[i];
    if (r.view != view) continue;
    if (r.call != call) endCall(), call = r.call;
    const int32_t at = r.ref[mode];
    const bool g = at >= 0 && good(i);
    const bool on = g && now.n && r.cls == cls && at > last && static_cast<uint32_t>(at - last - 1) <= gap && f.rec[at].call == f.rec[last].call;
    if (!on) close();
    if (!g) continue;
    if (now.n) now.skip += static_cast<uint32_t>(at - last - 1);
    if (!now.n) now.first = i;
    now.last = i, cls = r.cls, last = at, ++now.n;
    if (r.shot >= 0) now.reqs += f.shot[r.shot].reqs, now.pass += f.shot[r.shot].pass, now.hooks += static_cast<uint32_t>(f.shot[r.shot].applies) + f.shot[r.shot].draws;
  }
  endCall();
}

// The items in the lists of the last captured frame, by key and view, for each reading. The timed frames up to the next captured one time
// these and no others: a choice of lists made again there could fall on other items than the ones counted. Twins have no name that lasts from frame
// to frame: they are timed only if all of them stood in the lists, and are as many now. Numbers only, nothing is followed.
std::unordered_set<uint64_t> g_good[kModes][kReads];
inline uint64_t GoodKey(const Frame& f, const Rec& r) { return Mix(InView(r.key, r.view) + f.count.Find(InView(r.key, r.view))); }
void ForgetGood() {
  for (auto& m : g_good)
    for (auto& s : m) s.clear();
}

// A word that says where it comes from when it turns up in two places: no small integer, no round number.
inline bool Telling(uint32_t v) { return (v & 0xffff) && v > 0xffff && v < 0xffff0000u; }

// Which words of a constant buffer differ between the items of one view.
struct Varies {
  uint32_t off = 0, size = 0, lastOff = ~0u, n = 0;
  std::vector<uint8_t> w;
  std::vector<uint32_t> from;  // per word: the inputs (a bit each) it equalled in every item of the view
  uint32_t in[kInWords] = {};
};
struct VKey {
  void* fxcb;
  int view;
  bool operator==(const VKey& o) const { return fxcb == o.fxcb && view == o.view; }
};
struct VHash {
  size_t operator()(const VKey& k) const { return static_cast<size_t>(Mix(reinterpret_cast<uintptr_t>(k.fxcb) + static_cast<uint64_t>(k.view))); }
};
using VaryMap = std::unordered_map<VKey, Varies, VHash>;
void Learn(const Frame& f, VaryMap& m) {
  for (const Rec& r : f.rec) {
    if (r.shot < 0) continue;
    const Shot& s = f.shot[r.shot];
    for (uint32_t i = 0; i < s.nCb; ++i) {
      const CbShot& c = f.cb[s.cb + i];
      Varies& v = m[VKey{c.fxcb, r.view}];
      if (!v.n++) v.off = v.lastOff = c.off, v.size = c.size, v.w.assign((c.size + 3) / 4, 0), v.from.assign((c.size + 3) / 4, (1u << kInWords) - 1);
      if (v.n > 1 && c.off == v.lastOff && !memcmp(v.in, s.in, sizeof(v.in))) continue;  // the same as the one before
      memcpy(v.in, s.in, sizeof(v.in));
      for (uint32_t k = 0; k < v.from.size(); ++k) {
        if (!v.from[k]) continue;
        uint32_t x = 0, m = 0;
        if (c.size == v.size) memcpy(&x, &f.blob[c.off + k * 4], (std::min)(4u, c.size - k * 4));
        for (int z = 0; z < kInWords && c.size == v.size; ++z) m |= static_cast<uint32_t>(s.in[z] == x) << z;
        v.from[k] &= m;
      }
      v.lastOff = c.off;
      if (c.size != v.size) {
        v.w.assign((std::max)(v.w.size(), static_cast<size_t>((c.size + 3) / 4)), 1);
        continue;
      }
      for (uint32_t k = 0; k < c.size; ++k)
        if (f.blob[v.off + k] != f.blob[c.off + k]) v.w[k / 4] = 1;
    }
  }
}

std::string Where(const char* what, uint32_t stage, uint32_t reg, char slot) {
  char b[48];
  snprintf(b, sizeof(b), "%s.%s.%c%u", what, stage < static_cast<uint32_t>(fxapply::kStages) ? fxapply::kStageNames[stage] : "?", slot, reg);
  return b;
}
std::string TokName(uint32_t tag) {
  const uint32_t k = tag >> 24, stage = tag >> 16 & 0xff, reg = tag & 0xffff;
  switch (k) {
    case kTSampler: return Where("sampler", stage, reg, 's');
    case kTSrv: return Where("srv", stage, reg, 't');
    case kTCb: case kTCbUser: case kTCbSize: case kTCbBound: return Where(kTokNames[k], stage, reg, 'b');
    case kTShader: return std::string("shader.") + fxapply::kStageNames[stage];
    case kTVb: case kTVbAt: case kTArg: return kTokNames[k] + std::to_string(reg);
    default: return k < kTokKinds ? kTokNames[k] : "?";
  }
}

// The commands of `b` (now, in `view`) against those of `a` (in the earlier view `from`). `sig` names what differs.
using WordFn = std::function<void(const CbShot&, uint32_t, char)>;
Res Compare(const Frame& f, const Shot& a, const Shot& b, int from, int view, const VaryMap& vary, std::string* sig, const WordFn& word = {}) {
  sig->clear();
  if (a.unsup || b.unsup) return *sig = "unsupported", kUnsup;
  if (!a.Whole() || !b.Whole()) return *sig = "incomplete", kNone;
  if (a.nTok != b.nTok || a.nCb != b.nCb) return *sig = "commands", kDiffer;
  for (uint32_t i = 0; i < b.nTok; ++i)
    if (f.tok[a.tok + i].tag != f.tok[b.tok + i].tag) return *sig = "bindings", kDiffer;  // other stages, registers or commands
  std::set<std::string> t;
  bool differ = false, words = false;
  auto add = [&](const std::string& s) { t.insert(t.size() < 6 || t.count(s) ? s : "more"); };
  for (uint32_t i = 0; i < b.nTok; ++i)
    if (f.tok[a.tok + i].v != f.tok[b.tok + i].v) differ = true, add(TokName(f.tok[b.tok + i].tag));
  for (uint32_t i = 0; i < b.nCb; ++i) {
    const CbShot &p = f.cb[a.cb + i], &c = f.cb[b.cb + i];
    if (p.fxcb != c.fxcb || p.size != c.size) {  // stage and register are in the tags, equal by now
      differ = true, add("cb");
      continue;
    }
    if (p.off == c.off || !memcmp(&f.blob[p.off], &f.blob[c.off], c.size)) continue;
    const auto v = vary.find(VKey{c.fxcb, view}), va0 = vary.find(VKey{c.fxcb, from});
    for (uint32_t k = 0; k < c.size; k += 4) {
      uint32_t va = 0, vb = 0;
      const uint32_t n = (std::min)(4u, c.size - k);
      memcpy(&va, &f.blob[p.off + k], n), memcpy(&vb, &f.blob[c.off + k], n);
      if (va == vb) continue;
      // the same input in every item of both views that binds this buffer
      const bool in = Telling(va) && Telling(vb) && v != vary.end() && va0 != vary.end() && k / 4 < v->second.from.size() && k / 4 < va0->second.from.size() &&
                      (v->second.from[k / 4] & va0->second.from[k / 4]);
      const bool own = !in && (v == vary.end() || v->second.w[k / 4]);
      if (word) word(c, k / 4, in ? 'i' : own ? 'o' : 'v');
      if (in) add("in");
      else if (own) differ = true, add(Where("own", c.stage, c.reg, 'b') + "/" + std::to_string(c.size) + "." + std::to_string(k / 4));
      else words = true, add(Where(v->second.n < kFewItems ? "few" : "view", c.stage, c.reg, 'b') + "/" + std::to_string(c.size));
    }
  }
  for (const std::string& x : t) *sig += (sig->empty() ? "" : ",") + x;
  if (sig->empty()) *sig = "same";
  return differ ? kDiffer : words ? kWords : kStrict;
}

void CloseShots(const Frame& f, Window& w) {
  VaryMap vary;
  Learn(f, vary);
  std::vector<uint8_t> res(f.rec.size());
  ForgetGood();
  for (int mode = 0; mode < kModes; ++mode) {
    for (size_t i = 0; i < f.rec.size(); ++i) {
      const Rec& r = f.rec[i];
      Row& row = w.row[mode][r.cls][r.view];
      ++row.sItems;
      res[i] = kNone;
      row.sTie += r.doubt[mode] || r.lost[mode];
      row.clash += r.lost[mode];  // whatever its commands: the other choice would leave the gap elsewhere in a run
      if (r.ref[mode] < 0) continue;
      ++row.sRepeat;
      const Shot &b = f.shot[r.shot], &a = f.shot[f.rec[r.ref[mode]].shot];
      std::string sig;
      const Res k = Compare(f, a, b, f.rec[r.ref[mode]].view, r.view, vary, &sig, [&](const CbShot& c, uint32_t at, char kind) {
        const WordKey q{mode, r.view, c.stage, c.reg, c.size, at, kind};
        if (w.word.size() < 4096 || w.word.count(q)) ++w.word[q];
      });
      ++row.pairs, ++row.res[k], res[i] = static_cast<uint8_t>(k);
      row.reqs += b.reqs, row.pass += b.pass, row.hooks += static_cast<uint64_t>(b.applies) + b.draws;
      auto& m = w.sig[mode][r.cls][r.view];
      ++(m.size() < kMaxSigs || m.count(sig) ? m[sig] : m["many"]);
    }
    int32_t seen = -1;  // the record already counted; the alternatives of one stand together
    for (const auto& [at, alt] : f.alt[mode]) {  // each of them: the last alone could be the one that looks the same
      if (at == seen) continue;
      std::string other;
      const Rec& r = f.rec[at];
      const int32_t was = r.ref[mode];
      if (was < 0) continue;
      if (alt >= 0 && f.rec[alt].shot >= 0) Compare(f, f.shot[f.rec[alt].shot], f.shot[f.rec[was].shot], f.rec[alt].view, f.rec[was].view, vary, &other);
      if (other != "same") ++w.row[mode][r.cls][r.view].clash, seen = at;
    }
    for (int view = 1; view < kViews; ++view)
      for (int rd = 0; rd < kReads; ++rd) {
        std::vector<Run> out[kCls];
        std::unordered_map<uint64_t, int32_t> in;
        Runs(f, mode, view, rd == kLooseRuns ? kMaxSkip : 0,
             [&](size_t i) { return res[i] == kStrict || (rd != kStrictRuns && res[i] == kWords); }, out);
        for (int c = 0; c < kCls; ++c)
          for (const Run& x : out[c]) {
            Row& row = w.row[mode][c][view];
            ++row.lists[rd], row.in[rd] += x.n, row.skip[rd] += x.skip;
            row.runReqs[rd] += x.reqs, row.runPass[rd] += x.pass, row.runHooks[rd] += x.hooks;
            for (size_t i = x.first; i <= x.last; ++i)
              if (f.rec[i].view == view && ++in[GoodKey(f, f.rec[i])] == f.count.Find(InView(f.rec[i].key, view)) + 1) g_good[mode][rd].insert(GoodKey(f, f.rec[i]));
          }
      }
  }
}

// The frame that ended.
void Close(Frame& f, Window& w) {
  ++w.frames;
  if (f.kind == kIdle) {
    ++w.kind[kIdle];
    return;
  }
  if (f.why == kWhole && f.next != kViews) f.why = kMissing;
  if (f.why == kWhole) Twins(f);
  if (f.why != kWhole) {
    ++w.bad[f.why];
    return;
  }
  ++w.kind[f.kind];
  for (int mode = 0; mode < kModes; ++mode) {
    uint32_t call[kCls] = {};
    for (const Rec& r : f.rec) {
      Row& row = w.row[mode][r.cls][r.view];
      if (call[r.cls] != r.call) {
        call[r.cls] = r.call, ++row.calls;
        if (call[!r.cls] == r.call) ++row.mixed, ++w.row[mode][!r.cls][r.view].mixed;
      }
      const bool rep = r.ref[mode] >= 0;
      ++row.items, row.twice += r.twice, row.tie += r.doubt[mode] || r.lost[mode];
      if (!r.ok) ++row.refused;
      else if (rep) ++row.repeat;
      else ++row.fresh, row.taken += r.added[mode];
      if (!r.timed) continue;
      if (f.kind == kKeys) ++row.lookN, row.lookTicks += r.ticks;
      else if (rep) {
        ++row.repN, row.repTicks += r.ticks;
        for (int rd = 0; rd < kReads; ++rd)
          if (g_good[mode][rd].count(GoodKey(f, r))) ++row.runN[rd], row.runTicks[rd] += r.ticks;
      } else ++row.firstN, row.firstTicks += r.ticks;
    }
  }
  if (f.kind == kShots) CloseShots(f, w);
}

// The kinds of the next N frames, shuffled: one shots frame, N/8 timed, N/8 looked up, the rest idle. The first N only learn the views and
// capture one frame: before that nobody knows which items to time.
struct Schedule {
  std::vector<uint8_t> k;
  size_t at = 0;
  uint64_t rng = 1;
  Kind Next(int period) {
    if (at >= k.size()) {
      const bool first = k.empty();
      k.assign(static_cast<size_t>(period), kIdle), at = 0;
      const int part = (std::max)(1, period / 8);
      k[0] = kShots;
      for (int i = 0; i < part; ++i) k[1 + i] = kTime, k[1 + part + i] = kKeys;
      for (size_t i = k.size() - 1; i; --i) {
        rng = rng * 6364136223846793005ull + 1442695040888963407ull;
        std::swap(k[i], k[Mix(rng) % (i + 1)]);
      }
      if (first) k.assign(k.size(), kIdle), k[k.size() / 2] = kShots;
    }
    return static_cast<Kind>(k[at++]);
  }
};

// ---------------------------------------------------------------------------
// The hooks. g_on is read before anything that is shared. An item, Apply or draw hook does something only while its own thread is inside a
// terrain call that Render took (t_call, t_shot: one per thread), and that call holds g_inHook: once the engine thread has cleared
// g_on and seen g_inHook at 0, nothing here is touched any more.
// ---------------------------------------------------------------------------
struct Env {
  void *vtMat = nullptr, *vtInst = nullptr;
};
Env g_env;
std::atomic<bool> g_on{false};
std::atomic<bool> g_exit{false};   // DCS is closing: off for good
std::atomic<int> g_inHook{0};
std::atomic<uint64_t> g_epoch{1};  // +1 at a mission event
std::atomic<int> g_period{64};
std::atomic<int> g_report{0};      // 0 idle, 1 asked (engine thread), 2 g_out is filled (render thread)
Window g_out;
// Render thread only
Window g_win;
Frame g_f;
Schedule g_plan;
titem::ViewMap g_map;
const void* g_ftex[8] = {};  // this frame's G-buffer depth textures (identity only)
uint32_t g_fw[8] = {};
int g_nf = 0;
uint64_t g_seq = 0, g_epochSeen = 1;
struct CallNow {
  int view = 0;
  uint32_t call = 0;
  bool inItem = false;
};
thread_local CallNow* t_call = nullptr;
thread_local Shot* t_shot = nullptr;  // the item being captured

using tslots::MatFn;
using tslots::TerrFn;
using ApplyFn = uint64_t(__fastcall*)(uint8_t* pass, uint64_t flags, void* ctx, uint64_t rs);
using DrawFn = uint64_t(__fastcall*)(void* r, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g);
ApplyFn g_applyOrig = nullptr;
DrawFn g_drawOrig = nullptr, g_indOrig = nullptr;

void NoteMission() { g_epoch.fetch_add(1, std::memory_order_acq_rel); }
void NoteRequest(bool pass) {  // of a captured item; pass: it goes on to DCS, no repeat the payload answers (tex_bind.h Tap)
  if (Shot* s = t_shot) ++s->reqs, s->pass += pass;
}
inline bool OnRt() { return GetCurrentThreadId() == dpass::g_rt.load(std::memory_order_relaxed); }
struct InHook {  // raised before g_on is read again (both seq_cst)
  InHook() { g_inHook.fetch_add(1); }
  ~InHook() { g_inHook.fetch_sub(1); }
};

template <typename T>
inline T Rd(const void* p, size_t off) {
  T v;
  memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(v));
  return v;
}
// Reads what DCS's own call for the item reads (MetaMaterial vt[8] 0xb99e0, Instancer2 vt[8] 0xb4180 and the loop before them).
bool KeyRaw(int cls, const uint8_t* mat, const uint8_t* item, uint64_t* key) {
  if (Rd<void*>(mat, 0) != (cls ? g_env.vtInst : g_env.vtMat) || Rd<const uint8_t*>(item, 8) != mat) return false;
  if (Rd<void*>(item, 0x70) != Rd<void*>(item, 0x78)) return false;  // a function of DCS's decides whether it is drawn
  uint64_t h = Mix(reinterpret_cast<uintptr_t>(mat) + static_cast<uint64_t>(cls));
  auto u = [&](uint64_t x) { h = Mix(h ^ x); };
  u(Rd<uint64_t>(item, 0xa8));  // the geometry
  if (cls) u(Rd<uint64_t>(item, 0xb0)), u(Rd<uint32_t>(item, 0xb8));
  else u(static_cast<uint64_t>(Rd<uint32_t>(item, 0x24)) << 32 | Rd<uint32_t>(item, 0x58)), u(Rd<uint32_t>(item, 0xd8));
  return *key = h, true;
}
bool KeyOf(int cls, const void* mat, const void* item, uint64_t* key) {
  __try {
    return KeyRaw(cls, static_cast<const uint8_t*>(mat), static_cast<const uint8_t*>(item), key);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
// The words that tell twins apart: the item, what its call reads of it beside the key, and what DCS passes for this entry (height range, the entry's
// own numbers, the place in the matrix). Compared as numbers; no pointer is followed.
void TellOf(const void* item, const void* rc, Tell* t) {
  __try {
    const auto* i = static_cast<const uint8_t*>(item);
    const auto* c = static_cast<const uint8_t*>(rc);
    uint32_t* w = t->w;
    w[0] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(item) >> 3);
    w[1] = Rd<uint32_t>(i, 0x48), w[2] = Rd<uint32_t>(i, 0x50), w[3] = Rd<uint32_t>(i, 0xb0), w[4] = Rd<uint32_t>(i, 0xb4), w[5] = Rd<uint32_t>(i, 0xb8);
    w[6] = Rd<uint32_t>(c, 0x358), w[7] = Rd<uint32_t>(c, 0x35c), w[8] = Rd<uint32_t>(c, 0x378), w[9] = Rd<uint32_t>(c, 0x37c);
    const int place[6] = {3, 7, 11, 12, 13, 14};
    for (int k = 0; k < 6; ++k) w[10 + k] = Rd<uint32_t>(c, 0x98 + 4 * place[k]);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}
bool TakeInputs(const void* rc, uint32_t* out) {
  __try {
    for (const InPart& p : kInParts) memcpy(out, static_cast<const uint8_t*>(rc) + p.off, p.words * 4u), out += p.words;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void PutV(uint32_t tag, uint64_t v) { g_f.tok.push_back(Tok{tag, v}); }
void PutP(uint32_t tag, const void* p) { PutV(tag, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p))); }
// The bytes of a constant buffer as this Apply left them; the same bytes as before are kept once.
void PutBytes(Shot& s, uint8_t* fxcb, uint32_t size, uint32_t stage, uint32_t reg) {
  const uint8_t* p = Rd<const uint8_t*>(fxcb, 0x20);
  if (!p || !size || size > (64u << 10) || g_f.blob.size() + size > kMaxBlob) {
    s.fault = true;
    return;
  }
  auto it = g_f.lastCb.find(fxcb);
  uint32_t off;
  if (it != g_f.lastCb.end() && it->second.second == size && !memcmp(&g_f.blob[it->second.first], p, size)) {
    off = it->second.first;
  } else {
    off = static_cast<uint32_t>(g_f.blob.size());
    g_f.blob.insert(g_f.blob.end(), p, p + size);
    g_f.lastCb[fxcb] = {off, size};
  }
  g_f.cb.push_back(CbShot{fxcb, size, off, static_cast<uint16_t>(stage), static_cast<uint16_t>(reg)});
}
struct DepSet {
  uint32_t count, arr, kind, max;
};
constexpr DepSet kDepSets[] = {{0x20, 0x28, kTCb, 14}, {0x30, 0x38, kTSampler, 16}, {0x50, 0x58, kTSrv, 128}};
// The pass DCS has just applied, its argument, and what hangs on it (layout: fx_apply_count.h's header). Every dependency with its own
// start register; anything this does not know is refused, nothing is cut.
void ApplyRaw(Shot& s, const uint8_t* pass, uint32_t rs) {
  s.unsup = true;  // until the end is reached
  s.unset = s.noStage = 0;
  if (Rd<void*>(pass, 0x78) || Rd<void*>(pass, 0xd8)) return;  // sets its own targets; compute
  PutV(Tag(kTApply), 0);
  if (Rd<void*>(pass, 0x58)) {
    PutP(Tag(kTBlend), Rd<void*>(pass, 0x20)), PutV(Tag(kTMask), Rd<uint32_t>(pass, 0x38));
    PutV(Tag(kTBlendF, 0, 0), Rd<uint64_t>(pass, 0x28)), PutV(Tag(kTBlendF, 0, 1), Rd<uint64_t>(pass, 0x30));
  } else {
    s.unset |= kNoBlend;
  }
  if (Rd<void*>(pass, 0x60)) PutP(Tag(kTDepth), Rd<void*>(pass, 0x40)), PutV(Tag(kTStencil), Rd<uint32_t>(pass, 0x48));
  else s.unset |= kNoDepth;
  if (auto* r = Rd<const uint8_t*>(pass, 0x68)) PutP(Tag(kTRaster), Rd<void*>(r, static_cast<size_t>(rs) * 8 + 0x18));
  else s.unset |= kNoRaster;
  for (uint32_t st = 0; st < static_cast<uint32_t>(fxapply::kStages); ++st) {
    auto* blk = Rd<const uint8_t*>(pass, fxapply::kStageOff[st]);
    if (!blk) {
      s.noStage |= static_cast<uint8_t>(1u << st);
      continue;
    }
    if (Rd<uint32_t>(blk, 0x60) || Rd<uint32_t>(blk, 0x70)) return;  // UAVs, tbuffers
    PutP(Tag(kTShader, st), Rd<void*>(blk, 0x18));
    for (const DepSet& q : kDepSets) {
      const uint32_t n = Rd<uint32_t>(blk, q.count);
      auto* deps = Rd<const uint8_t*>(blk, q.arr);
      if (n > 128) return;
      for (uint32_t d = 0; d < n; ++d) {
        const uint8_t* dep = deps + static_cast<size_t>(d) * 0x20;
        const uint32_t start = Rd<uint32_t>(dep, 0), cnt = Rd<uint32_t>(dep, 4);
        if (start >= q.max || cnt > q.max - start) return;
        auto* from = Rd<const uint8_t*>(dep, q.kind == kTCb ? 8 : 0x10);
        auto* bound = Rd<const uint8_t*>(dep, 0x10);  // what DCS hands to D3D
        for (uint32_t i = 0; i < cnt; ++i) {
          auto* p = Rd<uint8_t*>(from, static_cast<size_t>(i) * 8);
          const uint32_t reg = start + i;
          if (q.kind == kTCb) PutP(Tag(kTCbBound, st, reg), bound ? Rd<void*>(bound, static_cast<size_t>(i) * 8) : nullptr);
          if (q.kind != kTCb || !p) {
            PutP(Tag(q.kind, st, reg), p);
          } else if (p[0x5c] & 0x80) {  // DCS's own buffer: which one is the command, its content is read when it runs
            PutP(Tag(kTCbUser, st, reg), Rd<void*>(p, 0x10));
          } else {
            const uint32_t size = Rd<uint32_t>(p, 0x28);
            PutP(Tag(kTCb, st, reg), p), PutV(Tag(kTCbSize, st, reg), size);
            PutBytes(s, p, size, st, reg);
          }
        }
      }
    }
  }
  s.unsup = false;
}
void OnApply(Shot& s, const uint8_t* pass, uint32_t rs) {
  if (s.open) s.fault = true;  // the Apply before had no draw
  if (s.unsup) return;         // refused once, refused for the item
  ++s.applies, s.open = true;
  __try {
    ApplyRaw(s, pass, rs);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    s.fault = true, s.unsup = false;
  }
}

template <typename T>
void PutCom(uint32_t tag, T* p) {  // a reference D3D gave us: the address is written down, the reference goes back
  PutP(tag, p);
  if (p) p->Release();
}
// What the pass left as it was, as the context has it at the draw. False: a shader of an earlier pass is still bound.
bool PutUnset(const Shot& s, ID3D11DeviceContext* ctx) {
  if (s.unset & kNoBlend) {
    ID3D11BlendState* b = nullptr;
    float f[4] = {};
    UINT mask = 0;
    ctx->OMGetBlendState(&b, f, &mask);
    PutCom(Tag(kTBlend), b), PutV(Tag(kTMask), mask), PutV(Tag(kTBlendF, 0, 0), Rd<uint64_t>(f, 0)), PutV(Tag(kTBlendF, 0, 1), Rd<uint64_t>(f, 8));
  }
  if (s.unset & kNoDepth) {
    ID3D11DepthStencilState* d = nullptr;
    UINT ref = 0;
    ctx->OMGetDepthStencilState(&d, &ref);
    PutCom(Tag(kTDepth), d), PutV(Tag(kTStencil), ref);
  }
  if (s.unset & kNoRaster) {
    ID3D11RasterizerState* r = nullptr;
    ctx->RSGetState(&r);
    PutCom(Tag(kTRaster), r);
  }
  ID3D11VertexShader* vs = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11HullShader* hs = nullptr;
  ID3D11DomainShader* ds = nullptr;
  ID3D11PixelShader* ps = nullptr;  // kStageNames order: VS GS HS DS PS
  if (s.noStage & 1) ctx->VSGetShader(&vs, nullptr, nullptr);
  if (s.noStage & 2) ctx->GSGetShader(&gs, nullptr, nullptr);
  if (s.noStage & 4) ctx->HSGetShader(&hs, nullptr, nullptr);
  if (s.noStage & 8) ctx->DSGetShader(&ds, nullptr, nullptr);
  if (s.noStage & 16) ctx->PSGetShader(&ps, nullptr, nullptr);
  bool none = true;
  for (IUnknown* u : {static_cast<IUnknown*>(vs), static_cast<IUnknown*>(gs), static_cast<IUnknown*>(hs), static_cast<IUnknown*>(ds), static_cast<IUnknown*>(ps)})
    if (u) u->Release(), none = false;
  return none;
}

// DX11Renderer::draw(int pass, IShader*, int primitive, int, int, int, const char*) and its indirect form (..., args object, int offset): the
// upper halves of the integers are whatever the registers held.
void OnDraw(Shot& s, const void* renderer, bool ind, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
  if (s.unsup) return;
  ++s.draws, s.open = false;
  if (!s.applies) s.fault = true;  // a draw without its Apply in the item
  ID3D11DeviceContext* ctx = nullptr;
  uint8_t* sh = nullptr;
  uint64_t streams = 0;
  auto* r = static_cast<const uint8_t*>(renderer);
  if (!allocslab::ReadBytes(r + 0x30, &ctx, sizeof(ctx)) || !ctx || !allocslab::ReadBytes(r + 0xe0, &sh, sizeof(sh)) || !sh ||
      !allocslab::ReadBytes(sh + 0x1b0, &streams, sizeof(streams)) || streams > 8) {
    s.fault = true;
    return;
  }
  PutV(Tag(kTDraw), ind);
  if (!PutUnset(s, ctx)) {
    s.unsup = true;
    return;
  }
  ID3D11InputLayout* il = nullptr;
  ctx->IAGetInputLayout(&il);
  PutCom(Tag(kTLayout), il);
  ID3D11Buffer* vb[8] = {};
  UINT st[8] = {}, off[8] = {};
  ctx->IAGetVertexBuffers(0, 8, vb, st, off);
  for (uint32_t i = 0; i < 8; ++i) {  // later slots hold an earlier draw's buffers
    if (i < streams) PutP(Tag(kTVb, 0, i), vb[i]), PutV(Tag(kTVbAt, 0, i), static_cast<uint64_t>(st[i]) << 32 | off[i]);
    if (vb[i]) vb[i]->Release();
  }
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  UINT ibOff = 0;
  ctx->IAGetIndexBuffer(&ib, &fmt, &ibOff);
  PutCom(Tag(kTIb), ib), PutV(Tag(kTIbAt), static_cast<uint64_t>(fmt) << 32 | ibOff);
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  ctx->IAGetPrimitiveTopology(&topo);
  PutV(Tag(kTTopo), static_cast<uint64_t>(topo));
  void* args = nullptr;
  if (ind && (!d || !allocslab::ReadBytes(reinterpret_cast<uint8_t*>(d) + 0x20, &args, sizeof(args)) || !args)) s.fault = true;
  PutV(Tag(kTArg, 0, 0), static_cast<uint32_t>(a)), PutV(Tag(kTArg, 0, 1), b), PutV(Tag(kTArg, 0, 2), static_cast<uint32_t>(c));
  if (ind) PutP(Tag(kTArg, 0, 3), args);
  else PutV(Tag(kTArg, 0, 3), static_cast<uint32_t>(d));
  PutV(Tag(kTArg, 0, 4), static_cast<uint32_t>(e));
  if (!ind) PutV(Tag(kTArg, 0, 5), static_cast<uint32_t>(f));
}

void Item(MatFn orig, int cls, void* mat, void* item, void* rc, void* opt) {
  CallNow* c = t_call;
  if (!c || c->inItem) return orig(mat, item, rc, opt);
  if (!g_on.load(std::memory_order_relaxed)) {  // switched off inside the call: nothing of DCS's is read any more
    g_f.why = kLeft;
    return orig(mat, item, rc, opt);
  }
  c->inItem = true;
  Rec r;
  r.view = static_cast<uint8_t>(c->view), r.cls = static_cast<uint8_t>(cls), r.call = c->call;
  const Kind kind = g_f.kind;
  uint64_t dt = 0, key = 0;
  if (kind == kTime) {  // DCS first: its call takes its own cache misses
    const uint64_t t = __rdtsc();
    orig(mat, item, rc, opt);
    dt = __rdtsc() - t;
    if (!g_on.load(std::memory_order_relaxed)) {  // switched off meanwhile: the item is not read
      g_f.why = kLeft, c->inItem = false;
      return;
    }
  }
  g_f.tell.emplace_back();
  TellOf(item, rc, &g_f.tell.back());  // not in the time of the lookup: a replay needs something like it, the price stays a lower bound
  const uint64_t t0 = __rdtsc();
  r.ok = KeyOf(cls, mat, item, &key);
  if (r.ok) Look(g_f, r, key);
  if (kind == kKeys) dt = __rdtsc() - t0;
  if (kind != kShots) {
    r.timed = dt <= g_spike, r.ticks = static_cast<uint32_t>((std::min)(Net(dt), uint64_t{0xffffffff}));
    g_win.spikes += !r.timed;
    g_f.rec.push_back(r);
    g_win.selfTicks += __rdtsc() - t0;
    if (kind == kKeys) orig(mat, item, rc, opt);
    c->inItem = false;
    return;
  }
  Shot s;
  s.tok = static_cast<uint32_t>(g_f.tok.size()), s.cb = static_cast<uint32_t>(g_f.cb.size());
  s.fault = !TakeInputs(rc, s.in);
  t_shot = &s;
  orig(mat, item, rc, opt);
  t_shot = nullptr;
  s.nTok = static_cast<uint32_t>(g_f.tok.size()) - s.tok, s.nCb = static_cast<uint32_t>(g_f.cb.size()) - s.cb;
  r.shot = static_cast<int32_t>(g_f.shot.size());
  g_f.shot.push_back(s), g_f.rec.push_back(r);
  g_win.selfTicks += __rdtsc() - t0;  // with DCS's own call: an upper bound
  c->inItem = false;
}
uint64_t __fastcall ApplyHook(uint8_t* pass, uint64_t flags, void* ctx, uint64_t rs) {
  Shot* s = t_shot;
  if (!s) return g_applyOrig(pass, flags, ctx, rs);
  const uint64_t r = g_applyOrig(pass, flags, ctx, rs);
  if (g_on.load(std::memory_order_relaxed)) OnApply(*s, pass, static_cast<uint32_t>(rs));
  else s->fault = true;
  return r;
}
// The immediate context, taken from DCS's renderer inside DCS's own draw call, with a reference of our own until every hook has left.
std::atomic<ID3D11DeviceContext*> g_ctx{nullptr};
__declspec(noinline) void LearnCtx(void* renderer) {
  if (!g_on.load(std::memory_order_relaxed) || !OnRt()) return;
  InHook in;
  ID3D11DeviceContext* c = nullptr;
  if (!g_on.load() || g_ctx.load() || !allocslab::ReadBytes(static_cast<uint8_t*>(renderer) + 0x30, &c, sizeof(c)) || !c) return;
  if (c->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return;
  c->AddRef();
  g_ctx = c;
}
uint64_t __fastcall DrawHook(void* r, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g) {
  Shot* s = t_shot;
  if (!g_ctx.load(std::memory_order_relaxed)) LearnCtx(r);
  if (!s) return g_drawOrig(r, a, b, c, d, e, f, g);
  const uint64_t ret = g_drawOrig(r, a, b, c, d, e, f, g);
  if (g_on.load(std::memory_order_relaxed)) OnDraw(*s, r, false, a, b, c, d, e, f);
  else s->fault = true;
  return ret;
}
uint64_t __fastcall IndHook(void* r, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g) {
  Shot* s = t_shot;
  if (!s) return g_indOrig(r, a, b, c, d, e, f, g);
  const uint64_t ret = g_indOrig(r, a, b, c, d, e, f, g);
  if (g_on.load(std::memory_order_relaxed)) OnDraw(*s, r, true, a, b, c, d, e, f);
  else s->fault = true;
  return ret;
}

// The bound depth texture and its width: an identity only, DCS holds its targets.
const void* DepthOf(ID3D11DeviceContext* c, uint32_t* width) {
  if (!c) return nullptr;  // before the first draw: the frame does not count
  ID3D11DepthStencilView* d = nullptr;
  c->OMGetRenderTargets(0, nullptr, &d);
  if (!d) return nullptr;
  ID3D11Resource* r = nullptr;
  d->GetResource(&r);
  d->Release();
  if (!r) return nullptr;
  D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
  r->GetType(&dim);
  D3D11_TEXTURE2D_DESC td{};
  if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) static_cast<ID3D11Texture2D*>(r)->GetDesc(&td);
  *width = td.Width;
  r->Release();
  return r;
}
const void* DepthNow(uint32_t* width) { return DepthOf(g_ctx.load(), width); }
const void* (*g_depthNow)(uint32_t*) = &DepthNow;  // the tests put their own in

// The view of this G-buffer call; notes the texture for the map and the order in which the views come. kViews: not one of the four.
int SeeView() {
  uint32_t w = 0;
  const void* t = g_depthNow(&w);
  if (!t) return kViews;
  const int v = g_map.Lookup(t);
  int i = 0;
  while (i < g_nf && g_ftex[i] != t) ++i;
  if (i < g_nf) {
    if (v < kViews && v != g_f.next - 1 && g_f.why == kWhole) g_f.why = kOrder;  // back to a view before the last: records are in the order of the views
    return (std::min)(v, kViews);
  }
  if (g_nf < 8) g_ftex[g_nf] = t, g_fw[g_nf] = w, ++g_nf;
  if (v < kViews) {
    if (v == g_f.next) ++g_f.next;
    else if (g_f.why == kWhole) g_f.why = kOrder;
  }
  return (std::min)(v, kViews);
}

void Render(TerrFn next, void* self, int shading, void* ctx, uint32_t flags) {
  if (!g_on.load(std::memory_order_relaxed) || t_call || !OnRt()) return next(self, shading, ctx, flags);
  InHook in;
  if (!g_on.load() || !g_seq || titem::GroupOf(dpass::g_cur) != 0) return next(self, shading, ctx, flags);
  const uint64_t t0 = __rdtsc();
  const int view = SeeView();
  g_win.other += view >= kViews;
  const bool rec = view < kViews && g_f.kind != kIdle && g_f.why == kWhole;
  g_win.selfTicks += __rdtsc() - t0;
  if (!rec) return next(self, shading, ctx, flags);
  CallNow c;
  c.view = view, c.call = ++g_f.calls;
  const bool tap = g_f.kind == kShots;
  if (tap) g_hookFlags.tap.store(true, std::memory_order_relaxed);
  t_call = &c;
  next(self, shading, ctx, flags);
  t_call = nullptr;
  if (tap) g_hookFlags.tap.store(false, std::memory_order_relaxed);
}
const tslots::Observer kObserver = {"terrain hold", &Render, &Item};

// dpass, the first pass of a frame.
void OnFrame(uint64_t) {
  if (!g_on.load(std::memory_order_relaxed)) return;
  InHook in;
  if (!g_on.load()) return;
  const uint64_t t = __rdtsc();
  const uint64_t ep = g_epoch.load(std::memory_order_acquire);
  if (ep != g_epochSeen) g_win.missions += ep - g_epochSeen, g_epochSeen = ep, g_f.why = kMission, g_map = titem::ViewMap{}, ForgetGood();
  else g_map.Learn(g_ftex, g_fw, g_nf);
  if (g_seq) Close(g_f, g_win);
  g_win.prefetch += tslots::g_want.load(std::memory_order_relaxed) != 0;
  g_nf = 0, ++g_seq;
  g_f.Begin(g_plan.Next(g_period.load(std::memory_order_relaxed)));
  g_win.selfTicks += __rdtsc() - t;
  if (g_report.load(std::memory_order_acquire) == 1) {
    g_out = std::move(g_win);
    g_win = Window{};
    g_report.store(2, std::memory_order_release);
  }
}

// ---------------------------------------------------------------------------
// Lines (tools/live/readers/readout_thold.py reads them): every row of every window, also the empty ones, so that a missing one shows
// ---------------------------------------------------------------------------
std::vector<std::string> Lines(const Window& w, double sec, int block, bool last, double tscUs, double wrapUs) {
  auto ull = [](uint64_t x) { return static_cast<unsigned long long>(x); };
  auto us = [&](uint64_t ticks, uint64_t n) { return n ? static_cast<double>(ticks) / tscUs / static_cast<double>(n) : 0.0; };
  std::vector<std::string> out;
  char b[900];
  std::string bad;
  uint64_t dropped = 0;
  for (int i = 1; i < kWhys; ++i) bad += (i > 1 ? "/" : "") + std::to_string(w.bad[i]), dropped += w.bad[i];
  snprintf(b, sizeof(b),
           "terrain hold: block=%d sec=%.1f last=%d frames=%llu idle=%llu time=%llu keys=%llu shots=%llu dropped=%llu why=%s other=%llu missions=%llu "
           "spikes=%llu prefetch=%llu wrap_us=%.5f self_us=%.1f",
           block, sec, last ? 1 : 0, ull(w.frames), ull(w.kind[kIdle]), ull(w.kind[kTime]), ull(w.kind[kKeys]), ull(w.kind[kShots]), ull(dropped),
           bad.c_str(), ull(w.other), ull(w.missions), ull(w.spikes), ull(w.prefetch), wrapUs, us(w.selfTicks, w.frames));
  out.push_back(b);
  for (int m = 0; m < kModes; ++m)
    for (int c = 0; c < kCls; ++c)
      for (int v = 0; v < kViews; ++v) {
        const Row& r = w.row[m][c][v];
        snprintf(b, sizeof(b),
                 "terrain hold view: block=%d mode=%s fam=%s view=%d calls=%llu mixed=%llu items=%llu refused=%llu twice=%llu tie=%llu repeat=%llu fresh=%llu taken=%llu "
                 "look_n=%llu look_us=%.4f first_n=%llu first_us=%.4f rep_n=%llu rep_us=%.4f run_n=%llu/%llu/%llu run_us=%.4f/%.4f/%.4f",
                 block, kModeNames[m], kFamNames[c], v, ull(r.calls), ull(r.mixed), ull(r.items), ull(r.refused), ull(r.twice), ull(r.tie), ull(r.repeat), ull(r.fresh),
                 ull(r.taken), ull(r.lookN), us(r.lookTicks, r.lookN), ull(r.firstN), us(r.firstTicks, r.firstN), ull(r.repN),
                 us(r.repTicks, r.repN), ull(r.runN[0]), ull(r.runN[1]), ull(r.runN[2]), us(r.runTicks[0], r.runN[0]),
                 us(r.runTicks[1], r.runN[1]), us(r.runTicks[2], r.runN[2]));
        out.push_back(b);
        snprintf(b, sizeof(b),
                 "terrain hold shot: block=%d mode=%s fam=%s view=%d items=%llu repeat=%llu pairs=%llu strict=%llu words=%llu differ=%llu none=%llu "
                 "unsup=%llu tie=%llu clash=%llu reqs=%llu pass=%llu hooks=%llu lists=%llu/%llu/%llu in=%llu/%llu/%llu skip=%llu/%llu/%llu run_reqs=%llu/%llu/%llu "
                 "run_pass=%llu/%llu/%llu run_hooks=%llu/%llu/%llu",
                 block, kModeNames[m], kFamNames[c], v, ull(r.sItems), ull(r.sRepeat), ull(r.pairs), ull(r.res[kStrict]), ull(r.res[kWords]),
                 ull(r.res[kDiffer]), ull(r.res[kNone]), ull(r.res[kUnsup]), ull(r.sTie), ull(r.clash), ull(r.reqs), ull(r.pass), ull(r.hooks), ull(r.lists[0]), ull(r.lists[1]),
                 ull(r.lists[2]), ull(r.in[0]), ull(r.in[1]), ull(r.in[2]), ull(r.skip[0]), ull(r.skip[1]), ull(r.skip[2]), ull(r.runReqs[0]), ull(r.runReqs[1]), ull(r.runReqs[2]),
                 ull(r.runPass[0]), ull(r.runPass[1]), ull(r.runPass[2]),
                 ull(r.runHooks[0]), ull(r.runHooks[1]), ull(r.runHooks[2]));
        out.push_back(b);
        for (const auto& q : w.sig[m][c][v]) {
          snprintf(b, sizeof(b), "terrain hold sig: block=%d mode=%s fam=%s view=%d n=%llu sig=", block, kModeNames[m], kFamNames[c], v, ull(q.second));
          out.push_back(b + q.first);
        }
      }
  // the words that differ, the most frequent first
  std::vector<std::pair<uint64_t, WordKey>> ws;
  for (const auto& q : w.word) ws.push_back({q.second, q.first});
  std::sort(ws.begin(), ws.end(), [](const auto& x, const auto& y) { return x.first != y.first ? x.first > y.first : x.second < y.second; });
  for (size_t i = 0; i < ws.size() && i < 48; ++i) {
    const WordKey& k = ws[i].second;
    snprintf(b, sizeof(b), "terrain hold word: block=%d mode=%s view=%d cb=%s.b%u/%u word=%u kind=%c n=%llu of=%zu", block, kModeNames[k.mode], k.view,
             fxapply::kStageNames[k.stage], k.reg, k.size, k.word, k.kind, ull(ws[i].first), ws.size());
    out.push_back(b);
  }
  snprintf(b, sizeof(b), "terrain hold end: block=%d lines=%zu", block, out.size() + 1);
  out.push_back(b);
  return out;
}

// ---------------------------------------------------------------------------
// Install, Tick (engine thread)
// ---------------------------------------------------------------------------
constexpr int kDrawSlot = 35;
struct Slots {
  slotres::Slot item[3], apply, draw, ind;  // item: terr, mat, inst (terrain_slots.h)
};
// Everything through the resolver's engine `e` on the images given (production: the payload's, under its lock). "" or why not.
std::string ResolveIn(resolve::Engine& e, const uint8_t* etg, const uint8_t* dx, Slots* s, Env* env) {
  namespace rg = resolve::gen;
  std::string line;
  const uint8_t* bases[rg::kModuleCount] = {};
  bases[rg::kedterrainGraphics41] = etg, bases[rg::kdx11backend] = dx;
  if (const char* why = tslots::ResolveIn(e, etg, s->item, &line)) return why;
  if (!tslots::Clean(s->item)) return "a terrain item slot does not hold DCS's verified function";
  for (uint16_t l : {rg::kLeverTerrainItemsIndirect, rg::kLeverFxApplyCount,
                     rg::kLeverShadowBatchRenderer})
    if (const char* why = slotres::Lever(e, l, bases, &line)) return why;
  s->apply = slotres::At(e, dx, rg::DX_fxApply);
  s->ind = slotres::At(e, dx, rg::DX_rendererIndirect);
  // DX11Renderer vt[35]: the exported draw, its slot in the verified vtable
  s->draw.grant = e.GrantFor(rg::DX_rendererVtbl, kDrawSlot * 8, 8);
  s->draw.slot = reinterpret_cast<void**>(const_cast<uint8_t*>(dx) + e.Dep(rg::DX_rendererVtbl).rva + kDrawSlot * 8);
  s->draw.fn = const_cast<uint8_t*>(dx) + e.Dep(rg::DX_draw).rva;
  for (const slotres::Slot* x : {&s->apply, &s->draw, &s->ind}) {
    if (!x->ok()) return "a vtable slot has no write grant";
    if (*x->slot != SlotOriginal(x->slot)) return "a vtable slot is hooked by another part";
    if (*x->slot != x->fn) return "a vtable slot does not hold DCS's verified function";
  }
  env->vtMat = const_cast<uint8_t*>(etg) + e.Dep(rg::ETG_metaMaterialVtbl).rva;
  env->vtInst = const_cast<uint8_t*>(etg) + e.Dep(rg::ETG_instancerVtbl).rva;
  return "";
}

slotres::Slot g_hooked[3];
void* g_hookIn[3] = {};
int g_nHooked = 0;
// The payload patches these slots from this worker thread, and from a benchmark's or suite's: while one of those runs the census is out
// (main/diag.inc).
bool HookOneSlot(const slotres::Slot& s, void* hook) {
  void* was = nullptr;
  if (g_exit.load() || qvexit::g_exiting.load() || !slotres::Hook(s, hook, &was)) return false;
  g_hooked[g_nHooked] = s, g_hookIn[g_nHooked] = hook;
  g_hooked[g_nHooked++].fn = was;  // what goes back is what the write took out
  return was == s.fn;              // and that must be what was verified; else everything goes back
}
void Unhook(int keep = 0) {  // keep: the first ones stay
  while (g_nHooked > keep) {
    const slotres::Slot& s = g_hooked[--g_nHooked];
    if (tslots::Holds(s.slot, g_hookIn[g_nHooked])) UnhookSlot(s.slot, s.fn);  // else another part took it since: it is theirs to give back
  }
}
bool HeldOwn() {
  bool all = true;
  for (int i = 0; i < g_nHooked; ++i) all = all && tslots::Holds(g_hooked[i].slot, g_hookIn[i]);
  return all;
}
bool GoneOwn() {
  for (int i = 0; i < g_nHooked; ++i)
    if (tslots::Unloaded(g_hooked[i])) return true;
  return false;
}
bool Held() { return tslots::Held() && HeldOwn(); }  // all six slots still have our hooks
// Hooks out, then every hook of ours seen to have left, at most `waitMs` each for the shared one and ours. False: one is still in;
// nothing may be reset yet.
bool Leave(int waitMs) {
  g_on = false;
  Unhook();
  if (!tslots::RemoveObserver(&kObserver, waitMs)) return false;
  for (int i = 0;; ++i) {
    if (!g_inHook.load()) return true;
    if (i >= waitMs) return false;
    Sleep(1);
  }
}
void ResetAll() {  // only when no hook is in
  g_win = Window{}, g_out = Window{}, g_report = 0;
  g_f = Frame{}, g_plan = Schedule{}, g_map = titem::ViewMap{};
  g_plan.rng = __rdtsc() | 1;
  g_seq = 0, g_nf = 0, g_epochSeen = g_epoch.load();
  g_hookFlags.tap = false;
  ForgetGood();
  if (ID3D11DeviceContext* c = g_ctx.exchange(nullptr)) c->Release();
}

// What an Apply or draw hook adds to a timed item: the same test and jump in front of an empty call, less the empty call.
__declspec(noinline) uint64_t __fastcall EmptyCall(uint8_t*, uint64_t, void*, uint64_t) { return 0; }
ApplyFn volatile g_emptyCall = &EmptyCall;
__declspec(noinline) uint64_t __fastcall WrappedCall(uint8_t* p, uint64_t a, void* c, uint64_t r) {
  if (!t_shot) return g_emptyCall(p, a, c, r);
  return 1;
}
ApplyFn volatile g_wrappedCall = &WrappedCall;
double WrapTicks() {
  uint64_t best[2] = {~0ull, ~0ull};
  for (int k = 0; k < 50; ++k)
    for (int w = 0; w < 2; ++w) {
      const uint64_t t = __rdtsc();
      for (int i = 0; i < 200; ++i) (w ? g_wrappedCall : g_emptyCall)(nullptr, 0, nullptr, 0);
      best[w] = (std::min)(best[w], static_cast<uint64_t>(__rdtsc() - t));
    }
  return best[1] > best[0] ? static_cast<double>(best[1] - best[0]) / 200 : 0.0;
}

struct Keys {
  bool on = false;
  int sample = 64, logSec = 10, block = 0;
};
struct TickState {
  bool in = false, leaving = false, asked = false, askedLast = false;
  int block = 0, askedBlock = 0;
  ULONGLONG last = 0, retry = 0;
  double askedSec = 0, tscUs = 0, wrapUs = 0;
  std::string why;
};
TickState g_t;
bool (*g_hookOne)(const slotres::Slot&, void*) = &HookOneSlot;  // the tests put their own in
std::string Install(double tscHz) {
  auto* etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  auto* dx = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"dx11backend.dll"));
  if (!etg || !dx) return "edterrainGraphics41 or dx11backend not loaded";
  const tslots::Pin pin(etg, dx);
  if (!pin.m[0] || !pin.m[1]) return "a module is being unloaded";
  if (tscHz <= 0) return "no TSC rate";
  if (!dpass::g_rt.load()) return "no pass seen yet";
  if (g_inHook.load()) return "a hook of the last run is still in";
  if (g_exit.load()) return "DCS is closing";
  Slots s;
  Env env;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    const std::string why = ResolveIn(resolve::payload::Get(), etg, dx, &s, &env);
    if (!why.empty()) return why;
  }
  ResetAll();
  g_env = env;
  g_rdTicks = ~0ull;
  for (int i = 0; i < 2000; ++i) {
    const uint64_t a = __rdtsc();
    g_rdTicks = (std::min)(g_rdTicks, static_cast<uint64_t>(__rdtsc() - a));
  }
  g_spike = static_cast<uint64_t>(tscHz / 1e6 * 50);  // 50 us
  g_applyOrig = reinterpret_cast<ApplyFn>(s.apply.fn);
  g_drawOrig = reinterpret_cast<DrawFn>(s.draw.fn), g_indOrig = reinterpret_cast<DrawFn>(s.ind.fn);
  const std::string shared = tslots::SetObserver(&kObserver);  // passes on until g_on
  if (!shared.empty()) return shared;
  const bool ok = g_hookOne(s.apply, reinterpret_cast<void*>(&ApplyHook)) && g_hookOne(s.draw, reinterpret_cast<void*>(&DrawHook)) &&
                  g_hookOne(s.ind, reinterpret_cast<void*>(&IndHook));
  if (ok) {
    g_on = true;  // the hooks only passed on until here
    if (g_exit.load()) g_on = false;
    return "";
  }
  if (g_exit.load() || qvexit::g_exiting.load()) return "DCS is closing";  // what is in stays in and only passes on
  if (!Leave(2000)) g_t.in = g_t.leaving = true;  // a call is still inside: what is in stays known, and the next ticks take it out
  return "a vtable slot could not be written, or changed meanwhile";
}

bool Wanted() { return g_t.in; }
void Ask(ULONGLONG now, bool last) {
  g_t.asked = true, g_t.askedLast = last, g_t.askedBlock = g_t.block, g_t.askedSec = (now - g_t.last) / 1000.0;
  g_t.last = now;
  g_report.store(1, std::memory_order_release);
}
void Print() {
  for (const std::string& l : Lines(g_out, g_t.askedSec, g_t.askedBlock, g_t.askedLast, g_t.tscUs, g_t.wrapUs)) Log("%s", l.c_str());
  g_t.asked = false;
  g_report.store(0, std::memory_order_release);
}
bool TapSeen() {  // the request hook in the slot is the one that reports to us
  return texbind::g_attached.load() && texbind::g_slot && *texbind::g_slot == reinterpret_cast<void*>(&texbind::HookOne);
}
// `boundary`: diag_kit.h's pass callback is in (main/diag.inc puts it in for this key).
void Tick(const Keys& k, bool boundary, double tscHz) {
  if ((!k.on && !g_t.in) || g_exit.load()) return;  // the default: nothing read, nothing written
  const ULONGLONG now = GetTickCount64();
  const bool lost = g_t.in && !g_t.leaving && k.on && !Held();
  if (lost) Log("terrain hold: a slot was taken by another part");  // the window that is open is not printed
  if (!k.on || g_t.leaving || lost) {
    if (!g_t.leaving) dpass::g_users.fetch_and(~dpass::kUserHold);
    if (!Leave(200)) {  // a hook is still in: its state stays, tried again at the next tick
      if (!g_t.leaving) Log("terrain hold: waiting for a hook to leave");
      g_t.leaving = true;
      return;
    }
    if (g_t.asked && g_report.load(std::memory_order_acquire) == 2) Print();
    ResetAll();
    g_t = TickState{};
    if (k.on) g_t.retry = now + 10000;
    Log("terrain hold: off");
    return;
  }
  g_period = (std::max)(16, (std::min)(4096, k.sample));
  if (!g_t.in) {
    if (!boundary || now < g_t.retry) return;
    const std::string why = !TapSeen() ? "the streaming request hook is off" : Install(tscHz);
    if (!why.empty()) {
      if (why != g_t.why) Log("terrain hold: not installed: %s (retried every 10 s)", why.c_str());
      g_t.why = why, g_t.retry = now + 10000;
      return;
    }
    dpass::g_users.fetch_or(dpass::kUserHold);
    g_t.in = true, g_t.block = k.block, g_t.last = now, g_t.tscUs = tscHz / 1e6, g_t.wrapUs = WrapTicks() / g_t.tscUs;
    Log("terrain hold: on, measure only, same frame, six slots (one frame in %d captured whole, timer read %.1f ns, a hook in a timed item %.1f ns)",
        g_period.load(), static_cast<double>(g_rdTicks) / g_t.tscUs * 1000.0, g_t.wrapUs * 1000.0);
    return;
  }
  if (g_t.asked) {
    if (g_report.load(std::memory_order_acquire) != 2) return;  // no frame since
    Print();
  }
  if (k.block != g_t.block) {
    Ask(now, true);  // this window also holds the first frames of the new block: marked, not judged
    g_t.block = k.block;
  } else if (now - g_t.last >= static_cast<ULONGLONG>(k.logSec) * 1000) {
    Ask(now, false);
  }
}
// DCS is closing (exports.inc QuiesceForExit): the hooks stay in their slots and only pass on from here.
void Quiesce() {
  g_exit = true, g_on = false;
  g_hookFlags.tap = false;
}
void Shutdown() {
  if (!g_t.in) return;
  dpass::g_users.fetch_and(~dpass::kUserHold);
  if (!Leave(2000)) {  // what that hook uses stays as it is: nothing is reset, nothing installed again
    g_t.leaving = true;
    Log("terrain hold: a hook did not leave; its state is kept");
    return;
  }
  ResetAll();
  g_t = TickState{};
}

}  // namespace thold
