// Terrain shadow recorder, step 1a: observe mode (artifacts\terrain-recorder\DESIGN.md; measure only).
// Developer ini only: [TerrainRec], a section DCS Control never writes. Default Observe=0 = nothing installed.
//
//   [TerrainRec] Observe=1   live: hooks in while 1, out when 0. Nothing DCS draws changes.
//   [TerrainRec] LogSec=N    seconds per "terrain rec observe" line (default 10, 2..3600).
//   [TerrainRec] Block=N     the runner's block tag (printed; a change starts a new window).
//
// The recorder will replace DCS's draw of a terrain item in the shadow passes (cascades: shading 20 and 15; flat:
// shading 4) with a recorded command list when the item's guards prove its D3D state equals the state DCS gave it at
// the last probe. This mode checks exactly that claim on live frames, before anything is replaced: for every terrain
// draw in those passes it computes the guards, predicts the state from the last probe of the same key, lets DCS draw
// (stock), reads the state DCS produced and compares. A draw whose guards held but whose state differs is a GUARD GAP:
// the recorder would have drawn something else. The target before step 1b is 0 gaps.
//
// What decides a draw's D3D state [V 2.9.32, DESIGN.md §1-5]:
//  - the four "item-only" binders (GeometryBinder / SubGeometryBinder vt[4] 0xc3390, MaterialBinder 0xc5970 and
//    StaticBinder metaShader+0x55940 = BaseBinder::render 0x5cf80, MaterialParamsArrayBinder 0xc61f0) read only the
//    shader sub-item (map node +0x48) and the render sub-item (item->subItems[i]); a shader with any other binder
//    class (context binders) is out of scope;
//  - BaseBinder's parameter list (ss+0x10; node: type +0xc0, handle +0xb8, index +0xc4, aux handle +0x108) and the
//    render sub-item's value arrays by type (1: int +0x08, 5: float +0x68, 6: 8 B +0x80, 7: 12 B +0x98, 8: 16 B +0xb0,
//    9/11: texture triple +0xc8/+0xf8 (24 B: aux, texture), 10/12: texture +0xe0/+0x110 (16 B), 13: object +0x128 with
//    a virtual getter (not guardable), 14: int +0x158, 15: buffer +0x140);
//  - textures: DX11Shader slot 14 = streaming request + getSRV, predicted by gb_batch.h's PredictView;
//  - the material code: Instancer2 vt[8] 0xb4180 (item +0xa8/+0xb0/+0xb4/+0xb8, the per-view index +0x108[view],
//    instance-manager buffers), MetaMaterial vt[8] 0xb99e0 (item +0x24/+0x48/[+0x50]/+0x58/+0xd8, pass index);
//  - the renderer draw (DX11Renderer vt[35] DrawIndexed path, vt[37] indirect path): FX Apply, IA, arguments.
// Guard = hash of all of the above that can be read without calling DCS (item fields, binder classes, sub-item
// pointers, parameter values, geometry pointers, texture objects and their predicted views). State = FX state after
// Apply (shaders, blend / depth / raster, samplers), SRVs, the bytes of the FX constant buffers, the D3D buffers of
// DCS's own (user-managed) constant buffers, IA (layout, vertex and index buffers, topology) and the draw arguments.
// Components are hashed separately so a gap names what differed.
//
// Also measured: the item sequence. Per (shading model, view) the items reaching the material's vt[8] this frame
// against the previous frame (how often an item is followed by the same item: runs the recorder can keep) and
// against the renderable's item list read at the start of the call ([+0x48, +0x50), 0x68-byte records, item at +0x58;
// the calls must be an in-order subsequence of it).
//
// Hooks while on: TerrainRenderable slot 6, vt[8] of MetaMaterial / MetaMaterial_Instancer2, the FX pass Apply
// (SPassBlock slot 13), DX11Renderer slots 35 and 37, DX11Shader slot 14; each refused (logged) if another hook holds
// it. Every read of DCS memory is SEH-guarded. Included once from main.cpp (main/features.inc) after
// terrain_census.h (tcen helpers), gb_batch.h (gbbatch::PredictView) and shadow_tex.h.
#pragma once

namespace trec {

constexpr uint32_t kMatVt = 0x151850, kInstVt = 0x1513f8;     // edterrainGraphics41: MetaMaterial, _Instancer2
constexpr int kMatSlot = 8;
constexpr uint32_t kGeoVt = 0x152f80, kSubGeoVt = 0x153790, kMatBindVt = 0x1532c0, kMpaVt = 0x1533e0;  // etg
constexpr uint32_t kStaticVt = 0xdc420;                       // metaShader StaticBinder
constexpr uint32_t kRendererVt = 0xb2a60;                     // dx11backend DX11Renderer
constexpr int kDrawSlot = 35, kDrawIndSlot = 37, kTexSlot = 14;

struct Keys {
  bool observe = false;
  int logSec = 10;
  int block = 0;
};

inline bool InScope(int shading) { return shading == 20 || shading == 15 || shading == 4; }

// ---------------------------------------------------------------------------
// Hashing
// ---------------------------------------------------------------------------
struct H {
  uint64_t v = 1469598103934665603ull;
  void U(uint64_t x) { v = (v ^ x) * 1099511628211ull; }
  void P(const void* p) { U(reinterpret_cast<uintptr_t>(p)); }
  void B(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) v = (v ^ p[i]) * 1099511628211ull;
  }
};

