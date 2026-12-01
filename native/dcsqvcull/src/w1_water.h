// W1: DCS's water mask and refraction passes are not drawn in a view that shows no water ([Water] SkipHiddenWater,
// default 0). Same picture: the decision is made on the GPU, in the same frame, from the water DCS itself draws.
//
// Per view DCS runs, in this order and nothing in between [M 2026-11-18, all four views]:
//   WaterWaveMaskPass (M: terrain and rivers re-rasterised into a 538x530 mask, ~0.46 ms for four views)
//   RefractionPass    (R: wave/river mask, refraction of the bottom, its filter, ~0.08 ms)
//   RiversPass, SeaPass (the water surfaces into the G-buffer: every draw writes stencil WATER with REPLACE, depth
//                     test GREATER_EQUAL, KEEP on fail; no UAV, no clear, no copy)
// The outputs of M and R are read only by the sea's VS/DS/PS, by R itself and by the lighting compose at WATER and
// UNDERWATER stencil pixels (reader scan and compiled-shader audit, stock and mod). So when no Rivers/Sea sample
// passes, nothing M and R write is ever seen.
//
// With the key on, a view's M and R are held back (their boundary callbacks fire around nothing). At RiversPass and
// SeaPass DCS's own executes run first as a TEST: same shaders, bindings and depth/stencil tests, but every
// depth-stencil state is swapped for a copy with depth and stencil writes off and every blend state for a copy that
// writes no colour, inside an occlusion predicate (and a counting occlusion query). Then, under that predicate:
// M, R, RiversPass, SeaPass (the real ones, in DCS's order, with their boundary callbacks around the SeaPass slot).
// The GPU skips all four when the test saw no water sample. UpdateSubresource calls inside run unpredicated, so every
// constant buffer DCS uploads still lands (DCS's effect framework caches what it uploaded).
// A depth-stencil state that is not a water-marking one (stencil REPLACE to WATER/UNDERWATER, KEEP on fail) during the
// test makes the view run unpredicated (reason "unknown draw"); so does any surprise in the pass order.
//
// Exactness. Rivers: the test is the stock draw (river VS reads only terrain buffers; the PS discard reads g_Level and
// g_UseWaterMask, constants). Sea: the sea's VS/DS/PS read M's mask; in the test that mask is stale. Stock DCS on
// GEOTERRAIN maps does not use the mask for the sea's geometry (calculateWaterDisplace returns before it); ATMOSX's
// swell (sampleWindSwell) and the non-GEOTERRAIN shore damping do. Measured by [Water] SkipHiddenWater=2.
//
// Modes: 0 off (nothing installed). 1 on. 2 verify: the test runs and is logged next to the real passes' own sample
// count, nothing is predicated (stock picture); a per-frame CSV goes next to the log (DcsQvCull_water.csv).
// Mode switching (1 and 2 keep their own): after water was seen in any view the views run stock (no test) until
// 90 frames in a row had no water sample in any view (an occlusion query around the stock Rivers/Sea passes).
//
// Included once from main.cpp inside its anonymous namespace, after pass_timing.h, d3dstate.h, split_filter.h,
// shadow_inst.h and gpu_pass_timing.h.
#pragma once

