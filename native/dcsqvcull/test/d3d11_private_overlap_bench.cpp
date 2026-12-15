// Can our own GPU work run UNDER DCS's drawing with no wrapper at all? (dev/overlap-private, 2026-12-15; second opinion
// SO1 item b; ledger W-20.) DCS stays on its native D3D11 device. Our work goes to the COMPUTE queue of a PRIVATE D3D12
// device, as Cheeky and OFXR already have one, and shared fences join the two. d3d12_overlap_bench.cpp asked the same
// for one D3D12 device and gave 17 % at DCS's triangle density.
//
// GATE, written before any run: which of our GPU work could be independent of DCS's drawing at the time it would run?
// (busy ms of the 3D engine per real frame, F-4E Germany, frame generation at 3X held at 30 fps, trace of 2026-12-08,
// audit-2026-12-14/OUR-GPU.md)
//   Cheeky DLSS 5, 3.47      NO. dcs_transport_worker_branch.inc: DCS's context signals, then Waits for the job and at
//                            once composites its result into DCS's output. DCS's queue stands still for the whole job.
//                            Only DCS's own passes after DLSS, recorded and replayed later, would free it.
//   Quad Views, under 0.46   NO. It composes the finished frame on DCS's own immediate context, at the end of the frame.
//   OFXR synthesis, 1.11     YES by data: finished images; DCS's queue waits only for the copy of an image it is about
//     (+ 0.62 NVIDIA flow)   to write again (d3d11_bridge.cpp before_write). But in that flight DCS was idle beside it
//                            (0.03 ms busy): nothing to hide under while the frame rate is held.
//   OFXR composer, 0.91      YES, and it does run inside DCS's next frame today (0.29 an image; 0.58 at 2X).
// So 0.91 ms, at most 2.6 when the frame rate is not held, and 0 with frame generation off: over the 0.3 ms asked for,
// so the bench runs. Both OFXR passes DRAW into the runtime's sRGB images, which take no unordered access: a compute
// version needs one more full copy per image, not priced here.
//
// ** THE COMPUTE LOAD IS SYNTHETIC, NOT DLSS. ** The project's harness with the real DLSS (dlss_jitter_harness.cpp) runs
// it on a D3D11 immediate context, which has no compute queue.
//
// Arms:
//   graphics       D3D11, indexed 128 x 128 patches into three targets and depth, two 624 x 616 views. 26 triangles per
//                  pixel as DCS, the rest of the time filled in the pixel shader (decides); about 180 for information
//   compute        3 x 3 convolutions over 32 channels of 566 x 560, half floats, on the private compute queue
//   serial         as Cheeky today: D3D11 signals, Waits for the compute, then draws
//   both           released by one fence
//   serial+copies  serial, with what a real use needs: three inputs (colour, depth, motion, 1132 x 1120) copied into
//                  shared textures, a pass that reads them, a pass that writes the shared result (1698 x 1680), and its
//                  copy on D3D11 after the Wait
//   both+copies    the same parts, the drawing between the input copies and the Wait
//   both, direct   both, on the private DIRECT queue (what Cheeky and OFXR use today), for information
//   wall = last end - first begin on the GPU's clock (checked at the start: one clock for both devices)
//   overlap = (graphics + compute - wall) / the smaller of the two; copies and fences count as loss
//
// RULE, written before any run, on 26 per pixel with graphics 4.15 and compute 5.1 ms. One process gives one value (the
// mean of its repeats); the bounds are one-sided 95 % over at least 5 processes:
//   KILL           upper bound of "both" under 10 %
//   GO to design   lower bound of "both+copies" at 35 % or more
//   PARKED         between them
//   INVALID        a process whose A/A differs by more than 5 points or whose serial arm shows more than 5 %
// AMENDED AFTER THE FIRST RUN of 5 processes (private-1.log). By the line above all 5 were INVALID: serial was 6.4 to 6.7 %
// SLOWER than its parts, a loss of about 0.27 ms at every compute size. Hence the arm "serial, empty": the same hand-over
// with a job that does nothing. The check is now serial against graphics + compute + that hand-over, still 5 points. The
// limits for KILL and GO, and what counts as overlap, are unchanged (the hand-over still counts as loss).
//
// Built by hand, not part of the suite (quiet lock; never with DCS running; nothing else on the GPU):
//   scripts\msvc.cmd cl /nologo /W4 /O2 /EHsc /std:c++17 /DNOMINMAX native\dcsqvcull\test\d3d11_private_overlap_bench.cpp
//   d3d11_private_overlap_bench.exe --validate   (first: one small pass under both debug layers, no timing)
//   d3d11_private_overlap_bench.exe [--repeats 40]
#include <windows.h>
#include <d3d11_4.h>
#include <d3d11sdklayers.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "gpu_lock.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")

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

constexpr UINT kW = 624, kH = 616, kGrid = 128;         // a view, a patch
constexpr UINT kCw = 566, kCh = 560, kSlices = 8;       // the convolution: 8 slices of 4 channels
constexpr UINT kIw = kCw * 2, kIh = kCh * 2;            // the shared inputs
constexpr UINT kOw = kCw * 3, kOh = kCh * 3;            // the shared result
constexpr UINT64 kElems = UINT64{kCw} * kCh * kSlices;  // of 8 bytes
constexpr UINT kIndices = kGrid * kGrid * 6;
constexpr int kDcsPatches = 305;  // a view: 26 triangles per pixel
constexpr int kMaxPatches = 4000;
constexpr double kMaxMs = 50;  // one submission stays far from the driver's time-out

struct Rng {
  uint64_t s;
  uint32_t operator()() {
    s ^= s << 13, s ^= s >> 7, s ^= s << 17;
    return static_cast<uint32_t>(s >> 11);
  }
  float Unit() { return static_cast<float>((*this)() % 100000) / 100000.f; }
};

