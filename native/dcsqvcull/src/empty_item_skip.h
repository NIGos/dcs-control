// [RtMeasure] EmptyItemsSkip=1 (developer ini, default 0; notes/empty-items.md, "The saving, measured"): what does leaving out the proven empty terrain
// items save? A measurement, no lever: it knows one camera cell of one start, leaves items out in blocks of a few seconds and ends by itself.
// Needs [RtMeasure] EmptyOracle=1 (its hooks see DCS's uploads and the start of every culling chain; it records nothing meanwhile) and
// EmptyItemsSkipList=<file> (empty_item_list.h), made from recordings of this start.
//
// What DCS's item call does (MetaMaterial_Instancer2 vt[8], 0xb4180 of edterrainGraphics41 2.9.33; read function by function 2026-12-16), and what
// becomes of it when the call is left out:
//   reads the item's number for this pass, the instance manager's table and bits     pure getters; the same words are read here
//   returns at once for a missing technique, number or count                         not left out: DCS makes the call
//   fills the shader's variables: parameters, buffers, textures                      the next item that draws fills its own; checked (below)
//   setTexture first asks the texture for streaming (DX11Texture vt[23], size 0)     made here: same textures, read from the item now, same order
//   its view getter takes over a finished load of the texture (0x49ca0)              an item with such a texture is not left out
//   the technique's record of what to unbind, made when it first ends                made when DCS first ends it: later, not otherwise
//   FX Apply, vertex and index buffers, draws with no instance                       left out: nothing is drawn
//   the state it leaves to what follows                                              only an item that stands in front of another seen one in DCS's list is
//       left out. The list also holds materials of classes whose call is not seen here (VertInstancer2, Instancer21, Compute2 and others); such a one
//       may keep what the item in front of it set (index buffer, blend, raster), so that item is DCS's, and so is the last of the list. The tests by
//       which DCS's loop passes over an item are read as the loop reads them (FateOf; none of the functions is protected); where one is a call, not
//       read here, the item behind that one must be of a seen class too, and so on. Should DCS still pass over the one behind, the call left out last is made when the loop is done, if nothing was applied after it: behind the loop 0x12c6e0
//       only counts, and ends two scopes whose end is an empty function (0x144e0); context and view (the dispatcher's own objects, asked for once a
//       call) and item (the renderable's list) outlive it. If an unseen item was applied after it (the Apply hook sees that), it is not made any more:
//       counted as cut=. In round 20261217-0523 the call was made behind such items: another state at the end.
//   no counter, no allocation kept, no list changed
// Refused per item: another binder class, a getter parameter, another texture class, a place the list does not call empty. All by reading; DCS's
// functions called: the getters DCS's own item call starts with, once a render call, and the textures' request.
//
// Off for a whole chain (empty_item_guard.h sees what DCS writes and what each producer reads): camera further than 25 m from the recorded ones, another
// origin, zoom or projection; a parser with another layout of the instances; a block the proof did not know, or one written to since the recordings began,
// in the block table or in its instances, until the proof's own test of its new content says it can fill no proven place; a table written to or exchanged, another recording's list; another producer of the chain of a shape, a list or an
// object type the proof does not cover. Then every item is DCS's.
// Off at once, for the session: a mission event, StreamDedupe off, the guard's end, EmptyOracle off or a lever beside it, a fault, a count other than 0
// read back under an item left out (every place, one frame in 8 without a fixed step), one difference in the check while DCS's own calls beside it are equal (Check). A place whose type in DCS's table is
// not the one of its first look is DCS's. Off with the key or the kill switch; the key starts it again from the first check.
//
// First the control: each terrain call there is (by pass, shading and number; one a frame) made twice as DCS does it. If those two differ, a difference says nothing: made again in a later
// frame, 16 times at most (DCS streams textures meanwhile); then no verdict: the measurement ends, the lever leaves nothing out in that call.
// The check, before the first block and after the last, at most 45 s: each terrain call there is, in 4 rounds, is made twice in its frame into the same targets, first with
// items left out, then as DCS does it (the frame keeps the second). Equal to the bit: every command, binding, constant and argument of every item
// drawn in both, all colour targets and the depth with stencil, and the state at the end (shaders, blend, depth, raster, input assembler). Of items of
// classes not seen here: how many passes they applied, the images and the state at the end.
// Not equal: the call is made three times more in the same frame, DCS's, with items left out, DCS's. Those of DCS equal and the one between them not: the end. Else no
// verdict ("not judged" in the log, with what differed): again in a later frame, 16 times at most.
// Texture, constant and sampler slots that differ at the end are counted: a later pass binds all it reads. Not seen by it: what an item left out
// in one call does to the next call; there the second making stands in, which starts from the first one's leftovers.
//
// Time: the whole render call, clocked around DCS's function on both sides. With items left out that holds the lookup, the requests and the late last
// call. Added to that side: the time of the hooks that see uploads and chains, with the test of camera and blocks (too high: they do more), and what
// the Apply hook would have cost for the items left out: DCS's side pays it for them.
//
// The zone check and the functions next to the decoder are not read, hooked or called: docs/ROBUSTNESS.md has the evidence for the slots used.
// Render thread but for Tick and what it calls. Included once from main.cpp (main/features.inc) after terrain_hold.h, inside its anonymous namespace.
#pragma once

#include "empty_item_list.h"

namespace eiskip {

using tslots::MatFn;
using tslots::TerrFn;

// ---------------------------------------------------------------------------
// The plan of a start: 4 blocks without, then 8 x (with, without, without, with)
// ---------------------------------------------------------------------------
constexpr int kNoise = 4, kQuads = 8, kBlocks = kNoise + kQuads * 4;
constexpr double kBlockSec = 4.0, kSettleSec = 0.5;
constexpr int kRounds = 4, kCheckEvery = 7;  // each call in 4 rounds, one a frame, 7 frames apart: the cascades are not all drawn in every frame
constexpr uint64_t kAbsent = 30;  // a call that no frame had for so long belongs to no round: the rare 30th of a frame
constexpr int kTries = 10;  // a call of a judged pass whose chain the list may not be used for is asked again so often in a round (a block is judged within a second)
// A call that differs is made again in a later frame while DCS's own calls differ too. How often: in round 20261222-1052 (300 m/s at 300 m) one of 69 calls
// checked differed, one of 9 of the G-buffer, which binds the most textures. Even were it six in ten, 16 tries all fail once in 3,500 calls; a call that never stands
// still costs 16 x 2 steps (2 s at 60 frames/s), beside the others.
constexpr int kUnsettled = 16;
constexpr double kControlSec = 15, kCheckSec = 45;  // a check that takes longer ends the start: the second look comes 70 s after the key
inline bool BlockOn(int b) { return b >= kNoise && ((b - kNoise) % 4 == 0 || (b - kNoise) % 4 == 3); }

enum Phase : int { kOff, kCheck, kWaitBlocks, kBlocksRun, kWaitCheck, kCheck2, kDrain, kDone,  // kDrain: the last copies are read
                   kLvWait, kLvToRun, kLvRun };  // [D3D] EmptyItemSkip (empty_item_lever.h): no list yet, the check done (the draws' hooks go out), items left out
enum Refuse : int { kGo, kPlace, kIdle, kNumber, kShader, kTexture, kSwap, kBehind, kFault, kRefuses };  // kIdle: DCS's call would draw nothing anyway; kBehind: what stands behind it in DCS's list is not seen here

// ---------------------------------------------------------------------------
// DCS's objects, read only
// ---------------------------------------------------------------------------
template <typename T>
inline T Rd(const void* p, size_t off) {
  T v;
  memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(v));
  return v;
}
constexpr int kMaxTex = 24;
constexpr int kTechs = 37;  // techniques of a material (+8, 0xb8630) and numbers of an item (+0x108, 0xb3e60); the cascades are 20
struct Req {  // one texture parameter of a shader: where the item has it
  uint32_t sub, arr, el;
  bool pair;  // a view number in front of the texture
};
struct Plan {
  const uint8_t* head = nullptr;
  const uint8_t* first = nullptr;
  bool ok = false;
  std::vector<Req> req;
};
trec::Env g_env;
const void* g_vtMgr = nullptr;
std::unordered_map<const void*, Plan> g_plans;  // by shader (MetaShaderImpl2)
std::atomic<bool> g_readFault{false};  // a read of DCS's objects faulted where the measurement only refuses: the lever ends for the session (Codex review 2026-12-21)
int PlanRaw(uint8_t* impl, trec::ShaderPlan& p) {
  __try {
    return trec::BuildShaderPlanRaw(g_env, impl, p);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_readFault = true;
    return trec::kGFault;
  }
}
const Plan& PlanOf(uint8_t* impl, const uint8_t* head, const uint8_t* first) {
  Plan& p = g_plans[impl];
  if (p.head == head && p.first == first) return p;
  p = Plan{};
  p.head = head, p.first = first;
  trec::ShaderPlan sp;
  if (PlanRaw(impl, sp) != trec::kGOk) return p;
  for (uint32_t i = 0; i < sp.b.size(); ++i)
    for (const trec::ParamPlan& q : sp.b[i].params)
      if (q.kind >= 2) p.req.push_back(Req{i, q.off, static_cast<uint32_t>(q.idx) * q.size, q.kind == 2});
  p.ok = p.req.size() <= static_cast<size_t>(kMaxTex);
  return p;
}