// ---------------------------------------------------------------------------
// Binder classes (vtables of the analysed build)
// ---------------------------------------------------------------------------
enum BinderKind : int { kBkNone = 0, kBkGeo, kBkBase, kBkMpa, kBkOther };
struct Env {
  uint8_t* etg = nullptr;
  uint8_t* ms = nullptr;
  uint8_t* dx = nullptr;
  void* vtGeo = nullptr;
  void* vtSubGeo = nullptr;
  void* vtMatBind = nullptr;
  void* vtMpa = nullptr;
  void* vtStatic = nullptr;
  void* vtMat = nullptr;
  void* vtInst = nullptr;
  gbbatch::TexEnv tex;
  bool texOk = false;
};
Env g_env;

inline BinderKind KindOf(const Env& e, void* vt) {
  if (vt == e.vtGeo || vt == e.vtSubGeo) return kBkGeo;
  if (vt == e.vtMatBind || vt == e.vtStatic) return kBkBase;
  if (vt == e.vtMpa) return kBkMpa;
  return kBkOther;
}

// ---------------------------------------------------------------------------
// Guard of one item (pure reads; the tests run it on hand-built objects)
// ---------------------------------------------------------------------------
enum GuardWhy : int { kGOk = 0, kGContext, kGVirtualParam, kGUnknownParam, kGFault, kGTexture, kGShape, kGuardWhys };
const char* const kGuardWhyName[kGuardWhys] = {"ok", "context binder", "getter parameter (type 13)",
                                               "unknown parameter type", "fault", "texture not predictable",
                                               "implausible shape"};

struct TexUse {
  uint8_t* tex;
  int64_t aux;
  int32_t type;
  void* view;  // predicted
};
struct Guard {
  uint64_t hash = 0;
  int why = kGOk;
  int nTex = 0;
  TexUse tex[24];
};

// Element bytes of BaseBinder parameter types (0 = not a value read from the sub-item).
inline int ParamArray(int type, uint32_t* off, uint32_t* size) {
  switch (type) {
    case 1: *off = 0x08, *size = 4; return 1;
    case 5: *off = 0x68, *size = 4; return 1;
    case 6: *off = 0x80, *size = 8; return 1;
    case 7: *off = 0x98, *size = 12; return 1;
    case 8: *off = 0xb0, *size = 16; return 1;
    case 9: *off = 0xc8, *size = 24; return 2;   // texture triple: [0] aux, [8] texture
    case 10: *off = 0xe0, *size = 16; return 3;  // texture pair: [0] texture, aux -1
    case 11: *off = 0xf8, *size = 24; return 2;
    case 12: *off = 0x110, *size = 16; return 3;
    case 14: *off = 0x158, *size = 4; return 1;
    case 15: *off = 0x140, *size = 16; return 1;
    case 2: case 3: case 4: return 0;            // DCS logs and skips them
    default: return -1;
  }
}

// BaseBinder's parameters: values and textures (raw; SEH by the caller).
int GuardBaseRaw(const Env& e, uint8_t* shader, uint8_t* ss, uint8_t* rs, H& h, Guard& g) {
  auto* head = *reinterpret_cast<uint8_t**>(ss + 0x10);
  int steps = 0;
  for (auto* n = *reinterpret_cast<uint8_t**>(head); n != head; n = *reinterpret_cast<uint8_t**>(n)) {
    if (++steps > 512) return kGShape;
    const int type = *reinterpret_cast<int32_t*>(n + 0xc0);
    const int64_t handle = *reinterpret_cast<int64_t*>(n + 0xb8);
    const int32_t idx = *reinterpret_cast<int32_t*>(n + 0xc4);
    h.U(static_cast<uint64_t>(type)), h.U(static_cast<uint64_t>(handle)), h.U(static_cast<uint64_t>(idx));
    h.U(*reinterpret_cast<uint64_t*>(n + 0x108));
    if (type == 13) return kGVirtualParam;
    uint32_t off = 0, size = 0;
    const int kind = ParamArray(type, &off, &size);
    if (kind < 0) return kGUnknownParam;
    if (kind == 0) continue;
    if (idx < 0 || idx > 4096) return kGShape;
    auto* arr = *reinterpret_cast<uint8_t**>(rs + off);
    const uint8_t* el = arr + static_cast<size_t>(idx) * size;
    h.B(el, size);
    if (kind >= 2) {
      if (g.nTex >= 24) return kGShape;
      TexUse& t = g.tex[g.nTex++];
      t.aux = kind == 2 ? *reinterpret_cast<const int64_t*>(el) : -1;
      t.tex = *reinterpret_cast<uint8_t* const*>(el + (kind == 2 ? 8 : 0));
      // the variable's type, for the compatibility check (record of the handle: [shader+0xc8] + h*0x50, +0xc)
      auto* table = *reinterpret_cast<uint8_t**>(shader + 0xc8);
      t.type = handle >= 0 ? *reinterpret_cast<int32_t*>(table + handle * 0x50 + 0xc) : -1;
      t.view = nullptr;
      if (t.tex) {
        if (!e.texOk || handle < 0) return kGTexture;
        if (gbbatch::PredictView(e.tex, t.tex, t.aux, t.type, 0, &t.view) != gbbatch::kOk) return kGTexture;
      }
      h.P(t.tex), h.P(t.view);
    }
  }
  return kGOk;
}

