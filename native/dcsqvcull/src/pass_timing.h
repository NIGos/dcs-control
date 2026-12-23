// Render-thread CPU time per rendering pass. Every pass of DCS's render graph
// runs through the virtual GraphicsCore!render::BaseRenderingPass::execute,
// referenced by GraphicsCore's pass vtables and imported by SceneRenderer.dll
// (whose pass vtables reach it through the import). Both are redirected; each
// pass object's exclusive time (nested passes subtracted) is attributed to the
// pass, named from its RTTI class.
// Included once from main.cpp after the globals it uses (Log, g_qpcToUs).
//
// Audit 2026-12-14 (Fable PART1 T1, Codex 1.6 A): the statistics and the timeline are keyed by the pass's identity
// captured while it executes (pass_ident.h IdOf, included right after this file), never named from the pass object
// at report time: DCS frees and reuses pass objects, and a name read later came out blank or another pass's.
#pragma once

namespace pident {
uint32_t IdOf(const void* pass);  // pass_ident.h: stable identity of a pass object, read while it is valid
}  // namespace pident

namespace ptiming {

const char kExecuteExport[] = "?execute@BaseRenderingPass@render@@UEAAX_K@Z";
using ExecFn = void(__fastcall*)(void* pass, uint64_t frame);
ExecFn g_orig = nullptr;
std::atomic<bool> g_recording{false};

struct Stat {
  uint64_t calls = 0;
  double exclUs = 0, inclUs = 0;
};
std::mutex g_mutex;
// Keyed by the pass object (compared only, never read: w1_water.h matches its own live classification) and the pass's
// identity at execute time (pass_ident.h; the name comes from it).
struct StatKey {
  void* pass;
  uint32_t id;
  bool operator==(const StatKey& o) const { return pass == o.pass && id == o.id; }
};
struct StatKeyHash {
  size_t operator()(const StatKey& k) const {
    return std::hash<void*>()(k.pass) ^ (static_cast<size_t>(k.id) * 0x9E3779B97F4A7C15ull);
  }
};
using StatMap = std::unordered_map<StatKey, Stat, StatKeyHash>;
StatMap g_stats;
std::atomic<uint64_t> g_frames{0};
double g_topLevelUs = 0;  // guarded by g_mutex

thread_local int t_depth = 0;
std::atomic<DWORD> g_topTid{0};  // thread running top-level passes (the render thread)
thread_local double t_childUs[64];
// Optional callback after each top-level pass, on the thread that ran it
// (shadow_rec.h: its texture snapshot between render entry and the cascades);
// nullptr when unused.
using AfterTopFn = void (*)();
std::atomic<AfterTopFn> g_afterTop{nullptr};
// Optional callback before and after every pass, nested ones too (shadow_rec.h:
// a texture snapshot as soon as a job's keys are final); nullptr when unused.
using EachFn = void (*)();
std::atomic<EachFn> g_eachPass{nullptr};
// Optional callback at the start and the end of every pass, nested ones too,
// with the pass object and its nesting depth (gpu_pass_timing.h: timestamps
// around each pass); nullptr when unused. Loaded once per execute, so a pass
// sees both calls or neither.
using BoundaryFn = void (*)(void* pass, bool begin, int depth);
std::atomic<BoundaryFn> g_boundary{nullptr};
// Optional second boundary callback (pass_flush.h: Flush at chosen pass
// boundaries), called before g_boundary at a start and after it at an end;
// nullptr when unused.
std::atomic<BoundaryFn> g_flushBoundary{nullptr};
// Optional third boundary callback (periph_lod.h: per-view LOD table swap and
// the uav_overlap.h probe), called after g_boundary at a start and before it at
// an end; nullptr unless [Model] PeripheralLodScale or a suite phase set it.
std::atomic<BoundaryFn> g_viewBoundary{nullptr};
// Optional fourth boundary callback (fixation_depth.h: the depth window after
// a view's G-buffer passes), called after every other one at a start and
// after every other one at an end; nullptr unless [Perception] FixationDepth.
std::atomic<BoundaryFn> g_depthBoundary{nullptr};
// R139: vrs_probe.h's two callbacks, only while its suite phase runs (nullptr otherwise): g_vrsPre before every other
// callback at a pass start; g_vrsBoundary after every other one at a start and before every other one at an end. So
// no other feature's boundary work runs under the probe's shading-rate state. g_vrsPre is set only with g_vrsBoundary.
std::atomic<BoundaryFn> g_vrsPre{nullptr};
std::atomic<BoundaryFn> g_vrsBoundary{nullptr};
// chain_derive.h ([Suite] ChainDeriveCensus, measure only): called after every other one but g_vrsBoundary at a pass
// start and right after g_vrsBoundary at an end; nullptr unless the census key is non-zero.
std::atomic<BoundaryFn> g_censusBoundary{nullptr};
// periph_census.h ([Suite] PeriphCensus, audit B6, measure only): called after g_censusBoundary at a pass start and
// right before it at an end; nullptr unless the census key is non-zero.
std::atomic<BoundaryFn> g_pcBoundary{nullptr};
// early_shaders.h (0.7: [D3D] EarlyShaders, [Suite] EarlyShaderCensus): called before every other callback at a pass
// start and after every other one at an end (except asub_grid.h's callback below, which arms nothing), so its
// draw arm encloses every other feature's per-pass arm.
std::atomic<BoundaryFn> g_earlyBoundary{nullptr};
// asub_grid.h ("Faster object culling": [ChainFast] AsubGpuGrid and its timing key): frame bookkeeping, GPU timestamps of
// the frame and the G-buffer passes, read-backs, its identification test's ExecuteCommandList. Called before every
// other callback at a pass start (g_earlyBoundary included: no feature's per-pass arm is in the table yet) and after
// every other one at an end; it arms nothing itself. nullptr until one of those keys is set.
std::atomic<BoundaryFn> g_asubBoundary{nullptr};
// Fable audit G3 / B1 / G8b (diag_kit.h dpass::OnBoundary, [Diag] keys): the pass classifier of the black box, the frame
// marks and the terrain item timer. Called first at a pass start and last at an end, so every other callback's time counts
// for the pass it serves. Measure only; nullptr unless a [Diag] instrument runs.
std::atomic<BoundaryFn> g_diagBoundary{nullptr};
// late_run.h ([D3D] LateDrawRuns): the HUD's and the displays' cost for its log line; nothing drawn differently. nullptr
// while the key is 0.
std::atomic<BoundaryFn> g_lateBoundary{nullptr};
// R139: observer of the UpdateSubresource(1) calls on a context, called (before forwarding, with DCS's own bytes) by
// whichever hook of ours holds the slot: gpu_pass_timing.h's while it measures, fixation_depth.h's in its in-pass
// arms, vrs_probe.h's one-shot arm. nullptr unless the VRS probe runs.
using UploadObserverFn = void (*)(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, const D3D11_BOX* box,
                                  const void* src);
std::atomic<UploadObserverFn> g_uploadObserver{nullptr};
// R140: observers of the OMSetRenderTargets(AndUnorderedAccessViews) and RSSetViewports calls, called (after
// forwarding, with DCS's arguments and its return address) by fixation_depth.h's in-pass OM / viewport hooks. Those
// hold the slots inside every G-buffer pass, where vrs_probe.h's own hooks (d3d11's entries only) are refused: live
// R139 the probe never saw a G-buffer bind (no size, no learnt depth, A1 never applied). nullptr unless the probe runs.
using OmObserverFn = void (*)(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r,
                              ID3D11DepthStencilView* d, bool uav, void* ret);
using VpObserverFn = void (*)(ID3D11DeviceContext* c, UINT n, const D3D11_VIEWPORT* v);
std::atomic<OmObserverFn> g_omObserver{nullptr};
std::atomic<VpObserverFn> g_vpObserver{nullptr};
// Frame id of the last top-level execute: the per-frame boundary of the pass timeline, the chain census and the
// per-eye live capture. Live DCS passes 0 as execute's frame argument (2026-11-11 s1_airfield: one frame id over
// 66 s, so every per-frame figure was the window total), so the id is the quad-view frame counter (views.inc
// g_quadFrame, incremented once per quad-view collect on the render thread, before the frame's first pass); the
// argument only until that counter starts. Latched at each top-level execute, so a pass tree never spans two ids.
std::atomic<uint64_t> g_execFrame{0};
inline uint64_t TopFrameId(uint64_t arg, uint64_t quadFrame) { return quadFrame ? quadFrame : arg; }
// Measurement kit ([Suite] PassTimelineSec, measure_kit.h): while recording with g_timeline set, every pass's
// exclusive time is also kept per frame (guarded by g_mutex, at most g_tlCap events). Off: one relaxed load in the
// recording path only.
struct TlEvent {
  void* pass;  // compared only, never read: the name comes from id
  uint32_t frame;
  float exclUs;
  uint32_t id = 0;  // pass_ident.h identity at execute time
};
std::atomic<bool> g_timeline{false};
std::vector<TlEvent> g_tl;
size_t g_tlCap = 0;
// W1 ([Water] SkipHiddenWater, w1_water.h): called for every top-level pass before any boundary callback; returns the
// function to run in place of the pass's execute (nullptr: the execute itself). The boundary callbacks still fire
// around whatever runs. nullptr until the key is first set.
using InterceptFn = ExecFn (*)(void* pass, uint64_t frame);
std::atomic<InterceptFn> g_intercept{nullptr};
// 0.7 hot-air idle skip (early_shaders.h, [D3D] EarlyShaders bit 1): asked when g_intercept kept the pass's own
// execute. nullptr until the bit is first set.
std::atomic<InterceptFn> g_intercept2{nullptr};
// W1: while a block of DCS's water passes runs under a GPU predicate, that predicate; every UpdateSubresource on DCS's
// context is then handled by UnpredUpload (in gpu_pass_timing.h's hook or W1's own).
std::atomic<ID3D11Predicate*> g_unpred{nullptr};
// DCS's buffer classes (empty_item_guard.h hooks their update, map and copy functions) for the length of such a block:
// each tells of its write before it makes it. role: whose buffer (kBlockRoles). data null: a map or a copy.
enum BlockRole : int { kBrConst = 0, kBrCamera, kBrStruct, kBrTerrain, kBrOther, kBrs };
const char* const kBlockRoles[kBrs] = {"constants", "terrain camera", "structured", "terrain tables", "other"};
std::atomic<void (*)(ID3D11Buffer* b, int role, uint32_t off, const void* data, int32_t size)> g_blockWrite{nullptr};
// The hooks of the classes: in (true) or out (worker; "" or why not), and whether they stand (render thread, per block).
std::string (*g_classWant)(bool in) = nullptr;
bool (*g_classStands)() = nullptr;
// What becomes of the block, for the guard that watches DCS's uploads (render thread): it begins; the kept uploads are issued
// again now (whole: each is DCS's newest; else one may have been lost); it is over.
enum BlockStep { kBlockBegin, kBlockAgain, kBlockAgainLost, kBlockEnd };
void (*g_blockTell)(BlockStep) = nullptr;
inline void TellBlock(BlockStep s) {
  if (g_blockTell) g_blockTell(s);
}
// Uploads under the predicate: a buffer upload goes through predicated (the draws of a view with water need it in
// place) and its bytes are kept; after the predicate is cleared the last upload of each (buffer, subresource, box) is
// issued again unpredicated (w1::EndUnpred), so every buffer ends as without W1 in both outcomes. No predicate
// toggling inside the block (each toggle cost the GPU a wait: +0.45 ms in four views, measured 2026-11-18). Anything
// else (a texture, no data) is issued unpredicated in place (returns true: the caller toggles the predicate).
struct UpRec {
  ID3D11Resource* d;
  UINT sub;
  bool hasBox;
  D3D11_BOX box;
  UINT rp, dp;
  std::vector<uint8_t> bytes;
};
std::vector<UpRec> g_upRec;  // render thread, while g_unpred is set
inline bool UnpredUpload(ID3D11Resource* d, UINT ds, const D3D11_BOX* b, const void* p, UINT rp, UINT dp) {
  D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
  d->GetType(&dim);
  if (dim != D3D11_RESOURCE_DIMENSION_BUFFER || !p) return true;
  D3D11_BUFFER_DESC bd{};
  static_cast<ID3D11Buffer*>(d)->GetDesc(&bd);
  const UINT from = b ? b->left : 0, to = b ? b->right : bd.ByteWidth;
  if (to <= from || to > bd.ByteWidth) return true;
  for (auto it = g_upRec.begin(); it != g_upRec.end(); ++it)  // the same destination again: only the last one counts
    if (it->d == d && it->sub == ds && it->hasBox == (b != nullptr) && (!b || memcmp(&it->box, b, sizeof(*b)) == 0)) {
      it->d->Release();
      g_upRec.erase(it);
      break;
    }
  UpRec r{d, ds, b != nullptr, b ? *b : D3D11_BOX{}, rp, dp, {}};
  r.bytes.assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + (to - from));
  d->AddRef();
  g_upRec.push_back(std::move(r));
  return false;
}