struct Pass {  // what stays the same for the items of one render call
  const void* ctx = nullptr;       // the object DCS hands to the item calls
  const uint8_t* rc = nullptr;     // its pass
  int tech = -1;
  const uint8_t* table = nullptr;  // [type, row, base, place] per number and level, three levels a number
  size_t rows = 0;
  const uint32_t* loaded = nullptr;  // a bit per type
  ID3D11Buffer* args = nullptr;
};
using GetFn = void*(__fastcall*)(const void*);
using IntFn = int(__fastcall*)(const void*);
void* (*g_dispatch)() = nullptr;  // edterrainGraphics41's exported getter
inline void* VCall(const void* o, int slot) { return Rd<void*>(Rd<const void*>(o, 0), static_cast<size_t>(slot) * 8); }
bool PassRaw(const void* ctx, Pass& p) {
  __try {
    p.ctx = ctx;
    p.rc = Rd<const uint8_t*>(ctx, 0x370);
    if (!p.rc) return false;
    p.tech = reinterpret_cast<IntFn>(VCall(p.rc, 0))(p.rc);
    const void* d = g_dispatch();
    if (!d || p.tech < 0 || p.tech >= kTechs) return false;
    const void* m = reinterpret_cast<GetFn>(VCall(d, 11))(d);
    if (!m || Rd<const void*>(m, 0) != g_vtMgr) return false;
    auto* b = Rd<const uint8_t*>(m, 0xe0);
    auto* e = Rd<const uint8_t*>(m, 0xe8);
    if (!b || e < b) return false;
    p.table = b, p.rows = static_cast<size_t>(e - b) / 48;
    p.loaded = Rd<const uint32_t*>(Rd<const void*>(m, 0x210), 0);
    const void* a = Rd<const void*>(m, 0x370);
    p.args = a ? Rd<ID3D11Buffer*>(a, 0x20) : nullptr;
    return p.loaded && p.args;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_readFault = true;
    return false;
  }
}
// DCS's list, as terrain_ahead.h has it: groups of records, an item in each.
struct Walk {
  const uint8_t* self = nullptr;
  const uint8_t* view = nullptr;  // DCS's view object, as the loop hands it to the items
  int shading = 0;
  uint32_t levels = 0;         // of the items this run of the loop draws, a bit each (item +0x24)
  size_t group = 0, next = 0;  // the first record not passed yet
  const uint8_t* sure = nullptr;  // the item behind the one left out last that was read as drawn for certain
};
// DCS runs its loop once for each entry of the renderable's list of levels, with that level's bit, or once for all levels when there is none
// (0x12e3e0; read as terrain_count.h does). False: several runs, which one walk of the list cannot follow, or not read.
bool Levels(const uint8_t* self, uint32_t* levels) {
  __try {
    const int64_t v = Rd<int64_t>(self, 0x810);
    const auto* first = v < 0 ? self + 0x790 : Rd<const uint8_t*>(self, 0x790);
    const int64_t n = v < 0 ? (v == -0x21 ? 0 : -v) : (Rd<const uint8_t*>(self, 0x798) - first) / 4;
    if (n < 0 || n > 1) return false;
    *levels = n ? 1u << (Rd<uint32_t>(first, 0) & 31) : ~0u;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_readFault = true;
    return false;
  }
}
const void* g_vtKin[3] = {};  // VertInstancer2, Compute2, Instancer21: materials whose item call is not seen
// What DCS's loop does with an item of its list (0x12d884 to 0x12db20), by plain reads: kOver, passed over for certain; kDraws, drawn for certain;
// kMaybe, one of its tests is a call that is not made here. The tests: the level of this run; hidden by the view (0x12c320: not loaded, its level +0x24
// or its kind +0x20 switched off in the view or in the renderable); the item's own list of conditions (+0x70, calls); vt[6]: for these five classes the
// material's bits of passes (vt[7] 0xb8620), its technique and the item's byte for it (0xb9210); for Instancer2 (0xb40d0) also the view's switch
// +0x8b0, its number, and that the type of one of its two levels is loaded.
enum Fate : int { kOver, kMaybe, kDraws };
Fate FateOf(const uint8_t* it, const uint8_t* mat, const void* vt, const Walk& w, const Pass& p) {
  const uint32_t level = Rd<uint32_t>(it, 0x24), kind = Rd<uint32_t>(it, 0x20);
  const size_t tech = static_cast<size_t>(p.tech);
  if (!(w.levels >> (level & 31) & 1)) return kOver;
  if (level < 10 && w.view[0x253 + level]) return kOver;
  if (kind < 50) {
    if (w.self[0x748] && w.view[0x1bc + kind]) return kOver;
    if (const auto* off = Rd<const uint8_t*>(w.self, 0x780); off && off[kind]) return kOver;
  }
  const bool inst = vt == g_env.vtInst, hooked = inst || vt == g_env.vtMat;
  if (!hooked && vt != g_vtKin[0] && vt != g_vtKin[1] && vt != g_vtKin[2]) return kMaybe;
  if (!(Rd<uint64_t>(mat, 0x1f0) >> (w.shading & 63) & 1) || Rd<int64_t>(mat, 8 + tech * 8) == -1 || !it[0xdc + tech]) return kOver;
  if (inst) {
    const int32_t v = Rd<int32_t>(it, 0x108 + tech * 4);
    if (Rd<uint32_t>(w.view, 0x8b0) || v < 0) return kOver;
    if (static_cast<size_t>(v) >= p.rows) return kMaybe;
    const uint32_t a = Rd<uint32_t>(p.table, static_cast<size_t>(v) * 48), b = Rd<uint32_t>(p.table, static_cast<size_t>(v) * 48 + 16);
    if (a >= 1u << 24 || b >= 1u << 24) return kMaybe;
    if (!((p.loaded[a >> 5] >> (a & 31) | p.loaded[b >> 5] >> (b & 31)) & 1)) return kOver;
  }
  // loaded, without conditions, and its call has something to draw (MetaMaterial: the number +0xd8 it hands to MetaShader::render, 0xb9bdb)
  return hooked && (inst || Rd<uint32_t>(it, 0xd8)) && it[0xa0] && Rd<const void*>(it, 0x70) == Rd<const void*>(it, 0x78) && Rd<uint32_t>(it, 0xb8) ? kDraws : kMaybe;
}
// Is the item DCS draws next behind `item` one whose call is seen here, for certain? One that may or may not be drawn must be of a seen class, and so must
// those behind it, up to the first that is drawn for certain. False too when there is none, or `item` is not found.
bool SeenBehind(Walk& w, const void* item, const void* ctx, const Pass& p) {
  using namespace tahead;
  if (!w.self || !w.view) return false;
  const auto* skip = Rd<const uint8_t*>(ctx, kCtxSkip);
  bool found = false;
  size_t g = w.group, i = w.next;
  for (const uint8_t* at; (at = Rd<const uint8_t*>(w.self, kGroups) + g * kGroupSize) < Rd<const uint8_t*>(w.self, kGroups + 8); ++g, i = 0) {
    if (skip && g < kSkipGroups && skip[g]) continue;
    const auto *recs = Rd<const uint8_t*>(at, kGroupItems), *end = Rd<const uint8_t*>(at, kGroupItems + 8);
    for (const size_t n = static_cast<size_t>(end - recs) / kRecSize; i < n; ++i) {
      const void* it = Rd<const void*>(recs + i * kRecSize, kRecItem);
      if (!found) {
        if (it == item) found = true, w.group = g, w.next = i + 1;
      } else if (it) {
        const auto* mat = Rd<const uint8_t*>(it, kItemMat);
        const void* vt = Rd<const void*>(mat, 0);
        const Fate f = FateOf(static_cast<const uint8_t*>(it), mat, vt, w, p);
        if (f == kOver) continue;
        if (vt != g_env.vtInst && vt != g_env.vtMat) return false;
        if (f == kDraws) return w.sure = static_cast<const uint8_t*>(it), true;
      }
    }
  }
  return false;
}
struct Found {
  uint8_t* tex[kMaxTex];
  int n = 0;
  uint32_t place[2];
  int places = 0;
  bool view = false;  // one of them only because it is out of view
};
// [D3D] EmptyItemSkipView (empty_item_view.h), render thread: which places of the list's view part the frustum of the chain that has just run cannot
// fill. Set at each chain's start, gone with the next one, with any producer the masks do not cover, and with the chain itself.
std::atomic<bool> g_viewWanted{false};  // the key (worker)
bool g_viewAsked = false;              // the key is on and the list in use was checked with its masks, or that check was asked for
bool g_viewOn = false;                  // the masks hold for this chain
bool g_viewCall = false;                // ... and may be used in the render call that runs
bool g_viewLooked = false;              // ... and was asked there
std::vector<uint8_t> g_viewOut;         // by number in eiview::View::places: hidden
const char* g_viewNot = "";             // why not
// Buffers a kernel wrote after the chain's last known producer. DCS's draws read their counts from an argument buffer that one of its kernels fills
// from the chain's own counts: before that it still holds another view's, for which "out of view" means nothing.
constexpr int kFilled = 32;
const void* g_filled[kFilled] = {};
int g_nFilled = 0;
void Filled(const void* b) {
  if (g_viewOn && b && g_nFilled < kFilled) g_filled[g_nFilled++] = b;  // no room: not known as filled, the view part stands aside
}
inline bool IsFilled(const void* b) { return std::find(g_filled, g_filled + g_nFilled, b) != g_filled + g_nFilled; }
inline bool Hidden(const eilist::List& l, const void* args, uint32_t place) {
  if (!g_viewCall || !g_viewOn) return false;
  const uint32_t i = l.view.At(place);
  if (!i || i > g_viewOut.size()) return false;
  if (!IsFilled(args)) return g_viewNot = "the draws' arguments were not seen filled", false;
  g_viewLooked = true;
  return g_viewOut[i - 1] != 0;
}
std::vector<uint32_t> g_typeAt;  // by place / kStep: the type DCS's table had there at the first look + 1; the lever: learnt while its recordings were made, ~0 = two types
bool g_leverRt = false;          // render thread's copy of the mode: the lever, not the measurement
double g_chainD = 0;             // render thread: how far the chain's camera is from the path of the list camera that holds for it (a place is left out only up to its reach)
// May DCS's call for this item be left out? All reads; nothing is done yet.
Refuse LookRaw(const Pass& p, const eilist::List& l, const uint8_t* mat, const uint8_t* item, const void* ctx, Walk& w, Found& f) {
  if (Rd<const void*>(mat, 0) != g_env.vtInst) return kShader;
  if (ctx != p.ctx || Rd<const uint8_t*>(ctx, 0x370) != p.rc) return kNumber;
  const int32_t v = Rd<int32_t>(item, 0x108 + static_cast<size_t>(p.tech) * 4);
  if (v < 0 || !Rd<uint32_t>(item, 0xb8) || Rd<int64_t>(mat, 8 + static_cast<size_t>(p.tech) * 8) == -1) return kIdle;
  if (static_cast<size_t>(v) >= p.rows) return kNumber;
  const uint8_t* e = p.table + static_cast<size_t>(v) * 48;
  for (int lod = 0; lod < 2; ++lod, e += 16) {
    const uint32_t type = Rd<uint32_t>(e, 0);
    if (type >= 1u << 24) return kNumber;
    if (!(p.loaded[type >> 5] >> (type & 31) & 1)) continue;  // DCS does not draw this level
    const uint32_t place = Rd<uint32_t>(e, 12);
    if (!l.ProvenAt(place, g_chainD)) {
      if (!Hidden(l, p.args, place)) return kPlace;
      f.view = true;
    }
    uint32_t& was = g_typeAt[place / eilist::List::kStep];
    if (!was && !g_leverRt) was = type + 1;
    if (was != type + 1) return kNumber;  // DCS gave the place to something else; the copies judge the bucket one frame in 8 only. The lever: a place
                                          // whose type was not seen in the frames of its recordings is DCS's (Codex review 2026-12-21: learnt at first use, a place
                                          // given to another type before that look would pass)
    f.place[f.places++] = place;
  }
  if (!f.places) return kIdle;
  auto* impl = Rd<uint8_t*>(mat, 0x188);
  if (!impl || !impl[0x10]) return kShader;
  auto* head = Rd<const uint8_t*>(impl, 0x3c8);
  const Plan& q = PlanOf(impl, head, Rd<const uint8_t*>(head, 0));
  if (!q.ok) return kShader;
  auto* subs = Rd<const uint8_t*>(item, 0xa8 + 0x18);
  for (const Req& r : q.req) {
    auto* s = Rd<const uint8_t*>(subs, static_cast<size_t>(r.sub) * 16);
    if (!s) return kShader;  // DCS's binder gives up on the item
    const uint8_t* at = Rd<const uint8_t*>(s, r.arr) + r.el;
    auto* t = Rd<uint8_t*>(at, r.pair ? 8 : 0);
    if (!t) continue;  // DCS clears the variable and asks for nothing
    if (Rd<const void*>(t, 0) != g_env.tex.texVtbl) return kTexture;
    if ((!r.pair || Rd<int64_t>(at, 0) == -1) && !Rd<void*>(t, 0x190)) {
      auto* next = Rd<const uint8_t*>(t, 0x1a0);
      if (!next || gbbatch::SetReady(next)) return kSwap;
    }
    f.tex[f.n++] = t;
  }
  return SeenBehind(w, item, ctx, p) ? kGo : kBehind;
}
int LookFault(const Pass& p, const eilist::List& l, const void* mat, const void* item, const void* ctx, Walk& w, Found& f) {
  __try {
    return LookRaw(p, l, static_cast<const uint8_t*>(mat), static_cast<const uint8_t*>(item), ctx, w, f);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kFault;
  }
}
using TexFn = uint64_t(__fastcall*)(void* tex, uint64_t size);
bool Ask(const Found& f) {  // through the slot, as DCS's setTexture does: the payload's own filter of repeats is in it
  __try {
    for (int i = 0; i < f.n; ++i) reinterpret_cast<TexFn>(VCall(f.tex[i], 23))(f.tex[i], 0);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// ---------------------------------------------------------------------------
// State (render thread unless said)
// ---------------------------------------------------------------------------
std::atomic<int> g_phase{kOff};   // worker and render thread, each its own steps
std::atomic<bool> g_dead{false};  // nothing is left out any more in this session
std::atomic<const eilist::List*> g_list{nullptr};  // the worker sets it while the hooks only pass on
std::atomic<int> g_inHook{0};
std::mutex g_lineMu;
std::vector<std::string> g_lines;
double g_tscUs = 1;  // worker, before the hooks run
void Say(const char* f, ...) {
  char b[900];
  va_list a;
  va_start(a, f);
  vsnprintf(b, sizeof(b), f, a);
  va_end(a);
  std::lock_guard<std::mutex> lock(g_lineMu);
  if (g_lines.size() < 600) g_lines.push_back(b);
}
void Kill(const char* why) {
  if (!g_dead.exchange(true)) Say("KILLED: %s", why);
}
// [D3D] EmptyItemSkip (empty_item_lever.h): the same hooks, run without end and fed lists the engine makes itself.
std::atomic<bool> g_lever{false};                  // the mode, set by the worker before Start
std::atomic<const eilist::List*> g_next{nullptr};  // a new list from the worker: taken by the render thread at a frame's start, outside any call
std::atomic<bool> g_gaveUp{false};                 // a check ran out of time and took its list with it (the worker waits before the next one)
std::atomic<bool> g_checkFull{false};              // the last check through had compared items left out in every round
std::atomic<bool> g_dropReq{false};                // the list goes (mission event, the guard's end, a new recording): taken the same way
std::atomic<bool> g_learn{false};                  // the lever records: the render thread notes the type at each place of the items it sees
std::atomic<uint64_t> g_adopted{0};                // the id of the list in use (worker reads)
std::vector<uint32_t> g_typeLearn;                 // render thread: by place / kStep, type + 1, ~0 = two types
std::mutex g_retireMu;
std::vector<const eilist::List*> g_retired;        // lists put aside by the render thread; the worker frees them when no hook is in
uint64_t g_chainSerial = 0;                        // render thread: a chain started or was refused
int g_checkRounds = 4;                             // rounds of the check: the lever's later lists ask for one (control kept per call)
std::atomic<int> g_checkEvery{kCheckEvery};         // frames between two checked calls: the lever in flight asks for 2 with its later lists (notes/empty-items-flight.md)
uint64_t g_leverT0 = 0;                            // the lever's log window began (TSC)
std::atomic<int> g_leverLogSec{10};
// [RtMeasure] EmptyItemSkipSplit=1 (developer ini): while the lever runs, 32 frames with the items left out, 32 with DCS's whole calls (all else alike: the
// watch, the chains' judging), and the time of the same calls of both: a gain a headset's frame cap hides. Render thread but for the key.
std::atomic<bool> g_splitKey{false};
struct Split {
  uint64_t n = 0, frames[2] = {}, loop[2] = {}, left[2] = {}, loop0 = 0, left0 = 0;
  int arm = -1;      // of the frame that ran: 1 left out, 0 DCS's; -1 none that counts
  bool dcs = false;  // this frame's calls are DCS's; only Render asks: chains are counted and judged as ever, a guard rests on it
};
Split g_split;
constexpr uint64_t kSplitFrames = 32, kSplitSettle = 2;
std::atomic<uint64_t> c_runFrames{0}, c_chainsOk{0}, c_chainsMoved{0}, c_chainsAll{0}, c_chainsBlock{0}, c_chainsZoom{0}, c_chainsOther{0};  // for the worker's decision to record anew: chains refused for cell, origin, block or written
inline unsigned long long U(uint64_t x) { return x; }
uint64_t g_noBlocks = 0;                    // render thread, of the lever's log window: chains without blocks (empty_live.h), DCS's
constexpr int kMisses = 5;
const char* const kMissNames[kMisses] = {"no room for the call", "a chain's start was missed", "a block list without its chain", "objects without their dispatch", "the guard broke off after the chain started"};
uint64_t g_missed[kMisses] = {};            // ... and why a chain that was fine at its start was given up at the call
// b0 of the compute pass DCS applied last, as FX Apply left it on the GPU: the effect's buffer (SConstantBuffer: +0x10 D3D's, +0x20 the bytes, +0x28 their
// size, +0x5c flags; layout: fx_apply_count.h, verified by the resolver before the Apply hook goes in) is clean behind Apply, so its bytes are what D3D's
// buffer holds. For the birds' producer, whose type stands there: the capture of D3D's UpdateSubresource misses some (empty_item_guard.h). Render thread
// only. Any other Apply, a new frame, one use, a dirty or user-managed buffer: not known, and the chain is refused.
struct CsGlobals {
  const void* buf = nullptr;  // a key only
  int32_t word[4] = {};
} g_cs;
uint64_t g_birds = 0, g_birdsBlind = 0, g_birdsKept = 0;  // of the lever's log window: such producers behind a chain still open, their type not known, the chain kept

struct Acc {
  uint64_t frames = 0, loop = 0, watch = 0, items = 0, skipped = 0, why[kRefuses] = {}, reqs = 0, late = 0, other = 0, cut = 0, missed = 0, unchecked = 0, view = 0, viewOn = 0, viewOff = 0, calls = 0, judged = 0, passes = 0, charged = 0, chains[eilist::kWhys] = {};
  uint64_t t0 = 0, t1 = 0;  // of its frames
};
struct Seen {  // an item call of a checked render call
  void *mat, *item;
  bool left;
  bool moved;  // made after the loop, whose inputs had gone on to a later item: its constants say nothing
  int32_t shot;
  int places = 0;  // left out: what its draws were judged by
  uint32_t place[2] = {};
};
struct Call {
  Pass p;
  int leave = 0;  // 0 no, 1 asked for, 2 the pass is known
  std::vector<Seen>* seen = nullptr;        // check only
  std::vector<uint32_t>* places = nullptr;  // of the items left out, when they are read back
  Walk walk;
  bool inItem = false;  // an item call that is seen here runs
  size_t at = 0;        // its place in `seen`
  // the call left out last; next is null when something was applied after it
  void *mat = nullptr, *item = nullptr, *ctx = nullptr, *rend = nullptr;
  MatFn next = nullptr;
  uint32_t in[thold::kInWords] = {};
  bool view = false;    // ... it was left out for being out of view
  uint64_t serial = 0;  // the lever: the chain the call began with; another one started or refused inside it, and nothing more is left out (Codex review 2026-12-21)
  bool learn = false;   // the lever records: the type at each place is noted
  int learnPass = 0;    // ... and the pass is read: 1, -1 not read
};
Call* g_call = nullptr;
bool g_cutByDcs = false;  // the call that runs was cut by DCS (Applied)
thold::Shot* g_shot = nullptr;
Acc g_acc;
int g_block = -1;
uint64_t g_blockT0 = 0, g_frame = ~0ull;
std::atomic<bool> g_chainOk{false};
bool g_on = false;                     // this frame leaves items out
uint64_t g_passes0 = 0;                // the guard's hook calls at the start of this frame
constexpr double kApplyUs = 0.02;      // the Apply hook for the two levels of an item left out, rounded up
constexpr double kPassUs = 0.02;       // ... what one costs where the buffer is not watched, rounded up (the test prints it)
int g_ord = 0, g_ords = 0;             // the render call's place in its frame; how many the last frame had
int g_ordsMost = 0;                    // ... and the most any frame had
// How many chains start before a render call, learnt from all frames (the value most of them have). A call with fewer before it: the hook
// missed a chain's start (d3d11 swaps its table behind it), and the last one known is not the one this call draws from.
struct Before {
  int v = 0, n = 0;
};
// A render call by what it is, not by its place in the frame: DCS puts 26 to 30 of them into one, and the places shift (round 20261217-1316: the control
// waited 57 s for a 30th, and a flat shadow stood where another call is most of the time). The nth call of this pass and shading in its frame.
struct Site {
  int pass = 0, shading = 0, nth = 0;
  Before need;
  int starts = 0;            // chains before it in this frame
  uint64_t frame = ~0ull;    // the last one it was in
  int round = 0, tries = 0;  // of the check: the last one it is done for
  uint64_t tryAt = 0;        // the lever: the frame its last try was counted in
  bool control = false;      // DCS's own call made twice was equal: without that a difference says nothing, and it is not checked
  bool compared = false;     // checked with items left out: only then may a block leave some out in it
  bool comparedView = false;  // ... and with the list's view part in use: only then may that be used in it
  int unsettled = 0;          // of this check, one after the other: makings that differed where DCS's own calls differed too, or that did not differ again (kUnsettled)
  uint64_t again = 0;         // ... it is not made again before this frame: the others are not kept waiting, and a burst of finished loads goes by
  bool out = false;           // this list is not used in it: it could not be judged
  bool shaky = false;         // ... already in the control: a later check may judge it, each verdict has DCS's own call twice in its frame
  bool barred = false;        // not used in it again in this session (Applied)
  uint64_t zoom = 0;         // the lever: calls of it whose chain was refused for "zoom" (the log names them)
};
constexpr int kSites = 64;
Site g_site[kSites];
int g_nSites = 0, g_roundNow = 0;
Site* SiteOf(int pass, int shading, uint64_t frame) {  // null: no room, and then nothing is left out in it
  int nth = 0;
  for (int i = 0; i < g_nSites; ++i) {
    Site& s = g_site[i];
    if (s.pass != pass || s.shading != shading) continue;
    if (s.frame != frame) return s.frame = frame, &s;
    ++nth;
  }
  if (g_nSites >= kSites) return nullptr;
  Site& s = g_site[g_nSites++];
  s = Site{};
  s.pass = pass, s.shading = shading, s.nth = nth, s.frame = frame;
  return &s;
}
inline bool Open(const Site& s);       // the round has still to make it
int g_starts = 0;
uint64_t g_checkT0 = 0;
const char* g_whyNot = "";             // why the list may not be used for this call
uint64_t g_listsAt = 0;                // the guard's count of block lists when the chain started
int g_checkRound = 0, g_checkCalls = 0;
uint64_t g_checkFrame = 0, g_checkLeft = 0, g_checkMade = 0, g_checkTokens = 0;
uint64_t g_checkAgain = 0;             // of this check: makings that were not judged
bool g_checkThis = false;
ID3D11DeviceContext* g_ctx = nullptr;  // DCS's, seen at its last chain
std::atomic<bool> g_started{false};    // the phase has begun on the render thread
// A step of the plan, unless it was ended in between.
bool Go(int from, int to) { return g_phase.compare_exchange_strong(from, to); }
inline bool OnRt() { return GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed); }

// ---------------------------------------------------------------------------
// The counts under the items left out, read back some frames later
// ---------------------------------------------------------------------------
struct Back {
  ID3D11Buffer* st = nullptr;
  UINT bytes = 0;
  std::vector<uint32_t> places, buckets;  // the bucket the list in use had for each place when it was copied (the lever changes lists; Codex review 2026-12-21)
  int waits = 0;
  bool used = false;
};
constexpr int kBacks = 64;  // a few frames' calls
Back g_back[kBacks];
std::atomic<uint64_t> c_read{0}, c_places{0}, c_lost{0}, c_noCopy{0};
// nullptr, or why the list is wrong about this buffer (8 words a draw: 1 the count, 7 the bucket).
const char* Judge(const std::vector<uint32_t>& places, const std::vector<uint32_t>& buckets, const uint32_t* w, size_t words) {
  for (size_t i = 0; i < places.size(); ++i) {
    const uint32_t p = places[i];
    if (static_cast<size_t>(p) + 8 > words) return "a place outside DCS's argument buffer";
    if (i >= buckets.size() || (w[p + 7] & 0xffffff) != buckets[i]) return "another bucket at the place of an item left out";
    if (w[p + 1]) return "a count other than 0 under an item left out";
  }
  return nullptr;
}
const char* Judge(const eilist::List& l, const std::vector<uint32_t>& places, const uint32_t* w, size_t words) {  // the buckets the list has now
  std::vector<uint32_t> buckets;
  for (uint32_t p : places) buckets.push_back(l.Bucket(p));
  return Judge(places, buckets, w, words);
}
void CopyBack(ID3D11DeviceContext* c, ID3D11Buffer* args, std::vector<uint32_t>& places, const eilist::List& l) {
  if (places.empty()) return;
  Back* b = nullptr;
  for (Back& x : g_back)
    if (!x.used) {
      b = &x;
      break;
    }
  D3D11_BUFFER_DESC d{};
  args->GetDesc(&d);
  if (!b || !d.ByteWidth || d.ByteWidth > (16u << 20)) {
    c_noCopy.fetch_add(1);
    if (g_leverRt) Kill("a read-back could not be made");  // the lever leaves nothing out unread
    return;
  }
  if (b->st && b->bytes != d.ByteWidth) b->st->Release(), b->st = nullptr;
  if (!b->st) {
    ID3D11Device* dev = nullptr;
    c->GetDevice(&dev);
    const D3D11_BUFFER_DESC s{d.ByteWidth, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    if (dev) {
      if (FAILED(dev->CreateBuffer(&s, nullptr, &b->st))) b->st = nullptr;
      dev->Release();
    }
    b->bytes = d.ByteWidth;
  }
  if (!b->st) {
    c_noCopy.fetch_add(1);
    if (g_leverRt) Kill("a read-back could not be made");
    return;
  }
  c->CopyResource(b->st, args);
  b->buckets.clear();
  for (uint32_t p : places) b->buckets.push_back(l.Bucket(p));
  b->places.swap(places), b->used = true, b->waits = 0;
}
// A copy that is not there after so many frames. DCS cannot get that far ahead of the GPU: each of its frames ends in a Present and in the VR runtime's own
// frame, and both wait when the GPU is a few frames behind. (A test without such a wait did, on a loaded PC: 2026-12-22.)
constexpr int kLostFrames = 240;
HRESULT MapBack(ID3D11DeviceContext* c, ID3D11Buffer* b, D3D11_MAPPED_SUBRESOURCE* m) { return c->Map(b, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, m); }
HRESULT (*g_mapBack)(ID3D11DeviceContext*, ID3D11Buffer*, D3D11_MAPPED_SUBRESOURCE*) = &MapBack;  // the tests put their own in
void Poll(ID3D11DeviceContext* c) {
  for (Back& b : g_back) {
    if (!b.used) continue;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = g_mapBack(c, b.st, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING && ++b.waits < kLostFrames) continue;
    b.used = false;
    if (FAILED(hr)) {
      c_lost.fetch_add(1);
      if (g_leverRt) {
        char why[120];
        snprintf(why, sizeof(why), hr == DXGI_ERROR_WAS_STILL_DRAWING ? "a read-back was lost: the GPU had not made it after %d frames" : "a read-back was lost: Map failed after %d frames, %08lx", b.waits, static_cast<unsigned long>(hr));
        Kill(why);
      }
      continue;
    }
    if (const char* why = Judge(b.places, b.buckets, static_cast<const uint32_t*>(m.pData), b.bytes / 4)) Kill(why);
    c->Unmap(b.st, 0);
    c_read.fetch_add(1), c_places.fetch_add(b.places.size());
  }
}

// ---------------------------------------------------------------------------
// The item hook's part (terrain_slots.h Observer, the only one that may leave `next` out)
// ---------------------------------------------------------------------------
void Draw(Call& c, MatFn next, void* mat, void* item, void* ctx, void* rend, bool moved) {
  struct In {
    bool& b;
    In(bool& x) : b(x) { b = true; }
    ~In() { b = false; }
  } in(c.inItem);
  if (!c.seen) return next(mat, item, ctx, rend);
  thold::Frame& f = thold::g_f;
  thold::Shot s;
  s.tok = static_cast<uint32_t>(f.tok.size()), s.cb = static_cast<uint32_t>(f.cb.size());
  g_shot = &s;
  next(mat, item, ctx, rend);
  g_shot = nullptr;
  s.nTok = static_cast<uint32_t>(f.tok.size()) - s.tok, s.nCb = static_cast<uint32_t>(f.cb.size()) - s.cb;
  c.seen->push_back(Seen{mat, item, false, moved, static_cast<int32_t>(f.shot.size())});
  f.shot.push_back(s);
}
// The lever records: the type DCS's table has at each place of this item's levels, for the places its list will call empty.
__declspec(noinline) void Learn(Call& c, const void* item, const void* ctx) {
  if (c.learn && !c.learnPass) c.learnPass = PassRaw(ctx, c.p) ? 1 : -1, c.learn = c.learnPass > 0;  // never leaves anything out: c.leave stays 0
  if (!c.learn || g_typeLearn.empty() || ctx != c.p.ctx) return;
  __try {
    const int32_t v = Rd<int32_t>(item, 0x108 + static_cast<size_t>(c.p.tech) * 4);
    if (v < 0 || static_cast<size_t>(v) >= c.p.rows) return;
    const uint8_t* e = c.p.table + static_cast<size_t>(v) * 48;
    for (int lod = 0; lod < 2; ++lod, e += 16) {
      const uint32_t type = Rd<uint32_t>(e, 0), place = Rd<uint32_t>(e, 12);
      if (type >= 1u << 24 || !(c.p.loaded[type >> 5] >> (type & 31) & 1) || place % eilist::List::kStep || place / eilist::List::kStep >= g_typeLearn.size()) continue;
      uint32_t& was = g_typeLearn[place / eilist::List::kStep];
      was = !was || was == type + 1 ? type + 1 : ~0u;
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_readFault = true;
  }
}
void Item(MatFn next, int cls, void* mat, void* item, void* ctx, void* rend) {
  Call* c = OnRt() ? g_call : nullptr;
  if (!c) return next(mat, item, ctx, rend);
  if (c->learn && cls == 1) Learn(*c, item, ctx);
  if (c->leave && g_leverRt && (!g_chainOk.load(std::memory_order_relaxed) || g_chainSerial != c->serial)) c->leave = 0;  // another chain since the call began
  if (c->leave && g_leverRt && g_readFault.load(std::memory_order_relaxed)) Kill("a read failed");
  if (c->leave && cls == 1 && !g_dead.load(std::memory_order_relaxed) && !eiguard::g_brokeOff.load(std::memory_order_relaxed)) {
    if (c->leave == 1) c->leave = PassRaw(ctx, c->p) ? 2 : 0, c->walk.view = static_cast<const uint8_t*>(rend);
    else if (rend != c->walk.view) c->walk.view = nullptr;  // another view in one loop: nothing is known of the next item
    Found f;
    const int r = c->leave ? LookFault(c->p, *g_list.load(std::memory_order_relaxed), mat, item, ctx, c->walk, f) : kNumber;
    ++g_acc.why[r];
    if (r == kFault) Kill("a read failed");
    if (r == kGo && g_leverRt && g_readFault.load(std::memory_order_relaxed)) Kill("a read failed");
    if (r == kGo && !Ask(f)) Kill("a texture request failed");  // and this item is DCS's, as every one after it (Codex review 2026-12-21)
    else if (r == kGo) {
      c->view = f.view, g_acc.view += f.view;
      ++g_acc.items, ++g_acc.skipped, g_acc.reqs += static_cast<uint64_t>(f.n);
      if (c->places) c->places->insert(c->places->end(), f.place, f.place + f.places);
      if (c->seen) c->at = c->seen->size(), c->seen->push_back(Seen{mat, item, true, false, -1, f.places, {f.place[0], f.place[1]}}), thold::TakeInputs(ctx, c->in);
      c->mat = mat, c->item = item, c->ctx = ctx, c->rend = rend, c->next = next;
      return;
    }
  }
  ++g_acc.items;  // its Apply takes the place of the one left out before it; one that applies nothing leaves that one's state, as in DCS
  if (c->learn && cls == 1) {  // the lever records: the oracle groups this item's draws as its own slot hook would (that slot is the lever's)
    eolive::ItemAround([&] { return Draw(*c, next, mat, item, ctx, rend, false), uint64_t{0}; });
    return;
  }
  Draw(*c, next, mat, item, ctx, rend, false);
}
// One render call of DCS with items left out (control: as DCS does it).
void Leaving(TerrFn next, void* self, int shading, void* ctx, uint32_t flags, std::vector<Seen>* seen, std::vector<uint32_t>* places, Pass* pass, bool control = false) {
  Call c;
  c.leave = !control;
  c.serial = g_chainSerial;
  c.walk.self = static_cast<const uint8_t*>(self), c.walk.shading = shading;
  if (c.leave && !Levels(c.walk.self, &c.walk.levels)) c.leave = 0, ++g_acc.why[kNumber];
  c.seen = seen, c.places = places;
  g_call = &c;
  next(self, shading, ctx, flags);
  if (const MatFn late = c.next) {  // the last thing applied would have been an item left out: what that call leaves bound is made by the call itself
    bool moved = false;
    if (seen) {
      uint32_t in[thold::kInWords] = {};
      moved = !thold::TakeInputs(c.ctx, in) || memcmp(in, c.in, sizeof(in));
    }
    ++g_acc.late, --g_acc.skipped, g_acc.view -= c.view;
    Draw(c, late, c.mat, c.item, c.ctx, c.rend, moved);
    if (seen) (*seen)[c.at] = seen->back(), seen->pop_back();  // items that applied nothing may stand behind it
  }
  g_call = nullptr;
  *pass = c.p;
}

// ---------------------------------------------------------------------------
// The check: one render call twice in one frame
// ---------------------------------------------------------------------------
const char* const kFixedNames[] = {"VS", "HS", "DS", "GS", "PS", "blend", "blendfactor", "blendfactor", "samplemask", "depthstencil", "stencilref", "raster", "layout", "topology", "ib", "ib format"};
struct End {  // what the context holds after a call
  uint64_t fixed[24] = {};
  std::vector<uint64_t> slots;
};
template <typename T>
uint64_t Id(T* p) {
  if (p) p->Release();
  return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p));
}
void TakeEnd(ID3D11DeviceContext* c, End& e) {
  int n = 0;
  ID3D11VertexShader* vs = nullptr;
  ID3D11HullShader* hs = nullptr;
  ID3D11DomainShader* ds = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  c->VSGetShader(&vs, nullptr, nullptr), c->HSGetShader(&hs, nullptr, nullptr), c->DSGetShader(&ds, nullptr, nullptr);
  c->GSGetShader(&gs, nullptr, nullptr), c->PSGetShader(&ps, nullptr, nullptr);
  e.fixed[n++] = Id(vs), e.fixed[n++] = Id(hs), e.fixed[n++] = Id(ds), e.fixed[n++] = Id(gs), e.fixed[n++] = Id(ps);
  ID3D11BlendState* bs = nullptr;
  float bf[4] = {};
  UINT mask = 0, ref = 0;
  c->OMGetBlendState(&bs, bf, &mask);
  e.fixed[n++] = Id(bs), e.fixed[n++] = Rd<uint64_t>(bf, 0), e.fixed[n++] = Rd<uint64_t>(bf, 8), e.fixed[n++] = mask;
  ID3D11DepthStencilState* dss = nullptr;
  c->OMGetDepthStencilState(&dss, &ref);
  e.fixed[n++] = Id(dss), e.fixed[n++] = ref;
  ID3D11RasterizerState* rs = nullptr;
  c->RSGetState(&rs);
  e.fixed[n++] = Id(rs);
  ID3D11InputLayout* il = nullptr;
  c->IAGetInputLayout(&il);
  e.fixed[n++] = Id(il);
  D3D11_PRIMITIVE_TOPOLOGY tp = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  c->IAGetPrimitiveTopology(&tp);
  e.fixed[n++] = static_cast<uint64_t>(tp);
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT fm = DXGI_FORMAT_UNKNOWN;
  UINT off = 0;
  c->IAGetIndexBuffer(&ib, &fm, &off);
  e.fixed[n++] = Id(ib), e.fixed[n++] = static_cast<uint64_t>(fm) << 32 | off;
  ID3D11Buffer* b[32] = {};
  UINT st[32] = {}, of[32] = {};
  c->IAGetVertexBuffers(0, 32, b, st, of);
  e.slots.clear();
  for (auto* x : b) e.slots.push_back(Id(x));
  auto stage = [&](auto cb, auto sm, auto sr) {
    ID3D11Buffer* k[14] = {};
    ID3D11SamplerState* s[16] = {};
    ID3D11ShaderResourceView* v[128] = {};
    (c->*cb)(0, 14, k), (c->*sm)(0, 16, s), (c->*sr)(0, 128, v);
    for (auto* x : k) e.slots.push_back(Id(x));
    for (auto* x : s) e.slots.push_back(Id(x));
    for (auto* x : v) e.slots.push_back(Id(x));
  };
  using C = ID3D11DeviceContext;
  stage(&C::VSGetConstantBuffers, &C::VSGetSamplers, &C::VSGetShaderResources);
  stage(&C::HSGetConstantBuffers, &C::HSGetSamplers, &C::HSGetShaderResources);
  stage(&C::DSGetConstantBuffers, &C::DSGetSamplers, &C::DSGetShaderResources);
  stage(&C::GSGetConstantBuffers, &C::GSGetSamplers, &C::GSGetShaderResources);
  stage(&C::PSGetConstantBuffers, &C::PSGetSamplers, &C::PSGetShaderResources);
}
// The names of what differs, for the log.
std::string EndNames(const End& a, const End& b) {
  std::string s;
  int more = 0;
  auto add = [&](const std::string& n) {
    if (s.size() > 160) ++more;
    else s += (s.empty() ? "" : ",") + n;
  };
  for (size_t i = 0; i < std::size(kFixedNames); ++i)
    if (a.fixed[i] != b.fixed[i]) add(kFixedNames[i]);
  for (size_t i = 0; i < a.slots.size(); ++i) {
    if (a.slots[i] == b.slots[i]) continue;
    if (i < 32) {
      add("vb" + std::to_string(i));
      continue;
    }
    const size_t k = (i - 32) % 158;
    const std::string st = kFixedNames[(i - 32) / 158];
    add(st + (k < 14 ? "b" + std::to_string(k) : k < 30 ? "s" + std::to_string(k - 14) : "t" + std::to_string(k - 30)));
  }
  return s.empty() ? "-" : more ? s + ",+" + std::to_string(more) : s;
}
// The places the item's draws read, in order: DCS's own call against what it was judged by. The renderer's offset is the table's word +0xc.
// Each of them an indirect draw from the pass's own argument buffer, the one the places are offsets in (Codex review 2026-12-21: an offset alone could be one of another buffer).
bool SamePlaces(const thold::Frame& f, const thold::Shot& s, const Seen& left, const void* args) {
  int n = 0;
  bool ind = false;
  uint64_t buf = 0;
  for (uint32_t k = 0; k < s.nTok; ++k) {
    const thold::Tok& t = f.tok[s.tok + k];
    if (t.tag == thold::Tag(thold::kTDraw)) ind = t.v != 0, buf = 0;
    else if (t.tag == thold::Tag(thold::kTArg, 0, 3)) buf = t.v;
    else if (t.tag == thold::Tag(thold::kTArg, 0, 4)) {
      if (n >= left.places || t.v != left.place[n] || !ind || !args || buf != reinterpret_cast<uintptr_t>(args)) return false;
      ++n;
    }
  }
  return n == left.places;
}
struct At {  // where two makings of a call differ: the item, and its command or its constant buffer (by number in the item)
  size_t item;
  bool cb;
  uint32_t k;
};
struct Diff {
  uint64_t both = 0, left = 0, moved = 0, tokens = 0, cbytes = 0, diff = 0, blind = 0, order = 0;
  std::string first;
  std::vector<At> at;  // the first few
  void Mark(size_t item, bool cb, uint32_t k) {
    if (at.size() < 3) at.push_back({item, cb, k});
  }
  void Note(const std::string& s) {
    if (first.empty()) first = s;
  }
};
// `a`: as DCS does it, `b`: with items left out. Every item drawn in both has the same commands; the others are the ones left out.
Diff CompareCalls(const thold::Frame& fa, const std::vector<Seen>& a, const thold::Frame& fb, const std::vector<Seen>& b, const void* args) {
  Diff d;
  if (a.size() != b.size()) ++d.order, d.Note("another number of items");
  for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
    if (a[i].mat != b[i].mat || a[i].item != b[i].item || a[i].left) {
      ++d.order, d.Note("another item in the list");
      break;
    }
    if (b[i].left) {
      ++d.left;
      const thold::Shot& x = fa.shot[a[i].shot];
      if (!x.Whole()) ++d.blind, d.Note("an item left out");
      else if (!SamePlaces(fa, x, b[i], args)) ++d.diff, d.Note("the places of an item left out");
      continue;
    }
    ++d.both;
    const thold::Shot &x = fa.shot[a[i].shot], &y = fb.shot[b[i].shot];
    if (!x.applies && !x.draws && !y.applies && !y.draws && !x.fault && !y.fault) continue;  // DCS's call drew nothing
    if (!x.Whole() || !y.Whole()) {
      ++d.blind;
      d.Note(x.unsup || y.unsup ? "unsupported" : "incomplete");
      continue;
    }
    bool same = x.applies == y.applies && x.draws == y.draws && x.nTok == y.nTok && x.nCb == y.nCb;
    if (!same) d.Note("another number of commands");
    for (uint32_t k = 0; same && k < x.nTok; ++k) {
      const thold::Tok &p = fa.tok[x.tok + k], &q = fb.tok[y.tok + k];
      ++d.tokens;
      if (p.tag != q.tag || p.v != q.v) same = false, d.Note(thold::TokName(p.tag)), d.Mark(i, false, k);
    }
    d.moved += b[i].moved;
    for (uint32_t k = 0; same && !b[i].moved && k < x.nCb; ++k) {
      const thold::CbShot &p = fa.cb[x.cb + k], &q = fb.cb[y.cb + k];
      d.cbytes += p.size;
      if (p.size != q.size || p.stage != q.stage || p.reg != q.reg || memcmp(&fa.blob[p.off], &fb.blob[q.off], p.size))
        same = false, d.Note(thold::Where("constants", p.stage, p.reg, 'b')), d.Mark(i, true, k);
    }
    d.diff += !same;
  }
  return d;
}
struct Target {
  ID3D11Resource* res = nullptr;
  UINT sub = 0;
  D3D11_TEXTURE2D_DESC desc{}, seen{};  // seen: the texture as it is, before anything is refused
  ID3D11Texture2D* before = nullptr;
  ID3D11Texture2D* st[3] = {};  // 0 with items left out, 1 as DCS does it, 2 the same once more (made only when it is needed)
};
void Free(Target& t) {
  if (t.before) t.before->Release();
  for (auto* s : t.st)
    if (s) s->Release();
  if (t.res) t.res->Release();
  t = Target{};
}
bool Make(ID3D11Device* dev, ID3D11View* view, bool depth, Target& t) {
  view->GetResource(&t.res);
  ID3D11Texture2D* tex = nullptr;
  if (!t.res || FAILED(t.res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex)))) return false;
  D3D11_TEXTURE2D_DESC td;
  tex->GetDesc(&td);
  tex->Release();
  t.seen = td;
  UINT mip = 0, slice = 0;
  if (depth) {
    D3D11_DEPTH_STENCIL_VIEW_DESC vd;
    static_cast<ID3D11DepthStencilView*>(view)->GetDesc(&vd);
    if (vd.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2D) mip = vd.Texture2D.MipSlice;
    else if (vd.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2DARRAY && vd.Texture2DArray.ArraySize == 1) mip = vd.Texture2DArray.MipSlice, slice = vd.Texture2DArray.FirstArraySlice;
    else return false;
  } else {
    D3D11_RENDER_TARGET_VIEW_DESC vd;
    static_cast<ID3D11RenderTargetView*>(view)->GetDesc(&vd);
    if (vd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D) mip = vd.Texture2D.MipSlice;
    else if (vd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY && vd.Texture2DArray.ArraySize == 1) mip = vd.Texture2DArray.MipSlice, slice = vd.Texture2DArray.FirstArraySlice;
    else return false;
  }
  if (td.SampleDesc.Count != 1 || !gbverify::TexelBytes(td.Format)) return false;
  t.sub = D3D11CalcSubresource(mip, slice, td.MipLevels), t.desc = td;
  t.desc.Width = (std::max)(1u, td.Width >> mip), t.desc.Height = (std::max)(1u, td.Height >> mip);
  t.desc.MipLevels = t.desc.ArraySize = 1, t.desc.MiscFlags = t.desc.CPUAccessFlags = 0, t.desc.Usage = D3D11_USAGE_DEFAULT;
  if (FAILED(dev->CreateTexture2D(&t.desc, nullptr, &t.before))) return false;
  D3D11_TEXTURE2D_DESC sd = t.desc;
  sd.Usage = D3D11_USAGE_STAGING, sd.BindFlags = 0, sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  for (int i = 0; i < 2; ++i)
    if (FAILED(dev->CreateTexture2D(&sd, nullptr, &t.st[i]))) return false;
  return true;
}
bool MakeThird(ID3D11DeviceContext* c, std::vector<Target>& tg) {
  ID3D11Device* dev = nullptr;
  c->GetDevice(&dev);
  bool ok = dev != nullptr;
  for (Target& t : tg) {
    D3D11_TEXTURE2D_DESC sd{};
    if (ok) t.st[0]->GetDesc(&sd), ok = SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, &t.st[2]));
  }
  if (dev) dev->Release();
  return ok;
}
// Rows that differ; ~0: could not be read. The 24 unused bits beside a 32-bit depth with stencil do not count.
uint64_t RowsOther(ID3D11DeviceContext* c, const Target& t, uint64_t* bytes, int with = 0) {  // st[with] against st[1]
  const UINT texel = gbverify::TexelBytes(t.desc.Format);
  const bool x24 = t.desc.Format >= DXGI_FORMAT_R32G8X24_TYPELESS && t.desc.Format <= DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
  D3D11_MAPPED_SUBRESOURCE m[2] = {};
  if (!texel || FAILED(c->Map(t.st[with], 0, D3D11_MAP_READ, 0, &m[0]))) return ~0ull;
  if (FAILED(c->Map(t.st[1], 0, D3D11_MAP_READ, 0, &m[1]))) {
    c->Unmap(t.st[with], 0);
    return ~0ull;
  }
  const size_t row = static_cast<size_t>(t.desc.Width) * texel;
  uint64_t n = 0;
  for (UINT y = 0; y < t.desc.Height; ++y) {
    const uint8_t* p = static_cast<const uint8_t*>(m[0].pData) + static_cast<size_t>(y) * m[0].RowPitch;
    const uint8_t* q = static_cast<const uint8_t*>(m[1].pData) + static_cast<size_t>(y) * m[1].RowPitch;
    bool other = memcmp(p, q, row) != 0;
    if (other && x24) {
      other = false;
      for (size_t i = 0; i < row && !other; i += 8) other = (Rd<uint64_t>(p, i) ^ Rd<uint64_t>(q, i)) << 24 != 0;
    }
    n += other;
  }
  *bytes += row * t.desc.Height;
  c->Unmap(t.st[with], 0), c->Unmap(t.st[1], 0);
  return n;
}
inline const char* PassName() {
  const int p = g_passIx.load(std::memory_order_relaxed);
  return p >= 0 && p < rtm::kPassN ? rtm::kPassName[p] : "other";
}
// The texture views bound while a checked call runs are held until it is judged: only so may they be looked at behind it (DCS lets go of a view when it
// takes over a finished load), and no new view gets the address of an old one meanwhile. A view is taken from the context, right behind the Apply that bound it.
std::unordered_set<ID3D11ShaderResourceView*> g_held;
bool g_holding = false;
void HoldViews(size_t from) {
  if (!g_holding || !g_ctx) return;
  using C = ID3D11DeviceContext;
  static constexpr decltype(&C::PSGetShaderResources) kGet[] = {&C::VSGetShaderResources, &C::GSGetShaderResources, &C::HSGetShaderResources, &C::DSGetShaderResources, &C::PSGetShaderResources, &C::CSGetShaderResources};
  static_assert(std::size(kGet) == fxapply::kStages);  // in the order of the tags
  for (size_t i = from; i < thold::g_f.tok.size(); ++i) {
    const thold::Tok& t = thold::g_f.tok[i];
    if (t.tag >> 24 != thold::kTSrv || !t.v || g_held.count(reinterpret_cast<ID3D11ShaderResourceView*>(t.v))) continue;
    ID3D11ShaderResourceView* v = nullptr;
    (g_ctx->*kGet[t.tag >> 16 & 0xff])(t.tag & 0xffff, 1, &v);
    if (v && !g_held.insert(v).second) v->Release();
  }
}
void LetGo() {
  for (auto* v : g_held) v->Release();
  g_held.clear(), g_holding = false;
}
std::string ViewSays(uint64_t p) {
  char b[160];
  auto* v = reinterpret_cast<ID3D11ShaderResourceView*>(p);
  if (!p || !g_held.count(v)) return snprintf(b, sizeof(b), "%llx", U(p)), b;
  D3D11_SHADER_RESOURCE_VIEW_DESC d;
  v->GetDesc(&d);
  ID3D11Resource* r = nullptr;
  ID3D11Texture2D* t = nullptr;
  v->GetResource(&r);
  if (r) r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t));
  if (t) {
    D3D11_TEXTURE2D_DESC x;
    t->GetDesc(&x);
    const bool one = d.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D;
    snprintf(b, sizeof(b), "%llx(texture %p %ux%u mips=%u format=%d view from mip %d)", U(p), static_cast<void*>(r), x.Width, x.Height, x.MipLevels, static_cast<int>(x.Format), one ? static_cast<int>(d.Texture2D.MostDetailedMip) : -1);
    t->Release();
  } else {
    snprintf(b, sizeof(b), "%llx(dimension %d)", U(p), static_cast<int>(d.ViewDimension));
  }
  if (r) r->Release();
  return b;
}
struct Making {  // one making of a render call
  bool made = false, dcs = false;  // dcs: nothing left out
  thold::Frame f;
  std::vector<Seen> seen;
  End end;
  uint64_t other = 0;  // passes by items of other classes
  Acc did;
};
// Two makings of a call against each other.
struct Versus {
  Diff d;
  uint64_t rows = 0, bytes = 0, blind = 0, slots = 0;
  bool fixed = false;
  bool Differs() const { return d.diff || d.order || rows || fixed || (g_leverRt && (slots || d.moved)); }  // slots, moved: the measurement only counts them
  bool Blind() const { return d.blind || blind; }
  std::string Says(const Making& a, const Making& b) const {
    char s[420];
    snprintf(s, sizeof(s), "diff=%llu order=%llu blind=%llu rows_other=%llu moved=%llu end=%s first=%s", U(d.diff), U(d.order), U(d.blind + blind), U(rows), U(d.moved), EndNames(a.end, b.end).c_str(), d.first.empty() ? "-" : d.first.c_str());
    return s;
  }
};
Versus Against(ID3D11DeviceContext* c, const Making& stock, const Making& x, const std::vector<Target>& tg, int image, const void* args) {
  Versus v;
  v.d = CompareCalls(stock.f, stock.seen, x.f, x.seen, args);
  if (stock.other != x.other) ++v.d.order, v.d.Note("another number of passes by items of other classes");
  for (const Target& t : tg) {
    const uint64_t n = RowsOther(c, t, &v.bytes, image);
    if (n == ~0ull) ++v.blind;
    else v.rows += n;
  }
  for (size_t i = 0; i < stock.end.slots.size(); ++i) v.slots += stock.end.slots[i] != x.end.slots[i];
  v.fixed = memcmp(stock.end.fixed, x.end.fixed, sizeof(x.end.fixed)) != 0;
  return v;
}
// What a making has at a place that differed in another two.
std::string ValueAt(const Making& m, const At& at, uint32_t tag, size_t word) {
  if (!m.made) return "not made";
  if (at.item >= m.seen.size()) return "no item";
  if (m.seen[at.item].left) return "left out";
  const thold::Shot& s = m.f.shot[m.seen[at.item].shot];
  char b[40] = "-";
  if (at.cb) {
    if (at.k >= s.nCb) return b;
    const thold::CbShot& q = m.f.cb[s.cb + at.k];
    uint32_t w = 0;
    if (word * 4 + 4 > q.size) return b;
    memcpy(&w, &m.f.blob[q.off + word * 4], 4);
    snprintf(b, sizeof(b), "%08x", w);
    return b;
  }
  if (at.k >= s.nTok || m.f.tok[s.tok + at.k].tag != tag) return b;
  const uint64_t v = m.f.tok[s.tok + at.k].v;
  if (tag >> 24 == thold::kTSrv) return ViewSays(v);
  snprintf(b, sizeof(b), "%llx", U(v));
  return b;
}
// The first places where `a` and `b` differ, with what each making of the call had there, in their order (Check).
void SayPlaces(const Diff& d, const Making& a, const Making& b, const Making (&m)[5], const Site& at) {
  for (const At& x : d.at) {
    const Seen& s = a.seen[x.item];
    const thold::Shot &p = a.f.shot[s.shot], &q = b.f.shot[b.seen[x.item].shot];
    uint32_t tag = 0;
    size_t word = 0;
    std::string what;
    if (x.cb) {
      const thold::CbShot &u = a.f.cb[p.cb + x.k], &v = b.f.cb[q.cb + x.k];
      while (word * 4 + 4 <= (std::min)(u.size, v.size) && !memcmp(&a.f.blob[u.off + word * 4], &b.f.blob[v.off + word * 4], 4)) ++word;
      what = thold::Where("constants", u.stage, u.reg, 'b') + "[" + std::to_string(word) + "]";
    } else {
      tag = a.f.tok[p.tok + x.k].tag, what = thold::TokName(tag);
    }
    std::string all;
    for (const Making& y : m)
      if (y.made) all += (all.empty() ? "" : "; ") + std::string(y.dcs ? "dcs " : "left_out ") + ValueAt(y, x, tag, word);
    Say("differs call=%d item=%zu material=%p object=%p at=%s in order: %s", static_cast<int>(&at - g_site), x.item, s.mat, s.item, what.c_str(), all.c_str());
  }
}
enum Made : int {
  kNotMade,   // the targets cannot be compared: the call was not made
  kJudged,    // equal, or the lever has ended
  kMoved,     // it differed, but DCS's own two calls did too, or it did not differ again: no verdict, asked again
  kUnread,    // DCS's own call cannot be read
};
// One verdict on one render call. It is made with items left out, then as DCS does it: equal, and it is through. If they differ, it is made three times more in the
// same frame: DCS's, with items left out, DCS's. Each of the first two starts from what a call of DCS's left behind (the very first of DCS's starts from what the
// lever's left, which a fault of the lever changes), and the one with items left out stands between two of DCS's. DCS streams textures on threads of its own, and its view getter takes over a load that has
// finished whenever an item is drawn (0x49ca0): the same call made twice then binds another view the second time, with nothing left out too (round 20261222-1052: one
// view of one item in 69 calls). So a difference is the lever's only when DCS's own two calls are equal in everything and the one between them is not. All else is no verdict.
// The first making is the one that starts from what the frame really had before the call; a difference in that one alone never passes either.
// The control: DCS's call twice; a difference there is asked again as well.
Made Check(TerrFn next, void* self, int shading, void* ctx, uint32_t flags, Site& at) {
  ID3D11DeviceContext* c = g_ctx;
  if (!c) return kNotMade;
  ID3D11Device* dev = nullptr;
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  c->GetDevice(&dev);
  c->OMGetRenderTargets(8, rtv, &dsv);
  std::vector<Target> tg;
  const bool deep = dsv != nullptr;
  bool ok = dev != nullptr;
  if (dsv) tg.emplace_back(), ok = ok && Make(dev, dsv, true, tg.back());
  for (auto* v : rtv)
    if (v) tg.emplace_back(), ok = ok && Make(dev, v, false, tg.back());
  for (auto* v : rtv)
    if (v) v->Release();
  if (dsv) dsv->Release();
  if (dev) dev->Release();
  const bool control = g_checkRound < 0;
  if (!ok || tg.empty()) {
    if (tg.empty()) Say("targets that cannot be compared: none bound");
    for (const Target& t : tg)
      if (!t.st[1]) Say("targets that cannot be compared: depth=%d format=%d samples=%u size=%ux%u slices=%u", &t == &tg[0] && deep, t.seen.Format, t.seen.SampleDesc.Count, t.seen.Width, t.seen.Height, t.seen.ArraySize);
    for (Target& t : tg) Free(t);
    return kNotMade;
  }
  const unsigned long long depthId = deep ? static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(tg[0].res)) : 0;  // which view or cascade this call fills
  const UINT depthSub = deep ? tg[0].sub : 0;
  for (Target& t : tg) c->CopySubresourceRegion(t.before, 0, 0, 0, 0, t.res, t.sub, nullptr);
  auto keep = [&](int image) {
    for (Target& t : tg) c->CopySubresourceRegion(t.st[image], 0, 0, 0, 0, t.res, t.sub, nullptr);
  };
  auto restore = [&] {
    for (Target& t : tg) c->CopySubresourceRegion(t.res, t.sub, 0, 0, 0, t.before, 0, nullptr);
  };
  Making m[5];
  Pass pass;
  uint64_t nPlaces = 0;
  auto left = [&](Making& x) {  // with items left out; the control: as DCS does it
    std::vector<uint32_t> places;
    Pass p;
    g_acc = Acc{}, thold::g_f = thold::Frame{};
    Leaving(next, self, shading, ctx, flags, &x.seen, &places, &p, control);
    x.did = g_acc, x.other = g_acc.other, x.made = true, x.dcs = control;
    TakeEnd(c, x.end);
    x.f = std::move(thold::g_f), thold::g_f = thold::Frame{};
    keep(0);
    if (p.args) pass = p;
    nPlaces = places.size();
    return places;
  };
  auto stock = [&](Making& x, int image) {
    Call k;
    k.seen = &x.seen;
    g_acc.other = 0, thold::g_f = thold::Frame{};
    g_call = &k;
    next(self, shading, ctx, flags);  // the last one is what the frame keeps
    g_call = nullptr;
    x.other = g_acc.other, x.made = x.dcs = true;
    TakeEnd(c, x.end);
    x.f = std::move(thold::g_f), thold::g_f = thold::Frame{};
    keep(image);
  };
  g_holding = true;
  const uint64_t serial = g_chainSerial;
  std::vector<uint32_t> places = left(m[0]);
  restore(), stock(m[1], 1);
  if (pass.args) CopyBack(c, pass.args, places, *g_list.load());
  const uint64_t firstPlaces = nPlaces;
  Versus v = Against(c, m[1], m[0], tg, 0, pass.args);
  const Making *judged = &m[0], *by = &m[1];
  Made made = kJudged;
  const char* why = nullptr;
  if (v.Differs() || v.Blind()) {
    const Versus first = v;
    Versus dcs;
    if (control) {
      made = first.Differs() ? kMoved : kUnread, why = "DCS's own call made twice differs";
    } else if (g_chainSerial != serial) {  // the proof the first making had is gone: it cannot be made again as it was
      made = kMoved, why = "a chain started inside the call";
    } else if (!MakeThird(c, tg)) {
      made = kMoved, why = "no room for another copy of the targets";
    } else {
      restore(), stock(m[2], 1);
      restore(), places = left(m[3]);
      restore(), stock(m[4], 2);
      if (pass.args) CopyBack(c, pass.args, places, *g_list.load());
      dcs = Against(c, m[2], m[4], tg, 2, pass.args);
      v = Against(c, m[2], m[3], tg, 0, pass.args), judged = &m[3], by = &m[2];
      if (dcs.Differs()) made = kMoved, why = "DCS's own two calls differ";
      else if (v.Differs()) made = kJudged;  // the end
      else if (dcs.Blind()) made = kUnread;
      else if (!v.Blind()) made = kMoved, why = "it did not differ again beside DCS's own two equal calls";
    }
    if (made == kUnread) why = "DCS's own call cannot be read whole";
    if (made != kJudged) {
      Say("not judged phase=%d round=%d call=%d pass=%s nth=%d shading=%d try=%d of %d: %s; left out against dcs: %s", g_phase.load(), g_checkRound, static_cast<int>(&at - g_site), PassName(), at.nth, shading, at.unsettled + 1, kUnsettled, why,
          first.Says(m[1], m[0]).c_str());
      if (m[4].made) Say("not judged call=%d dcs against dcs: %s; left out again against dcs: %s", static_cast<int>(&at - g_site), dcs.Says(m[2], m[4]).c_str(), v.Says(m[2], m[3]).c_str());
    }
    SayPlaces(first.d, m[1], m[0], m, at);
    if (first.d.at.empty()) SayPlaces(dcs.d, m[2], m[4], m, at);
  }
  if (made == kJudged)
    Say("%s phase=%d round=%d call=%d pass=%s nth=%d depth=%llx:%u shading=%d items=%zu left_out=%llu late=%llu cut=%llu moved=%llu both=%llu places=%llu tokens=%llu cbytes=%llu diff=%llu order=%llu blind=%llu "
        "targets=%zu size=%ux%u bytes=%llu rows_other=%llu targets_blind=%llu end_fixed=%d end_slots=%llu end=%s other=%llu refused=%llu/%llu/%llu/%llu/%llu/%llu/%llu first=%s",
        control ? "control" : "check", g_phase.load(), g_checkRound, static_cast<int>(&at - g_site), PassName(), at.nth, depthId, depthSub, shading, by->seen.size(), U(v.d.left), U(judged->did.late), U(judged->did.cut), U(v.d.moved), U(v.d.both),
        U(judged == &m[0] ? firstPlaces : nPlaces), U(v.d.tokens), U(v.d.cbytes), U(v.d.diff), U(v.d.order), U(v.d.blind), tg.size(), tg[0].desc.Width, tg[0].desc.Height, U(v.bytes), U(v.rows), U(v.blind), v.fixed ? 1 : 0, U(v.slots),
        EndNames(by->end, judged->end).c_str(), U(by->other), U(judged->did.why[kPlace]), U(judged->did.why[kIdle]), U(judged->did.why[kNumber]), U(judged->did.why[kShader]), U(judged->did.why[kTexture]), U(judged->did.why[kSwap]),
        U(judged->did.why[kBehind]), v.d.first.empty() ? "-" : v.d.first.c_str());
  if (made == kJudged && !control) {
    g_checkLeft += v.d.left, g_checkTokens += v.d.tokens, ++g_checkMade;
    if (v.d.diff || v.d.order) Kill("the check: another command, binding or constant");
    if (v.rows) Kill("the check: another image");
    if (v.fixed) Kill("the check: another state at the end of a call");
    if (v.Blind()) Kill("the check could not read everything");
    if (g_leverRt && v.slots) Kill("the check: other slots at the end of a call");       // counted only by the measurement; 0 in every check flown
    if (g_leverRt && v.d.moved) Kill("the check: a late item whose inputs had moved");  // its constants are not compared
  }
  LetGo();
  for (Target& t : tg) Free(t);
  thold::g_f = thold::Frame{};
  g_acc = Acc{};
  return made;
}
// A call without a verdict. True: it is asked again; false: it is done with, and nothing is left out in it with this list (the measurement ends).
bool NotJudged(Site& at, Made made) {
  if (made == kMoved) {
    ++g_checkAgain;
    if (++at.unsettled < kUnsettled) {
      at.again = g_frame + 2 * static_cast<uint64_t>(g_checkEvery.load(std::memory_order_relaxed));
      return true;
    }
    if (!g_leverRt) Kill("the check cannot judge: DCS's own call made twice differs");
    at.shaky = at.shaky || g_checkRound < 0;
  } else if (!g_leverRt) {
    Kill("the check could not read everything");
  }
  at.out = true, at.compared = at.comparedView = false;
  if (g_dead.load()) return false;
  Say("call=%d pass=%s nth=%d shading=%d is not used with this list, all its items are DCS's: %s (tries %d)", static_cast<int>(&at - g_site), PassName(), at.nth, at.shading,
      made == kMoved ? "it could not be judged, DCS did not stand still for it" : made == kUnread ? "DCS's own call cannot be read whole" : "its targets cannot be compared", at.unsettled);
  return false;
}