namespace w1 {

using Ctx = ID3D11DeviceContext;
using ExecFn = ptiming::ExecFn;

std::atomic<int> g_mode{0};      // wanted ([Water] SkipHiddenWater, kill switch applied)
int g_rMode = 0;                 // render thread: the mode in force
enum PK : uint8_t { kNone, kMask, kRefr, kRivers, kSea, kOther };

// ---------------------------------------------------------------------------
// Pass kinds (render thread)
// ---------------------------------------------------------------------------
std::unordered_map<void*, PK> g_vtKind;  // vtable -> kind for the kinds with their own class
inline bool InlineName(void* pass, void** vt, char* name) {
  __try {
    *vt = *reinterpret_cast<void**>(pass);
    const uint8_t* b = static_cast<const uint8_t*>(pass);
    const uint64_t n = *reinterpret_cast<const uint64_t*>(b + 8);
    name[0] = 0;
    if (n > 0 && n <= 32 && b[0x10 + n] == 0) {
      for (uint64_t i = 0; i < n; ++i)
        if (b[0x10 + i] < 0x20 || b[0x10 + i] > 0x7e) return true;
      memcpy(name, b + 0x10, n);
      name[n] = 0;
    }
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
inline PK KindOf(void* pass) {
  void* vt = nullptr;
  char nm[40];
  if (!InlineName(pass, &vt, nm)) return kOther;
  auto it = g_vtKind.find(vt);
  if (it != g_vtKind.end() && it->second != kNone) return it->second;
  if (it == g_vtKind.end()) {
    const std::string r = ptiming::RttiName(pass);
    PK k = r == "RefractionPassData" ? kRefr : r == "RiversPassData" ? kRivers : r == "SeaPassData" ? kSea
         : (r == "PassData" || r == "SimplePassData") ? kNone : kOther;
    g_vtKind[vt] = k;
    if (k != kNone) return k;
  }
  return strcmp(nm, "WaterWaveMaskPass") == 0 ? kMask : kOther;  // PassData is shared: its inline name decides
}

// ---------------------------------------------------------------------------
// D3D objects (render thread; created on first use)
// ---------------------------------------------------------------------------
ID3D11Device* g_dev = nullptr;
Ctx* g_ctx = nullptr;
constexpr int kRing = 16, kViews = 4;
struct Rec {
  ID3D11Predicate* pred = nullptr;  // test: any water sample
  ID3D11Query* occ = nullptr;       // test: water samples (count, for the log)
  ID3D11Query* gt = nullptr;        // the real Rivers+Sea passes' samples (verify mode, stock-mode frames)
};
struct FrameRec {
  uint64_t frame = 0;
  bool used = false;
  uint8_t state[kViews] = {};   // 0 none, 1 tested+predicated, 2 tested+forced, 3 tested (verify), 4 stock
  uint8_t reason[kViews] = {};  // forced: 1 unknown draw, 2 hook taken, 3 pass order, 4 no objects
  bool gtOn[kViews] = {};
  Rec r[kViews];
};
FrameRec g_ring[kRing];
int g_cur = -1;  // ring slot of the frame being recorded
ID3D11DepthStencilState* g_dssNever = nullptr;
ID3D11Predicate* g_false = nullptr;  // an occlusion predicate over nothing, resolved long ago: FALSE, no wait
std::unordered_map<ID3D11DepthStencilState*, ID3D11DepthStencilState*> g_dssMap;  // DCS's -> write-masked (nullptr: not marking)
std::unordered_map<ID3D11BlendState*, ID3D11BlendState*> g_bsMap;                // DCS's -> no colour writes

bool EnsureDevice() {
  if (g_ctx) return true;
  ID3D11Device* dev = shadowinst::g_device;
  if (dev) dev->AddRef();
  else if (sfilt::Ctx* c = sfilt::g_ctx.load()) c->GetDevice(&dev);
  if (!dev) return false;
  g_dev = dev;
  dev->GetImmediateContext(&g_ctx);
  D3D11_DEPTH_STENCIL_DESC d{};
  d.DepthEnable = TRUE, d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO, d.DepthFunc = D3D11_COMPARISON_NEVER;
  d.StencilEnable = FALSE;
  if (FAILED(dev->CreateDepthStencilState(&d, &g_dssNever))) g_dssNever = nullptr;
  {
    D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
    if (SUCCEEDED(dev->CreatePredicate(&q, &g_false))) g_ctx->Begin(g_false), g_ctx->End(g_false);
  }
  for (FrameRec& f : g_ring)
    for (Rec& r : f.r) {
      D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION_PREDICATE, 0};
      dev->CreatePredicate(&q, &r.pred);
      q.Query = D3D11_QUERY_OCCLUSION;
      dev->CreateQuery(&q, &r.occ);
      dev->CreateQuery(&q, &r.gt);
    }
  return g_ctx != nullptr;
}

// Water-marking: stencil REPLACE with WATER (0x10) or UNDERWATER (0x30) in the composition bits, KEEP on fail.
bool Marking(const D3D11_DEPTH_STENCIL_DESC& d, UINT ref) {
  const UINT comp = ref & 0x38;
  auto face = [](const D3D11_DEPTH_STENCILOP_DESC& f) {
    return f.StencilPassOp == D3D11_STENCIL_OP_REPLACE && f.StencilFailOp == D3D11_STENCIL_OP_KEEP &&
           f.StencilDepthFailOp == D3D11_STENCIL_OP_KEEP;
  };
  return d.StencilEnable && (d.StencilWriteMask & 0x38) == 0x38 && (comp == 0x10 || comp == 0x30) && face(d.FrontFace) &&
         face(d.BackFace);
}
ID3D11DepthStencilState* MaskedDss(ID3D11DepthStencilState* s, UINT ref, bool* marking) {
  *marking = false;
  if (!s) return g_dssNever;  // default state: depth LESS writes, stencil off: not a water draw
  auto it = g_dssMap.find(s);
  ID3D11DepthStencilState* m = nullptr;
  if (it != g_dssMap.end()) {
    m = it->second;
  } else {
    D3D11_DEPTH_STENCIL_DESC d{};
    s->GetDesc(&d);
    if (Marking(d, 0x10)) {  // the reference is checked per call below
      d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
      d.StencilWriteMask = 0;
      if (FAILED(g_dev->CreateDepthStencilState(&d, &m))) m = nullptr;
    }
    s->AddRef();  // the key stays valid
    g_dssMap[s] = m;
  }
  if (!m) return g_dssNever;
  const UINT comp = ref & 0x38;
  if (comp != 0x10 && comp != 0x30) return g_dssNever;
  *marking = true;
  return m;
}
ID3D11BlendState* MaskedBs(ID3D11BlendState* s) {
  auto it = g_bsMap.find(s);
  if (it != g_bsMap.end()) return it->second;
  D3D11_BLEND_DESC d{};
  if (s) s->GetDesc(&d);
  else {
    d.RenderTarget[0].SrcBlend = d.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    d.RenderTarget[0].DestBlend = d.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    d.RenderTarget[0].BlendOp = d.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
  }
  if (!d.IndependentBlendEnable)
    for (int i = 1; i < 8; ++i) d.RenderTarget[i] = d.RenderTarget[0];
  d.IndependentBlendEnable = TRUE;
  for (auto& rt : d.RenderTarget) rt.RenderTargetWriteMask = 0;
  ID3D11BlendState* m = nullptr;
  if (FAILED(g_dev->CreateBlendState(&d, &m))) m = nullptr;
  if (s) s->AddRef();
  g_bsMap[s] = m;
  return m;
}

// ---------------------------------------------------------------------------
// Test mode: DCS's depth-stencil and blend states are swapped while its RiversPass / SeaPass run as the test
// ---------------------------------------------------------------------------
int g_slotDss = -1, g_slotBs = -1, g_slotUpd = -1;
void* volatile g_origDss = nullptr;
void* volatile g_origBs = nullptr;
void* volatile g_origUpd = nullptr;
void** g_table = nullptr;
bool g_testing = false;
bool g_unknown = false;  // a non-marking depth-stencil state was set during the test
ID3D11DepthStencilState* g_wantDss = nullptr;  // DCS's last request during the test (restored after it)
UINT g_wantRef = 0;
ID3D11BlendState* g_wantBs = nullptr;
FLOAT g_wantBf[4] = {};
UINT g_wantMask = 0xffffffff;
using DssFn = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11DepthStencilState*, UINT);
using BsFn = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11BlendState*, const FLOAT*, UINT);
using UpdFn = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);

