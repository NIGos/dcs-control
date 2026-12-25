// Own terrain renderer, the census (measure only; Q64; audit 2026-12-14 OWN-RENDERER.md section 10). Could our own code draw DCS's
// terrain items from kept records? This counts what that would need. DCS draws every item itself: nothing is recorded, replayed or
// skipped, no DCS memory is written, no function of DCS's is called besides the hooked one.
// Developer ini only, [OwnCensus], a section DCS Control never writes; live; off under the kill switch:
//   On=1       hooks in while 1, out at 0 (default 0: nothing installed, the tick returns at once)
//   LogSec=N   seconds per report (default 10)
//   Block=N    a number printed in the lines; a change closes the window
//
// Eleven vtable slots, found by content, each holding DCS's verified function, or nothing is installed:
//   3  the terrain render call and the two materials' item call, through their shared hook (terrain_slots.h) as its one observer
//   2  the deleting destructor of the item class each of the two materials draws
//   4  load (17) and unload (19) of the two asynchronous geometry classes
//   2  load (3) and teardown (4) of metaShader's shader object
// Never hooked, called or read: the terrain zone check and what is listed in tools/symbols/protected.json (zone_guard in the generator).
//
// Frames, shuffled in blocks of 16: 8 idle, 2 span (a clock around each view's item loop, items only counted), 2 item (a clock around
// each item; what kind it is, is asked after the clock), 4 read (no clock).
//
// Read frames:
//   Left     can our code draw this item, else the first reason why not. Runs are what is left between two refusals of one call.
//            Items of other classes do not pass our hook: their number in DCS's list is counted (foreign).
//   Look     one item in 8, each in its turn: hashes of what a record would keep (Part) and of what must be read live (Live), before
//            DCS's own call, compared with the last look however long ago. The first look is at the second sight: an item is whole only
//            once DCS has drawn it. A copy goes when the item is freed or a mission event comes, never at a terrain gc.
//   Judge    a changed part is explained by an event on exactly what it hangs on: the shader's description by that shader's load or
//            teardown. Anything else that changed next to a reload is counted apart (beside), no verdict: a new description reads other fields,
//            but so may a real change. The item's own numbers, and the places where its buffers hang, have no excuse. What is left has no event we
//            hook: one is enough to close the idea.
//   Buffers  the buffers themselves (pointers, strides, what their objects hold) are live since 2026-12-15: a record reads them through
//            their places at every draw. Counted apart: how often they change, and whether a load or unload of exactly that place told of it.
//            That is what copies of them would have needed. No verdict hangs on it.
//
// Pointers are followed only from the arguments of the call that is running; what is kept is compared, never followed. Events come from
// any thread, under a lock held for a few instructions, written down before DCS's own function runs and again after a load.
// DCS's lists are read at the first item of a call: what hides a group hangs on the context the items get, not on the one of the call.
//
// Self check: every window is looked at before it is printed as good. A list that could not be read, a lost event, or in the first full
// window a class of items that is refused as a whole, stops the census with a line that says why: such a flight has no answer.
// Not seen: a change that is undone between two looks; values a shader inherits from the item before it (the reader allows for them).
// Included once from main.cpp (main/features.inc) after terrain_slots.h and terrain_items.h, inside its anonymous namespace.
#pragma once

#include "terrain_list.h"