int GuardGeoRaw(uint8_t* ss, uint8_t* rs, H& h) {
  auto* b = *reinterpret_cast<uint8_t**>(rs + 0x08);
  auto* en = *reinterpret_cast<uint8_t**>(rs + 0x10);
  if (en < b || en - b > 0x10 * 256) return kGShape;
  for (auto* p = b; p < en; p += 0x10) {
    auto* obj = *reinterpret_cast<uint8_t**>(p);
    h.P(obj), h.U(*reinterpret_cast<uint64_t*>(p + 8));
    if (obj) h.U(*reinterpret_cast<uint64_t*>(obj + 8));
  }
  // buffer and stream arrays: the record vectors of the shader sub-item give their lengths
  for (uint32_t vec : {0x50u, 0x68u}) {
    auto* rb = *reinterpret_cast<uint8_t**>(ss + vec);
    auto* re = *reinterpret_cast<uint8_t**>(ss + vec + 8);
    if (re < rb || re - rb > 0x98 * 64) return kGShape;
    const size_t n = static_cast<size_t>(re - rb) / 0x98;
    auto* arr = *reinterpret_cast<uint8_t**>(rs + (vec == 0x50u ? 0x20 : 0x38));
    for (size_t i = 0; i < n; ++i) {
      h.U(*reinterpret_cast<uint64_t*>(rb + i * 0x98 + 0x88)), h.U(*reinterpret_cast<uint64_t*>(rb + i * 0x98 + 0x90));
      if (arr) {
        auto* obj = *reinterpret_cast<uint8_t**>(arr + i * 8);
        h.P(obj);
        if (obj) h.P(*reinterpret_cast<void**>(obj));
      }
    }
  }
  h.U(*reinterpret_cast<uint32_t*>(rs + 0x50));
  return kGOk;
}

// The binders of the item's shader (impl's map) against item->subItems. Raw.
int GuardBindersRaw(const Env& e, uint8_t* impl, uint8_t* rItem, H& h, Guard& g) {
  void* binders[64];
  const int n = tcen::WalkBindersRaw(impl, binders, 64);
  if (n < 0 || n >= 64) return kGShape;
  auto* shader = *reinterpret_cast<uint8_t**>(impl + 0x48);
  auto* subs = *reinterpret_cast<uint8_t**>(rItem + 0x18);
  // shader sub-items: walk the same map again for node+0x48 (WalkBindersRaw returns node+0x40 only)
  auto* head = *reinterpret_cast<uint8_t**>(impl + 0x3c8);
  auto* node = *reinterpret_cast<uint8_t**>(head);
  for (int i = 0; i < n; ++i) {
    auto* b = static_cast<uint8_t*>(binders[i]);
    void* vt = *reinterpret_cast<void**>(b);
    const BinderKind k = KindOf(e, vt);
    if (k == kBkOther) return kGContext;
    auto* ss = *reinterpret_cast<uint8_t**>(node + 0x48);
    auto* rs = *reinterpret_cast<uint8_t**>(subs + static_cast<size_t>(i) * 0x10);
    h.U(static_cast<uint64_t>(k)), h.P(vt), h.P(ss), h.P(rs);
    if (rs) {
      int r = kGOk;
      if (k == kBkGeo) r = GuardGeoRaw(ss, rs, h);
      if (k == kBkBase) r = GuardBaseRaw(e, shader, ss, rs, h, g);
      if (k == kBkMpa) h.U(*reinterpret_cast<uint64_t*>(ss + 0x80)), h.P(*reinterpret_cast<void**>(rs + 0x190));
      if (r != kGOk) return r;
    }
    // advance node exactly like WalkBindersRaw
    auto* r = *reinterpret_cast<uint8_t**>(node + 0x10);
    if (!r[0x19]) {
      node = r;
      for (auto* l = *reinterpret_cast<uint8_t**>(node); !l[0x19]; l = *reinterpret_cast<uint8_t**>(node)) node = l;
    } else {
      auto* par = *reinterpret_cast<uint8_t**>(node + 8);
      while (!par[0x19] && node == *reinterpret_cast<uint8_t**>(par + 0x10)) {
        node = par;
        par = *reinterpret_cast<uint8_t**>(par + 8);
      }
      node = par;
    }
  }
  return kGOk;
}

// The whole guard of a material draw call: material kind, item fields read by its vt[8], view, then the binders.
int ItemGuardRaw(const Env& e, uint8_t* mat, uint8_t* item, int view, int passIdx, Guard& g) {
  H h;
  void* mvt = *reinterpret_cast<void**>(mat);
  h.P(mvt), h.P(mat), h.P(item), h.U(static_cast<uint64_t>(view)), h.U(static_cast<uint64_t>(passIdx));
  uint8_t* rItem = item + 0xa8;  // MetaShaderRenderItem inside the item (both materials)
  if (mvt == e.vtInst) {
    h.U(*reinterpret_cast<uint64_t*>(item + 0xb0));
    h.U(*reinterpret_cast<uint32_t*>(item + 0xb8));
    h.B(item + 0x108, 8 * 4);  // the per-view index array (indexed by DCS's context view, not our call ordinal)
  } else if (mvt == e.vtMat) {
    h.U(*reinterpret_cast<uint32_t*>(item + 0x24)), h.U(*reinterpret_cast<uint32_t*>(item + 0x58));
    h.P(*reinterpret_cast<void**>(item + 0x48));
    auto* f = *reinterpret_cast<uint8_t**>(item + 0x50);
    h.P(f);
    if (f) h.U(*reinterpret_cast<uint64_t*>(f));
    h.U(*reinterpret_cast<uint32_t*>(item + 0xd8));
  } else {
    return kGShape;
  }
  auto* impl = *reinterpret_cast<uint8_t**>(mat + 0x188);
  h.P(impl);
  h.P(*reinterpret_cast<void**>(rItem));  // [renderItem] (patches: the geometry the renderer gets)
  const int r = GuardBindersRaw(e, impl, rItem, h, g);
  g.hash = h.v;
  return r;
}
int ItemGuard(const Env& e, uint8_t* mat, uint8_t* item, int view, int passIdx, Guard& g) {
  g.nTex = 0;
  __try {
    g.why = ItemGuardRaw(e, mat, item, view, passIdx, g);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g.why = kGFault;
  }
  return g.why;
}

