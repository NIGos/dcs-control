// What does DCS's D3D11 call stream cost on the calling thread when another runtime sits under it? (dev/d3d12-probe,
// 2026-12-14; ledger W-20, PART3-RADICAL L2.) The same stream, from the same seed, goes to:
//   native    Windows' d3d11.dll
//   native2   the same again in a second process: the A/A
//   on12      Windows' d3d11.dll on a D3D12 device (D3D11On12CreateDevice, part of Windows)
//   external  another d3d11.dll with the dxgi.dll beside it (--dll <absolute path>): DXVK 3.2.1 in artifacts\dxvk-probe.
// Every arm is its own process, alive for the whole run (the external d3d11.dll needs its own dxgi.dll, and the CPU time
// of a runtime's own threads must not be counted on another arm). The parent runs their blocks one at a time in an order
// that rotates and reverses. No DCS, no window, no system or driver setting is changed, nothing is copied or downloaded.
//
// Built by hand, not part of the suite (quiet lock; never with DCS running):
//   scripts\msvc.cmd cl /nologo /W4 /O2 /EHsc /std:c++17 /DNOMINMAX native\dcsqvcull\test\d3d12_wrapper_bench.cpp
//   d3d12_wrapper_bench.exe --out <folder> [--rounds 30] [--frames 12] [--work 640] [--uploads 44000] [--mt]
//                           [--dll <...>\dxvk-probe\x64\d3d11.dll --state <...>\dxvk-probe\state]
//   --mt: multithread protection on, as OFXR leaves it under frame generation.
//   --out: where each arm's image goes (native.rgba, ...). --state: the external arm's working folder, caches and logs.
//
// The stream, one frame-equivalent on the calling thread.
// Measured in DCS:
//   34,000 draws a frame, of which 7,606 (G-buffer, 8 lists) and 4,278 (cascades, 4 lists) come from command lists
//     recorded on deferred contexts (census in D3D11-SUBMIT-DESIGN.md section 1; recorder lines of run 20261211-0405,
//     one item = one draw): 22,116 indexed draws are issued directly, 12 ExecuteCommandList(TRUE);
//   15,095 SRV binds that reach the context; 41,647 slots with the shipped tail trim, 72,953 without it (span histogram
//     of run 20261211-0405, ledger W-18), about half VS and half PS;
//   UpdateSubresource of 304 bytes into constant buffers, the path DCS uses. How many is NOT known for a frame with this
//     many draws: "~44k" in D3D11-SUBMIT-DESIGN.md section 1 is an estimate (the default here), and the census of one
//     light recorded frame has 8,006 for 8,252 draws (dev/cb-share). About one per draw: --uploads 21500 fits this stream;
//   200 Map(WRITE_DISCARD) of structured buffers (same file, section 2);
//   390,000 state calls for 34,000 draws before our filters, i.e. 11.5 per draw (same census);
//   273 pipelines: the recorders' tables held 216 G-buffer and 57 cascade keys (same run);
//   640 ns of other work per draw on the render thread (the DCS-shaped bench of d3d11_submit_test.cpp).
// ASSUMED (the census has no split per call): one vertex and one index buffer bind per draw, a new pipeline every third
// draw, constant buffer and sampler binds at the rates in MakeStream, 24 passes. The per-call costs are printed, so
// another mix can be priced from them.
//   mix "shipped"    with our filters: trimmed SRV spans, no redundant state
//   mix "unfiltered" full SRV spans, redundant state calls up to 11.5 per draw
//
// Rule, written before any measurement: the calling thread is the stream of mix "shipped" WITH the 640 ns of other work
// per draw (what the render thread is). A wrapper against native, over the rounds:
//   KILL  mean +10 % or more;  WIN  one-sided 95 % upper bound at -5 % or lower;  anything else: NEITHER (no win).
//   INVALID when the A/A (native2 against native) is off by more than 3 %.
//   UNDECIDED when the verdict changes with the ASSUMED rates (above, the passes too) halved or doubled.
// The same figures without the other work (API time alone) are printed beside it: every percentage is larger there.
// Pipelines are compiled before any timing: each arm plays both mixes until its process is idle between frames, and the
// cold first frame and the CPU spent on compiling are reported apart. A run with warm disk caches shows less of both.
#include <windows.h>
#include <d3d11_4.h>
#include <d3d11on12.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <intrin.h>
#include <psapi.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "gpu_lock.h"

#pragma comment(lib, "d3dcompiler.lib")  // no d3d11 / dxgi / d3d12 import: each arm loads its own
#pragma comment(lib, "shell32.lib")