__forceinline void HookBody(void* pass, uint64_t frame);
// [Bench] FrameAb (frame_ab.h): at each top-level pass start the frame boundary on the render thread (OnTopPass: a new
// frame when the main collect's counter moved; the lever is switched there, before the pass runs), and the pass column:
// the TSC ticks of each top-level pass (its execute and every payload callback around it), summed per frame. Off: one
// relaxed load per pass. Its own nesting flag: HookBody's fast path (no recording, no callback) calls DCS's execute
// without counting t_depth, so a nested pass would look top-level there.
thread_local bool t_abTop = false;
// cube_overlap.h: whatever it left open is ended at the start and the end of every pass, before anything else; nullptr when unused.
std::atomic<void (*)()> g_cubeEnd{nullptr};
__forceinline void HookRun(void* pass, uint64_t frame);
void __fastcall Hook(void* pass, uint64_t frame) {
  if (auto f = g_cubeEnd.load(std::memory_order_acquire)) f();
  HookRun(pass, frame);
  if (auto f = g_cubeEnd.load(std::memory_order_acquire)) f();
}
__forceinline void HookRun(void* pass, uint64_t frame) {
  if (frameab::g_active.load(std::memory_order_relaxed) && !t_abTop) {
    t_abTop = true;
    frameab::OnTopPass(perfgov::g_frames.load(std::memory_order_relaxed));
    if (frameab::g_passOn.load(std::memory_order_relaxed)) {
      const uint64_t t0 = __rdtsc();
      HookBody(pass, frame);
      frameab::AddPassTicks(__rdtsc() - t0);
    } else {
      HookBody(pass, frame);
    }
    t_abTop = false;
    return;
  }
  HookBody(pass, frame);
}