const char kHlsl[] = R"(
cbuffer P : register(b0) { float4 rect; float4 misc; };
struct VI { float3 p : P; float3 n : N; float2 u : U; };
struct VO { float4 p : SV_Position; float3 n : N; float2 u : U; };
VO vs(VI i) {
  VO o;
  o.p = float4(rect.xy + i.p.xy * rect.zw, misc.x + i.p.z * misc.y, 1);
  o.n = normalize(i.n + misc.zzz * 0.1);
  o.u = i.u;
  return o;
}
struct PO { float4 a : SV_Target0; float4 b : SV_Target1; float4 c : SV_Target2; };
PO ps(VO i) {
  PO o;
  o.a = float4(i.u, misc.z, 1);
  o.b = float4(i.n * 0.5 + 0.5, 1);
  float4 a = float4(i.u, i.n.xy);
  [loop] for (uint k = 0; k < (uint)misc.w; ++k) { a = a * 0.75 + a.yzwx * 0.2 + 0.01; a = a - a.wxyz * a * 0.125; }
  o.c = float4(i.u.yx, i.p.z, 1) + a * (misc.w > 0 ? 0.001 : 0);
  return o;
}
)";
const char kCompute[] = R"(
cbuffer P : register(b0) { uint4 dim; uint4 spare; };
cbuffer W : register(b1) { row_major float4x4 w[576]; };
RWStructuredBuffer<uint2> src : register(u0);
RWStructuredBuffer<uint2> dst : register(u1);
Texture2D<float4> inColor : register(t0);
Texture2D<float> inDepth : register(t1);
Texture2D<float2> inMotion : register(t2);
RWTexture2D<float4> result : register(u2);
float4 Get(uint i) { uint2 v = src[i]; return float4(f16tof32(v & 0xffff), f16tof32(v >> 16)); }
void Put(uint i, float4 f) { uint4 h = f32tof16(f); dst[i] = h.xy | (h.zw << 16); }
[numthreads(8, 8, 1)] void conv(uint3 id : SV_DispatchThreadID) {
  if (id.x >= dim.x || id.y >= dim.y) return;
  float4 s[8];
  [unroll] for (int k = 0; k < 8; ++k) s[k] = 0.1;
  [unroll] for (int y = 0; y < 3; ++y)
    [unroll] for (int x = 0; x < 3; ++x) {
      int2 q = clamp(int2(id.xy) + int2(x - 1, y - 1), 0, int2(dim.xy) - 1);
      uint at = (q.y * dim.x + q.x) * 8;
      [unroll] for (int c = 0; c < 8; ++c) {
        float4 f = Get(at + c);
        [unroll] for (int o = 0; o < 8; ++o) s[o] += mul(w[(y * 3 + x) * 64 + c * 8 + o], f);
      }
    }
  uint to = (id.y * dim.x + id.x) * 8;
  [unroll] for (int m = 0; m < 8; ++m) Put(to + m, clamp(s[m], 0, 8));
}
// The shared inputs into the first layer: four texels of each a cell.
[numthreads(8, 8, 1)] void unpack(uint3 id : SV_DispatchThreadID) {
  if (id.x >= dim.x || id.y >= dim.y) return;
  uint to = (id.y * dim.x + id.x) * 8;
  float4 d = 0, m0 = 0, m1 = 0;
  int2 at = int2(id.xy) * 2;
  [unroll] for (int k = 0; k < 4; ++k) Put(to + k, inColor.Load(int3(at + int2(k & 1, k >> 1), 0)));
  d.x = inDepth.Load(int3(at, 0)), d.y = inDepth.Load(int3(at + int2(1, 0), 0));
  d.z = inDepth.Load(int3(at + int2(0, 1), 0)), d.w = inDepth.Load(int3(at + int2(1, 1), 0));
  m0.xy = inMotion.Load(int3(at, 0)), m0.zw = inMotion.Load(int3(at + int2(1, 0), 0));
  m1.xy = inMotion.Load(int3(at + int2(0, 1), 0)), m1.zw = inMotion.Load(int3(at + int2(1, 1), 0));
  Put(to + 4, d), Put(to + 5, m0), Put(to + 6, m1), Put(to + 7, 0.5);
}
// The last layer into the shared result, three texels a cell and side.
[numthreads(8, 8, 1)] void pack(uint3 id : SV_DispatchThreadID) {
  if (id.x >= dim.x * 3 || id.y >= dim.y * 3) return;
  uint2 cell = id.xy / 3, part = id.xy % 3;
  result[id.xy] = Get((cell.y * dim.x + cell.x) * 8 + min(part.y * 3 + part.x, 7));
}
)";

// ---------------------------------------------------------------------------------------------------------------------
// Devices, objects
// ---------------------------------------------------------------------------------------------------------------------
// DCS's side
ID3D11Device5* g_d11 = nullptr;
ID3D11DeviceContext4* g_ctx = nullptr;
ID3D11Buffer *g_vb = nullptr, *g_ib = nullptr, *g_cb = nullptr;
ID3D11VertexShader* g_vs = nullptr;
ID3D11PixelShader* g_ps = nullptr;
ID3D11InputLayout* g_layout = nullptr;
ID3D11DepthStencilState* g_depth = nullptr;
ID3D11RasterizerState* g_raster = nullptr;
ID3D11Texture2D *g_rt[3] = {}, *g_native[3] = {}, *g_final = nullptr;  // `native`: what the game would hand over
ID3D11RenderTargetView* g_rtv[3] = {};
ID3D11DepthStencilView* g_dsv = nullptr;
ID3D11Query *g_t0 = nullptr, *g_t1 = nullptr, *g_disjoint = nullptr;
// The private side
struct List {
  ID3D12CommandAllocator* alloc = nullptr;
  ID3D12GraphicsCommandList* l = nullptr;
};
ID3D12Device* g_d12 = nullptr;
ID3D12CommandQueue *g_compute = nullptr, *g_direct = nullptr;
ID3D12QueryHeap* g_stamps = nullptr;
ID3D12Resource* g_stampRead = nullptr;
const UINT64* g_ticks = nullptr;
ID3D12RootSignature* g_root = nullptr;
ID3D12PipelineState *g_conv = nullptr, *g_unpack = nullptr, *g_pack = nullptr;
ID3D12Resource *g_weights = nullptr, *g_buf[4] = {};  // the fixed input; to and fro; the unpacked input
ID3D12DescriptorHeap* g_views = nullptr;
List g_empty;                      // timestamps only
List g_plain, g_full, g_onDirect;  // the layers; the layers with the passes on shared textures; the layers on the direct queue
// Both: a texture and a fence the two devices share
struct Shared {
  ID3D12Resource* r12 = nullptr;
  ID3D11Texture2D* r11 = nullptr;
} g_in[3], g_out;
struct Fence {
  ID3D12Fence* f12 = nullptr;
  ID3D11Fence* f11 = nullptr;
  UINT64 at = 0;
} g_start, g_ready, g_result, g_end;  // the gate; D3D11's inputs are there; the compute is done; D3D11 is done
HANDLE g_event = nullptr;
UINT64 g_freq = 0;
const DXGI_FORMAT kTargets[3] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT};
const DXGI_FORMAT kInputs[3] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16G16_FLOAT};

