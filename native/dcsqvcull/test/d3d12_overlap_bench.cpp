// Can shader-heavy work on a D3D12 compute queue run UNDER geometry-bound drawing on this GPU? (dev/d3d12-probe,
// 2026-12-14; ledger W-20, PART3-RADICAL L2.) Today DLSS 5 and the frame synthesis wait for DCS's draws and the other
// way round. One D3D12 device, a direct queue and a compute queue:
//   graphics  indexed grid patches, 128 x 128 quads each, into three targets and a depth buffer over two 624 x 616 views
//             with a trivial pixel shader: many sub-pixel triangles (DCS: about 26 per pixel)
//   conv      3 x 3 convolutions over 32 channels of 566 x 560, half floats in structured buffers: shader, cache and
//             memory traffic as a network has. This one decides.
//   alu       arithmetic only, next to no memory traffic: the friendliest case, an upper bound
// ** A SYNTHETIC COMPUTE LOAD IS NOT NGX. ** DLSS 5 and OFXR may use other units (tensor cores, optical flow), more
// memory bandwidth, or barriers of their own; a GO here only earns the next step, a test with the real features.
//
// Added AFTER the first run (2026-12-15), for information: the fit needs about 180 triangles per pixel. "26/px" draws
// DCS's 26 and fills the rest of the time with arithmetic in the pixel shader. How DCS's time really divides between the
// two is not known. And two processes disagreed (17 % and 29 %, each with a good A/A): judge over several processes.
//
// Built by hand, not part of the suite (quiet lock; never with DCS running; nothing else on the GPU):
//   scripts\msvc.cmd cl /nologo /W4 /O2 /EHsc /std:c++17 /DNOMINMAX native\dcsqvcull\test\d3d12_overlap_bench.cpp
//   d3d12_overlap_bench.exe --validate   (first: one small pass under the debug layer, no timing)
//   d3d12_overlap_bench.exe [--repeats 40]
//
// Sizes, as GPU ms alone (DCS: periphery G-buffer 4.15, cascades 2.5 to 3.3, focus DLSS 5 about 5.1, synthesis about
// 3.8 a pair): 4.15 against 2.5, 4.15 against 5.1, 7 against 9. The counts that give them are found first, then fixed.
// A repeat runs, in an order that rotates: graphics alone, compute alone, both (released by one fence), and both on the
// direct queue one after the other (the control: its overlap must be about 0); and then the four again as the A/A.
//   wall = last end - first begin, from each queue's timestamps on the CPU's clock (GetClockCalibration)
//   overlap = (graphics alone + compute alone - both) / the smaller of the two
// Rule, written before any measurement, on conv at the middle size (the other sizes and alu are for information):
//   GO to the next step  one-sided 95 % lower bound at 35 % or more;  KILL  mean under 10 %;  else UNDECIDED
//   INVALID  the A/A differs by more than 5 points, or the control shows more than 5 %.
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "gpu_lock.h"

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
constexpr UINT64 kElems = UINT64{kCw} * kCh * kSlices;  // of 8 bytes
constexpr UINT kIndices = kGrid * kGrid * 6;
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
[numthreads(8, 8, 1)] void alu(uint3 id : SV_DispatchThreadID) {
  if (id.x >= dim.x || id.y >= dim.y) return;
  uint at = (id.y * dim.x + id.x) * 8;
  float4 a = Get(at), b = a.wzyx * 0.5;
  [loop] for (uint i = 0; i < 64; ++i) {
    [unroll] for (int k = 0; k < 8; ++k) { a = a * 0.75 + b.yzwx; b = b * 0.25 - a.wxyz * 0.125; }
  }
  Put(at, a + b);
}
)";