void STDMETHODCALLTYPE H_Dss(Ctx* c, ID3D11DepthStencilState* s, UINT ref) {
  if (c == g_ctx && g_testing) {
    g_wantDss = s, g_wantRef = ref;
    bool marking = false;
    ID3D11DepthStencilState* m = MaskedDss(s, ref, &marking);
    if (!marking) g_unknown = true;
    return reinterpret_cast<DssFn>(g_origDss)(c, m, ref);
  }
  reinterpret_cast<DssFn>(g_origDss)(c, s, ref);
}
void STDMETHODCALLTYPE H_Bs(Ctx* c, ID3D11BlendState* s, const FLOAT f[4], UINT mask) {
  if (c == g_ctx && g_testing) {
    g_wantBs = s, g_wantMask = mask;
    if (f) memcpy(g_wantBf, f, sizeof(g_wantBf));
    return reinterpret_cast<BsFn>(g_origBs)(c, MaskedBs(s), f, mask);
  }
  reinterpret_cast<BsFn>(g_origBs)(c, s, f, mask);
}
// Only installed when no gpu_pass_timing.h session holds the slot (that hook does the same).
void STDMETHODCALLTYPE H_Upd(Ctx* c, ID3D11Resource* d, UINT ds, const D3D11_BOX* b, const void* p, UINT rp, UINT dp) {
  ID3D11Predicate* unp = c == g_ctx ? ptiming::g_unpred.load(std::memory_order_relaxed) : nullptr;
  if (unp && !ptiming::UnpredUpload(d, ds, b, p, rp, dp)) unp = nullptr;  // kept, issued again after the block
  if (unp) c->SetPredication(nullptr, FALSE);
  reinterpret_cast<UpdFn>(g_origUpd)(c, d, ds, b, p, rp, dp);
  if (unp) c->SetPredication(unp, FALSE);
}

