// Tests for late_run.h ([D3D] LateDrawRuns).
//  1. Pure: the cursor over the live list, item classes, the line.
//  2. DCS's own Apply (the relocated dx11backend.dll of fx_skip_test.h) against the short one: random FX passes, random
//     changes between two Applies; the simulated context, the uploads and every byte of memory must end the same.
//  3. WARP: DCS's own Apply on a real context, blended draws through the lever's real hooks. The image with the lever on must
//     be the image with it off, for every order of the items, with state changed by foreign items, by a context reset and
//     by a list that changes during the pass. Controls: another order gives another image; a state change nobody can see
//     gives another image unchecked, and is caught, repaired and latched off by the check.
#pragma once

#include <wrl/client.h>

namespace lrtest {

namespace lr = laterun;
namespace fs = fxskip;
using fs::At;

// ---------------------------------------------------------------------------
// 1. Pure
// ---------------------------------------------------------------------------

void Pure() {
  void* it[6] = {&it[0], &it[1], &it[2], &it[3], &it[4], &it[5]};
  std::vector<void*> v = {it[0], it[1], it[5], it[0], it[2]};
  void* raw[3] = {v.data(), v.data() + v.size(), nullptr};
  lr::Cursor c;
  c.vec = raw;
  bool ok = !lr::Step(c, it[0]) && lr::Step(c, it[1]);  // the first never continues anything
  ok = ok && !lr::Step(c, it[0]) && c.at == 3;           // it[5] (another class) lies between
  ok = ok && lr::Step(c, it[2]) && c.at == 4;
  ok = ok && !lr::Step(c, it[3]) && c.at == 4;  // not in the list: the cursor stays
  Check(ok, "late runs: an item continues the chain only right after the last one in the live list");
  v.push_back(it[4]);
  raw[0] = v.data(), raw[1] = v.data() + v.size();
  ok = lr::Step(c, it[4]);
  v.insert(v.begin(), it[5]);  // the list grew in front: the index points elsewhere
  v.push_back(it[3]);
  raw[0] = v.data(), raw[1] = v.data() + v.size();
  ok = ok && !lr::Step(c, it[3]);
  Check(ok, "late runs: a list that grew, moved or shifted during the pass is read again, never trusted");
  c = lr::Cursor{};
  Check(!lr::Step(c, it[0]) && !lr::Step(c, it[1]), "late runs: without a list no item continues a chain");
  Check(lr::WatchOf("HMD0OverlayHDRPass") == lr::kWHud && lr::WatchOf("AuxColorPass3") == lr::kWDisplay &&
            lr::WatchOf("TransparentPass") < 0,
        "late runs: HUD and display passes by name");
  Check(lr::LateIndex(fwdreccount::KindOfName("F0TransparentPass")) == 0 &&
            lr::LateIndex(fwdreccount::KindOfName("TransparentCockpitPass")) == 1 &&
            lr::LateIndex(fwdreccount::KindOfName("F0TransparentDecalPass")) == 2 &&
            lr::LateIndex(fwdreccount::KindOfName("F0OpaquePass")) < 0 &&
            lr::LateIndex(fwdreccount::KindOfName("MirrorTransparentPass")) < 0,
        "late runs: exactly the three transparent passes");
  lr::Counters d{};
  d.items[0] = 1000, d.eligible = 640, d.lean = 620, d.nStock = 20, d.cycStock = 20 * 900, d.nLean = 20, d.cycLean = 20 * 300;
  d.no[lr::kNoFirst] = 360;
  const std::string s = lr::FormatLine(d, 10, 10, 3e9, 1, false);
  Check(s.find("SAVED 12 us/frame") != std::string::npos && s.find("new state 36") != std::string::npos,
        "late runs: the line's saving is (stock - short) x short Applies");
}

// ---------------------------------------------------------------------------
// 2. DCS's Apply against the short one, on a simulated context
// ---------------------------------------------------------------------------

struct Sim {
  void *blend, *depth, *raster, *hs, *ds;
  float factor[4];
  UINT mask, ref;
  void* shader[5];
  void* cb[5][32];
  void* samp[5][32];
  void* srv[5][160];
};
Sim g_sim;
struct Up {
  void* res;
  const void* data;
  uint32_t first;
  bool operator==(const Up& o) const { return res == o.res && data == o.data && first == o.first; }
};
std::vector<Up> g_ups;
int g_calls = 0;

void STDMETHODCALLTYPE SBlend(void*, void* s, const float* f, UINT m) { ++g_calls, g_sim.blend = s, memcpy(g_sim.factor, f, 16), g_sim.mask = m; }
void STDMETHODCALLTYPE SDepth(void*, void* s, UINT r) { ++g_calls, g_sim.depth = s, g_sim.ref = r; }
void STDMETHODCALLTYPE SRaster(void*, void* s) { ++g_calls, g_sim.raster = s; }
void STDMETHODCALLTYPE SUpdate(void*, void* r, UINT, const void*, const void* d, UINT, UINT) { g_ups.push_back({r, d, *static_cast<const uint32_t*>(d)}); }
void STDMETHODCALLTYPE SHs(void*, void* s, void* const*, UINT) { ++g_calls, g_sim.shader[3] = s; }
void STDMETHODCALLTYPE SDs(void*, void* s, void* const*, UINT) { ++g_calls, g_sim.shader[4] = s; }
template <int K>
void STDMETHODCALLTYPE SShader(void*, void* s, void* const*, UINT) { ++g_calls, g_sim.shader[K] = s; }
template <int K>
void STDMETHODCALLTYPE SCb(void*, UINT s, UINT n, void* const* v) { ++g_calls; for (UINT i = 0; i < n; ++i) g_sim.cb[K][s + i] = v[i]; }
template <int K>
void STDMETHODCALLTYPE SSamp(void*, UINT s, UINT n, void* const* v) { ++g_calls; for (UINT i = 0; i < n; ++i) g_sim.samp[K][s + i] = v[i]; }
template <int K>
void STDMETHODCALLTYPE SSrv(void*, UINT s, UINT n, void* const* v) { ++g_calls; for (UINT i = 0; i < n; ++i) g_sim.srv[K][s + i] = v[i]; }
#define LR_ROW(K) {reinterpret_cast<void*>(&SShader<K>), reinterpret_cast<void*>(&SCb<K>), reinterpret_cast<void*>(&SSamp<K>), reinterpret_cast<void*>(&SSrv<K>), nullptr}
void* g_simTables[5][5] = {LR_ROW(0), LR_ROW(1), LR_ROW(2), LR_ROW(3), LR_ROW(4)};
#undef LR_ROW

// What DCS may do to an FX pass between two draws (and what it must not go unnoticed by).
void Mutate(fxstest::World& w, int n) {
  using fxstest::Rand;
  for (int i = 0; i < n; ++i) {
    const int k = Rand() % fs::kStages;
    uint8_t* blk = At<uint8_t*>(w.pass, fs::kStageOff[k]);
    switch (Rand() % 12) {
      case 0: case 1: case 2:  // new constants
        if (blk && At<uint32_t>(blk, fs::kBCbN)) {
          uint8_t* dep = At<uint8_t*>(blk, fs::kBCb);
          uint8_t* cb = At<uint8_t**>(dep, fs::kDFx)[0];
          At<uint32_t>(At<uint8_t*>(cb, fs::kCbBytes), 0) = Rand();
          At<uint8_t>(cb, fs::kCbFlags) |= 1;
        }
        break;
      case 3: case 4:  // another buffer object (SetConstantBuffer)
        if (blk && At<uint32_t>(blk, fs::kBCbN)) At<uint64_t*>(At<uint8_t*>(blk, fs::kBCb), fs::kDBound)[0] = 0x7100000 + Rand() % 4 * 16;
        break;
      case 5: case 6: case 7:  // another texture
        if (blk && At<uint32_t>(blk, fs::kBSrvN)) {
          uint8_t* dep = At<uint8_t*>(blk, fs::kBSrv);
          if (At<uint32_t>(dep, fs::kDCount)) *At<uint64_t**>(dep, fs::kDFx)[0] = Rand() % 5 ? 0x9000000 + Rand() % 5 * 0x40 : 0;
        }
        break;
      case 8:  // a state object, the factor, the reference
        if (uint8_t* b = At<uint8_t*>(w.pass, fs::kPBlendBlk)) At<uint64_t>(b, fs::kSbObj) = 0x5000000 + Rand() % 4 * 16;
        break;
      case 9:
        if (Rand() % 2) At<float>(w.pass, fs::kPFactor + 4) = static_cast<float>(Rand() % 3);
        else At<uint32_t>(w.pass, fs::kPRef) = Rand() % 3;
        break;
      case 10:  // a sampler or a shader
        if (blk && At<uint32_t>(blk, fs::kBSampN) && Rand() % 2) At<uint64_t*>(At<uint8_t*>(blk, fs::kBSamp), fs::kDBound)[0] = 0x5100000 + Rand() % 4 * 16;
        else if (blk && k < 3) At<uint64_t>(blk, fs::kBShader) = 0x3000000 + Rand() % 3 * 16;
        break;
      default:  // a variable a record depends on was written
        if (At<uint32_t>(w.pass, fs::kPAssignN)) {
          uint8_t* rec = At<uint8_t*>(w.pass, fs::kPAssign);
          At<uint64_t>(At<uint8_t**>(rec, fs::kRecDeps)[0], fs::kVarMod) = At<uint64_t>(w.fx, fs::kETimer) + Rand() % 2;
        }
    }
  }
}

struct Image {
  uint8_t* img = nullptr;
  fs::Resolved res;
  fs::ApplyFn stock = nullptr;
};
void* g_rendererSlot = nullptr;
Image g_img;

bool LoadBackend() {
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("late runs (real dx11backend Apply)");
    return false;
  }
  size_t size = 0;
  g_img.img = fxstest::CopyImage(dcsinstall::Bin() + L"dx11backend.dll", size);
  if (!g_img.img) {
    QvSkip("late runs: dx11backend.dll not mapped\n");
    return false;
  }
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;
  const char* why;
  {
    resolve::Engine e(resolve::gen::kManifest);
    why = fs::ResolveIn(e, g_img.img, &g_img.res);
  }
  resolve::cache::g_disabled = saved;
  Check(!why, "late runs: dx11backend's places found by content");
  if (why) return false;
  *reinterpret_cast<void**>(g_img.img + resolve::pe::RipTarget(g_img.img, g_img.res.getter + 3, 0)) = &g_rendererSlot;
  g_img.stock = reinterpret_cast<fs::ApplyFn>(g_img.img + g_img.res.apply);
  return true;
}