namespace {

[[noreturn]] void Fail(const char* what, unsigned long code) {
  printf("ERROR 0x%08lx: %s\n", code, what);
  fflush(stdout);
  ExitProcess(3);
}
#define CHECK(x)                                                             \
  do {                                                                       \
    const HRESULT hr_ = (x);                                                 \
    if (FAILED(hr_)) Fail(#x, static_cast<unsigned long>(hr_));              \
  } while (0)

template <class T>
void Rel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}
double g_usPerQpc = 0;
int64_t Qpc() {
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return t.QuadPart;
}
double Us(int64_t a, int64_t b) { return static_cast<double>(b - a) * g_usPerQpc; }
struct Rng {
  uint64_t s;
  uint32_t operator()() {
    s ^= s << 13, s ^= s >> 7, s ^= s << 17;
    return static_cast<uint32_t>(s >> 11);
  }
  uint32_t Below(uint32_t n) { return (*this)() % n; }
  bool Chance(double p) { return static_cast<double>((*this)() % 1000000) < p * 1000000.0; }
};
double Median(std::vector<double> v) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

// ---------------------------------------------------------------------------------------------------------------------
// The stream
// ---------------------------------------------------------------------------------------------------------------------
enum Kind : uint8_t {
  kSrvVs, kSrvPs, kCbUpdate, kVb, kIb, kVsSet, kPsSet, kVsCb, kPsCb, kVsSamp, kPsSamp, kLayout, kTopo, kBlend, kDepth, kRaster,
  kMap, kList, kPass, kDraw, kKinds
};
const char* const kKindNames[kKinds] = {"VSSetShaderResources (3 slots)", "PSSetShaderResources (3 slots)", "UpdateSubresource 304 B",
                                        "IASetVertexBuffers", "IASetIndexBuffer", "VSSetShader", "PSSetShader", "VSSetConstantBuffers",
                                        "PSSetConstantBuffers", "VSSetSamplers", "PSSetSamplers", "IASetInputLayout", "IASetPrimitiveTopology",
                                        "OMSetBlendState", "OMSetDepthStencilState", "RSSetState", "Map DISCARD 4 KB, Unmap",
                                        "ExecuteCommandList(TRUE)", "pass start (targets, viewport, clear)", "DrawIndexed"};
constexpr uint32_t kAgain = ~0u;  // the object this call bound last
struct Op {
  Kind kind;
  uint8_t slot, n;  // SRV binds
  uint32_t i;       // which object
};
constexpr uint32_t kFrameDraws = 34000, kGbLists = 8, kGbItems = 7606, kShLists = 4, kShItems = 4278;
constexpr uint32_t kDraws = kFrameDraws - kGbItems - kShItems, kLists = kGbLists + kShLists;
uint32_t g_cbUpdates = 44000;  // --uploads
constexpr uint32_t kCbBytes = 304, kMaps = 200, kPasses = 24;
constexpr double kStatePerDraw = 11.5;
constexpr uint32_t kShaders = 16, kViews = 16384, kTextures = 1024, kMeshes = 1024, kCbs = 256, kSide = 512, kTargets = 4, kMats = 216 + 57;

// The pipelines in use: every draw of every arm uses one of these.
struct Mat {
  uint32_t vs, ps, il, blend, depth, raster;
};
std::vector<Mat> MakeMats() {
  Rng r{0x5eed0777};
  std::vector<Mat> m(kMats);
  for (size_t k = 1; k < m.size(); ++k)
    m[k] = {r.Below(kShaders), r.Below(kShaders), r.Below(2), r.Chance(0.1) ? 1u : 0u, r.Chance(0.1) ? 1u : 0u, r.Below(2)};
  return m;  // [0] is FullState()'s
}
const std::vector<Mat> g_mats = MakeMats();

// SRV binds by span (run 20261211-0405, calls a frame): {span, trimmed, full}.
struct Span {
  uint32_t lo, hi;
  double trimmed, full;
};
const Span kSpans[] = {{1, 1, 7719.6, 2683.0}, {2, 2, 1689.1, 759.4}, {3, 3, 1942.2, 853.6}, {4, 4, 536.2, 473.8},
                       {5, 8, 2265.7, 9484.8}, {9, 16, 819.0, 840.0}};

// `assumed` scales every rate the census does not give (vertex and index buffer binds, pipeline changes, constant buffer
// and sampler binds, passes): 1, and 0.5 and 2 to see whether the verdict hangs on them.
std::vector<Op> MakeStream(bool unfiltered, double assumed, uint64_t seed) {
  Rng r{seed};
  const uint32_t passes = static_cast<uint32_t>(kPasses * assumed + 0.5);
  std::vector<std::pair<uint8_t, uint8_t>> srv;  // (span, stage)
  for (const Span& s : kSpans)
    for (uint32_t k = static_cast<uint32_t>((unfiltered ? s.full : s.trimmed) + 0.5); k; --k)
      srv.emplace_back(static_cast<uint8_t>(s.lo + r.Below(s.hi - s.lo + 1)), static_cast<uint8_t>(r() & 1u));
  for (size_t i = srv.size(); i > 1; --i) std::swap(srv[i - 1], srv[r.Below(static_cast<uint32_t>(i))]);
  std::vector<Op> out;
  size_t si = 0;
  uint32_t cb = 0, map = 0, pass = 0, list = 0, state = 0;
  Mat cur = g_mats[0];
  const auto set = [&](Kind k, uint32_t i) { out.push_back({k, 0, 0, i}), ++state; };
  for (uint32_t d = 0; d < kDraws; ++d) {
    if (pass < passes && d == static_cast<uint64_t>(pass) * kDraws / passes) out.push_back({kPass, 0, 0, pass}), ++pass;
    if (list < kLists && d == (static_cast<uint64_t>(list) * 2 + 1) * kDraws / (kLists * 2)) out.push_back({kList, 0, 0, list}), ++list;
    if (map < kMaps && d == static_cast<uint64_t>(map) * kDraws / kMaps) out.push_back({kMap, 0, 0, map}), ++map;
    if (r.Chance(assumed / 3.0)) {  // another pipeline: what differs is set, as our state filter leaves it
      const Mat& m = g_mats[r.Below(kMats)];
      if (m.vs != cur.vs) set(kVsSet, m.vs);
      if (m.ps != cur.ps) set(kPsSet, m.ps);
      if (m.il != cur.il) set(kLayout, m.il);
      if (m.blend != cur.blend) set(kBlend, m.blend);
      if (m.depth != cur.depth) set(kDepth, m.depth);
      if (m.raster != cur.raster) set(kRaster, m.raster);
      cur = m;
    }
    if (r.Chance(0.5 * assumed)) set(kVsCb, r.Below(kCbs));
    if (r.Chance(0.5 * assumed)) set(kPsCb, r.Below(kCbs));
    if (r.Chance(0.05 * assumed)) set(kVsSamp, r.Below(4));
    if (r.Chance(0.1 * assumed)) set(kPsSamp, r.Below(4));
    for (; si < static_cast<uint64_t>(d + 1) * srv.size() / kDraws; ++si)
      out.push_back({srv[si].second ? kSrvPs : kSrvVs, static_cast<uint8_t>(r.Below(17u - srv[si].first)), srv[si].first, r()}), ++state;
    for (; cb < static_cast<uint64_t>(d + 1) * g_cbUpdates / kDraws; ++cb) out.push_back({kCbUpdate, 0, 0, r()});
    for (uint32_t k = static_cast<uint32_t>((d + 1) * assumed) - static_cast<uint32_t>(d * assumed); k; --k) set(kVb, r()), set(kIb, r());
    if (unfiltered)  // what our filters take out: state set again to what it is
      while (state < static_cast<uint64_t>((d + 1) * kStatePerDraw)) {
        static const Kind kRepeat[] = {kVsSet, kPsSet, kVsCb, kPsCb, kVsSamp, kPsSamp, kLayout, kTopo, kBlend, kDepth, kRaster};
        set(kRepeat[r.Below(11)], kAgain);
      }
    out.push_back({kDraw, 0, 0, 0});
  }
  return out;
}

const char kHlsl[] = R"(
cbuffer A : register(b0) { float4 a[19]; };
cbuffer B : register(b1) { float4 b[19]; };
Texture2D<float4> t[16] : register(t0);
SamplerState s0 : register(s0);
struct VO { float4 p : SV_Position; float3 u : U; };
VO vs(float3 p : POSITION) {
  VO o;
  float4 x = 0;
  [unroll] for (int i = 0; i < VAR % 4; ++i) x += t[i * 3].Load(int3(0, 0, 0));
  o.p = float4(p * 0.02 + a[VAR % 16].xyz * float3(0.95, 0.95, 0.45) + float3(0, 0, 0.5) + x.xyz * 1e-6, 1);
  o.u = p;
  return o;
}
float4 ps(VO i) : SV_Target {
  float4 x = b[VAR % 16] * 0.5 + 0.5;
  [unroll] for (int k = 0; k < 2 + VAR % 7; ++k) x += t[k * 2].Sample(s0, i.u.xy) * 0.01;
  return x;
}
)";

// ---------------------------------------------------------------------------------------------------------------------
// One arm
// ---------------------------------------------------------------------------------------------------------------------
struct Arm {
  ID3D12Device* d12 = nullptr;
  ID3D12CommandQueue* q12 = nullptr;
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  ID3D11VertexShader* vs[kShaders] = {};
  ID3D11PixelShader* ps[kShaders] = {};
  ID3D11InputLayout* il[2] = {};
  std::vector<ID3D11ShaderResourceView*> srv;
  ID3D11Buffer *vb[kMeshes] = {}, *ib[kMeshes] = {}, *cb[kCbs] = {}, *dyn[8] = {}, *ring = nullptr;
  ID3D11SamplerState* samp[4] = {};
  ID3D11BlendState* blend[2] = {};
  ID3D11DepthStencilState* depth[2] = {};
  ID3D11RasterizerState* raster[2] = {};
  ID3D11Texture2D *rt[kTargets] = {}, *z = nullptr;
  ID3D11RenderTargetView* rtv[kTargets] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11Query *dj[4] = {}, *ts[4][2] = {}, *ev[4] = {};
  std::vector<float> cbData;
  uint32_t last[kKinds] = {};
};
Arm g;
DXGI_ADAPTER_DESC g_adapter{};

using CreateFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
                                  D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
using On12Fn = HRESULT(WINAPI*)(IUnknown*, UINT, const D3D_FEATURE_LEVEL*, UINT, IUnknown* const*, UINT, UINT, ID3D11Device**,
                                ID3D11DeviceContext**, D3D_FEATURE_LEVEL*);
using Create12Fn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);

std::wstring PathOf(HMODULE m) {
  wchar_t p[1024] = {};
  GetModuleFileNameW(m, p, 1023);
  return p;
}
bool SamePath(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }
// The module whose code a COM object's method `slot` is.
std::wstring OwnerOf(void* object, int slot) {
  void* const fn = (*static_cast<void***>(object))[slot];
  HMODULE m = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(fn), &m)) return L"?";
  return PathOf(m);
}