// Puts the two state hooks in DCS's context table; false (nothing changed) when a slot holds another hook of ours or
// the split filter calls d3d11's blend / depth entries directly.
bool BeginTest() {
  if (sfilt::g_opMask.load() & ((1u << sfilt::kBlend) | (1u << sfilt::kDepth))) return false;
  void** vt = *reinterpret_cast<void***>(g_ctx);
  if (g_slotDss < 0) g_slotDss = DcsQv_ContextSlot("OMSetDepthStencilState"), g_slotBs = DcsQv_ContextSlot("OMSetBlendState");
  if (g_slotDss < 0 || g_slotBs < 0) return false;
  void* d = vt[g_slotDss];
  void* b = vt[g_slotBs];
  if (d3ds::InPayload(d) || d3ds::InPayload(b)) return false;
  g_table = vt, g_origDss = d, g_origBs = b;
  // What is bound now (a draw before DCS's first set would use it): remembered, swapped.
  ID3D11DepthStencilState* cs = nullptr;
  UINT cref = 0;
  g_ctx->OMGetDepthStencilState(&cs, &cref);
  ID3D11BlendState* cb = nullptr;
  FLOAT bf[4] = {};
  UINT sm = 0;
  g_ctx->OMGetBlendState(&cb, bf, &sm);
  g_wantDss = cs, g_wantRef = cref, g_wantBs = cb, g_wantMask = sm;
  memcpy(g_wantBf, bf, sizeof(bf));
  if (cs) cs->Release();  // DCS keeps its own references; ours are only for the maps
  if (cb) cb->Release();
  g_testing = true;
  d3ds::WriteTablePointer(&vt[g_slotDss], reinterpret_cast<void*>(&H_Dss));
  d3ds::WriteTablePointer(&vt[g_slotBs], reinterpret_cast<void*>(&H_Bs));
  bool marking = false;
  reinterpret_cast<DssFn>(g_origDss)(g_ctx, MaskedDss(g_wantDss, g_wantRef, &marking), g_wantRef);
  reinterpret_cast<BsFn>(g_origBs)(g_ctx, MaskedBs(g_wantBs), g_wantBf, g_wantMask);
  return true;
}
void EndTest() {
  if (!g_testing) return;
  g_testing = false;
  void** vt = g_table;
  if (vt[g_slotDss] == reinterpret_cast<void*>(&H_Dss)) d3ds::WriteTablePointer(&vt[g_slotDss], g_origDss);
  if (vt[g_slotBs] == reinterpret_cast<void*>(&H_Bs)) d3ds::WriteTablePointer(&vt[g_slotBs], g_origBs);
  // DCS's own last requests, so the pipeline holds what DCS believes it holds.
  reinterpret_cast<DssFn>(g_origDss)(g_ctx, g_wantDss, g_wantRef);
  reinterpret_cast<BsFn>(g_origBs)(g_ctx, g_wantBs, g_wantBf, g_wantMask);
}
// Unpredicated uploads while a predicate is set: gpt's hook when its session holds the slot, else ours.
bool g_updOurs = false;
void BeginUnpred(ID3D11Predicate* p) {
  if (g_slotUpd < 0) g_slotUpd = DcsQv_ContextSlot("UpdateSubresource");
  void** vt = *reinterpret_cast<void***>(g_ctx);
  void* u = vt[g_slotUpd];
  g_updOurs = false;
  if (!d3ds::InPayload(u)) {
    g_origUpd = u;
    d3ds::WriteTablePointer(&vt[g_slotUpd], reinterpret_cast<void*>(&H_Upd));
    g_updOurs = true;
  }
  ptiming::g_unpred.store(p, std::memory_order_relaxed);
  g_ctx->SetPredication(p, FALSE);
}
void EndUnpred() {
  g_ctx->SetPredication(nullptr, FALSE);
  ptiming::g_unpred.store(nullptr, std::memory_order_relaxed);
  // The last upload of each buffer again, unpredicated: the buffers hold what they hold without W1, water or not.
  for (ptiming::UpRec& r : ptiming::g_upRec) {
    g_ctx->UpdateSubresource(r.d, r.sub, r.hasBox ? &r.box : nullptr, r.bytes.data(), r.rp, r.dp);
    r.d->Release();
  }
  ptiming::g_upRec.clear();
  if (g_updOurs) {
    void** vt = *reinterpret_cast<void***>(g_ctx);
    if (vt[g_slotUpd] == reinterpret_cast<void*>(&H_Upd)) d3ds::WriteTablePointer(&vt[g_slotUpd], g_origUpd);
    g_updOurs = false;
  }
}