void RealApply() {
  using fxstest::Rand;
  fxstest::InitCtx();
  void* savedVt[0x100];
  void* savedTables[5][5];
  memcpy(savedVt, fxstest::g_ctxVt, sizeof(savedVt));
  memcpy(savedTables, fxstest::g_tables, sizeof(savedTables));
  memcpy(fxstest::g_tables, g_simTables, sizeof(g_simTables));
  auto& vt = fxstest::g_ctxVt;
  vt[0x118 / 8] = reinterpret_cast<void*>(&SBlend), vt[0x120 / 8] = reinterpret_cast<void*>(&SDepth);
  vt[0x158 / 8] = reinterpret_cast<void*>(&SRaster), vt[0x180 / 8] = reinterpret_cast<void*>(&SUpdate);
  vt[0x1e0 / 8] = reinterpret_cast<void*>(&SHs), vt[0x200 / 8] = reinterpret_cast<void*>(&SDs);
  static fxstest::Arena a;
  static uint8_t before[sizeof(a.mem)], after[sizeof(a.mem)];
  static lr::Plan p;
  int worlds = 0, noPlan = 0, shortRuns = 0, stockRuns = 0, leaks = 0, leakSeen = 0;
  int why[lr::kNoCount] = {};
  uint64_t callsStock = 0, callsShort = 0;
  bool state = true, bytes = true, uploads = true;
  const auto srv = reinterpret_cast<fs::SrvFn>(fs::Via5(g_img.img + g_img.res.sites[3]));
  for (int i = 0; i < 20000 && state && bytes && uploads; ++i) {
    fxstest::World w = fxstest::MakeWorld(a, {});
    g_rendererSlot = w.r;
    memset(&g_sim, 0, sizeof(g_sim));
    for (int k = 0; k < fs::kStages; ++k)  // the renderer's cache is what the context has, as in DCS
      memcpy(g_sim.srv[k], w.r + fs::kRSrvCache + fs::kStageIdx[k] * fs::kRSrvStride, fs::kMaxSlots * sizeof(void*));
    if (!lr::Build(w.pass, w.rs, p)) {
      ++noPlan;
      continue;
    }
    ++worlds;
    g_img.stock(w.pass, 0, &fxstest::g_ctx, w.rs);
    lr::Snap(p);
    for (int step = 0; step < 6 && state && bytes && uploads; ++step) {
      Mutate(w, Rand() % 4);
      const Sim simBefore = g_sim;
      memcpy(before, a.mem, a.used);
      g_ups.clear();
      g_calls = 0;
      g_img.stock(w.pass, 0, &fxstest::g_ctx, w.rs);
      const int cs = g_calls;
      const Sim simStock = g_sim;
      const std::vector<Up> upsStock = g_ups;
      memcpy(after, a.mem, a.used);
      memcpy(a.mem, before, a.used);
      const lr::No no = lr::May(p, w.r);
      why[no]++;
      if (no != lr::kNoOk) {
        ++stockRuns;
        g_sim = simBefore;
        g_img.stock(w.pass, 0, &fxstest::g_ctx, w.rs);
        lr::Snap(p);
        continue;
      }
      // Control: a foreign change nobody reports must show in this comparison (or the test sees nothing).
      if (Rand() % 8 == 0 && At<uint8_t*>(w.pass, fs::kPBlendBlk)) {
        const std::vector<uint8_t> keep(a.mem, a.mem + a.used);
        const lr::Plan pk = p;
        lr::RunCount rc{};
        g_sim = simBefore;
        g_sim.blend = reinterpret_cast<void*>(uintptr_t{0x666});
        lr::Run(p, &fxstest::g_ctx, w.r, srv, rc);
        ++leaks, leakSeen += memcmp(&g_sim, &simStock, sizeof(Sim)) != 0;
        memcpy(a.mem, keep.data(), keep.size());
        p = pk;
      }
      g_sim = simBefore;
      g_ups.clear();
      g_calls = 0;
      lr::RunCount rc{};
      lr::Run(p, &fxstest::g_ctx, w.r, srv, rc);
      ++shortRuns;
      callsStock += cs, callsShort += g_calls;
      state = memcmp(&g_sim, &simStock, sizeof(Sim)) == 0;
      uploads = g_ups == upsStock;
      bytes = memcmp(a.mem, after, a.used) == 0;
      if (!state || !uploads || !bytes) {
        size_t at = 0;
        const auto *x = reinterpret_cast<const uint8_t*>(&g_sim), *y = reinterpret_cast<const uint8_t*>(&simStock);
        while (at < sizeof(Sim) && x[at] == y[at]) ++at;
        size_t m = 0;
        while (m < a.used && a.mem[m] == after[m]) ++m;
        printf("     late runs world %d step %d: context %d (byte %zu; blend 0, shader %zu, cb %zu, samp %zu, srv %zu), uploads %d, "
               "bytes %d (pass %+lld, renderer %+lld)\n",
               i, step, state, at, offsetof(Sim, shader), offsetof(Sim, cb), offsetof(Sim, samp), offsetof(Sim, srv), uploads, bytes,
               static_cast<long long>(a.mem + m - w.pass), static_cast<long long>(a.mem + m - w.r));
        for (int k = 0; k < fs::kStages; ++k)
          if (const uint8_t* blk = At<uint8_t*>(w.pass, fs::kStageOff[k]))
            for (uint32_t d = 0; d < At<uint32_t>(blk, fs::kBCbN); ++d) {
              const uint8_t* dep = At<uint8_t*>(blk, fs::kBCb) + d * fs::kDepSize;
              printf("       stage %d CB dependency %u: slots %u + %u\n", k, d, At<uint32_t>(dep, 0), At<uint32_t>(dep, 4));
            }
      }
    }
  }
  memcpy(fxstest::g_ctxVt, savedVt, sizeof(savedVt));
  memcpy(fxstest::g_tables, savedTables, sizeof(savedTables));
  char what[400];
  snprintf(what, sizeof(what),
           "late runs: the short Apply leaves the context, the uploads and every byte as DCS's own Apply does (%d FX passes, %d "
           "without a plan, %d short, %d left to stock; %.1f state calls -> %.1f)",
           worlds, noPlan, shortRuns, stockRuns, shortRuns ? static_cast<double>(callsStock) / shortRuns : 0.0,
           shortRuns ? static_cast<double>(callsShort) / shortRuns : 0.0);
  Check(state && uploads && bytes && worlds > 5000 && shortRuns > 10000 && callsShort < callsStock / 2, what);
  Check(why[lr::kNoState] > 500 && why[lr::kNoRecord] > 500, "late runs: changed state and written record variables go to stock");
  Check(leaks > 500 && leakSeen == leaks, "late runs: control: an unreported foreign blend state shows in that comparison every time");
}