// ---------------------------------------------------------------------------------------------------------------------
// Device, objects
// ---------------------------------------------------------------------------------------------------------------------
struct Queue {
  ID3D12CommandQueue* q = nullptr;
  ID3D12QueryHeap* heap = nullptr;
  ID3D12Resource* read = nullptr;
  const UINT64* ticks = nullptr;
  UINT64 freq = 0;
};
ID3D12Device* g_dev = nullptr;
Queue g_direct, g_compute;
ID3D12Fence *g_start = nullptr, *g_done = nullptr;
UINT64 g_startAt = 0, g_doneAt = 0;
HANDLE g_event = nullptr;
int64_t g_qpcFreq = 0;
ID3D12RootSignature* g_root = nullptr;
ID3D12PipelineState *g_gfx = nullptr, *g_conv = nullptr, *g_alu = nullptr;
ID3D12Resource *g_vb = nullptr, *g_ib = nullptr, *g_weights = nullptr, *g_buf[3] = {}, *g_rt[3] = {}, *g_z = nullptr;
ID3D12DescriptorHeap *g_rtvs = nullptr, *g_dsvs = nullptr;
const DXGI_FORMAT kFormats[3] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT};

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
  CHECK(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, s, nullptr, IID_PPV_ARGS(&r)));
  return r;
}
ID3D12Resource* Target(DXGI_FORMAT f, bool depth) {
  D3D12_HEAP_PROPERTIES hp{};
  hp.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC d{};
  d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, d.Width = kW * 2, d.Height = kH, d.DepthOrArraySize = d.MipLevels = 1, d.Format = f;
  d.SampleDesc.Count = 1, d.Flags = depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
  D3D12_CLEAR_VALUE cv{};
  cv.Format = f;
  ID3D12Resource* r = nullptr;
  CHECK(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET, &cv,
                                       IID_PPV_ARGS(&r)));
  return r;
}
ID3DBlob* Compile(const char* src, size_t bytes, const char* entry, const char* target) {
  ID3DBlob *b = nullptr, *e = nullptr;
  if (FAILED(D3DCompile(src, bytes, nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    Fail(e ? static_cast<const char*>(e->GetBufferPointer()) : entry, 0);
  if (e) e->Release();
  return b;
}
void MakeQueue(Queue& q, D3D12_COMMAND_LIST_TYPE type) {
  D3D12_COMMAND_QUEUE_DESC d{};
  d.Type = type;
  CHECK(g_dev->CreateCommandQueue(&d, IID_PPV_ARGS(&q.q)));
  D3D12_QUERY_HEAP_DESC h{};
  h.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP, h.Count = 4;
  CHECK(g_dev->CreateQueryHeap(&h, IID_PPV_ARGS(&q.heap)));
  q.read = Buffer(32, D3D12_HEAP_TYPE_READBACK);
  void* p = nullptr;
  CHECK(q.read->Map(0, nullptr, &p));
  q.ticks = static_cast<const UINT64*>(p);
  CHECK(q.q->GetTimestampFrequency(&q.freq));
}
void WaitDone() {
  CHECK(g_dev->GetDeviceRemovedReason());
  if (g_done->GetCompletedValue() >= g_doneAt) return;
  CHECK(g_done->SetEventOnCompletion(g_doneAt, g_event));
  if (WaitForSingleObject(g_event, 10000) != WAIT_OBJECT_0) Fail("the GPU did not finish in 10 s", 0);
  CHECK(g_dev->GetDeviceRemovedReason());  // a removed device completes its fences
}

// --- A recorded command list, run as often as wanted once the GPU is done with it
struct List {
  ID3D12CommandAllocator* alloc = nullptr;
  ID3D12GraphicsCommandList* l = nullptr;
  void Begin(D3D12_COMMAND_LIST_TYPE type) {
    if (!l) {
      CHECK(g_dev->CreateCommandAllocator(type, IID_PPV_ARGS(&alloc)));
      CHECK(g_dev->CreateCommandList(0, type, alloc, nullptr, IID_PPV_ARGS(&l)));
    } else {
      CHECK(alloc->Reset());
      CHECK(l->Reset(alloc, nullptr));
    }
  }
};
List g_gList, g_cList, g_sList;  // graphics; compute on the compute queue; the same compute on the direct queue

void UavBarrier(ID3D12GraphicsCommandList* l) {
  D3D12_RESOURCE_BARRIER b{};
  b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;  // no resource: every one
  l->ResourceBarrier(1, &b);
}
void Stamp(ID3D12GraphicsCommandList* l, Queue& q, UINT at) { l->EndQuery(q.heap, D3D12_QUERY_TYPE_TIMESTAMP, at); }
void Resolve(ID3D12GraphicsCommandList* l, Queue& q, UINT at) { l->ResolveQueryData(q.heap, D3D12_QUERY_TYPE_TIMESTAMP, at, 2, q.read, at * 8); }

constexpr int kDcsPatches = 305;  // a view: 26 triangles per pixel
int g_psWork = 0;  // turns of the pixel shader's loop
void RecordGraphics(int patches) {
  g_gList.Begin(D3D12_COMMAND_LIST_TYPE_DIRECT);
  ID3D12GraphicsCommandList* const l = g_gList.l;
  Stamp(l, g_direct, 0);
  l->SetGraphicsRootSignature(g_root), l->SetPipelineState(g_gfx);
  D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_rtvs->GetCPUDescriptorHandleForHeapStart();
  const D3D12_CPU_DESCRIPTOR_HANDLE dsv = g_dsvs->GetCPUDescriptorHandleForHeapStart();
  l->OMSetRenderTargets(3, &rtv, TRUE, &dsv);
  const float zero[4] = {};
  const UINT step = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
  for (int k = 0; k < 3; ++k, rtv.ptr += step) l->ClearRenderTargetView(rtv, zero, 0, nullptr);
  l->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 0.f, 0, 0, nullptr);
  const D3D12_VERTEX_BUFFER_VIEW vb{g_vb->GetGPUVirtualAddress(), (kGrid + 1) * (kGrid + 1) * 32, 32};
  const D3D12_INDEX_BUFFER_VIEW ib{g_ib->GetGPUVirtualAddress(), kIndices * 2, DXGI_FORMAT_R16_UINT};
  l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST), l->IASetVertexBuffers(0, 1, &vb), l->IASetIndexBuffer(&ib);
  Rng r{0x5eed1212};
  for (int view = 0; view < 2; ++view) {
    const D3D12_VIEWPORT vp{static_cast<float>(view) * kW, 0, kW, kH, 0, 1};
    const D3D12_RECT sc{static_cast<LONG>(view) * static_cast<LONG>(kW), 0, static_cast<LONG>(view + 1) * static_cast<LONG>(kW), static_cast<LONG>(kH)};
    l->RSSetViewports(1, &vp), l->RSSetScissorRects(1, &sc);
    for (int k = 0; k < patches; ++k) {
      // Side 0.17 to 0.29 of clip space's 2: about 4 layers over the view at 300 patches.
      const float side = 0.17f + 0.12f * r.Unit();
      const float c[8] = {(2 - side) * r.Unit() - 1, (2 - side) * r.Unit() - 1, side, side, 0.1f + 0.8f * r.Unit(), 0.02f, r.Unit(), static_cast<float>(g_psWork)};
      l->SetGraphicsRoot32BitConstants(0, 8, c, 0);
      l->DrawIndexedInstanced(kIndices, 1, 0, 0, 0);
    }
  }
  Stamp(l, g_direct, 1), Resolve(l, g_direct, 0);
  CHECK(l->Close());
}
void RecordCompute(List& list, bool onDirect, bool alu, int layers) {
  list.Begin(onDirect ? D3D12_COMMAND_LIST_TYPE_DIRECT : D3D12_COMMAND_LIST_TYPE_COMPUTE);
  ID3D12GraphicsCommandList* const l = list.l;
  Queue& q = onDirect ? g_direct : g_compute;
  const UINT at = onDirect ? 2 : 0;
  if (onDirect) UavBarrier(l);
  Stamp(l, q, at);
  l->SetComputeRootSignature(g_root), l->SetPipelineState(alu ? g_alu : g_conv);
  const UINT c[8] = {kCw, kCh, 0, 0, 0, 0, 0, 0};
  l->SetComputeRoot32BitConstants(0, 8, c, 0);
  l->SetComputeRootConstantBufferView(1, g_weights->GetGPUVirtualAddress());
  for (int k = 0; k < layers; ++k) {  // the fixed input first, then to and fro: every run computes the same
    l->SetComputeRootUnorderedAccessView(2, g_buf[k ? 1 + (k + 1) % 2 : 0]->GetGPUVirtualAddress());
    l->SetComputeRootUnorderedAccessView(3, g_buf[1 + k % 2]->GetGPUVirtualAddress());
    l->Dispatch((kCw + 7) / 8, (kCh + 7) / 8, 1);
    UavBarrier(l);
  }
  Stamp(l, q, at + 1), Resolve(l, q, at);
  CHECK(l->Close());
}

void MakeAll() {
  CHECK(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&g_dev)));
  MakeQueue(g_direct, D3D12_COMMAND_LIST_TYPE_DIRECT), MakeQueue(g_compute, D3D12_COMMAND_LIST_TYPE_COMPUTE);
  CHECK(g_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_start)));
  CHECK(g_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_done)));
  g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

  D3D12_ROOT_PARAMETER rp[4]{};
  rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, rp[0].Constants.Num32BitValues = 8;
  rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV, rp[1].Descriptor.ShaderRegister = 1;
  rp[2].ParameterType = rp[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV, rp[3].Descriptor.ShaderRegister = 1;
  D3D12_ROOT_SIGNATURE_DESC rd{};
  rd.NumParameters = 4, rd.pParameters = rp, rd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
  ID3DBlob *sig = nullptr, *err = nullptr;
  CHECK(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err));
  CHECK(g_dev->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&g_root)));
  sig->Release();

  ID3DBlob *vs = Compile(kHlsl, sizeof(kHlsl) - 1, "vs", "vs_5_1"), *ps = Compile(kHlsl, sizeof(kHlsl) - 1, "ps", "ps_5_1");
  const D3D12_INPUT_ELEMENT_DESC il[3] = {{"P", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                          {"N", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                                          {"U", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
  D3D12_GRAPHICS_PIPELINE_STATE_DESC gd{};
  gd.pRootSignature = g_root, gd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()}, gd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
  gd.InputLayout = {il, 3}, gd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, gd.SampleMask = ~0u, gd.SampleDesc.Count = 1;
  gd.NumRenderTargets = 3, gd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
  for (int k = 0; k < 3; ++k) {
    gd.RTVFormats[k] = kFormats[k];
    D3D12_RENDER_TARGET_BLEND_DESC& b = gd.BlendState.RenderTarget[k];
    b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE, b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ZERO, b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    b.LogicOp = D3D12_LOGIC_OP_NOOP, b.RenderTargetWriteMask = 15;
  }
  gd.BlendState.IndependentBlendEnable = TRUE;
  gd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID, gd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE, gd.RasterizerState.DepthClipEnable = TRUE;
  gd.DepthStencilState.DepthEnable = TRUE, gd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
  gd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
  CHECK(g_dev->CreateGraphicsPipelineState(&gd, IID_PPV_ARGS(&g_gfx)));
  vs->Release(), ps->Release();
  for (int k = 0; k < 2; ++k) {
    ID3DBlob* cs = Compile(kCompute, sizeof(kCompute) - 1, k ? "alu" : "conv", "cs_5_1");
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd{};
    cd.pRootSignature = g_root, cd.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
    CHECK(g_dev->CreateComputePipelineState(&cd, IID_PPV_ARGS(k ? &g_alu : &g_conv)));
    cs->Release();
  }

  // Contents: one upload buffer for everything.
  Rng r{0x5eed3434};
  const UINT64 vbBytes = UINT64{kGrid + 1} * (kGrid + 1) * 32, ibBytes = UINT64{kIndices} * 2, wBytes = 576 * 64, inBytes = kElems * 8;
  ID3D12Resource* const up = Buffer(vbBytes + ibBytes + wBytes + inBytes, D3D12_HEAP_TYPE_UPLOAD);
  uint8_t* p = nullptr;
  CHECK(up->Map(0, nullptr, reinterpret_cast<void**>(&p)));
  float* v = reinterpret_cast<float*>(p);
  for (UINT y = 0; y <= kGrid; ++y)
    for (UINT x = 0; x <= kGrid; ++x, v += 8) {
      const float a[8] = {static_cast<float>(x) / kGrid, static_cast<float>(y) / kGrid, r.Unit(), r.Unit() - 0.5f, r.Unit() - 0.5f, 1.f,
                          static_cast<float>(x) / kGrid, static_cast<float>(y) / kGrid};
      memcpy(v, a, sizeof(a));
    }
  auto* ix = reinterpret_cast<uint16_t*>(p + vbBytes);
  for (UINT y = 0; y < kGrid; ++y)
    for (UINT x = 0; x < kGrid; ++x) {
      const UINT a = y * (kGrid + 1) + x, b = a + kGrid + 1;
      for (const UINT i : {a, b, a + 1, a + 1, b, b + 1}) *ix++ = static_cast<uint16_t>(i);
    }
  auto* w = reinterpret_cast<float*>(p + vbBytes + ibBytes);
  for (int k = 0; k < 576 * 16; ++k) w[k] = (r.Unit() - 0.5f) * 0.2f;
  auto* h = reinterpret_cast<uint16_t*>(p + vbBytes + ibBytes + wBytes);
  for (UINT64 k = 0; k < kElems * 4; ++k) h[k] = static_cast<uint16_t>(0x3000 + r() % 0x0c00);  // half floats of 0.125 to 1
  up->Unmap(0, nullptr);
  g_vb = Buffer(vbBytes, D3D12_HEAP_TYPE_DEFAULT), g_ib = Buffer(ibBytes, D3D12_HEAP_TYPE_DEFAULT), g_weights = Buffer(wBytes, D3D12_HEAP_TYPE_DEFAULT);
  for (ID3D12Resource*& b : g_buf) b = Buffer(inBytes, D3D12_HEAP_TYPE_DEFAULT, true);
  List copy;
  copy.Begin(D3D12_COMMAND_LIST_TYPE_DIRECT);
  copy.l->CopyBufferRegion(g_vb, 0, up, 0, vbBytes), copy.l->CopyBufferRegion(g_ib, 0, up, vbBytes, ibBytes);
  copy.l->CopyBufferRegion(g_weights, 0, up, vbBytes + ibBytes, wBytes), copy.l->CopyBufferRegion(g_buf[0], 0, up, vbBytes + ibBytes + wBytes, inBytes);
  CHECK(copy.l->Close());
  ID3D12CommandList* const one[1] = {copy.l};
  g_direct.q->ExecuteCommandLists(1, one);  // the buffers fall back to COMMON after it, and are promoted at each use
  CHECK(g_direct.q->Signal(g_done, ++g_doneAt));
  WaitDone();
  copy.l->Release(), copy.alloc->Release(), up->Release();

  D3D12_DESCRIPTOR_HEAP_DESC hd{};
  hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV, hd.NumDescriptors = 3;
  CHECK(g_dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_rtvs)));
  hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV, hd.NumDescriptors = 1;
  CHECK(g_dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_dsvs)));
  D3D12_CPU_DESCRIPTOR_HANDLE at = g_rtvs->GetCPUDescriptorHandleForHeapStart();
  for (int k = 0; k < 3; ++k, at.ptr += g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV))
    g_rt[k] = Target(kFormats[k], false), g_dev->CreateRenderTargetView(g_rt[k], nullptr, at);
  g_z = Target(DXGI_FORMAT_D32_FLOAT, true);
  g_dev->CreateDepthStencilView(g_z, nullptr, g_dsvs->GetCPUDescriptorHandleForHeapStart());
}

