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
  bool replay = false;  // [TerrainRec] Replay (developer, bench only until step 1b part 2): skip guarded items, draw them from lists
  bool verify = false;  // [TerrainRec] Verify: every VerifySec a shadow call drawn stock, replayed, stock again; compared
  int verifySec = 2;
  bool alternate = false;  // [TerrainRec] Alternate: replay on / off every 32 frames, TerrHook times per state
  int logSec = 10;
  int block = 0;
};

inline bool InScope(int shading) { return shading == 20 || shading == 15 || shading == 4; }

std::atomic<bool> g_replay{false};  // [TerrainRec] Replay
std::atomic<bool> g_replayLatched{false};  // a restore fault or a verify difference: replay off for the session
std::atomic<bool> g_verify{false};
// The deferred contexts (worker, inline) are made by Tick on the engine thread, under Quiesce, once DCS's context is
// known (live 2026-12-06: avoid creation bursts on the render thread); until then replay draws stock. Tests make them
// on first use.
std::atomic<bool> g_prepareOnRt{false};  // [TerrainRec] Verify
std::atomic<bool> g_observe{false};  // [TerrainRec] Observe: the observe-only work (state after every Apply, IA, sequence)
std::atomic<int> g_verifyMs{2000};
// Audit T11: [TerrainRec] Alternate flips replay every kAltFrames frames in one block (same scene, no drift between
// blocks); the summed TerrHook time of each frame goes to that frame's state.
constexpr uint64_t kAltFrames = 32;
std::atomic<bool> g_alternate{false};
uint64_t g_altFrame = 0;  // the frame number the alternation follows (render thread)
inline bool AltOff() { return g_alternate.load(std::memory_order_relaxed) && ((g_altFrame / kAltFrames) & 1); }
thread_local bool t_stockOnly = false;  // verify's stock draws: no skip, no probe, no plan
// Verify diagnosis (first unexplained difference of the session): item calls are numbered within one terrain call, and
// extra runs of that call replay only a range of them, to find the first call whose replay makes the difference.
thread_local int t_ord = 0;                                  // item calls so far in the current terrain call
thread_local int t_allowLo = 0, t_allowHi = 0x7fffffff;      // only calls in [lo, hi) may be skipped
thread_local bool t_noProbe = false;                         // diagnosis runs: records untouched
thread_local bool t_forceInline = false;                     // diagnosis runs: the worker's lists not used
thread_local bool t_skipAny = false;                         // diagnosis: any guarded call may be skipped (inline)
thread_local int t_reprobeOrd = -1;                          // diagnosis: probe this call into g_diagRec only
thread_local std::vector<std::pair<void*, void*>>* t_ordLog = nullptr;  // (mat, item) per call number
void Flush();  // replay: draws the skipped items (defined with the replay block)
void SwapPlans();
void BuildPlan();
void EnsureWorker();
void t_callSeqClear();
bool VerifyDue(int sh, int view);
bool VerifyCall(void* self, int shading, void* ctx, uint32_t flags);