namespace town {

using tahead::Rd;
using tslots::MatFn;
using tslots::TerrFn;

constexpr int kGroups = 8;  // every pass whose terrain items pass the shared hook: the first three as titem::GroupOf
constexpr int kCols = 9;    // G-buffer: view 0..3 by depth texture, 4 another; the others: the call's place in the frame, 8 the rest
constexpr int kCls = 2;     // 0 patch (MetaMaterial), 1 Instancer2
const char* const kGroupNames[kGroups] = {"gbuffer", "cascades", "flat", "watermask", "rivers", "decals", "terrain", "other"};
const char* const kClsNames[kCls] = {"patch", "inst"};
constexpr uint64_t kAwayMs = 5000;  // in no read frame for this long: the copy outlived an absence
constexpr uint64_t kSameMs = 1000;  // a cascade item the G-buffer drew this recently has a record there
constexpr size_t kMaxItems = 1u << 20, kMaxEvents = 1u << 16, kMaxLog = 1u << 20;

enum Kind : int { kIdle, kSpan, kItem, kRead, kKinds };
// Why DCS would keep an item. kFresh passes: it is ours from its next draw on.
enum Left : int { kOurs, kLayer, kClass, kPredicate, kContext, kGetter, kParam, kShape, kTexClass, kFault, kReload, kFresh, kLefts };
enum Part : int { kNumbers, kMaterial, kShader, kGeometry, kValues, kTextures, kParts, kBuffers = kParts };  // kBuffers: live, judged apart
const char* const kPartNames[kParts + 1] = {"numbers", "material", "shader", "geometry", "values", "textures", "buffers"};
enum Live : int { kFlags, kViewPtr, kFade, kLod, kLoaded, kPlace, kMips, kLives };
enum Ev : uint8_t { kFree, kLoadOn, kLoadOff, kUnload, kShaderOn, kShaderOff };

struct H {  // order-dependent, 64 bits
  uint64_t v = 0xcbf29ce484222325ull;
  void U(uint64_t x) {
    v = (v ^ x) * 0x9E3779B97F4A7C15ull;
    v ^= v >> 29;
  }
  void P(const void* p) { U(reinterpret_cast<uintptr_t>(p)); }
  void B(const void* p, size_t n) {
    for (size_t i = 0; i < n; i += 8) {
      uint64_t x = 0;
      memcpy(&x, static_cast<const uint8_t*>(p) + i, (std::min)(n - i, static_cast<size_t>(8)));
      U(x);
    }
  }
};
// The group of a pass outside the first three, by its bucket and its inline name (the names of the captures of 11-17).
inline int SubGroup(int bucket, const char* name) {
  if (strstr(name, "WaterWaveMask")) return 3;
  if (strstr(name, "Rivers")) return 4;
  if (strstr(name, "Decal")) return 5;
  return bucket == dpass::kTerrain ? 6 : 7;  // height map and terrain shadow; the light map and what else there is
}
uint64_t g_turn = 0, g_turnStep = 1;  // one step a read frame, so each item has its turn; the tests hold it still
inline bool Sampled(const void* item) { return (((reinterpret_cast<uintptr_t>(item) >> 4) * 0x9E3779B97F4A7C15ull >> 61) + g_turn) % 8 == 0; }

struct Env {
  void* item[kCls] = {};  // the vtable of the item class each material draws
  void* mat[kCls] = {};
  void *geo = nullptr, *subGeo = nullptr, *matBind = nullptr, *statBind = nullptr, *mpa = nullptr;  // binder classes
  void* tex = nullptr;                                                                             // DX11Texture
};
Env g_env;

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
struct Event {
  Ev kind;
  uint32_t len;
  const uint8_t* p;
  const uint8_t* owner;  // the geometry object; p may be a node of its list
  uint8_t where = 0;     // kFree: 1 on another thread than the render thread, 2 while that one was in a terrain loop
};
struct EvLog {
  SRWLOCK mu = SRWLOCK_INIT;
  std::vector<Event> in;       // filled by the hooks, never past what was reserved
  std::atomic<uint32_t> n{0};  // its size: an empty log costs the render thread one load
  std::atomic<uint64_t> lost{0};
};
EvLog g_log;
void Put(const Event* e, int n) {
  AcquireSRWLockExclusive(&g_log.mu);
  if (g_log.in.size() + static_cast<size_t>(n) <= g_log.in.capacity()) {
    g_log.in.insert(g_log.in.end(), e, e + n);
    g_log.n.store(static_cast<uint32_t>(g_log.in.size()), std::memory_order_release);
  } else {
    g_log.lost.fetch_add(static_cast<uint64_t>(n));
  }
  ReleaseSRWLockExclusive(&g_log.mu);
}

std::atomic<bool> g_on{false}, g_exit{false};
std::atomic<int> g_inHook{0};      // hooks of ours that may touch the state below
std::atomic<uint64_t> g_epoch{1};  // +1 at a mission event
struct InHook {                    // raised before g_on is read again: once g_on is false and this is 0, no hook touches the state
  InHook() { g_inHook.fetch_add(1); }
  ~InHook() { g_inHook.fetch_sub(1); }
};

using DtorFn = void*(__fastcall*)(void*, uint32_t);
using GeoFn = uint64_t(__fastcall*)(void*);
using ShdFn = uint64_t(__fastcall*)(void*, void*, void*, void*);
DtorFn g_dtor[kCls] = {};
GeoFn g_load[2] = {}, g_unload[2] = {};
ShdFn g_shLoad = nullptr, g_shDown = nullptr;
constexpr uint32_t kGeoLen[2] = {0x108, 0x130};  // the objects' sizes, as DCS allocates them (0xfe6db, 0xfe717)
constexpr int kMaxNodes = 64;

// What holds the buffers this call fills or drops: the object itself, and what lies outside it. Structured class: the nodes of its list at
// +0x90. Plain class: the array of its streams (+0x68 .. +0x70, 0x40 bytes each, the buffer at +0x20). DCS's own function walks them too.
int GeoRanges(uint8_t* g, int cls, Ev kind, Event* e) {
  int n = 0;
  e[n++] = {kind, kGeoLen[cls], g, g};
  if (cls == 1) {
    auto* head = Rd<uint8_t*>(g, 0x90);
    for (auto* q = head ? Rd<uint8_t*>(head, 0) : nullptr; q && q != head; q = Rd<uint8_t*>(q, 0)) {
      if (n > kMaxNodes) return -1;
      e[n++] = {kind, 0x20, q, g};
    }
  } else {
    auto *q = Rd<uint8_t*>(g, 0x68), *end = Rd<uint8_t*>(g, 0x70);
    if (end < q || end - q > 0x40 * 256) return -1;
    if (end > q) e[n++] = {kind, static_cast<uint32_t>(end - q), q, g};
  }
  return n;
}
void PutGeo(uint8_t* g, int cls, Ev kind) {
  Event e[kMaxNodes + 2];
  int n;
  __try {
    n = GeoRanges(g, cls, kind, e);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    n = -1;
  }
  if (n < 0) g_log.lost.fetch_add(1);
  else Put(e, n);
}

// A record follows its buffers' places after DCS's own item call, still inside DCS's loop. Can they go away meanwhile? Unloads on another
// thread, and those that begin while the render thread is inside a terrain loop. None: what DCS could draw is still there.
std::atomic<bool> g_inLoop{false};
std::atomic<uint64_t> g_unOther{0}, g_unInLoop{0};

template <int C>
void* __fastcall DtorHook(void* item, uint32_t flags) {
  if (g_on.load(std::memory_order_relaxed)) {
    InHook in;
    const int where = (GetCurrentThreadId() != dpass::g_rt.load(std::memory_order_relaxed) ? 1 : 0) | (g_inLoop.load() ? 2 : 0);
    const Event e = {kFree, 1, static_cast<uint8_t*>(item), nullptr, static_cast<uint8_t>(where)};
    if (g_on.load()) Put(&e, 1);
  }
  return g_dtor[C](item, flags);
}
template <int C>
uint64_t __fastcall LoadHook(void* g) {
  if (!g_on.load(std::memory_order_relaxed)) return g_load[C](g);
  auto* p = static_cast<uint8_t*>(g);
  if (p[0xc]) return g_load[C](g);  // DCS's own first test: nothing to load, so no event and no excuse
  {
    InHook in;
    if (g_on.load()) PutGeo(p, C, kLoadOn);
  }
  const uint64_t r = g_load[C](g);
  InHook in;
  if (g_on.load()) PutGeo(p, C, kLoadOff);
  return r;
}
template <int C>
uint64_t __fastcall UnloadHook(void* g) {
  if (g_on.load(std::memory_order_relaxed)) {
    InHook in;
    auto* p = static_cast<uint8_t*>(g);
    if (g_on.load() && p[0xc]) {  // the same test: else there is nothing to drop
      PutGeo(p, C, kUnload);
      if (GetCurrentThreadId() != dpass::g_rt.load(std::memory_order_relaxed)) g_unOther.fetch_add(1);
      if (g_inLoop.load()) g_unInLoop.fetch_add(1);
    }
  }
  return g_unload[C](g);
}
void PutShader(void* s, Ev kind) {
  InHook in;
  const Event e = {kind, 1, static_cast<uint8_t*>(s), nullptr};
  if (g_on.load()) Put(&e, 1);
}
uint64_t __fastcall ShLoadHook(void* s, void* a, void* b, void* c) {
  if (!g_on.load(std::memory_order_relaxed)) return g_shLoad(s, a, b, c);
  PutShader(s, kShaderOn);
  const uint64_t r = g_shLoad(s, a, b, c);
  PutShader(s, kShaderOff);
  return r;
}
uint64_t __fastcall ShDownHook(void* s, void* a, void* b, void* c) {
  if (!g_on.load(std::memory_order_relaxed)) return g_shDown(s, a, b, c);
  PutShader(s, kShaderOn);
  const uint64_t r = g_shDown(s, a, b, c);
  PutShader(s, kShaderOff);
  return r;
}

// ---------------------------------------------------------------------------
// What a shader's binders read from an item (metaShader MetaShaderImpl2, its binder map at +0x3c8)
// ---------------------------------------------------------------------------
enum BindKind : uint8_t { kBGeo, kBBase, kBMpa, kBPlace };
struct Param {
  uint32_t off, size;
  int32_t idx;
  uint8_t kind;  // 1 a value; 2 a texture at +8, its aux at +0; 3 a texture at +0
};
struct Binder {
  BindKind kind = kBGeo;
  std::vector<Param> params;
  uint32_t n50 = 0, n68 = 0;
};
struct Plan {
  uint64_t frame = 0, hash = 0;
  Left why = kOurs;
  std::vector<Binder> b;
};
// Where BaseBinder finds a parameter of this type in the item's values. 0: DCS skips it; -1: not known.
inline int ParamAt(int type, uint32_t* off, uint32_t* size) {
  switch (type) {
    case 1: *off = 0x08, *size = 4; return 1;
    case 5: *off = 0x68, *size = 4; return 1;
    case 6: *off = 0x80, *size = 8; return 1;
    case 7: *off = 0x98, *size = 12; return 1;
    case 8: *off = 0xb0, *size = 16; return 1;
    case 9: *off = 0xc8, *size = 24; return 2;
    case 10: *off = 0xe0, *size = 16; return 3;
    case 11: *off = 0xf8, *size = 24; return 2;
    case 12: *off = 0x110, *size = 16; return 3;
    case 14: *off = 0x158, *size = 4; return 1;
    case 15: *off = 0x140, *size = 16; return 1;
    case 2: case 3: case 4: return 0;
    default: return -1;
  }
}
constexpr int kMaxDepth = 64;
// The next node of an MSVC map; null: not a tree.
inline uint8_t* NextNode(uint8_t* node) {
  int k = 0;
  auto* r = Rd<uint8_t*>(node, 0x10);
  if (!r[0x19]) {
    for (auto* l = Rd<uint8_t*>(r, 0); !l[0x19]; l = Rd<uint8_t*>(l, 0)) {
      if (++k > kMaxDepth) return nullptr;
      r = l;
    }
    return r;
  }
  auto* up = Rd<uint8_t*>(node, 8);
  while (!up[0x19] && node == Rd<uint8_t*>(up, 0x10)) {
    if (++k > kMaxDepth) return nullptr;
    node = up, up = Rd<uint8_t*>(up, 8);
  }
  return up;
}
// An MSVC string is exactly this.
inline bool IsText(const uint8_t* s, const char* t) {
  const size_t n = strlen(t);
  return Rd<uint64_t>(s, 0x10) == n && !memcmp(Rd<uint64_t>(s, 0x18) > 15 ? Rd<uint8_t*>(s, 0) : s, t, n);
}
// DCS's context binder hands out what it is asked for from the context. One value is the item's own: its matrix, which DCS's loop writes to
// context +0x98 before every item (type 4; the getter is "lea rax, [rcx+98h]; ret"). Every patch takes it, no instancer does. A record
// reads it live. True when the shader takes that and nothing else from this binder.
bool PlaceOnly(const uint8_t* ss, H& h) {
  static const uint8_t code[] = {0x48, 0x8D, 0x81, 0x98, 0, 0, 0, 0xC3};
  auto* head = Rd<uint8_t*>(ss, 8);
  int n = 0;
  for (auto* q = Rd<uint8_t*>(head, 0); q != head; q = NextNode(q)) {
    if (!q || ++n > 16 || Rd<int32_t>(q, 0x48) != 4 || memcmp(Rd<uint8_t*>(q, 0x50), code, sizeof(code))) return false;
    h.U(Rd<uint64_t>(q, 0x40));
  }
  return n > 0;
}
struct Refused {  // the binders that kept items with DCS, each once: what to look at when a class is refused
  const void* vt[8] = {};
  char name[8][64] = {};
  int n = 0, said = 0;
} g_refused;
void NoteBinder(const void* vt, const uint8_t* key) {
  for (int i = 0; i < g_refused.n; ++i)
    if (g_refused.vt[i] == vt) return;
  if (g_refused.n == 8) return;
  const uint64_t len = Rd<uint64_t>(key, 0x10);
  char* to = g_refused.name[g_refused.n];
  if (len < 64) memcpy(to, Rd<uint64_t>(key, 0x18) > 15 ? Rd<uint8_t*>(key, 0) : key, len);
  g_refused.vt[g_refused.n++] = vt;
}
Left ReadPlanRaw(const uint8_t* impl, Plan& p) {
  H h;
  auto* shader = Rd<uint8_t*>(impl, 0x48);
  auto* table = Rd<uint8_t*>(shader, 0xc8);
  auto* head = Rd<uint8_t*>(impl, 0x3c8);
  h.P(shader), h.P(table);
  int n = 0;
  for (auto* node = Rd<uint8_t*>(head, 0); node != head; node = NextNode(node)) {
    if (!node || ++n > 64) return kShape;
    void* vt = Rd<void*>(Rd<uint8_t*>(node, 0x40), 0);
    auto* ss = Rd<uint8_t*>(node, 0x48);
    h.P(vt), h.P(ss);
    Binder b;
    if (vt == g_env.geo || vt == g_env.subGeo) {
      b.kind = kBGeo;
      for (uint32_t at : {0x50u, 0x68u}) {
        auto *q = Rd<uint8_t*>(ss, at), *e = Rd<uint8_t*>(ss, at + 8);
        if (e < q || e - q > 0x98 * 64) return kShape;
        const auto c = static_cast<uint32_t>((e - q) / 0x98);
        h.U(c);
        for (uint32_t k = 0; k < c; ++k) h.U(Rd<uint64_t>(q, k * 0x98 + 0x88)), h.U(Rd<uint64_t>(q, k * 0x98 + 0x90));
        (at == 0x50u ? b.n50 : b.n68) = c;
      }
    } else if (vt == g_env.matBind || vt == g_env.statBind) {
      b.kind = kBBase;
      auto* ph = Rd<uint8_t*>(ss, 0x10);
      int steps = 0;
      for (auto* q = Rd<uint8_t*>(ph, 0); q != ph; q = Rd<uint8_t*>(q, 0)) {
        if (++steps > 512) return kShape;
        const int type = Rd<int32_t>(q, 0xc0);
        const auto var = Rd<int64_t>(q, 0xb8);
        Param a{};
        a.idx = Rd<int32_t>(q, 0xc4);
        h.U(static_cast<uint32_t>(type)), h.U(static_cast<uint64_t>(var)), h.U(static_cast<uint32_t>(a.idx)), h.U(Rd<uint64_t>(q, 0x108));
        if (type == 13) return kGetter;  // a virtual getter of DCS's gives the value
        const int k = ParamAt(type, &a.off, &a.size);
        if (k < 0) return kParam;
        if (!k) continue;
        if (a.idx < 0 || a.idx > 4096) return kShape;
        a.kind = static_cast<uint8_t>(k);
        if (k > 1) h.U(var >= 0 ? Rd<uint32_t>(table, static_cast<size_t>(var) * 0x50 + 0xc) : ~0u);  // the variable's texture type
        b.params.push_back(a);
      }
    } else if (vt == g_env.mpa) {
      b.kind = kBMpa;
      h.U(Rd<uint64_t>(ss, 0x80));
    } else if (IsText(node + 0x20, "context") && PlaceOnly(ss, h)) {
      b.kind = kBPlace;
    } else {
      NoteBinder(vt, node + 0x20);
      return kContext;  // this binder reads the view or the frame, not the item
    }
    p.b.push_back(std::move(b));
  }
  p.hash = h.v;
  return kOurs;
}
void ReadPlan(const uint8_t* impl, Plan& p) {
  __try {
    p.why = ReadPlanRaw(impl, p);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    p.why = kFault;
  }
}

// ---------------------------------------------------------------------------
// A look at one item
// ---------------------------------------------------------------------------
constexpr int kMaxHold = 24;
struct Span {
  uint32_t at, len;
};
constexpr Span kNums[3] = {{0xb0, 0x10}, {0xd8, 0x2a}, {0x108, 0x20}};  // index count and base; switches per view; instancers: slot per view
constexpr uint32_t kNumBytes = 0x5a;
struct Look {
  uint64_t part[kParts] = {}, live[kLives] = {};
  const void* impl = nullptr;
  const void* hold[kMaxHold] = {};  // places of buffers, in geometry objects, their nodes or arrays; compared with event ranges only
  uint64_t at[kMaxHold] = {}, rest = 0;  // what was read through each, live; the places and counts, which the item's own arrays hold
  int nHold = 0, nTex = 0, due = 0;
  uint8_t num[kNumBytes] = {};      // the item's own numbers as they are, to name the byte that changed
  bool Hold(const void* p, const H& h) {
    if (nHold == kMaxHold) return false;
    hold[nHold] = p, at[nHold++] = h.v;
    return true;
  }
};
inline bool SetReady(const uint8_t* s) { return s && Rd<int32_t>(s, 0x40) == 5 && Rd<void*>(s, 0x20); }  // gb_batch.h
Left LookRaw(const Plan& p, int cls, const uint8_t* mat, const uint8_t* item, const uint8_t* rc, Look& k) {
  H h[kParts], m, rest;
  uint32_t at = 0;
  for (int i = 0; i < (cls ? 3 : 2); ++i) memcpy(k.num + at, item + kNums[i].at, kNums[i].len), at += kNums[i].len;
  h[kNumbers].B(k.num, sizeof(k.num));
  k.impl = Rd<void*>(mat, 0x188);
  h[kMaterial].P(mat), h[kMaterial].P(k.impl), h[kMaterial].B(mat + 8, 0x40), h[kMaterial].U(Rd<uint64_t>(mat, 0x170));
  h[kShader].U(p.hash);

  auto* subs = Rd<uint8_t*>(item, 0xa8 + 0x18);
  auto* geo = Rd<uint8_t*>(item, 0xa8);
  h[kNumbers].P(subs), rest.P(geo);
  if (geo) {
    H g;
    auto* ib = Rd<uint8_t*>(geo, 0);
    g.P(ib);
    if (ib) g.P(Rd<void*>(ib, 0x28)), g.U(Rd<uint32_t>(ib, 0x3c));
    if (!k.Hold(geo, g)) return kShape;
  }
  for (size_t i = 0; i < p.b.size(); ++i) {
    const Binder& b = p.b[i];
    auto* rs = Rd<uint8_t*>(subs, i * 0x10);
    h[kValues].P(rs);
    if (!rs || b.kind == kBPlace) continue;
    if (b.kind == kBGeo) {
      auto *q = Rd<uint8_t*>(rs, 0x08), *e = Rd<uint8_t*>(rs, 0x10);
      if (e < q || e - q > 0x10 * 256) return kShape;
      rest.U(static_cast<uint64_t>(e - q));
      for (; q < e; q += 0x10) {
        auto* o = Rd<uint8_t*>(q, 0);
        rest.P(o), rest.U(Rd<uint64_t>(q, 8));
        if (!o) continue;
        H g;
        auto* buf = Rd<uint8_t*>(o, 8);
        g.P(buf);
        if (buf) g.P(Rd<void*>(buf, 0x130)), g.U(Rd<uint32_t>(buf, 0x150));
        if (!k.Hold(o, g)) return kShape;
      }
      for (int w = 0; w < 2; ++w) {
        auto* arr = Rd<uint8_t*>(rs, w ? 0x38 : 0x20);
        rest.U(arr != nullptr), rest.U(w ? b.n68 : b.n50);
        for (uint32_t n = 0; arr && n < (w ? b.n68 : b.n50); ++n) {
          auto* o = Rd<uint8_t*>(arr, n * 8);
          rest.P(o);
          if (!o) continue;
          H g;
          g.P(Rd<void*>(o, 0));
          if (!k.Hold(o, g)) return kShape;
        }
      }
      rest.U(Rd<uint32_t>(rs, 0x50));
    } else if (b.kind == kBBase) {
      for (const Param& a : b.params) {
        const uint8_t* el = Rd<uint8_t*>(rs, a.off) + static_cast<size_t>(a.idx) * a.size;
        if (a.kind == 1) {
          h[kValues].B(el, a.size);
          continue;
        }
        auto* t = Rd<uint8_t*>(el, a.kind == 2 ? 8 : 0);
        h[kTextures].P(t);
        if (a.kind == 2) h[kTextures].U(Rd<uint64_t>(el, 0));
        if (!t) continue;
        if (Rd<void*>(t, 0) != g_env.tex) return kTexClass;
        // which of its views DCS will take hangs on these
        auto *s = Rd<uint8_t*>(t, 0x198), *q = Rd<uint8_t*>(t, 0x1a0);
        const bool due = SetReady(q);
        m.P(s), m.P(q), m.P(Rd<void*>(t, 0x190)), m.P(Rd<void*>(t, 0x1b8)), m.P(Rd<void*>(t, 0x80)), m.U(SetReady(s)), m.U(due);
        ++k.nTex, k.due += due;
      }
    } else {
      h[kValues].P(Rd<void*>(rs, 0x190));
    }
  }
  k.rest = rest.v, h[kGeometry].U(rest.v);
  for (int i = 0; i < kParts; ++i) k.part[i] = h[i].v;

  k.live[kFlags] = Rd<uint32_t>(item, 0x24), k.live[kViewPtr] = Rd<uint64_t>(item, 0x48);
  if (!cls) {
    H f, pl;
    auto* fade = Rd<uint8_t*>(item, 0x50);
    f.P(fade);
    if (fade && Rd<int64_t>(mat, 0x170) != -1) f.U(Rd<uint64_t>(fade, 0));  // DCS reads it under the same test
    pl.B(rc + 0x98, 0x40), pl.U(Rd<uint64_t>(rc, 0x358)), pl.U(Rd<uint64_t>(rc, 0x378));  // this item's, set by DCS's loop just before
    k.live[kFade] = f.v, k.live[kPlace] = pl.v;
  }
  k.live[kLod] = Rd<uint32_t>(item, 0x58), k.live[kLoaded] = item[0xa0], k.live[kMips] = m.v;
  return kOurs;
}
Left TakeLook(const Plan& p, int cls, const uint8_t* mat, const uint8_t* item, const uint8_t* rc, Look& k) {
  __try {
    return LookRaw(p, cls, mat, item, rc, k);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kFault;
  }
}

// ---------------------------------------------------------------------------
// Counters. The render thread owns g_win; a report is a copy made at a frame boundary when the engine thread asked.
// ---------------------------------------------------------------------------
constexpr int kRunBins = 8;  // 1, 2-3, 4-7, ... 128+
struct Cell {
  uint64_t n[kKinds] = {};                                    // items seen, by kind of frame
  uint64_t ourN = 0, ourTicks = 0, leftN = 0, leftTicks = 0;  // item frames
  uint64_t left[kLefts] = {};                                 // read frames
  uint64_t known = 0;                                         // not the G-buffer: of `ours`, those with a record from there
};
struct Row {
  uint64_t calls[kKinds] = {}, spanTicks = 0;
  uint64_t listed = 0, foreign = 0;  // read frames: items in DCS's list; those of classes our hook does not see
  uint64_t runs[kRunBins] = {}, runItems[kRunBins] = {};
  Cell c[kCls];
};
constexpr int kNotes = 12;
struct Window {
  uint64_t frames = 0, kind[kKinds] = {}, missions = 0, spikes = 0, shared = 0, nested = 0, outside = 0, full = 0;
  int nRefused = 0;
  uint64_t turned[kLefts] = {};  // had a copy, and is now refused for this reason
  uint64_t badLists = 0, bare = 0;  // calls whose lists could not be read; read calls with no item, so with no context to read them by
  Row r[kGroups][kCols];
  uint64_t looks = 0, same = 0, away = 0, lives = 0, texs = 0, due = 0;
  uint64_t by[kParts + 1] = {}, none[kParts + 1] = {}, beside[kParts + 1] = {};  // changed parts: an event explains it; none; only next to a shader reload
  uint64_t liveN[kLives] = {}, liveDiff[kLives] = {};
  uint64_t frees = 0, freesKept = 0, loads = 0, unloads = 0, reloads = 0, redrawn = 0, late = 0, unOther = 0, unInLoop = 0, freeOther = 0, freeInLoop = 0, shaders = 0, shadersSeen = 0, lost = 0;
  int nNotes = 0;
  char note[kNotes][300] = {};
};
struct Rec {                             // of one item address, from its first sight to its free
  uint64_t lastMs = 0, gMs = 0, ev = 0;  // last sight; last sight in the G-buffer; events known at the look
  uint64_t gapMs = 0;                    // longest absence since the last look
  uint64_t frame = 0, lookFrame = 0;
  bool looked = false, judged = false;  // has a copy (sampled items); its inputs were read once (every item)
  Left res = kOurs;                     // what that reading, or the last look, said
  int placeView = -1;
  std::unique_ptr<Look> k;
};
struct GeoEv {
  const uint8_t *p, *owner;
  uint32_t len;
  uint64_t ev;
};

// Render thread only, from here to the hooks
struct CallNow {
  int group = 0, col = 0, kind = 0;
  uint32_t run = 0;
  bool inItem = false, lists = false;  // lists: read, or tried
  const uint8_t* self = nullptr;
};
thread_local CallNow* t_call = nullptr;
Window g_win, g_out;
std::atomic<int> g_report{0};  // 0 idle, 1 asked (engine thread), 2 g_out is filled (render thread)
uint64_t g_frame = 0, g_epochSeen = 1, g_ev = 0, g_ms = 0, g_rng = 1;
int g_sub[dpass::kMaxDepth] = {}, g_nSub = 0;  // the running passes' groups
int g_kind = kIdle, g_at = 16, g_order[16] = {}, g_calls[kGroups] = {};
std::unordered_map<const void*, Rec> g_recs;
std::unordered_map<const void*, Plan> g_plans;
std::unordered_map<const void*, uint64_t> g_shEv;  // shader -> its last event
std::unordered_map<const void*, int> g_shOpen;     // a load or teardown of it is running
std::vector<GeoEv> g_geoEv;
std::unordered_map<const uint8_t*, bool> g_gone;   // geometry that was unloaded; true: loaded again, not seen drawn since
std::vector<const void*> g_layer;                  // this call's items of the instance-layer list, sorted
titem::ViewMap g_map;
const void* g_ftex[8] = {};
uint32_t g_fw[8] = {};
int g_nf = 0;
uint64_t g_spike = ~0ull, g_lostSeen = 0;
std::vector<Event> g_take;
std::unordered_set<const void*> g_left;  // had a copy when a mission event came: freed by it or after it

void Forget(bool mission = false) {  // a mission event or a lost one: every address may be another thing's now
  if (!mission) g_left.clear();
  else for (const auto& [at, q] : g_recs)
    if (q.looked) g_left.insert(at);
  g_recs.clear(), g_plans.clear(), g_shEv.clear(), g_shOpen.clear(), g_geoEv.clear(), g_gone.clear();
}
// Takes in what the hooks wrote. Every event gets a number; a look remembers the number it was made at.
void Drain(Window& w) {
  const uint64_t lost = g_log.lost.load(), before = w.lost;
  w.lost += lost - g_lostSeen, g_lostSeen = lost;
  if (w.lost != before) Forget();  // the lost one may have been a free: no copy made before it may be judged
  if (!g_log.n.load(std::memory_order_acquire)) return;
  g_take.clear();
  AcquireSRWLockExclusive(&g_log.mu);
  g_take.swap(g_log.in);
  g_log.n.store(0, std::memory_order_release);
  ReleaseSRWLockExclusive(&g_log.mu);
  for (const Event& e : g_take) {
    ++g_ev;
    if (e.kind == kFree) {
      ++w.frees, w.freeOther += e.where & 1, w.freeInLoop += e.where >> 1;
      auto it = g_recs.find(e.p);
      if (it != g_recs.end()) w.freesKept += it->second.looked, g_recs.erase(it);
      else if (g_left.erase(e.p)) ++w.freesKept, ++w.late;
    } else if (e.kind == kShaderOn || e.kind == kShaderOff) {
      g_shEv[e.p] = g_ev;
      int& open = g_shOpen[e.p];
      open = (std::max)(0, open + (e.kind == kShaderOn ? 1 : -1));  // an end whose start was forgotten is none
      if (e.kind == kShaderOn) ++w.shaders, w.shadersSeen += g_plans.erase(e.p);
    } else {
      if (g_geoEv.size() < kMaxLog) g_geoEv.push_back({e.p, e.owner, e.len, g_ev});
      else ++w.lost, Forget();
      if (e.p != e.owner) continue;  // a node of its list
      if (e.kind == kUnload) {
        ++w.unloads, g_gone[e.p] = false;
      } else if (e.kind == kLoadOff) {
        ++w.loads;
        auto it = g_gone.find(e.p);
        if (it != g_gone.end() && !it->second) ++w.reloads, it->second = true;
      }
    }
  }
}

const Plan& PlanOf(const uint8_t* impl) {  // read anew in every frame: a list edited in place must show
  Plan& p = g_plans[impl];
  if (p.frame != g_frame) {
    p = Plan{};
    p.frame = g_frame;
    ReadPlan(impl, p);
  }
  return p;
}

struct Head {
  void *mvt, *ivt, *impl;
  const uint8_t* mat;
  bool pred;
};
bool HeadOf(const uint8_t* mat, const uint8_t* item, Head* h) {
  __try {
    h->mvt = Rd<void*>(mat, 0), h->ivt = Rd<void*>(item, 0), h->mat = Rd<uint8_t*>(item, 8), h->impl = Rd<void*>(mat, 0x188);
    h->pred = Rd<void*>(item, 0x70) != Rd<void*>(item, 0x78);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
// Could our code draw it? Nothing here depends on the item's history.
Left Classify(int group, int cls, const uint8_t* mat, const uint8_t* item, const Plan** plan) {
  Head h;
  if (!HeadOf(mat, item, &h)) return kFault;
  if (h.ivt != g_env.item[0] && h.ivt != g_env.item[1]) return kClass;  // exactly what ReadLists counts as foreign
  if (h.mvt != g_env.mat[cls] || h.ivt != g_env.item[cls] || h.mat != mat || !h.impl) return kShape;
  if (group == 0 && std::binary_search(g_layer.begin(), g_layer.end(), static_cast<const void*>(item))) return kLayer;
  if (h.pred) return kPredicate;  // a function of DCS's decides about it
  auto it = g_shOpen.find(h.impl);
  if (it != g_shOpen.end() && it->second > 0) return kReload;
  const Plan& p = PlanOf(static_cast<const uint8_t*>(h.impl));
  *plan = &p;
  return p.why;
}

bool HadEvent(const void* hold, uint64_t since, const uint8_t** owner) {
  for (size_t i = g_geoEv.size(); i-- && g_geoEv[i].ev > since;) {
    const GeoEv& e = g_geoEv[i];
    const auto at = reinterpret_cast<uintptr_t>(hold), p = reinterpret_cast<uintptr_t>(e.p);
    if (at >= p && at - p < e.len) return *owner = e.owner, true;
  }
  return false;
}
// Every place whose buffer changed had an event of its own since the old look. Asked only when the places are the same.
bool GeoExplained(const Look& a, const Look& b, uint64_t since) {
  bool all = true;
  for (int n = 0; n < a.nHold; ++n) {
    if (a.at[n] == b.at[n]) continue;
    const uint8_t* owner = nullptr;
    if (!HadEvent(a.hold[n], since, &owner)) {
      all = false;
      continue;
    }
    auto g = g_gone.find(owner);  // unloaded, loaded again, and now drawn with its new buffers
    if (g != g_gone.end() && g->second) ++g_win.redrawn, g_gone.erase(g);
  }
  return all;
}
// Which object holds this address: the nearest address before it that stands for a vtable of the terrain module (an object's start).
// "etg+<class>/<offset>", or "-": then it lies in memory of its own, such as an array. Reads up to 0x130 bytes before it, guarded.
void OwnerOf(const void* hold, char* out, size_t n) {
  strcpy_s(out, n, "-");
  HMODULE m = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(g_env.item[0]), &m)) return;
  __try {
    auto* base = reinterpret_cast<const uint8_t*>(m);
    const uint32_t size = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + Rd<int32_t>(base, 0x3c))->OptionalHeader.SizeOfImage;
    auto* at = reinterpret_cast<const uint8_t*>(reinterpret_cast<uintptr_t>(hold) & ~uintptr_t{7});
    for (uint32_t back = 0; back < 0x130; back += 8) {
      const auto v = Rd<uint64_t>(at - back, 0) - reinterpret_cast<uintptr_t>(base);
      if (v < size) return void(snprintf(out, n, "etg+%llx/%x", static_cast<unsigned long long>(v), back));
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}
void Note(int part, bool beside, const Look& a, const Look& b, int cls, const Rec& r, const void* item) {
  if (g_win.nNotes >= kNotes) return;
  uint32_t off = 0;
  int was = 0, is = 0;
  for (uint32_t i = 0, n = 0; part == kNumbers && n < 3 && !off; i += kNums[n++].len)
    for (uint32_t q = 0; q < kNums[n].len && !off; ++q)
      if (a.num[i + q] != b.num[i + q]) off = kNums[n].at + q, was = a.num[i + q], is = b.num[i + q];
  char* to = g_win.note[g_win.nNotes++];
  constexpr size_t size = sizeof(g_win.note[0]);
  int len = snprintf(to, size, "part=%s beside=%d cls=%s item=%p shader=%p at=0x%x byte=%02x->%02x events=%llu ms=%llu hold=%d/%d",
                     kPartNames[part], beside ? 1 : 0, kClsNames[cls], item, b.impl, off, was, is, static_cast<unsigned long long>(g_ev - r.ev),
                     static_cast<unsigned long long>(r.gapMs), a.nHold, b.nHold);
  if (part != kBuffers) return;
  // the changed buffers without an event: number in the item, where they hang
  for (int n = 0, said = 0; n < (std::min)(a.nHold, b.nHold) && said < 3; ++n) {
    const uint8_t* owner = nullptr;
    if (a.at[n] == b.at[n] || HadEvent(a.hold[n], r.ev, &owner)) continue;
    char who[40];
    OwnerOf(a.hold[n], who, sizeof(who));
    ++said, len += snprintf(to + len, size - len, " h%d=%s", n, who);
  }
}
inline bool Changed(const Look& a, const Look& b) { return memcmp(a.part, b.part, sizeof(a.part)) || (a.nHold == b.nHold && memcmp(a.at, b.at, sizeof(a.at))); }
void Compare(Rec& r, const Look& k, int cls, const void* item) {
  ++g_win.looks, g_win.away += r.gapMs >= kAwayMs;
  if (k.part[kGeometry] == r.k->part[kGeometry] && k.nHold == r.k->nHold && memcmp(k.at, r.k->at, sizeof(k.at))) {
    const bool why = GeoExplained(*r.k, k, r.ev);
    ++(why ? g_win.by : g_win.none)[kBuffers];
    if (!why) Note(kBuffers, false, *r.k, k, cls, r, item);
  }
  if (!memcmp(k.part, r.k->part, sizeof(k.part))) {
    ++g_win.same;
    return;
  }
  auto was = g_shEv.find(r.k->impl);
  const bool shader = was != g_shEv.end() && was->second > r.ev;
  for (int i = 0; i < kParts; ++i) {
    if (k.part[i] == r.k->part[i]) continue;
    const bool why = shader && i == kShader;
    if (why) {
      ++g_win.by[i];
    } else {
      const bool beside = shader && i != kNumbers;  // the shader was reloaded, which would have dropped the record, but does not say why this changed
      ++(beside ? g_win.beside : g_win.none)[i];
      Note(i, beside, *r.k, k, cls, r, item);
    }
  }
}
// The item's record: found, or made at its first sight. One in 8 is looked at, once a frame; the others once, for what only their inputs
// tell (a texture of another class). What the item is now.
Left See(int group, int col, int cls, const uint8_t* mat, const uint8_t* item, const uint8_t* rc, const Plan& p, Cell& c) {
  auto it = g_recs.find(item);
  if (it == g_recs.end()) {
    if (g_recs.size() >= kMaxItems) return ++g_win.full, kShape;
    Rec& r = g_recs[item];
    r.lastMs = g_ms, r.frame = g_frame;
    if (group == 0) r.gMs = g_ms;
    g_left.erase(item);  // the address has a new life, so its old one is over without a free that was seen
    return kFresh;
  }
  it->second.gapMs = (std::max)(it->second.gapMs, g_ms - it->second.lastMs);
  if (!it->second.judged && !Sampled(item)) {
    Look k;
    it->second.res = TakeLook(p, cls, mat, item, rc, k), it->second.judged = true;
  } else if (Sampled(item) && it->second.lookFrame != g_frame && (group == 0 || g_ms - it->second.gMs > kSameMs)) {
    // in the G-buffer, where the live fields are counted; elsewhere only an item the G-buffer does not draw now
    auto k = std::make_unique<Look>();
    const Left res = it->second.res = TakeLook(p, cls, mat, item, rc, *k);
    it->second.judged = true, it->second.lookFrame = g_frame;
    if (res == kOurs) {
      const bool changed = it->second.looked && Changed(*k, *it->second.k);
      if (changed) {  // an event that came before this call but was not taken in yet. It may be this very item's free
        Drain(g_win);
        it = g_recs.find(item);
        if (it == g_recs.end()) return kFresh;
      }
      Rec& r = it->second;
      ++g_win.lives, g_win.texs += k->nTex, g_win.due += k->due != 0;
      if (r.looked) {
        Compare(r, *k, cls, item);
        for (int i = 0; group == 0 && i < kLives; ++i) {
          if (cls && (i == kFade || i == kPlace)) continue;  // patches only
          if (i == kPlace && r.placeView != col) continue;   // each view has its own origin
          ++g_win.liveN[i], g_win.liveDiff[i] += k->live[i] != r.k->live[i];
        }
      }
      r.k = std::move(k), r.looked = true, r.ev = g_ev, r.gapMs = 0, r.placeView = group == 0 ? col : -1;
    }
  }
  Rec& r = it->second;
  const Left res = r.judged ? r.res : kFresh;  // not read yet: the G-buffer will
  if (group && res == kOurs && r.gMs && g_ms - r.gMs <= kSameMs) ++c.known;
  r.lastMs = g_ms, r.frame = g_frame;
  if (group == 0) r.gMs = res == kOurs ? g_ms : 0;
  return res;
}

bool Known(const void* item) {  // seen in a read frame, and its inputs allow it
  auto it = g_recs.find(item);
  return it != g_recs.end() && it->second.judged && it->second.res == kOurs;
}

inline void EndRun(Row& r, CallNow& c) {
  if (!c.run) return;
  unsigned long b = 0;
  _BitScanReverse(&b, c.run);
  b = (std::min)(b, static_cast<unsigned long>(kRunBins - 1));
  ++r.runs[b], r.runItems[b] += c.run, c.run = 0;
}

// It had a copy, so it was ours, and is now refused: what decides that had no event either. Once each time.
void Turned(const void* item, Left why) {
  auto it = g_recs.find(item);
  if (it == g_recs.end() || !it->second.looked) return;
  ++g_win.turned[why];
  if (why != kLayer && why != kReload) it->second.looked = false, it->second.k.reset();
}
bool Lists(const uint8_t* self, const uint8_t* ctx, int group, Row& r, bool count);
void Item(MatFn next, int cls, void* mat, void* item, void* ctx, void* rend) {
  CallNow* c = t_call;
  if (!c) return next(mat, item, ctx, rend);
  if (c->inItem) return ++g_win.nested, next(mat, item, ctx, rend);
  Row& row = g_win.r[c->group][c->col];
  Cell& cell = row.c[cls];
  ++cell.n[c->kind];
  if (c->kind == kSpan) return next(mat, item, ctx, rend);
  if (!g_on.load(std::memory_order_relaxed)) return next(mat, item, ctx, rend);  // switched off, or DCS closing, inside this loop: read no more
  c->inItem = true;
  if (!c->lists) {  // the first item: DCS has not passed the list's end, and nothing of it has changed since the call began
    c->lists = true;
    if (!Lists(c->self, static_cast<uint8_t*>(ctx), c->group, row, c->kind == kRead)) ++g_win.badLists;
  }
  auto *m = static_cast<uint8_t*>(mat), *i = static_cast<uint8_t*>(item);
  const Plan* p = nullptr;
  if (c->kind == kItem) {
    const uint64_t t = __rdtsc();
    next(mat, item, ctx, rend);
    const uint64_t dt = __rdtsc() - t;
    if (!g_on.load()) return void(c->inItem = false);  // switched off meanwhile: not asked what it was
    if (dt > g_spike) ++g_win.spikes;
    else if (Classify(c->group, cls, m, i, &p) == kOurs && Known(i)) ++cell.ourN, cell.ourTicks += dt;
    else ++cell.leftN, cell.leftTicks += dt;
  } else {
    Left why = Classify(c->group, cls, m, i, &p);
    if (why == kOurs) why = See(c->group, c->col, cls, m, i, static_cast<uint8_t*>(ctx), *p, cell);
    ++cell.left[why];
    if (why != kOurs && why != kFresh) Turned(i, why);
    if (why == kOurs) ++c->run;
    else EndRun(row, *c);
    next(mat, item, ctx, rend);
  }
  c->inItem = false;
}

const void* DepthNow(uint32_t* width) {  // the bound depth texture: an identity only, DCS holds its targets
  ID3D11Device* dev = perfmon::DcsDevice();
  if (!dev) return nullptr;
  ID3D11DeviceContext* c = nullptr;
  dev->GetImmediateContext(&c);
  dev->Release();
  if (!c) return nullptr;
  ID3D11DepthStencilView* d = nullptr;
  c->OMGetRenderTargets(0, nullptr, &d);
  c->Release();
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
const void* (*g_depthNow)(uint32_t*) = &DepthNow;  // the tests put their own in
int SeeView() {
  uint32_t w = 0;
  const void* t = g_depthNow(&w);
  if (!t) return 4;
  int i = 0;
  while (i < g_nf && g_ftex[i] != t) ++i;
  if (i == g_nf && g_nf < 8) g_ftex[g_nf] = t, g_fw[g_nf] = w, ++g_nf;
  return g_map.Lookup(t);
}

// DCS's two lists of this call, as its own loop reads them (terrain_list.h): the instance-layer list, drawn without the loaded test,
// and the groups. `ctx` is the context its items get: the render call has another one. Of an item only its vtable, next to the material DCS reads for every listed item.
constexpr uint32_t kMaxList = 1u << 16;
constexpr DWORD kTooLong = 0xE0515601;  // ours: such a list counts as not read
void ReadLists(const uint8_t* self, const uint8_t* ctx, int group, Row& r, bool count) {
  auto *b = Rd<uint8_t*>(self, 0x48), *e = Rd<uint8_t*>(self, 0x50);
  const size_t n = group == 0 && b && e > b ? static_cast<size_t>(e - b) / tahead::kRecSize : 0;
  if (n > kMaxList) RaiseException(kTooLong, 0, 0, nullptr);
  for (size_t i = 0; i < n; ++i)
    if (auto* it = Rd<const void*>(b, i * tahead::kRecSize + tahead::kRecItem)) g_layer.push_back(it);
  std::sort(g_layer.begin(), g_layer.end());
  if (!count) return;
  auto *g = Rd<uint8_t*>(self, tahead::kGroups), *ge = Rd<uint8_t*>(self, tahead::kGroups + 8);
  auto* skip = Rd<uint8_t*>(ctx, tahead::kCtxSkip);
  size_t room = kMaxList;
  for (size_t k = 0; g < ge; ++k, g += tahead::kGroupSize) {
    if (skip && k < tahead::kSkipGroups && skip[k]) continue;
    auto *q = Rd<uint8_t*>(g, tahead::kGroupItems), *qe = Rd<uint8_t*>(g, tahead::kGroupItems + 8);
    for (; q < qe; q += tahead::kRecSize) {
      if (!room--) RaiseException(kTooLong, 0, 0, nullptr);
      auto* it = Rd<uint8_t*>(q, tahead::kRecItem);
      if (!it) continue;
      void* vt = Rd<void*>(it, 0);
      ++r.listed, r.foreign += vt != g_env.item[0] && vt != g_env.item[1];
    }
  }
}
bool Lists(const uint8_t* self, const uint8_t* ctx, int group, Row& r, bool count) {
  g_layer.clear();
  __try {
    ReadLists(self, ctx, group, r, count);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

inline bool OnRt() { return GetCurrentThreadId() == dpass::g_rt.load(std::memory_order_relaxed); }
void Render(TerrFn next, void* self, int shading, void* ctx, uint32_t flags) {
  if (!g_on.load(std::memory_order_relaxed) || t_call || !OnRt()) return next(self, shading, ctx, flags);
  InHook in;
  if (!g_on.load() || !g_frame) return next(self, shading, ctx, flags);
  int group = titem::GroupOf(dpass::g_cur);
  if (group > 2) group = g_nSub > 0 ? g_sub[(std::min)(g_nSub, dpass::kMaxDepth) - 1] : kGroups;
  if (group >= kGroups) return ++g_win.outside, next(self, shading, ctx, flags);
  struct Inside {
    const bool was = g_inLoop.exchange(true);  // a call inside another one leaves the flag to it
    ~Inside() { g_inLoop.store(was); }
  } inside;
  CallNow c;
  c.group = group, c.kind = g_kind;
  c.col = group == 0 ? SeeView() : (std::min)(g_calls[group]++, kCols - 1);
  Row& r = g_win.r[group][c.col];
  ++r.calls[c.kind];
  if (c.kind == kIdle) return next(self, shading, ctx, flags);
  if (c.kind != kSpan) {
    Drain(g_win);
    c.self = static_cast<uint8_t*>(self);
  }
  t_call = &c;
  const uint64_t t = __rdtsc();
  next(self, shading, ctx, flags);
  const uint64_t dt = __rdtsc() - t;
  t_call = nullptr;
  if (c.kind == kSpan) r.spanTicks += dt;
  if (c.kind == kRead) EndRun(r, c), g_win.bare += !c.lists;
}
const tslots::Observer kObserver = {"own terrain census", &Render, &Item};

constexpr int kQuota[kKinds] = {8, 2, 2, 4};  // of 16 frames
int NextKind() {
  if (g_at == 16) {
    int n = 0;
    for (int k = 0; k < kKinds; ++k)
      for (int i = 0; i < kQuota[k]; ++i) g_order[n++] = k;
    for (int i = 15; i > 0; --i) {
      g_rng ^= g_rng << 13, g_rng ^= g_rng >> 7, g_rng ^= g_rng << 17;
      std::swap(g_order[i], g_order[g_rng % static_cast<uint64_t>(i + 1)]);
    }
    g_at = 0;
  }
  return g_order[g_at++];
}
// dpass, every pass begin and end. Only the name is read, while the pass runs.
void OnPass(const void* pass, bool begin, int depth) {
  if (!g_on.load(std::memory_order_relaxed)) return;
  InHook in;
  if (!g_on.load()) return;
  if (begin && depth == 0) g_nSub = 0;
  if (!begin) {
    g_nSub -= g_nSub > 0;
    return;
  }
  char name[40];
  dpass::InlineNameRaw(pass, name, sizeof(name));
  if (g_nSub < dpass::kMaxDepth) g_sub[g_nSub] = SubGroup(dpass::BucketOf(pass), name);
  ++g_nSub;
}
// dpass, the first pass of a frame.
void OnFrame(uint64_t) {
  if (!g_on.load(std::memory_order_relaxed)) return;
  InHook in;
  if (!g_on.load()) return;
  const uint64_t ep = g_epoch.load(std::memory_order_acquire);
  Drain(g_win);
  if (ep != g_epochSeen) g_win.missions += ep - g_epochSeen, g_epochSeen = ep, Forget(true), g_map = titem::ViewMap{};
  else g_map.Learn(g_ftex, g_fw, g_nf);
  g_nf = 0;
  for (int& n : g_calls) n = 0;
  if (g_report.load(std::memory_order_acquire) == 1) {
    g_win.unOther = g_unOther.exchange(0), g_win.unInLoop = g_unInLoop.exchange(0);
    g_out = g_win, g_out.nRefused = g_refused.n;
    g_win = Window{};
    g_report.store(2, std::memory_order_release);
  }
  ++g_frame, g_ms = GetTickCount64(), g_kind = NextKind();
  if (g_kind == kRead) g_turn += g_turnStep;
  ++g_win.frames, ++g_win.kind[g_kind];
  g_win.shared += tslots::g_want.load(std::memory_order_relaxed) != 0;
}

// ---------------------------------------------------------------------------
// Lines (tools/live/readers/readout_towncensus.py): the rows of passes that ran, how many did not, and the number of lines, so that a missing one shows
// ---------------------------------------------------------------------------
std::vector<std::string> Lines(const Window& w, double sec, int block, bool last, double tscUs, double itemNs, double spanNs) {
  auto ull = [](uint64_t x) { return static_cast<unsigned long long>(x); };
  auto us = [&](uint64_t ticks) { return static_cast<double>(ticks) / tscUs; };
  auto list = [](const uint64_t* v, int n) {
    std::string s;
    for (int i = 0; i < n; ++i) s += (i ? "/" : "") + std::to_string(v[i]);
    return s;
  };
  std::vector<std::string> out;
  char b[900];
  snprintf(b, sizeof(b),
           "own census: block=%d sec=%.1f last=%d frames=%llu kinds=%s missions=%llu spikes=%llu shared=%llu nested=%llu outside=%llu full=%llu badlists=%llu bare=%llu item_ns=%.2f "
           "span_ns=%.2f",
           block, sec, last ? 1 : 0, ull(w.frames), list(w.kind, kKinds).c_str(), ull(w.missions), ull(w.spikes), ull(w.shared), ull(w.nested),
           ull(w.outside), ull(w.full), ull(w.badLists), ull(w.bare), itemNs, spanNs);
  out.push_back(b);
  int empty = 0;
  for (int g = 0; g < kGroups; ++g)
    for (int v = 0; v < kCols; ++v) {
      const Row& r = w.r[g][v];
      if (!(r.calls[0] | r.calls[1] | r.calls[2] | r.calls[3])) {
        ++empty;
        continue;
      }
      snprintf(b, sizeof(b), "own census row: block=%d group=%s col=%d calls=%s span_us=%.1f listed=%llu foreign=%llu runs=%s in=%s", block, kGroupNames[g], v,
               list(r.calls, kKinds).c_str(), us(r.spanTicks), ull(r.listed), ull(r.foreign), list(r.runs, kRunBins).c_str(),
               list(r.runItems, kRunBins).c_str());
      out.push_back(b);
      for (int c = 0; c < kCls; ++c) {
        const Cell& x = r.c[c];
        snprintf(b, sizeof(b), "own census cell: block=%d group=%s col=%d cls=%s n=%s our=%llu our_us=%.1f left=%llu left_us=%.1f why=%s known=%llu", block,
                 kGroupNames[g], v, kClsNames[c], list(x.n, kKinds).c_str(), ull(x.ourN), us(x.ourTicks), ull(x.leftN), us(x.leftTicks),
                 list(x.left, kLefts).c_str(), ull(x.known));
        out.push_back(b);
      }
    }
  snprintf(b, sizeof(b), "own census looks: block=%d looks=%llu same=%llu away=%llu by=%s none=%s beside=%s bufs=%llu/%llu turned=%s reads=%llu live=%s of=%s tex=%llu due=%llu", block, ull(w.looks),
           ull(w.same), ull(w.away), list(w.by, kParts).c_str(), list(w.none, kParts).c_str(), list(w.beside, kParts).c_str(), ull(w.by[kBuffers]), ull(w.none[kBuffers]), list(w.turned, kLefts).c_str(), ull(w.lives), list(w.liveDiff, kLives).c_str(),
           list(w.liveN, kLives).c_str(), ull(w.texs), ull(w.due));
  out.push_back(b);
  snprintf(b, sizeof(b),
           "own census events: block=%d frees=%llu kept=%llu loads=%llu unloads=%llu reloads=%llu redrawn=%llu late=%llu un_other=%llu un_inloop=%llu shaders=%llu shaders_seen=%llu "
           "lost=%llu free_other=%llu free_inloop=%llu", block,
           ull(w.frees), ull(w.freesKept), ull(w.loads), ull(w.unloads), ull(w.reloads), ull(w.redrawn), ull(w.late), ull(w.unOther), ull(w.unInLoop), ull(w.shaders), ull(w.shadersSeen), ull(w.lost), ull(w.freeOther), ull(w.freeInLoop));
  out.push_back(b);
  for (int i = 0; i < w.nNotes; ++i) {
    snprintf(b, sizeof(b), "own census no event: block=%d %s", block, w.note[i]);
    out.push_back(b);
  }
  snprintf(b, sizeof(b), "own census end: block=%d empty=%d lines=%zu", block, empty, out.size() + 1);
  out.push_back(b);
  return out;
}

// Is this window worth flying on? "" when good; `*full`: it had enough of the G-buffer to be judged whole. A list or an event lost spoils
// every window. A class refused as a whole, or a list with less than half of what was drawn from it (DCS's loop may run more than once),
// is a fault of ours and not a finding.
constexpr uint64_t kFullFrames = 10, kFullItems = 1000;
std::string SelfCheck(const Window& w, bool* full) {
  char b[200];
  uint64_t calls = 0, listed = 0, drawn[kCls] = {}, all = 0, layer = 0, fault = 0;
  for (const auto& g : w.r)
    for (const Row& r : g) calls += r.calls[kItem] + r.calls[kRead];
  if (w.badLists) return snprintf(b, sizeof(b), "DCS's item list could not be read in %llu of %llu calls", static_cast<unsigned long long>(w.badLists), static_cast<unsigned long long>(calls)), b;
  if (w.lost) return snprintf(b, sizeof(b), "%llu events were lost", static_cast<unsigned long long>(w.lost)), b;
  for (const Row& r : w.r[0]) {
    listed += r.listed;
    for (int c = 0; c < kCls; ++c) drawn[c] += r.c[c].n[kRead], layer += r.c[c].left[kLayer], fault += r.c[c].left[kFault];
  }
  for (uint64_t n : drawn) all += n;
  *full = w.kind[kRead] >= kFullFrames && *std::min_element(drawn, drawn + kCls) >= kFullItems;
  if (!*full) return "";
  if ((listed + layer) * 2 < all) return snprintf(b, sizeof(b), "DCS's list holds %llu G-buffer items, but %llu were drawn", static_cast<unsigned long long>(listed + layer), static_cast<unsigned long long>(all)), b;
  if (fault * 100 >= all) return snprintf(b, sizeof(b), "%llu of %llu G-buffer items could not be read", static_cast<unsigned long long>(fault), static_cast<unsigned long long>(all)), b;
  for (int c = 0; c < kCls; ++c) {
    uint64_t left[kLefts] = {};
    for (const Row& r : w.r[0])
      for (int i = 0; i < kLefts; ++i) left[i] += r.c[c].left[i];
    if (left[kOurs]) continue;
    if ((left[kLayer] + left[kPredicate] + left[kFresh] + left[kReload]) * 2 > drawn[c]) {  // the scene may be so: wait for another
      *full = false;
      continue;
    }
    const auto top = static_cast<int>(std::max_element(left, left + kLefts) - left);
    return snprintf(b, sizeof(b), "every %s item is refused, most for reason %d of `why`", kClsNames[c], top), b;
  }
  return "";
}

// ---------------------------------------------------------------------------
// Install, Tick (engine thread)
// ---------------------------------------------------------------------------
constexpr int kOwnSlots = 8;
struct Slots {
  slotres::Slot item[3], own[kOwnSlots];
};
// Everything through the resolver's engine `e` on the images given (production: the payload's, under its lock). "" or why not.
std::string ResolveIn(resolve::Engine& e, const uint8_t* etg, const uint8_t* ms, const uint8_t* dx, Slots* s, Env* env) {
  namespace rg = resolve::gen;
  std::string line;
  const uint8_t* bases[rg::kModuleCount] = {};
  bases[rg::kedterrainGraphics41] = etg, bases[rg::kmetaShader] = ms, bases[rg::kdx11backend] = dx;
  if (const char* why = tslots::ResolveIn(e, etg, s->item, &line)) return why;
  if (const char* why = slotres::Lever(e, rg::kLeverOwnCensus, bases, &line)) return why;
  const uint16_t deps[kOwnSlots] = {rg::ETG_matItemDtor,   rg::ETG_instItemDtor,         rg::ETG_geoAsynchLoad, rg::ETG_geoStructAsynchLoad,
                                    rg::ETG_geoAsynchUnload, rg::ETG_geoStructAsynchUnload, rg::MS_shaderLoad,     rg::MS_shaderTeardown};
  for (int i = 0; i < kOwnSlots; ++i) {
    s->own[i] = slotres::At(e, i < 6 ? etg : ms, deps[i]);
    if (!s->own[i].ok()) return "a vtable slot has no write grant";
    if (*s->own[i].slot != s->own[i].fn || SlotOriginal(s->own[i].slot) != s->own[i].fn) return "a vtable slot does not hold DCS's verified function";
  }
  auto at = [&](const uint8_t* base, uint16_t d) { return static_cast<void*>(const_cast<uint8_t*>(base) + e.Dep(d).rva); };
  env->item[0] = at(etg, rg::ETG_matItemVtbl), env->item[1] = at(etg, rg::ETG_instItemVtbl);
  env->mat[0] = at(etg, rg::ETG_metaMaterialVtbl), env->mat[1] = at(etg, rg::ETG_instancerVtbl);
  env->geo = at(etg, rg::ETG_geometryBinderVtbl), env->subGeo = at(etg, rg::ETG_subGeometryBinderVtbl);
  env->matBind = at(etg, rg::ETG_materialBinderVtbl), env->mpa = at(etg, rg::ETG_paramsArrayBinderVtbl);
  env->statBind = at(ms, rg::MS_staticBinderVtbl), env->tex = at(dx, rg::DX_textureVtbl);
  return "";
}
void* const kOwnHooks[kOwnSlots] = {reinterpret_cast<void*>(&DtorHook<0>), reinterpret_cast<void*>(&DtorHook<1>),   reinterpret_cast<void*>(&LoadHook<0>),
                                    reinterpret_cast<void*>(&LoadHook<1>), reinterpret_cast<void*>(&UnloadHook<0>), reinterpret_cast<void*>(&UnloadHook<1>),
                                    reinterpret_cast<void*>(&ShLoadHook),  reinterpret_cast<void*>(&ShDownHook)};
bool Closing() { return g_exit.load() || qvexit::g_exiting.load(); }  // DCS is closing: nothing is written from here
slotres::Slot g_hooked[kOwnSlots];
int g_nHooked = 0;
bool HookAll(const Slots& s) {
  for (int i = 0; i < kOwnSlots; ++i) {
    void* was = nullptr;
    if (Closing() || !slotres::Hook(s.own[i], kOwnHooks[i], &was)) return false;
    g_hooked[g_nHooked] = s.own[i];
    g_hooked[g_nHooked++].fn = was;        // what goes back is what the write took out
    if (was != s.own[i].fn) return false;  // and it must be what was verified
  }
  return true;
}
bool StillOurs() {  // all eleven
  bool all = tslots::Held();
  for (int i = 0; i < g_nHooked; ++i) all = all && tslots::Holds(g_hooked[i].slot, kOwnHooks[i]);
  return all;
}
void Unhook() {
  while (g_nHooked > 0) {
    const slotres::Slot& s = g_hooked[--g_nHooked];
    if (tslots::Holds(s.slot, kOwnHooks[g_nHooked])) UnhookSlot(s.slot, s.fn);  // else another part's now, or its module is gone
  }
}
// Hooks out, then every hook of ours seen to have left. False: one is still in; nothing may be reset yet. The originals stay: a late
// call passes on.
bool Leave(int waitMs) {
  g_on = false;
  Unhook();
  if (!tslots::RemoveObserver(&kObserver, waitMs)) return false;
  for (int i = 0; g_inHook.load(); ++i) {
    if (i >= waitMs) return false;
    Sleep(1);
  }
  return true;
}
void ResetAll() {  // only when no hook is in
  Forget();
  g_refused = Refused{}, g_turn = 0;
  g_map = titem::ViewMap{};
  g_win = Window{}, g_out = Window{}, g_report = 0;
  g_frame = 0, g_ev = 0, g_at = 16, g_nf = 0, g_nSub = 0, g_kind = kIdle, g_epochSeen = g_epoch.load();
  g_rng = __rdtsc() | 1;
  AcquireSRWLockExclusive(&g_log.mu);
  g_log.in = {}, g_log.n = 0, g_log.lost = 0;
  ReleaseSRWLockExclusive(&g_log.mu);
  g_take = {}, g_lostSeen = 0;
  g_unOther = g_unInLoop = 0;
}

// Ticks of ours in one timed item (the clock around an empty call, less that call) and in one item of a span (this observer around an empty call, less that call; the
// shared hook's own part is tslots::g_hookTicks). Before anything of ours is on.
__declspec(noinline) void __fastcall EmptyItem(void*, void*, void*, void*) { tslots::g_emptySink = 0; }
void OwnTicks(double* item, double* span) {
  MatFn volatile fn = &EmptyItem;
  void (*volatile mine)(MatFn, int, void*, void*, void*, void*) = &Item;
  CallNow c;
  c.kind = kSpan;
  int64_t clock = INT64_MAX;
  uint64_t best[2] = {~0ull, ~0ull};
  for (int rep = 0; rep < 40; ++rep) {  // around an empty call, as in flight; batches, since the counter moves in steps on some CPUs
    int64_t sum = 0;
    for (int i = 0; i < 500; ++i) {
      const uint64_t t = __rdtsc();
      fn(nullptr, nullptr, nullptr, nullptr);
      sum += static_cast<int64_t>(__rdtsc() - t);
    }
    clock = (std::min)(clock, sum);
  }
  t_call = &c;
  for (int rep = 0; rep < 40; ++rep) {
    const bool own = rep & 1;
    const uint64_t t = __rdtsc();
    for (int i = 0; i < 500; ++i) own ? mine(fn, 0, nullptr, nullptr, nullptr, nullptr) : fn(nullptr, nullptr, nullptr, nullptr);
    best[own] = (std::min)(best[own], static_cast<uint64_t>(__rdtsc() - t));
  }
  t_call = nullptr;
  g_win = Window{};
  *item = (std::max)(0.0, (static_cast<double>(clock) - static_cast<double>(best[0])) / 500),  // less the empty call itself
  *span = best[1] > best[0] ? static_cast<double>(best[1] - best[0]) / 500 : 0.0;
}

struct Keys {
  bool on = false;
  int logSec = 10, block = 0;
};
struct TickState {
  bool in = false, leaving = false, asked = false, askedLast = false;
  int block = 0, askedBlock = 0;
  ULONGLONG last = 0, retry = 0;
  double askedSec = 0, tscUs = 0, itemNs = 0, spanNs = 0;
  std::string why;
  bool good = false;                  // one full window passed the self check
};
TickState g_t;
bool g_stopped = false;  // the self check stopped it: not again before the key was 0
bool Wanted() { return g_t.in; }
bool (*g_hookAll)(const Slots&) = &HookAll;  // the tests put their own in

std::string Install(double tscHz) {
  auto* etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  auto* ms = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"metaShader.dll"));
  auto* dx = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"dx11backend.dll"));
  if (!etg || !ms || !dx) return "edterrainGraphics41, metaShader or dx11backend not loaded";
  const tslots::Pin pin(etg, ms, dx);
  if (!pin.m[0] || !pin.m[1] || !pin.m[2]) return "a module is being unloaded";
  if (tscHz <= 0) return "no TSC rate";
  if (!dpass::g_rt.load()) return "no pass seen yet";
  if (tslots::g_want.load()) return "the terrain item loops' timer ([D3D] TerrainPrefetchSpanSec) is on";
  if (g_inHook.load()) return "a hook of the last run is still in";
  Slots s;
  Env env;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    const std::string why = ResolveIn(resolve::payload::Get(), etg, ms, dx, &s, &env);
    if (!why.empty()) return why;
  }
  ResetAll();
  g_env = env;
  g_spike = static_cast<uint64_t>(tscHz / 1e6 * 50);  // 50 us: an interrupt or a switch of threads
  g_log.in.reserve(kMaxEvents), g_take.reserve(kMaxEvents), g_recs.reserve(1u << 15);
  double item = 0, span = 0;
  OwnTicks(&item, &span);
  for (int c = 0; c < 2; ++c) {
    g_dtor[c] = reinterpret_cast<DtorFn>(s.own[c].fn);
    g_load[c] = reinterpret_cast<GeoFn>(s.own[2 + c].fn), g_unload[c] = reinterpret_cast<GeoFn>(s.own[4 + c].fn);
  }
  g_shLoad = reinterpret_cast<ShdFn>(s.own[6].fn), g_shDown = reinterpret_cast<ShdFn>(s.own[7].fn);
  const std::string shared = tslots::SetObserver(&kObserver);  // passes on until g_on
  if (!shared.empty()) return shared;
  if (!g_hookAll(s)) {
    if (Closing()) return "DCS is closing";  // what is in stays in and only passes on
    if (!Leave(2000)) g_t.in = g_t.leaving = true;  // a call is still inside: what is in stays known, and the next ticks take it out
    return "a vtable slot could not be written, or changed meanwhile";
  }
  g_t.itemNs = item * 1e9 / tscHz, g_t.spanNs = (span + tslots::g_hookTicks) * 1e9 / tscHz;
  g_on = true;
  if (g_exit.load()) g_on = false;
  return "";
}