// ---------------------------------------------------------------------------
// Per view, per frame (render thread)
// ---------------------------------------------------------------------------
uint64_t g_frame = ~0ull;
int g_view = -1;
enum St : uint8_t { kIdle, kWantRefr, kWantRivers, kWantSea, kStockRivers, kStockSea };
St g_st = kIdle;
void* g_pM = nullptr;
void* g_pR = nullptr;
void* g_pRiv = nullptr;
uint64_t g_execArg = 0;
bool g_testOk = false;    // the test hooks went in for this view
bool g_stockMode = true;  // views run stock until 90 water-free frames were seen
int g_dryFrames = 0;
int g_warm = 0;  // frames still run unpredicated after the key went on (start guard: the first verify frame of a flight missed water)
// Counters (read by the worker's log line)
std::atomic<uint64_t> g_cTested[kViews], g_cSkipped[kViews], g_cKept[kViews], g_cForced[kViews], g_cStock[kViews],
    g_cVerifyViol[kViews], g_cReasons[6], g_cSwitchStock{0}, g_cSwitchTest{0};
FILE* g_csv = nullptr;
std::wstring g_csvPath;

void NoOp(void*, uint64_t) {}
void BeginUnpred(ID3D11Predicate* p);
void EndUnpred();
// M's CPU side at its own slot, its GPU work under a predicate known FALSE: the constant buffers it uploads (the
// view's cbWaterParams: wave time, grid, matrices) are current for the test, which then sees what the real passes see.
void MPrepass(void* pass, uint64_t frame) {
  if (!g_false) return;
  BeginUnpred(g_false);
  ptiming::g_orig(pass, frame);
  EndUnpred();
}

inline FrameRec& Cur() { return g_ring[g_cur]; }

// Runs what is held back, unpredicated, before an unexpected pass (or at a mode change).
void Flush(uint8_t reason) {
  if (g_st == kIdle || g_st == kStockRivers || g_st == kStockSea) {
    if (g_st == kStockSea && g_cur >= 0 && g_view >= 0 && g_view < kViews && Cur().gtOn[g_view])
      g_ctx->End(Cur().r[g_view].gt);  // the stock view's query, opened at its RiversPass
    g_st = kIdle;
    return;
  }
  EndTest();
  if (g_cur >= 0 && g_view >= 0 && g_view < kViews) {
    FrameRec& f = Cur();
    if (g_st == kWantSea) g_ctx->End(f.r[g_view].pred), g_ctx->End(f.r[g_view].occ);
    f.state[g_view] = 2, f.reason[g_view] = reason;
  }
  g_cReasons[reason < 6 ? reason : 0].fetch_add(1, std::memory_order_relaxed);
  if (g_pM) ptiming::g_orig(g_pM, g_execArg);
  if (g_pR) ptiming::g_orig(g_pR, g_execArg);
  if (g_st == kWantSea && g_pRiv) ptiming::g_orig(g_pRiv, g_execArg);
  g_pM = g_pR = g_pRiv = nullptr;
  g_st = kIdle;
}