// ---------------------------------------------------------------------------
// Hashing
// ---------------------------------------------------------------------------
struct H {
  uint64_t v = 1469598103934665603ull;
  void U(uint64_t x) { v = (v ^ x) * 1099511628211ull; }
  void P(const void* p) { U(reinterpret_cast<uintptr_t>(p)); }
  void B(const uint8_t* p, size_t n) {  // 8 bytes per step (the guard hashes many small values per item)
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
      uint64_t w;
      memcpy(&w, p + i, 8);
      U(w);
    }
    if (i < n) {
      uint64_t w = 0;
      memcpy(&w, p + i, n - i);
      U(w ^ (static_cast<uint64_t>(n - i) << 56));
    }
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
inline bool IsInst(void* mat) {
  void* vt = nullptr;
  return mat && allocslab::ReadBytes(static_cast<uint8_t*>(mat), &vt, sizeof(vt)) && vt == g_env.vtInst;
}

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

// ---- The static part of the guard, per shader (MetaShaderImpl2): the binder map, each binder's class and shader
// sub-item, BaseBinder's parameter list (type, handle, index, aux, the array and element size it reads, the texture
// variable's type) and GeometryBinder's record counts. Built once per shader and reused; rebuilt when the map's head
// or first node changes, and every 256 frames (bounds how long a changed list could go unseen; the metashader
// parameter lists are built with the shader and not edited afterwards). The per-item part reads only the render
// sub-items' values. Render thread only.
struct ParamPlan {
  int32_t kind;  // ParamArray: 1 value, 2 texture triple, 3 texture pair
  uint32_t off, size;
  int32_t idx;
  int32_t texType;
  int64_t handle;
};
struct BinderPlan {
  BinderKind kind = kBkNone;
  std::vector<ParamPlan> params;  // BaseBinder
  uint32_t n50 = 0, n68 = 0;      // GeometryBinder: buffer / stream records of the shader sub-item
};
struct ShaderPlan {
  uint8_t* head = nullptr;
  uint8_t* first = nullptr;
  uint64_t built = 0;  // frame
  uint64_t staticHash = 0;
  int why = kGOk;
  int nTex = 0;
  std::vector<BinderPlan> b;
};
std::unordered_map<uint8_t*, ShaderPlan> g_plans;
uint64_t g_planBuilds = 0;
uint64_t g_guardFrame = 0;  // the frame number the plans age against (render thread)

int BuildShaderPlanRaw(const Env& e, uint8_t* impl, ShaderPlan& p) {
  H h;
  void* binders[64];
  const int n = tcen::WalkBindersRaw(impl, binders, 64);
  if (n < 0 || n >= 64) return kGShape;
  auto* shader = *reinterpret_cast<uint8_t**>(impl + 0x48);
  auto* table = *reinterpret_cast<uint8_t**>(shader + 0xc8);
  auto* head = *reinterpret_cast<uint8_t**>(impl + 0x3c8);
  auto* node = *reinterpret_cast<uint8_t**>(head);
  for (int i = 0; i < n; ++i) {
    void* vt = *reinterpret_cast<void**>(binders[i]);
    BinderPlan bp;
    bp.kind = KindOf(e, vt);
    if (bp.kind == kBkOther) return kGContext;
    auto* ss = *reinterpret_cast<uint8_t**>(node + 0x48);
    h.U(static_cast<uint64_t>(bp.kind)), h.P(vt), h.P(ss);
    if (bp.kind == kBkBase) {
      auto* ph = *reinterpret_cast<uint8_t**>(ss + 0x10);
      int steps = 0;
      for (auto* pn = *reinterpret_cast<uint8_t**>(ph); pn != ph; pn = *reinterpret_cast<uint8_t**>(pn)) {
        if (++steps > 512) return kGShape;
        const int type = *reinterpret_cast<int32_t*>(pn + 0xc0);
        ParamPlan pp{};
        pp.handle = *reinterpret_cast<int64_t*>(pn + 0xb8);
        pp.idx = *reinterpret_cast<int32_t*>(pn + 0xc4);
        h.U(static_cast<uint64_t>(type)), h.U(static_cast<uint64_t>(pp.handle)), h.U(static_cast<uint64_t>(pp.idx));
        h.U(*reinterpret_cast<uint64_t*>(pn + 0x108));
        if (type == 13) return kGVirtualParam;
        pp.kind = ParamArray(type, &pp.off, &pp.size);
        if (pp.kind < 0) return kGUnknownParam;
        if (pp.kind == 0) continue;
        if (pp.idx < 0 || pp.idx > 4096) return kGShape;
        pp.texType = -1;
        if (pp.kind >= 2) {
          if (++p.nTex > 24) return kGShape;
          pp.texType = pp.handle >= 0 ? *reinterpret_cast<int32_t*>(table + pp.handle * 0x50 + 0xc) : -1;
        }
        bp.params.push_back(pp);
      }
    } else if (bp.kind == kBkGeo) {
      for (uint32_t vec : {0x50u, 0x68u}) {
        auto* rb = *reinterpret_cast<uint8_t**>(ss + vec);
        auto* re = *reinterpret_cast<uint8_t**>(ss + vec + 8);
        if (re < rb || re - rb > 0x98 * 64) return kGShape;
        const uint32_t cnt = static_cast<uint32_t>((re - rb) / 0x98);
        for (uint32_t k = 0; k < cnt; ++k)
          h.U(*reinterpret_cast<uint64_t*>(rb + k * 0x98 + 0x88)), h.U(*reinterpret_cast<uint64_t*>(rb + k * 0x98 + 0x90));
        (vec == 0x50u ? bp.n50 : bp.n68) = cnt;
      }
    } else if (bp.kind == kBkMpa) {
      h.U(*reinterpret_cast<uint64_t*>(ss + 0x80));
    }
    p.b.push_back(std::move(bp));
    auto* r = *reinterpret_cast<uint8_t**>(node + 0x10);  // advance exactly like WalkBindersRaw
    if (!r[0x19]) {
      node = r;
      int down = 0;
      for (auto* l = *reinterpret_cast<uint8_t**>(node); !l[0x19]; l = *reinterpret_cast<uint8_t**>(node)) {
        if (++down > tcen::kMaxTreeDepth) return kGShape;
        node = l;
      }
    } else {
      int up = 0;
      auto* par = *reinterpret_cast<uint8_t**>(node + 8);
      while (!par[0x19] && node == *reinterpret_cast<uint8_t**>(par + 0x10)) {
        if (++up > tcen::kMaxTreeDepth) return kGShape;
        node = par;
        par = *reinterpret_cast<uint8_t**>(par + 8);
      }
      node = par;
    }
  }
  p.staticHash = h.v;
  return kGOk;
}

// The binders' item-dependent inputs (raw; SEH by the caller).
int GuardBindersRaw(const Env& e, uint8_t* impl, uint8_t* rItem, H& h, Guard& g) {
  auto* head = *reinterpret_cast<uint8_t**>(impl + 0x3c8);
  auto* first = *reinterpret_cast<uint8_t**>(head);
  auto it = g_plans.find(impl);
  if (it == g_plans.end() || it->second.head != head || it->second.first != first ||
      g_guardFrame - it->second.built > 256) {
    ShaderPlan& slot = g_plans[impl];
    slot.head = head, slot.first = first, slot.built = g_guardFrame, slot.why = kGFault, slot.b.clear();
    ShaderPlan fresh;  // a fault while building leaves the slot as a fault until the map changes or it ages out
    fresh.head = head, fresh.first = first, fresh.built = g_guardFrame;
    fresh.why = BuildShaderPlanRaw(e, impl, fresh);
    slot = std::move(fresh);
    g_planBuilds++;
    it = g_plans.find(impl);
  }
  const ShaderPlan& p = it->second;
  h.U(p.staticHash);
  if (p.why != kGOk) return p.why;
  auto* subs = *reinterpret_cast<uint8_t**>(rItem + 0x18);
  for (size_t i = 0; i < p.b.size(); ++i) {
    const BinderPlan& bp = p.b[i];
    auto* rs = *reinterpret_cast<uint8_t**>(subs + i * 0x10);
    h.P(rs);
    if (!rs) continue;
    if (bp.kind == kBkGeo) {
      auto* b = *reinterpret_cast<uint8_t**>(rs + 0x08);
      auto* en = *reinterpret_cast<uint8_t**>(rs + 0x10);
      if (en < b || en - b > 0x10 * 256) return kGShape;
      for (auto* q = b; q < en; q += 0x10) {
        auto* obj = *reinterpret_cast<uint8_t**>(q);
        h.P(obj), h.U(*reinterpret_cast<uint64_t*>(q + 8));
        if (!obj) continue;
        auto* buf = *reinterpret_cast<uint8_t**>(obj + 8);  // the buffer object DX11Shader slot 37 gets
        h.P(buf);
        // what setVertexBuffers makes of it [V 0x1ad10]: the ID3D11Buffer at +0x130, the stride at +0x150 (the same
        // object can get another D3D buffer)
        if (buf) h.P(*reinterpret_cast<void**>(buf + 0x130)), h.U(*reinterpret_cast<uint32_t*>(buf + 0x150));
      }
      for (int which = 0; which < 2; ++which) {
        const uint32_t cnt = which ? bp.n68 : bp.n50;
        auto* arr = *reinterpret_cast<uint8_t**>(rs + (which ? 0x38 : 0x20));
        if (!arr) continue;
        for (uint32_t k = 0; k < cnt; ++k) {
          auto* obj = *reinterpret_cast<uint8_t**>(arr + k * 8);
          h.P(obj);
          if (obj) h.P(*reinterpret_cast<void**>(obj));
        }
      }
      h.U(*reinterpret_cast<uint32_t*>(rs + 0x50));
    } else if (bp.kind == kBkBase) {
      for (const ParamPlan& pp : bp.params) {
        auto* arr = *reinterpret_cast<uint8_t**>(rs + pp.off);
        const uint8_t* el = arr + static_cast<size_t>(pp.idx) * pp.size;
        h.B(el, pp.size);
        if (pp.kind < 2) continue;
        TexUse& t = g.tex[g.nTex++];
        t.aux = pp.kind == 2 ? *reinterpret_cast<const int64_t*>(el) : -1;
        t.tex = *reinterpret_cast<uint8_t* const*>(el + (pp.kind == 2 ? 8 : 0));
        t.type = pp.texType;
        t.view = nullptr;
        if (t.tex) {
          if (!e.texOk || pp.handle < 0) return kGTexture;
          if (gbbatch::PredictView(e.tex, t.tex, t.aux, t.type, 0, &t.view) != gbbatch::kOk) return kGTexture;
        }
        h.P(t.tex), h.P(t.view);
      }
    } else if (bp.kind == kBkMpa) {
      h.P(*reinterpret_cast<void**>(rs + 0x190));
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
  auto* geo = *reinterpret_cast<uint8_t**>(rItem);  // [renderItem]: its [0] is the index buffer object
  h.P(geo);
  if (geo) {  // RenderAPI vt[33] puts it in shader+0x1a0; the draw binds [ib+0x28], R16 if [ib+0x3c] == 4 [V 0x1a9c0]
    auto* ib = *reinterpret_cast<uint8_t**>(geo);
    h.P(ib);
    if (ib) h.P(*reinterpret_cast<void**>(ib + 0x28)), h.U(*reinterpret_cast<uint32_t*>(ib + 0x3c));
  }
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
enum IaSub : int { kIaLayout, kIaVb, kIaIb, kIaTopo, kIaSubs };
const char* const kIaSubName[kIaSubs] = {"layout", "vertex buffers", "index buffer", "topology"};
struct State {
  uint64_t c[kComps] = {};
  uint64_t ia[kIaSubs] = {};  // the IA component's parts (kCIa hashes them)
  uint64_t iaLeft = 0;        // vertex-buffer slots past the shader's streams: left by earlier draws, not compared
  // the draw's arguments as hashed in kCArgs (gap notes name the ones that changed): slot, pass, shader, primitive,
  // then for drawIndirect the args object, its ID3D11Buffer and the offset, for draw the three ints
  uint64_t args[7] = {};
  bool full = false;  // args and IA seen (a renderer draw followed the Apply)
};
const char* const kArgName[7] = {"slot", "pass", "shader", "primitive", "args object / int 1", "args buffer / int 2",
                                 "offset / int 3"};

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
// Refused items (no guard, or no usable packet): drawn stock without a guard or a probe until `until`; the back-off
// doubles while the same guard keeps being refused (8 .. 256 frames). Live 2026-12-06: a refusal re-probed every
// frame cost +2.6 ms RT with nothing replayed.
struct Refusal {
  uint64_t guard = 0;
  uint64_t until = 0;
  uint32_t backoff = 0;
};
std::unordered_map<Key, Refusal, KeyHash> g_refused;
constexpr uint32_t kBackoffMin = 8, kBackoffMax = 256;
// Fault breakers (live 2026-12-06: a wrong getter signature faulted on every forest item, ~1 ms per SEH exception in
// DCS, 0.5 fps). Instancer2's getters are dropped after kInstFaultMax faults (its items refused, no call); more than
// kFrameFaultMax guard faults in one frame turn the recorder off for the session. Reset by Install.
constexpr int kInstFaultMax = 16, kFrameFaultMax = 64;
int g_instFaults = 0;
bool g_instOff = false;
int g_frameFaults = 0;
std::atomic<bool> g_faultOff{false};
uint64_t g_cooled = 0;  // item calls drawn stock straight away (refused item in its back-off; render thread)
// Render-thread time of the recorder's own work per frame (rdtsc; the TSC rate measured at Install).
struct TimeCounters {
  uint64_t guard = 0, skip = 0, flush = 0, probe = 0, probes = 0, probesSaved = 0;
  uint64_t exec = 0, restore = 0;    // of skip + flush: ExecuteCommandList, the effect/streaming restore
  uint64_t stock = 0, stockN = 0;    // DCS's own vt[8] for items drawn stock while replay is on (cycles, calls)
  uint64_t probesCapped = 0, probeMax = 0;  // probes deferred by the per-frame cap; most probes in one frame
  uint64_t probeCall = 0;  // DCS's call of a probed item, with our snapshots and setter measures inside it
  // review G-08: fixed costs added after the 15:35 run: the entry snapshot per call, the flush checks per flush
  uint64_t entry = 0, preflight = 0;
  uint64_t plan = 0;  // Q23: BuildPlan at the end of each terrain call (NoteCall is one push_back: timed offline)
};
TimeCounters g_tm;
double g_tscPerMs = 3.0e6;
void Refuse(const Key& k, uint64_t guard, uint64_t frame) {
  Refusal& r = g_refused[k];
  r.backoff = (r.backoff && r.guard == guard) ? (std::min)(r.backoff * 2, kBackoffMax) : kBackoffMin;
  r.guard = guard;
  r.until = frame + r.backoff;
}

struct Rec {
  uint64_t guard = 0;
  State st;
  uint64_t frame = 0;
};

struct Counters {
  uint64_t frames = 0, draws = 0, itemCalls = 0, guardWhy[kGuardWhys] = {};
  uint64_t firstSeen = 0, guardChanged = 0, guarded = 0, exact = 0, gaps = 0, gapComp[kComps] = {};
  uint64_t gapIa[kIaSubs] = {}, leftoverChanged = 0;
  uint64_t noDraw = 0;  // Applies with no renderer draw after them (state compared without args / IA)
  uint64_t seqPairs = 0, seqSame = 0, listCalls = 0, listInOrder = 0, listMissing = 0;
  uint64_t faults = 0;
  // occasions (audit C2): draws whose state differs from the previous record of their key, and how many of those the
  // guard saw change (the rest are GUARD GAPS). Zero occasions: the guard was not put to the test.
  uint64_t stateChanged = 0, stateChangedSeen = 0;
};
Counters g_c;  // render thread
std::unordered_map<Key, Rec, KeyHash> g_recs;
std::atomic<bool> g_on{false};
std::atomic<DWORD> g_rt{0};
std::atomic<int> g_inHook{0};
std::atomic<uint64_t>* g_frameSrc = nullptr;
uint64_t g_frame = ~0ull;
int g_viewCount[32] = {};
std::unordered_map<uint64_t, int> g_idCount;
// Sentinel (audit T8): every g_sentPeriod frames one item, in rotation over the calls of the frame and their items,
// is drawn by DCS with a fresh probe and compared with its record (latch on a difference). Verify needs not be on.
int g_sentPeriod = 2;
int g_callsThis = 0, g_callsLast = 0;
std::unordered_map<int, int> g_itemsLast;  // call identity -> item calls it had last frame
thread_local int t_sentOrd = -1;
struct SentCounters {
  uint64_t runs = 0, same = 0, diff = 0, unusable = 0;
};
SentCounters g_sent;  // per frame: calls seen per (shading, targets, viewport) identity
// Probe cap (audit R2): at most kProbeCap probes per frame; the rest stay stock and are probed in later frames.
int g_probeCap = 32;  // tests lower it
int g_frameProbes = 0;
// Records not seen for kExpireFrames are dropped (audit R3), swept every kSweepFrames; a mission event clears all.
constexpr uint64_t kExpireFrames = 600, kSweepFrames = 256;
std::atomic<bool> g_missionReq{false};
void NoteMissionEvent() { g_missionReq.store(true, std::memory_order_release); }
uint64_t g_missionClears = 0, g_expired = 0;
// Per-frame recorder work on the render thread (guard + skip + flush + probe cycles): window max, median, p95.
uint64_t g_frameWork = 0;
std::vector<uint32_t> g_frameWorkUs;
uint64_t g_terrFrame = 0;  // TerrHook cycles in this frame (entry to exit, in-scope calls)
std::vector<float> g_terrUs[2];  // per frame (us): [0] replay off, [1] replay on (Alternate)
std::vector<float> g_altWin[2];  // per 32-frame window: mean us per frame
// review G-06: the same windows pooled over the whole block (the 10 s line alone gives +-70-200 us), only while the
// replay is not latched off; the item calls the replay could take and those executed from lists, for the share
std::vector<float> g_altPool[2];
uint64_t g_altPoolLatched = 0;      // windows left out: replay latched off
uint64_t g_itemCallsOn = 0;         // window: item calls in frames the replay could take
uint64_t g_poolCallsOn = 0, g_poolExec = 0;
int g_altPoolBlock = -1;
int BlockNow();  // g_block (below)
// Two-sided 95 % Student t for df degrees of freedom (the 10 s line has 6-8 windows a side: 1.96 was 15-20 % narrow)
double TCrit(size_t df) {
  static const double t[] = {0,     12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228,
                             2.201, 2.179,  2.160, 2.145, 2.131, 2.120, 2.110, 2.101, 2.093, 2.086, 2.080,
                             2.074, 2.069,  2.064, 2.060, 2.056, 2.052, 2.048, 2.045, 2.042};
  if (df == 0) return 0;
  if (df <= 30) return t[df];
  return df <= 60 ? 2.000 : df <= 120 ? 1.980 : 1.960;
}
// sequences: per (shading, view) the items of this and the previous frame
std::map<std::pair<int, int>, std::vector<void*>> g_seqNow, g_seqPrev;
std::map<std::pair<int, int>, std::unordered_map<void*, void*>> g_succPrev;  // item -> next item, previous frame
struct GapNote {
  int shading, view, apply, comps, iaMask;
  void *mat, *item;
  bool inst;  // Instancer2 (forest, indirect draws)
  uint64_t argsWas[7], argsNow[7];  // draw arguments before and now (draw-args gaps)
};
std::vector<GapNote> g_gapNotes;  // first 16 per window

// render-thread context
thread_local int t_depth = 0, t_shading = 0, t_view = 0, t_pass = 0, t_apply = 0;
thread_local int t_viewOrd = 0;  // the call's ordinal among this shading's calls in the frame (logs only)
thread_local void* t_mat = nullptr;
thread_local void* t_item = nullptr;
thread_local bool t_inItem = false;
thread_local uint64_t t_guard = 0;
thread_local bool t_guardOk = false;
thread_local State t_st;
thread_local bool t_haveSt = false;
thread_local const std::vector<void*>* t_list = nullptr;  // renderable's list (items), read at the render call
thread_local std::vector<void*> t_noSeq;                    // (empty: the sequence is not kept outside observe)
thread_local size_t t_listPos = 0;
std::vector<void*> g_listBuf;  // render thread
void* g_ctx = nullptr;         // DCS's immediate context (renderer +0x30), read at the first draw
ID3D11DeviceContext1* g_imm1 = nullptr;  // its ID3D11DeviceContext1 (one reference): CB bindings with offsets
ID3D11DeviceContext* g_imm1Of = nullptr;
ID3D11DeviceContext1* Imm1(ID3D11DeviceContext* imm) {
  if (g_imm1Of != imm) {
    defrec::SafeRelease(g_imm1);
    if (imm) imm->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g_imm1));
    g_imm1Of = imm;
  }
  return g_imm1;
}
// VS (0) and PS (1) constant-buffer bindings of a context (references held until Release).
struct CbNow {
  ID3D11Buffer* b[defrec::kCbSlots] = {};
  UINT first[defrec::kCbSlots] = {}, num[defrec::kCbSlots] = {};
  void Release() {
    for (auto*& x : b) defrec::SafeRelease(x);
  }
};
inline bool GetCbs(ID3D11DeviceContext1* c1, CbNow now[2]) {
  if (!c1) return false;
  c1->VSGetConstantBuffers1(0, defrec::kCbSlots, now[0].b, now[0].first, now[0].num);
  c1->PSGetConstantBuffers1(0, defrec::kCbSlots, now[1].b, now[1].first, now[1].num);
  return true;
}
// The probe: the CB bindings before the item's FX Apply, and the slots that Apply bound to another buffer or range
// (the item's own; the others were bound by the pass and are copied at every flush).
thread_local CbNow t_preCb[2];
thread_local bool t_preCbOk = false;
thread_local uint32_t t_itemCbMask[2] = {};
// The same for shader resources and samplers (audit T1: SRVs / samplers bound by the pass were replayed from the
// probe): slots the Apply changed are the item's; the others must still be bound as at the probe at every flush.
constexpr UINT kViewSnap = defrec::kSrvSlots;  // all 128 SRV slots (live 2026-12-06: DCS binds pass globals up to t123)
struct ViewNow {
  ID3D11ShaderResourceView* srv[kViewSnap] = {};
  ID3D11SamplerState* samp[defrec::kSampSlots] = {};
  void Get(ID3D11DeviceContext* c, int st) {
    if (st)
      c->PSGetShaderResources(0, kViewSnap, srv), c->PSGetSamplers(0, defrec::kSampSlots, samp);
    else
      c->VSGetShaderResources(0, kViewSnap, srv), c->VSGetSamplers(0, defrec::kSampSlots, samp);
  }
  void Release() {
    for (auto*& x : srv) defrec::SafeRelease(x);
    for (auto*& x : samp) defrec::SafeRelease(x);
  }
};
thread_local ViewNow t_preViews[2];
thread_local std::bitset<kViewSnap> t_itemSrvMask[2];
thread_local uint32_t t_itemSampMask[2] = {};
// The pass's own SRV / sampler bindings: those at the entry of the terrain call, before any item ran (identities
// only, no references). A slot the item's Apply did not change is the pass's only if it still holds that; otherwise an
// earlier item's Apply left it there, and the item's shaders do not read it (else its Apply binds it, or DCS skipped
// binding the very view it needs). Live 2026-12-06 round h: those leftovers failed every flush check (F-4E 525 of
// 525) and showed as sentinel differences (F-16).
struct EntryViews {
  const void* srv[2][kViewSnap];
  const void* samp[2][defrec::kSampSlots];
  bool ok;
};
thread_local EntryViews t_entry{};
void TakeEntry(ID3D11DeviceContext* c) {
  for (int st = 0; st < 2; ++st) {
    ViewNow v;
    v.Get(c, st);
    for (UINT i = 0; i < kViewSnap; ++i) t_entry.srv[st][i] = v.srv[i];
    for (UINT i = 0; i < defrec::kSampSlots; ++i) t_entry.samp[st][i] = v.samp[i];
    v.Release();
  }
  t_entry.ok = true;
}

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

void ExpireAndClear(uint64_t f);
void NewFrame(uint64_t f) {
  g_frameFaults = 0;
  g_frameProbes = 0;
  if (g_frame != ~0ull) {
    g_frameWorkUs.push_back(static_cast<uint32_t>((std::min)(4.0e9, g_frameWork * 1000.0 / g_tscPerMs)));
    g_frameWork = 0;
    if (g_terrFrame && g_alternate.load(std::memory_order_relaxed)) {
      const int on = AltOff() ? 0 : 1;
      g_terrUs[on].push_back(static_cast<float>(g_terrFrame * 1000.0 / g_tscPerMs));
      static double winSum = 0;
      static int winN = 0;
      winSum += g_terrUs[on].back(), winN++;
      if ((g_altFrame + 1) % kAltFrames == 0 && winN) {
        const float wv = static_cast<float>(winSum / winN);
        g_altWin[on].push_back(wv), winSum = 0, winN = 0;
        if (BlockNow() != g_altPoolBlock)
          g_altPool[0].clear(), g_altPool[1].clear(), g_altPoolLatched = 0, g_poolCallsOn = 0, g_poolExec = 0,
              g_altPoolBlock = BlockNow();
        if (g_replayLatched.load(std::memory_order_relaxed))
          g_altPoolLatched++;
        else
          g_altPool[on].push_back(wv);
      }
    }
    g_terrFrame = 0;
  }
  g_altFrame = f;
  g_idCount.clear();
  g_callsLast = g_callsThis, g_callsThis = 0;
  ExpireAndClear(f);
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
  g_guardFrame = f;
  memset(g_viewCount, 0, sizeof(g_viewCount));
  SwapPlans();  // the plans built in the frame before are this frame's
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
  const uint64_t tEnter = __rdtsc();
  const int sDepth = t_depth, sSh = t_shading, sView = t_view, sVo = t_viewOrd;
  const std::vector<void*>* sList = t_list;
  const size_t sPos = t_listPos;
  const int sOrd = t_ord;
  t_ord = 0;
  t_shading = sh;
  // The call's identity (audit T3): shading, the bound depth and colour target and the viewport, and how many calls
  // of that identity came before in this frame. A call DCS skips or one we do not see shifts no other call's key.
  {
    t_viewOrd = g_viewCount[sh]++;
    H id;
    id.U(static_cast<uint64_t>(sh));
    if (auto* imm = static_cast<ID3D11DeviceContext*>(g_ctx)) {
      ID3D11RenderTargetView* rtv = nullptr;
      ID3D11DepthStencilView* dsv = nullptr;
      imm->OMGetRenderTargets(1, &rtv, &dsv);
      id.P(rtv), id.P(dsv);
      if (rtv) rtv->Release();
      if (dsv) dsv->Release();
      D3D11_VIEWPORT vp{};
      UINT n = 1;
      imm->RSGetViewports(&n, &vp);
      id.B(reinterpret_cast<const uint8_t*>(&vp), sizeof(vp));
    } else {
      id.U(0xffffu + static_cast<uint64_t>(t_viewOrd));  // no context yet: the ordinal
    }
    const int occ = g_idCount[id.v]++;
    id.U(static_cast<uint64_t>(occ));
    t_view = static_cast<int>(id.v & 0x7fffffff);
  }
  const int sSent = t_sentOrd;
  {
    const int idx = g_callsThis++;
    t_sentOrd = -1;
    if (g_sentPeriod > 0 && g_callsLast > 0 && g_frame % static_cast<uint64_t>(g_sentPeriod) == 0) {
      const uint64_t turn = g_frame / static_cast<uint64_t>(g_sentPeriod);
      auto n = g_itemsLast.find(t_view);
      if (idx == static_cast<int>(turn % g_callsLast) && n != g_itemsLast.end() && n->second > 0)
        t_sentOrd = static_cast<int>((turn / g_callsLast) % static_cast<uint64_t>(n->second));
    }
  }
  t_list = ReadList(static_cast<uint8_t*>(self), g_listBuf) ? &g_listBuf : nullptr;
  t_listPos = 0;
  t_depth = sDepth + 1;
  t_callSeqClear();
  std::unique_ptr<EntryViews> sEntry;  // a nested call keeps the outer call's entry bindings
  if (sDepth > 0) sEntry = std::make_unique<EntryViews>(t_entry);
  t_entry.ok = false;
  if (g_replay.load(std::memory_order_relaxed) && !g_replayLatched.load(std::memory_order_relaxed) && g_ctx &&
      !AltOff()) {  // review G-07: an off frame of the Alternate probes nothing and pays nothing
    const uint64_t te = __rdtsc();
    TakeEntry(static_cast<ID3D11DeviceContext*>(g_ctx));
    g_frameWork += __rdtsc() - te;
    g_tm.entry += __rdtsc() - te;
  }
  if (!VerifyDue(sh, t_view) || !VerifyCall(self, shading, ctx, flags)) {
    g_terrOrig(self, shading, ctx, flags);
    Flush();  // a run open at the end of the call is drawn before anything else of the frame
  }
  if (g_replay.load(std::memory_order_relaxed) && !g_replayLatched.load(std::memory_order_relaxed) &&
      !(g_alternate.load(std::memory_order_relaxed) && (((g_altFrame + 1) / kAltFrames) & 1))) {
    if (g_prepareOnRt.load(std::memory_order_relaxed)) EnsureWorker();  // tests; live: made by Tick, off the frame
    const uint64_t tb = __rdtsc();
    BuildPlan();  // (the plan is for the next frame: none when the next frame is an off frame)
    g_tm.plan += __rdtsc() - tb;  // Q23: never timed before (PREP-builds.md Q23)
  } else {
    t_callSeqClear();
  }
  if (t_depth == 1) g_terrFrame += __rdtsc() - tEnter;
  if (t_ord > 0) g_itemsLast[t_view] = t_ord;
  if (sEntry)
    t_entry = *sEntry;
  else
    t_entry.ok = false;
  t_depth = sDepth, t_shading = sSh, t_view = sView, t_list = sList, t_listPos = sPos, t_ord = sOrd, t_viewOrd = sVo;
  t_sentOrd = sSent;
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
  bool changed = false;
  for (int c = 0; c < kComps; ++c)
    changed |= r.st.c[c] != st.c[c] && (st.full || (c != kCIa && c != kCArgs));
  if (changed) g_c.stateChanged++;
  if (r.guard != t_guard) {
    g_c.guardChanged++;
    if (changed) g_c.stateChangedSeen++;
  } else {
    g_c.guarded++;
    int comps = 0;
    for (int c = 0; c < kComps; ++c)
      if (r.st.c[c] != st.c[c] && (st.full || (c != kCIa && c != kCArgs))) comps |= 1 << c;
    if (st.full && r.st.full && r.st.iaLeft != st.iaLeft) g_c.leftoverChanged++;
    if (!comps) {
      g_c.exact++;
    } else {
      g_c.gaps++;
      for (int c = 0; c < kComps; ++c)
        if (comps & (1 << c)) g_c.gapComp[c]++;
      int iaMask = 0;
      if (comps & (1 << kCIa))
        for (int q = 0; q < kIaSubs; ++q)
          if (r.st.ia[q] != st.ia[q]) iaMask |= 1 << q, g_c.gapIa[q]++;
      if (g_gapNotes.size() < 16) {
        GapNote n{k.shading, k.view, k.apply, comps, iaMask, k.mat, k.item, IsInst(k.mat), {}, {}};
        memcpy(n.argsWas, r.st.args, sizeof(n.argsWas)), memcpy(n.argsNow, st.args, sizeof(n.argsNow));
        g_gapNotes.push_back(n);
      }
    }
  }
  r.guard = t_guard;
  r.st = st;
  r.frame = g_frame;
}

// replay (defined below, after the hooks it extends)
struct ItemRec;
struct Packet;
void ProbeApply(uint8_t* pass);
void ProbeDraw(ID3D11DeviceContext* ctx, void* renderer, int slot, uint64_t c, uint64_t d, uint64_t e, uint64_t f);
bool InstVolatile(uint8_t* item, uint8_t* ctx, uint64_t* out);
bool TrySkip(MatFn orig, void* mat, void* item, void* ctx, void* renderable, uint64_t guard);
void NoteCall(void* mat, void* item);
void BuildPlan();
void SwapPlans();
void t_callSeqClear();
void EnsureWorker();
void BeginProbe(void* mat);
void EndProbe(void* mat, void* item, uint64_t guard);
void Flush();
bool SkipOpen();  // a run of skipped items not drawn yet (t_skip, below)
void DiagReprobe(MatFn orig, void* mat, void* item, void* ctx, void* renderable);
void ClearOverlay();
bool Sentinel(MatFn orig, void* mat, void* item, void* ctx, void* renderable, uint64_t guard);

bool NeedProbe(void* mat, void* item, uint64_t guard);  // with the replay block (g_items)
void MatCommon(MatFn orig, void* mat, void* item, void* ctx, void* renderable) {
  if (t_depth <= 0 || !OnRt() || g_faultOff.load(std::memory_order_relaxed)) {
    // review G-05: the recorder switched off in the middle of a call (Quiesce at a log line or a block change): the
    // open run is drawn before this item, in order, and its effect state restored before DCS's next item writes
    if (t_depth > 0 && SkipOpen()) Flush();
    return orig(mat, item, ctx, renderable);
  }
  const int ord = t_ord++;
  if (t_ordLog) t_ordLog->push_back({mat, item});
  if (t_reprobeOrd >= 0) {  // verify diagnosis: a stock run that probes one call
    if (ord == t_reprobeOrd) return DiagReprobe(orig, mat, item, ctx, renderable);
    return orig(mat, item, ctx, renderable);
  }
  const bool observe = g_observe.load(std::memory_order_relaxed);
  const bool replay = g_replay.load(std::memory_order_relaxed) && !t_stockOnly &&
                      !g_replayLatched.load(std::memory_order_relaxed) && !AltOff();
  if (!observe && !replay) {  // replay off or latched: DCS alone, no guard
    if (SkipOpen()) Flush();  // switched off in the middle of a call (G-05)
    return orig(mat, item, ctx, renderable);
  }
  g_c.itemCalls++;
  if (replay) g_itemCallsOn++;  // item calls the replay could take (the share executed from lists: alternate line)
  if (!observe) {  // a refused item in its back-off
    auto rf = g_refused.find(Key{mat, item, t_shading, t_view, -1});
    if (rf != g_refused.end() && g_frame < rf->second.until) {
      NoteCall(mat, item);
      const uint64_t t0 = __rdtsc();
      Flush();
      g_tm.flush += __rdtsc() - t0;
      g_cooled++;
      return orig(mat, item, ctx, renderable);
    }
  }
  // sequence against the previous frame and the renderable's list (observe only)
  std::vector<void*>& seq = observe ? g_seqNow[{t_shading, t_view}] : t_noSeq;
  if (!seq.empty()) {
    auto pit = g_succPrev.find({t_shading, t_view});
    if (pit != g_succPrev.end()) {
      g_c.seqPairs++;
      auto s2 = pit->second.find(seq.back());  // the previous item's successor in the previous frame
      if (s2 != pit->second.end() && s2->second == item) g_c.seqSame++;
    }
  }
  if (observe) seq.push_back(item);
  if (observe && t_list) {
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
  uint64_t t0 = __rdtsc();
  int passIdx = 0;
  Guard g;
  int why = ItemGuard(g_env, static_cast<uint8_t*>(mat), static_cast<uint8_t*>(item), t_view, passIdx, g);
  if (why == kGOk && *static_cast<void**>(mat) == g_env.vtInst) {  // Instancer2's per-view inputs
    uint64_t vol = 0;
    if (g_instOff) {
      why = kGFault;  // its getters faulted: refused without calling them
    } else if (InstVolatile(static_cast<uint8_t*>(item), static_cast<uint8_t*>(ctx), &vol)) {
      g.hash = (g.hash ^ vol) * 1099511628211ull;
    } else {
      why = kGFault;
      if (++g_instFaults >= kInstFaultMax && !g_instOff) {
        g_instOff = true;
        Log("terrain rec: Instancer2 getters faulted %d times; its items are drawn by DCS for the session", g_instFaults);
      }
    }
  }
  if (why == kGFault && ++g_frameFaults > kFrameFaultMax && !g_faultOff.exchange(true)) {
    Log("terrain rec: %d guard faults in one frame; the recorder is off for the session (DCS draws everything)",
        g_frameFaults);
    g_replayLatched.store(true);
  }
  g_tm.guard += __rdtsc() - t0;
  g_frameWork += __rdtsc() - t0;
  g_c.guardWhy[why]++;
  if (replay) NoteCall(mat, item);  // every call, guarded or not: the next frame's segments must not span a stock item
  if (replay && why == kGOk && ord == t_sentOrd && !t_noProbe && Sentinel(orig, mat, item, ctx, renderable, g.hash))
    return;  // drawn by DCS, compared with its record
  if (replay && why == kGOk && ord >= t_allowLo && ord < t_allowHi) {
    t0 = __rdtsc();
    const bool skipped = TrySkip(orig, mat, item, ctx, renderable, g.hash);
    g_tm.skip += __rdtsc() - t0;
    g_frameWork += __rdtsc() - t0;
    if (skipped) return;  // drawn from a list later
  }
  if (replay) {  // the skipped items before this stock draw
    t0 = __rdtsc();
    Flush();
    g_tm.flush += __rdtsc() - t0;
    g_frameWork += __rdtsc() - t0;
  }
  if (replay && why != kGOk) Refuse(Key{mat, item, t_shading, t_view, -1}, 0, g_frame);  // not guardable: back off
  void* sMat = t_mat;
  void* sItem = t_item;
  const bool sIn = t_inItem, sOk = t_guardOk, sHave = t_haveSt;
  const int sApply = t_apply;
  const uint64_t sGuard = t_guard;
  t_mat = mat, t_item = item, t_inItem = true, t_guardOk = why == kGOk && observe, t_guard = g.hash, t_apply = 0;
  t_haveSt = false;
  // a probe only when the item has no record for this guard (a record, usable or refused, stays valid while the
  // guard holds: live 2026-12-06, re-probing items with valid records cost +12 ms on the F-4E)
  bool probe = replay && why == kGOk && !t_noProbe;
  if (probe && !NeedProbe(mat, item, g.hash)) {
    probe = false;
    g_tm.probesSaved++;
  }
  if (probe && g_frameProbes >= g_probeCap) {  // later frames probe the rest (no burst)
    probe = false;
    g_tm.probesCapped++;
  }
  if (probe) g_tm.probeMax = (std::max)(g_tm.probeMax, static_cast<uint64_t>(++g_frameProbes));
  if (probe) {
    t0 = __rdtsc();
    BeginProbe(mat);
    g_tm.probe += __rdtsc() - t0;
  }
  const uint64_t ts = __rdtsc();
  orig(mat, item, ctx, renderable);
  if (replay && !probe) g_tm.stock += __rdtsc() - ts, g_tm.stockN++;
  if (probe) g_tm.probeCall += __rdtsc() - ts, g_frameWork += __rdtsc() - ts;
  if (probe) {
    t0 = __rdtsc();
    EndProbe(mat, item, g.hash);
    g_tm.probe += __rdtsc() - t0;
    g_frameWork += __rdtsc() - t0;
    g_tm.probes++;
  }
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

bool ProbingNow();
uint64_t __fastcall ApplyHook(uint8_t* pass, uint64_t flags, void* ctx, uint64_t rs) {
  const bool snap = t_inItem && t_depth > 0 && ProbingNow() && OnRt();
  if (snap) {
    t_preCb[0].Release(), t_preCb[1].Release();
    t_preCbOk = GetCbs(Imm1(static_cast<ID3D11DeviceContext*>(g_ctx)), t_preCb);
    if (t_preCbOk)
      for (int st = 0; st < 2; ++st) t_preViews[st].Release(), t_preViews[st].Get(g_imm1, st);
  }
  const uint64_t r = g_applyOrig(pass, flags, ctx, rs);
  if (snap) {
    t_itemCbMask[0] = t_itemCbMask[1] = 0;
    CbNow post[2];
    if (t_preCbOk && GetCbs(g_imm1, post)) {
      for (int st = 0; st < 2; ++st)
        for (UINT i = 0; i < defrec::kCbSlots; ++i)
          if (post[st].b[i] != t_preCb[st].b[i] || post[st].first[i] != t_preCb[st].first[i] ||
              post[st].num[i] != t_preCb[st].num[i])
            t_itemCbMask[st] |= 1u << i;
    } else {
      t_preCbOk = false;
    }
    post[0].Release(), post[1].Release();
    t_preCb[0].Release(), t_preCb[1].Release();
    t_itemSrvMask[0].reset(), t_itemSrvMask[1].reset(), t_itemSampMask[0] = t_itemSampMask[1] = 0;
    if (t_preCbOk)
      for (int st = 0; st < 2; ++st) {
        ViewNow now;
        now.Get(g_imm1, st);
        for (UINT i = 0; i < kViewSnap; ++i)
          if (now.srv[i] != t_preViews[st].srv[i]) t_itemSrvMask[st].set(i);
        for (UINT i = 0; i < defrec::kSampSlots; ++i)
          if (now.samp[i] != t_preViews[st].samp[i]) t_itemSampMask[st] |= 1u << i;
        now.Release();
        t_preViews[st].Release();
      }
  }
  if (t_inItem && t_depth > 0 && OnRt()) {
    if (t_haveSt && t_guardOk) Finish(Key{t_mat, t_item, t_shading, t_view, t_apply - 1}, t_st);  // no draw after it
    t_haveSt = false;
    if (t_guardOk) {  // observe
      if (StateAfterApply(pass, rs, t_st))
        t_haveSt = true;
      else
        g_c.faults++;
    }
    ProbeApply(pass);  // replay probe of this item (no-op unless probing)
    t_apply++;
  }
  return r;
}

// IA from DCS's context and the draw's own arguments, after DCS's draw.
void AfterDraw(void* renderer, int slot, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
  auto* ctx = static_cast<ID3D11DeviceContext*>(nullptr);
  if (!allocslab::ReadBytes(static_cast<uint8_t*>(renderer) + 0x30, &ctx, sizeof(ctx)) || !ctx) return;
  g_ctx = ctx;
  if (!t_haveSt) {  // not observed: the replay probe only
    ProbeDraw(ctx, renderer, slot, c, d, e, f);
    return;
  }
  // the vertex-buffer slots this draw set: the current shader's stream count (renderer+0xe0 -> +0x1b0)
  // [V setVertexBuffers 0x1ad10]; slots past it hold earlier draws' buffers and are not this draw's state
  uint64_t streams = 8;
  uint8_t* shObj = nullptr;
  if (allocslab::ReadBytes(static_cast<uint8_t*>(renderer) + 0xe0, &shObj, sizeof(shObj)) && shObj)
    allocslab::ReadBytes(shObj + 0x1b0, &streams, sizeof(streams));
  if (streams > 8) streams = 8;
  H lay, vbh, ibh, top, left;
  ID3D11InputLayout* il = nullptr;
  ctx->IAGetInputLayout(&il);
  lay.P(il);
  if (il) il->Release();
  ID3D11Buffer* vb[8] = {};
  UINT st[8] = {}, off[8] = {};
  ctx->IAGetVertexBuffers(0, 8, vb, st, off);
  for (uint64_t i = 0; i < 8; ++i) {
    H& dst = i < streams ? vbh : left;
    dst.P(vb[i]), dst.U(st[i]), dst.U(off[i]);
    if (vb[i]) vb[i]->Release();
  }
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  UINT ibOff = 0;
  ctx->IAGetIndexBuffer(&ib, &fmt, &ibOff);
  ibh.P(ib), ibh.U(fmt), ibh.U(ibOff);
  if (ib) ib->Release();
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  ctx->IAGetPrimitiveTopology(&topo);
  top.U(topo);
  t_st.ia[kIaLayout] = lay.v, t_st.ia[kIaVb] = vbh.v, t_st.ia[kIaIb] = ibh.v, t_st.ia[kIaTopo] = top.v;
  t_st.iaLeft = left.v;
  H ia;
  for (uint64_t x : t_st.ia) ia.U(x);
  t_st.c[kCIa] = ia.v;
  H args;
  args.U(static_cast<uint64_t>(slot)), args.U(a), args.U(b), args.U(c), args.U(d);
  uint64_t* raw = t_st.args;
  raw[0] = static_cast<uint64_t>(slot), raw[1] = a, raw[2] = b, raw[3] = c, raw[4] = d;
  if (slot == kDrawIndSlot) {
    void* buf = nullptr;  // argsObj + 0x20 = the ID3D11Buffer
    if (d) allocslab::ReadBytes(reinterpret_cast<uint8_t*>(d) + 0x20, &buf, sizeof(buf));
    args.P(buf), args.U(e);
    raw[5] = reinterpret_cast<uint64_t>(buf), raw[6] = e;
  } else {
    args.U(e), args.U(f);  // draw: the three ints (counts / start)
    raw[5] = e, raw[6] = f;
  }
  t_st.c[kCArgs] = args.v;
  t_st.full = true;
  ProbeDraw(ctx, renderer, slot, c, d, e, f);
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
// Replay, step 1b part 1 (DESIGN.md §8): packets from the probe, skipped items drawn from a command list recorded
// inline at the flush point. Exact for the draws themselves (the bench proves it); the FX variable state and the
// streaming requests of skipped items (§8.1.3, §8.1.4) come in part 2, so [TerrainRec] Replay stays a developer key.
// ---------------------------------------------------------------------------
// The renderer's draw (slot 35) as D3D does it [V 0x14870]: vertices and start per primitive type (prim 1-5 only; the
// patch types 19-22 bind hull / domain shaders, which a packet does not carry).
inline bool PrimCounts(int prim, int n, int s, D3D11_PRIMITIVE_TOPOLOGY* topo, UINT* cnt, UINT* start) {
  int c = 0, st = 0;
  switch (prim) {
    case 1: c = n, st = s; break;
    case 2: c = n + n, st = s + s; break;
    case 3: c = n > 0 ? n + 1 : 0, st = s > 0 ? s + 1 : 0; break;
    case 4: c = n * 3, st = s * 3; break;
    case 5: c = n > 0 ? n + 2 : 0, st = s > 0 ? s : 0; break;
    default: return false;
  }
  *topo = static_cast<D3D11_PRIMITIVE_TOPOLOGY>(prim);
  *cnt = static_cast<UINT>(c), *start = static_cast<UINT>(st);
  return true;
}

enum DrawKind : uint8_t { kDkNone, kDkIndexed, kDkDraw, kDkIndexedInst, kDkInst, kDkIndexedIndirect, kDkIndirect };
struct DrawCall {
  uint8_t kind = kDkNone;
  UINT count = 0, start = 0, inst = 0;
  ID3D11Buffer* args = nullptr;  // indirect (one reference held)
  UINT argOff = 0;
};
struct Fix {
  uint8_t stage;  // 0 VS, 1 PS
  uint8_t slot;
  std::vector<uint8_t> bytes;
  uint8_t* cb = nullptr;      // DCS's SConstantBuffer the bytes were copied from
  std::vector<uint8_t> mine;  // per byte: 1 = written by the item before this draw (audit T2)
  uint64_t inherited = 0;     // hash of the other bytes (mine zeroed): what the draw took from before the item
};
// Bytes of each FX constant buffer the item being probed has written so far (1 per byte), found by running each
// numeric setter twice over two poison patterns (exact even when the value written equals the one there before).
thread_local std::unordered_map<uint8_t*, std::vector<uint8_t>> t_pvMask;
thread_local uint8_t* t_pvVar = nullptr;  // the numeric variable of the setter being run (PvNote)
inline uint64_t InheritedHash(const uint8_t* bytes, const std::vector<uint8_t>& mine, size_t n) {
  H h;
  uint8_t tmp[512];
  for (size_t o = 0; o < n; o += sizeof(tmp)) {
    const size_t k = (std::min)(sizeof(tmp), n - o);
    for (size_t i = 0; i < k; ++i) tmp[i] = (o + i < mine.size() && mine[o + i]) ? 0 : bytes[o + i];
    h.B(tmp, k);
  }
  return h.v;
}
struct Packet {
  defrec::PassState st{};
  std::vector<Fix> fixes;
  std::vector<std::pair<uint8_t*, void*>> userCbs;  // DCS's own (user-managed) FX CBs: (cb, its ID3D11Buffer +0x10)
  // CB slots bound by the pass (not a copy, not bound by the item's Apply): the list binds our buffer of the same size
  // with the packet's offsets, and each flush copies DCS's buffer bound there now into it (as gb_rec.h does for b6-b8:
  // DCS keeps two cPerView buffers and binds either; live 2026-12-06 F-4E). One reference each.
  ID3D11Buffer* passCopy[2][defrec::kCbSlots] = {};
  UINT passBytes[2][defrec::kCbSlots] = {};
  std::bitset<128> passSrv[2];  // SRV slots bound by the pass (checked at every flush)
  uint32_t passSamp[2] = {};    // sampler slots bound by the pass
  // slots the item's Apply bound (the rest: the pass's, or left by an earlier item and not read); the sentinel compares
  // only these
  std::bitset<128> itemSrv[2];
  uint32_t itemSamp[2] = {}, itemCb[2] = {};
  uint32_t streams = 8;  // vertex-buffer slots the draw's shader uses (the rest are earlier draws' leftovers)
  DrawCall call;
  Packet() = default;
  Packet(const Packet&) = delete;
  Packet& operator=(const Packet&) = delete;
  ~Packet() {
    defrec::Release(st);
    if (call.args) call.args->Release();
    for (auto& row : passCopy)
      for (auto*& b : row) defrec::SafeRelease(b);
  }
};
// What the item's code leaves in the FX effect and asks of the texture streamer (part 2, DESIGN.md §8.1.3-4): applied
// in run order after the run's list, so the effect ends as stock leaves it and every texture keeps its requests.
struct FxCb {
  uint8_t* cb;  // SConstantBuffer
  std::vector<uint8_t> bytes;  // its whole backing after the item
  std::vector<std::pair<uint32_t, uint32_t>> ranges;  // (offset, length) the item wrote: the only bytes restored
};
struct FxRes {
  uint8_t* var;  // shader-resource variable: [var+8] = its storage
  void* value;
};
struct TexReq {
  uint8_t* tex;
  uint64_t size;
};
struct ItemRec {
  uint64_t guard = 0;
  std::vector<std::unique_ptr<Packet>> pk;  // one per draw of the item, in order
  std::vector<FxCb> fxCb;
  std::vector<FxRes> fxRes;
  std::vector<uint8_t*> fxNum;  // numeric variables written (their modification stamp is refreshed)
  std::vector<TexReq> tex;
  bool ok = false;
  mutable uint64_t lastSeen = 0;  // frame (render thread only; the worker never reads it)
};
std::unordered_map<Key, std::shared_ptr<const ItemRec>, KeyHash> g_items;  // key with apply = -1

// why a packet or an item was not usable (counted)
enum PkWhy : int {
  kPkOk, kPkStages, kPkTbuffer, kPkUnsupported, kPkPrim, kPkNoDraw, kPkRendererFlags, kPkFault, kPkFxVar, kPkItemCb,
  kPkNoSnap, kPkPassCb, kPkWhys
};
const char* const kPkWhyName[kPkWhys] = {"ok", "GS/HS/DS bound", "tbuffer", "state not reproducible", "primitive type",
                                         "apply without draw", "renderer draw flags", "fault", "fx variable kind",
                                         "cb bound by the item (not an effect buffer)",
                                         "no binding snapshot around the Apply", "pass cb copy not made"};
enum PreWhy : int { kPreOk, kPreTargets, kPreViewport, kPreScissor, kPreDcsCb, kPreFault, kPrePassCb, kPrePassView,
                    kPreWhys };
const char* const kPreWhyName[kPreWhys] = {"ok", "targets", "viewports", "scissors", "dcs cb buffers", "fault",
                                           "pass cb bindings", "pass srv / sampler bindings"};
struct ReplayCounters {
  uint64_t skipped = 0, flushes = 0, flushedItems = 0, lateStock = 0, lateStockItems = 0, recordFail = 0;
  uint64_t restoreFault = 0, segExec = 0, inlineRuns = 0, notReady = 0, segQueued = 0;
  uint64_t stageRefuse[4] = {};  // packets refused per stage with a real shader: GS, HS, DS, CS
  uint64_t fxWhy[4] = {};
  uint64_t invalidated = 0;
  uint64_t inheritMiss = 0;
  uint64_t segChecks = 0;            // Q23: flushes checked with a segment's precomputed SegCheck
  uint64_t segReused = 0;          // segments of the previous frame used again (not recorded again)          // skips refused: bytes a record took from before the item changed (re-probed)          // records dropped by a failed flush check (re-probed after a back-off)
  uint64_t preWhy[kPreWhys] = {};  // flushes not drawn from a list, by the check that failed (drawn by DCS, in order)        // "fx variable kind": 0 other, 1 numeric setter on another variable, 2 UAV, 3 resource
                                 // setter on a numeric variable
  uint64_t pkWhy[kPkWhys] = {};
  uint64_t lenHist[4] = {};  // run lengths 1, 2-7, 8-31, 32+
};
ReplayCounters g_r;

// The FX CBs the pass binds to VS and PS, as (stage, slot, bytes) for the FX-managed ones. False: tbuffers or other
// stages (not carried by a packet).
thread_local int t_stageHit = -1;  // the stage that refused the last packet (0 GS, 1 HS, 2 DS, 3 CS)
thread_local std::vector<std::pair<uint8_t*, void*>> t_userCbs;  // of the Apply being probed
int FixesRaw(uint8_t* pass, std::vector<Fix>& out) {
  out.clear();
  t_userCbs.clear();
  // GS, HS, DS, CS (fxapply order VS, GS, HS, DS, PS, CS). A pass points every stage at a shader block; an unused
  // stage's block is a null block (its shader object +0x18 is null): only a real shader refuses the packet (live
  // 2026-12-06: the block pointer alone refused every terrain shadow draw).
  for (int k = 0; k < 4; ++k) {
    const int st = (k == 3) ? 5 : k + 1;
    auto* blk = *reinterpret_cast<uint8_t**>(pass + fxapply::kStageOff[st]);
    if (blk && *reinterpret_cast<void**>(blk + 0x18)) {
      t_stageHit = k;
      return kPkStages;
    }
  }
  const int stages[2] = {0, 4};
  for (int k = 0; k < 2; ++k) {
    auto* blk = *reinterpret_cast<uint8_t**>(pass + fxapply::kStageOff[stages[k]]);
    if (!blk) continue;
    if (*reinterpret_cast<uint32_t*>(blk + 0x70)) return kPkTbuffer;
    const uint32_t nDeps = *reinterpret_cast<uint32_t*>(blk + 0x20);
    auto* deps = *reinterpret_cast<uint8_t**>(blk + 0x28);
    for (uint32_t d = 0; d < nDeps && d < 32; ++d) {
      const uint8_t* dep = deps + d * 0x20;
      const uint32_t start = *reinterpret_cast<const uint32_t*>(dep);
      const uint32_t cnt = *reinterpret_cast<const uint32_t*>(dep + 4);
      void* const* fx = *reinterpret_cast<void* const* const*>(dep + 8);
      for (uint32_t i = 0; i < cnt && start + i < 14; ++i) {
        auto* cb = static_cast<uint8_t*>(fx[i]);
        if (!cb) continue;
        if (cb[0x5c] & 0x80) {  // user-managed: DCS's own buffer, bound as captured; checked at every flush
          t_userCbs.push_back({cb, *reinterpret_cast<void**>(cb + 0x10)});
          continue;
        }
        const uint8_t* bytes = *reinterpret_cast<uint8_t**>(cb + 0x20);
        const uint32_t size = *reinterpret_cast<uint32_t*>(cb + 0x28);
        if (!bytes || !size || size > (64u << 10) || (size & 15)) return kPkUnsupported;
        out.push_back(Fix{static_cast<uint8_t>(k), static_cast<uint8_t>(start + i), std::vector<uint8_t>(bytes, bytes + size)});
        out.back().cb = cb;
      }
    }
  }
  return kPkOk;
}
int Fixes(uint8_t* pass, std::vector<Fix>& out) {
  __try {
    return FixesRaw(pass, out);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kPkFault;
  }
}

// render-thread probe state of the item being drawn stock
thread_local std::vector<Fix> t_fix;
thread_local int t_fixWhy = kPkOk;
thread_local std::vector<std::unique_ptr<Packet>>* t_pk = nullptr;
bool ProbingNow() { return t_pk != nullptr; }
thread_local int t_pkWhy = kPkOk;
thread_local bool t_applyPending = false;  // an Apply of the item not followed by a renderer draw yet

// Our copies of pass-bound constant buffers, one per (stage, slot, size); render thread. One reference each.
std::map<std::tuple<int, UINT, UINT>, ID3D11Buffer*> g_cbCopies;
ID3D11Buffer* CbCopyFor(ID3D11DeviceContext* ctx, int st, UINT slot, UINT bytes) {
  auto& c = g_cbCopies[{st, slot, bytes}];
  if (c) return c;
  if (!bytes || (bytes & 15) || bytes > D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16) return nullptr;
  ID3D11Device* dev = nullptr;
  ctx->GetDevice(&dev);
  if (!dev) return nullptr;
  D3D11_BUFFER_DESC d{};
  d.ByteWidth = bytes, d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  dev->CreateBuffer(&d, nullptr, &c);
  dev->Release();
  return c;
}
void ReleaseCbCopies() {
  for (auto& kv : g_cbCopies) defrec::SafeRelease(kv.second);
  g_cbCopies.clear();
}
void ProbeApply(uint8_t* pass) {
  if (!t_pk) return;
  if (t_applyPending && t_pkWhy == kPkOk) t_pkWhy = kPkNoDraw;  // the previous Apply had no draw
  t_applyPending = true;
  t_stageHit = -1;
  t_fixWhy = Fixes(pass, t_fix);
  for (Fix& fx : t_fix) {  // what this draw takes from before the item: checked again before every skip
    auto m = t_pvMask.find(fx.cb);
    fx.mine = m != t_pvMask.end() ? m->second : std::vector<uint8_t>();
    fx.inherited = InheritedHash(fx.bytes.data(), fx.mine, fx.bytes.size());
  }
  if (t_fixWhy == kPkStages && t_stageHit >= 0) g_r.stageRefuse[t_stageHit]++;
  if (t_fixWhy != kPkOk && t_pkWhy == kPkOk) t_pkWhy = t_fixWhy;
}

void ProbeDraw(ID3D11DeviceContext* ctx, void* renderer, int slot, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
  if (!t_pk) return;
  if (!t_applyPending && t_pkWhy == kPkOk) t_pkWhy = kPkUnsupported;  // a draw without an Apply of ours before it
  t_applyPending = false;
  if (t_pkWhy != kPkOk) return;
  uint32_t flags = 0;
  allocslab::ReadBytes(static_cast<uint8_t*>(renderer) + 0x2120, &flags, 4);
  if (flags & 0x15) {  // DCS skipped part of the draw (bits 0, 2, 4)
    t_pkWhy = kPkRendererFlags;
    return;
  }
  auto pk = std::make_unique<Packet>();
  defrec::Capture(ctx, &pk->st);
  if (pk->st.unsupported) {
    t_pkWhy = kPkUnsupported;
    return;
  }
  pk->fixes = std::move(t_fix);
  t_fix.clear();
  pk->userCbs = t_userCbs;
  if (!t_preCbOk) {  // no snapshot around the Apply: which slots are the pass's is unknown
    t_pkWhy = kPkNoSnap;
    return;
  }
  for (int st = 0; st < 2; ++st) {  // shader resources / samplers bound by the item, by the pass, or left over
    const defrec::StageState& ss = st ? pk->st.psStage : pk->st.vsStage;
    pk->itemSrv[st] = t_itemSrvMask[st], pk->itemSamp[st] = t_itemSampMask[st], pk->itemCb[st] = t_itemCbMask[st];
    for (UINT i = 0; i < kViewSnap; ++i)
      if (ss.srv[i] && !t_itemSrvMask[st].test(i) && (!t_entry.ok || t_entry.srv[st][i] == ss.srv[i]))
        pk->passSrv[st].set(i);
    for (UINT i = 0; i < defrec::kSampSlots; ++i)
      if (ss.samp[i] && !(t_itemSampMask[st] & (1u << i)) && (!t_entry.ok || t_entry.samp[st][i] == ss.samp[i]))
        pk->passSamp[st] |= 1u << i;
  }
  {
    uint64_t streams = 8;  // [V setVertexBuffers 0x1ad10]: renderer+0xe0 -> +0x1b0 (as AfterDraw)
    uint8_t* shObj = nullptr;
    if (allocslab::ReadBytes(static_cast<uint8_t*>(renderer) + 0xe0, &shObj, sizeof(shObj)) && shObj)
      allocslab::ReadBytes(shObj + 0x1b0, &streams, sizeof(streams));
    pk->streams = static_cast<uint32_t>(streams > 8 ? 8 : streams);
  }
  for (int st = 0; st < 2; ++st) {
    const defrec::StageState& ss = st ? pk->st.psStage : pk->st.vsStage;
    for (UINT i = 0; i < defrec::kCbSlots; ++i) {
      ID3D11Buffer* b = ss.cb[i];
      if (!b) continue;
      bool fix = false;
      for (const Fix& fx : pk->fixes) fix |= fx.stage == st && fx.slot == i;
      if (fix) continue;
      if (t_itemCbMask[st] & (1u << i)) {  // the item's Apply bound it: one of DCS's effect buffers, checked at flush
        bool user = false;
        for (const auto& u : pk->userCbs) user |= u.second == b;
        if (!user) {
          t_pkWhy = kPkItemCb;
          return;
        }
        continue;
      }
      D3D11_BUFFER_DESC d;
      b->GetDesc(&d);
      ID3D11Buffer* copy = CbCopyFor(ctx, st, i, d.ByteWidth);
      if (!copy) {
        t_pkWhy = kPkPassCb;
        return;
      }
      copy->AddRef();
      pk->passCopy[st][i] = copy;
      pk->passBytes[st][i] = d.ByteWidth;
    }
  }
  const bool indexed = pk->st.ib != nullptr;
  if (slot == kDrawIndSlot) {
    ID3D11Buffer* buf = nullptr;
    if (!d || !allocslab::ReadBytes(reinterpret_cast<uint8_t*>(d) + 0x20, &buf, sizeof(buf)) || !buf) {
      t_pkWhy = kPkFault;
      return;
    }
    buf->AddRef();
    pk->call.args = buf;
    pk->call.argOff = static_cast<UINT>(e) * 4;
    pk->call.kind = indexed ? kDkIndexedIndirect : kDkIndirect;
  } else {
    // draw(pass, shader, prim, start, count, instances, name) [V 0x14870: start [rsp+0x80], count [rsp+0x88],
    // instances [rsp+0x90]]: c = prim, d = start, e = count, f = instances
    D3D11_PRIMITIVE_TOPOLOGY topo;
    UINT cnt = 0, start = 0;
    if (!PrimCounts(static_cast<int>(c), static_cast<int>(e), static_cast<int>(d), &topo, &cnt, &start)) {
      t_pkWhy = kPkPrim;
      return;
    }
    const UINT inst = static_cast<UINT>(f);
    pk->call.count = cnt, pk->call.start = start, pk->call.inst = inst;
    pk->call.kind = inst ? (indexed ? kDkIndexedInst : kDkInst) : (indexed ? kDkIndexed : kDkDraw);
  }
  t_pk->push_back(std::move(pk));
}

// Instancer2's per-view inputs read through DCS's own getters (the calls its vt[6] / vt[8] make): per LOD the
// hasInstances bit, the instance count (vt[32], written to an FX int) and the indirect-args buffer object and offset
// (vt[33], the drawIndirect arguments), and the instance manager's five buffer objects. Part of the item's guard.
// The getters read one table entry per (view, LOD) [InstanceManager2 0xa1f30 / 0xa09c0 / 0xa0980]: no side effects.
// Count and offset were missing until 2026-12-06 (live F-4E: draw-args gaps and a verify difference under replay).
using DispatchFn = void*(__cdecl*)();
DispatchFn g_dispatch = nullptr;
uint64_t InstVolatileRaw(uint8_t* item, uint8_t* ctx) {
  H h;
  auto* dg = static_cast<uint8_t*>(g_dispatch());
  auto** dvt = *reinterpret_cast<void***>(dg);
  auto* im = reinterpret_cast<uint8_t* (*)(void*)>(dvt[11])(dg);
  auto** ivt = *reinterpret_cast<void***>(im);
  auto* rc = *reinterpret_cast<uint8_t**>(ctx + 0x370);
  const int idx = reinterpret_cast<int (*)(void*)>((*reinterpret_cast<void***>(rc))[0])(rc);
  const uint32_t v = *reinterpret_cast<uint32_t*>(item + 0x108 + static_cast<size_t>(idx) * 4);
  h.U(static_cast<uint64_t>(idx)), h.U(v);
  for (int sub = 0; sub < 2; ++sub) {
    h.U(reinterpret_cast<bool (*)(void*, uint32_t, int)>(ivt[30])(im, v, sub) ? 1 : 0);
    h.U(static_cast<uint32_t>(reinterpret_cast<int (*)(void*, uint32_t, int)>(ivt[32])(im, v, sub)));
    // vt[33](im, view, &out, lod): the out pointer is the third argument [vt[8] 0xb44b0: r8 = &out, r9d = lod]
    uint32_t off = 0;
    void** args = reinterpret_cast<void** (*)(void*, uint32_t, uint32_t*, int)>(ivt[33])(im, v, &off, sub);
    void* ao = args ? *args : nullptr;  // the args object; the packet keeps its ID3D11Buffer at +0x20 (audit T4)
    h.U(off), h.P(ao);
    if (ao) h.P(*reinterpret_cast<void**>(static_cast<uint8_t*>(ao) + 0x20));
  }
  for (int slot : {37, 42, 39, 44, 38}) {
    void** obj = reinterpret_cast<void** (*)(void*)>(ivt[slot])(im);
    auto* b = obj ? static_cast<uint8_t*>(*obj) : nullptr;
    h.P(b);
    // the D3D views the shader setters bind from it (slot 12: UAV +0x28 first, else SRV +0x30): a new D3D buffer
    // under the same object changes the guard (audit T4)
    if (b) h.P(*reinterpret_cast<void**>(b + 0x28)), h.P(*reinterpret_cast<void**>(b + 0x30));
  }
  return h.v;
}
bool InstVolatile(uint8_t* item, uint8_t* ctx, uint64_t* out) {
  if (!g_dispatch) return false;
  __try {
    *out = InstVolatileRaw(item, ctx);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Inline recording (render thread): one deferred context and ring, made on first use from DCS's device.
struct Inline {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* def = nullptr;
  ID3D11DeviceContext1* def1 = nullptr;
  defrec::CbRing ring;
  bool ready = false, failed = false;
};
Inline g_inl;
defrec::CbMode g_testRingMode = defrec::CbMode::kAuto;  // tests (WARP): kUpdatePlain
bool EnsureInline(ID3D11DeviceContext* imm) {
  if (g_inl.ready) return true;
  if (g_inl.failed || !imm) return false;
  imm->GetDevice(&g_inl.dev);
  const defrec::Caps caps = defrec::QueryCaps(g_inl.dev);
  defrec::CbConfig cfg;
  cfg.mode = g_testRingMode != defrec::CbMode::kAuto ? g_testRingMode : defrec::RecorderMode(caps);
  if (cfg.mode == defrec::CbMode::kAuto || FAILED(g_inl.dev->CreateDeferredContext(0, &g_inl.def))) {
    g_inl.failed = true;
    return false;
  }
  g_inl.def->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g_inl.def1));
  g_inl.ring.Init(g_inl.dev, g_inl.def, caps, cfg);
  g_inl.ready = true;
  return true;
}
void ReleaseInline() {
  ReleaseCbCopies();
  defrec::SafeRelease(g_imm1);
  g_imm1Of = nullptr;
  g_inl.ring.Release();
  defrec::SafeRelease(g_inl.def1);
  defrec::SafeRelease(g_inl.def);
  defrec::SafeRelease(g_inl.dev);
  g_inl.ready = g_inl.failed = false;
}

void Issue(ID3D11DeviceContext* c, const DrawCall& d) {
  switch (d.kind) {
    case kDkIndexed: c->DrawIndexed(d.count, d.start, 0); break;
    case kDkDraw: c->Draw(d.count, d.start); break;
    case kDkIndexedInst: c->DrawIndexedInstanced(d.count, d.inst, d.start, 0, 0); break;
    case kDkInst: c->DrawInstanced(d.count, d.inst, d.start, 0); break;
    case kDkIndexedIndirect: c->DrawIndexedInstancedIndirect(d.args, d.argOff); break;
    case kDkIndirect: c->DrawInstancedIndirect(d.args, d.argOff); break;
    default: break;
  }
}

struct Skipped {
  MatFn orig;
  void *mat, *item, *ctx, *renderable;
  std::shared_ptr<const ItemRec> rec;
};
thread_local std::vector<Skipped> t_skip;
bool SkipOpen() { return !t_skip.empty(); }
bool Restore(const std::vector<Skipped>& run);  // below: the effect state and streaming requests after a run

// One run recorded into one command list: every FX copy uploaded first (the ring's batched pattern), then per packet
// its whole state, its CB copies over DCS's FX buffers, its draw. Used by the worker (segments, ahead of the frame) and
// inline on the render thread (the fallback for a partial segment).
template <typename It>
bool RecordRun(ID3D11DeviceContext* def, ID3D11DeviceContext1* def1, defrec::CbRing& ring, It begin, It end,
               ID3D11CommandList** out) {
  *out = nullptr;
  ring.Reset();
  std::vector<defrec::CbSlice> slices;
  bool ok = true;
  for (It i = begin; i != end; ++i)
    for (const auto& p : (*i)->pk)
      for (const Fix& fx : p->fixes) {
        defrec::CbSlice sl = ring.Upload(fx.bytes.data(), static_cast<UINT>(fx.bytes.size()));
        if (!sl) ok = false;
        slices.push_back(sl);
      }
  ring.Close();
  if (ok) {
    size_t k = 0;
    for (It i = begin; i != end; ++i)
      for (const auto& p : (*i)->pk) {
        defrec::Apply(def, def1, p->st);
        for (const Fix& fx : p->fixes) {
          const defrec::CbSlice& sl = slices[k++];
          if (fx.stage == 0)
            ring.BindVS(fx.slot, sl);
          else
            ring.BindPS(fx.slot, sl);
        }
        for (int st = 0; st < 2; ++st) {  // pass-bound slots: our copy (filled at the flush), the packet's range
          const defrec::StageState& ss = st ? p->st.psStage : p->st.vsStage;
          for (UINT s = 0; s < defrec::kCbSlots; ++s) {
            ID3D11Buffer* c = p->passCopy[st][s];
            if (!c) continue;
            const UINT whole = p->passBytes[st][s] / 16;
            if (def1) {
              UINT f = ss.cbFirst[s], n = ss.cbNum[s];
              if (st)
                def1->PSSetConstantBuffers1(s, 1, &c, &f, &n);
              else
                def1->VSSetConstantBuffers1(s, 1, &c, &f, &n);
            } else if (ss.cbFirst[s] == 0 && (ss.cbNum[s] == whole || ss.cbNum[s] == 0)) {
              if (st)
                def->PSSetConstantBuffers(s, 1, &c);
              else
                def->VSSetConstantBuffers(s, 1, &c);
            } else {
              ok = false;
            }
          }
        }
        Issue(def, p->call);
      }
  }
  ID3D11CommandList* list = nullptr;
  const bool fin = SUCCEEDED(def->FinishCommandList(FALSE, &list)) && list;
  if (!ok || !fin) {
    if (list) list->Release();
    return false;
  }
  *out = list;
  return true;
}

// Q23 trim 1: the flush check of a whole segment, computed once (by the worker, beside its list) from the segment's
// records, which never change. Preflight (below) walks every packet of every item at every flush (128 SRV + 16
// sampler slots x 2 stages per packet, live ~100-120 us per flush); its answer depends only on the distinct
// (slot, expected binding) pairs of the run, compared with the immediate context now. SegCheck keeps exactly those,
// distinct and in the order of their first occurrence in Preflight's own loops, so the first failing check (its
// refusal reason and the per-slot diagnosis counters) is the same one Preflight finds.
struct SegCheck {
  bool built = false;
  int staticWhy = 0;  // kPreOk / kPreTargets / kPreViewport: every packet on the first packet's targets and viewports
  std::vector<std::pair<uint8_t*, void*>> userCbs;  // distinct (cb, its D3D buffer at the probe)
  struct View {
    uint8_t st, samp, slot;
    const void* want;
  };
  std::vector<View> views;     // distinct pass-bound SRV / sampler expectations
  bool need[2] = {};           // a stage with any pass-bound view (Preflight reads that stage's views)
  UINT lo[2] = {}, hi[2] = {};  // SRV slot range read per stage, [lo, hi)
  UINT slo[2] = {}, shi[2] = {};  // sampler slot range read per stage
  struct PassCb {
    uint8_t st, slot;
    ID3D11Buffer* copy;  // the packet's passCopy (held by the packet; the segment holds the records)
    UINT first, num, bytes;
    ID3D11Buffer* rec;   // the buffer bound at the probe (identity only)
  };
  std::vector<PassCb> cbs;     // distinct pass-bound CB expectations
};
std::atomic<bool> g_trimPreflight{true};  // Q23 trim 1 (tests switch it off to compare with Preflight)
std::atomic<bool> g_trimInherit{true};    // Q23 trim 2 (InheritedOk without the copy of the CB)

// ---- Segments: runs of the previous frame's sequence recorded by the worker for this frame.
struct Segment {
  std::vector<void*> items;                            // in order
  std::vector<std::shared_ptr<const ItemRec>> recs;    // the records they were recorded from
  SegCheck check;                                      // Q23: built by the worker before state = 1
  ID3D11CommandList* list = nullptr;
  std::atomic<int> state{0};                           // 0 queued, 1 ready, 2 failed
  ~Segment() {
    if (list) list->Release();
  }
};
struct Plan {
  std::unordered_map<void*, std::shared_ptr<Segment>> starts;  // first item -> its segment
};
std::map<std::pair<int, int>, Plan> g_planCur, g_planNext;  // render thread
constexpr size_t kIsland = 4;                                 // shortest segment worth a list

// The worker: one thread, its own deferred context and ring.
struct RecWorker {
  HANDLE thread = nullptr, wake = nullptr;
  std::atomic<bool> stop{false};
  std::mutex mu;
  std::deque<std::shared_ptr<Segment>> queue;
  ID3D11DeviceContext* def = nullptr;
  ID3D11DeviceContext1* def1 = nullptr;
  defrec::CbRing ring;
  std::atomic<uint64_t> recorded{0}, failed{0};
};
RecWorker g_w;
std::atomic<bool> g_workerOff{false};  // tests: runs recorded inline only (deterministic part 1 bench)
bool g_workerTried = false;
void BuildSegCheck(const std::vector<std::shared_ptr<const ItemRec>>& recs, SegCheck& out);  // below Preflight
DWORD WINAPI RecWorkerMain(void*) {
  while (!g_w.stop.load()) {
    WaitForSingleObject(g_w.wake, 50);
    for (;;) {
      std::shared_ptr<Segment> seg;
      {
        std::lock_guard<std::mutex> lock(g_w.mu);
        if (g_w.queue.empty()) break;
        seg = std::move(g_w.queue.front());
        g_w.queue.pop_front();
      }
      if (g_w.stop.load()) break;
      ID3D11CommandList* list = nullptr;
      if (RecordRun(g_w.def, g_w.def1, g_w.ring, seg->recs.begin(), seg->recs.end(), &list)) {
        BuildSegCheck(seg->recs, seg->check);  // records only (no DCS memory): off the render thread
        seg->list = list;
        seg->state.store(1, std::memory_order_release);
        g_w.recorded++;
      } else {
        seg->state.store(2, std::memory_order_release);
        g_w.failed++;
      }
    }
  }
  return 0;
}
bool StartWorker(ID3D11Device* dev) {
  if (g_w.thread) return true;
  const defrec::Caps caps = defrec::QueryCaps(dev);
  defrec::CbConfig cfg;
  cfg.mode = g_testRingMode != defrec::CbMode::kAuto ? g_testRingMode : defrec::RecorderMode(caps);
  if (cfg.mode == defrec::CbMode::kAuto || FAILED(dev->CreateDeferredContext(0, &g_w.def))) return false;
  g_w.def->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g_w.def1));
  g_w.ring.Init(dev, g_w.def, caps, cfg);
  g_w.stop = false;
  g_w.wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  g_w.thread = CreateThread(nullptr, 0, &RecWorkerMain, nullptr, 0, nullptr);
  return g_w.thread != nullptr;
}
void StopWorker() {
  if (g_w.thread) {
    g_w.stop = true;
    SetEvent(g_w.wake);
    WaitForSingleObject(g_w.thread, 5000);
    CloseHandle(g_w.thread);
    g_w.thread = nullptr;
  }
  if (g_w.wake) CloseHandle(g_w.wake), g_w.wake = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_w.mu);
    g_w.queue.clear();
  }
  g_w.ring.Release();
  defrec::SafeRelease(g_w.def1);
  defrec::SafeRelease(g_w.def);
  g_workerTried = false;
}
// Tests: wait until the worker's queue is empty and nothing is being recorded.
bool WaitWorkerIdle(DWORD ms) {
  const uint64_t t0 = GetTickCount64();
  for (;;) {
    {
      std::lock_guard<std::mutex> lock(g_w.mu);
      if (g_w.queue.empty()) break;
    }
    if (GetTickCount64() - t0 > ms) return false;
    Sleep(1);
  }
  Sleep(5);
  return true;
}

std::atomic<bool> g_inlineAll{false};  // tests (part 1 bench): every guarded item skipped, runs recorded inline
thread_local std::shared_ptr<Segment> t_seg;  // the open segment
thread_local size_t t_segPos = 0;

// The skipped items drawn by DCS itself, in order (the targets do not match the packets).
void LateStock() {
  g_r.lateStock++;
  g_r.lateStockItems += t_skip.size();
  std::vector<Skipped> items;
  items.swap(t_skip);
  ClearOverlay();
  t_seg.reset();
  t_segPos = 0;
  for (const Skipped& s : items) s.orig(s.mat, s.item, s.ctx, s.renderable);
}

// What the run's packets assume of the pass, checked against the immediate context at the flush: the targets, the
// viewports and scissors, and every packet's user-managed constant buffers (still the buffers DCS binds). Live
// 2026-12-06 (F-4E flat shadows, view 3): a list recorded for one view drawn in another view of the same target.
bool UserCbsRaw(const std::vector<Skipped>& run) {
  for (const Skipped& sk : run)
    for (const auto& p : sk.rec->pk)
      for (const auto& u : p->userCbs)
        if (*reinterpret_cast<void**>(u.first + 0x10) != u.second) return false;
  return true;
}
int UserCbs(const std::vector<Skipped>& run) {
  __try {
    return UserCbsRaw(run) ? kPreOk : kPreDcsCb;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kPreFault;
  }
}
// Pass-bound constant-buffer slots (Packet::passCopy): DCS's binding there now must have the packet's offset, count
// and size; its buffer may be another one (DCS keeps two cPerView buffers). The flush copies it into ours on the GPU
// timeline right before the list, so the list reads what a stock draw would read. Live 2026-12-06 (F-4E flat shadows,
// forest): VS/PS b6/b7 (cPerFrame / cPerView) differed between a record and a fresh probe of the same item.
enum CbSlotKind : int { kCbPass, kCbFix, kCbItem };
int CbKind(const Packet& p, int stage, UINT slot, ID3D11Buffer*) {
  if (p.passCopy[stage][slot]) return kCbPass;
  for (const Fix& fx : p.fixes)
    if (fx.stage == stage && fx.slot == slot) return kCbFix;
  return kCbItem;
}
uint64_t g_passCbMiss[2][defrec::kCbSlots] = {};  // per stage and slot: runs drawn by DCS because of it
uint64_t g_passCbFills = 0;                         // copies made at flushes
thread_local std::vector<std::pair<ID3D11Buffer*, ID3D11Buffer*>> t_cbFill;  // (ours, DCS's bound now: one reference)
void ClearFill() {
  for (auto& f : t_cbFill) f.second->Release();
  t_cbFill.clear();
}
int PassCbs(ID3D11DeviceContext* imm, const std::vector<Skipped>& run) {
  ClearFill();
  CbNow now[2];
  if (!GetCbs(Imm1(imm), now)) return kPrePassCb;
  int r = kPreOk;
  for (const Skipped& sk : run) {
    for (const auto& p : sk.rec->pk) {
      for (int st = 0; st < 2 && r == kPreOk; ++st) {
        const defrec::StageState& ss = st ? p->st.psStage : p->st.vsStage;
        for (UINT i = 0; i < defrec::kCbSlots; ++i) {
          ID3D11Buffer* c = p->passCopy[st][i];
          if (!c) continue;
          ID3D11Buffer* b = now[st].b[i];
          bool good = b && now[st].first[i] == ss.cbFirst[i] && now[st].num[i] == ss.cbNum[i];
          if (good && b != ss.cb[i]) {
            D3D11_BUFFER_DESC d;
            b->GetDesc(&d);
            good = d.ByteWidth == p->passBytes[st][i];
          }
          if (!good) {
            g_passCbMiss[st][i]++;
            r = kPrePassCb;
            break;
          }
          bool have = false;
          for (const auto& f : t_cbFill) have |= f.first == c;
          if (!have) {
            b->AddRef();
            t_cbFill.push_back({c, b});
          }
        }
      }
      if (r != kPreOk) break;
    }
    if (r != kPreOk) break;
  }
  now[0].Release(), now[1].Release();
  if (r != kPreOk) ClearFill();
  return r;
}
// review G-03: which pass-bound view failed the flush check (round h gave only a count, 525 of 525). Per window,
// by (stage, SRV / sampler, slot): failures; how often the slot is unbound now; how often it still holds this
// call's entry binding now (then the pass's own binding changed since the probe: a per-frame global, a fair
// refusal); otherwise something in the call rebound it after the entry (an item drawn by DCS before the run, or the
// pass): the shared-texture case of G-03.
struct PvMiss {
  uint64_t n = 0, nowNull = 0, nowIsEntry = 0;
};
std::map<std::tuple<int, int, UINT>, PvMiss> g_pvMiss;
void NotePassViewMiss(int st, bool samp, UINT slot, bool nowNull, bool nowIsEntry) {
  PvMiss& m = g_pvMiss[{st, samp ? 1 : 0, slot}];
  m.n++, m.nowNull += nowNull, m.nowIsEntry += nowIsEntry;
}
int PassViews(ID3D11DeviceContext* imm, const std::vector<Skipped>& run) {
  bool need[2] = {};
  for (const Skipped& sk : run)
    for (const auto& p : sk.rec->pk)
      need[0] |= p->passSrv[0].any() || p->passSamp[0], need[1] |= p->passSrv[1].any() || p->passSamp[1];
  if (!need[0] && !need[1]) return kPreOk;
  ViewNow now[2];
  for (int st = 0; st < 2; ++st)
    if (need[st]) now[st].Get(imm, st);
  int r = kPreOk;
  for (const Skipped& sk : run) {
    for (const auto& p : sk.rec->pk)
      for (int st = 0; st < 2 && r == kPreOk; ++st) {
        const defrec::StageState& ss = st ? p->st.psStage : p->st.vsStage;
        for (UINT i = 0; i < kViewSnap && r == kPreOk; ++i)
          if (p->passSrv[st].test(i) && now[st].srv[i] != ss.srv[i]) {
            r = kPrePassView;
            NotePassViewMiss(st, false, i, now[st].srv[i] == nullptr, t_entry.ok && t_entry.srv[st][i] == now[st].srv[i]);
          }
        for (UINT i = 0; i < defrec::kSampSlots && r == kPreOk; ++i)
          if ((p->passSamp[st] & (1u << i)) && now[st].samp[i] != ss.samp[i]) {
            r = kPrePassView;
            NotePassViewMiss(st, true, i, now[st].samp[i] == nullptr, t_entry.ok && t_entry.samp[st][i] == now[st].samp[i]);
          }
      }
    if (r != kPreOk) break;
  }
  now[0].Release(), now[1].Release();
  return r;
}
bool TargetsMatch(ID3D11DeviceContext* imm, const Packet* first);
int Preflight(ID3D11DeviceContext* imm, const std::vector<Skipped>& run) {
  const Packet* first = run.front().rec->pk.front().get();
  if (!TargetsMatch(imm, first)) return kPreTargets;
  D3D11_VIEWPORT vp[defrec::kVpSlots];
  UINT nvp = defrec::kVpSlots;
  imm->RSGetViewports(&nvp, vp);
  if (nvp != first->st.vpCount || memcmp(vp, first->st.vp, sizeof(D3D11_VIEWPORT) * nvp) != 0) return kPreViewport;
  D3D11_RECT sc[defrec::kVpSlots];
  UINT nsc = defrec::kVpSlots;
  imm->RSGetScissorRects(&nsc, sc);
  if (nsc != first->st.scCount || memcmp(sc, first->st.sc, sizeof(D3D11_RECT) * nsc) != 0) return kPreScissor;
  for (const Skipped& sk : run)  // every packet must have been made on the same targets and viewports
    for (const auto& p : sk.rec->pk) {
      if (memcmp(p->st.rtv, first->st.rtv, sizeof(first->st.rtv)) != 0 || p->st.dsv != first->st.dsv)
        return kPreTargets;
      if (p->st.vpCount != first->st.vpCount ||
          memcmp(p->st.vp, first->st.vp, sizeof(D3D11_VIEWPORT) * first->st.vpCount) != 0)
        return kPreViewport;
    }
  const int u = UserCbs(run);
  if (u != kPreOk) return u;
  const int v = PassViews(imm, run);
  return v != kPreOk ? v : PassCbs(imm, run);
}
bool TargetsMatch(ID3D11DeviceContext* imm, const Packet* first) {
  ID3D11RenderTargetView* rtv[defrec::kRtvSlots] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  imm->OMGetRenderTargets(defrec::kRtvSlots, rtv, &dsv);
  bool ok = true;
  for (UINT i = 0; i < defrec::kRtvSlots; ++i) {
    if (rtv[i] != first->st.rtv[i]) ok = false;
    if (rtv[i]) rtv[i]->Release();
  }
  if (dsv != first->st.dsv) ok = false;
  if (dsv) dsv->Release();
  return ok;
}

// ---- Q23 trim 1 (SegCheck, above): built once per segment, checked at its flush. Same checks, same order of first
// failure, same counters and the same CB fill list as Preflight on the segment's run (terrain_rec_test.h compares
// both on random runs and bindings).
template <typename T>
inline bool PushOnce(std::vector<T>& v, const T& x, bool (*same)(const T&, const T&)) {
  for (const T& y : v)
    if (same(x, y)) return false;
  v.push_back(x);
  return true;
}
void BuildSegCheck(const std::vector<std::shared_ptr<const ItemRec>>& recs, SegCheck& out) {
  out = SegCheck{};
  if (recs.empty() || !recs.front() || recs.front()->pk.empty()) return;  // not built: the flush runs Preflight
  const Packet* first = recs.front()->pk.front().get();
  for (const auto& r : recs) {
    for (const auto& p : r->pk) {
      if (memcmp(p->st.rtv, first->st.rtv, sizeof(first->st.rtv)) != 0 || p->st.dsv != first->st.dsv) {
        out.staticWhy = kPreTargets;
        break;
      }
      if (p->st.vpCount != first->st.vpCount ||
          memcmp(p->st.vp, first->st.vp, sizeof(D3D11_VIEWPORT) * first->st.vpCount) != 0) {
        out.staticWhy = kPreViewport;
        break;
      }
    }
    if (out.staticWhy != kPreOk) break;
  }
  using UC = std::pair<uint8_t*, void*>;
  for (const auto& r : recs)
    for (const auto& p : r->pk)
      for (const auto& u : p->userCbs) PushOnce<UC>(out.userCbs, u, [](const UC& a, const UC& b) { return a == b; });
  using V = SegCheck::View;
  auto sameV = [](const V& a, const V& b) { return a.st == b.st && a.samp == b.samp && a.slot == b.slot && a.want == b.want; };
  for (int st = 0; st < 2; ++st) out.lo[st] = out.slo[st] = ~0u;
  for (const auto& r : recs)
    for (const auto& p : r->pk)
      for (int st = 0; st < 2; ++st) {
        const defrec::StageState& ss = st ? p->st.psStage : p->st.vsStage;
        out.need[st] |= p->passSrv[st].any() || p->passSamp[st];
        for (UINT i = 0; i < kViewSnap; ++i)
          if (p->passSrv[st].test(i)) {
            PushOnce<V>(out.views, V{static_cast<uint8_t>(st), 0, static_cast<uint8_t>(i), ss.srv[i]}, sameV);
            out.lo[st] = (std::min)(out.lo[st], i), out.hi[st] = (std::max)(out.hi[st], i + 1);
          }
        for (UINT i = 0; i < defrec::kSampSlots; ++i)
          if (p->passSamp[st] & (1u << i)) {
            PushOnce<V>(out.views, V{static_cast<uint8_t>(st), 1, static_cast<uint8_t>(i), ss.samp[i]}, sameV);
            out.slo[st] = (std::min)(out.slo[st], i), out.shi[st] = (std::max)(out.shi[st], i + 1);
          }
      }
  for (int st = 0; st < 2; ++st) {
    if (out.lo[st] == ~0u) out.lo[st] = out.hi[st] = 0;
    if (out.slo[st] == ~0u) out.slo[st] = out.shi[st] = 0;
  }
  using C = SegCheck::PassCb;
  auto sameC = [](const C& a, const C& b) {
    return a.st == b.st && a.slot == b.slot && a.copy == b.copy && a.first == b.first && a.num == b.num &&
           a.bytes == b.bytes && a.rec == b.rec;
  };
  for (const auto& r : recs)
    for (const auto& p : r->pk)
      for (int st = 0; st < 2; ++st) {
        const defrec::StageState& ss = st ? p->st.psStage : p->st.vsStage;
        for (UINT i = 0; i < defrec::kCbSlots; ++i)
          if (ID3D11Buffer* c = p->passCopy[st][i])
            PushOnce<C>(out.cbs, C{static_cast<uint8_t>(st), static_cast<uint8_t>(i), c, ss.cbFirst[i], ss.cbNum[i],
                                   p->passBytes[st][i], ss.cb[i]}, sameC);
      }
  out.built = true;
}
bool UserCbsSegRaw(const SegCheck& c) {
  for (const auto& u : c.userCbs)
    if (*reinterpret_cast<void**>(u.first + 0x10) != u.second) return false;
  return true;
}
int UserCbsSeg(const SegCheck& c) {
  __try {
    return UserCbsSegRaw(c) ? kPreOk : kPreDcsCb;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kPreFault;
  }
}
int PassViewsSeg(ID3D11DeviceContext* imm, const SegCheck& c) {
  if (!c.need[0] && !c.need[1]) return kPreOk;
  ViewNow now[2];
  for (int st = 0; st < 2; ++st) {  // only the slot range the segment checks (the same values Preflight reads)
    if (!c.need[st]) continue;
    const UINT n = c.hi[st] - c.lo[st], ns = c.shi[st] - c.slo[st];
    if (st) {
      if (n) imm->PSGetShaderResources(c.lo[st], n, now[st].srv + c.lo[st]);
      if (ns) imm->PSGetSamplers(c.slo[st], ns, now[st].samp + c.slo[st]);
    } else {
      if (n) imm->VSGetShaderResources(c.lo[st], n, now[st].srv + c.lo[st]);
      if (ns) imm->VSGetSamplers(c.slo[st], ns, now[st].samp + c.slo[st]);
    }
  }
  int r = kPreOk;
  for (const SegCheck::View& v : c.views) {
    const void* cur = v.samp ? static_cast<const void*>(now[v.st].samp[v.slot]) : now[v.st].srv[v.slot];
    if (cur != v.want) {
      r = kPrePassView;
      NotePassViewMiss(v.st, v.samp != 0, v.slot, cur == nullptr,
                       t_entry.ok && (v.samp ? t_entry.samp[v.st][v.slot] : t_entry.srv[v.st][v.slot]) == cur);
      break;
    }
  }
  now[0].Release(), now[1].Release();
  return r;
}
int PassCbsSeg(ID3D11DeviceContext* imm, const SegCheck& c) {
  ClearFill();
  CbNow now[2];
  if (!GetCbs(Imm1(imm), now)) return kPrePassCb;
  int r = kPreOk;
  for (const SegCheck::PassCb& e : c.cbs) {
    ID3D11Buffer* b = now[e.st].b[e.slot];
    bool good = b && now[e.st].first[e.slot] == e.first && now[e.st].num[e.slot] == e.num;
    if (good && b != e.rec) {
      D3D11_BUFFER_DESC d;
      b->GetDesc(&d);
      good = d.ByteWidth == e.bytes;
    }
    if (!good) {
      g_passCbMiss[e.st][e.slot]++;
      r = kPrePassCb;
      break;
    }
    bool have = false;
    for (const auto& f : t_cbFill) have |= f.first == e.copy;
    if (!have) {
      b->AddRef();
      t_cbFill.push_back({e.copy, b});
    }
  }
  now[0].Release(), now[1].Release();
  if (r != kPreOk) ClearFill();
  return r;
}
int PreflightSeg(ID3D11DeviceContext* imm, const std::vector<Skipped>& run, const SegCheck& c) {
  const Packet* first = run.front().rec->pk.front().get();
  if (!TargetsMatch(imm, first)) return kPreTargets;
  D3D11_VIEWPORT vp[defrec::kVpSlots];
  UINT nvp = defrec::kVpSlots;
  imm->RSGetViewports(&nvp, vp);
  if (nvp != first->st.vpCount || memcmp(vp, first->st.vp, sizeof(D3D11_VIEWPORT) * nvp) != 0) return kPreViewport;
  D3D11_RECT sc[defrec::kVpSlots];
  UINT nsc = defrec::kVpSlots;
  imm->RSGetScissorRects(&nsc, sc);
  if (nsc != first->st.scCount || memcmp(sc, first->st.sc, sizeof(D3D11_RECT) * nsc) != 0) return kPreScissor;
  if (c.staticWhy != kPreOk) return c.staticWhy;
  const int u = UserCbsSeg(c);
  if (u != kPreOk) return u;
  const int v = PassViewsSeg(imm, c);
  return v != kPreOk ? v : PassCbsSeg(imm, c);
}

// Draws the skipped items, in order, before anything else draws: the open segment's list when every one of its
// items was skipped, else a list recorded now (inline).
void Flush() {
  if (t_skip.empty()) {
    t_seg.reset();
    t_segPos = 0;
    return;
  }
  auto* imm = static_cast<ID3D11DeviceContext*>(g_ctx);
  const uint64_t tp = __rdtsc();
  // Q23 trim 1: a whole worker segment is checked with its precomputed SegCheck (t_skip holds exactly its records:
  // TrySkip accepted each item only as seg->recs[pos]); any other run with Preflight
  const bool segWhole = !t_forceInline && t_seg && t_segPos == t_seg->items.size() &&
                        t_seg->state.load(std::memory_order_acquire) == 1 && t_seg->check.built &&
                        g_trimPreflight.load(std::memory_order_relaxed);
  const int pre = segWhole ? PreflightSeg(imm, t_skip, t_seg->check) : Preflight(imm, t_skip);
  if (segWhole) g_r.segChecks++;
  g_tm.preflight += __rdtsc() - tp;
  if (pre != kPreOk) {
    g_r.preWhy[pre]++;
    ClearFill();
    // the records do not fit this call any more (audit T3): dropped, the items re-probed after a back-off
    if (pre != kPreFault)
      for (const Skipped& sk : t_skip) {
        const Key k{sk.mat, sk.item, t_shading, t_view, -1};
        g_items.erase(k);
        Refuse(k, 0, g_frame);
        g_r.invalidated++;
      }
    return LateStock();
  }
  ID3D11CommandList* list = nullptr;
  bool own = false;
  if (!t_forceInline && t_seg && t_segPos == t_seg->items.size() &&
      t_seg->state.load(std::memory_order_acquire) == 1) {
    list = t_seg->list;  // recorded by the worker; executed here, kept by the segment
    g_r.segExec++;
  } else {
    if (!(g_prepareOnRt.load(std::memory_order_relaxed) ? EnsureInline(imm) : g_inl.ready))
      return ClearFill(), LateStock();  // no inline context yet (made by Tick, off the frame): DCS draws
    std::vector<std::shared_ptr<const ItemRec>> recs;
    for (const Skipped& sk : t_skip) recs.push_back(sk.rec);
    if (!RecordRun(g_inl.def, g_inl.def1, g_inl.ring, recs.begin(), recs.end(), &list)) {
      g_r.recordFail++;
      ClearFill();
      return LateStock();
    }
    own = true;
    g_r.inlineRuns++;
  }
  uint64_t te = __rdtsc();
  for (const auto& f : t_cbFill) imm->CopyResource(f.first, f.second);  // DCS's pass-bound CBs as bound now
  g_passCbFills += t_cbFill.size();
  ClearFill();
  imm->ExecuteCommandList(list, TRUE);
  const uint64_t tr = __rdtsc();
  g_tm.exec += tr - te;
  if (own) list->Release();
  if (!Restore(t_skip)) {
    g_r.restoreFault++;
    if (!g_replayLatched.exchange(true)) Log("terrain rec replay: effect state restore faulted; replay off for the session");
  }
  g_tm.restore += __rdtsc() - tr;
  ClearOverlay();
  const size_t n = t_skip.size();
  g_r.flushes++;
  g_r.flushedItems += n;
  g_r.lenHist[n == 1 ? 0 : n < 8 ? 1 : n < 32 ? 2 : 3]++;
  t_skip.clear();
  t_seg.reset();
  t_segPos = 0;
}

// ---- FX writes of a probed item: DX11Shader's vtable swapped on that one object for the item's call (zero cost for
// every other call DCS makes). Slots 9-36 are the variable setters [V 0x1f890-0x200c0]; 14 and 26 are the texture
// setters (streaming request tex->vt[23](size) inside).
constexpr int kPvSlots = 64;
void** g_pvReal = nullptr;          // the DX11Shader vtable copied
void* g_pvTable[kPvSlots + 1];      // [0] = the complete-object locator, then the slots
void* g_pvOrig[kPvSlots];
std::mutex g_pvMu;
thread_local std::unordered_set<uint8_t*>* t_pvCbs = nullptr;
thread_local std::unordered_set<uint8_t*>* t_pvRes = nullptr;
thread_local std::unordered_set<uint8_t*>* t_pvNum = nullptr;
thread_local std::vector<TexReq>* t_pvTex = nullptr;
thread_local bool t_pvBad = false;
thread_local int t_pvBadWhy = 0;  // 1 numeric setter on a non-numeric variable, 2 UAV, 3 resource setter on a numeric variable

// Which of the handle's two variables a resource setter writes [V 0x1fa50-0x200c0]: +0x40 is the shader-resource
// variable, +0x48 the unordered-access one (the buffer setters 9 and 12 and the texture setters 14 / 26 prefer +0x48
// when the shader has it; 11 prefers +0x40; 24, 25, 28-31 write +0x48 only; 10, 13, 27 write +0x40 only). A write to
// +0x48 binds a UAV: such an item is not replayed. Live 2026-12-06: slot 12 counted as a UAV setter whatever variable
// it wrote refused nearly every terrain item ("fx variable kind").
enum SetKind : int { kSkNumeric, kSkUavFirst, kSkSrvFirst, kSkUavOnly, kSkSrvOnly };
inline SetKind KindOfSlot(int s) {
  switch (s) {
    case 9: case 12: case 14: case 26: return kSkUavFirst;
    case 11: return kSkSrvFirst;
    case 24: case 25: case 28: case 29: case 30: case 31: return kSkUavOnly;
    case 10: case 13: case 27: return kSkSrvOnly;
    default: return kSkNumeric;
  }
}
// The variable a setter of this kind writes, and whether it is the UAV one.
inline uint8_t* WrittenVar(SetKind k, uint8_t* srv, uint8_t* uav, bool* isUav) {
  *isUav = false;
  switch (k) {
    case kSkUavFirst: if (uav) return *isUav = true, uav; return srv;
    case kSkSrvFirst: if (srv) return srv; *isUav = uav != nullptr; return uav;
    case kSkUavOnly: *isUav = uav != nullptr; return uav;
    case kSkSrvOnly: return srv;
    default: return srv;
  }
}
uint8_t* PvNote(int slot, void* shader, uint64_t h, uint64_t a, uint64_t c) {
  if (!t_pvCbs) return nullptr;
  if ((slot == 14 || slot == 26) && a && c) {  // (shader, h, tex, aux, &size)
    uint64_t size = 0;
    if (allocslab::ReadBytes(reinterpret_cast<void*>(c), &size, sizeof(size)))
      t_pvTex->push_back(TexReq{reinterpret_cast<uint8_t*>(a), size});
  }
  uint8_t* table = nullptr;
  if (!allocslab::ReadBytes(static_cast<uint8_t*>(shader) + 0xc8, &table, sizeof(table)) || !table || h > 0xffff) {
    t_pvBad = true;
    return nullptr;
  }
  uint8_t* vars[2] = {};
  if (!allocslab::ReadBytes(table + h * 0x50 + 0x40, vars, sizeof(vars))) {
    t_pvBad = true;
    return nullptr;
  }
  const SetKind kind = KindOfSlot(slot);
  if (kind == kSkNumeric) {
    if (!vars[0]) return nullptr;  // DCS's setter dereferences it; nothing written if it does not exist
    const tcen::VarInfo v = tcen::Classify(vars[0]);
    if (!v.ok || !v.numeric) {
      t_pvBad = true;
      t_pvBadWhy = 1;
    } else {
      t_pvCbs->insert(static_cast<uint8_t*>(v.cb));
      t_pvNum->insert(vars[0]);
      t_pvVar = vars[0];
      return static_cast<uint8_t*>(v.cb);
    }
    return nullptr;
  }
  bool isUav = false;
  uint8_t* var = WrittenVar(kind, vars[0], vars[1], &isUav);
  if (!var) return nullptr;  // no variable: the setter writes nothing
  if (isUav) {
    t_pvBad = true;
    t_pvBadWhy = 2;
    return nullptr;
  }
  const tcen::VarInfo v = tcen::Classify(var);
  if (!v.ok || v.numeric) {
    t_pvBad = true;
    t_pvBadWhy = 3;
    return nullptr;
  }
  t_pvRes->insert(var);
  return nullptr;
}
// A numeric setter of the probed item, run twice over its constant buffer's backing filled with two poison patterns:
// the bytes it writes (differing from either pattern) join the item's mask; every other byte is put back. The
// setter's other effects (dirty bit, stamp) are idempotent. Probe only (at most g_probeCap items per frame).
// The byte ranges a setter call writes, measured once per (variable, setter, arguments other than the value pointer)
// and reused (live 2026-12-06: poisoning whole buffers on every probe cost ~0.9 ms/frame on the F-4E).
struct WrKey {
  uint8_t* var;
  int slot;
  uint64_t b, c, d;
  bool operator==(const WrKey& o) const { return var == o.var && slot == o.slot && b == o.b && c == o.c && d == o.d; }
};
struct WrKeyHash {
  size_t operator()(const WrKey& k) const {
    H h;
    h.P(k.var), h.U(static_cast<uint64_t>(k.slot)), h.U(k.b), h.U(k.c), h.U(k.d);
    return static_cast<size_t>(h.v);
  }
};
std::unordered_map<WrKey, std::vector<std::pair<uint32_t, uint32_t>>, WrKeyHash> g_wrCache;  // render thread
uint64_t g_wrMeasured = 0, g_wrCached = 0;
// A numeric setter of the probed item. First time for its key: run twice over the variable's part of the buffer (from
// its data to the buffer's end) filled with two poison patterns; the bytes it writes (differing from either pattern)
// are its ranges, every other byte is put back. Then: run once, its cached ranges join the item's mask. The setter's
// other effects (dirty bit, stamp) are idempotent.
template <typename Fn>
uint64_t PvMasked(uint8_t* cb, const WrKey& key, Fn call) {
  uint8_t* backing = nullptr;
  uint8_t* data = nullptr;
  uint32_t size = 0;
  if (!allocslab::ReadBytes(cb + 0x20, &backing, 8) || !allocslab::ReadBytes(cb + 0x28, &size, 4) || !backing ||
      !size || size > (64u << 10) || !allocslab::ReadBytes(key.var + 8, &data, 8) || data < backing ||
      data >= backing + size) {
    t_pvBad = true;
    return call();
  }
  std::vector<uint8_t>& mask = t_pvMask[cb];
  mask.resize(size, 0);
  auto hit = g_wrCache.find(key);
  if (hit != g_wrCache.end()) {
    g_wrCached++;
    for (const auto& rg : hit->second)
      for (uint32_t i = rg.first; i < rg.first + rg.second && i < size; ++i) mask[i] = 1;
    return call();
  }
  g_wrMeasured++;
  const uint32_t off = static_cast<uint32_t>(data - backing), len = size - off;
  uint8_t* p = backing + off;
  std::vector<uint8_t> save(p, p + len), wrote(len);
  memset(p, 0x5a, len);
  call();
  for (uint32_t i = 0; i < len; ++i) wrote[i] = p[i] != 0x5a;
  memset(p, 0xa5, len);
  const uint64_t r = call();
  std::vector<std::pair<uint32_t, uint32_t>> ranges;
  for (uint32_t i = 0; i < len; ++i) {
    wrote[i] |= p[i] != 0xa5;  // written by this setter: its value stays (a 0xa5 value shows in the first run)
    if (wrote[i]) {
      mask[off + i] = 1;
      if (!ranges.empty() && ranges.back().first + ranges.back().second == off + i)
        ranges.back().second++;
      else
        ranges.push_back({off + i, 1});
    } else {
      p[i] = save[i];
    }
  }
  g_wrCache.emplace(key, std::move(ranges));
  return r;
}
template <int S>
uint64_t __fastcall PvHook(void* s, uint64_t h, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
  uint8_t* cb = PvNote(S, s, h, a, c);
  auto call = [&] { return reinterpret_cast<tcen::SetFn>(g_pvOrig[S])(s, h, a, b, c, d); };
  return cb ? PvMasked(cb, WrKey{t_pvVar, S, b, c, d}, call) : call();
}
uint64_t __fastcall PvFloat(void* s, uint64_t h, float v) {
  uint8_t* cb = PvNote(23, s, h, 0, 0);
  auto call = [&] { return reinterpret_cast<tcen::SetFFn>(g_pvOrig[23])(s, h, v); };
  return cb ? PvMasked(cb, WrKey{t_pvVar, 23, 0, 0, 0}, call) : call();
}
template <int... I>
void FillPv(std::integer_sequence<int, I...>) {
  ((g_pvTable[1 + I + 9] = (I + 9 == 23 ? reinterpret_cast<void*>(&PvFloat) : reinterpret_cast<void*>(&PvHook<I + 9>))),
   ...);
}
// The swapped vtable for objects of this class (built once, from the slots as they are now).
void** PvTable(void** real) {
  std::lock_guard<std::mutex> lock(g_pvMu);
  if (g_pvReal == real) return &g_pvTable[1];
  if (g_pvReal) return nullptr;  // one class only (DX11Shader)
  if (!allocslab::ReadBytes(real - 1, g_pvTable, sizeof(g_pvTable))) return nullptr;
  for (int i = 0; i < kPvSlots; ++i) g_pvOrig[i] = g_pvTable[1 + i];
  FillPv(std::make_integer_sequence<int, 36 - 9 + 1>{});
  g_pvReal = real;
  return &g_pvTable[1];
}

thread_local std::unordered_set<uint8_t*> t_cbSet, t_resSet, t_numSet;
thread_local std::vector<TexReq> t_texReqs;
thread_local uint8_t* t_pvShader = nullptr;  // the object whose vtable is swapped
thread_local void** t_pvSaved = nullptr;
void PvBegin(void* mat) {
  t_cbSet.clear(), t_resSet.clear(), t_numSet.clear(), t_texReqs.clear();
  t_pvMask.clear();
  t_pvBad = false;
  t_pvBadWhy = 0;
  t_pvShader = nullptr;
  uint8_t* impl = nullptr;
  uint8_t* shader = nullptr;
  void** vt = nullptr;
  if (!allocslab::ReadBytes(static_cast<uint8_t*>(mat) + 0x188, &impl, 8) || !impl ||
      !allocslab::ReadBytes(impl + 0x48, &shader, 8) || !shader || !allocslab::ReadBytes(shader, &vt, 8) || !vt) {
    t_pvBad = true;
    return;
  }
  void** mine = PvTable(vt);
  if (!mine) {
    t_pvBad = true;
    return;
  }
  t_pvCbs = &t_cbSet, t_pvRes = &t_resSet, t_pvNum = &t_numSet, t_pvTex = &t_texReqs;
  t_pvSaved = vt;
  t_pvShader = shader;
  *reinterpret_cast<void***>(shader) = mine;
}
void PvEnd() {
  if (t_pvShader) *reinterpret_cast<void***>(t_pvShader) = t_pvSaved;
  t_pvShader = nullptr;
  t_pvCbs = nullptr, t_pvRes = nullptr, t_pvNum = nullptr, t_pvTex = nullptr;
}
// The effect state the item left (after its draw): whole backings of the touched constant buffers, resource values.
bool PvSnapshot(ItemRec& r) {
  r.fxCb.clear(), r.fxRes.clear(), r.fxNum.clear(), r.tex.clear();
  if (t_pvBad) return false;
  for (uint8_t* cb : t_cbSet) {
    uint8_t* backing = nullptr;
    uint32_t size = 0;
    if (!allocslab::ReadBytes(cb + 0x20, &backing, 8) || !allocslab::ReadBytes(cb + 0x28, &size, 4) || !backing ||
        !size || size > (64u << 10))
      return false;
    FxCb f{cb, std::vector<uint8_t>(size), {}};
    if (!tcen::CopyGuarded(f.bytes.data(), backing, size)) return false;
    auto m = t_pvMask.find(cb);
    if (m == t_pvMask.end()) return false;  // written without a mask: not restorable by ranges
    for (uint32_t i = 0; i < size && i < m->second.size();) {
      if (!m->second[i]) {
        ++i;
        continue;
      }
      uint32_t e = i;
      while (e < size && e < m->second.size() && m->second[e]) ++e;
      f.ranges.push_back({i, e - i});
      i = e;
    }
    r.fxCb.push_back(std::move(f));
  }
  for (uint8_t* var : t_resSet) {
    void** storage = nullptr;
    void* value = nullptr;
    if (!allocslab::ReadBytes(var + 8, &storage, 8) || !storage || !allocslab::ReadBytes(storage, &value, 8)) return false;
    r.fxRes.push_back(FxRes{var, value});
  }
  r.fxNum.assign(t_numSet.begin(), t_numSet.end());
  r.tex = t_texReqs;
  return true;
}

// After a run's list: the effect state and the streaming requests as DCS's own calls would have left them, item by
// item in run order (the last writer of each buffer and variable wins, as in stock).
using TexReqFn = uint64_t(__fastcall*)(void* tex, uint64_t size);
uint64_t g_fxRestored = 0, g_texReplayed = 0;
bool RestoreRaw(const std::vector<Skipped>& run) {
  // streaming requests once per (texture, size) in the run, as gb_rec.h replays a segment's (audit T12: ~1,900 calls
  // per frame on the F-14B)
  static thread_local std::unordered_map<uint8_t*, std::vector<uint64_t>> seen;
  seen.clear();
  for (const Skipped& s : run) {
    const ItemRec& r = *s.rec;
    for (const FxCb& f : r.fxCb) {  // only the bytes the item writes (audit T2: whole CBs carried stale bytes)
      uint8_t* backing = *reinterpret_cast<uint8_t**>(f.cb + 0x20);
      for (const auto& rg : f.ranges) memcpy(backing + rg.first, f.bytes.data() + rg.first, rg.second);
      f.cb[0x5c] |= 1;  // dirty: the next Apply uploads it (the same bytes the GPU copy has in stock)
    }
    for (const FxRes& v : r.fxRes) **reinterpret_cast<void***>(v.var + 8) = v.value;
    for (uint8_t* var : r.fxNum) {  // the setter's stamp: [var+0x40] = [[var+0x38]+0x140]
      auto* eff = *reinterpret_cast<uint8_t**>(var + 0x38);
      *reinterpret_cast<uint64_t*>(var + 0x40) = *reinterpret_cast<uint64_t*>(eff + 0x140);
    }
    for (const TexReq& t : r.tex) {
      std::vector<uint64_t>& sizes = seen[t.tex];
      if (std::find(sizes.begin(), sizes.end(), t.size) != sizes.end()) continue;
      sizes.push_back(t.size);
      auto fn = reinterpret_cast<TexReqFn>((*reinterpret_cast<void***>(t.tex))[23]);
      fn(t.tex, t.size);
      g_texReplayed++;
    }
    g_fxRestored++;
  }
  return true;
}
bool Restore(const std::vector<Skipped>& run) {
  __try {
    return RestoreRaw(run);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

constexpr size_t kMaxRun = 256;
// The rendering thread's per-call sequence (for the next frame's plan).
thread_local std::vector<std::pair<void*, void*>> t_callSeq;  // (mat, item) in call order

void NoteCall(void* mat, void* item) { t_callSeq.push_back({mat, item}); }
bool NeedProbe(void* mat, void* item, uint64_t guard) {
  const Key k{mat, item, t_shading, t_view, -1};
  auto it = g_items.find(k);
  if (it == g_items.end() || !it->second || it->second->guard != guard) return true;
  it->second->lastSeen = g_frame;
  if (it->second->ok) return false;
  auto rf = g_refused.find(k);  // a refused record: probed again once its back-off is over
  return rf == g_refused.end() || g_frame >= rf->second.until;
}
void t_callSeqClear() { t_callSeq.clear(); }
void SwapPlans() {
  g_planCur.swap(g_planNext);
  g_planNext.clear();
}
void EnsureWorker() {
  if (g_w.thread || !g_ctx || g_workerOff.load() || g_workerTried) return;
  g_workerTried = true;
  ID3D11Device* dev = nullptr;
  static_cast<ID3D11DeviceContext*>(g_ctx)->GetDevice(&dev);
  if (dev) {
    if (!StartWorker(dev)) Log("terrain rec replay: worker not started (no deferred contexts); runs recorded inline only");
    dev->Release();
  }
}
// What the effect's constant buffers would hold now if the items skipped so far in the open run had run: DCS's
// backing with their written ranges laid over it (render thread; cleared with the run).
struct Overlay {
  std::vector<uint8_t> bytes, have;
};
std::unordered_map<uint8_t*, Overlay> g_ov;
void ClearOverlay() { g_ov.clear(); }
// Each draw of the record took the bytes it did not write from before the item: those must be what they were at the
// probe (audit T2: a frame variable in the same CB, not covered by the guard, would replay its old value).
bool InheritedOkRaw(const ItemRec& r) {
  std::vector<uint8_t> v;
  for (const auto& p : r.pk)
    for (const Fix& fx : p->fixes) {
      if (!fx.cb) return false;
      auto* backing = *reinterpret_cast<uint8_t**>(fx.cb + 0x20);
      const uint32_t size = *reinterpret_cast<uint32_t*>(fx.cb + 0x28);
      if (!backing || size != fx.bytes.size()) return false;
      v.assign(backing, backing + size);
      auto o = g_ov.find(fx.cb);
      if (o != g_ov.end())
        for (uint32_t i = 0; i < size && i < o->second.have.size(); ++i)
          if (o->second.have[i]) v[i] = o->second.bytes[i];
      if (InheritedHash(v.data(), fx.mine, size) != fx.inherited) return false;
    }
  return true;
}
// Q23 trim 2: the same hash over the same byte stream, built in a 512-byte stack chunk instead of a heap copy of the
// whole backing: each chunk is copied from DCS's backing (every byte read, as the copy did), the open run's overlay
// laid over it, the item's own bytes zeroed, and hashed in InheritedHash's chunks (H::B is chunk-boundary sensitive
// only at the tail, and both cut at the same 512-byte offsets).
bool InheritedOkInPlaceRaw(const ItemRec& r) {
  uint8_t tmp[512];
  for (const auto& p : r.pk)
    for (const Fix& fx : p->fixes) {
      if (!fx.cb) return false;
      auto* backing = *reinterpret_cast<uint8_t**>(fx.cb + 0x20);
      const uint32_t size = *reinterpret_cast<uint32_t*>(fx.cb + 0x28);
      if (!backing || size != fx.bytes.size()) return false;
      const Overlay* ov = nullptr;
      if (!g_ov.empty()) {
        auto o = g_ov.find(fx.cb);
        if (o != g_ov.end()) ov = &o->second;
      }
      const size_t mineN = fx.mine.size(), haveN = ov ? ov->have.size() : 0;
      H h;
      for (size_t o = 0; o < size; o += sizeof(tmp)) {
        const size_t k = (std::min)(sizeof(tmp), static_cast<size_t>(size) - o);
        memcpy(tmp, backing + o, k);
        for (size_t i = 0; i < k; ++i) {
          const size_t j = o + i;
          if (j < mineN && fx.mine[j])
            tmp[i] = 0;
          else if (j < haveN && ov->have[j])
            tmp[i] = ov->bytes[j];
        }
        h.B(tmp, k);
      }
      if (h.v != fx.inherited) return false;
    }
  return true;
}
bool InheritedOk(const ItemRec& r) {
  __try {
    if (g_trimInherit.load(std::memory_order_relaxed)) return InheritedOkInPlaceRaw(r);
    return InheritedOkRaw(r);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
void AddOverlay(const ItemRec& r) {
  for (const FxCb& f : r.fxCb) {
    Overlay& o = g_ov[f.cb];
    if (o.bytes.size() < f.bytes.size()) o.bytes.resize(f.bytes.size()), o.have.resize(f.bytes.size(), 0);
    for (const auto& rg : f.ranges) {
      memcpy(o.bytes.data() + rg.first, f.bytes.data() + rg.first, rg.second);
      memset(o.have.data() + rg.first, 1, rg.second);
    }
  }
}
bool TrySkip(MatFn orig, void* mat, void* item, void* ctx, void* renderable, uint64_t guard) {
  if (!g_ctx || g_replayLatched.load(std::memory_order_relaxed)) return false;  // no context yet, or latched off
  auto it = g_items.find(Key{mat, item, t_shading, t_view, -1});
  if (it == g_items.end() || !it->second || !it->second->ok || it->second->guard != guard) return false;
  const std::shared_ptr<const ItemRec> rec = it->second;
  rec->lastSeen = g_frame;
  // the bytes its draws took from before the item, as they would be now (audit T2); else DCS draws it, re-probed
  auto accept = [&]() {
    if (InheritedOk(*rec)) {
      AddOverlay(*rec);
      return true;
    }
    g_r.inheritMiss++;
    g_items.erase(Key{mat, item, t_shading, t_view, -1});
    return false;
  };
  if (t_seg) {
    if (t_segPos < t_seg->items.size() && t_seg->items[t_segPos] == item && t_seg->recs[t_segPos] == rec) {
      if (!accept()) {
        Flush();
        return false;
      }
      t_skip.push_back(Skipped{orig, mat, item, ctx, renderable, rec});
      g_r.skipped++;
      if (++t_segPos == t_seg->items.size()) Flush();
      return true;
    }
    Flush();  // the segment broke: what was skipped is drawn now (inline), then this item is decided afresh
  }
  auto pit = g_planCur.find({t_shading, t_view});
  if (pit != g_planCur.end() && t_skip.empty()) {
    auto sit = pit->second.starts.find(item);
    if (sit != pit->second.starts.end()) {
      const std::shared_ptr<Segment>& seg = sit->second;
      if (seg->state.load(std::memory_order_acquire) != 1) {
        g_r.notReady++;
      } else if (seg->recs[0] == rec) {
        if (!accept()) return false;
        t_seg = seg;
        t_segPos = 1;
        t_skip.push_back(Skipped{orig, mat, item, ctx, renderable, rec});
        g_r.skipped++;
        if (t_segPos == seg->items.size()) Flush();
        return true;
      }
    }
  }
  if (!g_inlineAll.load(std::memory_order_relaxed) && !t_skipAny) return false;
  if (!accept()) {
    Flush();
    return false;
  }
  t_skip.push_back(Skipped{orig, mat, item, ctx, renderable, rec});
  g_r.skipped++;
  if (t_skip.size() >= kMaxRun) Flush();
  return true;
}

// End of a terrain call: the next frame's plan for this (pass, view), from the sequence just drawn.
void BuildPlan() {
  Plan& plan = g_planNext[{t_shading, t_view}];
  plan.starts.clear();
  std::vector<std::shared_ptr<Segment>> fresh;
  std::shared_ptr<Segment> cur;
  auto old = g_planCur.find({t_shading, t_view});  // this frame's plan: an identical segment is reused (audit T12)
  auto close = [&] {
    if (cur && cur->items.size() >= kIsland) {
      std::shared_ptr<Segment> same;
      if (old != g_planCur.end()) {
        auto o = old->second.starts.find(cur->items.front());
        if (o != old->second.starts.end() && o->second->state.load(std::memory_order_acquire) == 1 &&
            o->second->items == cur->items && o->second->recs == cur->recs)
          same = o->second;
      }
      if (same) {
        plan.starts.emplace(cur->items.front(), same);
        g_r.segReused++;
      } else {
        plan.starts.emplace(cur->items.front(), cur);
        fresh.push_back(cur);
      }
    }
    cur.reset();
  };
  for (const auto& mi : t_callSeq) {
    auto it = g_items.find(Key{mi.first, mi.second, t_shading, t_view, -1});
    if (it == g_items.end() || !it->second || !it->second->ok || plan.starts.count(mi.second)) {
      close();
      continue;
    }
    if (!cur) cur = std::make_shared<Segment>();
    cur->items.push_back(mi.second);
    cur->recs.push_back(it->second);
    if (cur->items.size() >= kMaxRun) close();
  }
  close();
  t_callSeq.clear();
  if (fresh.empty() || !g_w.thread) return;
  {
    std::lock_guard<std::mutex> lock(g_w.mu);
    for (auto& s : fresh) g_w.queue.push_back(std::move(s));
  }
  SetEvent(g_w.wake);
  g_r.segQueued += fresh.size();
}

// Mission events clear every record, plan and shader plan (they name the mission's objects); records not seen for
// kExpireFrames are dropped (their packets hold D3D references). Render thread, at a new frame.
// Per call (shading, call identity): the rotation's order and its record of what was verified (audit T6).
struct VCall {
  int ord = 0;  // the call's ordinal among its shading's calls (logs)
  uint64_t seen = 0;
  uint64_t runs = 0, items = 0, empty = 0, unexplained = 0, notCompared = 0;
};
std::map<std::pair<int, int>, VCall> g_vCalls;  // render thread
std::pair<int, int> g_vTarget{-1, -1}, g_vLast{-1, -1};
uint64_t g_vTargetSince = 0;
uint64_t g_lastSweep = 0;
void ExpireAndClear(uint64_t f) {
  if (g_missionReq.exchange(false, std::memory_order_acq_rel)) {
    g_items.clear();
    g_refused.clear();
    g_planCur.clear(), g_planNext.clear();
    g_plans.clear();
    g_recs.clear();
    g_vCalls.clear(), g_vTarget = g_vLast = {-1, -1};
    g_wrCache.clear();
    g_missionClears++;
    Log("terrain rec: mission event: records, plans and shader plans cleared");
    return;
  }
  if (f - g_lastSweep < kSweepFrames) return;
  g_lastSweep = f;
  for (auto it = g_items.begin(); it != g_items.end();) {
    if (!it->second || it->second->lastSeen + kExpireFrames < f) {
      it = g_items.erase(it);
      g_expired++;
    } else {
      ++it;
    }
  }
  for (auto it = g_refused.begin(); it != g_refused.end();)
    it = it->second.until + kExpireFrames < f ? g_refused.erase(it) : std::next(it);
}
void BeginProbe(void* mat) {
  PvBegin(mat);
  static thread_local std::vector<std::unique_ptr<Packet>> pks;
  pks.clear();
  t_pk = &pks;
  t_pkWhy = kPkOk;
  t_applyPending = false;
  t_fix.clear();
}
std::shared_ptr<ItemRec> TakeProbe(uint64_t guard) {
  PvEnd();
  if (!t_pk) return nullptr;
  if (t_applyPending && t_pkWhy == kPkOk) t_pkWhy = kPkNoDraw;
  auto r = std::make_shared<ItemRec>();  // a new record: segments recorded from the old one keep it alive
  r->guard = guard;
  for (auto& p : *t_pk) r->pk.push_back(std::move(p));
  if (!PvSnapshot(*r) && t_pkWhy == kPkOk) {
    t_pkWhy = kPkFxVar;
    g_r.fxWhy[t_pvBadWhy & 3]++;
  }
  r->ok = t_pkWhy == kPkOk && !r->pk.empty();
  t_pk->clear();
  t_pk = nullptr;
  t_applyPending = false;
  return r;
}
void EndProbe(void* mat, void* item, uint64_t guard) {
  std::shared_ptr<ItemRec> r = TakeProbe(guard);
  if (!r) return;
  g_r.pkWhy[r->ok ? kPkOk : (t_pkWhy == kPkOk ? kPkNoDraw : t_pkWhy)]++;
  const Key key{mat, item, t_shading, t_view, -1};
  if (r->ok)
    g_refused.erase(key);
  else
    Refuse(key, guard, g_frame);
  r->lastSeen = g_frame;
  g_items[Key{mat, item, t_shading, t_view, -1}] = std::move(r);
}
std::shared_ptr<ItemRec> g_diagRec;  // the diagnosis' fresh probe of the culprit call
void DiagReprobe(MatFn orig, void* mat, void* item, void* ctx, void* renderable) {
  void* sMat = t_mat;
  void* sItem = t_item;
  const bool sIn = t_inItem, sOk = t_guardOk, sHave = t_haveSt;
  const int sApply = t_apply;
  t_mat = mat, t_item = item, t_inItem = true, t_guardOk = false, t_haveSt = false, t_apply = 0;
  BeginProbe(mat);
  orig(mat, item, ctx, renderable);
  g_diagRec = TakeProbe(0);
  t_mat = sMat, t_item = sItem, t_inItem = sIn, t_guardOk = sOk, t_haveSt = sHave, t_apply = sApply;
}


// ---------------------------------------------------------------------------
// Same-frame verify (part 2d): one shadow call drawn stock (A), the targets restored, drawn with replay (B), restored,
// drawn stock again (C, what the frame keeps). A word where B differs from A while A equals C is unexplained, and so is a
// word where A and C differ but B matches neither (review 2026-12-14: those were left out as "DCS's own variation"). Any
// unexplained word latches replay off for the session. A readback that fails or has another size makes the run "not
// compared": never a clean run. Every VerifySec; the readback waits for the GPU (developer key).
// ---------------------------------------------------------------------------
struct VerifyCounters {
  uint64_t runs = 0, skippedNoTargets = 0, unsupportedTarget = 0, comparedBytes = 0, unexplained = 0, dcsVaries = 0;
  uint64_t replayedItems = 0;
  uint64_t tA = 0, tB = 0, tC = 0;  // cycles of the stock, replayed and second stock run of the verified calls
  uint64_t emptyRuns = 0;           // runs that replayed nothing: not tested (audit C2), not counted as runs
  uint64_t stateCompared = 0, stateDiff = 0;  // effect state words after A against after B (audit T7)
  uint64_t neither = 0;      // of unexplained: words where the two stock runs differ and the replay equals neither
  uint64_t notCompared = 0;  // runs that replayed items but whose targets or effect state could not all be read
};
VerifyCounters g_v;
int g_testFailReadBack = -1;  // tests: the Nth readback from now fails (0 = the next one)
uint64_t g_lastVerifyMs = 0;
// Every VerifySec the next call in rotation (shading, identity) is verified when DCS draws it; a call not drawn for
// 60 frames gives its turn to the next. Every call of the frame gets its turn (audit T6: the first call of the frame
// was verified nearly every time).
bool VerifyDue(int sh, int view) {
  if (!g_verify.load(std::memory_order_relaxed) || !g_replay.load(std::memory_order_relaxed) || !g_ctx ||
      g_replayLatched.load())
    return false;
  VCall& me = g_vCalls[{sh, view}];
  me.seen = g_frame, me.ord = t_viewOrd;
  const uint64_t now = GetTickCount64();
  for (int pass = 0; pass < 2; ++pass) {
    if (g_vTarget.first < 0) {
      if (now - g_lastVerifyMs < static_cast<uint64_t>(g_verifyMs.load())) return false;
      auto it = g_vCalls.upper_bound(g_vLast);
      bool found = false;
      for (size_t n = 0; n < g_vCalls.size() && !found; ++n) {  // the next call drawn in the last 2 frames
        if (it == g_vCalls.end()) it = g_vCalls.begin();
        if (it->second.seen + 2 >= g_frame)
          found = true;
        else
          ++it;
      }
      if (!found) return false;
      g_vTarget = it->first, g_vTargetSince = g_frame;
    }
    if (g_vTarget == std::make_pair(sh, view)) {
      g_vLast = g_vTarget, g_vTarget = {-1, -1};
      g_lastVerifyMs = now;
      return true;
    }
    auto t = g_vCalls.find(g_vTarget);
    if (t != g_vCalls.end() && t->second.seen + 2 >= g_frame && g_frame - g_vTargetSince <= 60) return false;
    g_vLast = g_vTarget, g_vTarget = {-1, -1};  // its call is not drawn any more: the next one
  }
  return false;
}
struct VTarget {
  ID3D11Resource* res = nullptr;  // the target texture (one reference)
  UINT sub = 0;
  D3D11_TEXTURE2D_DESC desc{};    // of the single-subresource copies
  ID3D11Texture2D* copy[4] = {};  // S, A, B, C
  ID3D11Texture2D* staging = nullptr;
  bool depth = false;
  UINT pitch = 0;  // of the last readback: bytes per row of the returned copy (row padding is not in it)
};
bool MakeTarget(ID3D11Device* dev, ID3D11View* view, bool depth, VTarget& t) {
  view->GetResource(&t.res);
  ID3D11Texture2D* tex = nullptr;
  if (!t.res || FAILED(t.res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex)))) return false;
  D3D11_TEXTURE2D_DESC td;
  tex->GetDesc(&td);
  tex->Release();
  UINT mip = 0, slice = 0;
  if (depth) {
    D3D11_DEPTH_STENCIL_VIEW_DESC vd;
    static_cast<ID3D11DepthStencilView*>(view)->GetDesc(&vd);
    if (vd.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2D) mip = vd.Texture2D.MipSlice;
    else if (vd.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2DARRAY && vd.Texture2DArray.ArraySize == 1)
      mip = vd.Texture2DArray.MipSlice, slice = vd.Texture2DArray.FirstArraySlice;
    else return false;
  } else {
    D3D11_RENDER_TARGET_VIEW_DESC vd;
    static_cast<ID3D11RenderTargetView*>(view)->GetDesc(&vd);
    if (vd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D) mip = vd.Texture2D.MipSlice;
    else if (vd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY && vd.Texture2DArray.ArraySize == 1)
      mip = vd.Texture2DArray.MipSlice, slice = vd.Texture2DArray.FirstArraySlice;
    else return false;
  }
  if (td.SampleDesc.Count != 1) return false;
  t.depth = depth;
  t.sub = D3D11CalcSubresource(mip, slice, td.MipLevels);
  t.desc = td;
  t.desc.Width = (std::max)(1u, td.Width >> mip), t.desc.Height = (std::max)(1u, td.Height >> mip);
  t.desc.MipLevels = 1, t.desc.ArraySize = 1, t.desc.MiscFlags = 0, t.desc.CPUAccessFlags = 0;
  t.desc.Usage = D3D11_USAGE_DEFAULT;
  for (auto*& c : t.copy)
    if (FAILED(dev->CreateTexture2D(&t.desc, nullptr, &c))) return false;
  D3D11_TEXTURE2D_DESC sd = t.desc;
  sd.Usage = D3D11_USAGE_STAGING, sd.BindFlags = 0, sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  return SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, &t.staging));
}
void FreeTarget(VTarget& t) {
  for (auto*& c : t.copy) defrec::SafeRelease(c);
  defrec::SafeRelease(t.staging);
  defrec::SafeRelease(t.res);
}
void Save(ID3D11DeviceContext* c, VTarget& t, int k) { c->CopySubresourceRegion(t.copy[k], 0, 0, 0, 0, t.res, t.sub, nullptr); }
void Load(ID3D11DeviceContext* c, VTarget& t, int k) { c->CopySubresourceRegion(t.res, t.sub, 0, 0, 0, t.copy[k], 0, nullptr); }
std::vector<uint8_t> ReadBack(ID3D11DeviceContext* c, VTarget& t, int k) {
  c->CopyResource(t.staging, t.copy[k]);
  std::vector<uint8_t> out;
  if (g_testFailReadBack >= 0 && g_testFailReadBack-- == 0) return out;
  UINT bpt = shadowbatch::TexelBytes(t.desc.Format);
  if (!bpt) bpt = gbverify::TexelBytes(t.desc.Format);
  if (!bpt) return out;  // a format of unknown texel size: no row length to compare
  D3D11_MAPPED_SUBRESOURCE m{};
  if (FAILED(c->Map(t.staging, 0, D3D11_MAP_READ, 0, &m))) return out;
  const size_t row = static_cast<size_t>(t.desc.Width) * bpt;
  if (m.RowPitch >= row) {
    t.pitch = static_cast<UINT>(row);
    out.resize(row * t.desc.Height);
    for (UINT y = 0; y < t.desc.Height; ++y)
      memcpy(out.data() + y * row, static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, row);
  }
  c->Unmap(t.staging, 0);
  return out;
}

// Words of x no stock run explains, with the rows and byte columns they span: x differs from A where A equals C, or x
// equals neither A nor C where those differ (neither; part of words). dcs = words where A and C differ. ok = all three
// readbacks were there with one size; without it nothing was compared and the counts say nothing.
struct VDiff {
  uint64_t words = 0, dcs = 0, neither = 0;
  bool ok = false;
  UINT y0 = ~0u, y1 = 0, x0 = ~0u, x1 = 0;
};
VDiff Compare(const VTarget& t, const std::vector<uint8_t>& a, const std::vector<uint8_t>& x,
              const std::vector<uint8_t>& c) {
  VDiff d;
  if (a.empty() || a.size() != x.size() || a.size() != c.size()) return d;
  d.ok = true;
  const size_t pitch = t.pitch ? t.pitch : a.size();
  for (size_t i = 0; i < a.size(); i += 4) {
    const size_t n = (std::min)(a.size() - i, static_cast<size_t>(4));  // (8 and 16 bit formats: a short last word)
    const bool ax = memcmp(&a[i], &x[i], n) == 0, ac = memcmp(&a[i], &c[i], n) == 0;
    const bool cx = memcmp(&c[i], &x[i], n) == 0;
    if (!ac) d.dcs++;
    if (!ax && !cx) {
      d.words++;
      if (!ac) d.neither++;
      const UINT y = static_cast<UINT>(i / pitch), xb = static_cast<UINT>(i % pitch);
      d.y0 = (std::min)(d.y0, y), d.y1 = (std::max)(d.y1, y), d.x0 = (std::min)(d.x0, xb), d.x1 = (std::max)(d.x1, xb);
    }
  }
  return d;
}

// The fields of two records of one item that differ (the stored record against a fresh probe), named.
template <typename T>
void DiffField(std::string& out, const char* name, const T& a, const T& b) {
  if (memcmp(&a, &b, sizeof(T)) != 0) out += std::string(out.empty() ? "" : ", ") + name;
}
// sent (the sentinel): only what a replay uses as recorded and the item's code decides: slots the item's Apply bound
// in either record. Pass-bound slots (re-read or checked at the flush), slots replaced by a copy, and slots an earlier
// item left (round h, F-16: a null PS cb0 at the first frame against a later item's buffer) are left out.
void DiffStage(std::string& out, const char* st, int stage, const Packet& pa, const Packet& pb,
               const defrec::StageState& a, const defrec::StageState& b, bool sent = false) {
  char n[192];
  static const char* const kKind[] = {"bound by the pass (copied at the flush)", "replaced by a copy",
                                      "bound by the item"};
  for (UINT i = 0; i < defrec::kCbSlots; ++i)
    if (a.cb[i] != b.cb[i] || a.cbFirst[i] != b.cbFirst[i] || a.cbNum[i] != b.cbNum[i]) {
      const int kind = a.cb[i] ? CbKind(pa, stage, i, a.cb[i]) : kCbItem;
      if (sent && (kind != kCbItem || !(((pa.itemCb[stage] | pb.itemCb[stage]) >> i) & 1u))) continue;
      snprintf(n, sizeof n, "%s cb%u (%s; buffer %s, first %u/%u, count %u/%u)", st, i, kKind[kind],
               a.cb[i] != b.cb[i] ? "differs" : "same", a.cbFirst[i], b.cbFirst[i], a.cbNum[i], b.cbNum[i]),
          DiffField(out, n, 0, 1);
    }
  for (UINT i = 0; i < defrec::kSrvSlots; ++i)
    if (a.srv[i] != b.srv[i] && !(sent && !pa.itemSrv[stage].test(i) && !pb.itemSrv[stage].test(i)))
      snprintf(n, sizeof n, "%s srv%u", st, i), DiffField(out, n, 0, 1);
  for (UINT i = 0; i < defrec::kSampSlots; ++i)
    if (a.samp[i] != b.samp[i] && !(sent && !(((pa.itemSamp[stage] | pb.itemSamp[stage]) >> i) & 1u)))
      snprintf(n, sizeof n, "%s sampler%u", st, i), DiffField(out, n, 0, 1);
}
std::string DiffRec(const ItemRec& a, const ItemRec& b, bool sent = false) {
  std::string out;
  char n[96];
  if (a.pk.size() != b.pk.size()) {
    snprintf(n, sizeof n, "draws %zu/%zu", a.pk.size(), b.pk.size());
    DiffField(out, n, 0, 1);
  }
  for (size_t k = 0; k < (std::min)(a.pk.size(), b.pk.size()); ++k) {
    const Packet& p = *a.pk[k];
    const Packet& q = *b.pk[k];
    std::string f;
    const defrec::PassState &x = p.st, &y = q.st;
    DiffField(f, "rtv", x.rtv, y.rtv), DiffField(f, "dsv", x.dsv, y.dsv);
    if (x.vpCount != y.vpCount || memcmp(x.vp, y.vp, sizeof(D3D11_VIEWPORT) * x.vpCount)) DiffField(f, "viewport", 0, 1);
    if (x.scCount != y.scCount || memcmp(x.sc, y.sc, sizeof(D3D11_RECT) * x.scCount)) DiffField(f, "scissor", 0, 1);
    DiffField(f, "rasterizer", x.rs, y.rs), DiffField(f, "depth state", x.dss, y.dss);
    DiffField(f, "stencil ref", x.stencilRef, y.stencilRef), DiffField(f, "blend", x.bs, y.bs);
    DiffField(f, "blend factor", x.blendFactor, y.blendFactor), DiffField(f, "sample mask", x.sampleMask, y.sampleMask);
    DiffField(f, "topology", x.topo, y.topo), DiffField(f, "layout", x.il, y.il);
    if (!sent) {
      DiffField(f, "vb", x.vb, y.vb), DiffField(f, "vb stride", x.vbStride, y.vbStride);
      DiffField(f, "vb offset", x.vbOffset, y.vbOffset);
    } else {  // the sentinel: the slots the draw's shader uses (the rest are earlier draws' leftovers, as observe)
      if (p.streams != q.streams) DiffField(f, "vertex streams", p.streams, q.streams);
      const UINT ns = (std::min)((std::max)(p.streams, q.streams), static_cast<uint32_t>(defrec::kVbSlots));
      for (UINT i = 0; i < ns; ++i)
        if (x.vb[i] != y.vb[i] || x.vbStride[i] != y.vbStride[i] || x.vbOffset[i] != y.vbOffset[i]) {
          snprintf(n, sizeof n, "vb%u", i), DiffField(f, n, 0, 1);
        }
    }
    DiffField(f, "ib", x.ib, y.ib);
    DiffField(f, "ib format", x.ibFormat, y.ibFormat), DiffField(f, "ib offset", x.ibOffset, y.ibOffset);
    DiffField(f, "vs", x.vs, y.vs), DiffField(f, "ps", x.ps, y.ps), DiffField(f, "gs", x.gs, y.gs);
    DiffField(f, "hs", x.hs, y.hs), DiffField(f, "ds", x.ds, y.ds);
    DiffStage(f, "VS", 0, p, q, x.vsStage, y.vsStage, sent), DiffStage(f, "PS", 1, p, q, x.psStage, y.psStage, sent);
    if (p.fixes.size() != q.fixes.size()) {
      DiffField(f, "fx cb count", 0, 1);
    } else {
      for (size_t i = 0; i < p.fixes.size(); ++i) {
        const Fix &u = p.fixes[i], &v = q.fixes[i];
        if (u.stage != v.stage || u.slot != v.slot || u.bytes.size() != v.bytes.size()) {
          snprintf(n, sizeof n, "fx cb %zu slot", i), DiffField(f, n, 0, 1);
          continue;
        }
        if (sent && u.mine != v.mine) {  // the item wrote other bytes than at the probe
          snprintf(n, sizeof n, "fx %s b%u written bytes", u.stage ? "PS" : "VS", u.slot), DiffField(f, n, 0, 1);
          continue;
        }
        size_t cnt = 0, first = 0;
        for (size_t j = 0; j < u.bytes.size(); ++j)  // the sentinel: only the item's bytes (the rest is checked at
          if (u.bytes[j] != v.bytes[j] && (!sent || (j < u.mine.size() && u.mine[j])))  // every skip)
            first = cnt ? first : j, cnt++;
        if (cnt)
          snprintf(n, sizeof n, "fx %s b%u: %zu bytes from +0x%zx", u.stage ? "PS" : "VS", u.slot, cnt, first),
              DiffField(f, n, 0, 1);
      }
    }
    if (p.userCbs != q.userCbs) DiffField(f, "dcs cb buffers", 0, 1);
    const DrawCall &c = p.call, &d = q.call;
    if (c.kind != d.kind || c.count != d.count || c.start != d.start || c.inst != d.inst || c.args != d.args ||
        c.argOff != d.argOff) {
      snprintf(n, sizeof n, "draw (kind %d/%d count %u/%u start %u/%u inst %u/%u argOff %u/%u%s)", c.kind, d.kind,
               c.count, d.count, c.start, d.start, c.inst, d.inst, c.argOff, d.argOff,
               c.args != d.args ? " args buffer" : "");
      DiffField(f, n, 0, 1);
    }
    if (!f.empty()) {
      snprintf(n, sizeof n, "draw %zu: ", k);
      out += std::string(out.empty() ? "" : "; ") + n + f;
    }
  }
  // effect state after the item, compared by object (the sets they come from have no order)
  std::map<uint8_t*, const FxCb*> ca, cbm;
  for (const FxCb& f : a.fxCb) ca[f.cb] = &f;
  for (const FxCb& f : b.fxCb) cbm[f.cb] = &f;
  bool fx = ca.size() != cbm.size();
  for (const auto& kv : ca) {
    if (fx) break;
    auto it = cbm.find(kv.first);
    if (it == cbm.end() || kv.second->ranges != it->second->ranges) {
      fx = true;
      break;
    }
    for (const auto& rg : kv.second->ranges)  // the bytes the restore writes
      if (memcmp(kv.second->bytes.data() + rg.first, it->second->bytes.data() + rg.first, rg.second) != 0) fx = true;
    if (!sent && kv.second->bytes != it->second->bytes) fx = true;
  }
  if (fx) DiffField(out, "effect cb after the item", 0, 1);
  std::map<uint8_t*, void*> ra, rb;
  for (const FxRes& v : a.fxRes) ra[v.var] = v.value;
  for (const FxRes& v : b.fxRes) rb[v.var] = v.value;
  if (ra != rb) DiffField(out, "effect resources after the item", 0, 1);
  std::vector<uint8_t*> na(a.fxNum), nb(b.fxNum);
  std::sort(na.begin(), na.end()), std::sort(nb.begin(), nb.end());
  if (na != nb) DiffField(out, "effect numeric variables", 0, 1);
  bool tex = a.tex.size() != b.tex.size();
  for (size_t i = 0; !tex && i < a.tex.size(); ++i) tex = a.tex[i].tex != b.tex[i].tex || a.tex[i].size != b.tex[i].size;
  if (tex) DiffField(out, "texture requests", 0, 1);
  return out;
}

bool Sentinel(MatFn orig, void* mat, void* item, void* ctx, void* renderable, uint64_t guard) {
  const Key k{mat, item, t_shading, t_view, -1};
  auto it = g_items.find(k);
  if (it == g_items.end() || !it->second || !it->second->ok || it->second->guard != guard) return false;
  const std::shared_ptr<const ItemRec> stored = it->second;
  const uint64_t t0 = __rdtsc();
  Flush();  // the items skipped before it
  void* sMat = t_mat;
  void* sItem = t_item;
  const bool sIn = t_inItem, sOk = t_guardOk, sHave = t_haveSt;
  const int sApply = t_apply;
  t_mat = mat, t_item = item, t_inItem = true, t_guardOk = false, t_haveSt = false, t_apply = 0;
  BeginProbe(mat);
  orig(mat, item, ctx, renderable);
  std::shared_ptr<ItemRec> fresh = TakeProbe(guard);
  t_mat = sMat, t_item = sItem, t_inItem = sIn, t_guardOk = sOk, t_haveSt = sHave, t_apply = sApply;
  g_sent.runs++;
  if (!fresh || !fresh->ok) {
    g_sent.unusable++;
  } else {
    const std::string d = DiffRec(*stored, *fresh, true);
    if (d.empty()) {
      g_sent.same++;
    } else {
      g_sent.diff++;
      if (!g_replayLatched.exchange(true))
        Log("terrain rec sentinel: the record of an item (%s %p item %p, shading %d call %d) differs from a fresh "
            "probe under the same guard: %s; replay off for the session",
            IsInst(mat) ? "Instancer2" : "mat", mat, item, t_shading, t_viewOrd, d.c_str());
    }
  }
  g_frameWork += __rdtsc() - t0;
  return true;
}

// First unexplained difference of the session: which call's replay makes it, and what of its record differs from a
// fresh probe. Extra runs of the same call on the saved targets (the frame keeps a stock draw afterwards).
bool g_diagDone = false;
int g_diagOrd = -1;       // the culprit call number (-1: none found)
std::string g_diagWhat;   // the record's fields that differ from a fresh probe
uint64_t g_diagBlind = 0;  // targets a diagnosis run could not read back (its word counts are then too low)
uint64_t DiagRun(void* self, int shading, void* ctx, uint32_t flags, std::vector<VTarget>& tg,
                 const std::vector<std::vector<uint8_t>>& ra, const std::vector<std::vector<uint8_t>>& rc, int lo,
                 int hi, bool inl, uint64_t* skipped, bool any = false) {
  auto* imm = static_cast<ID3D11DeviceContext*>(g_ctx);
  for (VTarget& t : tg) Load(imm, t, 0);
  const uint64_t sk0 = g_r.flushedItems;  // items executed from lists (review G-02)
  t_ord = 0, t_allowLo = lo, t_allowHi = hi, t_noProbe = true, t_forceInline = inl, t_skipAny = any;
  t_callSeqClear();
  g_terrOrig(self, shading, ctx, flags);
  Flush();
  t_allowLo = 0, t_allowHi = 0x7fffffff, t_noProbe = false, t_forceInline = false, t_skipAny = false;
  t_callSeqClear();
  if (skipped) *skipped = g_r.flushedItems - sk0;
  uint64_t words = 0;
  for (size_t i = 0; i < tg.size(); ++i) {
    Save(imm, tg[i], 2);
    const VDiff d = Compare(tg[i], ra[i], ReadBack(imm, tg[i], 2), rc[i]);
    if (!d.ok) g_diagBlind++;
    words += d.words;
  }
  return words;
}
void Diagnose(void* self, int shading, void* ctx, uint32_t flags, std::vector<VTarget>& tg,
              const std::vector<std::vector<uint8_t>>& ra, const std::vector<std::vector<uint8_t>>& rc,
              const std::vector<std::pair<void*, void*>>& calls) {
  const int n = static_cast<int>(calls.size());
  g_diagBlind = 0;
  uint64_t skFull = 0, skInl = 0;
  const uint64_t full = DiagRun(self, shading, ctx, flags, tg, ra, rc, 0, n, false, &skFull);
  const uint64_t inl = DiagRun(self, shading, ctx, flags, tg, ra, rc, 0, n, true, &skInl);
  Log("  terrain rec verify diagnosis: %d item calls; replayed again: %llu words differ (%llu items from lists), with "
      "lists recorded inline only: %llu words (%llu items)",
      n, static_cast<unsigned long long>(full), static_cast<unsigned long long>(skFull),
      static_cast<unsigned long long>(inl), static_cast<unsigned long long>(skInl));
  if (!full && !inl) {
    Log("  terrain rec verify diagnosis: not reproduced in the same frame (a difference that depends on time or on "
        "what ran before the call)");
    return;
  }
  const bool useInl = !full;
  int lo = 1, hi = n;  // the smallest k for which replaying calls [0, k) differs
  int runs = 2;
  while (lo < hi) {
    const int mid = lo + (hi - lo) / 2;
    if (DiagRun(self, shading, ctx, flags, tg, ra, rc, 0, mid, useInl, nullptr))
      hi = mid;
    else
      lo = mid + 1;
    runs++;
  }
  const int c = lo - 1;
  g_diagOrd = c;
  uint64_t skAlone = 0;
  // alone: that call skipped by itself (inline; a call inside a segment is not skippable by the plan alone)
  const uint64_t alone = DiagRun(self, shading, ctx, flags, tg, ra, rc, c, c + 1, true, &skAlone, true);
  void* mat = c >= 0 && c < n ? calls[c].first : nullptr;
  void* item = c >= 0 && c < n ? calls[c].second : nullptr;
  auto it = g_items.find(Key{mat, item, t_shading, t_view, -1});
  const ItemRec* stored = it != g_items.end() && it->second ? it->second.get() : nullptr;
  std::string kinds;
  if (stored)
    for (const auto& p : stored->pk)
      kinds += std::string(kinds.empty() ? "" : "/") +
               (p->call.kind == kDkIndirect || p->call.kind == kDkIndexedIndirect ? "indirect" : "direct");
  Log("  terrain rec verify diagnosis: first call whose replay differs: #%d of %d (%s %p item %p, draws %s); replayed "
      "alone: %llu words (%llu items from lists); %d runs",
      c, n, IsInst(mat) ? "Instancer2" : "mat", mat, item, kinds.empty() ? "?" : kinds.c_str(),
      static_cast<unsigned long long>(alone), static_cast<unsigned long long>(skAlone), runs + 1);
  if (g_diagBlind)
    Log("  terrain rec verify diagnosis: %llu target readbacks failed during it: the call named above is not proven",
        static_cast<unsigned long long>(g_diagBlind));
  // a fresh probe of that call, against the record that was replayed
  for (VTarget& t : tg) Load(static_cast<ID3D11DeviceContext*>(g_ctx), t, 0);
  g_diagRec.reset();
  t_ord = 0, t_reprobeOrd = c;
  g_terrOrig(self, shading, ctx, flags);
  t_reprobeOrd = -1;
  if (!stored || !g_diagRec) {
    Log("  terrain rec verify diagnosis: no %s to compare", stored ? "fresh probe" : "stored record");
    return;
  }
  const std::string d = DiffRec(*stored, *g_diagRec);
  g_diagWhat = d.empty() ? "identical" : d;
  Log("  terrain rec verify diagnosis: record against a fresh probe: %s", d.empty()
          ? "identical (the difference is in buffer contents or texture data the packets reference, or in order)"
          : d.c_str());
  g_diagRec.reset();
}

// The effect state the call's items write (their records' constant buffers and resource variables), read on the CPU
// after the stock run A and after the replayed run B: B must leave what A leaves (audit T7: restore errors were
// invisible, C overwrote them). Stamps and dirty bits are not compared (B re-dirties, an extra upload of equal bytes).
struct FxSnap {
  std::map<uint8_t*, std::vector<uint8_t>> cb;
  std::map<uint8_t*, void*> res;
};
void SnapRaw(const std::vector<std::pair<void*, void*>>& calls, FxSnap& out) {
  for (const auto& mi : calls) {
    auto it = g_items.find(Key{mi.first, mi.second, t_shading, t_view, -1});
    if (it == g_items.end() || !it->second) continue;
    for (const FxCb& f : it->second->fxCb)
      if (!out.cb.count(f.cb)) {
        auto* backing = *reinterpret_cast<uint8_t**>(f.cb + 0x20);
        const uint32_t size = *reinterpret_cast<uint32_t*>(f.cb + 0x28);
        out.cb[f.cb].assign(backing, backing + size);
      }
    for (const FxRes& v : it->second->fxRes) out.res[v.var] = **reinterpret_cast<void***>(v.var + 8);
  }
}
bool Snap(const std::vector<std::pair<void*, void*>>& calls, FxSnap& out) {
  __try {
    SnapRaw(calls, out);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
// After B: the same objects as A, read again. Looking the records up again (as before round h) lost the ones B dropped
// at a failed flush check, and each lost buffer counted as a difference with no name (F-4E 14, F-14B 24 words: both
// latches of round h).
void SnapAgainRaw(const FxSnap& a, FxSnap& out) {
  for (const auto& kv : a.cb) {
    auto* backing = *reinterpret_cast<uint8_t**>(kv.first + 0x20);
    const uint32_t size = *reinterpret_cast<uint32_t*>(kv.first + 0x28);
    out.cb[kv.first].assign(backing, backing + size);
  }
  for (const auto& kv : a.res) out.res[kv.first] = **reinterpret_cast<void***>(kv.first + 8);
}
bool SnapAgain(const FxSnap& a, FxSnap& out) {
  __try {
    SnapAgainRaw(a, out);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
uint64_t SnapDiff(const FxSnap& a, const FxSnap& b, uint64_t* compared, std::string* first) {
  uint64_t d = 0;
  for (const auto& kv : a.cb) {
    auto it = b.cb.find(kv.first);
    if (it == b.cb.end() || it->second.size() != kv.second.size()) {
      if (!d && first) {
        char n[96];
        snprintf(n, sizeof n, "cb %p %s", static_cast<void*>(kv.first), it == b.cb.end() ? "not read again" : "size");
        *first = n;
      }
      d++;
      continue;
    }
    for (size_t i = 0; i + 4 <= kv.second.size(); i += 4) {
      (*compared)++;
      if (memcmp(&kv.second[i], &it->second[i], 4) != 0) {
        if (!d && first) {
          char n[96];
          snprintf(n, sizeof n, "cb %p +0x%zx", static_cast<void*>(kv.first), i);
          *first = n;
        }
        d++;
      }
    }
  }
  for (const auto& kv : a.res) {
    (*compared)++;
    auto it = b.res.find(kv.first);
    if (it == b.res.end() || it->second != kv.second) {
      if (!d && first) {
        char n[96];
        snprintf(n, sizeof n, "resource variable %p", static_cast<void*>(kv.first));
        *first = n;
      }
      d++;
    }
  }
  return d;
}

bool VerifyCall(void* self, int shading, void* ctx, uint32_t flags) {
  auto* imm = static_cast<ID3D11DeviceContext*>(g_ctx);
  ID3D11Device* dev = nullptr;
  imm->GetDevice(&dev);
  ID3D11RenderTargetView* rtv[defrec::kRtvSlots] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  imm->OMGetRenderTargets(defrec::kRtvSlots, rtv, &dsv);
  std::vector<VTarget> tg;
  bool ok = dev != nullptr;
  if (dsv) {
    tg.emplace_back();
    ok = ok && MakeTarget(dev, dsv, true, tg.back());
  }
  for (auto* v : rtv)
    if (v) {
      tg.emplace_back();
      ok = ok && MakeTarget(dev, v, false, tg.back());
    }
  for (auto* v : rtv)
    if (v) v->Release();
  if (dsv) dsv->Release();
  if (dev) dev->Release();
  if (tg.empty()) g_v.skippedNoTargets++;
  if (!ok || tg.empty()) {
    if (!tg.empty()) g_v.unsupportedTarget++;
    for (VTarget& t : tg) FreeTarget(t);
    return false;  // the caller draws as usual
  }
  for (VTarget& t : tg) Save(imm, t, 0);
  std::vector<std::pair<void*, void*>> calls;  // (mat, item) per call number, from A
  t_stockOnly = true;  // A
  t_ord = 0, t_ordLog = &calls;
  uint64_t tv = __rdtsc();
  g_terrOrig(self, shading, ctx, flags);
  g_v.tA += __rdtsc() - tv;
  t_ordLog = nullptr;
  t_stockOnly = false;
  FxSnap snapA, snapB;
  const bool haveA = Snap(calls, snapA);
  for (VTarget& t : tg) Save(imm, t, 1), Load(imm, t, 0);
  // B (replay; its sequence makes the next plan). Items count only when executed from a list: a skipped item whose
  // flush fails the check is drawn by DCS (review G-02: round h counted "32 items replayed" in a run drawn all stock)
  const uint64_t sk0 = g_r.flushedItems;
  t_callSeqClear();
  t_ord = 0;
  tv = __rdtsc();
  g_terrOrig(self, shading, ctx, flags);
  Flush();
  g_v.tB += __rdtsc() - tv;
  const uint64_t itemsB = g_r.flushedItems - sk0;
  g_v.replayedItems += itemsB;
  std::string stateFirst;
  uint64_t stateDiff = 0;
  bool blind = false;  // something this run had to compare could not be read: the run is not a clean one
  if (itemsB) {
    if (haveA && SnapAgain(snapA, snapB))
      stateDiff = SnapDiff(snapA, snapB, &g_v.stateCompared, &stateFirst);
    else
      blind = true;
  }
  g_v.stateDiff += stateDiff;
  for (VTarget& t : tg) Save(imm, t, 2), Load(imm, t, 0);
  std::vector<std::pair<void*, void*>> seqB;
  seqB.swap(t_callSeq);
  t_stockOnly = true;  // C: what the frame keeps
  t_ord = 0;
  tv = __rdtsc();
  g_terrOrig(self, shading, ctx, flags);
  g_v.tC += __rdtsc() - tv;
  t_stockOnly = false;
  seqB.swap(t_callSeq);
  for (VTarget& t : tg) Save(imm, t, 3);
  std::vector<std::vector<uint8_t>> ra(tg.size()), rc(tg.size());
  std::vector<VDiff> diffB(tg.size());
  uint64_t unexplained = 0;
  for (size_t i = 0; i < tg.size(); ++i) {
    VTarget& t = tg[i];
    ra[i] = ReadBack(imm, t, 1), rc[i] = ReadBack(imm, t, 3);
    const std::vector<uint8_t> b = ReadBack(imm, t, 2);
    diffB[i] = Compare(t, ra[i], b, rc[i]);
    if (!diffB[i].ok) {
      blind = true;
      continue;
    }
    g_v.comparedBytes += ra[i].size();
    g_v.dcsVaries += diffB[i].dcs;
    g_v.neither += diffB[i].neither;
    unexplained += diffB[i].words;
  }
  VCall& vc = g_vCalls[{t_shading, t_view}];
  if (itemsB && blind) {
    g_v.notCompared++, vc.notCompared++;  // a difference found in the targets that were read still latches below
  } else if (itemsB) {
    g_v.runs++, vc.runs++, vc.items += itemsB;
  } else {
    g_v.emptyRuns++, vc.empty++;  // nothing replayed: not tested
  }
  vc.unexplained += unexplained;
  g_v.unexplained += unexplained;
  if (stateDiff && !g_replayLatched.exchange(true))
    Log("terrain rec verify: the replayed call left %llu effect-state words other than the stock call (first: %s; "
        "shading %d call %d); replay off for the session",
        static_cast<unsigned long long>(stateDiff), stateFirst.c_str(), t_shading, t_viewOrd);
  if (unexplained && !g_replayLatched.load()) {
    Log("terrain rec verify: %llu words differ between the stock and the replayed shadow call (shading %d view %d); "
        "replay off for the session",
        static_cast<unsigned long long>(unexplained), t_shading, t_view);
    for (size_t i = 0; i < tg.size(); ++i)
      if (diffB[i].words)
        Log("  terrain rec verify: target %s format %d %ux%u: %llu words differ, rows %u-%u, columns (bytes) %u-%u",
            tg[i].depth ? "depth" : "colour", static_cast<int>(tg[i].desc.Format), tg[i].desc.Width,
            tg[i].desc.Height, static_cast<unsigned long long>(diffB[i].words), diffB[i].y0, diffB[i].y1,
            diffB[i].x0, diffB[i].x1);
    if (!g_diagDone) {
      g_diagDone = true;
      std::vector<std::pair<void*, void*>> keep;
      keep.swap(t_callSeq);
      Diagnose(self, shading, ctx, flags, tg, ra, rc, calls);
      t_callSeq.swap(keep);
      for (VTarget& t : tg) Load(imm, t, 0);  // the frame keeps a stock draw, as after C
      t_stockOnly = true;
      t_ord = 0;
      g_terrOrig(self, shading, ctx, flags);
      t_stockOnly = false;
    }
    g_replayLatched.store(true);
  }
  for (VTarget& t : tg) FreeTarget(t);
  return true;
}

// ---------------------------------------------------------------------------
// Install / window (worker)
// ---------------------------------------------------------------------------
tcen::SlotHook g_hTerr, g_hMat, g_hInst, g_hApply, g_hDraw, g_hDrawInd;
std::atomic<int> g_state{0};  // 0 off, 1 on, -1 refused (until Observe goes 0)
uint64_t g_tWin = 0, g_fWin = 0;
int g_block = 0;
int BlockNow() { return g_block; }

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

// The payload's PE link time stamp (audit C5): the flown build is named in the log; BUILD.txt next to the copied
// payload maps it to its commit.
uint32_t LinkStamp() {
  HMODULE m = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&LinkStamp), &m) || !m)
    return 0;
  auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(m);
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(reinterpret_cast<uint8_t*>(m) + dos->e_lfanew);
  return nt->FileHeader.TimeDateStamp;
}
bool Install() {
#if !DCSQV_DEV_TERRAIN_REC
  return false;  // build_flags.h: never hooks DCS in this build, whatever the ini says
#else
  g_instFaults = 0, g_instOff = false, g_frameFaults = 0, g_faultOff = false;
  {  // the TSC rate for the cost line
    LARGE_INTEGER q0, q1, fq;
    QueryPerformanceFrequency(&fq);
    QueryPerformanceCounter(&q0);
    const uint64_t c0 = __rdtsc();
    Sleep(20);
    QueryPerformanceCounter(&q1);
    const uint64_t c1 = __rdtsc();
    const double ms = (q1.QuadPart - q0.QuadPart) * 1000.0 / fq.QuadPart;
    if (ms > 1) g_tscPerMs = (c1 - c0) / ms;
  }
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
  g_dispatch = reinterpret_cast<DispatchFn>(
      GetProcAddress(reinterpret_cast<HMODULE>(g_env.etg), "?GetITerraDispatchGraphics@edtg41@@YAPEAVITerraDispatchGraphics@1@XZ"));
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
#endif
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
      "ia gaps by part: layout %llu, vertex buffers %llu, index buffer %llu, topology %llu; vertex-buffer slots past the "
      "draw's streams changed %llu (not compared); "
      "sequence: same successor as the previous frame %.1f%% of %llu pairs, calls in list order %.1f%% (missing %llu); "
      "faults %llu; OCCASIONS: draws whose state changed %llu, the guard changed with it %llu%s",
      g_block, sec, f, c.itemCalls / f, why.c_str(), c.draws / f, 100.0 * c.firstSeen / d, 100.0 * c.guardChanged / d,
      100.0 * c.guarded / d, static_cast<unsigned long long>(c.exact), static_cast<unsigned long long>(c.gaps),
      gap.c_str(), 100.0 * c.noDraw / d, static_cast<unsigned long long>(c.gapIa[kIaLayout]),
      static_cast<unsigned long long>(c.gapIa[kIaVb]), static_cast<unsigned long long>(c.gapIa[kIaIb]),
      static_cast<unsigned long long>(c.gapIa[kIaTopo]), static_cast<unsigned long long>(c.leftoverChanged), c.seqPairs ? 100.0 * c.seqSame / c.seqPairs : 0.0,
      static_cast<unsigned long long>(c.seqPairs), c.listCalls ? 100.0 * c.listInOrder / c.listCalls : 0.0,
      static_cast<unsigned long long>(c.listMissing), static_cast<unsigned long long>(c.faults),
      static_cast<unsigned long long>(c.stateChanged), static_cast<unsigned long long>(c.stateChangedSeen),
      c.stateChanged ? "" : " (no state changed: GUARD GAPS 0 is NOT TESTED)");
  if (g_replay.load()) {
    const ReplayCounters& r = g_r;
    std::string pk;
    for (int w = 0; w < kPkWhys; ++w) {
      snprintf(b, sizeof(b), "%s%s %llu", w ? ", " : "", kPkWhyName[w], static_cast<unsigned long long>(r.pkWhy[w]));
      pk += b;
    }
    Log("terrain rec replay block=%d: refused items drawn stock in back-off/f %.1f (not in observe blocks), fx variable "
        "refusals: UAV %llu, numeric setter on another variable %llu, resource setter on a numeric variable %llu, other "
        "%llu; packets refused by a real GS %llu, HS %llu, DS %llu, CS %llu; segments queued/f %.1f (recorded %llu, failed %llu), executed/f %.1f, not ready %llu, "
        "inline runs/f %.1f; skipped items/f %.1f (executed from lists %.1f/f), flushes/f %.1f (runs 1: %llu, 2-7: %llu, "
        "8-31: %llu, 32+: %llu), "
        "drawn stock late %llu items in %llu flushes, list failures %llu, effect restore faults %llu, texture requests "
        "replayed %llu; probes: %s",
        g_block, g_cooled / f, static_cast<unsigned long long>(r.fxWhy[2]), static_cast<unsigned long long>(r.fxWhy[1]),
        static_cast<unsigned long long>(r.fxWhy[3]), static_cast<unsigned long long>(r.fxWhy[0]),
        static_cast<unsigned long long>(r.stageRefuse[0]),
        static_cast<unsigned long long>(r.stageRefuse[1]), static_cast<unsigned long long>(r.stageRefuse[2]),
        static_cast<unsigned long long>(r.stageRefuse[3]), r.segQueued / f, static_cast<unsigned long long>(g_w.recorded.load()),
        static_cast<unsigned long long>(g_w.failed.load()), r.segExec / f, static_cast<unsigned long long>(r.notReady),
        r.inlineRuns / f, r.skipped / f, r.flushedItems / f, r.flushes / f, static_cast<unsigned long long>(r.lenHist[0]),
        static_cast<unsigned long long>(r.lenHist[1]), static_cast<unsigned long long>(r.lenHist[2]),
        static_cast<unsigned long long>(r.lenHist[3]), static_cast<unsigned long long>(r.lateStockItems),
        static_cast<unsigned long long>(r.lateStock), static_cast<unsigned long long>(r.recordFail),
        static_cast<unsigned long long>(r.restoreFault), static_cast<unsigned long long>(g_texReplayed), pk.c_str());
  }
  {
    const double k = 1.0 / g_tscPerMs / f;
    std::string slots;
    for (int st = 0; st < 2; ++st)
      for (UINT i = 0; i < defrec::kCbSlots; ++i)
        if (g_passCbMiss[st][i]) {
          char b[48];
          snprintf(b, sizeof b, "%s%s b%u %llu", slots.empty() ? " (" : ", ", st ? "PS" : "VS", i,
                   static_cast<unsigned long long>(g_passCbMiss[st][i]));
          slots += b;
        }
    if (!slots.empty()) slots += ")";
    std::string views;  // review G-03: the views that failed, most frequent first (at most 6)
    {
      std::vector<std::pair<std::tuple<int, int, UINT>, PvMiss>> v(g_pvMiss.begin(), g_pvMiss.end());
      std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.n > b.second.n; });
      for (size_t k = 0; k < v.size() && k < 6; ++k) {
        char b[160];
        snprintf(b, sizeof b, "%s%s %s%u %llu (unbound now %llu, still the call's entry binding %llu)",
                 views.empty() ? " (" : "; ", std::get<0>(v[k].first) ? "PS" : "VS",
                 std::get<1>(v[k].first) ? "s" : "t", std::get<2>(v[k].first),
                 static_cast<unsigned long long>(v[k].second.n), static_cast<unsigned long long>(v[k].second.nowNull),
                 static_cast<unsigned long long>(v[k].second.nowIsEntry));
        views += b;
      }
      if (v.size() > 6) views += "; ...";
      if (!views.empty()) views += ")";
    }
    const double us = 1000.0 / g_tscPerMs;
    Log("terrain rec cost block=%d: render-thread ms/f guard %.3f, skip %.3f, flush (lists, restore, DCS's late draws) "
        "%.3f [of skip + flush: ExecuteCommandList %.3f, restore %.3f], probe %.3f (%.1f probes/f, %.1f probes/f saved "
        "by a valid record); DCS's own item call drawn stock %.2f us (%.1f/f); shader plans built %llu; flushes drawn "
        "by DCS because of: targets %llu, viewports %llu, scissors %llu, dcs cb buffers %llu, pass cb bindings %llu%s, "
        "pass srv/sampler bindings %llu%s, fault %llu; pass-bound CBs copied at flushes %.1f/f; fixed costs ms/f: entry "
        "bindings %.3f, flush checks %.3f (segment checks %.1f/f), plan %.3f",
        g_block, g_tm.guard * k, g_tm.skip * k, g_tm.flush * k, g_tm.exec * k, g_tm.restore * k, g_tm.probe * k,
        g_tm.probes / f, g_tm.probesSaved / f, g_tm.stockN ? g_tm.stock * us / g_tm.stockN : 0.0, g_tm.stockN / f,
        static_cast<unsigned long long>(g_planBuilds), static_cast<unsigned long long>(g_r.preWhy[kPreTargets]),
        static_cast<unsigned long long>(g_r.preWhy[kPreViewport]), static_cast<unsigned long long>(g_r.preWhy[kPreScissor]),
        static_cast<unsigned long long>(g_r.preWhy[kPreDcsCb]), static_cast<unsigned long long>(g_r.preWhy[kPrePassCb]),
        slots.c_str(), static_cast<unsigned long long>(g_r.preWhy[kPrePassView]), views.c_str(),
        static_cast<unsigned long long>(g_r.preWhy[kPreFault]), g_passCbFills / f, g_tm.entry * k,
        g_tm.preflight * k, g_r.segChecks / f, g_tm.plan * k);
  }
  {  // health (audit R2, R3, T3, T12): what the recorder holds and its worst frames
    std::vector<uint32_t> w = g_frameWorkUs;
    std::sort(w.begin(), w.end());
    auto pct = [&](double q) { return w.empty() ? 0u : w[static_cast<size_t>(q * (w.size() - 1))]; };
    uint64_t wc = 0;
    if (g_w.thread) QueryThreadCycleTime(g_w.thread, &wc);
    static uint64_t s_wcPrev = 0;
    const uint64_t wd = wc >= s_wcPrev ? wc - s_wcPrev : 0;
    s_wcPrev = wc;
    Log("terrain rec health block=%d: recorder work per frame (render thread, us) median %u, p95 %u, max %u; probes "
        "deferred by the cap of %d/f %llu, most probes in one frame %llu; records %zu (expired %llu), refused %zu; "
        "records dropped by a failed flush check %llu, by inherited effect bytes that changed %llu; mission clears %llu; "
        "worker %.3f ms/f (thread cycles), segments reused %.1f/f; probed DCS calls %.3f ms/f (setter ranges measured "
        "%llu, reused %llu); sentinel: %llu items compared with a fresh probe, %llu equal, %llu DIFFER, "
        "%llu not comparable",
        g_block, pct(0.5), pct(0.95), w.empty() ? 0u : w.back(), g_probeCap,
        static_cast<unsigned long long>(g_tm.probesCapped), static_cast<unsigned long long>(g_tm.probeMax),
        g_items.size(), static_cast<unsigned long long>(g_expired), g_refused.size(),
        static_cast<unsigned long long>(g_r.invalidated), static_cast<unsigned long long>(g_r.inheritMiss),
        static_cast<unsigned long long>(g_missionClears),
        wd / g_tscPerMs / f, g_r.segReused / f, g_tm.probeCall / g_tscPerMs / f,
        static_cast<unsigned long long>(g_wrMeasured), static_cast<unsigned long long>(g_wrCached),
        static_cast<unsigned long long>(g_sent.runs), static_cast<unsigned long long>(g_sent.same),
        static_cast<unsigned long long>(g_sent.diff), static_cast<unsigned long long>(g_sent.unusable));
  }
  if (g_alternate.load()) {  // audit T11: paired in one block, by 32-frame windows
    auto stats = [](const std::vector<float>& v, double* mean, double* med, double* var) {
      *mean = *med = *var = 0;
      if (v.empty()) return;
      std::vector<float> w(v);
      std::sort(w.begin(), w.end());
      *med = w[w.size() / 2];
      for (float x : v) *mean += x;
      *mean /= v.size();
      for (float x : v) *var += (x - *mean) * (x - *mean);
      *var = v.size() > 1 ? *var / (v.size() - 1) : 0;
    };
    double m[2], md[2], vr[2], wm[2], wmd[2], wv[2], pm[2], pmd[2], pv[2];
    for (int k = 0; k < 2; ++k)
      stats(g_terrUs[k], &m[k], &md[k], &vr[k]), stats(g_altWin[k], &wm[k], &wmd[k], &wv[k]),
          stats(g_altPool[k], &pm[k], &pmd[k], &pv[k]);
    const size_t n0 = g_altWin[0].size(), n1 = g_altWin[1].size();
    const size_t p0 = g_altPool[0].size(), p1 = g_altPool[1].size();
    const double ci = (n0 > 1 && n1 > 1) ? TCrit(n0 + n1 - 2) * sqrt(wv[0] / n0 + wv[1] / n1) : 0;
    const double pci = (p0 > 1 && p1 > 1) ? TCrit(p0 + p1 - 2) * sqrt(pv[0] / p0 + pv[1] / p1) : 0;
    g_poolCallsOn += g_itemCallsOn, g_poolExec += g_r.flushedItems;
    const bool latched = g_replayLatched.load();
    // review G-06: a line only counts when the replay ran: the latch marker and the share of the item calls (in
    // frames the replay could take) that were executed from lists, this window and over the block
    Log("terrain rec alternate block=%d: TerrHook per frame (render thread, us): replay on mean %.1f median %.1f (%zu "
        "frames), off mean %.1f median %.1f (%zu frames); on - off by 32-frame windows %.1f us +- %.1f (95 %%, %zu / %zu "
        "windows)%s; items executed from lists %.1f/f, %.1f %% of the on frames' item calls%s; BLOCK so far (windows "
        "while not latched): on - off %.1f us +- %.1f (95 %%, %zu / %zu windows, %llu left out latched), executed "
        "%.1f %%%s",
        g_block, m[1], md[1], g_terrUs[1].size(), m[0], md[0], g_terrUs[0].size(), wm[1] - wm[0], ci, n1, n0,
        (n0 < 2 || n1 < 2) ? " (too few windows: no verdict)" : "", g_r.flushedItems / f,
        g_itemCallsOn ? 100.0 * g_r.flushedItems / g_itemCallsOn : 0.0, latched ? " (REPLAY LATCHED OFF)" : "",
        pm[1] - pm[0], pci, p1, p0, static_cast<unsigned long long>(g_altPoolLatched),
        g_poolCallsOn ? 100.0 * g_poolExec / g_poolCallsOn : 0.0,
        (p0 < 2 || p1 < 2) ? " (too few windows: no verdict)"
        : (g_poolExec == 0 ? " (nothing executed from lists: no verdict)" : ""));
  }
  if (g_verify.load())
    Log("terrain rec verify block=%d: runs %llu (no targets %llu, unsupported targets %llu), items replayed in them %llu, "
        "compared %.1f MB, unexplained words %llu (%llu of them where DCS's two stock draws differ and the replay equals "
        "neither), runs not compared (a readback failed) %llu, words where DCS's own two stock draws differ %llu%s; call time "
        "(render thread, ms per verified call; the copies around them not counted): stock %.3f, replayed %.3f, "
        "stock again %.3f",
        g_block, static_cast<unsigned long long>(g_v.runs), static_cast<unsigned long long>(g_v.skippedNoTargets),
        static_cast<unsigned long long>(g_v.unsupportedTarget), static_cast<unsigned long long>(g_v.replayedItems),
        g_v.comparedBytes / 1048576.0, static_cast<unsigned long long>(g_v.unexplained),
        static_cast<unsigned long long>(g_v.neither), static_cast<unsigned long long>(g_v.notCompared),
        static_cast<unsigned long long>(g_v.dcsVaries), g_replayLatched.load() ? " (REPLAY LATCHED OFF)" : "",
        g_v.runs ? g_v.tA / g_tscPerMs / g_v.runs : 0.0, g_v.runs ? g_v.tB / g_tscPerMs / g_v.runs : 0.0,
        g_v.runs ? g_v.tC / g_tscPerMs / g_v.runs : 0.0);
  if (g_verify.load()) {  // per call (audit T6, C2): runs that replayed something, items, empty runs, differences
    std::string calls;
    size_t n = 0, untested = 0;
    uint64_t minRuns = ~0ull;
    for (const auto& kv : g_vCalls) {
      const VCall& c = kv.second;
      if (c.seen + 600 < g_frame) continue;  // not drawn lately
      ++n;
      if (!c.runs) ++untested;
      minRuns = (std::min)(minRuns, c.runs);
      char b[96];
      snprintf(b, sizeof b, "%s%d/%d %llu runs %llu items %llu empty%s%s", calls.empty() ? "" : "; ", kv.first.first,
               c.ord, static_cast<unsigned long long>(c.runs), static_cast<unsigned long long>(c.items),
               static_cast<unsigned long long>(c.empty), c.notCompared ? " NOT COMPARED" : "",
               c.unexplained ? " DIFFERENCE" : "");
      if (calls.size() < 1500) calls += b;
    }
    Log("terrain rec verify calls block=%d: %zu calls drawn (shading/call), %zu never verified with items (NOT "
        "TESTED), fewest runs %llu; empty runs (nothing replayed, not counted) %llu; effect state after A vs B: %llu "
        "words compared, %llu differ; per call (session): %s",
        g_block, n, untested, static_cast<unsigned long long>(minRuns == ~0ull ? 0 : minRuns),
        static_cast<unsigned long long>(g_v.emptyRuns), static_cast<unsigned long long>(g_v.stateCompared),
        static_cast<unsigned long long>(g_v.stateDiff), calls.c_str());
  }
  for (const GapNote& n : g_gapNotes) {
    std::string comps;
    for (int k = 0; k < kComps; ++k)
      if (n.comps & (1 << k)) comps += std::string(comps.empty() ? "" : ",") + kCompName[k];
    std::string ia;
    for (int q = 0; q < kIaSubs; ++q)
      if (n.iaMask & (1 << q)) ia += std::string(ia.empty() ? " (ia: " : ", ") + kIaSubName[q];
    if (!ia.empty()) ia += ")";
    std::string ar;
    if (n.comps & (1 << kCArgs))
      for (int q = 0; q < 7; ++q)
        if (n.argsWas[q] != n.argsNow[q]) {
          char b[128];
          snprintf(b, sizeof b, "%s%s 0x%llx -> 0x%llx", ar.empty() ? " (args: " : ", ", kArgName[q],
                   static_cast<unsigned long long>(n.argsWas[q]), static_cast<unsigned long long>(n.argsNow[q]));
          ar += b;
        }
    if (!ar.empty()) ia += ar + ")";
    Log("  terrain rec observe gap: shading %d view %d apply %d %s %p item %p: %s%s", n.shading, n.view, n.apply,
        n.inst ? "Instancer2" : "mat", n.mat, n.item, comps.c_str(), ia.c_str());
  }
}