ID3D12Resource* Buffer(UINT64 bytes, D3D12_HEAP_TYPE type, bool uav = false) {
  D3D12_HEAP_PROPERTIES hp{};
  hp.Type = type;
  D3D12_RESOURCE_DESC d{};
  d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, d.Width = bytes, d.Height = d.DepthOrArraySize = d.MipLevels = 1, d.SampleDesc.Count = 1;
  d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR, d.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
  const D3D12_RESOURCE_STATES s = type == D3D12_HEAP_TYPE_UPLOAD     ? D3D12_RESOURCE_STATE_GENERIC_READ
                                  : type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST
                                                                     : D3D12_RESOURCE_STATE_COMMON;
  ID3D12Resource* r = nullptr;
  CHECK(g_d12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, s, nullptr, IID_PPV_ARGS(&r)));
  return r;
}
// As Cheeky makes them (d3d11_d3d12_transport.cpp, try_create_shared_texture12).
Shared SharedTexture(UINT w, UINT h, DXGI_FORMAT f, D3D12_RESOURCE_FLAGS flags) {
  D3D12_HEAP_PROPERTIES hp{};
  hp.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC d{};
  d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, d.Width = w, d.Height = h, d.DepthOrArraySize = d.MipLevels = 1, d.Format = f;
  d.SampleDesc.Count = 1, d.Flags = flags | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
  Shared s;
  CHECK(g_d12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_SHARED, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&s.r12)));
  HANDLE handle = nullptr;
  CHECK(g_d12->CreateSharedHandle(s.r12, nullptr, GENERIC_ALL, nullptr, &handle));
  CHECK(g_d11->OpenSharedResource1(handle, IID_PPV_ARGS(&s.r11)));
  CloseHandle(handle);
  return s;
}
Fence SharedFence() {
  Fence f;
  CHECK(g_d12->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&f.f12)));
  HANDLE handle = nullptr;
  CHECK(g_d12->CreateSharedHandle(f.f12, nullptr, GENERIC_ALL, nullptr, &handle));
  CHECK(g_d11->OpenSharedFence(handle, IID_PPV_ARGS(&f.f11)));
  CloseHandle(handle);
  return f;
}
ID3D11Texture2D* Texture11(UINT w, UINT h, DXGI_FORMAT f, UINT bind, const D3D11_SUBRESOURCE_DATA* data = nullptr, bool read = false) {
  D3D11_TEXTURE2D_DESC d{};
  d.Width = w, d.Height = h, d.MipLevels = d.ArraySize = 1, d.Format = f, d.SampleDesc.Count = 1, d.BindFlags = bind;
  if (read) d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Texture2D* t = nullptr;
  CHECK(g_d11->CreateTexture2D(&d, data, &t));
  return t;
}
ID3D11Buffer* Buffer11(const void* data, UINT bytes, UINT bind) {
  const D3D11_BUFFER_DESC d{bytes, data ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT, bind, 0, 0, 0};
  const D3D11_SUBRESOURCE_DATA s{data, 0, 0};
  ID3D11Buffer* b = nullptr;
  CHECK(g_d11->CreateBuffer(&d, data ? &s : nullptr, &b));
  return b;
}
ID3DBlob* Compile(const char* src, size_t bytes, const char* entry, const char* target) {
  ID3DBlob *b = nullptr, *e = nullptr;
  if (FAILED(D3DCompile(src, bytes, nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    Fail(e ? static_cast<const char*>(e->GetBufferPointer()) : entry, 0);
  if (e) e->Release();
  return b;
}
void WaitFor(const Fence& f) {
  CHECK(g_d12->GetDeviceRemovedReason());
  CHECK(g_d11->GetDeviceRemovedReason());
  if (f.f12->GetCompletedValue() < f.at) {
    CHECK(f.f12->SetEventOnCompletion(f.at, g_event));
    if (WaitForSingleObject(g_event, 10000) != WAIT_OBJECT_0) Fail("the GPU did not finish in 10 s", 0);
  }
  CHECK(g_d12->GetDeviceRemovedReason());  // a removed device completes its fences
  CHECK(g_d11->GetDeviceRemovedReason());
}
void Begin(List& l, D3D12_COMMAND_LIST_TYPE type) {
  if (!l.l) {
    CHECK(g_d12->CreateCommandAllocator(type, IID_PPV_ARGS(&l.alloc)));
    CHECK(g_d12->CreateCommandList(0, type, l.alloc, nullptr, IID_PPV_ARGS(&l.l)));
  } else {
    CHECK(l.alloc->Reset());
    CHECK(l.l->Reset(l.alloc, nullptr));
  }
}
void UavBarrier(ID3D12GraphicsCommandList* l) {
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;  // no resource: every one
  l->ResourceBarrier(1, &b);
}
void Execute(ID3D12CommandQueue* q, List& l) {
  ID3D12CommandList* const one[1] = {l.l};
  q->ExecuteCommandLists(1, one);
}

int g_patches = 0, g_psWork = 0;  // a view's patches; turns of the pixel shader's loop
// Every patch's constants, one 256-byte window each.
void SetGraphics(int patches, int psWork) {
  if (patches > kMaxPatches) Fail("more patches than the buffer holds", 0);
  g_patches = patches, g_psWork = psWork;
  static std::vector<float> c(size_t{kMaxPatches} * 2 * 64);
  Rng r{0x5eed1212};
  for (int k = 0; k < patches * 2; ++k) {
    const float side = 0.17f + 0.12f * r.Unit();
    const float v[8] = {(2 - side) * r.Unit() - 1, (2 - side) * r.Unit() - 1, side, side, 0.1f + 0.8f * r.Unit(), 0.02f, r.Unit(), static_cast<float>(psWork)};
    memcpy(&c[static_cast<size_t>(k) * 64], v, sizeof(v));
  }
  g_ctx->UpdateSubresource(g_cb, 0, nullptr, c.data(), 0, 0);
}
void Draw() {
  g_ctx->OMSetRenderTargets(3, g_rtv, g_dsv), g_ctx->OMSetDepthStencilState(g_depth, 0), g_ctx->RSSetState(g_raster);
  const float zero[4] = {};
  for (ID3D11RenderTargetView* v : g_rtv) g_ctx->ClearRenderTargetView(v, zero);
  g_ctx->ClearDepthStencilView(g_dsv, D3D11_CLEAR_DEPTH, 0.f, 0);
  const UINT stride = 32, none = 0, count = 16;
  g_ctx->IASetInputLayout(g_layout), g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  g_ctx->IASetVertexBuffers(0, 1, &g_vb, &stride, &none), g_ctx->IASetIndexBuffer(g_ib, DXGI_FORMAT_R16_UINT, 0);
  g_ctx->VSSetShader(g_vs, nullptr, 0), g_ctx->PSSetShader(g_ps, nullptr, 0);
  for (int view = 0; view < 2; ++view) {
    const D3D11_VIEWPORT vp{static_cast<float>(view) * kW, 0, kW, kH, 0, 1};
    g_ctx->RSSetViewports(1, &vp);
    for (int k = 0; k < g_patches; ++k) {
      const UINT first = static_cast<UINT>(view * g_patches + k) * 16;
      g_ctx->VSSetConstantBuffers1(0, 1, &g_cb, &first, &count), g_ctx->PSSetConstantBuffers1(0, 1, &g_cb, &first, &count);
      g_ctx->DrawIndexed(kIndices, 0, 0);
    }
  }
}
void RecordCompute(List& list, bool onDirect, bool full, int layers) {
  Begin(list, onDirect ? D3D12_COMMAND_LIST_TYPE_DIRECT : D3D12_COMMAND_LIST_TYPE_COMPUTE);
  ID3D12GraphicsCommandList* const l = list.l;
  l->EndQuery(g_stamps, D3D12_QUERY_TYPE_TIMESTAMP, 0);
  l->SetDescriptorHeaps(1, &g_views);
  l->SetComputeRootSignature(g_root);
  const UINT c[8] = {kCw, kCh, 0, 0, 0, 0, 0, 0};
  l->SetComputeRoot32BitConstants(0, 8, c, 0);
  l->SetComputeRootConstantBufferView(1, g_weights->GetGPUVirtualAddress());
  l->SetComputeRootDescriptorTable(4, g_views->GetGPUDescriptorHandleForHeapStart());
  const auto pass = [&](ID3D12PipelineState* pso, int from, int to, UINT w, UINT h) {
    l->SetPipelineState(pso);
    l->SetComputeRootUnorderedAccessView(2, g_buf[from]->GetGPUVirtualAddress()), l->SetComputeRootUnorderedAccessView(3, g_buf[to]->GetGPUVirtualAddress());
    l->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
    UavBarrier(l);
  };
  if (full) pass(g_unpack, 0, 3, kCw, kCh);
  // The fixed input first, then to and fro: every run computes the same.
  for (int k = 0; k < layers; ++k) pass(g_conv, k ? 1 + (k + 1) % 2 : full ? 3 : 0, 1 + k % 2, kCw, kCh);
  if (full) pass(g_pack, 1 + (layers - 1) % 2, 1 + layers % 2, kOw, kOh);
  l->EndQuery(g_stamps, D3D12_QUERY_TYPE_TIMESTAMP, 1);
  l->ResolveQueryData(g_stamps, D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, g_stampRead, 0);
  CHECK(l->Close());
}

void MakeDevices(bool debug) {
  if (debug) {
    ID3D12Debug* dbg = nullptr;
    if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)))) Fail("no D3D12 debug layer on this PC: not validated", 0);
    dbg->EnableDebugLayer();
  }
  ID3D11Device* d = nullptr;
  ID3D11DeviceContext* c = nullptr;
  const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1;
  // No driver threads: Flush has handed everything over when it returns, so the gate opens on a full queue.
  const UINT flags = D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS | (debug ? D3D11_CREATE_DEVICE_DEBUG : 0u);
  CHECK(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, &level, 1, D3D11_SDK_VERSION, &d, nullptr, &c));
  CHECK(d->QueryInterface(IID_PPV_ARGS(&g_d11)));
  CHECK(c->QueryInterface(IID_PPV_ARGS(&g_ctx)));
  IDXGIDevice* dxgi = nullptr;
  IDXGIAdapter* adapter = nullptr;
  CHECK(d->QueryInterface(IID_PPV_ARGS(&dxgi)));
  CHECK(dxgi->GetAdapter(&adapter));
  DXGI_ADAPTER_DESC ad{};
  CHECK(adapter->GetDesc(&ad));
  printf("GPU: %ls\n", ad.Description);
  CHECK(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&g_d12)));
  d->Release(), c->Release(), dxgi->Release(), adapter->Release();
}