__forceinline void HookBody(void* pass, uint64_t frame) {
  ExecFn run_ = g_orig;
  if (t_depth == 0) {
    qvalog::NoteFrameThread();  // R93: the render thread (main.cpp's async log: its lines never wait)
    g_topTid.store(GetCurrentThreadId(), std::memory_order_relaxed);
    g_execFrame.store(TopFrameId(frame, g_quadFrame.load(std::memory_order_relaxed)), std::memory_order_relaxed);
    if (InterceptFn ic = g_intercept.load(std::memory_order_relaxed))
      if (ExecFn r = ic(pass, frame)) run_ = r;
    if (run_ == g_orig)
      if (InterceptFn ic2 = g_intercept2.load(std::memory_order_relaxed))
        if (ExecFn r = ic2(pass, frame)) run_ = r;
  }
  EachFn each = g_eachPass.load(std::memory_order_relaxed);
  BoundaryFn bnd = g_boundary.load(std::memory_order_relaxed);
  BoundaryFn fl = g_flushBoundary.load(std::memory_order_relaxed);
  BoundaryFn vb = g_viewBoundary.load(std::memory_order_relaxed);
  BoundaryFn db = g_depthBoundary.load(std::memory_order_relaxed);
  BoundaryFn vr = g_vrsBoundary.load(std::memory_order_relaxed);  // R139
  BoundaryFn cs = g_censusBoundary.load(std::memory_order_relaxed);  // chain_derive.h
  BoundaryFn pc = g_pcBoundary.load(std::memory_order_relaxed);      // periph_census.h
  BoundaryFn eb = g_earlyBoundary.load(std::memory_order_relaxed);   // early_shaders.h
  BoundaryFn ab = g_asubBoundary.load(std::memory_order_relaxed);    // asub_grid.h
  BoundaryFn dg = g_diagBoundary.load(std::memory_order_relaxed);    // diag_kit.h
  BoundaryFn lt = g_lateBoundary.load(std::memory_order_relaxed);    // late_run.h
  if (!g_recording.load(std::memory_order_relaxed)) {
    AfterTopFn after = g_afterTop.load(std::memory_order_relaxed);
    if (!after && !each && !bnd && !fl && !vb && !db && !vr && !cs && !pc && !eb && !ab && !dg && !lt) {
      if (run_ == g_orig) return g_orig(pass, frame);
      ++t_depth;  // W1's replacement runs DCS executes itself: their nested passes stay nested
      run_(pass, frame);
      --t_depth;
      return;
    }
    if (dg) dg(pass, true, t_depth);
    if (ab) ab(pass, true, t_depth);
    if (eb) eb(pass, true, t_depth);
    BoundaryFn vp = vr ? g_vrsPre.load(std::memory_order_relaxed) : nullptr;
    if (vp) vp(pass, true, t_depth);
    if (each) each();
    if (fl) fl(pass, true, t_depth);
    if (bnd) bnd(pass, true, t_depth);
    if (vb) vb(pass, true, t_depth);
    if (db) db(pass, true, t_depth);
    if (cs) cs(pass, true, t_depth);
    if (pc) pc(pass, true, t_depth);
    if (vr) vr(pass, true, t_depth);
    if (lt) lt(pass, true, t_depth);
    ++t_depth;
    run_(pass, frame);
    const bool top = --t_depth == 0;
    if (lt) lt(pass, false, t_depth);
    if (vr) vr(pass, false, t_depth);
    if (pc) pc(pass, false, t_depth);
    if (cs) cs(pass, false, t_depth);
    if (vb) vb(pass, false, t_depth);
    if (bnd) bnd(pass, false, t_depth);
    if (fl) fl(pass, false, t_depth);
    if (db) db(pass, false, t_depth);
    if (eb) eb(pass, false, t_depth);
    if (ab) ab(pass, false, t_depth);
    if (dg) dg(pass, false, t_depth);
    if (each) each();
    if (top && after) after();
    return;
  }
  // Recording: the pass's identity now, while the object is valid (the report names it from this, never from pass).
  const uint32_t id_ = pident::IdOf(pass);
  if (dg) dg(pass, true, t_depth);
  if (ab) ab(pass, true, t_depth);
  if (eb) eb(pass, true, t_depth);
  BoundaryFn vp = vr ? g_vrsPre.load(std::memory_order_relaxed) : nullptr;
  if (vp) vp(pass, true, t_depth);
  if (each) each();
  if (fl) fl(pass, true, t_depth);
  if (bnd) bnd(pass, true, t_depth);
  if (vb) vb(pass, true, t_depth);
  if (db) db(pass, true, t_depth);
  if (cs) cs(pass, true, t_depth);
  if (pc) pc(pass, true, t_depth);
  if (vr) vr(pass, true, t_depth);
  if (lt) lt(pass, true, t_depth);
  int d = t_depth++;
  if (d < 64) t_childUs[d] = 0;
  LARGE_INTEGER a, b;
  QueryPerformanceCounter(&a);
  run_(pass, frame);
  QueryPerformanceCounter(&b);
  t_depth--;
  if (lt) lt(pass, false, t_depth);
  double us = (b.QuadPart - a.QuadPart) * g_qpcToUs;
  double excl = d < 64 ? us - t_childUs[d] : us;
  if (d > 0 && d - 1 < 64) t_childUs[d - 1] += us;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    Stat& s = g_stats[StatKey{pass, id_}];
    s.calls++;
    s.inclUs += us;
    s.exclUs += excl;
    if (d == 0) g_topLevelUs += us;
    if (g_timeline.load(std::memory_order_relaxed) && g_tl.size() < g_tlCap)
      g_tl.push_back(
          {pass, static_cast<uint32_t>(g_execFrame.load(std::memory_order_relaxed)), static_cast<float>(excl), id_});
  }
  if (vr) vr(pass, false, d);
  if (pc) pc(pass, false, d);
  if (cs) cs(pass, false, d);
  if (vb) vb(pass, false, d);
  if (bnd) bnd(pass, false, d);
  if (fl) fl(pass, false, d);
  if (db) db(pass, false, d);
  if (eb) eb(pass, false, d);
  if (ab) ab(pass, false, d);
  if (dg) dg(pass, false, d);
  if (each) each();
  if (d == 0)
    if (AfterTopFn after = g_afterTop.load(std::memory_order_relaxed)) after();
}