// ---------------------------------------------------------------------------
// State of one draw (components hashed separately)
// ---------------------------------------------------------------------------
enum Comp : int { kCFx, kCSrv, kCCbBytes, kCUserCb, kCIa, kCArgs, kComps };
const char* const kCompName[kComps] = {"fx state", "srv", "fx cb bytes", "dcs cb buffers", "ia", "draw args"};
struct State {
  uint64_t c[kComps] = {};
  bool full = false;  // args and IA seen (a renderer draw followed the Apply)
};

// ---------------------------------------------------------------------------
// Live data
// ---------------------------------------------------------------------------
struct Key {
  void *mat, *item;
  int shading, view, apply;
  bool operator==(const Key& o) const {
    return mat == o.mat && item == o.item && shading == o.shading && view == o.view && apply == o.apply;
  }
};
struct KeyHash {
  size_t operator()(const Key& k) const {
    H h;
    h.P(k.mat), h.P(k.item), h.U(static_cast<uint64_t>(k.shading) << 40 | static_cast<uint64_t>(k.view) << 20 |
                                 static_cast<uint64_t>(k.apply));
    return static_cast<size_t>(h.v);
  }
};
struct Rec {
  uint64_t guard = 0;
  State st;
  uint64_t frame = 0;
};

struct Counters {
  uint64_t frames = 0, draws = 0, itemCalls = 0, guardWhy[kGuardWhys] = {};
  uint64_t firstSeen = 0, guardChanged = 0, guarded = 0, exact = 0, gaps = 0, gapComp[kComps] = {};
  uint64_t noDraw = 0;  // Applies with no renderer draw after them (state compared without args / IA)
  uint64_t seqPairs = 0, seqSame = 0, listCalls = 0, listInOrder = 0, listMissing = 0;
  uint64_t faults = 0;
};
Counters g_c;  // render thread
std::unordered_map<Key, Rec, KeyHash> g_recs;
std::atomic<bool> g_on{false};
std::atomic<DWORD> g_rt{0};
std::atomic<int> g_inHook{0};
std::atomic<uint64_t>* g_frameSrc = nullptr;
uint64_t g_frame = ~0ull;
int g_viewCount[32] = {};
// sequences: per (shading, view) the items of this and the previous frame
std::map<std::pair<int, int>, std::vector<void*>> g_seqNow, g_seqPrev;
std::map<std::pair<int, int>, std::unordered_map<void*, void*>> g_succPrev;  // item -> next item, previous frame
struct GapNote {
  int shading, view, apply, comps;
  void *mat, *item;
};
std::vector<GapNote> g_gapNotes;  // first 16 per window

// render-thread context
thread_local int t_depth = 0, t_shading = 0, t_view = 0, t_pass = 0, t_apply = 0;
thread_local void* t_mat = nullptr;
thread_local void* t_item = nullptr;
thread_local bool t_inItem = false;
thread_local uint64_t t_guard = 0;
thread_local bool t_guardOk = false;
thread_local State t_st;
thread_local bool t_haveSt = false;
thread_local const std::vector<void*>* t_list = nullptr;  // renderable's list (items), read at the render call
thread_local size_t t_listPos = 0;
std::vector<void*> g_listBuf;  // render thread
void* g_ctx = nullptr;         // DCS's immediate context (renderer +0x30), read at the first draw

inline bool OnRt() {
  return g_on.load(std::memory_order_relaxed) && GetCurrentThreadId() == g_rt.load(std::memory_order_relaxed);
}
inline uint64_t FrameNow() { return g_frameSrc ? g_frameSrc->load(std::memory_order_relaxed) : 0; }

// ---------------------------------------------------------------------------
// Hooks
// ---------------------------------------------------------------------------
using TerrFn = void(__fastcall*)(void* self, int shading, void* ctx, uint32_t flags);
using MatFn = void(__fastcall*)(void* mat, void* item, void* ctx, void* renderable);
using ApplyFn = uint64_t(__fastcall*)(uint8_t* pass, uint64_t flags, void* ctx, uint64_t rs);
// DX11Renderer::draw (slot 35): (int pass, IShader*, PRIMTYPE, int, int, int, const char* name) = 7 arguments after
// this [V export ?draw@DX11Renderer@RenderAPI@@UEAAXHPEAUIShader@2@W4PRIMTYPE_ENUM@render@@HHHPEBD@Z];
// drawIndirect (slot 37): (int pass, IShader*, PRIMTYPE, IBuffer* args, int offset, const char* name) = 6. Both
// wrappers forward 7 (the seventh read for drawIndirect is the caller's own stack slot, ignored by the callee).
using DrawFn = uint64_t(__fastcall*)(void* r, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f,
                                     uint64_t g);