// ---------------------------------------------------------------------------
// 3. WARP
// ---------------------------------------------------------------------------

template <class T>
using Com = Microsoft::WRL::ComPtr<T>;
constexpr UINT kSize = 64;

enum Act : int { kDraw, kForeign, kReset, kHidden, kGrow };
struct Item {  // self: what gb_count.h's hook gets; the offsets the lever reads, then the test's own
  uint8_t sr[0x80];
  uint8_t item[0x20];
  void* mat[1];
  int act;
  int fx;       // FX pass
  int tex;
  bool swapCb;  // the tint buffer is another object
  float color[4];
  float rect[4];
};

struct Rig {
  Com<ID3D11Device> dev;
  Com<ID3D11DeviceContext> ctx;
  Com<ID3D11Texture2D> rt, rb;
  Com<ID3D11RenderTargetView> rtv;
  Com<ID3D11VertexShader> vs;
  Com<ID3D11PixelShader> ps[2], bad;
  Com<ID3D11BlendState> blend[2], badBlend;
  Com<ID3D11DepthStencilState> depth;
  Com<ID3D11RasterizerState> raster;
  Com<ID3D11SamplerState> samp;
  Com<ID3D11Buffer> cb, tint[2];
  Com<ID3D11ShaderResourceView> srv[3];
  fxstest::Arena a;
  uint8_t *fx = nullptr, *r = nullptr, *pass[3] = {}, *cbFx = nullptr, *tintFx = nullptr;
  void** texVar = nullptr;
  void* tables[2][5] = {};
  std::vector<void*> list;
  void* vec[3] = {};
  uint8_t passObj[0x100] = {}, node[0x40] = {}, graph[0x440] = {};
  void* graphPtr = nullptr;
  int modelVt = 0, glassVt = 0, otherVt = 0, draws = 0, applies = 0;
  void** grow = nullptr;
  Item* extra = nullptr;
};
Rig* g_rig = nullptr;