// ---------------------------------------------------------------------------
// Frames, blocks, chains
// ---------------------------------------------------------------------------
void SayBlock() {
  const Acc& a = g_acc;
  if (!a.frames) return;
  const double f = static_cast<double>(a.frames), ms = g_tscUs * 1000;
  std::string chains;
  for (uint64_t n : a.chains) chains += (chains.empty() ? "" : "/") + std::to_string(n);
  Say("block i=%d on=%d frames=%llu loop_ms=%.4f watch_ms=%.4f interval_ms=%.4f calls=%.2f judged=%.3f writes=%.1f items=%.1f left_out=%.1f late=%.2f other=%.1f cut=%llu reqs=%.1f missed=%llu unchecked=%llu "
      "refused=%.1f/%.1f/%.1f/%.1f/%.1f/%.1f/%.1f chains=%s",
      g_block, BlockOn(g_block) ? 1 : 0, U(a.frames), a.loop / ms / f, a.watch / ms / f, (a.t1 - a.t0) / ms / f, a.calls / f, a.judged / f, a.passes / f, a.items / f, a.skipped / f, a.late / f, a.other / f, U(a.cut), a.reqs / f, U(a.missed), U(a.unchecked),
      a.why[kPlace] / f, a.why[kIdle] / f, a.why[kNumber] / f, a.why[kShader] / f, a.why[kTexture] / f, a.why[kSwap] / f, a.why[kBehind] / f, chains.c_str());
}
bool g_roundsFull = true;    // each round so far has compared a call
uint64_t g_madeBefore = 0;  // g_checkMade when the round began
inline bool Open(const Site& s) { return s.round != g_roundNow && !s.out && !s.barred && (g_checkRound < 0 || s.control || s.shaky); }
// A round has asked for every call there is. True: the check is through.
bool RoundOver() {
  g_checkCalls = 0;
  for (int i = 0; i < g_nSites; ++i) g_checkCalls += g_site[i].round == g_roundNow;
  ++g_roundNow, g_checkFrame = g_frame + g_checkEvery.load(std::memory_order_relaxed);
  if (g_checkRound >= 0) g_roundsFull = g_roundsFull && g_checkMade > g_madeBefore;
  g_madeBefore = g_checkMade;
  if (++g_checkRound < (g_leverRt ? g_checkRounds : kRounds)) return false;
  g_checkFull = g_roundsFull && g_checkLeft && g_checkTokens;
  int out = 0;
  for (int i = 0; i < g_nSites; ++i) out += g_site[i].out;
  Say("check done phase=%d calls=%d rounds=%d made=%llu left_out=%llu not_judged=%llu calls_not_used=%d", g_phase.load(), g_checkCalls, g_checkRound, U(g_checkMade), U(g_checkLeft), U(g_checkAgain), out);
  if ((!g_checkLeft || !g_checkTokens) && !g_leverRt) Kill("the check compared nothing");  // the lever: a call never compared leaves nothing out
  g_started = false;
  if (g_leverRt) Go(kCheck, kLvToRun) || Go(kCheck2, kLvToRun);
  else if (!Go(kCheck, kWaitBlocks)) Go(kCheck2, kDrain);  // the worker goes on from here
  return true;
}
// ---------------------------------------------------------------------------
// The lever's frames ([D3D] EmptyItemSkip): a list taken or let go only here, at a frame's start and outside any call
// ---------------------------------------------------------------------------
void Retire(const eilist::List* l) {
  if (!l) return;
  std::lock_guard<std::mutex> lock(g_retireMu);
  g_retired.push_back(l);
}
void ForgetSites() {
  for (int i = 0; i < g_nSites; ++i) g_site[i].compared = g_site[i].comparedView = false, g_site[i].out = false, g_site[i].unsettled = 0, g_site[i].again = 0, g_site[i].round = 0, g_site[i].tries = 0;  // the control (DCS's call made twice) stays the call's
}
// The view part was switched on after the list in use had its check: that check did not use the masks, and no call may until one has. Asked once each time it goes on.
bool ViewUnchecked(int ph) {
  if (!g_viewWanted.load(std::memory_order_relaxed)) return g_viewAsked = false;
  const eilist::List* const l = g_list.load();
  if (ph != kLvRun || g_viewAsked || !l || !l->view.On()) return false;
  g_viewAsked = true;
  for (int i = 0; i < g_nSites; ++i)
    if (g_site[i].comparedView) return false;
  return true;
}
void SayRun();
// True: the phase was changed here.
// The check of a list ran out of time (the calls it waited for did not come, a pause, few frames): no evidence of a wrong image, and none of a right one.
// The list goes, nothing is left out, and the worker makes another one later (empty_item_lever.h). A difference has ended the session before this is asked.
void GiveUp(int ph, double sec) {
  int open = 0;
  for (int i = 0; i < g_nSites; ++i) open += Open(g_site[i]);
  Say("check given up after %.0f s: phase=%d round=%d calls=%d still_open=%d made=%llu left_out=%llu not_judged=%llu last_refused=%s: the list goes, another one later", sec, ph, g_checkRound, g_nSites, open, U(g_checkMade), U(g_checkLeft), U(g_checkAgain),
      *g_whyNot ? g_whyNot : "-");
  Retire(g_list.exchange(nullptr)), g_adopted = 0;
  Retire(g_next.exchange(nullptr));
  g_chainOk = false, g_on = false, g_checkThis = false, g_started = false;
  ForgetSites();
  g_gaveUp = true;
  Go(ph, kLvWait);
}
bool LeverFrame(int ph, uint64_t now) {
  if (g_call) return false;
  if (g_dropReq.exchange(false)) {
    Retire(g_list.exchange(nullptr)), g_adopted = 0;
    Retire(g_next.exchange(nullptr));  // one made before the reason the list goes (Codex review of the flight mode)
    std::fill(g_typeLearn.begin(), g_typeLearn.end(), 0u);  // learnt again with the next recordings
    g_chainOk = false, g_on = false, g_checkThis = false, g_started = false;
    ForgetSites();
    if (ph != kLvWait) Go(ph, kLvWait);  // not when Stop has ended the phase meanwhile
    return true;
  }
  if (ph != kLvWait && ph != kLvRun) return false;
  const eilist::List* l = g_next.exchange(nullptr);
  if (l) {
    eiguard::Adopted(l->id, l->newFits, l->markAt);  // the guard's judgments of rewritten blocks were of the list before
    Retire(g_list.exchange(l));
    g_typeAt = g_typeLearn;
    g_adopted = l->id;
  } else if (!ViewUnchecked(ph)) {
    return false;
  }
  g_chainOk = false, g_on = false, g_checkThis = false, g_started = false;
  ForgetSites();
  if (ph == kLvRun) SayRun();
  g_leverT0 = now;
  Go(ph, kWaitCheck);  // the worker puts the check's hooks in and asks for it; nothing when Stop has ended the phase meanwhile
  return true;
}
void LeverRun(uint64_t now) {
  const bool split = g_splitKey.load(std::memory_order_relaxed);
  if (g_acc.t0) {
    ++g_acc.frames, g_acc.t1 = now;
    if (Split& s = g_split; s.arm >= 0) ++s.frames[s.arm], s.loop[s.arm] += g_acc.loop - s.loop0, s.left[s.arm] += g_acc.skipped - s.left0;
  } else g_acc = Acc{}, g_acc.t0 = g_acc.t1 = now, g_leverT0 = now;
  c_runFrames.fetch_add(1, std::memory_order_relaxed);
  g_on = g_list.load() != nullptr;
  g_split.arm = -1, g_split.dcs = false;
  if (split && g_on) {
    g_split.dcs = (g_split.n / kSplitFrames) % 2 != 0;
    if (g_split.n % kSplitFrames >= kSplitSettle) g_split.arm = g_split.dcs ? 0 : 1;
    ++g_split.n;
  }
  g_watch = true;
  if (static_cast<double>(now - g_leverT0) >= g_leverLogSec.load() * g_tscUs * 1e6) SayRun(), g_leverT0 = now;
  g_split.loop0 = g_acc.loop, g_split.left0 = g_acc.skipped;
}
void SayRun() {
  const Acc& a = g_acc;
  if (a.frames) {
    const double f = static_cast<double>(a.frames), ms = g_tscUs * 1000;
    std::string chains, zoom;
    for (int i = 0; i < eilist::kWhys; ++i)
      if (a.chains[i]) chains += std::string(chains.empty() ? "" : " ") + eilist::kWhyNames[i] + "=" + std::to_string(a.chains[i]);
    for (int i = 0; i < g_nSites; ++i)
      if (g_site[i].zoom) {
        const int p = g_site[i].pass;
        zoom += std::string(zoom.empty() ? "" : " ") + (p >= 0 && p < rtm::kPassN ? rtm::kPassName[p] : "other") + "/shading" + std::to_string(g_site[i].shading) + "/nth" +
                std::to_string(g_site[i].nth) + "=" + std::to_string(g_site[i].zoom);
        g_site[i].zoom = 0;
      }
    Say("run frames=%llu list=%llu loop_ms=%.4f interval_ms=%.4f calls=%.2f items=%.1f left_out=%.1f late=%.2f other=%.1f cut=%llu reqs=%.1f missed=%llu unchecked=%llu "
        "refused=%.1f/%.1f/%.1f/%.1f/%.1f/%.1f/%.1f chains: %s; zoom by call: %s",
        U(a.frames), U(g_adopted.load()), a.loop / ms / f, (a.t1 - a.t0) / ms / f, a.calls / f, a.items / f, a.skipped / f, a.late / f, a.other / f, U(a.cut), a.reqs / f, U(a.missed), U(a.unchecked),
        a.why[kPlace] / f, a.why[kIdle] / f, a.why[kNumber] / f, a.why[kShader] / f, a.why[kTexture] / f, a.why[kSwap] / f, a.why[kBehind] / f, chains.empty() ? "-" : chains.c_str(), zoom.empty() ? "-" : zoom.c_str());
    if (a.viewOn || a.viewOff)  // a line of its own: the run line's readers take all behind "zoom by call"
      Say("view frames=%llu list=%llu left_out=%.1f chains_on=%.2f chains_off=%.2f last_off=%s", U(a.frames), U(g_adopted.load()), a.view / f, a.viewOn / f, a.viewOff / f, *g_viewNot ? g_viewNot : "-");
  }
  if (a.frames) {  // the lever's own price beside loop_ms (what looks at the items is in there), what DCS wrote into the blocks, and what became of it
    std::string miss;
    for (int i = 0; i < kMisses; ++i)
      if (g_missed[i]) miss += std::string(miss.empty() ? "" : ", ") + kMissNames[i] + "=" + std::to_string(g_missed[i]);
    using namespace eiguard;
    Say("own frames=%llu watch_ms=%.4f chains_without_blocks=%.2f blocks written=%llu fit=%llu places_given_back_for=%llu not=%llu not_whole=%llu no_room=%llu missed: %s", U(a.frames), a.watch / (g_tscUs * 1000) / static_cast<double>(a.frames),
        g_noBlocks / static_cast<double>(a.frames), U(c_blocks.load()), U(c_fits.load()), U(c_lowered.load()), U(c_fitsNot.load()), U(c_unknown.load()), U(c_full.load()), miss.empty() ? "-" : miss.c_str());
  }
  if (const Split& s = g_split; s.frames[0] && s.frames[1]) {
    const double ms = g_tscUs * 1000, on = s.loop[1] / ms / static_cast<double>(s.frames[1]), off = s.loop[0] / ms / static_cast<double>(s.frames[0]), own = a.frames ? a.watch / ms / static_cast<double>(a.frames) : 0;
    Say("split frames=%llu/%llu loop_ms on=%.4f dcs=%.4f saved=%.4f watch_ms=%.4f net=%.4f left_out=%.1f/%.1f", U(s.frames[1]), U(s.frames[0]), on, off, off - on, own, off - on - own, s.left[1] / static_cast<double>(s.frames[1]),
        s.left[0] / static_cast<double>(s.frames[0]));
  }
  g_split = Split{};
  g_noBlocks = 0, std::fill(std::begin(g_missed), std::end(g_missed), uint64_t{0});
  if (g_birds) Say("birds producers=%llu type_not_known=%llu chains_kept=%llu", U(g_birds), U(g_birdsBlind), U(g_birdsKept));
  g_birds = g_birdsBlind = g_birdsKept = 0;
  g_acc = Acc{};
}
void NewFrame(uint64_t fc) {
  const uint64_t now = __rdtsc();
  const int ph = g_phase.load(std::memory_order_acquire);
  const uint64_t passes = eiguard::g_passes.load(std::memory_order_relaxed), seen = passes - g_passes0;
  g_passes0 = passes;
  if (g_frame != ~0ull && ph == kBlocksRun && g_acc.t0) {
    g_acc.watch += g_watchTicks.exchange(0) + static_cast<uint64_t>(static_cast<double>(seen) * kPassUs * g_tscUs);
    g_acc.watch += static_cast<uint64_t>(static_cast<double>(g_acc.skipped - g_acc.charged) * kApplyUs * g_tscUs), g_acc.charged = g_acc.skipped;
    g_acc.passes += seen, ++g_acc.frames, g_acc.t1 = now;
  }
  if (g_frame != ~0ull && ph == kLvRun && g_acc.t0) g_acc.watch += g_watchTicks.exchange(0) + static_cast<uint64_t>(static_cast<double>(seen) * kPassUs * g_tscUs);
  g_watchTicks = 0, g_watch = false;
  const uint64_t last = g_frame;
  const bool all = g_checkThis && g_ord && std::all_of(g_site, g_site + g_nSites, [&](const Site& s) { return !Open(s) || last - s.frame > kAbsent; });
  g_frame = fc;
  g_cs.buf = nullptr;
  for (int i = 0; i < g_nSites; ++i) {
    Site& s = g_site[i];
    if (s.frame != last) continue;
    if (s.need.v == s.starts) s.need.n = (std::min)(s.need.n + 1, 1000);
    else if (--s.need.n < 0) s.need = Before{s.starts, 1};
  }
  g_starts = 0;
  if (g_ord) g_ords = g_ord, g_ordsMost = (std::max)(g_ordsMost, g_ord);
  g_ord = 0, g_chainOk = false, g_on = false, g_checkThis = false;
  if (g_ctx && !g_dead.load()) Poll(g_ctx);
  if (!g_dead.load(std::memory_order_relaxed) && (!texbind::g_attached.load() || !(HookFlagsWord() & kHfDedupe))) Kill("StreamDedupe is off");
  if (g_dead.load(std::memory_order_relaxed)) return;
  if (g_leverRt && LeverFrame(ph, now)) return;
  if (ph == kDrain) {
    if (std::none_of(std::begin(g_back), std::end(g_back), [](const Back& b) { return b.used; })) Go(kDrain, kDone);
    return;
  }
  if (ph == kCheck || ph == kCheck2) {
    if (!g_started.exchange(true)) g_checkRound = ph == kCheck ? -1 : 0, g_checkLeft = g_checkMade = g_checkTokens = 0, g_checkFrame = fc + 30, g_checkT0 = now, ++g_roundNow, g_roundsFull = true, g_madeBefore = 0, std::for_each(g_site, g_site + g_nSites, [](Site& s) { s.tries = 0, s.tryAt = 0, s.unsettled = 0, s.again = 0, s.out = false; }), g_checkAgain = 0;
    else if (all && RoundOver()) return;
    const double sec = static_cast<double>(now - g_checkT0) / (g_tscUs * 1e6);
    if (sec > kCheckSec || (g_checkRound < 0 && sec > kControlSec)) {
      if (!g_leverRt) return Kill("the check took too long");
      return GiveUp(ph, sec);
    }
    g_checkThis = g_ords && fc >= g_checkFrame;
    return;
  }
  if (g_leverRt) {
    if (ph == kLvRun) LeverRun(now);
    return;
  }
  if (ph != kBlocksRun) return;
  const double per = g_tscUs * 1e6;
  if (!g_started.exchange(true)) g_block = 0, g_blockT0 = now, g_acc = Acc{};
  if (static_cast<double>(now - g_blockT0) >= kBlockSec * per) {
    SayBlock();
    g_acc = Acc{}, g_blockT0 = now;
    if (++g_block >= kBlocks) {
      g_block = -1, g_started = false;
      Go(kBlocksRun, kWaitCheck);
      return;
    }
  }
  if (!g_acc.t0 && static_cast<double>(now - g_blockT0) >= kSettleSec * per) {  // the time starts here; cut= stays the block's whole (Codex review 2026-12-21)
    const uint64_t cut = g_acc.cut;
    g_acc = Acc{}, g_acc.t0 = g_acc.t1 = now, g_acc.cut = cut;
  }
  g_watch = g_on = BlockOn(g_block);
}
inline bool Live() {
  const int p = g_phase.load(std::memory_order_relaxed);
  return (p > kOff && p < kDone) || p >= kLvWait;
}
void Step() {
  const uint64_t fc = perfgov::g_frames.load(std::memory_order_relaxed);
  if (fc == g_frame) return;
  const uint64_t t = __rdtsc();
  NewFrame(fc);
  g_watchOut.fetch_add(__rdtsc() - t, std::memory_order_relaxed);
}
struct InHook {
  InHook() { g_inHook.fetch_add(1); }
  ~InHook() { g_inHook.fetch_sub(1); }
};
bool ChainOpen() { return g_chainOk; }
void ViewOff(const char* why) {
  if (!g_viewOn) return;
  g_viewOn = false, g_viewNot = why, ++g_acc.viewOff;
  if (g_acc.viewOn) --g_acc.viewOn;
}
// A later producer of the chain (empty_live.h GuardProducer, GuardOther).
void Producer(eilist::Why why) {
  if (why == eilist::kOk || !g_chainOk || !Live() || !OnRt()) return;
  InHook in;
  if (!Live()) return;
  g_chainOk = false, g_whyNot = eilist::kWhyNames[why], ++g_chainSerial;
  if (g_acc.chains[eilist::kOk]) --g_acc.chains[eilist::kOk];
  ++g_acc.chains[why];
  if (why == eilist::kProducer && g_leverRt && g_phase.load(std::memory_order_relaxed) == kLvRun) c_chainsOther.fetch_add(1, std::memory_order_relaxed);
}
void NoteCs(const uint8_t* pass) {
  g_cs.buf = nullptr;
  __try {
    auto* block = Rd<const uint8_t*>(pass, 0xd8);
    if (!block) return;
    const uint32_t n = Rd<uint32_t>(block, 0x20);
    auto* deps = Rd<const uint8_t*>(block, 0x28);
    for (uint32_t i = 0; deps && i < n && i < 16; ++i, deps += 0x20) {
      if (Rd<uint32_t>(deps, 0) || !Rd<uint32_t>(deps, 4)) continue;  // not from register 0
      auto* const* fx = Rd<const uint8_t* const*>(deps, 8);
      const uint8_t* cb = fx ? *fx : nullptr;
      if (!cb || Rd<uint8_t>(cb, 0x5c) & 0x81 || Rd<uint32_t>(cb, 0x28) < 16) return;
      auto* bytes = Rd<const uint8_t*>(cb, 0x20);
      if (!bytes) return;
      memcpy(g_cs.word, bytes, 16);
      g_cs.buf = Rd<const void*>(cb, 0x10);
      return;
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_cs.buf = nullptr;
  }
}
const eilist::List* ListNow() { return Live() && g_chainOk ? g_list.load() : nullptr; }
void Aux(uint32_t x, uint32_t stride, uint32_t first, ID3D11Buffer* t3, ID3D11Buffer* t4, ID3D11Buffer* t7, ID3D11Buffer* const* cb, ID3D11Buffer* b0) {
  InHook in;  // the list is held
  bool view = true;
  const bool known = b0 && g_cs.buf == b0;
  const int32_t bird = g_cs.word[2];  // parseInstance__object
  g_cs.buf = nullptr;                 // good for one dispatch: the next one has an Apply of its own
  const bool open = g_chainOk;
  Producer(eiguard::OnAux(x, stride, first, t3, t4, t7, cb, ListNow(), g_viewOn ? &view : nullptr, known ? &bird : nullptr));
  if (stride == eilist::kBirdStride && open && Live() && OnRt()) ++g_birds, g_birdsBlind += !known, g_birdsKept += g_chainOk;
  g_nFilled = 0;
  if (!view) ViewOff("another producer's objects");
}
void Sub(ID3D11Buffer* t1) {
  InHook in;
  Producer(eiguard::OnSub(t1, ListNow()));
  g_nFilled = 0;
}
// A chain the list holds for: what of its view part is out of this frustum? The camera is what DCS uploaded for this very chain.
void ViewStarts(const eilist::List& l, const eiguard::Chain& from, const eoracle::Cam& cam) {
  if (!l.view.On() || cam.ortho || !g_viewWanted.load(std::memory_order_relaxed)) return;
  const char* why = eiview::Holds(l.view, cam);
  if (!why && !from.fits->empty())  // blocks that are in the list by the judgment of what DCS wrote: the view part has its own
    for (size_t i = 0; i < from.n && !why; ++i) {
      const uint32_t b = from.list[i], w = b >> 5, bit = 1u << (b & 31);
      if (w < from.fits->size() && (*from.fits)[w] & bit && !(w < from.fitsView->size() && (*from.fitsView)[w] & bit)) why = "a new block";
    }
  if (why) return g_viewNot = why, ++g_acc.viewOff, void();
  eiview::Mask see;
  eiview::Touched(cam.planes, cam.lodZero, see);
  g_viewOut.resize(l.view.places.size());
  for (size_t i = 0; i < g_viewOut.size(); ++i) g_viewOut[i] = !l.view.mask[i].Meets(see);
  g_viewOn = true, ++g_acc.viewOn;
}
// DCS starts a culling chain (empty_live.h GuardProducer): may its items be left out? layout: of the instances as its parser reads them, -1 not known.
void ChainStarts(ID3D11DeviceContext* c, const eiguard::Chain& from, int layout) {
  if (!Live() || !OnRt()) return;
  InHook in;
  if (!Live()) return;
  Step();
  ++g_starts, g_listsAt = eiguard::g_lists.load();
  g_ctx = c, g_chainOk = false, ++g_chainSerial;
  g_viewOn = false, g_nFilled = 0;
  if (!g_on && !g_checkThis) return;
  eoracle::Cam cam;
  const eilist::List& l = *g_list.load();
  eilist::Why why = from.why;
  if (why == eilist::kOk && (!l.gen || l.gen != from.gen)) why = eilist::kTables;  // the list of another recording
  if (why == eilist::kOk && !eoracle::CamFrom(from.cb10->data(), from.cb10->size(), from.cb11->data(), from.cb11->size(), cam)) why = eilist::kNoInput;
  if (why == eilist::kOk) {
    eilist::CamKey k;
    memcpy(k.lodZero, cam.lodZero, 12), memcpy(k.origin, cam.origin, 12);
    k.rtLights = cam.rtLights, k.ortho = cam.ortho, k.orthoDist = cam.orthoDist, k.factor = cam.factor;
    why = eilist::Usable(l, k, layout, from.list, from.n, *from.bad, *from.fits, &g_chainD);
  }
  ++g_acc.chains[why];
  g_chainOk = why == eilist::kOk, g_whyNot = eilist::kWhyNames[why];
  if (g_chainOk) ViewStarts(l, from, cam);
  if (g_leverRt && g_phase.load(std::memory_order_relaxed) == kLvRun) {  // the worker's question whether the camera has left the list's cells
    c_chainsAll.fetch_add(1, std::memory_order_relaxed);
    if (why == eilist::kOk) c_chainsOk.fetch_add(1, std::memory_order_relaxed);
    else if (why == eilist::kCell || why == eilist::kOrigin || why == eilist::kBlock || why == eilist::kWritten) c_chainsMoved.fetch_add(1, std::memory_order_relaxed);
    if (why == eilist::kZoom) c_chainsZoom.fetch_add(1, std::memory_order_relaxed);
    if (why == eilist::kBlock || why == eilist::kWritten) c_chainsBlock.fetch_add(1, std::memory_order_relaxed);
  }
}
// A chain that begins without a Parse with blocks (empty_live.h ObsDispatch). It is counted as a start, so the calls behind it find as many chains before them
// as in a frame where it has blocks; its items are DCS's: a proof is only ever asked for a chain whose Parse was seen, and a missed one looks the same.
void ChainWithoutBlocks(ID3D11DeviceContext* c) {
  if (!Live() || !OnRt()) return;
  InHook in;
  if (!Live()) return;
  Step();
  ++g_starts, g_listsAt = eiguard::g_lists.load();
  g_ctx = c, g_chainOk = false, ++g_chainSerial, ++g_noBlocks, g_whyNot = "a chain without blocks";
  g_viewOn = false, g_nFilled = 0;
}
void CheckedCall(TerrFn next, void* self, int shading, void* ctx, uint32_t flags, Site& at) {
  // The chain as it stood when the call began. DCS starts a cascade's chain inside its first call (shading 15): after that call the chain is
  // the next call's, and says nothing of this one. Read after the call, it set the tries back each time and the call was never given up
  // (round 20261221-1318: no line after the control, the check ended at 45 s), and a call never compared counted as compared.
  const bool proven = g_chainOk;
  g_viewCall = proven, g_viewLooked = false;
  const uint64_t serial = g_chainSerial;
  bool done = true;
  if (!proven && g_checkRound >= 0) {  // the control needs no proof
    // The lever: a call that is not made costs nothing, so the others are not kept waiting for it: the frame stays the check's, and one try is counted in
    // each step of g_checkEvery frames (as long as before for the call itself; flight of 2026-12-22: 30 refused calls one after another took the 45 s).
    if (!g_leverRt || at.tries >= kTries || !at.tryAt || g_frame - at.tryAt >= static_cast<uint64_t>(g_checkEvery.load(std::memory_order_relaxed))) ++at.tries, at.tryAt = g_frame;
    done = g_passIx.load(std::memory_order_relaxed) < 0 || at.tries >= kTries;  // given up once in a check, it is asked once in each later round
    if (done)
      Say("check phase=%d round=%d call=%d pass=%s nth=%d shading=%d not made: the proof does not hold for this chain (%s)", g_phase.load(), g_checkRound,
          static_cast<int>(&at - g_site), PassName(), at.nth, shading, g_whyNot);
    next(self, shading, ctx, flags);
    if (g_leverRt) {
      if (done) at.round = g_roundNow;
      return;
    }
  } else {
    const Made made = Check(next, self, shading, ctx, flags, at);
    if (made == kNotMade) {
      if (!g_leverRt) Kill("the check could not be made: targets");
      next(self, shading, ctx, flags);
    }
    if (made != kJudged && NotJudged(at, made)) {
      g_checkThis = false, g_checkFrame = g_frame + g_checkEvery.load(std::memory_order_relaxed);
      return;
    }
  }
  g_checkThis = false, g_checkFrame = g_frame + g_checkEvery.load(std::memory_order_relaxed);
  if (done) at.round = g_roundNow;
  if (at.out) return;
  at.unsettled = 0;  // 16 in a row
  if (g_checkRound < 0) at.control = !g_dead.load();
  else if (proven && g_chainOk) at.compared = !g_dead.load(), at.comparedView = at.compared && g_viewOn && g_viewLooked && g_chainSerial == serial;
  if (proven && g_chainOk) at.tries = 0;
}
// One frame in 8, without a step that cascades drawn every 2nd, 4th or 8th frame could keep.
inline bool Sampled(uint64_t frame) { return (frame * 0x9E3779B97F4A7C15ull) >> 61 == 0; }
void Render(TerrFn next, void* self, int shading, void* ctx, uint32_t flags) {
  if (!Live() || !OnRt() || g_call) return next(self, shading, ctx, flags);
  InHook in;
  if (!Live()) return next(self, shading, ctx, flags);
  Step();
  if (g_leverRt && g_learn.load(std::memory_order_relaxed) && g_phase.load(std::memory_order_relaxed) == kLvWait) {  // the lever records: nothing is left out
    Call c;
    c.learn = true;
    g_call = &c;
    next(self, shading, ctx, flags);
    g_call = nullptr;
    return;
  }
  const bool dead = g_dead.load(std::memory_order_relaxed);
  Site* const at = SiteOf(g_passIx.load(std::memory_order_relaxed), shading, g_frame);
  if (at) at->starts = g_starts;
  if (g_chainOk) {
    const Watch watch;
    bool view = true;
    // a chain or a producer the hook did not see: fewer chains than usual, a block list uploaded since, objects nobody judged
    const int no = !at                                      ? 0
                   : g_starts < at->need.v                  ? 1
                   : eiguard::g_lists.load() != g_listsAt   ? 2
                   : eiguard::Unjudged(*g_list.load(), g_viewOn ? &view : nullptr) ? 3
                   : eiguard::g_brokeOff.load()             ? 4
                                                            : -1;
    if (no >= 0) g_chainOk = false, g_whyNot = kMissNames[no], ++g_acc.missed, ++g_missed[no];
    if (!view) ViewOff("objects without their dispatch");
  }
  if (g_checkThis && at && Open(*at) && g_frame >= at->again && !dead) {
    CheckedCall(next, self, shading, ctx, flags, *at);
  } else if (g_on && g_chainOk && !dead && at->compared && !g_split.dcs) {
    static std::vector<uint32_t> places;
    const bool back = Sampled(g_frame);
    places.clear();
    Pass p;
    g_viewCall = at->comparedView;
    const uint64_t t = __rdtsc();
    Leaving(next, self, shading, ctx, flags, nullptr, back ? &places : nullptr, &p);
    if (g_cutByDcs) g_cutByDcs = false, at->barred = true, at->compared = at->comparedView = false;
    g_acc.loop += __rdtsc() - t;
    if (back && p.args && g_ctx) CopyBack(g_ctx, p.args, places, *g_list.load());
  } else {
    const uint64_t t = __rdtsc();
    next(self, shading, ctx, flags);
    g_acc.loop += __rdtsc() - t;
  }
  g_acc.unchecked += g_on && g_chainOk && !at->compared;
  if (g_leverRt && g_on && at && !g_chainOk && !strcmp(g_whyNot, "zoom")) ++at->zoom;  // which call stands aside for "zoom" (one chain a frame in the scene of round 20261221-1400)
  ++g_acc.calls, ++g_ord;
  g_acc.judged += g_passIx.load(std::memory_order_relaxed) >= 0;
  if (g_ord >= g_ordsMost && g_ordsMost) g_chainOk = false;  // as many calls as any frame had: from here no kernel is looked at, and one more call is DCS's
}
const tslots::Observer kObserver = {"empty items skip", &Render, &Item};

// Does the pass draw (a vertex shader)? 1 yes, 0 no, -1 not read.
int Draws(const uint8_t* pass) {
  __try {
    return Rd<const void*>(pass, 0xc0) != nullptr;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}
bool StillSure(const Call& c) {
  __try {
    const auto* it = c.walk.sure;
    const auto* mat = it ? Rd<const uint8_t*>(it, tahead::kItemMat) : nullptr;
    return !mat || FateOf(it, mat, Rd<const void*>(mat, 0), c.walk, c.p) == kDraws;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return true;  // the end, as before
  }
}
// A pass applied behind an item left out: the state of that one is gone in DCS too.
__declspec(noinline) void Applied(Call& c, const uint8_t* pass) {
  const int d = Draws(pass);
  if (d < 0) Kill("a read failed");
  if (!d) return;
  c.next = nullptr;
  g_acc.cut += !c.inItem;  // what it left to an unseen item is an earlier item's here
  if (!c.inItem && g_leverRt && !StillSure(c)) {
    if (c.seen) return;  // the check compares what it left
    // The item behind the one left out was read as drawn for certain, and DCS's loop passed over it: what the loop tests (its type or itself loaded, a
    // technique, a level) was written to in between. No fault in how it is read here; this call is DCS's for the rest of the session, the others stay.
    c.leave = 0, g_cutByDcs = true;
    return Say("cut by DCS: pass=%s shading=%d: the item behind the one left out was passed over: what its test reads was written to after it was read here; nothing is left out in this call any more", PassName(), c.walk.shading);
  }
  if (!c.inItem && g_leverRt) Kill("an item of a class not seen here was applied behind one left out (cut)");  // its state may be an earlier item's (Codex review 2026-12-21)
}
// Apply: in from the first check to the end of the blocks and in the last check. The draws: in only while a check runs.
thold::ApplyFn g_applyOrig = nullptr;
thold::DrawFn g_drawOrig = nullptr, g_indOrig = nullptr;
uint64_t __fastcall ApplyHook(uint8_t* pass, uint64_t flags, void* ctx, uint64_t rs) {
  const uint64_t r = g_applyOrig(pass, flags, ctx, rs);
  if (!OnRt()) return r;
  NoteCs(pass);
  if (Call* c = g_call) {
    g_acc.other += !c->inItem;
    if (c->next) Applied(*c, pass);
  }
  if (thold::Shot* s = g_shot) {
    const size_t from = thold::g_f.tok.size();
    thold::OnApply(*s, pass, static_cast<uint32_t>(rs));
    HoldViews(from);
  }
  return r;
}
uint64_t __fastcall DrawHook(void* r, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g) {
  const uint64_t ret = g_drawOrig(r, a, b, c, d, e, f, g);
  if (thold::Shot* s = OnRt() ? g_shot : nullptr) thold::OnDraw(*s, r, false, a, b, c, d, e, f);
  return ret;
}
uint64_t __fastcall IndHook(void* r, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g) {
  const uint64_t ret = g_indOrig(r, a, b, c, d, e, f, g);
  if (thold::Shot* s = OnRt() ? g_shot : nullptr) thold::OnDraw(*s, r, true, a, b, c, d, e, f);
  return ret;
}

// ---------------------------------------------------------------------------
// Worker, once a second
// ---------------------------------------------------------------------------
struct Keys {
  bool on = false, oracle = false, levers = false;  // EmptyOracle=1; EmptySkip or EmptySkip2 is on
  std::wstring list;
};
bool g_in = false, g_finished = false, g_tried = false;
std::atomic<bool> g_leverMission{false};  // the lever: a mission event; its list goes, and recordings are made again once the scene stands
void NoteMission() {
  if (g_lever.load()) return g_dropReq.store(true), g_leverMission.store(true);
  if (g_phase.load() != kOff) Kill("a mission event");
}
void Quiesce() { g_dead = true, g_phase = kOff, g_watch = false, eiguard::g_hooked = false, eiguard::g_live = false; }  // DCS is closing: the hooks only pass on
std::string Classes() {
  auto* etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  if (!etg || !trec::InitEnv(g_env) || !g_env.texOk) return "DCS's classes are not where this build knows them";
  constexpr uint32_t kMgrVt = 0x14f4f8;  // edtg41::InstanceManager2, 2.9.33
  if (!allocslab::RttiIs(etg, reinterpret_cast<void**>(etg + kMgrVt), ".?AVInstanceManager2@edtg41@@")) return "the instance manager is another class";
  g_vtMgr = etg + kMgrVt;
  constexpr struct {
    uint32_t at;
    const char* name;
  } kKin[] = {{0x151168, ".?AVMetaMaterial_VertInstancer2@edtg41@@"}, {0x1512d0, ".?AVMetaMaterial_Compute2@edtg41@@"}, {0x1514c0, ".?AVMetaMaterial_Instancer21@edtg41@@"}};
  for (int i = 0; i < 3; ++i) {
    if (!allocslab::RttiIs(etg, reinterpret_cast<void**>(etg + kKin[i].at), kKin[i].name)) return "a material is another class";
    g_vtKin[i] = etg + kKin[i].at;
  }
  g_dispatch = reinterpret_cast<void* (*)()>(GetProcAddress(reinterpret_cast<HMODULE>(etg), "?GetITerraDispatchGraphics@edtg41@@YAPEAVITerraDispatchGraphics@1@XZ"));
  return g_dispatch ? "" : "the terrain's dispatch getter is missing";
}
const char* Load(const std::wstring& path, eilist::List& l) {
  FILE* f = nullptr;
  if (path.empty() || _wfopen_s(&f, path.c_str(), L"rb") || !f) return "the list cannot be read";
  std::vector<uint32_t> w;
  uint32_t buf[4096];
  for (size_t n; (n = fread(buf, 4, 4096, f)) > 0 && w.size() < (64u << 20);) w.insert(w.end(), buf, buf + n);
  fclose(f);
  return eilist::Read(w, l);
}
std::string CheckHooks() {
  thold::Unhook();  // of the blocks: nothing is left out now
  auto* etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  auto* dx = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"dx11backend.dll"));
  if (!etg || !dx) return "a module is missing";
  const tslots::Pin pin(etg, dx);
  thold::Slots s;
  {
    thold::Env env;
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    const std::string why = thold::ResolveIn(resolve::payload::Get(), etg, dx, &s, &env);
    if (!why.empty()) return why;
  }
  g_applyOrig = reinterpret_cast<thold::ApplyFn>(s.apply.fn);
  g_drawOrig = reinterpret_cast<thold::DrawFn>(s.draw.fn), g_indOrig = reinterpret_cast<thold::DrawFn>(s.ind.fn);
  if (thold::HookOneSlot(s.apply, reinterpret_cast<void*>(&ApplyHook)) && thold::HookOneSlot(s.draw, reinterpret_cast<void*>(&DrawHook)) &&
      thold::HookOneSlot(s.ind, reinterpret_cast<void*>(&IndHook)))
    return "";
  thold::Unhook();
  return "a vtable slot could not be written";
}
std::string (*g_checkHooks)() = &CheckHooks;  // the tests put their own in
void FreeRetired() {
  std::lock_guard<std::mutex> lock(g_retireMu);
  for (const eilist::List* l : g_retired) delete l;
  g_retired.clear();
}
void ResetState() {  // no hook is in
  delete g_list.exchange(nullptr);
  delete g_next.exchange(nullptr);
  FreeRetired();
  g_typeLearn.clear(), g_dropReq = false, g_gaveUp = g_checkFull = false, g_learn = false, g_adopted = 0, g_readFault = false, g_chainSerial = 0, g_checkRounds = kRounds, g_checkEvery = kCheckEvery;
  for (Back& b : g_back) {
    if (b.st) b.st->Release();
    b = Back{};
  }
  g_plans.clear();
  g_ordsMost = g_starts = 0;
  g_nSites = g_roundNow = g_checkCalls = 0, g_checkT0 = 0, g_whyNot = "";
  g_split = Split{};
  g_noBlocks = 0, std::fill(std::begin(g_missed), std::end(g_missed), uint64_t{0});
  g_cs = CsGlobals{}, g_birds = g_birdsBlind = g_birdsKept = 0;
  g_ctx = nullptr, g_call = nullptr, g_shot = nullptr, g_frame = ~0ull, g_block = -1, g_acc = Acc{}, g_ord = g_ords = 0;
  g_typeAt.clear();
  g_viewWanted = false, g_viewAsked = g_viewOn = g_viewCall = g_viewLooked = false, g_viewOut.clear(), g_viewNot = "", g_nFilled = 0;
  g_started = g_chainOk = g_on = g_checkThis = false, g_passIx = -1, g_passes0 = 0, g_checkRound = 0, g_checkLeft = g_checkMade = g_checkTokens = 0;
  g_watchTicks = 0;
}
bool Stop(int waitMs) {  // false: a call is still inside; asked again at the next tick
  g_phase = kOff, g_watch = false;
  for (int i = 0; g_inHook.load(); ++i) {  // first: a render call that leaves items out needs the item hook to its end, or its last item would be made out of turn
    if (i >= waitMs) return false;
    Sleep(1);
  }
  thold::Unhook();
  if (!tslots::RemoveObserver(&kObserver, waitMs)) return false;
  ResetState();
  g_in = g_finished = false;
  g_lever = false, g_leverRt = false;
  return true;
}
bool Wanted() { return g_in; }
void Print() {
  std::vector<std::string> l;
  {
    std::lock_guard<std::mutex> lock(g_lineMu);
    l.swap(g_lines);
  }
  for (const std::string& s : l) Log("empty items skip: %s", s.c_str());
}
std::string Start(const Keys& k, double tscHz) {
  if (g_dead.load()) return "it was ended in this session";
  if (!k.oracle) return "EmptyOracle is off";
  if (k.levers) return "EmptySkip or EmptySkip2 is on";
  if (thold::Wanted()) return "TerrainHold is on";
  if (tscHz <= 0) return "no TSC rate";
  auto l = std::make_unique<eilist::List>();
  if (const char* w = Load(k.list, *l)) return w;
  if (!l->gen || l->gen != eiguard::g_gen.load()) return "the list is not of the last recordings of this start";
  const std::string broken = eiguard::Broken();
  if (!broken.empty()) return "the proof does not stand any more: " + broken;
  std::string why = Classes();
  if (!why.empty()) return why;
  c_read = c_places = c_lost = c_noCopy = 0;
  g_tscUs = tscHz / 1e6;
  char say[200];
  snprintf(say, sizeof(say), "places=%u proven=%u cams=%zu types=%u watch=%u", l->places, l->proven, l->cams.size(), l->types, l->gen);
  g_typeAt.assign(eilist::kMaxPlaces / eilist::List::kStep, 0);
  g_list = l.release();
  g_in = true;
  why = tslots::SetObserver(&kObserver);
  if (why.empty()) why = g_checkHooks();
  if (!why.empty()) return why;
  eiguard::Judge(*g_list.load());  // what DCS wrote while the list was made
  Log("empty items skip: on, measure only, %s blocks=%d x %.1f s build=%s", say, kBlocks, kBlockSec, DCSQV_COMMIT);
  g_phase = kCheck;
  return "";
}
// Before rtm::Tick: EmptyOracle records nothing and gives the item slot free while this is asked for (empty_live.h g_quiet). The lever ([D3D]
// EmptyItemSkip) holds the slot while it runs, and lets the oracle record (into its memory) while it asks for recordings.
std::atomic<bool> g_leverWantsRec{false};
// lever: the worker runs the lever this tick (worker.inc k.lever): the oracle leaves the item slot alone from the first tick on.
void Ask(bool on, bool lever = false) {
  g_quiet = (on || g_in) && !(lever && g_leverWantsRec.load());
  g_itemsFree = lever;
}
// The lever's start (empty_item_lever.h, worker): the hooks pass on until a list is taken.
std::string StartLever(double tscHz) {
  if (g_dead.load()) return "it was ended in this session";
  if (g_in) return "the measurement EmptyItemsSkip runs";
  if (thold::Wanted()) return "TerrainHold is on";
  if (tscHz <= 0) return "no TSC rate";
  if (std::string why = Classes(); !why.empty()) return why;
  c_read = c_places = c_lost = c_noCopy = 0;
  g_tscUs = tscHz / 1e6;
  g_typeAt.assign(eilist::kMaxPlaces / eilist::List::kStep, 0);
  g_typeLearn.assign(eilist::kMaxPlaces / eilist::List::kStep, 0);
  g_lever = true, g_leverRt = true, g_checkRounds = kRounds, g_checkEvery = kCheckEvery;
  g_in = true;
  if (std::string why = tslots::SetObserver(&kObserver); !why.empty()) return why;
  g_phase = kLvWait;
  return "";
}
void Tick(const Keys& k, double tscHz) {
  if (g_lever.load()) return;  // the lever's own tick runs it (empty_item_lever.h)
  if (!k.on && !g_in) {
    g_tried = false;
    return;
  }
  Print();
  if (!k.on) {
    if (Stop(500)) Log("empty items skip: off");
    return;
  }
  if (!g_in) {
    if (g_tried) return;  // one try for each time the key is set
    g_tried = true;
    const std::string why = Start(k, tscHz);
    if (why.empty()) return;
    if (g_in) Stop(2000);
    Log("empty items skip: not started: %s", why.c_str());
    return;
  }
  if (!g_dead.load() && !g_finished) {
    if (const eilist::List* l = g_list.load()) eiguard::Judge(*l);
    const std::string broken = eiguard::Broken();
    if (!broken.empty()) Kill(("the proof does not stand any more: " + broken).c_str());
    else if (!k.oracle || k.levers) Kill("the proof does not stand any more: EmptyOracle is off or a lever beside it is on");
  }
  const int ph = g_phase.load();
  // A cause from outside: the reader's INVALID ("a vtable slot", readout_emptyskip.py OUTSIDE), as the rule has it (Codex review 2026-12-21: the shared item slots were not looked at, and the old words read as KILL)
  if (Live() && !thold::HeldOwn()) Kill("a vtable slot was taken by another part: DCS's Apply or draws");
  else if (Live() && tslots::Installed() && !tslots::Held()) Kill("a vtable slot was taken by another part: the terrain item calls");
  if (ph == kWaitBlocks && !g_dead.load()) {  // the first check is through: the draws' hooks go out, then the blocks; Apply's tells what is owed
    thold::Unhook(1);
    Sleep(20);
    Go(kWaitBlocks, kBlocksRun);
  } else if (ph == kWaitCheck && !g_dead.load()) {
    const std::string why = g_checkHooks();
    if (why.empty()) Go(kWaitCheck, kCheck2);
    else Kill(("the check could not be hooked: " + why).c_str());
  }
  if ((g_phase.load() == kDone || g_dead.load()) && !g_finished) {
    for (int i = 0; g_inHook.load(); ++i) {  // a render call that still leaves items out needs the Apply hook to its end
      if (i >= 500) return;                   // asked again at the next tick
      Sleep(1);
    }
    g_finished = true;
    g_watch = false;
    thold::Unhook();
    Print();
    const std::string guard = eiguard::Broken();
    Log("empty items skip: guard: block_fits=%llu block_fits_not=%llu block_writes=%llu table_writes=%llu lists=%llu cameras=%llu %s", U(eiguard::c_fits.load()), U(eiguard::c_fitsNot.load()), U(eiguard::c_blocks.load()), U(eiguard::c_tables.load()), U(eiguard::c_lists.load()),
        U(eiguard::c_cbs.load()), guard.empty() ? "stands" : guard.c_str());
    Log("empty items skip: end killed=%d copies=%llu places=%llu lost=%llu not_copied=%llu", g_dead.load() ? 1 : 0, U(c_read.load()), U(c_places.load()), U(c_lost.load()), U(c_noCopy.load()));
  }
}
void Shutdown() {
  if (g_in) Stop(2000);
}

}  // namespace eiskip