using TexFn = uint64_t(__fastcall*)(void* s, uint64_t h, uint64_t a, uint64_t b, uint64_t c, uint64_t d);
TerrFn g_terrOrig = nullptr;
MatFn g_matOrig = nullptr, g_instOrig = nullptr;
ApplyFn g_applyOrig = nullptr;
DrawFn g_drawOrig = nullptr, g_drawIndOrig = nullptr;

void NewFrame(uint64_t f) {
  if (g_frame != ~0ull) {
    g_c.frames++;
    g_seqPrev.swap(g_seqNow);
    g_seqNow.clear();
    g_succPrev.clear();
    for (auto& kv : g_seqPrev) {
      auto& m = g_succPrev[kv.first];
      for (size_t i = 0; i + 1 < kv.second.size(); ++i) m.emplace(kv.second[i], kv.second[i + 1]);
    }
  }
  g_frame = f;
  memset(g_viewCount, 0, sizeof(g_viewCount));
}

// The renderable's item list ([+0x48, +0x50), 0x68-byte records, item at +0x58).
bool ReadListRaw(uint8_t* r, std::vector<void*>& out) {
  auto* b = *reinterpret_cast<uint8_t**>(r + 0x48);
  auto* e = *reinterpret_cast<uint8_t**>(r + 0x50);
  if (e < b || (e - b) % 0x68 || e - b > 0x68 * 200000) return false;
  for (auto* p = b; p < e; p += 0x68) out.push_back(*reinterpret_cast<void**>(p + 0x58));
  return true;
}
bool ReadList(uint8_t* r, std::vector<void*>& out) {
  out.clear();
  __try {
    return ReadListRaw(r, out);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    out.clear();
    return false;
  }
}

void __fastcall TerrHook(void* self, int shading, void* ctx, uint32_t flags) {
  g_inHook.fetch_add(1);
  const int sh = shading & 31;
  if (!OnRt() || !InScope(sh)) {
    g_inHook.fetch_sub(1);
    return g_terrOrig(self, shading, ctx, flags);
  }
  const uint64_t f = FrameNow();
  if (f != g_frame) NewFrame(f);
  const int sDepth = t_depth, sSh = t_shading, sView = t_view;
  const std::vector<void*>* sList = t_list;
  const size_t sPos = t_listPos;
  t_shading = sh;
  t_view = g_viewCount[sh]++;
  t_list = ReadList(static_cast<uint8_t*>(self), g_listBuf) ? &g_listBuf : nullptr;
  t_listPos = 0;
  t_depth = sDepth + 1;
  g_terrOrig(self, shading, ctx, flags);
  t_depth = sDepth, t_shading = sSh, t_view = sView, t_list = sList, t_listPos = sPos;
  g_inHook.fetch_sub(1);
}

void Finish(const Key& k, const State& st) {
  g_c.draws++;
  if (!st.full) g_c.noDraw++;
  auto it = g_recs.find(k);
  if (it == g_recs.end()) {
    g_c.firstSeen++;
    g_recs.emplace(k, Rec{t_guard, st, g_frame});
    return;
  }
  Rec& r = it->second;
  if (r.guard != t_guard) {
    g_c.guardChanged++;
  } else {
    g_c.guarded++;
    int comps = 0;
    for (int c = 0; c < kComps; ++c)
      if (r.st.c[c] != st.c[c] && (st.full || (c != kCIa && c != kCArgs))) comps |= 1 << c;
    if (!comps) {
      g_c.exact++;
    } else {
      g_c.gaps++;
      for (int c = 0; c < kComps; ++c)
        if (comps & (1 << c)) g_c.gapComp[c]++;
      if (g_gapNotes.size() < 16) g_gapNotes.push_back({k.shading, k.view, k.apply, comps, k.mat, k.item});
    }
  }
  r.guard = t_guard;
  r.st = st;
  r.frame = g_frame;
}

void MatCommon(MatFn orig, void* mat, void* item, void* ctx, void* renderable) {
  if (t_depth <= 0 || !OnRt()) return orig(mat, item, ctx, renderable);
  g_c.itemCalls++;
  // sequence against the previous frame and the renderable's list
  std::vector<void*>& seq = g_seqNow[{t_shading, t_view}];
  if (!seq.empty()) {
    auto pit = g_succPrev.find({t_shading, t_view});
    if (pit != g_succPrev.end()) {
      g_c.seqPairs++;
      auto s2 = pit->second.find(seq.back());  // the previous item's successor in the previous frame
      if (s2 != pit->second.end() && s2->second == item) g_c.seqSame++;
    }
  }
  seq.push_back(item);
  if (t_list) {
    g_c.listCalls++;
    size_t p = t_listPos;
    while (p < t_list->size() && (*t_list)[p] != item) ++p;
    if (p < t_list->size()) {
      g_c.listInOrder++;
      t_listPos = p + 1;
    } else {
      g_c.listMissing++;
    }
  }
  // the guard, read before DCS runs the item
  int passIdx = 0;
  Guard g;
  const int why = ItemGuard(g_env, static_cast<uint8_t*>(mat), static_cast<uint8_t*>(item), t_view, passIdx, g);
  g_c.guardWhy[why]++;
  void* sMat = t_mat;
  void* sItem = t_item;
  const bool sIn = t_inItem, sOk = t_guardOk, sHave = t_haveSt;
  const int sApply = t_apply;
  const uint64_t sGuard = t_guard;
  t_mat = mat, t_item = item, t_inItem = true, t_guardOk = why == kGOk, t_guard = g.hash, t_apply = 0;
  t_haveSt = false;
  orig(mat, item, ctx, renderable);
  if (t_haveSt && t_guardOk) Finish(Key{mat, item, t_shading, t_view, t_apply - 1}, t_st);
  t_haveSt = false;
  t_mat = sMat, t_item = sItem, t_inItem = sIn, t_guardOk = sOk, t_guard = sGuard, t_apply = sApply, t_haveSt = sHave;
}
void __fastcall MatHook(void* mat, void* item, void* ctx, void* r) { MatCommon(g_matOrig, mat, item, ctx, r); }
void __fastcall InstHook(void* mat, void* item, void* ctx, void* r) { MatCommon(g_instOrig, mat, item, ctx, r); }