void MakeDevice(const std::string& arm, const std::wstring& dll, bool mt) {
  wchar_t sysDir[MAX_PATH] = {};
  GetSystemDirectoryW(sysDir, MAX_PATH);
  const std::wstring sys = sysDir;
  const std::wstring path = arm == "external" ? dll : sys + L"\\d3d11.dll";
  const std::wstring dxgi = dll.substr(0, dll.find_last_of(L"\\/") + 1) + L"dxgi.dll";
  if (arm == "external") {
    // Its own dxgi.dll first, by full path: its d3d11.dll then binds to that one by name. A system dxgi.dll or
    // d3d11.dll already in this process would be bound instead, so that is an error.
    if (GetModuleHandleW(L"dxgi.dll") || GetModuleHandleW(L"d3d11.dll")) Fail("a dxgi.dll or d3d11.dll was loaded before the external one", 0);
    const HMODULE x = LoadLibraryExW(dxgi.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!x || !SamePath(PathOf(x), dxgi)) Fail("the dxgi.dll beside the external d3d11.dll was not loaded", GetLastError());
  }
  const HMODULE m = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!m || !SamePath(PathOf(m), path)) Fail("the arm's d3d11.dll was not loaded from its path", GetLastError());
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  if (arm == "on12") {
    const HMODULE m12 = LoadLibraryExW((sys + L"\\d3d12.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    const auto create12 = m12 ? reinterpret_cast<Create12Fn>(GetProcAddress(m12, "D3D12CreateDevice")) : nullptr;
    const auto on12 = reinterpret_cast<On12Fn>(GetProcAddress(m, "D3D11On12CreateDevice"));
    if (!create12 || !on12) Fail("no D3D12CreateDevice or D3D11On12CreateDevice", GetLastError());
    CHECK(create12(nullptr, D3D_FEATURE_LEVEL_11_1, __uuidof(ID3D12Device), reinterpret_cast<void**>(&g.d12)));
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    CHECK(g.d12->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&g.q12)));
    IUnknown* queues[1] = {g.q12};
    CHECK(on12(g.d12, 0, &fl, 1, queues, 1, 0, &g.dev, &g.c, nullptr));
    ID3D11On12Device* is = nullptr;
    CHECK(g.dev->QueryInterface(__uuidof(ID3D11On12Device), reinterpret_cast<void**>(&is)));
    Rel(is);
  } else {
    const auto create = reinterpret_cast<CreateFn>(GetProcAddress(m, "D3D11CreateDevice"));
    if (!create) Fail("no D3D11CreateDevice", GetLastError());
    CHECK(create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g.dev, nullptr, &g.c));
  }
  // The device and the context must run this arm's code: CreateTexture2D (device slot 5), DrawIndexed (context slot 12).
  const std::wstring od = OwnerOf(g.dev, 5), oc = OwnerOf(g.c, 12);
  printf("INFO %s: device code in %ls, context code in %ls\n", arm.c_str(), od.c_str(), oc.c_str());
  if (!SamePath(od, path) || !SamePath(oc, path)) Fail("the device is not this arm's d3d11.dll", 0);
  // Everything in the process that Windows did not bring (hooking overlays, Vulkan layers, the external files).
  HMODULE mods[1024];
  DWORD bytes = 0;
  wchar_t winDir[MAX_PATH] = {};
  GetWindowsDirectoryW(winDir, MAX_PATH);
  if (EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &bytes))
    for (DWORD k = 1; k < std::min<DWORD>(bytes / sizeof(HMODULE), 1024); ++k) {
      const std::wstring p = PathOf(mods[k]);
      const bool system = _wcsnicmp(p.c_str(), winDir, wcslen(winDir)) == 0;
      if (!system) printf("INFO %s: module %ls\n", arm.c_str(), p.c_str());
      else if (arm == "external" && (SamePath(p, sys + L"\\d3d11.dll") || SamePath(p, sys + L"\\dxgi.dll")))
        printf("INFO external: %ls is in the process too (the driver's load; the device above is not its)\n", p.c_str());
    }
  ID3D11Multithread* p = nullptr;
  if (SUCCEEDED(g.c->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&p)))) p->SetMultithreadProtected(mt), p->Release();
  D3D11_FEATURE_DATA_THREADING th{};
  D3D11_FEATURE_DATA_D3D11_OPTIONS opt{};
  g.dev->CheckFeatureSupport(D3D11_FEATURE_THREADING, &th, sizeof(th));
  g.dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &opt, sizeof(opt));
  IDXGIDevice* xd = nullptr;
  IDXGIAdapter* xa = nullptr;
  if (SUCCEEDED(g.dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&xd))) && SUCCEEDED(xd->GetAdapter(&xa))) xa->GetDesc(&g_adapter);
  Rel(xa), Rel(xd);
  printf("INFO %s: %ls (%04x:%04x, LUID %08lx-%08lx); driver command lists %d, constant buffer offsets %d, multithread protection %d\n", arm.c_str(),
         g_adapter.Description, g_adapter.VendorId, g_adapter.DeviceId, static_cast<unsigned long>(g_adapter.AdapterLuid.HighPart),
         g_adapter.AdapterLuid.LowPart, th.DriverCommandLists, opt.ConstantBufferOffsetting, mt ? 1 : 0);
  if (!opt.ConstantBufferOffsetting) Fail("no constant buffer offsets (the recorders' lists need them)", 0);
}

ID3D11Buffer* MakeBuffer(UINT bytes, UINT bind, D3D11_USAGE u, const void* init, UINT stride = 0) {
  D3D11_BUFFER_DESC d{};
  d.ByteWidth = bytes, d.BindFlags = bind, d.Usage = u, d.CPUAccessFlags = u == D3D11_USAGE_DYNAMIC ? D3D11_CPU_ACCESS_WRITE : 0;
  if (stride) d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, d.StructureByteStride = stride;
  const D3D11_SUBRESOURCE_DATA sd{init, 0, 0};
  ID3D11Buffer* b = nullptr;
  CHECK(g.dev->CreateBuffer(&d, init ? &sd : nullptr, &b));
  return b;
}