const char kHlsl[] =
    "cbuffer P : register(b0) { float4 color; float4 rect; };\n"
    "cbuffer T : register(b1) { float4 tint; };\n"
    "Texture2D t0 : register(t0); SamplerState s0 : register(s0);\n"
    "struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };\n"
    "O vs(uint i : SV_VertexID) { O o; float2 c = float2(i & 1, i >> 1); o.uv = c;\n"
    "  o.p = float4(lerp(rect.xy, rect.zw, c), 0.5, 1); return o; }\n"
    "float4 ps0(O i) : SV_Target { return color * tint * t0.Sample(s0, i.uv); }\n"
    "float4 ps1(O i) : SV_Target { return float4(color.zyx * i.uv.xyx, color.a) + 0.25 * tint * t0.Sample(s0, i.uv); }\n"
    "float4 psb(O i) : SV_Target { return float4(1, 0, 1, 1); }\n";

bool MakeRig(Rig& g) {
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g.dev, nullptr, &g.ctx)))
    return false;
  HMODULE dll = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  const auto compile = dll ? reinterpret_cast<pD3DCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
  if (!compile) return false;
  auto blob = [&](const char* entry, const char* target) {
    Com<ID3DBlob> b;
    compile(kHlsl, sizeof(kHlsl) - 1, nullptr, nullptr, nullptr, entry, target, 0, 0, &b, nullptr);
    return b;
  };
  auto v = blob("vs", "vs_5_0"), p0 = blob("ps0", "ps_5_0"), p1 = blob("ps1", "ps_5_0"), pb = blob("psb", "ps_5_0");
  if (!v || !p0 || !p1 || !pb) return false;
  g.dev->CreateVertexShader(v->GetBufferPointer(), v->GetBufferSize(), nullptr, &g.vs);
  g.dev->CreatePixelShader(p0->GetBufferPointer(), p0->GetBufferSize(), nullptr, &g.ps[0]);
  g.dev->CreatePixelShader(p1->GetBufferPointer(), p1->GetBufferSize(), nullptr, &g.ps[1]);
  g.dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &g.bad);
  D3D11_TEXTURE2D_DESC td{kSize, kSize, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
  g.dev->CreateTexture2D(&td, nullptr, &g.rt);
  g.dev->CreateRenderTargetView(g.rt.Get(), nullptr, &g.rtv);
  td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  g.dev->CreateTexture2D(&td, nullptr, &g.rb);
  for (int i = 0; i < 3; ++i) {
    const float px[4] = {i == 0 ? 1.0f : 0.3f, i == 1 ? 1.0f : 0.2f, i == 2 ? 1.0f : 0.4f, 0.8f};
    D3D11_TEXTURE2D_DESC sd{1, 1, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_SUBRESOURCE_DATA dd{px, 16, 0};
    Com<ID3D11Texture2D> t;
    g.dev->CreateTexture2D(&sd, &dd, &t);
    g.dev->CreateShaderResourceView(t.Get(), nullptr, &g.srv[i]);
  }
  for (int i = 0; i < 3; ++i) {
    D3D11_BLEND_DESC bd{};
    auto& rt = bd.RenderTarget[0];
    rt = {TRUE, D3D11_BLEND_SRC_ALPHA, i == 0 ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE,
          D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, 0xf};
    if (i == 2) rt.BlendEnable = FALSE;
    g.dev->CreateBlendState(&bd, i < 2 ? &g.blend[i] : &g.badBlend);
  }
  D3D11_DEPTH_STENCIL_DESC dd{};
  g.dev->CreateDepthStencilState(&dd, &g.depth);
  D3D11_RASTERIZER_DESC rd{};
  rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = D3D11_CULL_NONE, rd.DepthClipEnable = TRUE;
  g.dev->CreateRasterizerState(&rd, &g.raster);
  D3D11_SAMPLER_DESC sd{};
  sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
  sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
  g.dev->CreateSamplerState(&sd, &g.samp);
  D3D11_BUFFER_DESC cd{32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
  g.dev->CreateBuffer(&cd, nullptr, &g.cb);
  cd.ByteWidth = 16;
  for (int i = 0; i < 2; ++i) {
    const float t[4] = {i ? 0.4f : 1.0f, 1.0f, i ? 1.0f : 0.6f, 1.0f};
    D3D11_SUBRESOURCE_DATA d{t, 0, 0};
    g.dev->CreateBuffer(&cd, &d, &g.tint[i]);
  }
  // The effect: one timer, one renderer cache, three FX passes over two blend states and two pixel shaders.
  fxstest::Arena& a = g.a;
  g.fx = a.Get(0x200);
  At<uint64_t>(g.fx, fs::kETimer) = 1000;
  g.r = a.Get(fs::kRSrvCache + 6 * fs::kRSrvStride);
  At<void*>(g.r, fs::kRCtx) = g.ctx.Get();
  auto makeCb = [&](void* buf, uint32_t size) {
    uint8_t* c = a.Get(0x60);
    At<void*>(c, fs::kCbBuffer) = buf;
    At<uint8_t*>(c, fs::kCbBytes) = a.Get(size);
    At<uint32_t>(c, fs::kCbSize) = size;
    return c;
  };
  g.cbFx = makeCb(g.cb.Get(), 32);
  g.tintFx = makeCb(g.tint[0].Get(), 16);
  g.texVar = reinterpret_cast<void**>(a.Get(8));
  auto state = [&](void* obj, bool user) {
    uint8_t* b = a.Get(0x30);
    At<uint8_t>(b, fs::kSbFlags) = user;
    At<uint32_t>(b, fs::kSbAssignN) = 2;
    At<uint8_t*>(b, fs::kSbAssign) = fxstest::MakeRecs(a, 2, 1000, true);
    At<void*>(b, fs::kSbObj) = obj;
    return b;
  };
  auto deps = [&](uint32_t start, std::initializer_list<void*> fx, std::initializer_list<void*> bound, uint8_t* at) {
    void** f = reinterpret_cast<void**>(a.Get(8 * fx.size()));
    void** b = reinterpret_cast<void**>(a.Get(8 * fx.size()));
    std::copy(fx.begin(), fx.end(), f);
    std::copy(bound.begin(), bound.end(), b);
    At<uint32_t>(at, fs::kDStart) = start, At<uint32_t>(at, fs::kDCount) = static_cast<uint32_t>(fx.size());
    At<void**>(at, fs::kDFx) = f, At<void**>(at, fs::kDBound) = b;
  };
  for (int i = 0; i < 3; ++i) {
    uint8_t* p = g.pass[i] = a.Get(0x110);
    At<uint8_t*>(p, fs::kPEffect) = g.fx;
    At<uint32_t>(p, fs::kPAssignN) = 2;
    At<uint8_t*>(p, fs::kPAssign) = fxstest::MakeRecs(a, 2, 1000, true);
    At<uint32_t>(p, fs::kPMask) = 0xffffffffu;
    At<uint8_t*>(p, fs::kPBlendBlk) = state(g.blend[i == 1].Get(), true);
    At<uint8_t*>(p, fs::kPDepthBlk) = state(g.depth.Get(), false);
    At<uint8_t*>(p, fs::kPRasterBlk) = state(g.raster.Get(), false);
    for (int k = 0; k < 2; ++k) {
      uint8_t* b = a.Get(0x80);
      At<uint8_t*>(p, fs::kStageOff[k]) = b;
      At<void**>(b, fs::kBTable) = g.tables[k];
      At<void*>(b, fs::kBShader) = k == 0 ? static_cast<void*>(g.vs.Get()) : g.ps[i == 2].Get();
      At<uint32_t>(b, fs::kBCbN) = 1;
      At<uint8_t*>(b, fs::kBCb) = a.Get(fs::kDepSize);
      if (k == 0) {
        deps(0, {g.cbFx}, {g.cb.Get()}, At<uint8_t*>(b, fs::kBCb));
        continue;
      }
      deps(0, {g.cbFx, g.tintFx}, {g.cb.Get(), g.tint[0].Get()}, At<uint8_t*>(b, fs::kBCb));
      At<uint32_t>(b, fs::kBSampN) = 1;
      At<uint8_t*>(b, fs::kBSamp) = a.Get(fs::kDepSize);
      deps(0, {state(g.samp.Get(), false)}, {g.samp.Get()}, At<uint8_t*>(b, fs::kBSamp));
      At<uint32_t>(b, fs::kBSrvN) = 1;
      At<uint8_t*>(b, fs::kBSrv) = a.Get(fs::kDepSize);
      deps(0, {g.texVar}, {nullptr}, At<uint8_t*>(b, fs::kBSrv));
    }
  }
  // The pass object, the render graph and its item vector.
  const char name[] = "F0TransparentPass";
  At<uint64_t>(g.passObj, 8) = sizeof(name) - 1;
  memcpy(g.passObj + 0x10, name, sizeof(name) - 1);
  At<uint8_t*>(g.passObj, 0x48 + 0x20) = g.node;
  At<int16_t>(g.node, 0x38) = 0;
  At<void**>(g.graph, 0x438) = g.vec;
  g.graphPtr = g.graph;
  return true;
}

// What NGModel does with an item, reduced to what reaches the effect and the context.
uint64_t __fastcall ItemRender(void* self, void*) {
  Rig& g = *g_rig;
  auto* it = reinterpret_cast<Item*>(self);
  ID3D11DeviceContext* c = g.ctx.Get();
  if (it->act == kReset) {  // our own code reset the context: counted (split_filter.h), the targets bound again
    c->ClearState();
    d3ds::OmTouched();
    memset(g.r + fs::kRSrvCount, 0, 32);
    memset(g.r + fs::kRSrvCache, 0, 6 * fs::kRSrvStride);
    const D3D11_VIEWPORT vp{0, 0, kSize, kSize, 0, 1};
    c->RSSetViewports(1, &vp);
    c->OMSetRenderTargets(1, g.rtv.GetAddressOf(), nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
  }
  if (it->act == kHidden) {  // a leak no guard can see before the draw
    c->PSSetShader(g.bad.Get(), nullptr, 0);
    c->OMSetBlendState(g.badBlend.Get(), nullptr, ~0u);
  }
  if (it->act == kGrow && g.extra) {  // something put into the list while the pass runs
    void* e = g.extra;
    g.extra = nullptr;
    const auto at = std::find(g.list.begin(), g.list.end(), static_cast<void*>(it));
    g.list.insert(at + 1, e);
    g.vec[0] = g.list.data(), g.vec[1] = g.list.data() + g.list.size();
  }
  float* d = At<float*>(g.cbFx, fs::kCbBytes);
  memcpy(d, it->color, 16), memcpy(d + 4, it->rect, 16);
  At<uint8_t>(g.cbFx, fs::kCbFlags) |= 1;
  *g.texVar = g.srv[it->tex].Get();
  for (uint8_t* p : g.pass) {
    uint8_t* dep = At<uint8_t*>(At<uint8_t*>(p, fs::kStageOff[1]), fs::kBCb);
    At<void**>(dep, fs::kDBound)[1] = g.tint[it->swapCb].Get();
  }
  ++g.applies;
  lr::ApplyHook(g.pass[it->fx], 0, c, 0);
  c->Draw(4, 0);
  ++g.draws;
  return 0;
}
// The pass's loop, as 0xa9997: the list read late, vt[1] of each item.
void __fastcall PassLoop(void*, void* ctx) {
  Rig& g = *g_rig;
  for (size_t i = 0; i < g.list.size(); ++i) {
    auto* it = static_cast<Item*>(g.list[i]);
    if (it->act == kForeign) {  // an item of another class: its own state on the context, no hook of ours
      g.ctx->PSSetShader(g.bad.Get(), nullptr, 0);
      g.ctx->OMSetBlendState(g.badBlend.Get(), nullptr, ~0u);
      continue;
    }
    gbcount::Hook(it, ctx);
  }
}

std::vector<uint8_t> Frame(Rig& g, const std::vector<Item*>& items, int mode, Item* extra = nullptr) {
  ID3D11DeviceContext* c = g.ctx.Get();
  void** vt = *reinterpret_cast<void***>(c);
  const int vs[4] = {11, 7, 26, 25}, ps[4] = {9, 16, 10, 8};  // SetShader, SetConstantBuffers, SetSamplers, SetShaderResources
  for (int i = 0; i < 4; ++i) g.tables[0][i] = vt[vs[i]], g.tables[1][i] = vt[ps[i]];
  c->ClearState();
  memset(g.r + fs::kRSrvCount, 0, 32);
  memset(g.r + fs::kRSrvCache, 0, 6 * fs::kRSrvStride);
  const float black[4] = {0.1f, 0.2f, 0.3f, 1};
  c->ClearRenderTargetView(g.rtv.Get(), black);
  const D3D11_VIEWPORT vp{0, 0, kSize, kSize, 0, 1};
  c->RSSetViewports(1, &vp);
  c->OMSetRenderTargets(1, g.rtv.GetAddressOf(), nullptr);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
  g.list.assign(items.begin(), items.end());
  g.vec[0] = g.list.data(), g.vec[1] = g.list.data() + g.list.size();
  g.extra = extra;
  g.draws = 0;
  lr::g_mode = mode;
  lr::ExecHook(g.passObj, &g.graphPtr);
  lr::g_mode = 0;
  c->CopyResource(g.rb.Get(), g.rt.Get());
  D3D11_MAPPED_SUBRESOURCE m{};
  std::vector<uint8_t> out;
  if (SUCCEEDED(c->Map(g.rb.Get(), 0, D3D11_MAP_READ, 0, &m))) {
    for (UINT y = 0; y < kSize; ++y) {
      const auto* row = static_cast<const uint8_t*>(m.pData) + y * m.RowPitch;
      out.insert(out.end(), row, row + kSize * 8);
    }
    c->Unmap(g.rb.Get(), 0);
  }
  return out;
}

void Warp() {
  using fxstest::Rand;
  auto rig = std::make_unique<Rig>();
  Rig& g = *rig;
  if (!MakeRig(g)) {
    QvSkip("late runs: no WARP device or compiler\n");
    return;
  }
  g_rig = &g;
  g_rendererSlot = g.r;
  const auto savedOrig = gbcount::g_orig;
  const DWORD savedTid = ptiming::g_topTid.load();
  gbcount::g_orig = &ItemRender;
  ptiming::g_topTid = GetCurrentThreadId();
  lr::g_origApply = g_img.stock;
  lr::g_origExec = &PassLoop;
  lr::g_renderer = reinterpret_cast<fs::RendererFn>(g_img.img + g_img.res.getter);
  lr::g_srvSite = g_img.img + g_img.res.sites[3];
  lr::g_modelVt = &g.modelVt, lr::g_glassVt = &g.glassVt;
  lr::g_disabled = false;
  lr::g_c = lr::Counters{};

  std::vector<Item> pool(120);
  auto make = [&](Item& it, int fxPass) {
    memset(&it, 0, sizeof(it));
    At<void*>(it.sr, 0x10) = it.item;
    At<uint32_t>(it.sr, 0x60) = Rand() % 3 ? 3 : 0;
    At<void*>(it.item, 0x10) = it.mat;
    it.mat[0] = Rand() % 2 ? &g.modelVt : &g.glassVt;
    it.fx = fxPass;
    it.tex = Rand() % 3;
    it.swapCb = Rand() % 6 == 0;
    for (float& f : it.color) f = 0.1f + (Rand() % 1000) / 1200.0f;
    const float x = (Rand() % 100) / 100.0f * 1.4f - 1.0f, y = (Rand() % 100) / 100.0f * 1.4f - 1.0f;
    it.rect[0] = x, it.rect[1] = y, it.rect[2] = x + 0.6f, it.rect[3] = y + 0.6f;
  };
  auto scene = [&](int n) {
    std::vector<Item*> v;
    int fx = 0;
    for (int i = 0; i < n; ++i) {
      if (Rand() % 3 == 0) fx = Rand() % 3;
      make(pool[i], fx);
      v.push_back(&pool[i]);
    }
    return v;
  };

  // Every order, checked and unchecked.
  bool same = true, orderSeen = true;
  for (int i = 0; i < 40 && same; ++i) {
    std::vector<Item*> v = scene(100);
    lr::g_verifyEvery = i % 2 ? 0 : 16;
    const auto off = Frame(g, v, 0), on = Frame(g, v, 1), count = Frame(g, v, 2);
    same = !off.empty() && off == on && off == count;
    std::vector<Item*> w = v;
    for (size_t k = w.size() - 1; k > 0; --k) std::swap(w[k], w[Rand() % (k + 1)]);
    const auto off2 = Frame(g, w, 0), on2 = Frame(g, w, 1);
    same = same && off2 == on2;
    orderSeen = orderSeen && off2 != off;
  }
  const lr::Counters c1 = lr::g_c;
  char what[300];
  snprintf(what, sizeof(what),
           "late runs WARP: lever on = off, every byte, 80 item orders of 100 blended draws (%llu short Applies of %llu, %llu checked, "
           "%llu differences)",
           static_cast<unsigned long long>(c1.lean), static_cast<unsigned long long>(c1.applies),
           static_cast<unsigned long long>(c1.verified), static_cast<unsigned long long>(c1.mismatches));
  Check(same && c1.lean > 2000 && c1.verified > 64 && !c1.mismatches && !c1.verifySkipped && !lr::g_disabled, what);
  Check(orderSeen, "late runs WARP: control: another item order gives another image");
  Check(c1.run.cbKept > 0 && c1.run.cbBound > 0 && c1.run.srvKept > 0 && c1.run.srvBound > 0,
        "late runs WARP: kept and changed constant buffers and textures both occurred");

  // State changed between items: an item of another class, an item in the observer's model pass, a reset, a list that grows.
  same = true;
  bool matters = false;
  for (int i = 0; i < 40 && same; ++i) {
    std::vector<Item*> v = scene(100);
    static Item foreign[8], extra;
    for (Item& f : foreign) {
      f = Item{};
      f.act = kForeign;
      v.insert(v.begin() + 1 + Rand() % (v.size() - 1), &f);
    }
    for (int k = 0; k < 4; ++k) {
      Item* it = v[Rand() % v.size()];
      if (it->act == kDraw) it->act = k < 2 ? kReset : kGrow;
      Item* o = v[Rand() % v.size()];
      if (o->act == kDraw) k % 2 ? At<uint32_t>(o->sr, 0x60) = 1 : (o->mat[0] = &g.otherVt, 0u);
    }
    make(extra, 0);
    extra.act = Rand() % 2 ? kForeign : kDraw;
    lr::g_verifyEvery = 0;
    const auto off = Frame(g, v, 0, &extra), on = Frame(g, v, 1, &extra);
    same = !off.empty() && off == on;
  }
  // Control: the same foreign change, but with the chain kept over it, must give another image.
  {
    std::vector<Item*> v = scene(30);
    for (Item* it : v) it->fx = 0;
    static Item foreign;
    foreign = Item{};
    foreign.act = kForeign;
    v.insert(v.begin() + 10, &foreign);
    const auto off = Frame(g, v, 0);
    v.erase(v.begin() + 10);
    v[10]->act = kHidden;  // the same two calls, inside our own item
    lr::g_verifyEvery = 0;
    const uint64_t firsts = lr::g_c.verified;  // the session's first checks are done: this one runs unchecked
    const auto on = Frame(g, v, 1);
    matters = on != off && firsts >= 64;
    Check(matters, "late runs WARP: control: a state change nobody reports gives another image when unchecked");
    lr::g_verifyEvery = 1;
    const auto checked = Frame(g, v, 1);
    Check(lr::g_c.mismatches == 1 && lr::g_disabled, "late runs WARP: the check finds that change and turns the lever off for the session");
    v[10]->act = kHidden;
    const uint64_t lean = lr::g_c.lean;
    const auto after = Frame(g, v, 1);
    Check(checked == off && after == off && lr::g_c.lean == lean,
          "late runs WARP: ... DCS's own Apply runs at once in its place: the same image, and stock from then on");
    lr::g_disabled = false;
  }
  Check(same, "late runs WARP: foreign items, other materials and model passes, context resets and a list that grows: on = off, 40 scenes");
  // The check that goes on after the session's first ones, at its default distance.
  {
    lr::g_verifyEvery = 1024;
    const uint64_t e0 = lr::g_c.eligible, v0 = lr::g_c.verified, m0 = lr::g_c.mismatches;
    for (int i = 0; i < 200 && lr::g_c.eligible < e0 + 4096; ++i) Frame(g, scene(100), 1);
    const uint64_t n = lr::g_c.verified - v0;
    Check(v0 >= 64 && n >= 3 && n <= 5 && lr::g_c.mismatches == m0, "late runs WARP: one in 1024 is still checked later in the session");
  }

  lr::g_origApply = nullptr, lr::g_origExec = nullptr, lr::g_renderer = nullptr, lr::g_srvSite = nullptr;
  lr::g_modelVt = lr::g_glassVt = nullptr;
  lr::g_c = lr::Counters{};
  lr::g_verifyEvery = 1024;
  lr::g_sampleLine.clear();
  for (auto& p : lr::g_plan) p = lr::Plan{};
  gbcount::g_orig = savedOrig;
  ptiming::g_topTid = savedTid;
  g_rig = nullptr;
}

// The resolver lever on the installed NGModel.dll.
void Lever() {
  if (!dcsinstall::Found()) return;
  size_t size = 0;
  uint8_t* img = fxstest::CopyImage(dcsinstall::Bin() + L"NGModel.dll", size);
  if (!img) return;
  std::string why;
  const bool saved = resolve::cache::g_disabled;
  resolve::cache::g_disabled = true;
  const bool ok = ngb::Ready(img, resolve::gen::kLeverLateRuns, &why);
  resolve::cache::g_disabled = saved;
  Check(ok, ("late runs: NGModel's two draws, their routes and the submit found by content " + why).c_str());
  VirtualFree(img, 0, MEM_RELEASE);
}

void Run() {
  Pure();
  Lever();
  if (!LoadBackend()) return;
  RealApply();
  Warp();
  VirtualFree(g_img.img, 0, MEM_RELEASE);
  g_img = Image{};
}

}  // namespace lrtest