// FX state after Apply: fx, SRVs, FX CB bytes, DCS's own CB buffers.
fxapply::PassState g_ps;
bool StateAfterApply(uint8_t* pass, uint64_t rs, State& s) {
  if (!fxapply::CaptureGuarded(pass, static_cast<uint32_t>(rs), g_ps)) return false;
  s = State{};
  s.c[kCFx] = tcen::StateHash(g_ps);
  H srv;
  for (int st = 0; st < fxapply::kStages; ++st) {
    const fxapply::StageState& x = g_ps.st[st];
    srv.U(0x5ead0000u + st);
    for (uint32_t i = 0; x.block && i < x.nSrv && i < static_cast<uint32_t>(fxapply::kMaxSrv); ++i) srv.P(x.srv[i]);
  }
  s.c[kCSrv] = srv.v;
  tcen::CbSeen cbs[48];
  const int n = tcen::ReadCbsGuarded(pass, cbs, 48);
  if (n < 0) return false;
  H bytes, user;
  static std::vector<uint8_t> tmp;
  for (int i = 0; i < n; ++i) {
    if (cbs[i].user) {
      void* buf = nullptr;
      allocslab::ReadBytes(static_cast<uint8_t*>(cbs[i].fxcb) + 0x10, &buf, sizeof(buf));
      user.P(cbs[i].fxcb), user.P(buf);
      continue;
    }
    bytes.P(cbs[i].fxcb), bytes.U(cbs[i].size);
    if (cbs[i].bytes && cbs[i].size && cbs[i].size <= (64u << 10)) {
      tmp.resize(cbs[i].size);
      if (!tcen::CopyGuarded(tmp.data(), cbs[i].bytes, cbs[i].size)) return false;
      bytes.B(tmp.data(), tmp.size());
    }
  }
  s.c[kCCbBytes] = bytes.v;
  s.c[kCUserCb] = user.v;
  return true;
}

uint64_t __fastcall ApplyHook(uint8_t* pass, uint64_t flags, void* ctx, uint64_t rs) {
  const uint64_t r = g_applyOrig(pass, flags, ctx, rs);
  if (t_inItem && t_depth > 0 && OnRt()) {
    if (t_haveSt && t_guardOk) Finish(Key{t_mat, t_item, t_shading, t_view, t_apply - 1}, t_st);  // no draw after it
    t_haveSt = false;
    if (t_guardOk) {
      if (StateAfterApply(pass, rs, t_st))
        t_haveSt = true;
      else
        g_c.faults++;
    }
    t_apply++;
  }
  return r;
}

// IA from DCS's context and the draw's own arguments, after DCS's draw.
void AfterDraw(void* renderer, int slot, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
  if (!t_haveSt) return;
  auto* ctx = static_cast<ID3D11DeviceContext*>(nullptr);
  if (!allocslab::ReadBytes(static_cast<uint8_t*>(renderer) + 0x30, &ctx, sizeof(ctx)) || !ctx) return;
  g_ctx = ctx;
  H ia;
  ID3D11InputLayout* il = nullptr;
  ctx->IAGetInputLayout(&il);
  ia.P(il);
  if (il) il->Release();
  ID3D11Buffer* vb[4] = {};
  UINT st[4] = {}, off[4] = {};
  ctx->IAGetVertexBuffers(0, 4, vb, st, off);
  for (int i = 0; i < 4; ++i) {
    ia.P(vb[i]), ia.U(st[i]), ia.U(off[i]);
    if (vb[i]) vb[i]->Release();
  }
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  UINT ibOff = 0;
  ctx->IAGetIndexBuffer(&ib, &fmt, &ibOff);
  ia.P(ib), ia.U(fmt), ia.U(ibOff);
  if (ib) ib->Release();
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  ctx->IAGetPrimitiveTopology(&topo);
  ia.U(topo);
  t_st.c[kCIa] = ia.v;
  H args;
  args.U(static_cast<uint64_t>(slot)), args.U(a), args.U(b), args.U(c), args.U(d);
  if (slot == kDrawIndSlot) {
    void* buf = nullptr;  // argsObj + 0x20 = the ID3D11Buffer
    if (d) allocslab::ReadBytes(reinterpret_cast<uint8_t*>(d) + 0x20, &buf, sizeof(buf));
    args.P(buf), args.U(e);
  } else {
    args.U(e), args.U(f);  // draw: the three ints (counts / start)
  }
  t_st.c[kCArgs] = args.v;
  t_st.full = true;
}
uint64_t __fastcall DrawHook(void* r, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f,
                             uint64_t g) {
  const uint64_t ret = g_drawOrig(r, a, b, c, d, e, f, g);
  if (t_inItem && t_depth > 0 && OnRt()) AfterDraw(r, kDrawSlot, a, b, c, d, e, f);
  return ret;
}
uint64_t __fastcall DrawIndHook(void* r, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f,
                                uint64_t g) {
  const uint64_t ret = g_drawIndOrig(r, a, b, c, d, e, f, g);
  if (t_inItem && t_depth > 0 && OnRt()) AfterDraw(r, kDrawIndSlot, a, b, c, d, e, f);
  return ret;
}