void MakeObjects() {
  Rng r{0x5eed0001};
  ID3DBlob* first = nullptr;
  for (uint32_t k = 0; k < kShaders; ++k) {
    char v[8];
    snprintf(v, sizeof(v), "%u", k);
    const D3D_SHADER_MACRO defs[] = {{"VAR", v}, {nullptr, nullptr}};
    ID3DBlob *a = nullptr, *b = nullptr;
    CHECK(D3DCompile(kHlsl, sizeof(kHlsl) - 1, nullptr, defs, nullptr, "vs", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &a, nullptr));
    CHECK(D3DCompile(kHlsl, sizeof(kHlsl) - 1, nullptr, defs, nullptr, "ps", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, nullptr));
    CHECK(g.dev->CreateVertexShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &g.vs[k]));
    CHECK(g.dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g.ps[k]));
    Rel(b);
    if (!first) first = a;
    else Rel(a);
  }
  for (UINT k = 0; k < 2; ++k) {  // two layouts of the same vertex: position at 0 or at 4
    const D3D11_INPUT_ELEMENT_DESC e{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, k * 4, D3D11_INPUT_PER_VERTEX_DATA, 0};
    CHECK(g.dev->CreateInputLayout(&e, 1, first->GetBufferPointer(), first->GetBufferSize(), &g.il[k]));
  }
  Rel(first);
  std::vector<uint32_t> px(64);
  for (uint32_t k = 0; k < kTextures; ++k) {
    for (uint32_t& p : px) p = r();
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = 8, td.MipLevels = td.ArraySize = 1, td.Format = DXGI_FORMAT_R8G8B8A8_UNORM, td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA sd{px.data(), 32, 0};
    ID3D11Texture2D* t = nullptr;
    CHECK(g.dev->CreateTexture2D(&td, &sd, &t));
    for (uint32_t v = 0; v < kViews / kTextures; ++v) {
      ID3D11ShaderResourceView* s = nullptr;
      CHECK(g.dev->CreateShaderResourceView(t, nullptr, &s));
      g.srv.push_back(s);
    }
    Rel(t);
  }
  for (size_t i = g.srv.size(); i > 1; --i) std::swap(g.srv[i - 1], g.srv[r.Below(static_cast<uint32_t>(i))]);
  static const uint16_t idx[36] = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1, 3, 2, 6, 3, 6, 7, 1, 5, 6, 1, 6, 2, 0, 3, 7, 0, 7, 4};
  static const float cube[8][3] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1}, {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}};
  for (uint32_t k = 0; k < kMeshes; ++k) {
    float v[8][4];
    for (int i = 0; i < 8; ++i)
      for (int j = 0; j < 4; ++j) v[i][j] = cube[i][j % 3] * (0.5f + 0.5f * static_cast<float>(r.Below(1000)) / 1000.f);
    g.vb[k] = MakeBuffer(sizeof(v), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, v);
    g.ib[k] = MakeBuffer(sizeof(idx), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_IMMUTABLE, idx);
  }
  g.cbData.resize(kCbBytes / 4 + 4 * 4096);
  for (float& f : g.cbData) f = static_cast<float>(r.Below(2000)) / 1000.f - 1.f;
  for (ID3D11Buffer*& b : g.cb) b = MakeBuffer(kCbBytes, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DEFAULT, g.cbData.data());
  for (ID3D11Buffer*& b : g.dyn) b = MakeBuffer(4096, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DYNAMIC, nullptr, 16);
  g.ring = MakeBuffer((kGbItems + kShItems) * 512, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr);
  for (int k = 0; k < 4; ++k) {
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = k & 1 ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = k & 2 ? D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER, sd.MaxLOD = 100.f;
    CHECK(g.dev->CreateSamplerState(&sd, &g.samp[k]));
  }
  for (int k = 0; k < 2; ++k) {
    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].RenderTargetWriteMask = k ? 7 : 15;
    bd.RenderTarget[0].SrcBlend = bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    bd.RenderTarget[0].BlendOp = bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    CHECK(g.dev->CreateBlendState(&bd, &g.blend[k]));
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = TRUE, dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, dd.DepthFunc = k ? D3D11_COMPARISON_GREATER : D3D11_COMPARISON_GREATER_EQUAL;
    CHECK(g.dev->CreateDepthStencilState(&dd, &g.depth[k]));
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = k ? D3D11_CULL_BACK : D3D11_CULL_NONE, rd.DepthClipEnable = TRUE;
    CHECK(g.dev->CreateRasterizerState(&rd, &g.raster[k]));
  }
  D3D11_TEXTURE2D_DESC td{};
  td.Width = td.Height = kSide, td.MipLevels = td.ArraySize = 1, td.SampleDesc.Count = 1, td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.BindFlags = D3D11_BIND_RENDER_TARGET;
  for (uint32_t k = 0; k < kTargets; ++k) {
    CHECK(g.dev->CreateTexture2D(&td, nullptr, &g.rt[k]));
    CHECK(g.dev->CreateRenderTargetView(g.rt[k], nullptr, &g.rtv[k]));
  }
  td.Format = DXGI_FORMAT_D32_FLOAT, td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
  CHECK(g.dev->CreateTexture2D(&td, nullptr, &g.z));
  CHECK(g.dev->CreateDepthStencilView(g.z, nullptr, &g.dsv));
  const D3D11_QUERY_DESC qj{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, qt{D3D11_QUERY_TIMESTAMP, 0}, qe{D3D11_QUERY_EVENT, 0};
  for (int k = 0; k < 4; ++k) {
    CHECK(g.dev->CreateQuery(&qj, &g.dj[k]));
    CHECK(g.dev->CreateQuery(&qe, &g.ev[k]));
    for (ID3D11Query*& q : g.ts[k]) CHECK(g.dev->CreateQuery(&qt, &q));
  }
}

void SetMat(ID3D11DeviceContext* c, const Mat& m) {
  c->VSSetShader(g.vs[m.vs], nullptr, 0), c->PSSetShader(g.ps[m.ps], nullptr, 0), c->IASetInputLayout(g.il[m.il]);
  c->OMSetBlendState(g.blend[m.blend], nullptr, ~0u), c->OMSetDepthStencilState(g.depth[m.depth], 0), c->RSSetState(g.raster[m.raster]);
}
void FullState(ID3D11DeviceContext* c, uint32_t rt) {
  const UINT stride = 16, off = 0;
  const D3D11_VIEWPORT vp{0, 0, static_cast<float>(kSide), static_cast<float>(kSide), 0, 1};
  c->OMSetRenderTargets(1, &g.rtv[rt], g.dsv), c->RSSetViewports(1, &vp);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  c->IASetVertexBuffers(0, 1, &g.vb[0], &stride, &off), c->IASetIndexBuffer(g.ib[0], DXGI_FORMAT_R16_UINT, 0);
  SetMat(c, g_mats[0]);
  ID3D11Buffer* const cbs[2] = {g.cb[0], g.cb[1]};
  c->VSSetConstantBuffers(0, 2, cbs), c->PSSetConstantBuffers(0, 2, cbs);
  c->VSSetSamplers(0, 1, &g.samp[0]), c->PSSetSamplers(0, 1, &g.samp[0]);
  c->VSSetShaderResources(0, 16, g.srv.data()), c->PSSetShaderResources(0, 16, g.srv.data());
}

// --- The recorders: two helper threads, twelve deferred contexts, the items' constants in windows of one ring buffer
// (VSSetConstantBuffers1), as shadow_rec.h and gb_rec.h record them.
struct Recorder {
  HANDLE thread = nullptr, go = nullptr, done = nullptr;
  uint32_t id = 0;
  HRESULT hr = S_OK;
};
Recorder g_rec[2];
ID3D11DeviceContext1* g_def[kLists] = {};
ID3D11CommandList* g_cl[kLists] = {};
uint8_t* g_ringData = nullptr;