void TestRivers(void* pass, uint64_t frame) {
  FrameRec& f = Cur();
  Rec& r = f.r[g_view];
  g_unknown = false;
  g_ctx->Begin(r.pred);
  g_ctx->Begin(r.occ);
  g_testOk = BeginTest();
  if (g_testOk) {
    ptiming::g_orig(pass, frame);  // the test
    EndTest();
  }
  g_st = kWantSea;
}

void SeaBlock(void* pass, uint64_t frame) {
  FrameRec& f = Cur();
  Rec& r = f.r[g_view];
  if (g_testOk && BeginTest()) {
    ptiming::g_orig(pass, frame);  // the test
    EndTest();
  } else {
    g_testOk = false;
  }
  g_ctx->End(r.pred);
  g_ctx->End(r.occ);
  const bool verify = g_rMode == 2;
  const bool forced = !g_testOk || g_unknown || g_warm > 0;
  if (forced) {
    f.reason[g_view] = !g_testOk ? 2 : g_unknown ? 1 : 4;
    g_cReasons[f.reason[g_view]].fetch_add(1, std::memory_order_relaxed);
  }
  const bool predicated = !verify && !forced;
  f.state[g_view] = verify ? 3 : forced ? 2 : 1;
  if (predicated) BeginUnpred(r.pred);
  if (g_pM) ptiming::g_orig(g_pM, g_execArg);
  if (g_pR) ptiming::g_orig(g_pR, g_execArg);
  if (verify) g_ctx->Begin(r.gt), f.gtOn[g_view] = true;
  if (g_pRiv) ptiming::g_orig(g_pRiv, g_execArg);
  ptiming::g_orig(pass, frame);  // the real SeaPass (its end callbacks follow in ptiming::Hook)
  if (verify) g_ctx->End(r.gt);
  if (predicated) EndUnpred();
  g_pM = g_pR = g_pRiv = nullptr;
  g_st = kIdle;
}

// Stock-mode views: the real Rivers+Sea samples, for the switch back to testing.
void StockRivers(void* pass, uint64_t frame) {
  FrameRec& f = Cur();
  g_ctx->Begin(f.r[g_view].gt);
  f.gtOn[g_view] = true;
  ptiming::g_orig(pass, frame);
  g_st = kStockSea;
}
void StockSea(void* pass, uint64_t frame) {
  ptiming::g_orig(pass, frame);
  FrameRec& f = Cur();
  if (f.gtOn[g_view]) g_ctx->End(f.r[g_view].gt);
  g_st = kIdle;
}