// ---------------------------------------------------------------------------
// Install / window (worker)
// ---------------------------------------------------------------------------
tcen::SlotHook g_hTerr, g_hMat, g_hInst, g_hApply, g_hDraw, g_hDrawInd;
std::atomic<int> g_state{0};  // 0 off, 1 on, -1 refused (until Observe goes 0)
uint64_t g_tWin = 0, g_fWin = 0;
int g_block = 0;

bool InitEnv(Env& e) {
  e.etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  e.ms = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"metaShader.dll"));
  e.dx = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"dx11backend.dll"));
  if (!e.etg || !e.ms || !e.dx) return false;
  e.vtGeo = e.etg + kGeoVt, e.vtSubGeo = e.etg + kSubGeoVt, e.vtMatBind = e.etg + kMatBindVt, e.vtMpa = e.etg + kMpaVt;
  e.vtStatic = e.ms + kStaticVt, e.vtMat = e.etg + kMatVt, e.vtInst = e.etg + kInstVt;
  const bool ok =
      allocslab::RttiIs(e.etg, static_cast<void**>(e.vtGeo), ".?AVGeometryBinder@@") &&
      allocslab::RttiIs(e.etg, static_cast<void**>(e.vtSubGeo), ".?AVSubGeometryBinder@@") &&
      allocslab::RttiIs(e.etg, static_cast<void**>(e.vtMatBind), ".?AVMaterialBinder@@") &&
      allocslab::RttiIs(e.etg, static_cast<void**>(e.vtMpa), ".?AVMaterialParamsArrayBinder@@") &&
      allocslab::RttiIs(e.ms, static_cast<void**>(e.vtStatic), ".?AVStaticBinder@@") &&
      allocslab::RttiIs(e.etg, static_cast<void**>(e.vtMat), ".?AVMetaMaterial@edtg41@@") &&
      allocslab::RttiIs(e.etg, static_cast<void**>(e.vtInst), ".?AVMetaMaterial_Instancer2@edtg41@@") &&
      allocslab::RttiIs(e.dx, reinterpret_cast<void**>(e.dx + kRendererVt), ".?AVDX11Renderer@RenderAPI@@");
  if (!ok) return false;
  e.tex.texVtbl = e.dx + shadowtex::kTexVtbl;
  e.tex.inner[0] = e.dx + shadowtex::kInnerFile;
  e.tex.inner[1] = e.dx + shadowtex::kInnerArray;
  e.tex.inner[2] = e.dx + shadowtex::kInnerDummy;
  e.tex.getDesc = reinterpret_cast<gbbatch::GetDescFn>(e.dx + shadowtex::kGetDesc);
  e.tex.compat = reinterpret_cast<gbbatch::CompatFn>(e.dx + shadowtex::kCompat);
  e.texOk = allocslab::RttiIs(e.dx, static_cast<void**>(const_cast<void*>(e.tex.texVtbl)), ".?AVDX11Texture@RenderAPI@@");
  return true;
}

void UnhookAll() {
  for (tcen::SlotHook* h : {&g_hTerr, &g_hMat, &g_hInst, &g_hApply, &g_hDraw, &g_hDrawInd}) tcen::Unhook1(*h);
}

bool Install() {
  if (!InitEnv(g_env)) {
    Log("terrain rec observe: modules or vtables do not match this DCS build (analysed: 2.9.32); off");
    return false;
  }
  auto** terr = reinterpret_cast<void**>(g_env.etg + tcen::kTerrVtRva);
  auto** mat = static_cast<void**>(g_env.vtMat);
  auto** inst = static_cast<void**>(g_env.vtInst);
  auto** pass = reinterpret_cast<void**>(g_env.dx + fxapply::kPassVtbl);
  auto** rend = reinterpret_cast<void**>(g_env.dx + kRendererVt);
  g_terrOrig = reinterpret_cast<TerrFn>(SlotOriginal(&terr[tcen::kTerrSlot]));
  g_matOrig = reinterpret_cast<MatFn>(SlotOriginal(&mat[kMatSlot]));
  g_instOrig = reinterpret_cast<MatFn>(SlotOriginal(&inst[kMatSlot]));
  g_applyOrig = reinterpret_cast<ApplyFn>(SlotOriginal(&pass[fxapply::kSlot]));
  g_drawOrig = reinterpret_cast<DrawFn>(SlotOriginal(&rend[kDrawSlot]));
  g_drawIndOrig = reinterpret_cast<DrawFn>(SlotOriginal(&rend[kDrawIndSlot]));
  const bool ok =
      tcen::Hook1(g_hTerr, &terr[tcen::kTerrSlot], reinterpret_cast<void*>(&TerrHook), "TerrainRenderable::render") &&
      tcen::Hook1(g_hMat, &mat[kMatSlot], reinterpret_cast<void*>(&MatHook), "MetaMaterial vt[8]") &&
      tcen::Hook1(g_hInst, &inst[kMatSlot], reinterpret_cast<void*>(&InstHook), "MetaMaterial_Instancer2 vt[8]") &&
      tcen::Hook1(g_hApply, &pass[fxapply::kSlot], reinterpret_cast<void*>(&ApplyHook), "the FX pass Apply") &&
      tcen::Hook1(g_hDraw, &rend[kDrawSlot], reinterpret_cast<void*>(&DrawHook), "DX11Renderer draw (35)") &&
      tcen::Hook1(g_hDrawInd, &rend[kDrawIndSlot], reinterpret_cast<void*>(&DrawIndHook), "DX11Renderer draw (37)");
  if (!ok) {
    UnhookAll();
    return false;
  }
  return true;
}