void ResetWindow() {
  g_c = Counters{};
  g_r = ReplayCounters{};
  g_v = VerifyCounters{};
  g_cooled = 0;
  g_tm = TimeCounters{};
  g_planBuilds = 0;
  g_frameWorkUs.clear();
  g_expired = 0;
  g_terrUs[0].clear(), g_terrUs[1].clear(), g_altWin[0].clear(), g_altWin[1].clear();
  g_itemCallsOn = 0;
  g_sent = SentCounters{};
  memset(g_passCbMiss, 0, sizeof(g_passCbMiss));
  g_passCbFills = 0;
  g_pvMiss.clear();
  g_gapNotes.clear();
  g_tWin = GetTickCount64();
}

// Worker: once per pass of the worker loop.
// The deferred contexts, made on the calling (engine) thread while no hook runs. Returns true once both are there.
bool PrepareOffFrame() {
  const bool needInl = !g_inl.ready && !g_inl.failed;
  const bool needW = !g_w.thread && !g_workerTried && !g_workerOff.load();
  if (!g_ctx || (!needInl && !needW)) return g_inl.ready;
  if (!Quiesce()) {
    g_on = true;
    return false;
  }
  const bool inl = EnsureInline(static_cast<ID3D11DeviceContext*>(g_ctx));
  EnsureWorker();
  g_on = true;
  Log("terrain rec replay: deferred contexts made on the engine thread (inline %s, worker %s)", inl ? "ok" : "failed",
      g_w.thread ? "ok" : "not started");
  return inl;
}
void Tick(const Keys& k) {
  const int st = g_state.load();
  g_replay = k.replay;
  g_observe = k.observe;
  g_verify = k.verify;
  g_verifyMs = (std::max)(0, k.verifySec) * 1000;
  g_alternate = k.alternate;
  if (!k.observe && !k.replay) {
    if (st == 1) {
      if (!Quiesce()) {
        g_on = true;
        return;
      }
      UnhookAll();
      Report((GetTickCount64() - g_tWin) / 1000.0);
      g_recs.clear();
      StopWorker();
      g_planCur.clear(), g_planNext.clear();
      g_refused.clear();
      g_plans.clear();
      g_items.clear();  // packets released (their D3D references)
      ReleaseInline();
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
    Log("terrain rec observe: on (block %d)%s; payload built %s %s, link stamp %08x", k.block,
        k.replay ? ", REPLAY on (developer, bench-only stage)" : "", __DATE__, __TIME__, LinkStamp());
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
  if (k.replay) PrepareOffFrame();
}

void Shutdown() {
  Quiesce();
  UnhookAll();
  StopWorker();
  g_planCur.clear(), g_planNext.clear();
  g_refused.clear();
  g_plans.clear();
  g_items.clear();
  ReleaseInline();
  g_replay = false;
  g_state = 0;
}

}  // namespace trec