// ---------------------------------------------------------------------------------------------------------------------
// Runs
// ---------------------------------------------------------------------------------------------------------------------
enum Kind { kGraphics, kComputeAlone, kBoth, kSerial, kKinds };
struct Run {
  double wall = 0, g = 0, c = 0;  // ms
};
// A queue's timestamp in ms on the CPU's clock.
struct Clock {
  UINT64 gpu = 0, cpu = 0, freq = 1;
  explicit Clock(const Queue& q) : freq(q.freq) { CHECK(q.q->GetClockCalibration(&gpu, &cpu)); }
  double Ms(UINT64 t, UINT64 cpuZero) const {
    return static_cast<double>(static_cast<int64_t>(cpu - cpuZero)) * 1000.0 / static_cast<double>(g_qpcFreq) +
           static_cast<double>(static_cast<int64_t>(t - gpu)) * 1000.0 / static_cast<double>(freq);
  }
};
Run Go(Kind kind) {
  const bool g = kind != kComputeAlone, c = kind == kComputeAlone || kind == kBoth, s = kind == kSerial;
  ID3D12CommandList *const gl[1] = {g_gList.l}, *const cl[1] = {g_cList.l}, *const sl[1] = {g_sList.l};
  ++g_startAt;
  if (g) {
    CHECK(g_direct.q->Wait(g_start, g_startAt));
    g_direct.q->ExecuteCommandLists(1, gl);
  }
  if (s) g_direct.q->ExecuteCommandLists(1, sl);
  if (c) {
    CHECK(g_compute.q->Wait(g_start, g_startAt));
    g_compute.q->ExecuteCommandLists(1, cl);
  }
  // The end: the compute queue's signal, then the direct queue's behind it.
  if (c) {
    CHECK(g_compute.q->Signal(g_done, ++g_doneAt));
    CHECK(g_direct.q->Wait(g_done, g_doneAt));
  }
  CHECK(g_direct.q->Signal(g_done, ++g_doneAt));
  Sleep(1);  // both submissions have reached the scheduler before the gate opens
  CHECK(g_start->Signal(g_startAt));
  WaitDone();
  const Clock dc(g_direct), cc(g_compute);
  const UINT64 zero = dc.cpu;
  double b = 1e30, e = -1e30;
  const auto span = [&](const Clock& k, const UINT64* t) {
    const double x = k.Ms(t[0], zero), y = k.Ms(t[1], zero);
    b = std::min(b, x), e = std::max(e, y);
    return y - x;
  };
  Run r;
  if (g) r.g = span(dc, g_direct.ticks);
  if (c) r.c = span(cc, g_compute.ticks);
  if (s) r.c = span(dc, g_direct.ticks + 2);
  r.wall = e - b;
  return r;
}
double Median(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  return v.empty() ? 0 : v[v.size() / 2];
}
double Measure(Kind k) {
  std::vector<double> v;
  for (int n = 0; n < 12; ++n) {
    const double ms = Go(k).wall;
    if (n >= 3) v.push_back(ms);
  }
  return Median(v);
}

