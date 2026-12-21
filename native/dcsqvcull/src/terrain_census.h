// Terrain binder census (terrain recorder feasibility, artifacts\terrain-recorder\FEASIBILITY.md; measure only).
// Developer ini only: [TerrainCensus], a section DCS Control never writes. Default On=0 = nothing installed.
//
//   [TerrainCensus] On=1      one window of Sec seconds (default 30, 5..300) per Block value: hooks in, counted,
//                             hooks out, then the "terrain census" lines. A new Block value with On=1 runs it again.
//   [TerrainCensus] Every=N   frames between sampled pairs (default 30): frames f and f+1 are captured draw by draw.
//   [TerrainCensus] Block=N   the runner's block tag (printed; a change starts a new window).
//
// What DCS does per terrain draw [V 2.9.32, re-read 2026-12-06]: TerrainRenderable::render (edterrainGraphics41
// vtable 0x150ec0 slot 6) runs the view's items; per item the material calls MetaShaderImpl2 (metaShader.dll vtable
// 0xd9cc8) slot 14 setupParams (Instancer2, then up to two drawIndirect) or slot 15 render (MetaMaterial patches).
// Both walk the shader's binder map (std::map at impl+0x3c8: node +0x40 binder, +0x48 shader sub-item) and call
// every binder's vt[4](binder, impl, shaderSub, item->subItems[i], ctx) [V 0x723a0, 0x71fa0]. Binders write FX
// variables through DX11Shader (dx11backend vtable 0xb43b8) slots 9-36: handle h -> [shader+0xc8] + h*0x50, the
// variable at +0x40 (+0x48 for some resources) [V 0x1f890-0x200c0]. A numeric variable keeps its data pointer at
// +0x08 inside its constant buffer's backing (SConstantBuffer at var+0x48: +0x20 bytes, +0x28 size, +0x5c dirty)
// [V 0x61e30]. FX Apply (SPassBlock slot 13, fx_apply_count.h) then uploads dirty buffers whole and binds state.
//
// While the window runs (render thread only, inside a terrain render call):
//  - per binder class (RTTI name of the binder's vtable): calls, cycles, numeric writes and resource writes;
//  - per numeric write: the (constant buffer, 16-byte register) of the variable's first byte and the binder class
//    that wrote it (writes outside any binder, e.g. Instancer2's own setters, are "material code");
//  - per shader (MetaShaderImpl2): the binder classes in its map, Applies per shading model;
//  - in sampled frame pairs, every terrain Apply: shading model, view ordinal (terrain call of that shading model in
//    the frame), item identity (impl, render item, Apply index in the item), shaders, states, samplers, SRVs and the
//    bytes of every FX constant buffer the pass binds (read after Apply: backing == GPU copy once clean).
// After the window, each draw of frame f is compared with the same item in frame f+1 and with the same item in the
// other views of frame f, register by register:
//  - identical:        nothing changed;
//  - view only:        changed registers / SRV slots hold one value for every draw of the view (DCS's first draw of
//                      the view would give them);
//  - texture swap:     an SRV that is not view-wide changed (streaming; gb_rec's texture table handles these);
//  - needs binder logic: a register that differs between items of the view changed between frames, or between views
//                      for the same item ("view-mixed"), or the shaders / states changed;
//  - unmatched:        the item was not found in the next frame (identity not stable across frames).
// Hooks: TerrainRenderable slot 6, MetaShaderImpl2 slots 14 and 15, DX11Shader slots 9-36 and SPassBlock slot 13
// while the window runs, each refused (logged) when another hook already holds it; binder vtables' slot 4 as they
// are discovered (from the worker, after a 2 s discovery phase). Every read of DCS memory is SEH-guarded; nothing is
// written to DCS memory except the vtable slots. Hooks are restored when the window ends and at Shutdown.
//
// Included once from main.cpp (main/features.inc) after fx_apply_count.h (fxapply::Capture), pass_timing.h
// (ptiming::g_topTid), alloc_slab.h (allocslab::ReadBytes); uses g_quadFrame, Log, HookSlot, UnhookSlot,
// SlotOriginal.
#pragma once