// Reads the frames whose queries are done (never waits). Water seen -> stock views; 90 dry frames -> test again.
void Poll() {
  for (int k = 1; k < kRing; ++k) {
    FrameRec& f = g_ring[(g_cur - k + kRing) % kRing];
    if (!f.used) continue;
    bool ready = true, water = false;
    uint64_t occ[kViews] = {}, gt[kViews] = {};
    BOOL pr[kViews] = {};
    for (int v = 0; v < kViews && ready; ++v) {
      if (!f.state[v]) continue;
      const uint8_t s = f.state[v];
      if (s != 4 && s != 5) {
        if (g_ctx->GetData(f.r[v].occ, &occ[v], sizeof(uint64_t), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) ready = false;
        else if (g_ctx->GetData(f.r[v].pred, &pr[v], sizeof(BOOL), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) ready = false;
      }
      if (ready && f.gtOn[v] && g_ctx->GetData(f.r[v].gt, &gt[v], sizeof(uint64_t), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
        ready = false;
    }
    if (!ready) {
      if (k >= kRing - 2) f.used = false;  // too old: dropped
      continue;
    }
    for (int v = 0; v < kViews; ++v) {
      const uint8_t s = f.state[v];
      if (!s) continue;
      if (s == 4) {
        g_cStock[v].fetch_add(1, std::memory_order_relaxed);
        if (gt[v]) water = true;
      } else if (s == 5) {  // temporal skip (mode 3): water here was drawn with a stale mask and refraction
        g_cTested[v].fetch_add(1, std::memory_order_relaxed);
        g_cSkipped[v].fetch_add(1, std::memory_order_relaxed);
        if (gt[v]) water = true, g_cVerifyViol[v].fetch_add(1, std::memory_order_relaxed);
      } else {
        g_cTested[v].fetch_add(1, std::memory_order_relaxed);
        if (s == 2) g_cForced[v].fetch_add(1, std::memory_order_relaxed);
        else if (pr[v]) g_cKept[v].fetch_add(1, std::memory_order_relaxed);
        else g_cSkipped[v].fetch_add(1, std::memory_order_relaxed);
        if (occ[v] || (s == 3 && gt[v])) water = true;
        if (s == 3 && !occ[v] && gt[v]) g_cVerifyViol[v].fetch_add(1, std::memory_order_relaxed);
      }
      if (g_csv)
        fprintf(g_csv, "%llu,%d,%u,%u,%llu,%llu,%d\n", static_cast<unsigned long long>(f.frame), v, s, f.reason[v],
                static_cast<unsigned long long>(occ[v]), static_cast<unsigned long long>(gt[v]), s == 4 ? -1 : (pr[v] ? 1 : 0));
    }
    if (g_rMode == 1 || g_rMode == 3) {
      if (water) {
        if (!g_stockMode) g_cSwitchStock.fetch_add(1, std::memory_order_relaxed);
        g_stockMode = true, g_dryFrames = 0;
      } else if (g_stockMode && ++g_dryFrames >= 90) {
        g_stockMode = false;
        g_cSwitchTest.fetch_add(1, std::memory_order_relaxed);
      }
    }
    f.used = false;
  }
}

void NewFrame(uint64_t frame) {
  if (g_st != kIdle) Flush(3);
  g_frame = frame;
  g_view = -1;
  if (g_warm > 0) --g_warm;
  Poll();
  g_cur = (g_cur + 1) % kRing;
  FrameRec& f = g_ring[g_cur];
  if (f.used) f.used = false;  // never read back in time: dropped
  f.used = true, f.frame = frame;
  memset(f.state, 0, sizeof(f.state)), memset(f.reason, 0, sizeof(f.reason)), memset(f.gtOn, 0, sizeof(f.gtOn));
}

ExecFn Intercept(void* pass, uint64_t frame) {
  const int ov = ptiming::g_w1Override.load(std::memory_order_relaxed);
  const int want = ov >= 0 ? ov : g_mode.load(std::memory_order_relaxed);
  if (want != g_rMode) {
    if (g_st != kIdle) Flush(3);
    g_rMode = want;
    g_stockMode = false;  // stock views only after water was seen
    g_warm = 3;
    g_dryFrames = 0;
    if (g_csv && want != 2) fclose(g_csv), g_csv = nullptr;
    if (!g_csv && want == 2 && !g_csvPath.empty()) {
      _wfopen_s(&g_csv, g_csvPath.c_str(), L"a");
      if (g_csv) fprintf(g_csv, "frame,view,state,reason,test_samples,real_samples,predicate\n");
    }
  }
  if (!g_rMode) return nullptr;
  const PK k = KindOf(pass);
  const uint64_t fr = ptiming::g_execFrame.load(std::memory_order_relaxed);
  if (fr != g_frame) {
    if (!EnsureDevice()) return nullptr;
    NewFrame(fr);
  }
  if (g_rMode == 3 && ((g_st == kStockRivers && k != kRefr && k != kRivers) || (g_st == kStockSea && k != kSea)))
    Flush(3);
  // Anything but the next expected pass: what is held back runs now, unpredicated.
  if (g_rMode != 3 &&
      ((g_st == kWantRefr && k != kRefr) || (g_st == kWantRivers && k != kRivers) || (g_st == kWantSea && k != kSea) ||
       (g_st == kStockRivers && k != kRivers) || (g_st == kStockSea && k != kSea)))
    Flush(3);
  if (g_rMode == 3) {  // DEVELOPMENT ONLY, measure: temporal skip (NOT zero-late; see the header)
    switch (k) {
      case kMask:
        if (++g_view >= kViews) return nullptr;
        Cur().state[g_view] = g_stockMode ? 4 : 5;
        g_st = kStockRivers;
        return g_stockMode ? nullptr : &NoOp;
      case kRefr:
        return g_st == kStockRivers && Cur().state[g_view] == 5 ? &NoOp : nullptr;
      case kRivers:
        return g_st == kStockRivers ? &StockRivers : nullptr;
      case kSea:
        return g_st == kStockSea ? &StockSea : nullptr;
      default:
        return nullptr;
    }
  }
  switch (k) {
    case kMask:
      if (++g_view >= kViews) return nullptr;
      g_execArg = frame;
      if (g_stockMode && g_rMode == 1) {
        Cur().state[g_view] = 4;
        g_st = kStockRivers;
        return nullptr;
      }
      g_pM = pass, g_st = kWantRefr;
      return &MPrepass;
    case kRefr:
      if (g_st != kWantRefr) return nullptr;
      g_pR = pass, g_st = kWantRivers;
      return &NoOp;
    case kRivers:
      if (g_st == kStockRivers) return &StockRivers;
      if (g_st != kWantRivers) return nullptr;
      g_pRiv = pass;
      return &TestRivers;
    case kSea:
      if (g_st == kStockSea) return &StockSea;
      if (g_st != kWantSea) return nullptr;
      return &SeaBlock;
    default:
      return nullptr;
  }
}

// Worker thread: the key (kill switch applied by the caller).
void SetMode(int m, const std::wstring& csvPath) {
  if (m == g_mode.load()) return;
  if (m && !ptiming::g_orig) ptiming::Install();
  if (m && !ptiming::g_orig) {
    Log("water skip: [Water] SkipHiddenWater=%d not applied (the pass execute hook is not installed)", m);
    return;
  }
  if (g_csvPath.empty()) g_csvPath = csvPath;
  g_mode = m;
  if (m) ptiming::g_intercept.store(&Intercept);
  Log("water skip: [Water] SkipHiddenWater=%d (%s)", m,
      m == 0 ? "off" : m == 1 ? "on: a view's water mask and refraction are drawn only when its water test sees water"
      : m == 2 ? "verify: the test runs and is logged, nothing is skipped"
               : "DEVELOPMENT ONLY: temporal skip while no water was seen for 90 frames (not zero-late)");
}

// Worker thread, every few seconds while on: per view tested / skipped / kept / forced / stock frames.
void LogCounters() {
  static uint64_t last = 0;
  uint64_t tot = 0;
  for (int v = 0; v < kViews; ++v) tot += g_cTested[v].load() + g_cStock[v].load();
  if (tot == last) return;
  last = tot;
  char t[512];
  int n = snprintf(t, sizeof(t), "water skip: per view tested/skipped/kept/forced/stock");
  for (int v = 0; v < kViews; ++v)
    n += snprintf(t + n, sizeof(t) - n, " | v%d %llu/%llu/%llu/%llu/%llu", v, (unsigned long long)g_cTested[v].load(),
                  (unsigned long long)g_cSkipped[v].load(), (unsigned long long)g_cKept[v].load(),
                  (unsigned long long)g_cForced[v].load(), (unsigned long long)g_cStock[v].load());
  Log("%s; forced: unknown draw %llu, hook taken %llu, pass order %llu, start %llu; switches to stock %llu (water seen), to test %llu "
      "(90 dry frames); verify: real water while the test saw none %llu/%llu/%llu/%llu",
      t, (unsigned long long)g_cReasons[1].load(), (unsigned long long)g_cReasons[2].load(), (unsigned long long)g_cReasons[3].load(), (unsigned long long)g_cReasons[4].load(),
      (unsigned long long)g_cSwitchStock.load(), (unsigned long long)g_cSwitchTest.load(), (unsigned long long)g_cVerifyViol[0].load(),
      (unsigned long long)g_cVerifyViol[1].load(), (unsigned long long)g_cVerifyViol[2].load(), (unsigned long long)g_cVerifyViol[3].load());
}

// Payload stop: the intercept out; a view in flight finishes through its own path (Flush on the next pass).
void Shutdown() {
  if (!ptiming::g_intercept.load()) return;
  g_mode = 0;
  for (int i = 0; i < 20 && (g_rMode || g_st != kIdle); ++i) Sleep(10);  // the render thread flushes at its next pass
  ptiming::g_intercept.store(nullptr);
}

}  // namespace w1