// The full RTTI type name of the class whose vtable is vt (left empty when it has none). Reads only the vtable's
// complete object locator, in the module image (pass_ident.h names captured identities with it).
void RttiRawVt(void* const* vt, char* buf, size_t size) {
  __try {
    auto col = reinterpret_cast<uint8_t*>(vt[-1]);
    if (*reinterpret_cast<uint32_t*>(col) == 1) {
      auto self = *reinterpret_cast<uint32_t*>(col + 0x14);
      auto base = col - self;
      auto td = base + *reinterpret_cast<uint32_t*>(col + 0xC);
      strncpy_s(buf, size, reinterpret_cast<const char*>(td + 0x10), _TRUNCATE);
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

void RttiRaw(void* obj, char* buf, size_t size) {
  void* const* vt = nullptr;
  __try {
    vt = *reinterpret_cast<void* const* const*>(obj);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return;
  }
  RttiRawVt(vt, buf, size);
}

std::string ShortName(const std::string& s);
// Short readable name from a live pass object's RTTI. Report paths never call it on a stored pass pointer: they name
// the identity captured when the pass ran (pass_ident.h NameOf).
std::string RttiName(void* obj) {
  char buf[512] = {};
  RttiRaw(obj, buf, sizeof(buf));
  return ShortName(buf);
}

// Short readable name from a full RTTI type name (pure).
std::string ShortName(const std::string& s) {
  // Pick the most telling token: a "...PassData" struct, a "...Module", or the class.
  size_t p = s.find("PassData@");
  if (p != std::string::npos) {
    size_t b = s.rfind('U', p);
    size_t q = s.rfind("?$", p);
    size_t start = (b != std::string::npos && (q == std::string::npos || b > q)) ? b + 1 : 0;
    return s.substr(start, p + 8 - start) + (s.find("parseShadowMap") != std::string::npos ? " (shadow)" : "");
  }
  for (const char* key : {"Module@", "Pass@"}) {
    p = s.find(key);
    if (p != std::string::npos) {
      size_t b = s.rfind('@', p - 1);
      size_t start = b == std::string::npos ? 0 : b + 1;
      size_t a = s.rfind("V", p);
      if (a != std::string::npos && a + 1 > start) start = a + 1;
      return s.substr(start, p + strlen(key) - 1 - start);
    }
  }
  return s.size() > 60 ? s.substr(0, 60) : s;
}

// Patches every pointer to execute inside GraphicsCore's read-only data (its
// own pass vtables) and SceneRenderer's import of it.
void Install() {
  if (g_orig) return;  // once (diagnostics and the shadow recorder both ask)
  HMODULE gc = GetModuleHandleW(L"GraphicsCore.dll");
  if (!gc) return;
  void* exec = reinterpret_cast<void*>(GetProcAddress(gc, kExecuteExport));
  if (!exec) {
    Log("pass timing: execute export not found");
    return;
  }
  g_orig = reinterpret_cast<ExecFn>(exec);
  int n = 0;
  auto base = reinterpret_cast<uint8_t*>(gc);
  auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
  auto sec = IMAGE_FIRST_SECTION(nt);
  for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
    if (memcmp(sec->Name, ".rdata", 6) != 0) continue;
    auto p = reinterpret_cast<void**>(base + sec->VirtualAddress);
    size_t count = sec->Misc.VirtualSize / sizeof(void*);
    for (size_t k = 0; k < count; ++k)
      if (SlotOriginal(&p[k]) == exec && HookSlot(&p[k], reinterpret_cast<void*>(&Hook), nullptr)) ++n;
  }
  if (HMODULE sr = GetModuleHandleW(L"SceneRenderer.dll"))
    if (void** slot = timercache::FindImport(sr, "GraphicsCore.dll", kExecuteExport))
      if (HookSlot(slot, reinterpret_cast<void*>(&Hook), nullptr)) ++n;
  Log("pass timing: %d references to BaseRenderingPass::execute redirected", n);
}

// Clears the statistics (before g_recording is set).
void Reset() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_stats.clear();
  g_topLevelUs = 0;
}

std::string IdentityName(uint32_t id);  // pass_ident.h NameOf
// Takes the statistics since Reset, pass objects with the same name merged. Named from the identity each pass had
// when it ran, never from the object (DCS may have freed or reused it since).
std::map<std::string, Stat> TakeByName(double* topUs, size_t* objects) {
  StatMap snap;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    snap.swap(g_stats);
    if (topUs) *topUs = g_topLevelUs;
  }
  if (objects) *objects = snap.size();
  std::map<std::string, Stat> byName;
  for (auto& kv : snap) {
    Stat& s = byName[IdentityName(kv.first.id)];
    s.calls += kv.second.calls;
    s.exclUs += kv.second.exclUs;
    s.inclUs += kv.second.inclUs;
  }
  return byName;
}