void MakeGraphics() {
  ID3DBlob *vs = Compile(kHlsl, sizeof(kHlsl) - 1, "vs", "vs_5_0"), *ps = Compile(kHlsl, sizeof(kHlsl) - 1, "ps", "ps_5_0");
  CHECK(g_d11->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g_vs));
  CHECK(g_d11->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g_ps));
  const D3D11_INPUT_ELEMENT_DESC il[3] = {{"P", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                          {"N", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                          {"U", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  CHECK(g_d11->CreateInputLayout(il, 3, vs->GetBufferPointer(), vs->GetBufferSize(), &g_layout));
  vs->Release(), ps->Release();
  D3D11_DEPTH_STENCIL_DESC dd{};
  dd.DepthEnable = TRUE, dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
  CHECK(g_d11->CreateDepthStencilState(&dd, &g_depth));
  D3D11_RASTERIZER_DESC rd{};
  rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = D3D11_CULL_NONE, rd.DepthClipEnable = TRUE;
  CHECK(g_d11->CreateRasterizerState(&rd, &g_raster));

  Rng r{0x5eed3434};
  std::vector<float> v;
  for (UINT y = 0; y <= kGrid; ++y)
    for (UINT x = 0; x <= kGrid; ++x) {
      const float a[8] = {static_cast<float>(x) / kGrid, static_cast<float>(y) / kGrid, r.Unit(), r.Unit() - 0.5f, r.Unit() - 0.5f, 1.f,
                          static_cast<float>(x) / kGrid, static_cast<float>(y) / kGrid};
      v.insert(v.end(), a, a + 8);
    }
  std::vector<uint16_t> ix;
  for (UINT y = 0; y < kGrid; ++y)
    for (UINT x = 0; x < kGrid; ++x) {
      const UINT a = y * (kGrid + 1) + x, b = a + kGrid + 1;
      for (const UINT i : {a, b, a + 1, a + 1, b, b + 1}) ix.push_back(static_cast<uint16_t>(i));
    }
  g_vb = Buffer11(v.data(), static_cast<UINT>(v.size() * 4), D3D11_BIND_VERTEX_BUFFER);
  g_ib = Buffer11(ix.data(), static_cast<UINT>(ix.size() * 2), D3D11_BIND_INDEX_BUFFER);
  g_cb = Buffer11(nullptr, kMaxPatches * 2 * 256, D3D11_BIND_CONSTANT_BUFFER);
  for (int k = 0; k < 3; ++k) {
    g_rt[k] = Texture11(kW * 2, kH, kTargets[k], D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    CHECK(g_d11->CreateRenderTargetView(g_rt[k], nullptr, &g_rtv[k]));
  }
  ID3D11Texture2D* const z = Texture11(kW * 2, kH, DXGI_FORMAT_D32_FLOAT, D3D11_BIND_DEPTH_STENCIL);
  CHECK(g_d11->CreateDepthStencilView(z, nullptr, &g_dsv));
  z->Release();
  for (int k = 0; k < 3; ++k) {
    const UINT words = k ? 1 : 2;  // of 4 bytes: two half floats of 0.125 to 1, or a float
    std::vector<uint32_t> t(static_cast<size_t>(kIw) * kIh * words);
    for (uint32_t& x : t) {
      const float f = r.Unit();
      const uint32_t lo = 0x3000 + r() % 0x0c00, hi = 0x3000 + r() % 0x0c00;
      if (k == 1) memcpy(&x, &f, 4);
      else x = lo | hi << 16;
    }
    const D3D11_SUBRESOURCE_DATA s{t.data(), kIw * words * 4, 0};
    g_native[k] = Texture11(kIw, kIh, kInputs[k], D3D11_BIND_SHADER_RESOURCE, &s);
  }
  g_final = Texture11(kOw, kOh, kInputs[0], D3D11_BIND_SHADER_RESOURCE);
  D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP, 0};
  CHECK(g_d11->CreateQuery(&q, &g_t0));
  CHECK(g_d11->CreateQuery(&q, &g_t1));
  q.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
  CHECK(g_d11->CreateQuery(&q, &g_disjoint));
}

void MakePrivate() {
  D3D12_COMMAND_QUEUE_DESC qd{};
  qd.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
  CHECK(g_d12->CreateCommandQueue(&qd, IID_PPV_ARGS(&g_compute)));
  qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  CHECK(g_d12->CreateCommandQueue(&qd, IID_PPV_ARGS(&g_direct)));
  UINT64 other = 0;
  CHECK(g_compute->GetTimestampFrequency(&g_freq));
  CHECK(g_direct->GetTimestampFrequency(&other));
  if (g_freq != other) Fail("the two queues' clocks differ", 0);
  D3D12_QUERY_HEAP_DESC h{};
  h.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP, h.Count = 4;
  CHECK(g_d12->CreateQueryHeap(&h, IID_PPV_ARGS(&g_stamps)));
  g_stampRead = Buffer(32, D3D12_HEAP_TYPE_READBACK);
  void* p = nullptr;
  CHECK(g_stampRead->Map(0, nullptr, &p));
  g_ticks = static_cast<const UINT64*>(p);
  g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  g_start = SharedFence(), g_ready = SharedFence(), g_result = SharedFence(), g_end = SharedFence();

  const D3D12_DESCRIPTOR_RANGE range[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 2, 0, 3}};
  D3D12_ROOT_PARAMETER rp[5]{};
  rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, rp[0].Constants.Num32BitValues = 8;
  rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV, rp[1].Descriptor.ShaderRegister = 1;
  rp[2].ParameterType = rp[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV, rp[3].Descriptor.ShaderRegister = 1;
  rp[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, rp[4].DescriptorTable.NumDescriptorRanges = 2, rp[4].DescriptorTable.pDescriptorRanges = range;
  D3D12_ROOT_SIGNATURE_DESC rd{};
  rd.NumParameters = 5, rd.pParameters = rp;
  ID3DBlob *sig = nullptr, *err = nullptr;
  CHECK(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err));
  CHECK(g_d12->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&g_root)));
  sig->Release();
  const struct {
    const char* entry;
    ID3D12PipelineState** to;
  } shaders[3] = {{"conv", &g_conv}, {"unpack", &g_unpack}, {"pack", &g_pack}};
  for (const auto& s : shaders) {
    ID3DBlob* cs = Compile(kCompute, sizeof(kCompute) - 1, s.entry, "cs_5_1");
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd{};
    cd.pRootSignature = g_root, cd.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
    CHECK(g_d12->CreateComputePipelineState(&cd, IID_PPV_ARGS(s.to)));
    cs->Release();
  }

  Rng r{0x5eed5656};
  const UINT64 wBytes = 576 * 64, inBytes = kElems * 8;
  ID3D12Resource* const up = Buffer(wBytes + inBytes, D3D12_HEAP_TYPE_UPLOAD);
  uint8_t* u = nullptr;
  CHECK(up->Map(0, nullptr, reinterpret_cast<void**>(&u)));
  auto* w = reinterpret_cast<float*>(u);
  for (int k = 0; k < 576 * 16; ++k) w[k] = (r.Unit() - 0.5f) * 0.2f;
  auto* half = reinterpret_cast<uint16_t*>(u + wBytes);
  for (UINT64 k = 0; k < kElems * 4; ++k) half[k] = static_cast<uint16_t>(0x3000 + r() % 0x0c00);
  up->Unmap(0, nullptr);
  g_weights = Buffer(wBytes, D3D12_HEAP_TYPE_DEFAULT);
  for (ID3D12Resource*& b : g_buf) b = Buffer(inBytes, D3D12_HEAP_TYPE_DEFAULT, true);
  List copy;
  Begin(copy, D3D12_COMMAND_LIST_TYPE_COMPUTE);
  copy.l->CopyBufferRegion(g_weights, 0, up, 0, wBytes), copy.l->CopyBufferRegion(g_buf[0], 0, up, wBytes, inBytes);
  CHECK(copy.l->Close());
  Execute(g_compute, copy);
  CHECK(g_compute->Signal(g_result.f12, ++g_result.at));
  WaitFor(g_result);
  copy.l->Release(), copy.alloc->Release(), up->Release();

  D3D12_DESCRIPTOR_HEAP_DESC hd{};
  hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, hd.NumDescriptors = 4, hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
  CHECK(g_d12->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_views)));
  D3D12_CPU_DESCRIPTOR_HANDLE at = g_views->GetCPUDescriptorHandleForHeapStart();
  const UINT step = g_d12->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  for (int k = 0; k < 3; ++k, at.ptr += step) {
    g_in[k] = SharedTexture(kIw, kIh, kInputs[k], D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    g_d12->CreateShaderResourceView(g_in[k].r12, nullptr, at);
  }
  g_out = SharedTexture(kOw, kOh, kInputs[0], D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
  g_d12->CreateUnorderedAccessView(g_out.r12, nullptr, nullptr, at);
}

// ---------------------------------------------------------------------------------------------------------------------
// Runs
// ---------------------------------------------------------------------------------------------------------------------
enum Kind { kGraphics, kComputeAlone, kSerial, kBoth, kSerialCopies, kBothCopies, kBothDirect, kSerialEmpty, kKinds };
const char* const kNames[kKinds] = {"graphics", "compute", "serial", "both", "serial+copies", "both+copies", "both, direct", "serial, empty"};
struct Times {
  double wall = 0, g = 0, c = 0;  // ms
};
template <class T>
T Read(ID3D11Query* q) {
  T t{};
  HRESULT hr;
  while ((hr = g_ctx->GetData(q, &t, sizeof(t), 0)) == S_FALSE) YieldProcessor();
  CHECK(hr);
  return t;
}
void CheckDisjoint() {
  const auto d = Read<D3D11_QUERY_DATA_TIMESTAMP_DISJOINT>(g_disjoint);
  if (d.Disjoint || d.Frequency != g_freq) Fail("the GPU's clock changed, or D3D11 counts at another rate", 0);
}
Times Go(Kind kind) {
  const bool g = kind != kComputeAlone, c = kind != kGraphics, copies = kind == kSerialCopies || kind == kBothCopies;
  const bool serial = kind == kSerial || kind == kSerialCopies || kind == kSerialEmpty, joined = serial || copies;
  ID3D12CommandQueue* const q = kind == kBothDirect ? g_direct : g_compute;
  ++g_start.at, ++g_ready.at, ++g_result.at;
  if (g) {
    CHECK(g_ctx->Wait(g_start.f11, g_start.at));
    g_ctx->Begin(g_disjoint), g_ctx->End(g_t0);
    if (copies)
      for (int k = 0; k < 3; ++k) g_ctx->CopyResource(g_in[k].r11, g_native[k]);
    if (joined) {
      CHECK(g_ctx->Signal(g_ready.f11, g_ready.at));
      g_ctx->Flush();
    }
    if (!serial) Draw();
    if (joined) CHECK(g_ctx->Wait(g_result.f11, g_result.at));
    if (copies) g_ctx->CopyResource(g_final, g_out.r11);
    if (serial) Draw();
    g_ctx->End(g_t1), g_ctx->End(g_disjoint);
    CHECK(g_ctx->Signal(g_end.f11, ++g_end.at));
    g_ctx->Flush();
  }
  if (c) {
    CHECK(q->Wait(joined ? g_ready.f12 : g_start.f12, joined ? g_ready.at : g_start.at));
    Execute(q, kind == kBothDirect ? g_onDirect : kind == kSerialEmpty ? g_empty : copies ? g_full : g_plain);
    CHECK(q->Signal(g_result.f12, g_result.at));
  }
  Sleep(1);  // everything has reached the scheduler before the gate opens
  CHECK(g_start.f12->Signal(g_start.at));
  if (g) WaitFor(g_end);
  if (c) WaitFor(g_result);
  else CHECK(g_result.f12->Signal(g_result.at));
  if (!joined) CHECK(g_ready.f12->Signal(g_ready.at));
  UINT64 first = ~0ull, last = 0;
  Times r;
  const auto span = [&](UINT64 a, UINT64 b) {
    first = std::min(first, a), last = std::max(last, b);
    return static_cast<double>(b - a) * 1000 / static_cast<double>(g_freq);
  };
  if (g) {
    CheckDisjoint();
    const UINT64 a = Read<UINT64>(g_t0), b = Read<UINT64>(g_t1);
    r.g = span(a, b);
  }
  if (c) r.c = span(g_ticks[0], g_ticks[1]);
  r.wall = static_cast<double>(last - first) * 1000 / static_cast<double>(g_freq);
  return r;
}
// One clock on both devices: a D3D11 timestamp between two of the compute queue's, the order held by fences.
void CheckClock() {
  List before, after;
  for (List* l : {&before, &after}) {
    const UINT at = l == &before ? 2 : 3;
    Begin(*l, D3D12_COMMAND_LIST_TYPE_COMPUTE);
    l->l->EndQuery(g_stamps, D3D12_QUERY_TYPE_TIMESTAMP, at);
    l->l->ResolveQueryData(g_stamps, D3D12_QUERY_TYPE_TIMESTAMP, at, 1, g_stampRead, UINT64{at} * 8);
    CHECK(l->l->Close());
  }
  double narrowest = 1e30;
  for (int n = 0; n < 50; ++n) {
    Execute(g_compute, before);
    CHECK(g_compute->Signal(g_result.f12, ++g_result.at));
    CHECK(g_ctx->Wait(g_result.f11, g_result.at));
    g_ctx->Begin(g_disjoint), g_ctx->End(g_t0), g_ctx->End(g_disjoint);
    CHECK(g_ctx->Signal(g_end.f11, ++g_end.at));
    g_ctx->Flush();
    CHECK(g_compute->Wait(g_end.f12, g_end.at));
    Execute(g_compute, after);
    CHECK(g_compute->Signal(g_result.f12, ++g_result.at));
    WaitFor(g_result);
    CheckDisjoint();
    const UINT64 t = Read<UINT64>(g_t0);
    if (t < g_ticks[2] || t > g_ticks[3]) Fail("the two devices' timestamps are not on one clock", 0);
    narrowest = std::min(narrowest, static_cast<double>(g_ticks[3] - g_ticks[2]) * 1e6 / static_cast<double>(g_freq));
  }
  printf("one clock on both devices: 50 of 50 D3D11 timestamps between two of the private queue's, the narrowest pair %.1f us apart\n", narrowest);
}
double Measure(Kind k) {
  std::vector<double> v;
  for (int n = 0; n < 12; ++n) {
    const double ms = Go(k).wall;
    if (n >= 3) v.push_back(ms);
  }
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

// FNV of a D3D11 texture; `lit`: texels that are not 0.
uint64_t Hash(ID3D11Texture2D* t, UINT texel, size_t* lit) {
  D3D11_TEXTURE2D_DESC d{};
  t->GetDesc(&d);
  ID3D11Texture2D* const s = Texture11(d.Width, d.Height, d.Format, 0, nullptr, true);
  g_ctx->CopyResource(s, t);
  D3D11_MAPPED_SUBRESOURCE m{};
  CHECK(g_ctx->Map(s, 0, D3D11_MAP_READ, 0, &m));
  uint64_t h = 1469598103934665603ull;
  *lit = 0;
  for (UINT y = 0; y < d.Height; ++y)
    for (UINT x = 0; x < d.Width; ++x) {
      uint64_t v = 0;
      memcpy(&v, static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch + static_cast<size_t>(x) * texel, texel);
      *lit += v != 0, h = (h ^ v) * 1099511628211ull;
    }
  g_ctx->Unmap(s, 0);
  s->Release();
  return h;
}
// The plain arms' result: the buffer the last layer wrote.
uint64_t HashBuffer(int layers) {
  ID3D12Resource* const rb = Buffer(kElems * 8, D3D12_HEAP_TYPE_READBACK);
  List l;
  Begin(l, D3D12_COMMAND_LIST_TYPE_COMPUTE);
  l.l->CopyBufferRegion(rb, 0, g_buf[1 + (layers - 1) % 2], 0, kElems * 8);
  CHECK(l.l->Close());
  Execute(g_compute, l);
  CHECK(g_compute->Signal(g_result.f12, ++g_result.at));
  WaitFor(g_result);
  void* p = nullptr;
  CHECK(rb->Map(0, nullptr, &p));
  uint64_t h = 1469598103934665603ull;
  for (UINT64 k = 0; k < kElems; ++k) h = (h ^ static_cast<const uint64_t*>(p)[k]) * 1099511628211ull;
  rb->Unmap(0, nullptr);
  l.l->Release(), l.alloc->Release(), rb->Release();
  return h;
}
// Every arm gives the same drawing and the same compute result, run alone or together.
void CheckContents(int layers) {
  size_t lit = 0, lit2 = 0, any = 0;
  Go(kSerial);
  const uint64_t picture = Hash(g_rt[0], 4, &lit), plain = HashBuffer(layers);
  Go(kSerialCopies);
  const uint64_t result = Hash(g_final, 8, &any);
  if (lit < kW * kH / 5 || any < static_cast<size_t>(kOw) * kOh / 2) Fail("almost nothing was drawn or computed", 0);
  for (const Kind k : {kBoth, kBothDirect, kBothCopies}) {
    Go(k);
    const bool same = Hash(g_rt[0], 4, &lit2) == picture && (k == kBothCopies ? Hash(g_final, 8, &any) == result : HashBuffer(layers) == plain);
    if (!same) Fail("the results differ when the queues run together", 0);
  }
  printf("  %zu of %u pixels drawn; every arm gives the same bytes\n", lit, kW * 2 * kH);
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

// The count whose time alone is `ms`: scaled from what was measured.
int Fit(double ms, int start, Kind kind, void (*set)(int)) {
  int n = start;
  for (int pass = 0; pass < 4; ++pass) {
    set(n);
    const double got = Measure(kind);
    if (got <= 0) Fail("no time measured", 0);
    n = std::max(1, static_cast<int>(n * std::min(ms / got, 8.0) + 0.5));
  }
  set(n);
  if (Measure(kind) > kMaxMs) Fail("a submission is longer than the bench allows", 0);
  return n;
}

template <class Queue, class Message>
unsigned Complaints(Queue* q, int warning, const char* api) {
  unsigned bad = 0;
  std::vector<uint8_t> buf;
  for (UINT64 k = 0; k < q->GetNumStoredMessages(); ++k) {
    SIZE_T bytes = 0;
    q->GetMessage(k, nullptr, &bytes);
    buf.resize(bytes);
    auto* const m = reinterpret_cast<Message*>(buf.data());
    if (FAILED(q->GetMessage(k, m, &bytes)) || static_cast<int>(m->Severity) > warning) continue;
    if (++bad <= 10) printf("  %s: %s\n", api, m->pDescription);
  }
  return bad;
}
int Validate() {
  ID3D12InfoQueue* q12 = nullptr;
  ID3D11InfoQueue* q11 = nullptr;
  CHECK(g_d12->QueryInterface(IID_PPV_ARGS(&q12)));
  CHECK(g_d11->QueryInterface(IID_PPV_ARGS(&q11)));
  SetGraphics(60, 4);
  RecordCompute(g_empty, false, false, 0);
  RecordCompute(g_plain, false, false, 3), RecordCompute(g_full, false, true, 3), RecordCompute(g_onDirect, true, false, 3);
  for (int k = 0; k < kKinds; ++k) Go(static_cast<Kind>(k));
  CheckContents(3);
  const unsigned bad = Complaints<ID3D12InfoQueue, D3D12_MESSAGE>(q12, D3D12_MESSAGE_SEVERITY_WARNING, "D3D12") +
                       Complaints<ID3D11InfoQueue, D3D11_MESSAGE>(q11, D3D11_MESSAGE_SEVERITY_WARNING, "D3D11");
  printf("validation: %u errors or warnings from both debug layers\n", bad);
  return bad ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  int repeats = 40;
  bool validate = false;
  for (int i = 1; i < argc; ++i) {
    if (i + 1 < argc && strcmp(argv[i], "--repeats") == 0) repeats = std::max(30, atoi(argv[++i]));
    else if (strcmp(argv[i], "--validate") == 0) validate = true;
    else return printf("usage: d3d11_private_overlap_bench [--validate] [--repeats 40]\n"), 2;
  }
  if (!gpulock::Take()) return printf("another test process kept the GPU\n"), 2;
  MakeDevices(validate), MakeGraphics(), MakePrivate(), CheckClock();
  if (validate) return Validate();
  printf("d3d11_private_overlap_bench: %d repeats. A SYNTHETIC compute load, not DLSS.\n", repeats);
  const struct {
    const char* name;
    bool dcs;
    double g, c;
  } cases[4] = {{"DECIDES: 26 triangles per pixel", true, 4.15, 5.1},
                {"26 per pixel, compute the size of OFXR's composer", true, 4.15, 1.0},
                {"26 per pixel, short compute", true, 4.15, 2.5},
                {"geometry only, for information", false, 4.15, 5.1}};
  RecordCompute(g_empty, false, false, 0);
  for (const auto& at : cases) {
    if (at.dcs) Fit(at.g, 16, kGraphics, [](int n) { SetGraphics(kDcsPatches, n); });
    else Fit(at.g, 100, kGraphics, [](int n) { SetGraphics(std::min(n, kMaxPatches), 0); });
    const int layers = Fit(at.c, 4, kComputeAlone, [](int n) { RecordCompute(g_plain, false, false, n); });
    RecordCompute(g_full, false, true, layers), RecordCompute(g_onDirect, true, false, layers);
    printf("\n%s: %d patches a view (%.1f triangles per pixel), pixel shader loop %d, compute %d layers\n", at.name, g_patches,
           static_cast<double>(g_patches) * kGrid * kGrid * 2 / (kW * kH), g_psWork, layers);
    CheckContents(layers);

    std::vector<double> wall[2][kKinds], lap[kKinds], aa[kKinds], gain, handover, rest, gStretch, cStretch;
    for (int n = 0; n < repeats + 2; ++n) {
      Times run[2][kKinds];
      for (int k = 0; k < 2 * kKinds; ++k) {
        const int to = (k + n) % (2 * kKinds);
        run[to / kKinds][to % kKinds] = Go(static_cast<Kind>(to % kKinds));
      }
      if (n < 2) continue;
      double o[2][kKinds] = {}, won = 0, hand = 0, left = 0;
      for (int s = 0; s < 2; ++s) {
        const Times* const r = run[s];
        const double g = r[kGraphics].wall, c = r[kComputeAlone].wall, lesser = std::min(g, c);
        for (int k = 0; k < kKinds; ++k) wall[s][k].push_back(r[k].wall), o[s][k] = 100 * (g + (k == kSerialEmpty ? 0 : c) - r[k].wall) / lesser;
        hand += 0.5 * (r[kSerialEmpty].wall - g), left += 0.5 * (o[s][kSerial] - o[s][kSerialEmpty]);
        won += 0.5 * (r[kSerialCopies].wall - r[kBothCopies].wall);
        gStretch.push_back(r[kBoth].g / g), cStretch.push_back(r[kBoth].c / c);
      }
      for (int k = 0; k < kKinds; ++k) lap[k].push_back(0.5 * (o[0][k] + o[1][k])), aa[k].push_back(o[1][k] - o[0][k]);
      gain.push_back(won), handover.push_back(hand), rest.push_back(left);
    }
    bool valid = std::fabs(Stats(rest).mean) <= 5;
    for (int k = 0; k < kKinds; ++k) {
      const Stat a = Stats(wall[0][k]), b = Stats(wall[1][k]), o = Stats(lap[k]), d = Stats(aa[k]);
      printf("  %-14s %7.3f / %7.3f ms (sd %.3f / %.3f)", kNames[k], a.mean, b.mean, a.sd, b.sd);
      if (k >= kSerial) {
        printf("  overlap %6.1f %% [%6.1f, %6.1f]  A/A %+.1f points", o.mean, o.lo, o.hi, d.mean);
        valid = valid && std::fabs(d.mean) <= 5;
      }
      printf("\n");
    }
    const Stat w = Stats(gain);
    printf("  hand-over %.3f ms (serial, empty - graphics); serial against its parts and the hand-over %+.1f points\n", Stats(handover).mean, Stats(rest).mean);
    printf("  with copies, beside instead of one after the other: %.3f ms [%.3f, %.3f]; in \"both\" graphics takes x%.2f, compute x%.2f\n", w.mean, w.lo, w.hi,
           Stats(gStretch).mean, Stats(cStretch).mean);
    printf("  %s\n", valid ? "valid (A/A and serial, hand-over allowed for, within 5 points)" : "INVALID");
    if (&at == cases) printf("  RESULT both %.2f both+copies %.2f %s\n", Stats(lap[kBoth]).mean, Stats(lap[kBothCopies]).mean, valid ? "valid" : "INVALID");
    fflush(stdout);
  }
  return 0;
}