bool Quiesce() {
  g_on = false;
  for (int i = 0; i < 500; ++i) {
    if (g_inHook.load() == 0) return true;
    Sleep(1);
  }
  return g_inHook.load() == 0;
}

void Report(double sec) {
  const Counters& c = g_c;
  const double f = c.frames ? static_cast<double>(c.frames) : 1.0;
  const double d = c.draws ? static_cast<double>(c.draws) : 1.0;
  const double calls = c.itemCalls ? static_cast<double>(c.itemCalls) : 1.0;
  std::string why;
  char b[200];
  for (int w = 0; w < kGuardWhys; ++w) {
    snprintf(b, sizeof(b), "%s%s %.1f%%", w ? ", " : "", kGuardWhyName[w], 100.0 * c.guardWhy[w] / calls);
    why += b;
  }
  std::string gap;
  for (int k = 0; k < kComps; ++k) {
    snprintf(b, sizeof(b), "%s%s %llu", k ? ", " : "", kCompName[k], static_cast<unsigned long long>(c.gapComp[k]));
    gap += b;
  }
  Log("terrain rec observe block=%d %.1f s: frames %.0f, item calls/f %.1f (guard: %s); draws/f %.1f: first seen %.2f%%, "
      "guard changed %.2f%%, guarded %.2f%% -> exact %llu, GUARD GAPS %llu (%s); applies without a draw %.1f%%; "
      "sequence: same successor as the previous frame %.1f%% of %llu pairs, calls in list order %.1f%% (missing %llu); "
      "faults %llu",
      g_block, sec, f, c.itemCalls / f, why.c_str(), c.draws / f, 100.0 * c.firstSeen / d, 100.0 * c.guardChanged / d,
      100.0 * c.guarded / d, static_cast<unsigned long long>(c.exact), static_cast<unsigned long long>(c.gaps),
      gap.c_str(), 100.0 * c.noDraw / d, c.seqPairs ? 100.0 * c.seqSame / c.seqPairs : 0.0,
      static_cast<unsigned long long>(c.seqPairs), c.listCalls ? 100.0 * c.listInOrder / c.listCalls : 0.0,
      static_cast<unsigned long long>(c.listMissing), static_cast<unsigned long long>(c.faults));
  for (const GapNote& n : g_gapNotes) {
    std::string comps;
    for (int k = 0; k < kComps; ++k)
      if (n.comps & (1 << k)) comps += std::string(comps.empty() ? "" : ",") + kCompName[k];
    Log("  terrain rec observe gap: shading %d view %d apply %d mat %p item %p: %s", n.shading, n.view, n.apply, n.mat,
        n.item, comps.c_str());
  }
}

void ResetWindow() {
  g_c = Counters{};
  g_gapNotes.clear();
  g_tWin = GetTickCount64();
}

// Worker: once per pass of the worker loop.
void Tick(const Keys& k) {
  const int st = g_state.load();
  if (!k.observe) {
    if (st == 1) {
      if (!Quiesce()) {
        g_on = true;
        return;
      }
      UnhookAll();
      Report((GetTickCount64() - g_tWin) / 1000.0);
      g_recs.clear();
      g_seqNow.clear(), g_seqPrev.clear(), g_succPrev.clear();
    }
    g_state = 0;
    return;
  }
  if (st == -1) return;
  if (st == 0) {
    g_frameSrc = &g_quadFrame;
    const DWORD rt = ptiming::g_topTid.load();
    if (!rt) return;  // retried
    g_rt = rt;
    g_block = k.block;
    g_recs.clear();
    g_frame = ~0ull;
    ResetWindow();
    if (!Install()) {
      g_state = -1;
      return;
    }
    Log("terrain rec observe: on (block %d)", k.block);
    g_on = true;
    g_state = 1;
    return;
  }
  const uint64_t now = GetTickCount64();
  if (k.block != g_block || now - g_tWin >= static_cast<uint64_t>((std::max)(2, k.logSec)) * 1000) {
    if (!Quiesce()) {
      g_on = true;
      return;
    }
    Report((now - g_tWin) / 1000.0);
    g_block = k.block;
    ResetWindow();  // the probe records stay: the next window keeps comparing against them
    g_on = true;
  }
}

void Shutdown() {
  Quiesce();
  UnhookAll();
  g_state = 0;
}

}  // namespace trec