namespace tcen {

constexpr uint32_t kTerrVtRva = 0x150ec0;  // .?AVTerrainRenderable@edtg41@@ (edterrainGraphics41)
constexpr int kTerrSlot = 6;
constexpr uint32_t kImplVtRva = 0xd9cc8;   // .?AVMetaShaderImpl2@render@@ (metaShader)
constexpr int kSetupSlot = 14, kRenderSlot = 15;
constexpr uint32_t kShaderVtRva = 0xb43b8; // .?AVDX11Shader@RenderAPI@@ (dx11backend)
constexpr int kSetFirst = 9, kSetLast = 36, kSetFloat = 23;
constexpr int kBinderSlot = 4;

struct Keys {
  bool on = false;
  int sec = 30;
  int every = 30;
  int block = 0;
};

// ---------------------------------------------------------------------------
// Window state
// ---------------------------------------------------------------------------
std::atomic<bool> g_on{false};        // hooks count (render thread, inside terrain)
std::atomic<int> g_inHook{0};         // render-thread captures in flight (drained before the analysis)
std::atomic<DWORD> g_rt{0};           // the render thread
std::atomic<uint64_t> g_f0{0};        // first frame of the measurement (sampling phase)
std::atomic<int> g_every{30};
std::atomic<bool> g_sampling{false};  // past the discovery phase
std::atomic<bool> g_full{false};      // sample storage cap reached
std::atomic<uint64_t>* g_frameSrc = nullptr;  // g_quadFrame (tests may point elsewhere)

constexpr int kMaxClasses = 62;
constexpr int kMaterialBit = 62;  // writes outside any binder
struct BinderClass {
  std::atomic<void**> vtbl{nullptr};
  std::atomic<void*> orig{nullptr};  // DCS's vt[4], set before the slot is hooked
  std::atomic<bool> hooked{false};
  char name[72] = {};
  uint64_t calls = 0, cycles = 0, numWrites = 0, resWrites = 0;  // render thread
};
BinderClass g_cls[kMaxClasses];
std::atomic<int> g_nCls{0};
std::mutex g_clsMu;  // adding classes (render thread, first sight) and hooking them (worker)

struct ShaderStat {
  uint64_t binderMask = 0;
  int nBinders = 0;
  uint64_t applies[32] = {};
  uint64_t setups = 0, renders = 0, cycles = 0;
  bool walked = false, walkFault = false;
};
std::unordered_map<void*, ShaderStat> g_shaders;  // render thread while on; worker after the drain

struct Totals {
  uint64_t terrCalls[32] = {}, terrCycles[32] = {}, applies[32] = {}, itemCycles[32] = {};
  uint64_t setterNotes = 0, setterUnresolved = 0, captureFaults = 0, walkFaults = 0, binderNoClass = 0;
  uint64_t varsClassified = 0, userCbRefs = 0, cbRefs = 0;
};
Totals g_tot;

// (cb, register) -> owner classes; resource variable -> owner classes
std::unordered_map<uint64_t, uint64_t> g_regOwner;  // key: cb pointer ^ (reg << 48) (cb pointers are < 2^48)
std::unordered_map<void*, uint64_t> g_resOwner;
inline uint64_t RegKey(const void* cb, uint32_t reg) {
  return reinterpret_cast<uint64_t>(cb) ^ (static_cast<uint64_t>(reg & 0xffff) << 48);
}

// ---------------------------------------------------------------------------
// Sample storage (pure data, the analysis' input; the tests fill it by hand)
// ---------------------------------------------------------------------------
struct Draw {
  uint8_t shading = 0, view = 0;
  uint16_t apply = 0;
  void* impl = nullptr;
  void* item = nullptr;
  uint64_t state = 0;  // shaders, blend / depth / raster state, factors, samplers
  uint32_t srvOff = 0, srvN = 0, cbOff = 0, cbN = 0;
};
struct CbRef {
  void* fxcb = nullptr;
  uint32_t blob = 0;
};
struct Frame {
  uint64_t index = 0;
  std::vector<Draw> draws;
  std::vector<void*> srvs;
  std::vector<CbRef> cbs;
};
struct Store {
  std::vector<Frame> frames;
  std::vector<uint8_t> arena;                        // blob bytes
  std::vector<std::pair<uint32_t, uint32_t>> blobs;  // (offset, size)
  std::unordered_multimap<uint64_t, uint32_t> byHash;
  size_t cap = size_t(384) << 20;
  const uint8_t* Bytes(uint32_t b) const { return arena.data() + blobs[b].first; }
  uint32_t Size(uint32_t b) const { return blobs[b].second; }
  // Interns bytes; UINT32_MAX when the cap is reached.
  uint32_t Intern(const uint8_t* p, uint32_t n) {
    uint64_t h = 1469598103934665603ull ^ n;
    for (uint32_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    auto r = byHash.equal_range(h);
    for (auto it = r.first; it != r.second; ++it)
      if (blobs[it->second].second == n && memcmp(arena.data() + blobs[it->second].first, p, n) == 0) return it->second;
    if (arena.size() + n > cap) return UINT32_MAX;
    const uint32_t off = static_cast<uint32_t>(arena.size());
    arena.insert(arena.end(), p, p + n);
    blobs.push_back({off, n});
    const uint32_t id = static_cast<uint32_t>(blobs.size() - 1);
    byHash.emplace(h, id);
    return id;
  }
  size_t Bytes() const {
    size_t b = arena.size();
    for (const Frame& f : frames)
      b += f.draws.size() * sizeof(Draw) + f.srvs.size() * sizeof(void*) + f.cbs.size() * sizeof(CbRef);
    return b;
  }
};
Store g_store;  // render thread while on; worker after the drain

// ---------------------------------------------------------------------------
// Render-thread context
// ---------------------------------------------------------------------------
thread_local int t_depth = 0;     // inside TerrainRenderable::render
thread_local int t_shading = 0, t_view = 0;
thread_local int t_binder = -1;   // class index of the binder running, -1 = none
thread_local void* t_impl = nullptr;
thread_local void* t_item = nullptr;
thread_local int t_apply = 0;
thread_local bool t_sample = false;
thread_local uint64_t t_frame = 0;
uint64_t g_viewFrame = ~0ull;  // render thread
int g_viewCount[32] = {};

inline bool OnRt() {
  return g_on.load(std::memory_order_relaxed) && GetCurrentThreadId() == g_rt.load(std::memory_order_relaxed);
}
inline uint64_t FrameNow() { return g_frameSrc ? g_frameSrc->load(std::memory_order_relaxed) : 0; }
inline bool SampledFrame(uint64_t f) {
  if (!g_sampling.load(std::memory_order_relaxed) || g_full.load(std::memory_order_relaxed)) return false;
  const uint64_t f0 = g_f0.load(std::memory_order_relaxed);
  if (f < f0) return false;
  const uint64_t e = static_cast<uint64_t>((std::max)(2, g_every.load(std::memory_order_relaxed)));
  return (f - f0) % e < 2;
}

// RTTI class name of a vtable (MSVC: vtbl[-1] = complete object locator, its +12 = type descriptor RVA, image base
// from the locator's self RVA at +20).
bool RttiName(void** vtbl, char* out, size_t n) {
  out[0] = 0;
  void* col = nullptr;
  if (!allocslab::ReadBytes(vtbl - 1, &col, sizeof(col)) || !col) return false;
  uint32_t sig = 0, td = 0, self = 0;
  auto* c = static_cast<uint8_t*>(col);
  if (!allocslab::ReadBytes(c, &sig, 4) || !allocslab::ReadBytes(c + 12, &td, 4) ||
      !allocslab::ReadBytes(c + 20, &self, 4) || sig != 1)
    return false;
  uint8_t* base = c - self;
  char buf[96] = {};
  if (!allocslab::ReadBytes(base + td + 16, buf, sizeof(buf) - 1)) return false;
  // ".?AVGeometryBinder@@" -> "GeometryBinder"
  const char* s = buf;
  if (strncmp(s, ".?AV", 4) == 0 || strncmp(s, ".?AU", 4) == 0) s += 4;
  size_t i = 0;
  for (; s[i] && s[i] != '@' && i + 1 < n; ++i) out[i] = s[i];
  out[i] = 0;
  return i > 0;
}

// Class index of a binder vtable; adds it (render thread, first sight). -1 when the table is full.
int ClassOf(void** vt, bool add) {
  const int n = g_nCls.load(std::memory_order_acquire);
  for (int i = 0; i < n; ++i)
    if (g_cls[i].vtbl.load(std::memory_order_relaxed) == vt) return i;
  if (!add) return -1;
  std::lock_guard<std::mutex> lock(g_clsMu);
  const int m = g_nCls.load(std::memory_order_relaxed);
  for (int i = n; i < m; ++i)
    if (g_cls[i].vtbl.load(std::memory_order_relaxed) == vt) return i;
  if (m >= kMaxClasses) return -1;
  BinderClass& c = g_cls[m];
  c.calls = c.cycles = c.numWrites = c.resWrites = 0;
  c.orig = nullptr;
  c.hooked = false;
  if (!RttiName(vt, c.name, sizeof(c.name))) snprintf(c.name, sizeof(c.name), "vt%p", static_cast<void*>(vt));
  c.vtbl.store(vt, std::memory_order_relaxed);
  g_nCls.store(m + 1, std::memory_order_release);
  return m;
}

// The binder map walk, exactly as DCS's loop advances (MSVC tree successor, _Isnil at +0x19) [V 0x723cd-0x7247a].
// Returns the number of binders (at most max), -1 on a fault or an implausible map (a damaged one can hold a cycle: every
// walk has a step limit).
constexpr int kMaxTreeDepth = 64;
int WalkBindersRaw(void* impl, void** out, int max) {
  auto* p = static_cast<uint8_t*>(impl);
  auto* head = *reinterpret_cast<uint8_t**>(p + 0x3c8);
  auto* node = *reinterpret_cast<uint8_t**>(head);
  int n = 0;
  for (int steps = 0; node != head; ++steps) {
    if (steps > 256) return -1;
    if (n < max) out[n] = *reinterpret_cast<void**>(node + 0x40);
    ++n;
    auto* r = *reinterpret_cast<uint8_t**>(node + 0x10);
    if (!r[0x19]) {
      node = r;
      int down = 0;
      for (auto* l = *reinterpret_cast<uint8_t**>(node); !l[0x19]; l = *reinterpret_cast<uint8_t**>(node)) {
        if (++down > kMaxTreeDepth) return -1;
        node = l;
      }
    } else {
      int up = 0;
      auto* par = *reinterpret_cast<uint8_t**>(node + 8);
      while (!par[0x19] && node == *reinterpret_cast<uint8_t**>(par + 0x10)) {
        if (++up > kMaxTreeDepth) return -1;
        node = par;
        par = *reinterpret_cast<uint8_t**>(par + 8);
      }
      node = par;
    }
  }
  return n < max ? n : max;
}
int WalkBinders(void* impl, void** out, int max) {
  __try {
    return WalkBindersRaw(impl, out, max);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}

// First sight of a shader in the window: its binder classes.
void LearnShader(void* impl, ShaderStat& s) {
  s.walked = true;
  void* b[64];
  const int n = WalkBinders(impl, b, 64);
  if (n < 0) {
    s.walkFault = true;
    g_tot.walkFaults++;
    return;
  }
  s.nBinders = n;
  for (int i = 0; i < n; ++i) {
    void** vt = nullptr;
    if (!b[i] || !allocslab::ReadBytes(b[i], &vt, sizeof(vt)) || !vt) continue;
    const int c = ClassOf(vt, true);
    if (c >= 0) s.binderMask |= 1ull << c;
  }
}

// ---------------------------------------------------------------------------
// Hooks
// ---------------------------------------------------------------------------
using TerrFn = void(__fastcall*)(void* self, int shading, void* ctx, uint32_t flags);
using ImplFn = uint64_t(__fastcall*)(void* self, void* item, void* ctx, uint64_t a4);
using BindFn = uint64_t(__fastcall*)(void* b, void* shader, void* sub, void* rsub, void* ctx);
using SetFn = uint64_t(__fastcall*)(void* s, uint64_t h, uint64_t a, uint64_t b, uint64_t c, uint64_t d);
using SetFFn = uint64_t(__fastcall*)(void* s, uint64_t h, float v);
using ApplyFn = uint64_t(__fastcall*)(uint8_t* pass, uint64_t flags, void* ctx, uint64_t rs);

TerrFn g_terrOrig = nullptr;
ImplFn g_setupOrig = nullptr, g_renderOrig = nullptr;
void* g_setOrig[kSetLast + 1] = {};
ApplyFn g_applyOrig = nullptr;

// g_inHook is raised for the whole terrain call before g_on is read (seq_cst): once the worker has set g_on = false and
// seen g_inHook == 0, no hook of ours touches the window's data any more (every other hook writes only inside a terrain
// call, t_depth > 0).
void __fastcall TerrHook(void* self, int shading, void* ctx, uint32_t flags) {
  g_inHook.fetch_add(1);
  if (!OnRt()) {
    g_inHook.fetch_sub(1);
    return g_terrOrig(self, shading, ctx, flags);
  }
  const uint64_t f = FrameNow();
  if (f != g_viewFrame) {
    g_viewFrame = f;
    memset(g_viewCount, 0, sizeof(g_viewCount));
  }
  const int sh = shading & 31;
  const int sDepth = t_depth, sSh = t_shading, sView = t_view, sApply = t_apply;
  void* sImpl = t_impl;
  void* sItem = t_item;
  const bool sSample = t_sample;
  const uint64_t sFrame = t_frame;
  t_shading = sh;
  t_view = g_viewCount[sh]++;
  t_frame = f;
  t_sample = SampledFrame(f);
  t_impl = t_item = nullptr;
  t_apply = 0;
  t_depth = sDepth + 1;
  const uint64_t t0 = __rdtsc();
  g_terrOrig(self, shading, ctx, flags);
  g_tot.terrCalls[sh]++;
  g_tot.terrCycles[sh] += __rdtsc() - t0;
  t_depth = sDepth, t_shading = sSh, t_view = sView, t_apply = sApply, t_impl = sImpl, t_item = sItem;
  t_sample = sSample, t_frame = sFrame;
  g_inHook.fetch_sub(1);
}

void OnItem(void* impl, void* item, bool setup) {
  t_impl = impl;
  t_item = item;
  t_apply = 0;
  ShaderStat& s = g_shaders[impl];
  if (!s.walked) LearnShader(impl, s);
  (setup ? s.setups : s.renders)++;
}

uint64_t __fastcall SetupHook(void* self, void* item, void* ctx, uint64_t a4) {
  if (t_depth <= 0 || !OnRt()) return g_setupOrig(self, item, ctx, a4);
  OnItem(self, item, true);
  const uint64_t t0 = __rdtsc();
  const uint64_t r = g_setupOrig(self, item, ctx, a4);
  const uint64_t dt = __rdtsc() - t0;
  g_shaders[self].cycles += dt;
  g_tot.itemCycles[t_shading] += dt;
  return r;
}
uint64_t __fastcall RenderHook(void* self, void* item, void* ctx, uint64_t pass) {
  if (t_depth <= 0 || !OnRt()) return g_renderOrig(self, item, ctx, pass);
  OnItem(self, item, false);
  const uint64_t t0 = __rdtsc();
  const uint64_t r = g_renderOrig(self, item, ctx, pass);
  const uint64_t dt = __rdtsc() - t0;
  g_shaders[self].cycles += dt;
  g_tot.itemCycles[t_shading] += dt;
  return r;
}

uint64_t __fastcall BinderHook(void* b, void* shader, void* sub, void* rsub, void* ctx) {
  void** vt = *reinterpret_cast<void***>(b);
  const int c = ClassOf(vt, false);
  // Only slots we hooked point here, and a class is registered before its slot is hooked.
  auto orig = reinterpret_cast<BindFn>(c >= 0 ? g_cls[c].orig.load(std::memory_order_acquire) : nullptr);
  if (!orig) {
    g_tot.binderNoClass++;
    return 0;  // unreachable by construction
  }
  if (t_depth <= 0 || !OnRt()) return orig(b, shader, sub, rsub, ctx);
  const int prev = t_binder;
  t_binder = c;
  const uint64_t t0 = __rdtsc();
  const uint64_t r = orig(b, shader, sub, rsub, ctx);
  g_cls[c].cycles += __rdtsc() - t0;
  g_cls[c].calls++;
  t_binder = prev;
  return r;
}

// A variable's kind, classified once per window: the first classification may read through a pointer that is not a
// constant buffer (a resource variable's +0x48 is something else) and fault; an SEH fault is slow under DCS's handlers
// (live 2026-12-06: ~1 ms per TerrainNoiseBinder call when it was read on every write), so it happens once per variable.
struct VarInfo {
  bool ok = false, numeric = false;
  void* cb = nullptr;
  uint32_t reg = 0;
};
std::unordered_map<uint8_t*, VarInfo> g_vars;  // render thread while on
VarInfo Classify(uint8_t* var) {
  VarInfo v;
  uint8_t* data = nullptr;
  uint8_t* cb = nullptr;
  if (!allocslab::ReadBytes(var + 8, &data, sizeof(data))) return v;
  v.ok = true;
  if (allocslab::ReadBytes(var + 0x48, &cb, sizeof(cb)) && cb && (reinterpret_cast<uintptr_t>(cb) & 7) == 0) {
    uint8_t* backing = nullptr;
    uint32_t size = 0;
    if (allocslab::ReadBytes(cb + 0x20, &backing, sizeof(backing)) && allocslab::ReadBytes(cb + 0x28, &size, 4) &&
        backing && size && size <= (64u << 10) && data >= backing && data < backing + size) {
      v.numeric = true;
      v.cb = cb;
      v.reg = static_cast<uint32_t>((data - backing) / 16);
    }
  }
  return v;
}
// A setter's variable(s): numeric -> (cb, register) owner, else a resource variable owner.
void NoteVar(uint8_t* var, uint64_t bit, bool& any) {
  if (!var) return;
  auto it = g_vars.find(var);
  if (it == g_vars.end()) {
    it = g_vars.emplace(var, Classify(var)).first;
    g_tot.varsClassified++;
  }
  const VarInfo& v = it->second;
  if (!v.ok) return;
  any = true;
  if (v.numeric) {
    g_regOwner[RegKey(v.cb, v.reg)] |= bit;
    if (t_binder >= 0) g_cls[t_binder].numWrites++;
  } else {
    g_resOwner[var] |= bit;
    if (t_binder >= 0) g_cls[t_binder].resWrites++;
  }
}
void NoteSet(void* shader, uint64_t h) {
  g_tot.setterNotes++;
  uint8_t* table = nullptr;
  if (!shader || h > 0xffff ||
      !allocslab::ReadBytes(static_cast<uint8_t*>(shader) + 0xc8, &table, sizeof(table)) || !table) {
    g_tot.setterUnresolved++;
    return;
  }
  uint8_t* vars[2] = {};
  if (!allocslab::ReadBytes(table + h * 0x50 + 0x40, vars, sizeof(vars))) {
    g_tot.setterUnresolved++;
    return;
  }
  const uint64_t bit = 1ull << (t_binder >= 0 ? t_binder : kMaterialBit);
  bool any = false;
  NoteVar(vars[0], bit, any);
  NoteVar(vars[1], bit, any);
  if (!any) g_tot.setterUnresolved++;
}

template <int S>
uint64_t __fastcall SetHook(void* s, uint64_t h, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
  if (t_depth > 0 && OnRt()) NoteSet(s, h);
  return reinterpret_cast<SetFn>(g_setOrig[S])(s, h, a, b, c, d);
}
uint64_t __fastcall SetFloatHook(void* s, uint64_t h, float v) {
  if (t_depth > 0 && OnRt()) NoteSet(s, h);
  return reinterpret_cast<SetFFn>(g_setOrig[kSetFloat])(s, h, v);
}
template <int... I>
std::array<void*, sizeof...(I)> SetHooks(std::integer_sequence<int, I...>) {
  return {{(I + kSetFirst == kSetFloat ? reinterpret_cast<void*>(&SetFloatHook)
                                       : reinterpret_cast<void*>(&SetHook<I + kSetFirst>))...}};
}
const std::array<void*, kSetLast - kSetFirst + 1> kSetHooks =
    SetHooks(std::make_integer_sequence<int, kSetLast - kSetFirst + 1>{});

// One terrain Apply of a sampled frame: state, SRVs and the FX constant buffers' bytes (after Apply).
fxapply::PassState g_ps;  // render thread
struct CbSeen {
  void* fxcb;
  const uint8_t* bytes;
  uint32_t size;
  bool user;  // flag 0x80: user-managed (DCS binds its own buffer; the backing bytes are not what the GPU reads)
  int stage, slot;  // fxapply stage index, register
};
int ReadCbs(uint8_t* pass, CbSeen* out, int max) {
  int n = 0;
  for (int s = 0; s < fxapply::kStages; ++s) {
    auto* blk = *reinterpret_cast<uint8_t**>(pass + fxapply::kStageOff[s]);
    if (!blk) continue;
    const uint32_t nDeps = *reinterpret_cast<uint32_t*>(blk + 0x20);
    auto* deps = *reinterpret_cast<uint8_t**>(blk + 0x28);
    for (uint32_t d = 0; d < nDeps && d < 32; ++d) {
      const uint8_t* dep = deps + d * 0x20;
      const uint32_t cnt = *reinterpret_cast<const uint32_t*>(dep + 4);
      void* const* fx = *reinterpret_cast<void* const* const*>(dep + 8);
      for (uint32_t i = 0; i < cnt && i < 16 && n < max; ++i) {
        auto* cb = static_cast<uint8_t*>(fx[i]);
        if (!cb) continue;
        out[n].fxcb = cb;
        out[n].bytes = *reinterpret_cast<uint8_t**>(cb + 0x20);
        out[n].size = *reinterpret_cast<uint32_t*>(cb + 0x28);
        out[n].user = (cb[0x5c] & 0x80) != 0;
        out[n].stage = s, out[n].slot = static_cast<int>(*reinterpret_cast<const uint32_t*>(dep) + i);
        ++n;
      }
    }
  }
  return n;
}
int ReadCbsGuarded(uint8_t* pass, CbSeen* out, int max) {
  __try {
    return ReadCbs(pass, out, max);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}
bool CopyGuarded(uint8_t* dst, const uint8_t* src, uint32_t n) {
  __try {
    memcpy(dst, src, n);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

uint64_t StateHash(const fxapply::PassState& p) {
  uint64_t h = 1469598103934665603ull;
  auto mix = [&h](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
  mix(reinterpret_cast<uintptr_t>(p.blend));
  uint64_t bf[2];
  memcpy(bf, p.blendFactor, sizeof(bf));
  mix(bf[0]), mix(bf[1]), mix(p.sampleMask);
  mix(reinterpret_cast<uintptr_t>(p.depth)), mix(p.stencilRef), mix(reinterpret_cast<uintptr_t>(p.raster));
  for (int s = 0; s < fxapply::kStages; ++s) {
    const fxapply::StageState& st = p.st[s];
    mix(reinterpret_cast<uintptr_t>(st.shader));
    mix(st.nSamp);
    for (uint32_t i = 0; i < st.nSamp && i < static_cast<uint32_t>(fxapply::kMaxSamp); ++i)
      mix(reinterpret_cast<uintptr_t>(st.samp[i]));
  }
  return h;
}

void CaptureDraw(uint8_t* pass, uint64_t rs) {
  Store& S = g_store;
  if (S.frames.empty() || S.frames.back().index != t_frame) {
    S.frames.emplace_back();
    S.frames.back().index = t_frame;
  }
  Frame& F = S.frames.back();
  if (!fxapply::CaptureGuarded(pass, static_cast<uint32_t>(rs), g_ps)) {
    g_tot.captureFaults++;
    return;
  }
  CbSeen cbs[48];
  const int nc = ReadCbsGuarded(pass, cbs, 48);
  if (nc < 0) {
    g_tot.captureFaults++;
    return;
  }
  Draw d;
  d.shading = static_cast<uint8_t>(t_shading);
  d.view = static_cast<uint8_t>(t_view < 255 ? t_view : 255);
  d.apply = static_cast<uint16_t>(t_apply < 65535 ? t_apply : 65535);
  d.impl = t_impl;
  d.item = t_item;
  d.state = StateHash(g_ps);
  d.srvOff = static_cast<uint32_t>(F.srvs.size());
  for (int s = 0; s < fxapply::kStages; ++s) {
    const fxapply::StageState& st = g_ps.st[s];
    if (!st.block) continue;
    F.srvs.push_back(reinterpret_cast<void*>(static_cast<uintptr_t>(0x5ead0000u + s)));  // stage marker
    for (uint32_t i = 0; i < st.nSrv && i < static_cast<uint32_t>(fxapply::kMaxSrv); ++i) F.srvs.push_back(st.srv[i]);
  }
  d.srvN = static_cast<uint32_t>(F.srvs.size()) - d.srvOff;
  d.cbOff = static_cast<uint32_t>(F.cbs.size());
  static std::vector<uint8_t> tmp;
  for (int i = 0; i < nc; ++i) {
    CbRef r;
    r.fxcb = cbs[i].fxcb;
    r.blob = UINT32_MAX;  // user-managed buffers: not compared (their content is DCS's own buffer, bound as is)
    g_tot.cbRefs++;
    if (cbs[i].user) g_tot.userCbRefs++;
    if (!cbs[i].user && cbs[i].bytes && cbs[i].size && cbs[i].size <= (64u << 10)) {
      tmp.resize(cbs[i].size);
      if (CopyGuarded(tmp.data(), cbs[i].bytes, cbs[i].size)) r.blob = S.Intern(tmp.data(), cbs[i].size);
      if (r.blob == UINT32_MAX) g_full = true;
    }
    F.cbs.push_back(r);
  }
  d.cbN = static_cast<uint32_t>(F.cbs.size()) - d.cbOff;
  F.draws.push_back(d);
  if (S.Bytes() > S.cap) g_full = true;
}

uint64_t __fastcall ApplyHook(uint8_t* pass, uint64_t flags, void* ctx, uint64_t rs) {
  const uint64_t r = g_applyOrig(pass, flags, ctx, rs);
  if (t_depth > 0 && OnRt()) {
    g_tot.applies[t_shading]++;
    if (t_impl) g_shaders[t_impl].applies[t_shading]++;
    if (t_sample) CaptureDraw(pass, rs);
    t_apply++;
  }
  return r;
}

// ---------------------------------------------------------------------------
// Analysis (pure: Store + per-class names in, counts out; the tests call it on hand-built stores)
// ---------------------------------------------------------------------------
enum Verdict : int { kIdentical, kViewOnly, kTexSwap, kLogic, kUnmatched, kVerdicts };
const char* const kVerdictName[kVerdicts] = {"identical", "view only", "texture swap", "needs binder logic",
                                             "unmatched"};
enum LogicWhy : int { kWhyItemFrame, kWhyViewMixed, kWhyState, kWhyCbLayout, kWhys };
const char* const kWhyName[kWhys] = {"item regs changed between frames", "view-mixed regs", "shaders/states changed",
                                     "constant buffers changed"};

struct CbClass {
  uint32_t size = 0;
  uint64_t draws = 0;
  std::vector<uint8_t> itemVar, viewVar, mixed;  // per register: varies between items of a view; changes between
                                                 // frames / views uniformly; changes non-uniformly
};
struct ShadingResult {
  uint64_t draws = 0, frames = 0;
  uint64_t v[kVerdicts] = {};
  uint64_t why[kWhys] = {};
  uint64_t multiView = 0;  // draws whose item was seen in another view of the frame
  std::map<void*, CbClass> cbs;
};
struct Result {
  uint64_t pairs = 0;
  std::map<int, ShadingResult> shading;
};

struct DrawKey {
  int shading, view, apply;
  void *impl, *item;
  bool operator==(const DrawKey& o) const {
    return shading == o.shading && view == o.view && apply == o.apply && impl == o.impl && item == o.item;
  }
};
struct DrawKeyHash {
  size_t operator()(const DrawKey& k) const {
    uint64_t h = reinterpret_cast<uintptr_t>(k.impl) * 0x9e3779b97f4a7c15ull;
    h ^= reinterpret_cast<uintptr_t>(k.item) + 0x632be59bd9b4e019ull + (h << 6) + (h >> 2);
    h ^= static_cast<uint64_t>(k.shading) << 40 ^ static_cast<uint64_t>(k.view) << 32 ^ static_cast<uint64_t>(k.apply);
    return static_cast<size_t>(h);
  }
};

// Per frame: for each (shading, view, fxcb), whether each register holds one value for every draw of the view; for
// each (shading, view, impl, SRV position), whether the SRV is the same for every draw of the shader in the view.
struct Uniformity {
  struct Regs {
    std::vector<const uint8_t*> first;
    std::vector<uint8_t> nonUni;
  };
  std::map<std::tuple<int, int, void*>, Regs> cb;
  std::map<std::tuple<int, int, void*, uint32_t>, std::pair<void*, bool>> srv;  // first value, non-uniform
};
inline uint32_t RegBytes(uint32_t size, uint32_t r) { return (std::min)(16u, size - r * 16); }

void BuildUniformity(const Store& S, const Frame& F, Uniformity& U) {
  for (const Draw& d : F.draws) {
    for (uint32_t i = 0; i < d.cbN; ++i) {
      const CbRef& c = F.cbs[d.cbOff + i];
      if (c.blob == UINT32_MAX) continue;
      const uint32_t size = S.Size(c.blob);
      const uint8_t* b = S.Bytes(c.blob);
      Uniformity::Regs& R = U.cb[{d.shading, d.view, c.fxcb}];
      const uint32_t nr = (size + 15) / 16;
      if (R.first.empty()) {
        R.first.resize(nr);
        R.nonUni.assign(nr, 0);
        for (uint32_t r = 0; r < nr; ++r) R.first[r] = b + r * 16;
        continue;
      }
      for (uint32_t r = 0; r < nr && r < R.first.size(); ++r)
        if (!R.nonUni[r] && memcmp(R.first[r], b + r * 16, RegBytes(size, r)) != 0) R.nonUni[r] = 1;
    }
    for (uint32_t i = 0; i < d.srvN; ++i) {
      void* v = F.srvs[d.srvOff + i];
      auto it = U.srv.find({d.shading, d.view, d.impl, i});
      if (it == U.srv.end())
        U.srv[{d.shading, d.view, d.impl, i}] = {v, false};
      else if (it->second.first != v)
        it->second.second = true;
    }
  }
}
bool RegUniform(const Uniformity& U, int sh, int view, void* cb, uint32_t r) {
  auto it = U.cb.find({sh, view, cb});
  return it != U.cb.end() && r < it->second.nonUni.size() && !it->second.nonUni[r];
}
bool SrvUniform(const Uniformity& U, int sh, int view, void* impl, uint32_t i) {
  auto it = U.srv.find({sh, view, impl, i});
  return it != U.srv.end() && !it->second.second;
}

void Analyze(const Store& S, Result& out) {
  out = Result{};
  // register classes per (shading, cb) and the uniformity of every frame
  std::vector<Uniformity> uni(S.frames.size());
  for (size_t fi = 0; fi < S.frames.size(); ++fi) {
    const Frame& F = S.frames[fi];
    BuildUniformity(S, F, uni[fi]);
    for (auto& kv : uni[fi].cb) {
      ShadingResult& SR = out.shading[std::get<0>(kv.first)];
      CbClass& C = SR.cbs[std::get<2>(kv.first)];
      if (C.itemVar.size() < kv.second.nonUni.size()) {
        C.itemVar.resize(kv.second.nonUni.size(), 0);
        C.viewVar.resize(kv.second.nonUni.size(), 0);
        C.mixed.resize(kv.second.nonUni.size(), 0);
      }
      for (size_t r = 0; r < kv.second.nonUni.size(); ++r) C.itemVar[r] |= kv.second.nonUni[r];
    }
  }
  for (size_t fi = 0; fi + 1 < S.frames.size(); ++fi) {
    const Frame& A = S.frames[fi];
    const Frame& B = S.frames[fi + 1];
    if (B.index != A.index + 1) continue;
    out.pairs++;
    const Uniformity& UA = uni[fi];
    const Uniformity& UB = uni[fi + 1];
    std::unordered_map<DrawKey, uint32_t, DrawKeyHash> idxB;
    idxB.reserve(B.draws.size() * 2);
    for (uint32_t j = 0; j < B.draws.size(); ++j) {
      const Draw& d = B.draws[j];
      idxB.emplace(DrawKey{d.shading, d.view, d.apply, d.impl, d.item}, j);
    }
    // same item in other views of frame A: the first draw seen per (shading, apply, impl, item)
    std::unordered_map<DrawKey, uint32_t, DrawKeyHash> firstView;
    for (uint32_t j = 0; j < A.draws.size(); ++j) {
      const Draw& d = A.draws[j];
      firstView.emplace(DrawKey{d.shading, -1, d.apply, d.impl, d.item}, j);
    }
    std::set<int> seenShading;
    for (uint32_t j = 0; j < A.draws.size(); ++j) {
      const Draw& a = A.draws[j];
      ShadingResult& SR = out.shading[a.shading];
      if (seenShading.insert(a.shading).second) SR.frames++;
      SR.draws++;
      for (uint32_t i = 0; i < a.cbN; ++i) SR.cbs[A.cbs[a.cbOff + i].fxcb].draws++;
      bool logic = false, tex = false, view = false;
      bool why[kWhys] = {};
      // cross-view: registers that differ from the item's draw in another view must be view-wide in both views
      auto fv = firstView.find(DrawKey{a.shading, -1, a.apply, a.impl, a.item});
      if (fv != firstView.end() && fv->second != j) {
        const Draw& o = A.draws[fv->second];
        SR.multiView++;
        if (o.cbN == a.cbN) {
          for (uint32_t i = 0; i < a.cbN; ++i) {
            const CbRef& ca = A.cbs[a.cbOff + i];
            const CbRef& co = A.cbs[o.cbOff + i];
            if (ca.fxcb != co.fxcb || ca.blob == co.blob || ca.blob == UINT32_MAX || co.blob == UINT32_MAX) continue;
            const uint32_t size = (std::min)(S.Size(ca.blob), S.Size(co.blob));
            CbClass& C = SR.cbs[ca.fxcb];
            for (uint32_t r = 0; r * 16 < size; ++r) {
              if (memcmp(S.Bytes(ca.blob) + r * 16, S.Bytes(co.blob) + r * 16, RegBytes(size, r)) == 0) continue;
              const bool u = RegUniform(UA, a.shading, a.view, ca.fxcb, r) && RegUniform(UA, o.shading, o.view, ca.fxcb, r);
              if (r < C.mixed.size()) (u ? C.viewVar : C.mixed)[r] = 1;
              if (!u) why[kWhyViewMixed] = logic = true;
            }
          }
        }
      }
      auto it = idxB.find(DrawKey{a.shading, a.view, a.apply, a.impl, a.item});
      if (it == idxB.end()) {
        SR.v[kUnmatched]++;
        continue;
      }
      const Draw& b = B.draws[it->second];
      if (a.state != b.state) why[kWhyState] = logic = true;
      if (a.cbN != b.cbN) {
        why[kWhyCbLayout] = logic = true;
      } else {
        for (uint32_t i = 0; i < a.cbN; ++i) {
          const CbRef& ca = A.cbs[a.cbOff + i];
          const CbRef& cb = B.cbs[b.cbOff + i];
          if (ca.fxcb != cb.fxcb) {
            why[kWhyCbLayout] = logic = true;
            continue;
          }
          if (ca.blob == cb.blob) continue;
          if (ca.blob == UINT32_MAX || cb.blob == UINT32_MAX || S.Size(ca.blob) != S.Size(cb.blob)) {
            why[kWhyCbLayout] = logic = true;
            continue;
          }
          const uint32_t size = S.Size(ca.blob);
          CbClass& C = SR.cbs[ca.fxcb];
          for (uint32_t r = 0; r * 16 < size; ++r) {
            if (memcmp(S.Bytes(ca.blob) + r * 16, S.Bytes(cb.blob) + r * 16, RegBytes(size, r)) == 0) continue;
            const bool u = RegUniform(UA, a.shading, a.view, ca.fxcb, r) && RegUniform(UB, b.shading, b.view, ca.fxcb, r);
            if (r < C.mixed.size()) (u ? C.viewVar : C.mixed)[r] = 1;
            if (u)
              view = true;
            else
              why[kWhyItemFrame] = logic = true;
          }
        }
      }
      if (a.srvN != b.srvN) {
        why[kWhyState] = logic = true;
      } else {
        for (uint32_t i = 0; i < a.srvN; ++i) {
          if (A.srvs[a.srvOff + i] == B.srvs[b.srvOff + i]) continue;
          if (SrvUniform(UA, a.shading, a.view, a.impl, i) && SrvUniform(UB, b.shading, b.view, b.impl, i))
            view = true;
          else
            tex = true;
        }
      }
      if (logic) {
        SR.v[kLogic]++;
        for (int w = 0; w < kWhys; ++w)
          if (why[w]) SR.why[w]++;
      } else if (tex) {
        SR.v[kTexSwap]++;
      } else if (view) {
        SR.v[kViewOnly]++;
      } else {
        SR.v[kIdentical]++;
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Install / window (worker thread)
// ---------------------------------------------------------------------------
struct SlotHook {
  void** slot = nullptr;
  void* orig = nullptr;
  bool on = false;
};
SlotHook g_hTerr, g_hSetup, g_hRender, g_hApply, g_hSet[kSetLast + 1];
std::atomic<int> g_state{0};  // 0 idle, 1 discovery, 2 measuring, 3 done (this block), -1 refused
int g_doneBlock = INT_MIN;
uint64_t g_tStart = 0, g_tMeasure = 0;  // GetTickCount64
uint64_t g_frameStart = 0, g_frameMeasure = 0;
int g_sec = 30, g_block = 0;
bool g_testNoVtableChecks = false;  // tests: fake modules

bool Hook1(SlotHook& h, void** slot, void* hook, const char* what) {
  h.slot = slot;
  h.orig = SlotOriginal(slot);
  if (*slot != h.orig) {
    Log("terrain census: %s is hooked by another part; not hooked", what);
    return false;
  }
  if (!HookSlot(slot, hook, nullptr)) {
    Log("terrain census: could not hook %s", what);
    return false;
  }
  h.on = true;
  return true;
}
void Unhook1(SlotHook& h) {
  if (!h.on) return;
  if (*h.slot == h.orig) {  // someone restored it already
    h.on = false;
    return;
  }
  UnhookSlot(h.slot, h.orig);
  h.on = false;
}

void UnhookAll() {
  Unhook1(g_hTerr);
  Unhook1(g_hSetup);
  Unhook1(g_hRender);
  Unhook1(g_hApply);
  for (int s = kSetFirst; s <= kSetLast; ++s) Unhook1(g_hSet[s]);
  std::lock_guard<std::mutex> lock(g_clsMu);
  const int n = g_nCls.load();
  for (int i = 0; i < n; ++i) {
    BinderClass& c = g_cls[i];
    if (!c.hooked.load()) continue;
    void** slot = &c.vtbl.load()[kBinderSlot];
    if (*slot == reinterpret_cast<void*>(&BinderHook)) UnhookSlot(slot, c.orig.load());
    c.hooked = false;  // the class entry (and its orig) stays: a call already inside BinderHook still finds it
  }
}

// Hooks binder classes discovered since the last call (worker).
int HookNewBinders() {
  std::lock_guard<std::mutex> lock(g_clsMu);
  int added = 0;
  const int n = g_nCls.load();
  for (int i = 0; i < n; ++i) {
    BinderClass& c = g_cls[i];
    if (c.hooked.load()) continue;
    void** slot = &c.vtbl.load()[kBinderSlot];
    void* orig = SlotOriginal(slot);
    if (*slot == reinterpret_cast<void*>(&BinderHook)) {  // still ours from an earlier window
      c.hooked = true;
      continue;
    }
    if (*slot != orig) {
      Log("terrain census: binder %s vt[4] is hooked by another part; its writes count as material code", c.name);
      c.hooked = true;  // never retried
      continue;
    }
    c.orig.store(orig, std::memory_order_release);
    if (HookSlot(slot, reinterpret_cast<void*>(&BinderHook), nullptr)) ++added;
    c.hooked = true;
  }
  return added;
}

void ResetData() {
  g_shaders.clear();
  g_tot = Totals{};
  g_regOwner.clear();
  g_resOwner.clear();
  g_vars.clear();
  g_store = Store{};
  g_full = false;
  g_viewFrame = ~0ull;
  const int n = g_nCls.load();
  for (int i = 0; i < n; ++i) g_cls[i].calls = g_cls[i].cycles = g_cls[i].numWrites = g_cls[i].resWrites = 0;
}

bool Install() {
#if !DCSQV_DEV_TERRAIN_REC
  return false;  // build_flags.h: never hooks DCS in this build, whatever the ini says
#else
  auto* etg = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  auto* ms = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"metaShader.dll"));
  auto* dx = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"dx11backend.dll"));
  if (!etg || !ms || !dx) {
    Log("terrain census: DCS's terrain / metashader / dx11 backend modules not loaded; skipped");
    return false;
  }
  auto** terr = reinterpret_cast<void**>(etg + kTerrVtRva);
  auto** impl = reinterpret_cast<void**>(ms + kImplVtRva);
  auto** shader = reinterpret_cast<void**>(dx + kShaderVtRva);
  auto** pass = reinterpret_cast<void**>(dx + fxapply::kPassVtbl);
  if (!allocslab::RttiIs(etg, terr, ".?AVTerrainRenderable@edtg41@@") ||
      !allocslab::RttiIs(ms, impl, ".?AVMetaShaderImpl2@render@@") ||
      !allocslab::RttiIs(dx, shader, ".?AVDX11Shader@RenderAPI@@") ||
      !allocslab::RttiIs(dx, pass, ".?AUSPassBlock@D3DX11Effects@@")) {
    Log("terrain census: a vtable does not match this DCS build (analysed: 2.9.32); skipped");
    return false;
  }
  g_terrOrig = reinterpret_cast<TerrFn>(SlotOriginal(&terr[kTerrSlot]));
  g_setupOrig = reinterpret_cast<ImplFn>(SlotOriginal(&impl[kSetupSlot]));
  g_renderOrig = reinterpret_cast<ImplFn>(SlotOriginal(&impl[kRenderSlot]));
  g_applyOrig = reinterpret_cast<ApplyFn>(SlotOriginal(&pass[fxapply::kSlot]));
  for (int s = kSetFirst; s <= kSetLast; ++s) g_setOrig[s] = SlotOriginal(&shader[s]);
  if (!Hook1(g_hTerr, &terr[kTerrSlot], reinterpret_cast<void*>(&TerrHook), "TerrainRenderable::render") ||
      !Hook1(g_hApply, &pass[fxapply::kSlot], reinterpret_cast<void*>(&ApplyHook), "the FX pass Apply")) {
    UnhookAll();
    return false;
  }
  Hook1(g_hSetup, &impl[kSetupSlot], reinterpret_cast<void*>(&SetupHook), "MetaShaderImpl2::setupParams");
  Hook1(g_hRender, &impl[kRenderSlot], reinterpret_cast<void*>(&RenderHook), "MetaShaderImpl2::render");
  int setters = 0;
  for (int s = kSetFirst; s <= kSetLast; ++s) {
    char what[48];
    snprintf(what, sizeof(what), "DX11Shader slot %d", s);
    if (Hook1(g_hSet[s], &shader[s], kSetHooks[s - kSetFirst], what)) ++setters;
  }
  Log("terrain census: hooks in (terrain render, Apply, setupParams %d, render %d, %d of %d DX11Shader setters)",
      g_hSetup.on ? 1 : 0, g_hRender.on ? 1 : 0, setters, kSetLast - kSetFirst + 1);
  return true;
#endif
}

void Report(double tscHz);

// Worker: hooks stop touching the window's data (see TerrHook). False when a terrain call did not end in time.
bool Quiesce() {
  g_on = false;
  for (int i = 0; i < 500; ++i) {
    if (g_inHook.load() == 0) return true;
    Sleep(1);
  }
  return g_inHook.load() == 0;
}

// Worker: once per pass of the worker loop.
void Tick(const Keys& k, double tscHz) {
  const int st = g_state.load();
  if (st == 1 || st == 2) {
    const uint64_t now = GetTickCount64();
    if (st == 1 && now - g_tStart >= 2000) {  // discovery done: binders hooked, sampling starts
      if (!Quiesce()) {
        g_on = true;  // retried at the next tick
        return;
      }
      const int added = HookNewBinders();
      g_tMeasure = now;
      g_frameMeasure = FrameNow();
      ResetData();
      g_f0 = g_frameMeasure + 2;
      g_sampling = true;
      g_state = 2;
      g_on = true;
      Log("terrain census block=%d: %d binder classes hooked after discovery; measuring %d s", g_block, added, g_sec);
      return;
    }
    if (st == 2) {
      HookNewBinders();  // late classes (attributed from now on)
      if (now - g_tMeasure >= static_cast<uint64_t>(g_sec) * 1000 || !k.on) {
        g_sampling = false;
        if (!Quiesce()) {
          g_on = true;  // retried at the next tick
          return;
        }
        UnhookAll();
        Report(tscHz);
        g_state = 3;
      }
    }
    return;
  }
  if (!k.on) {
    if (st == 3) g_state = 0;
    return;
  }
  if (st == 3 && k.block == g_doneBlock) return;
  if (st == -1 && k.block == g_doneBlock) return;
  // start a window
  g_doneBlock = k.block;
  g_block = k.block;
  g_sec = (std::max)(5, (std::min)(300, k.sec));
  g_every = (std::max)(2, (std::min)(1000, k.every));
  g_frameSrc = &g_quadFrame;
  const DWORD rt = ptiming::g_topTid.load();
  if (!rt) {
    Log("terrain census: render thread not known yet; skipped (block %d)", k.block);
    g_state = -1;
    return;
  }
  g_rt = rt;
  ResetData();
  if (!Install()) {
    g_state = -1;
    return;
  }
  g_tStart = GetTickCount64();
  g_frameStart = FrameNow();
  g_sampling = false;
  g_on = true;
  g_state = 1;
}

void Shutdown() {
  g_sampling = false;
  Quiesce();
  UnhookAll();
  if (g_state.load() == 1 || g_state.load() == 2) g_state = 0;
}

// ---------------------------------------------------------------------------
// Report
// ---------------------------------------------------------------------------
const char* ShadingName(int s, char* buf, size_t n) {
  if (s == 0) return "gbuffer";
  if (s == 4) return "flat";
  snprintf(buf, n, "shading %d", s);
  return buf;
}
std::string OwnerNames(uint64_t mask) {
  std::string s;
  const int n = g_nCls.load();
  for (int i = 0; i < 64; ++i) {
    if (!(mask & (1ull << i))) continue;
    if (!s.empty()) s += ",";
    s += i == kMaterialBit ? "material code" : (i < n ? g_cls[i].name : "?");
  }
  return s.empty() ? "none seen" : s;
}

void Report(double tscHz) {
  const double frames = static_cast<double>(FrameNow() - g_frameMeasure);
  const double f = frames > 0 ? frames : 1;
  const double ms = tscHz > 0 ? 1000.0 / tscHz / f : 0;
  char nb[24];
  // totals per shading model
  {
    std::string line;
    char b[200];
    for (int s = 0; s < 32; ++s) {
      if (!g_tot.terrCalls[s]) continue;
      snprintf(b, sizeof(b), " | %s: calls/f %.2f ms/f %.3f items ms/f %.3f applies/f %.1f", ShadingName(s, nb, 24),
               g_tot.terrCalls[s] / f, g_tot.terrCycles[s] * ms, g_tot.itemCycles[s] * ms, g_tot.applies[s] / f);
      line += b;
    }
    Log("terrain census block=%d %.1f s: frames %.0f, sampled frames %zu (%.1f MB)%s; setter notes/f %.0f "
        "(unresolved %.1f%%), variables classified %llu, FX CB refs user-managed %.1f%% (not compared), capture faults %llu, "
        "map walk faults %llu, cap %s%s",
        g_block, (GetTickCount64() - g_tMeasure) / 1000.0, frames, g_store.frames.size(), g_store.Bytes() / 1048576.0,
        line.c_str(), g_tot.setterNotes / f,
        g_tot.setterNotes ? 100.0 * g_tot.setterUnresolved / g_tot.setterNotes : 0.0,
        static_cast<unsigned long long>(g_tot.varsClassified),
        g_tot.cbRefs ? 100.0 * g_tot.userCbRefs / g_tot.cbRefs : 0.0, static_cast<unsigned long long>(g_tot.captureFaults), static_cast<unsigned long long>(g_tot.walkFaults),
        g_full ? "reached" : "not reached", g_tot.binderNoClass ? " BINDER WITHOUT CLASS" : "");
  }
  // binder classes
  {
    const int n = g_nCls.load();
    std::vector<int> ord;
    for (int i = 0; i < n; ++i)
      if (g_cls[i].calls) ord.push_back(i);
    std::sort(ord.begin(), ord.end(), [](int a, int b) { return g_cls[a].cycles > g_cls[b].cycles; });
    std::string line;
    char b[200];
    double total = 0;
    for (int i : ord) {
      total += g_cls[i].cycles * ms;
      snprintf(b, sizeof(b), " | %s calls/f %.0f ms/f %.3f num writes/f %.0f res writes/f %.0f", g_cls[i].name,
               g_cls[i].calls / f, g_cls[i].cycles * ms, g_cls[i].numWrites / f, g_cls[i].resWrites / f);
      line += b;
    }
    Log("terrain census binders block=%d: %zu classes called in terrain (of %d seen), binders ms/f %.3f%s", g_block,
        ord.size(), n, total, line.c_str());
  }
  // shaders per shading model: binder classes and coverage
  for (int sh : {0, 4, 15, 20}) {
    std::vector<std::pair<uint64_t, void*>> ord;
    uint64_t all = 0;
    for (auto& kv : g_shaders)
      if (kv.second.applies[sh]) {
        ord.push_back({kv.second.applies[sh], kv.first});
        all += kv.second.applies[sh];
      }
    if (!all) continue;
    std::sort(ord.begin(), ord.end(), [](auto& a, auto& b) { return a.first > b.first; });
    uint64_t cum = 0, mask = 0, mask90 = 0;
    int n90 = 0;
    std::string line;
    char b[300];
    for (size_t i = 0; i < ord.size(); ++i) {
      const ShaderStat& s = g_shaders[ord[i].second];
      mask |= s.binderMask;
      if (cum < all * 9 / 10) {
        cum += ord[i].first;
        mask90 |= s.binderMask;
        n90 = static_cast<int>(i + 1);
      }
      if (i < 12) {
        snprintf(b, sizeof(b), " | #%zu %p %.1f%% applies/f %.1f binders %d [%s]%s", i + 1, ord[i].second,
                 100.0 * ord[i].first / all, ord[i].first / f, s.nBinders, OwnerNames(s.binderMask).c_str(),
                 s.walkFault ? " WALK FAULT" : "");
        line += b;
      }
    }
    Log("terrain census shaders %s block=%d: %zu shaders, applies/f %.1f; 90%% of applies = %d shaders using %d binder "
        "classes [%s]; all = %d classes%s",
        ShadingName(sh, nb, 24), g_block, ord.size(), all / f, n90, static_cast<int>(__popcnt64(mask90)), OwnerNames(mask90).c_str(),
        static_cast<int>(__popcnt64(mask)), line.c_str());
  }
  // replay verdicts
  Result R;
  Analyze(g_store, R);
  for (auto& kv : R.shading) {
    const ShadingResult& SR = kv.second;
    if (!SR.draws) continue;
    const double d = static_cast<double>(SR.draws);
    std::string why;
    char b[160];
    for (int w = 0; w < kWhys; ++w) {
      snprintf(b, sizeof(b), "%s%s %.1f%%", w ? ", " : "", kWhyName[w], 100.0 * SR.why[w] / d);
      why += b;
    }
    std::string vs;
    for (int v = 0; v < kVerdicts; ++v) {
      snprintf(b, sizeof(b), "%s%s %.1f%%", v ? ", " : "", kVerdictName[v], 100.0 * SR.v[v] / d);
      vs += b;
    }
    Log("terrain census verdict %s block=%d: %llu draws in %llu sampled frames with a next frame (%.0f/frame), "
        "item in another view %.1f%%: %s | needs binder logic because: %s",
        ShadingName(kv.first, nb, 24), g_block, static_cast<unsigned long long>(SR.draws),
        static_cast<unsigned long long>(SR.frames), SR.frames ? d / SR.frames : 0.0, 100.0 * SR.multiView / d,
        vs.c_str(), why.c_str());
    // constant buffers by draws: registers by class, owners
    std::vector<std::pair<uint64_t, void*>> cbo;
    for (auto& c : SR.cbs) cbo.push_back({c.second.draws, c.first});
    std::sort(cbo.begin(), cbo.end(), [](auto& a, auto& b) { return a.first > b.first; });
    std::string line;
    for (size_t i = 0; i < cbo.size() && i < 10; ++i) {
      const CbClass& C = SR.cbs.at(cbo[i].second);
      int item = 0, view = 0, mixed = 0;
      uint64_t own = 0, mixOwn = 0;
      for (size_t r = 0; r < C.itemVar.size(); ++r) {
        item += C.itemVar[r], view += C.viewVar[r], mixed += C.mixed[r];
        auto it = g_regOwner.find(RegKey(cbo[i].second, static_cast<uint32_t>(r)));
        if (it != g_regOwner.end()) {
          own |= it->second;
          if (C.mixed[r]) mixOwn |= it->second;
        }
      }
      snprintf(b, sizeof(b), " | cb %p regs %zu draws %.0f%%: item-varying %d, view %d, mixed %d; writers [", cbo[i].second,
               C.itemVar.size(), 100.0 * cbo[i].first / d, item, view, mixed);
      line += b;
      line += OwnerNames(own);
      if (mixed) {
        line += "], mixed regs written by [";
        line += OwnerNames(mixOwn);
      }
      line += "]";
    }
    Log("terrain census cbs %s block=%d:%s", ShadingName(kv.first, nb, 24), g_block, line.c_str());
  }
  g_store = Store{};  // free the samples
}

}  // namespace tcen