// FNV of the first target and of the buffer the last layer wrote; `lit`: pixels drawn.
uint64_t Contents(int layers, size_t* lit) {
  const UINT pitch = (kW * 2 * 4 + 255) & ~255u;
  const UINT64 texBytes = UINT64{pitch} * kH, bufBytes = kElems * 8;
  ID3D12Resource* const rb = Buffer(texBytes + bufBytes, D3D12_HEAP_TYPE_READBACK);
  List l;
  l.Begin(D3D12_COMMAND_LIST_TYPE_DIRECT);
  D3D12_RESOURCE_BARRIER b{};
  b.Transition = {g_rt[0], 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE};
  l.l->ResourceBarrier(1, &b);
  D3D12_TEXTURE_COPY_LOCATION to{}, from{};
  to.pResource = rb, to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, to.PlacedFootprint.Footprint = {kFormats[0], kW * 2, kH, 1, pitch};
  from.pResource = g_rt[0], from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  l.l->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
  std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
  l.l->ResourceBarrier(1, &b);
  l.l->CopyBufferRegion(rb, texBytes, g_buf[1 + (layers - 1) % 2], 0, bufBytes);
  CHECK(l.l->Close());
  ID3D12CommandList* const one[1] = {l.l};
  g_direct.q->ExecuteCommandLists(1, one);
  CHECK(g_direct.q->Signal(g_done, ++g_doneAt));
  WaitDone();
  const uint8_t* p = nullptr;
  CHECK(rb->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&p))));
  uint64_t h = 1469598103934665603ull;
  *lit = 0;
  for (UINT y = 0; y < kH; ++y)
    for (UINT x = 0; x < kW * 2; ++x) {
      uint32_t v;
      memcpy(&v, p + y * pitch + x * 4, 4);
      *lit += v != 0, h = (h ^ v) * 1099511628211ull;
    }
  for (UINT64 k = 0; k < bufBytes; k += 8) {
    uint64_t v;
    memcpy(&v, p + texBytes + k, 8);
    h = (h ^ v) * 1099511628211ull;
  }
  rb->Unmap(0, nullptr);
  l.l->Release(), l.alloc->Release(), rb->Release();
  return h;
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