HRESULT RecordList(uint32_t l) {
  const bool gb = l < kGbLists;
  const uint32_t begin = gb ? l * kGbItems / kGbLists : kGbItems + (l - kGbLists) * kShItems / kShLists;
  const uint32_t end = gb ? (l + 1) * kGbItems / kGbLists : kGbItems + (l - kGbLists + 1) * kShItems / kShLists;
  ID3D11DeviceContext1* const c = g_def[l];
  Rng r{0x77000000ull + l};
  FullState(c, l % kTargets);
  for (uint32_t k = begin; k < end; ++k) {
    const uint32_t at = k * 512, h = r(), m = r();
    memcpy(g_ringData + at, g.cbData.data() + (h % 4096) * 4, kCbBytes);
    const UINT start = at / 16, count = 32, stride = 16, off = 0;
    c->VSSetConstantBuffers1(0, 1, &g.ring, &start, &count);
    if (m % 4 == 0) SetMat(c, gb ? g_mats[m / 4 % 216] : g_mats[216 + m / 4 % 57]);
    if (gb) c->PSSetShaderResources(h / 16 % 8, 1 + h / 128 % 6, &g.srv[h % (kViews - 16)]);
    c->IASetVertexBuffers(0, 1, &g.vb[h / 7 % kMeshes], &stride, &off);
    c->IASetIndexBuffer(g.ib[h / 7 % kMeshes], DXGI_FORMAT_R16_UINT, 0);
    c->DrawIndexed(36, 0, 0);
  }
  return c->FinishCommandList(FALSE, &g_cl[l]);
}
DWORD WINAPI RecorderMain(void* p) {
  auto* const me = static_cast<Recorder*>(p);
  for (;;) {
    WaitForSingleObject(me->go, INFINITE);
    for (uint32_t l = me->id; l < kLists; l += 2)
      if (const HRESULT hr = RecordList(l); FAILED(hr)) me->hr = hr;
    SetEvent(me->done);
  }
}
// Returns the calling thread's own part (the lists' release, the ring's Map and Unmap) in us; the wait is not in it.
double RecordLists() {
  const int64_t a = Qpc();
  for (ID3D11CommandList*& l : g_cl) Rel(l);
  D3D11_MAPPED_SUBRESOURCE m{};
  CHECK(g.c->Map(g.ring, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
  g_ringData = static_cast<uint8_t*>(m.pData);
  const int64_t b = Qpc();
  for (Recorder& r : g_rec) SetEvent(r.go);
  for (Recorder& r : g_rec) WaitForSingleObject(r.done, INFINITE);
  const int64_t c = Qpc();
  g.c->Unmap(g.ring, 0);
  const double us = Us(a, b) + Us(c, Qpc());
  for (Recorder& r : g_rec) CHECK(r.hr);
  return us;
}

// --- The calling thread
uint64_t g_sink = 1;
__declspec(noinline) void Work(uint64_t iters) {
  uint64_t x = g_sink;
  for (uint64_t i = 0; i < iters; ++i) x = x * 6364136223846793005ull + 1442695040888963407ull;
  g_sink = x | 1;
}
inline uint32_t Pick(const Op& o, uint32_t n) {
  if (o.i != kAgain) g.last[o.kind] = o.i % n;
  return g.last[o.kind];
}
// The bench's own cost and the other work, without any call: to subtract.
__declspec(noinline) void PlayNothing(const std::vector<Op>& ops, uint64_t work) {
  uint64_t sink = 0;
  for (const Op& o : ops) {
    sink += o.i + o.slot;
    if (o.kind == kDraw && work) Work(work);
  }
  g_sink += sink * 2;
}
__declspec(noinline) void Play(const std::vector<Op>& ops, uint64_t work) {
  ID3D11DeviceContext* const c = g.c;
  const UINT stride = 16, off = 0;
  for (const Op& o : ops) {
    switch (o.kind) {
      case kSrvVs: c->VSSetShaderResources(o.slot, o.n, &g.srv[o.i % (kViews - 16)]); break;
      case kSrvPs: c->PSSetShaderResources(o.slot, o.n, &g.srv[o.i % (kViews - 16)]); break;
      case kCbUpdate: c->UpdateSubresource(g.cb[o.i % kCbs], 0, nullptr, g.cbData.data() + (o.i / kCbs % 4096) * 4, 0, 0); break;
      case kVb: c->IASetVertexBuffers(0, 1, &g.vb[o.i % kMeshes], &stride, &off); break;
      case kIb: c->IASetIndexBuffer(g.ib[o.i % kMeshes], DXGI_FORMAT_R16_UINT, 0); break;
      case kVsSet: c->VSSetShader(g.vs[Pick(o, kShaders)], nullptr, 0); break;
      case kPsSet: c->PSSetShader(g.ps[Pick(o, kShaders)], nullptr, 0); break;
      case kVsCb: c->VSSetConstantBuffers(0, 1, &g.cb[Pick(o, kCbs)]); break;
      case kPsCb: c->PSSetConstantBuffers(1, 1, &g.cb[Pick(o, kCbs)]); break;
      case kVsSamp: c->VSSetSamplers(0, 1, &g.samp[Pick(o, 4)]); break;
      case kPsSamp: c->PSSetSamplers(0, 1, &g.samp[Pick(o, 4)]); break;
      case kLayout: c->IASetInputLayout(g.il[Pick(o, 2)]); break;
      case kTopo: c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); break;
      case kBlend: c->OMSetBlendState(g.blend[Pick(o, 2)], nullptr, ~0u); break;
      case kDepth: c->OMSetDepthStencilState(g.depth[Pick(o, 2)], 0); break;
      case kRaster: c->RSSetState(g.raster[Pick(o, 2)]); break;
      case kMap: {  // the buffers are not read by a draw here (DCS's are)
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(c->Map(g.dyn[o.i % 8], 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
          memcpy(m.pData, g.cbData.data(), 4096), c->Unmap(g.dyn[o.i % 8], 0);
        break;
      }
      case kList: c->ExecuteCommandList(g_cl[o.i % kLists], TRUE); break;
      case kPass: {
        const float black[4] = {};
        const D3D11_VIEWPORT vp{0, 0, static_cast<float>(kSide), static_cast<float>(kSide), 0, 1};
        c->OMSetRenderTargets(1, &g.rtv[o.i % kTargets], g.dsv), c->RSSetViewports(1, &vp);
        c->ClearDepthStencilView(g.dsv, D3D11_CLEAR_DEPTH, 0.f, 0);
        if (o.i < kTargets) c->ClearRenderTargetView(g.rtv[o.i], black);
        break;
      }
      case kDraw:
        c->DrawIndexed(36, 0, 0);
        if (work) Work(work);
        break;
      default: break;
    }
  }
}

void WaitQuery(ID3D11Query* q, void* data, UINT bytes) {
  const ULONGLONG t0 = GetTickCount64();
  HRESULT hr;
  while ((hr = g.c->GetData(q, data, bytes, 0)) == S_FALSE) {
    if (GetTickCount64() - t0 > 10000) Fail("the GPU did not finish a frame in 10 s", 0);
    Sleep(0);
  }
  CHECK(hr);
}
uint64_t ThreadCycles(HANDLE h) {
  ULONG64 c = 0;
  QueryThreadCycleTime(h, &c);
  return c;
}
uint64_t ProcessCycles() {
  ULONG64 c = 0;
  QueryProcessCycleTime(GetCurrentProcess(), &c);
  return c;
}
// One frame, drained, its time on the calling thread in us.
double DrainedFrame(const std::vector<Op>& ops, uint64_t work) {
  const double own = RecordLists();
  FullState(g.c, 0);
  memset(g.last, 0, sizeof(g.last));
  const int64_t t0 = Qpc();
  Play(ops, work);
  g.c->End(g.ev[0]), g.c->Flush();
  const double us = own + Us(t0, Qpc());
  WaitQuery(g.ev[0], nullptr, 0);
  return us;
}

struct Block {
  double callUs, nullUs, recorderCpuUs, otherCpuUs, gpuUs;
};
// `frames` frames with at most two in flight, as a game: what a runtime puts on its own threads can overlap the stream.
Block RunBlock(const std::vector<Op>& ops, int frames, uint64_t work, double cyclesPerUs) {
  std::vector<double> call, null, gpu;
  const int warm = 3;
  uint64_t p0 = 0, me0 = 0, r0 = 0;
  const auto recorders = [] { return ThreadCycles(g_rec[0].thread) + ThreadCycles(g_rec[1].thread); };
  const auto readGpu = [&](int f) {
    if (f < 0) return;
    const int k = f & 3;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
    UINT64 a = 0, b = 0;
    WaitQuery(g.ev[k], nullptr, 0), WaitQuery(g.dj[k], &d, sizeof(d)), WaitQuery(g.ts[k][0], &a, 8), WaitQuery(g.ts[k][1], &b, 8);
    if (f >= warm && !d.Disjoint && d.Frequency) gpu.push_back(static_cast<double>(b - a) * 1e6 / static_cast<double>(d.Frequency));
  };
  for (int f = 0; f < warm + frames; ++f) {
    readGpu(f - 2);
    if (f == warm) p0 = ProcessCycles(), me0 = ThreadCycles(GetCurrentThread()), r0 = recorders();
    const double own = RecordLists();
    const int k = f & 3;
    FullState(g.c, 0);
    memset(g.last, 0, sizeof(g.last));
    g.c->Begin(g.dj[k]), g.c->End(g.ts[k][0]);
    const int64_t t0 = Qpc();
    Play(ops, work);
    g.c->End(g.ts[k][1]), g.c->End(g.dj[k]), g.c->End(g.ev[k]);
    g.c->Flush();
    const double us = own + Us(t0, Qpc());
    if (f >= warm) call.push_back(us);
  }
  readGpu(warm + frames - 2), readGpu(warm + frames - 1);
  const uint64_t p1 = ProcessCycles(), me1 = ThreadCycles(GetCurrentThread()), r1 = recorders();
  for (int f = 0; f < 5; ++f) {
    const int64_t t0 = Qpc();
    PlayNothing(ops, work);
    null.push_back(Us(t0, Qpc()));
  }
  const double perFrame = 1.0 / (cyclesPerUs * frames);
  Block o{};
  o.callUs = Median(call), o.nullUs = Median(null), o.gpuUs = Median(gpu);
  o.recorderCpuUs = static_cast<double>(r1 - r0) * perFrame;
  o.otherCpuUs = static_cast<double>((p1 - p0) - (me1 - me0) - (r1 - r0)) * perFrame;  // the runtime's and the driver's own threads
  return o;
}

// One call class: 4,000 draws with a constant update and a vertex buffer each, against the same with four more calls of
// the class per draw, alternated. The difference holds the call and what the draw then does about it.
double ClassNs(Kind kind, uint64_t seed) {
  const int kD = 4000, extra = kind == kList || kind == kPass ? 1 : 4, every = kind == kList ? 400 : kind == kPass ? 100 : 1;
  Rng r{seed};
  std::vector<Op> base, with;
  uint32_t added = 0;
  for (int d = 0; d < kD; ++d) {
    const Op fixed[] = {{kCbUpdate, 0, 0, r()}, {kVb, 0, 0, r()}};
    for (const Op& o : fixed) base.push_back(o), with.push_back(o);
    if (d % every == 0)
      for (int k = 0; k < extra; ++k) with.push_back({kind, static_cast<uint8_t>(r.Below(8)), 3, kind == kPass ? kTargets + r.Below(64) : r.Below(1u << 30)}), ++added;
    base.push_back({kDraw, 0, 0, 0}), with.push_back({kDraw, 0, 0, 0});
  }
  RecordLists();
  std::vector<double> diff;
  for (int n = 0; n < 20; ++n) {
    double us[2] = {};
    for (int s = 0; s < 2; ++s) {
      const int w = (s + n) & 1;
      FullState(g.c, 0);
      memset(g.last, 0, sizeof(g.last));
      const int64_t t0 = Qpc();
      Play(w ? with : base, 0);
      g.c->End(g.ev[0]), g.c->Flush();
      us[w] = Us(t0, Qpc());
      WaitQuery(g.ev[0], nullptr, 0);
    }
    if (n >= 5) diff.push_back((us[1] - us[0]) * 1000.0 / added);  // the first passes compile what the class adds
  }
  return Median(diff);
}

// The four targets after one frame of the shipped mix, into <out>\<name>.rgba.
void SaveImage(const std::vector<Op>& ops, const std::wstring& file) {
  DrainedFrame(ops, 0);
  D3D11_TEXTURE2D_DESC td{};
  g.rt[0]->GetDesc(&td);
  td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Texture2D* s = nullptr;
  CHECK(g.dev->CreateTexture2D(&td, nullptr, &s));
  FILE* f = nullptr;
  if (_wfopen_s(&f, file.c_str(), L"wb") || !f) Fail("the image file could not be written (--out)", 0);
  for (ID3D11Texture2D* t : g.rt) {
    g.c->CopyResource(s, t);
    D3D11_MAPPED_SUBRESOURCE m{};
    CHECK(g.c->Map(s, 0, D3D11_MAP_READ, 0, &m));
    for (uint32_t y = 0; y < kSide; ++y) fwrite(static_cast<const uint8_t*>(m.pData) + y * m.RowPitch, 4, kSide, f);
    g.c->Unmap(s, 0);
  }
  fclose(f);
  Rel(s);
}

int Child(const std::string& arm, uint64_t iters, bool mt, const std::wstring& image, const std::wstring& dll) {
  MakeDevice(arm, dll, mt);
  for (uint32_t l = 0; l < kLists; ++l) {
    ID3D11DeviceContext* d = nullptr;
    CHECK(g.dev->CreateDeferredContext(0, &d));
    CHECK(d->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g_def[l])));
    d->Release();
  }
  SetThreadAffinityMask(GetCurrentThread(), 1ull << 4);  // the calling thread on one core; everything else where Windows puts it
  const int64_t q0 = Qpc();
  const uint64_t c0 = __rdtsc();
  Sleep(200);
  const double cyclesPerUs = static_cast<double>(__rdtsc() - c0) / Us(q0, Qpc());
  MakeObjects();
  for (uint32_t k = 0; k < 2; ++k) {
    g_rec[k].id = k, g_rec[k].go = CreateEventW(nullptr, FALSE, FALSE, nullptr), g_rec[k].done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_rec[k].thread = CreateThread(nullptr, 0, &RecorderMain, &g_rec[k], 0, nullptr);
  }
  const std::vector<Op> mix[4] = {MakeStream(false, 1, 0x5eed1001), MakeStream(true, 1, 0x5eed1001), MakeStream(false, 0.5, 0x5eed1001),
                                  MakeStream(false, 2, 0x5eed1001)};
  // Every pipeline compiled before any timing: frames of every mix until the process stays idle between them (a
  // runtime that compiles optimised pipelines in the background goes on after the first frame).
  const uint64_t p0 = ProcessCycles(), me0 = ThreadCycles(GetCurrentThread());
  const int64_t w0 = Qpc();
  const double cold = DrainedFrame(mix[0], 0), coldFull = DrainedFrame(mix[1], 0);
  double worst = 0, settled = 0;
  int idle = 0, frames = 2;
  while (idle < 5 && Us(w0, Qpc()) < 90e6) {
    std::vector<double> v;
    for (int k = 0; k < 8; ++k, ++frames) v.push_back(DrainedFrame(mix[k & 3], 0));
    settled = std::min(v[0], v[4]), worst = std::max(worst, v[0]);
    const uint64_t a = ProcessCycles();
    const int64_t t = Qpc();
    Sleep(200);
    idle = static_cast<double>(ProcessCycles() - a) < 0.02 * cyclesPerUs * Us(t, Qpc()) ? idle + 1 : 0;
  }
  printf("INFO %s: warm-up %.1f s, %d frames%s; first frame %.1f ms cold (%.1f ms the first unfiltered one), worst after it %.1f ms, settled %.1f ms; "
         "CPU of its other threads so far %.0f ms\n",
         arm.c_str(), Us(w0, Qpc()) / 1e6, frames, idle < 5 ? ", NOT IDLE after 90 s (still compiling?)" : "", cold / 1000, coldFull / 1000, worst / 1000,
         settled / 1000, static_cast<double>((ProcessCycles() - p0) - (ThreadCycles(GetCurrentThread()) - me0)) / cyclesPerUs / 1000);
  SaveImage(mix[0], image);
  uint32_t n[kKinds] = {};
  for (const Op& o : mix[0]) ++n[o.kind];
  printf("INFO %s: calls a frame on the calling thread: shipped %zu (assumed rates halved %zu, doubled %zu), unfiltered %zu\n", arm.c_str(), mix[0].size(),
         mix[2].size(), mix[3].size(), mix[1].size());
  printf("READY %u %u\n", g_adapter.VendorId, g_adapter.DeviceId), fflush(stdout);
  char line[256];
  while (fgets(line, sizeof(line), stdin)) {
    int m = 0, w = 0, count = 0, k = 0;
    if (sscanf_s(line, "block %d %d %d", &m, &w, &count) == 3) {
      const Block b = RunBlock(mix[m & 3], count, w ? iters : 0, cyclesPerUs);
      printf("B %.3f %.3f %.3f %.3f %.3f\n", b.callUs, b.nullUs, b.recorderCpuUs, b.otherCpuUs, b.gpuUs);
    } else if (sscanf_s(line, "class %d", &k) == 1 && k >= 0 && k < kKinds) {
      printf("C %.2f %u\n", ClassNs(static_cast<Kind>(k), 0x5eed2000ull + static_cast<uint64_t>(k)), n[k]);
    } else {
      break;
    }
    if (const HRESULT hr = g.dev->GetDeviceRemovedReason(); FAILED(hr)) Fail("the device was removed", static_cast<unsigned long>(hr));
    fflush(stdout);
  }
  fflush(stdout);
  ExitProcess(0);  // the recorders still wait on their events
}

// ---------------------------------------------------------------------------------------------------------------------
// The parent
// ---------------------------------------------------------------------------------------------------------------------
struct Proc {
  std::string arm;
  HANDLE process = nullptr, in = nullptr, out = nullptr;
  uint32_t vendor = 0, device = 0;
  std::vector<uint8_t> image;
};
std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

bool Start(Proc& p, uint64_t iters, bool mt, const std::wstring& outDir, const std::wstring& dll, const std::wstring& state) {
  wchar_t exe[MAX_PATH];
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  HANDLE inR = nullptr, outW = nullptr;
  if (!CreatePipe(&inR, &p.in, &sa, 0) || !CreatePipe(&p.out, &outW, &sa, 0)) return false;
  SetHandleInformation(p.in, HANDLE_FLAG_INHERIT, 0), SetHandleInformation(p.out, HANDLE_FLAG_INHERIT, 0);
  const bool ext = p.arm == "external";
  std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --child " + (p.arm == "native2" ? L"native" : Wide(p.arm)) + L" " + std::to_wstring(iters) +
                     (mt ? L" 1" : L" 0") + L" \"" + outDir + L"\\" + Wide(p.arm) + L".rgba\" \"" + (ext ? dll : L"-") + L"\" " + std::to_wstring(g_cbUpdates);
  // The external arm's environment only (DXVK 3.2.1's README and dxvk.conf; the names are in its DLLs too): caches and
  // logs in the state folder, which is also its working folder (a dxvk.conf is looked for there). It may report an
  // NVIDIA card as an AMD one: off, so that the same-adapter check reads the truth. The Vulkan loader's
  // implicit layers (overlays) stay out of the measurement.
  const std::pair<const wchar_t*, std::wstring> env[] = {{L"DXVK_SHADER_CACHE_PATH", state}, {L"DXVK_LOG_PATH", state}, {L"DXVK_LOG_LEVEL", L"info"},
                                                         {L"DXVK_CONFIG", L"dxgi.hideNvidiaGpu = False"}, {L"VK_LOADER_LAYERS_DISABLE", L"~implicit~"}};
  if (ext)
    for (const auto& e : env) SetEnvironmentVariableW(e.first, e.second.c_str());
  STARTUPINFOW si{sizeof(si)};
  si.dwFlags = STARTF_USESTDHANDLES, si.hStdInput = inR, si.hStdOutput = outW, si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
  PROCESS_INFORMATION pi{};
  const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, ext ? state.c_str() : nullptr, &si, &pi);
  if (ext)
    for (const auto& e : env) SetEnvironmentVariableW(e.first, nullptr);
  CloseHandle(inR), CloseHandle(outW);
  if (!ok) return printf("  %s: process not started (%lu)\n", p.arm.c_str(), GetLastError()), false;
  CloseHandle(pi.hThread);
  p.process = pi.hProcess;
  return true;
}
// The next line that is not INFO (those are printed). Empty: the child ended or said ERROR.
std::string ReadLine(Proc& p) {
  for (;;) {
    std::string s;
    char ch = 0;
    DWORD n = 0;
    while (ReadFile(p.out, &ch, 1, &n, nullptr) && n == 1 && ch != '\n')
      if (ch != '\r') s += ch;
    if (s.rfind("INFO ", 0) == 0) {
      printf("  %s\n", s.c_str() + 5);
      continue;
    }
    if (s.empty() || s.rfind("ERROR", 0) == 0) {
      printf("  %s: %s\n", p.arm.c_str(), s.empty() ? "ended without an answer" : s.c_str());
      return {};
    }
    return s;
  }
}
std::string Ask(Proc& p, const char* what) {
  DWORD n = 0;
  if (!WriteFile(p.in, what, static_cast<DWORD>(strlen(what)), &n, nullptr)) return {};
  return ReadLine(p);
}
// Two-sided 90 % bounds of the mean (each side one-sided 95 %), Student's t.
struct Stat {
  double mean, sd, lo, hi;
};
Stat Stats(const std::vector<double>& v) {
  Stat s{};
  const double n = static_cast<double>(v.size());
  if (v.size() < 2) return s;
  for (double x : v) s.mean += x / n;
  for (double x : v) s.sd += (x - s.mean) * (x - s.mean) / (n - 1);
  s.sd = std::sqrt(s.sd);
  const double d = n - 1, t = 1.6449 + 1.5238 / d + 1.4203 / (d * d), h = t * s.sd / std::sqrt(n);
  s.lo = s.mean - h, s.hi = s.mean + h;
  return s;
}

}  // namespace