void Measure(int ms, std::atomic<uint64_t>& frameCounter) {
  if (!g_orig) {
    Log("  pass timing not installed");
    return;
  }
  Reset();
  uint64_t f0 = frameCounter.load();
  g_recording = true;
  Sleep(ms);
  g_recording = false;
  Sleep(50);
  uint64_t frames = frameCounter.load() - f0;
  double top = 0;
  size_t objects = 0;
  std::map<std::string, Stat> byName = TakeByName(&top, &objects);
  if (!frames) return;
  double f = static_cast<double>(frames);
  std::vector<std::pair<std::string, Stat>> v(byName.begin(), byName.end());
  std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.exclUs > b.second.exclUs; });
  Log("  render passes: %.2f ms/frame of pass execution (%zu pass objects, %zu kinds)", top / 1000.0 / f,
      objects, v.size());
  for (size_t i = 0; i < v.size() && i < 30; ++i)
    Log("    %-48.48s %6.3f ms excl  %6.3f ms incl  calls/frame %.1f", v[i].first.c_str(), v[i].second.exclUs / 1000.0 / f,
        v[i].second.inclUs / 1000.0 / f, v[i].second.calls / f);
}

}  // namespace ptiming

// Measurement kit (declared in bench.h): the render thread for the A/B's per-block cycle count, and [Bench] PassMs's
// per-block render-thread pass ms and G-buffer pass ms (pass kinds whose name contains "GBuffer" but not "Lighting",
// exclusive).
DWORD BenchRenderTid() { return ptiming::g_topTid.load(); }

void BenchPassBegin() {
  if (!ptiming::g_orig) return;
  ptiming::Reset();
  ptiming::g_recording = true;
}

inline bool PassNameHasGBuffer(const std::string& n) {
  std::string l = n;
  for (char& ch : l) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
  return l.find("gbuffer") != std::string::npos && l.find("lighting") == std::string::npos;  // geometry, not lighting
}

void BenchPassEnd(double* topUs, double* gbUs) {
  *topUs = *gbUs = -1;
  if (!ptiming::g_orig || !ptiming::g_recording.load()) return;
  ptiming::g_recording = false;
  double top = 0;
  const std::map<std::string, ptiming::Stat> by = ptiming::TakeByName(&top, nullptr);
  double gb = 0;
  for (const auto& kv : by)
    if (PassNameHasGBuffer(kv.first)) gb += kv.second.exclUs;
  *topUs = top;
  *gbUs = gb;
}