// The count of patches or layers whose time alone is `ms`: scaled twice from what was measured.
int Fit(double ms, int start, Kind kind, void (*record)(int)) {
  int n = start;
  for (int pass = 0; pass < 3; ++pass) {
    record(n);
    const double got = Measure(kind);
    if (got <= 0) Fail("no time measured", 0);
    n = std::max(1, static_cast<int>(n * std::min(ms / got, 8.0) + 0.5));
  }
  record(n);
  if (Measure(kind) > kMaxMs) Fail("a submission is longer than the bench allows", 0);
  return n;
}

}  // namespace

int main(int argc, char** argv) {
  int repeats = 40;
  bool validate = false;
  for (int i = 1; i < argc; ++i) {
    if (i + 1 < argc && strcmp(argv[i], "--repeats") == 0) repeats = std::max(30, atoi(argv[++i]));
    else if (strcmp(argv[i], "--validate") == 0) validate = true;
    else return printf("usage: d3d12_overlap_bench [--validate] [--repeats 40]\n"), 2;
  }
  if (!gpulock::Take()) return printf("another test process kept the GPU\n"), 2;
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  g_qpcFreq = f.QuadPart;
  if (validate) {
    ID3D12Debug* dbg = nullptr;
    if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)))) return printf("no D3D12 debug layer on this PC: not validated\n"), 4;
    dbg->EnableDebugLayer();
  }
  MakeAll();
  if (validate) {
    ID3D12InfoQueue* iq = nullptr;
    CHECK(g_dev->QueryInterface(IID_PPV_ARGS(&iq)));
    size_t lit = 0;
    for (const bool alu : {false, true}) {
      RecordGraphics(20), RecordCompute(g_cList, false, alu, 3), RecordCompute(g_sList, true, alu, 3);
      for (int k = 0; k < kKinds; ++k) Go(static_cast<Kind>(k));
      Contents(3, &lit);
    }
    const UINT64 n = iq->GetNumStoredMessages();
    UINT64 bad = 0;
    for (UINT64 k = 0; k < n; ++k) {
      SIZE_T bytes = 0;
      iq->GetMessage(k, nullptr, &bytes);
      std::vector<uint8_t> buf(bytes);
      auto* const m = reinterpret_cast<D3D12_MESSAGE*>(buf.data());
      if (FAILED(iq->GetMessage(k, m, &bytes)) || m->Severity > D3D12_MESSAGE_SEVERITY_WARNING) continue;
      if (++bad <= 10) printf("  %s\n", m->pDescription);
    }
    printf("validation: %llu errors or warnings, %zu pixels drawn\n", static_cast<unsigned long long>(bad), lit);
    return bad ? 1 : 0;
  }
  printf("d3d12_overlap_bench: %d repeats. A SYNTHETIC compute load, not NGX.\n", repeats);
  const double sizes[3][2] = {{4.15, 2.5}, {4.15, 5.1}, {7.0, 9.0}};
  std::string rule = "no result";
  for (const int load : {0, 1, 2})
    for (int size = 0; size < 3; ++size) {
      const bool alu = load == 2, dcs = load == 1;
      g_psWork = 0;
      const int patches = dcs ? kDcsPatches : Fit(sizes[size][0], 100, kGraphics, [](int n) { RecordGraphics(n); });
      if (dcs) g_psWork = Fit(sizes[size][0], 16, kGraphics, [](int n) { g_psWork = n, RecordGraphics(kDcsPatches); });
      const int layers = alu ? Fit(sizes[size][1], 4, kComputeAlone, [](int n) { RecordCompute(g_cList, false, true, n); })
                             : Fit(sizes[size][1], 4, kComputeAlone, [](int n) { RecordCompute(g_cList, false, false, n); });
      RecordCompute(g_sList, true, alu, layers);
      // The same results whether they ran alone or together.
      size_t lit = 0, lit2 = 0;
      Go(kSerial);
      const uint64_t h1 = Contents(layers, &lit);
      Go(kBoth);
      const bool same = Contents(layers, &lit2) == h1;
      if (!same || lit < kW * kH / 5) Fail(same ? "almost nothing was drawn" : "the results differ when the queues run together", 0);

      std::vector<double> wall[2][kKinds], overlap[2], control[2], both, serial, aa, gStretch, cStretch;
      for (int n = 0; n < repeats + 2; ++n) {
        Run run[2][kKinds];
        for (int k = 0; k < 2 * kKinds; ++k) {
          const int at = (k + n) % (2 * kKinds);
          run[at / kKinds][at % kKinds] = Go(static_cast<Kind>(at % kKinds));
        }
        if (n < 2) continue;
        for (int s = 0; s < 2; ++s) {
          const Run* const r = run[s];
          const double g = r[kGraphics].wall, c = r[kComputeAlone].wall, lesser = std::min(g, c);
          for (int k = 0; k < kKinds; ++k) wall[s][k].push_back(r[k].wall);
          overlap[s].push_back(100 * (g + c - r[kBoth].wall) / lesser), control[s].push_back(100 * (g + c - r[kSerial].wall) / lesser);
          gStretch.push_back(r[kBoth].g / g), cStretch.push_back(r[kBoth].c / c);
        }
        both.push_back(0.5 * (overlap[0].back() + overlap[1].back())), serial.push_back(0.5 * (control[0].back() + control[1].back()));
        aa.push_back(overlap[1].back() - overlap[0].back());
      }
      const Stat o = Stats(both), z = Stats(serial), d = Stats(aa);
      const bool valid = std::fabs(d.mean) <= 5 && std::fabs(z.mean) <= 5;
      const char* const verdict = !valid ? "INVALID" : o.lo >= 35 ? "GO to the next step" : o.mean < 10 ? "KILL" : "UNDECIDED";
      printf("\n%s, graphics %d patches a view (%.1f triangles per pixel, %zu of %u pixels drawn, pixel shader loop %d), compute %d layers\n", alu ? "alu" : dcs ? "conv, 26/px" : "conv", patches,
             static_cast<double>(patches) * kGrid * kGrid * 2 / (kW * kH), lit, kW * 2 * kH, g_psWork, layers);
      for (int s = 0; s < 2; ++s)
        printf("  %s ms: graphics %.3f (sd %.3f), compute %.3f (sd %.3f), both %.3f (sd %.3f), one after the other %.3f (sd %.3f)\n", s ? "again" : "first",
               Stats(wall[s][0]).mean, Stats(wall[s][0]).sd, Stats(wall[s][1]).mean, Stats(wall[s][1]).sd, Stats(wall[s][2]).mean, Stats(wall[s][2]).sd,
               Stats(wall[s][3]).mean, Stats(wall[s][3]).sd);
      printf("  overlap %.1f %% of the smaller [%.1f, %.1f], sd %.1f; A/A %+.1f points [%+.1f, %+.1f]; control %.1f %%\n", o.mean, o.lo, o.hi, o.sd, d.mean, d.lo,
             d.hi, z.mean);
      printf("  while together graphics takes x%.2f and compute x%.2f of its time alone: %s\n", Stats(gStretch).mean, Stats(cStretch).mean, verdict);
      fflush(stdout);
      if (load == 0 && size == 1) rule = verdict;
    }
  printf("\nRULE (conv, middle size): %s. A synthetic compute load is not NGX.\n", rule.c_str());
  return 0;
}