int main(int argc, char** argv) {
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  g_usPerQpc = 1e6 / static_cast<double>(f.QuadPart);
  int wargc = 0;
  wchar_t** const wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
  if (argc == 8 && wargc == 8 && strcmp(argv[1], "--child") == 0) return g_cbUpdates = static_cast<uint32_t>(atoi(argv[7])), Child(argv[2], _strtoui64(argv[3], nullptr, 10), argv[4][0] == '1', wargv[5], wargv[6]);
  int rounds = 30, frames = 12, workNs = 640;
  bool mt = false;
  std::wstring dll, outDir, state;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const bool more = i + 1 < argc;
    if (a == "--mt") mt = true;
    else if (more && a == "--rounds") rounds = std::max(4, atoi(argv[++i]));
    else if (more && a == "--frames") frames = std::max(4, atoi(argv[++i]));
    else if (more && a == "--work") workNs = std::max(0, atoi(argv[++i]));
    else if (more && a == "--uploads") g_cbUpdates = static_cast<uint32_t>(std::max(0, atoi(argv[++i])));
    else if (more && a == "--dll") dll = wargv[++i];
    else if (more && a == "--out") outDir = wargv[++i];
    else if (more && a == "--state") state = wargv[++i];
    else return printf("unknown argument %s\n", argv[i]), 2;
  }
  wchar_t full[1024] = {};
  if (outDir.empty() || !GetFullPathNameW(outDir.c_str(), 1024, full, nullptr)) return printf("--out <folder> is needed\n"), 2;
  outDir = full;
  CreateDirectoryW(outDir.c_str(), nullptr);
  if (!dll.empty()) {
    if (state.empty() || !GetFullPathNameW(state.c_str(), 1024, full, nullptr)) return printf("--dll needs --state <folder>\n"), 2;
    state = full;
    CreateDirectoryW(state.c_str(), nullptr);
    if (!GetFullPathNameW(dll.c_str(), 1024, full, nullptr) || GetFileAttributesW(full) == INVALID_FILE_ATTRIBUTES) return printf("no such d3d11.dll\n"), 2;
    dll = full;
  }
  if (!gpulock::Take()) return printf("another test process kept the GPU\n"), 2;
  // The other work in loop turns, calibrated once here: every arm does the same number.
  SetThreadAffinityMask(GetCurrentThread(), 1ull << 4);
  double best = 1e30;
  for (int k = 0; k < 20; ++k) {
    const int64_t t0 = Qpc();
    Work(2000000);
    best = std::min(best, Us(t0, Qpc()));
  }
  SetThreadAffinityMask(GetCurrentThread(), 1ull);  // out of the arms' way; a child inherits the process's mask, not this
  const uint64_t iters = static_cast<uint64_t>(workNs * 2000000.0 / (best * 1000.0) + 0.5);
  std::vector<Proc> arms(dll.empty() ? 3 : 4);
  const char* const names[] = {"native", "native2", "on12", "external"};
  printf("d3d12_wrapper_bench: %d rounds, %d frames a block, %d ns of other work per draw, %u constant uploads, multithread protection %s\n", rounds, frames, workNs, g_cbUpdates, mt ? "on" : "off");
  bool ok = true;
  for (size_t k = 0; k < arms.size() && ok; ++k) {
    Proc& p = arms[k];
    p.arm = names[k];
    ok = Start(p, iters, mt, outDir, dll, state) && sscanf_s(ReadLine(p).c_str(), "READY %u %u", &p.vendor, &p.device) == 2;
    if (ok && (p.vendor != arms[0].vendor || p.device != arms[0].device)) {
      printf("  %s runs on another adapter than native (%04x:%04x, %04x:%04x)\n", p.arm.c_str(), p.vendor, p.device, arms[0].vendor, arms[0].device);
      ok = false;
    }
    if (!ok) break;
    FILE* file = nullptr;
    p.image.resize(static_cast<size_t>(kSide) * kSide * 4 * kTargets);
    if (_wfopen_s(&file, (outDir + L"\\" + Wide(p.arm) + L".rgba").c_str(), L"rb") || !file) ok = false;
    if (file) ok = fread(p.image.data(), 1, p.image.size(), file) == p.image.size(), fclose(file);
    size_t lit = 0, px = 0;
    int worst = 0;
    for (size_t i = 0; i < p.image.size(); i += 4) {
      int d = 0;
      for (size_t j = 0; j < 4; ++j) d = std::max(d, std::abs(static_cast<int>(p.image[i + j]) - static_cast<int>(arms[0].image[i + j])));
      lit += (p.image[i] | p.image[i + 1] | p.image[i + 2] | p.image[i + 3]) != 0, px += d != 0, worst = std::max(worst, d);
    }
    printf("  %s image: %zu of %zu pixels drawn; against native: %s", p.arm.c_str(), lit, p.image.size() / 4, px ? "NOT equal" : "bytes equal");
    if (px) printf(", %zu pixels differ, by at most %d / 255", px, worst);
    printf("\n");
    if (lit < p.image.size() / 40) printf("  %s drew almost nothing: no comparison\n", p.arm.c_str()), ok = false;
  }
  constexpr size_t kConds = 6;
  struct {
    const char* name;
    int mix, work;
  } const conds[kConds] = {{"shipped + other work (the RULE)", 0, 1}, {"shipped, API alone", 0, 0}, {"unfiltered + other work", 1, 1}, {"unfiltered, API alone", 1, 0},
                           {"shipped + other work, ASSUMED rates halved", 2, 1}, {"shipped + other work, ASSUMED rates doubled", 3, 1}};
  std::vector<std::vector<std::vector<Block>>> res(arms.size(), std::vector<std::vector<Block>>(kConds));
  for (int r = 0; r < rounds && ok; ++r)
    for (size_t cond = 0; cond < kConds && ok; ++cond)
      for (size_t n = 0; n < arms.size() && ok; ++n) {
        const size_t at = (n + static_cast<size_t>(r / 2)) % arms.size(), k = r & 1 ? arms.size() - 1 - at : at;
        char q[64];
        snprintf(q, sizeof(q), "block %d %d %d\n", conds[cond].mix, conds[cond].work, frames);
        Block b{};
        ok = sscanf_s(Ask(arms[k], q).c_str(), "B %lf %lf %lf %lf %lf", &b.callUs, &b.nullUs, &b.recorderCpuUs, &b.otherCpuUs, &b.gpuUs) == 5;
        if (ok) res[k][cond].push_back(b);
      }
  std::vector<std::string> verdict[kConds];  // per wrapper
  for (size_t cond = 0; cond < kConds && ok; ++cond) {
    printf("\n%s, us per frame-equivalent (medians over %d rounds)\n", conds[cond].name, rounds);
    const bool alone = !conds[cond].work;
    bool invalid = false;
    for (size_t k = 0; k < arms.size(); ++k) {
      std::vector<double> call, api, rec, oth, gpu, ratio;
      for (size_t r = 0; r < static_cast<size_t>(rounds); ++r) {
        // API alone: the bench's own loop taken off both sides. The wrappers are read against the mean of the two natives.
        const auto v = [&](size_t arm) { return res[arm][cond][r].callUs - (alone ? res[arm][cond][r].nullUs : 0.0); };
        const Block& b = res[k][cond][r];
        call.push_back(b.callUs), api.push_back(b.callUs - b.nullUs), rec.push_back(b.recorderCpuUs), oth.push_back(b.otherCpuUs), gpu.push_back(b.gpuUs);
        ratio.push_back(100.0 * (v(k) / (k == 1 ? v(0) : 0.5 * (v(0) + v(1))) - 1.0));
      }
      const Stat s = Stats(ratio), c = Stats(call);
      printf("  %-8s calling thread %8.0f (sd %5.0f), of it in the calls %7.0f; runtime and driver threads %7.0f; list recording %6.0f; all threads %8.0f; GPU %7.0f",
             arms[k].arm.c_str(), Median(call), c.sd, Median(api), Median(oth), Median(rec), Median(call) + Median(rec) + Median(oth), Median(gpu));
      if (k) printf("; against native %+.1f %% [%+.1f, %+.1f]", s.mean, s.lo, s.hi);
      printf("\n");
      if (k == 1 && std::fabs(s.mean) > 3.0) invalid = true;
      if (k >= 2) verdict[cond].push_back(invalid ? "INVALID" : s.mean >= 10.0 ? "KILL" : s.hi <= -5.0 ? "WIN" : "NEITHER (no win)");
    }
  }
  if (ok) {
    printf("\nPer call, ns on the calling thread (4,000 draws with and without more calls of the class, median of 15)\n  %-40s %9s", "call", "shipped/f");
    for (const Proc& p : arms) printf(" %9s", p.arm.c_str());
    printf("\n");
    for (int c = 0; c < kKinds && ok; ++c) {
      if (c == kTopo) continue;  // never changes in this stream
      std::vector<double> ns;
      uint32_t perFrame = 0;
      for (Proc& p : arms) {
        char q[32];
        snprintf(q, sizeof(q), "class %d\n", c);
        double v = 0;
        ok = ok && sscanf_s(Ask(p, q).c_str(), "C %lf %u", &v, &perFrame) == 2;
        ns.push_back(v);
      }
      printf("  %-40s %9u", kKindNames[c], perFrame);
      for (double v : ns) printf(" %9.1f", v);
      printf("\n");
    }
  }
  for (Proc& p : arms) {
    if (p.in) CloseHandle(p.in);  // end of input: the child ends
    if (p.process && WaitForSingleObject(p.process, 10000) != WAIT_OBJECT_0) TerminateProcess(p.process, 1);
  }
  if (!ok) return printf("\nNOT COMPLETE: an arm failed (above); no verdict\n"), 1;
  printf("\n");
  for (size_t k = 2; k < arms.size(); ++k) {
    const std::string &a = verdict[0][k - 2], &half = verdict[4][k - 2], &twice = verdict[5][k - 2];
    const bool invalid = a == "INVALID" || half == "INVALID" || twice == "INVALID";
    printf("RULE %s: %s (assumed rates as written: %s; halved: %s; doubled: %s). For information, API alone: %s\n", arms[k].arm.c_str(),
           invalid ? "INVALID" : a == half && a == twice ? a.c_str() : "UNDECIDED", a.c_str(), half.c_str(), twice.c_str(), verdict[1][k - 2].c_str());
  }
  return 0;
}