void Ask(ULONGLONG now, bool last) {
  g_t.asked = true, g_t.askedLast = last, g_t.askedBlock = g_t.block, g_t.askedSec = (now - g_t.last) / 1000.0;
  g_t.last = now;
  g_report.store(1, std::memory_order_release);
}
void Print() {
  for (const std::string& l : Lines(g_out, g_t.askedSec, g_t.askedBlock, g_t.askedLast, g_t.tscUs, g_t.itemNs, g_t.spanNs)) Log("%s", l.c_str());
  for (; g_refused.said < g_out.nRefused; ++g_refused.said) Log("own census: a binder that keeps items with DCS: \"%s\"", g_refused.name[g_refused.said]);
  bool full = false;
  const std::string bad = SelfCheck(g_out, &full);
  if (!bad.empty()) g_stopped = true, Log("own census: SELF CHECK FAILED, stopped: %s. Nothing of this start can be used", bad.c_str());
  else if (full && !g_t.good) g_t.good = true, Log("own census: self check passed: every list read, no event lost, both kinds of item can be ours");
  g_t.asked = false;
  g_report.store(0, std::memory_order_release);
}
// `boundary`: diag_kit.h's pass callback is in (main/diag.inc puts it in for this key).
void Tick(const Keys& k, bool boundary, double tscHz) {
  if (!k.on) g_stopped = false;
  if ((!k.on && !g_t.in) || g_exit.load()) return;  // the default: nothing read, nothing written
  const ULONGLONG now = GetTickCount64();
  const bool taken = g_t.in && !g_t.leaving && !StillOurs();
  if (taken) Log("own census: a slot was taken by another part: out");
  if (!k.on || g_t.leaving || taken || (g_stopped && g_t.in)) {
    if (!g_t.leaving) dpass::g_users.fetch_and(~dpass::kUserOwn);
    if (!Leave(200)) {  // a hook is still in: its state stays, tried again at the next tick
      if (!g_t.leaving) Log("own census: waiting for a hook to leave");
      g_t.leaving = true;
      return;
    }
    if (g_t.asked && g_report.load(std::memory_order_acquire) == 2) Print();
    ResetAll();
    g_t = TickState{};
    if (k.on) g_t.retry = now + 10000;
    Log("own census: off");
    return;
  }
  if (!g_t.in) {
    if (!boundary || g_stopped || now < g_t.retry) return;
    const std::string why = Install(tscHz);
    if (!why.empty()) {
      if (why != g_t.why) Log("own census: not installed: %s (retried every 10 s)", why.c_str());
      g_t.why = why, g_t.retry = now + 10000;
      return;
    }
    dpass::g_users.fetch_or(dpass::kUserOwn);
    g_t.in = true, g_t.block = k.block, g_t.last = now, g_t.tscUs = tscHz / 1e6;
    Log("own census: on, measure only, eleven slots (clock %.1f ns, a counted item %.1f ns)", g_t.itemNs, g_t.spanNs);
    return;
  }
  if (g_t.asked) {
    if (g_report.load(std::memory_order_acquire) != 2) return;  // no frame since
    Print();
    if (g_stopped) return;  // out at the next tick
  }
  if (k.block != g_t.block) {
    Ask(now, true);  // this window also holds the first frames of the new block: marked
    g_t.block = k.block;
  } else if (now - g_t.last >= static_cast<ULONGLONG>(k.logSec) * 1000) {
    Ask(now, false);
  }
}
void NoteMission() { g_epoch.fetch_add(1, std::memory_order_acq_rel); }
// DCS is closing (exports.inc QuiesceForExit): the hooks stay in their slots and only pass on from here.
void Quiesce() { g_exit = true, g_on = false; }
void Shutdown() {
  if (!g_t.in) return;
  dpass::g_users.fetch_and(~dpass::kUserOwn);
  if (!Leave(2000)) {  // what that hook uses stays as it is: nothing is reset, nothing installed again
    g_t.leaving = true;
    Log("own census: a hook did not leave; its state is kept");
    return;
  }
  ResetAll();
  g_t = TickState{};
}

}  // namespace town
