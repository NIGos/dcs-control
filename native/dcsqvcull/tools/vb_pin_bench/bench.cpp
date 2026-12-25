// Packed-billboard (merge-instancing) and shadow-crown-order microbenchmark for DCS Control.
// GEOMETRY.md items #1 and #2. Standalone D3D11, offscreen, no window.
//
//   bench.exe [--smoke] [--setup-only] [--suite all|pack|shadow|k1ppin|...] [--reps N] [--warm N] [--out DIR]
// --setup-only (k1p suites): builds every row, draws the byte compare and pipeline statistics, stops before timing.
//
// Suite "pack" (#1): ~1 M instances of a 10-vertex / 18-index billboard. K=1 (stock-like:
// DrawIndexedInstancedIndirect, VS indexes the instance list by SV_InstanceID) versus a mesh with K
// copies of the billboard drawn with ceil(N/K) instances (VS: id = SV_InstanceID*K + SV_VertexID/10,
// tail id >= count collapsed to w=0, as the stock instancer VS already does), plus two non-indexed
// variants. VS does 3 dependent loads (list -> instance -> object params) like the DCS instancer.
// Suite "shadow" (#2): depth-only cascade-like render (GREATER, no RTV, no blend) of overlapping
// alpha-tested crown cards (mip-scaled alpha threshold + 8x8 Bayer LOD-dither discard), card index
// order original vs bottom-up vs top-down. PS invocations from pipeline statistics.
// Both suites check that every variant's output is bit-identical to the reference.
#define NOMINMAX
// vb_pin_bench (perf/f7-empty, REVIEW-2 2026-12-07 §1.2): a copy of artifacts/geometry-2026-12-02/bench/bench.cpp
// (the K1P bench) with one more suite, "k1ppin": 64 IMMUTABLE 720-byte billboard VBs created back to back (as DCS
// creates its billboard meshes), each timed with DCS's speedtree G-buffer VS / PS (periphery view, stride 72, offset 0)
// and with a cheap probe (a VS that only fetches the 8 attributes, empty scissor), in rounds: at once, after 30 s, after
// allocator churn (4000 buffers created and freed), after 60 s more. Decides whether "lucky" VB addresses exist, stay
// lucky, and whether a probe the payload could run at CreateBuffer time classifies them like the real shader.
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <numeric>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

#define HR(x)                                                                                    \
  do {                                                                                           \
    HRESULT hr_ = (x);                                                                           \
    if (FAILED(hr_)) {                                                                           \
      fprintf(stderr, "FAIL 0x%08lx at %s:%d: %s\n", (unsigned long)hr_, __FILE__, __LINE__, #x); \
      exit(2);                                                                                   \
    }                                                                                            \
  } while (0)

static ComPtr<ID3D11Device> g_dev;
static ComPtr<ID3D11DeviceContext> g_ctx;

// ---------------------------------------------------------------- small utilities
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed) {}
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  float uf() { return (float)(next() >> 40) * (1.0f / 16777216.0f); }
  float range(float a, float b) { return a + (b - a) * uf(); }
};

struct V3 { float x, y, z; };
static V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static V3 norm(V3 a) { float l = std::sqrt(dot(a, a)); return a * (1.0f / l); }

struct M4 { float m[4][4]; };
static M4 mul(const M4& a, const M4& b) {
  M4 r{};
  for (int i = 0; i < 4; ++i)
    for (int j = 0; j < 4; ++j)
      for (int k = 0; k < 4; ++k) r.m[i][j] += a.m[i][k] * b.m[k][j];
  return r;
}
// Row-vector convention (clip = v * M), left-handed, like D3DX.
static M4 lookAt(V3 eye, V3 at, V3 up) {
  V3 z = norm(at - eye), x = norm(cross(up, z)), y = cross(z, x);
  M4 r{};
  r.m[0][0] = x.x; r.m[0][1] = y.x; r.m[0][2] = z.x;
  r.m[1][0] = x.y; r.m[1][1] = y.y; r.m[1][2] = z.y;
  r.m[2][0] = x.z; r.m[2][1] = y.z; r.m[2][2] = z.z;
  r.m[3][0] = -dot(x, eye); r.m[3][1] = -dot(y, eye); r.m[3][2] = -dot(z, eye); r.m[3][3] = 1;
  return r;
}
// Reversed-Z perspective: near -> 1, far -> 0 (DCS uses GREATER).
static M4 persRev(float fovY, float aspect, float n, float f) {
  float ys = 1.0f / std::tan(fovY * 0.5f), xs = ys / aspect, q = n / (n - f);
  M4 r{};
  r.m[0][0] = xs; r.m[1][1] = ys; r.m[2][2] = q; r.m[2][3] = 1; r.m[3][2] = -q * f;
  return r;
}
// Reversed-Z ortho: z = zn -> 1 (nearest to the light), z = zf -> 0.
static M4 orthoRev(float w, float h, float zn, float zf) {
  M4 r{};
  r.m[0][0] = 2 / w; r.m[1][1] = 2 / h;
  r.m[2][2] = -1 / (zf - zn); r.m[3][2] = 1 + zn / (zf - zn); r.m[3][3] = 1;
  return r;
}

static ComPtr<ID3D11Buffer> makeBuf(UINT size, UINT bind, const void* data, UINT misc = 0, UINT stride = 0) {
  D3D11_BUFFER_DESC d{};
  d.ByteWidth = size; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = bind; d.MiscFlags = misc;
  d.StructureByteStride = stride;
  D3D11_SUBRESOURCE_DATA s{data, 0, 0};
  ComPtr<ID3D11Buffer> b;
  HR(g_dev->CreateBuffer(&d, data ? &s : nullptr, &b));
  return b;
}
static ComPtr<ID3D11ShaderResourceView> srvStructured(ID3D11Buffer* b, UINT count) {
  D3D11_SHADER_RESOURCE_VIEW_DESC d{};
  d.Format = DXGI_FORMAT_UNKNOWN; d.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
  d.Buffer.FirstElement = 0; d.Buffer.NumElements = count;
  ComPtr<ID3D11ShaderResourceView> v;
  HR(g_dev->CreateShaderResourceView(b, &d, &v));
  return v;
}
static ComPtr<ID3D11ShaderResourceView> srvTyped(ID3D11Buffer* b, DXGI_FORMAT f, UINT count) {
  D3D11_SHADER_RESOURCE_VIEW_DESC d{};
  d.Format = f; d.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
  d.Buffer.FirstElement = 0; d.Buffer.NumElements = count;
  ComPtr<ID3D11ShaderResourceView> v;
  HR(g_dev->CreateShaderResourceView(b, &d, &v));
  return v;
}
static ComPtr<ID3DBlob> compile(const std::string& src, const char* entry, const char* target) {
  ComPtr<ID3DBlob> blob, err;
  HRESULT hr = D3DCompile(src.data(), src.size(), "bench.hlsl", nullptr, nullptr, entry, target,
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err);
  if (FAILED(hr)) {
    fprintf(stderr, "shader %s failed:\n%s\n", entry, err ? (const char*)err->GetBufferPointer() : "?");
    exit(3);
  }
  return blob;
}

struct Target {
  int w = 0, h = 0;
  ComPtr<ID3D11Texture2D> col, dep, colStage, depStage;
  ComPtr<ID3D11RenderTargetView> rtv;
  ComPtr<ID3D11DepthStencilView> dsv;
};
static Target makeTarget(int w, int h, bool color) {
  Target t; t.w = w; t.h = h;
  D3D11_TEXTURE2D_DESC d{};
  d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1;
  d.Usage = D3D11_USAGE_DEFAULT;
  if (color) {
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BindFlags = D3D11_BIND_RENDER_TARGET;
    HR(g_dev->CreateTexture2D(&d, nullptr, &t.col));
    HR(g_dev->CreateRenderTargetView(t.col.Get(), nullptr, &t.rtv));
    D3D11_TEXTURE2D_DESC s = d; s.Usage = D3D11_USAGE_STAGING; s.BindFlags = 0; s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    HR(g_dev->CreateTexture2D(&s, nullptr, &t.colStage));
  }
  d.Format = DXGI_FORMAT_R32_TYPELESS; d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
  HR(g_dev->CreateTexture2D(&d, nullptr, &t.dep));
  D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
  dv.Format = DXGI_FORMAT_D32_FLOAT; dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
  HR(g_dev->CreateDepthStencilView(t.dep.Get(), &dv, &t.dsv));
  D3D11_TEXTURE2D_DESC s = d; s.Usage = D3D11_USAGE_STAGING; s.BindFlags = 0; s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  HR(g_dev->CreateTexture2D(&s, nullptr, &t.depStage));
  return t;
}
static std::vector<uint32_t> readback(ID3D11Texture2D* src, ID3D11Texture2D* stage, int w, int h) {
  g_ctx->CopyResource(stage, src);
  D3D11_MAPPED_SUBRESOURCE m{};
  HR(g_ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m));
  std::vector<uint32_t> out((size_t)w * h);
  for (int y = 0; y < h; ++y) memcpy(&out[(size_t)y * w], (const uint8_t*)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
  g_ctx->Unmap(stage, 0);
  return out;
}
static size_t countDiff(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
  size_t n = 0;
  for (size_t i = 0; i < a.size(); ++i) n += a[i] != b[i];
  return n;
}

struct Stats { double med = 0, p10 = 0, p90 = 0, mean = 0; };
static Stats stats(std::vector<double> v) {
  Stats s;
  if (v.empty()) return s;
  std::sort(v.begin(), v.end());
  auto q = [&](double p) { return v[(size_t)std::floor(p * (v.size() - 1) + 0.5)]; };
  s.med = q(0.5); s.p10 = q(0.1); s.p90 = q(0.9);
  s.mean = std::accumulate(v.begin(), v.end(), 0.0) / v.size();
  return s;
}
static std::string it(double v, int prec) {  // Italian decimal comma
  char b[64]; snprintf(b, sizeof b, "%.*f", prec, v);
  for (char* p = b; *p; ++p) if (*p == '.') *p = ',';
  return b;
}

// ---------------------------------------------------------------- timing helper
// One "round" = every variant drawn once, each between two timestamps, inside one disjoint query.
struct Timer {
  ComPtr<ID3D11Query> disjoint;
  std::vector<ComPtr<ID3D11Query>> t0, t1;
  explicit Timer(size_t n) {
    D3D11_QUERY_DESC d{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    HR(g_dev->CreateQuery(&d, &disjoint));
    d.Query = D3D11_QUERY_TIMESTAMP;
    t0.resize(n); t1.resize(n);
    for (size_t i = 0; i < n; ++i) { HR(g_dev->CreateQuery(&d, &t0[i])); HR(g_dev->CreateQuery(&d, &t1[i])); }
  }
  template <class T> static void wait(ID3D11Query* q, T* out) {
    while (g_ctx->GetData(q, out, sizeof(T), 0) == S_FALSE) YieldProcessor();
  }
};

// Runs warm-up + reps interleaved rounds. clearFn(v) and drawFn(v) for variant v. Returns ms per variant.
template <class C, class D>
static std::vector<std::vector<double>> timeRounds(size_t nv, int warm, int reps, C clearFn, D drawFn) {
  Timer tm(nv);
  std::vector<std::vector<double>> ms(nv);
  std::vector<size_t> order(nv);
  for (int r = -warm; r < reps; ++r) {
    // ABAB / BABA: rotate the start and alternate direction so no variant always runs first or last.
    int rr = r + warm;
    for (size_t i = 0; i < nv; ++i) order[i] = (i + rr) % nv;
    if (rr & 1) std::reverse(order.begin(), order.end());
    g_ctx->Begin(tm.disjoint.Get());
    for (size_t v : order) {
      clearFn(v);
      g_ctx->End(tm.t0[v].Get());
      drawFn(v);
      g_ctx->End(tm.t1[v].Get());
    }
    g_ctx->End(tm.disjoint.Get());
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    Timer::wait(tm.disjoint.Get(), &dj);
    if (r < 0) continue;
    if (dj.Disjoint) { --r; continue; }  // redo this round
    for (size_t v = 0; v < nv; ++v) {
      UINT64 a = 0, b = 0;
      Timer::wait(tm.t0[v].Get(), &a);
      Timer::wait(tm.t1[v].Get(), &b);
      ms[v].push_back((double)(b - a) * 1000.0 / (double)dj.Frequency);
    }
  }
  return ms;
}
template <class F> static D3D11_QUERY_DATA_PIPELINE_STATISTICS pipeStats(F drawFn) {
  D3D11_QUERY_DESC d{D3D11_QUERY_PIPELINE_STATISTICS, 0};
  ComPtr<ID3D11Query> q;
  HR(g_dev->CreateQuery(&d, &q));
  g_ctx->Begin(q.Get());
  drawFn();
  g_ctx->End(q.Get());
  D3D11_QUERY_DATA_PIPELINE_STATISTICS s{};
  Timer::wait(q.Get(), &s);
  return s;
}

// ================================================================ suite 1: packed billboards
static const char* kPackHlsl = R"(
struct Inst { float4 a; float4 b; float4 c; float4 d; };
cbuffer CB : register(b0) {
  row_major float4x4 viewProj;
  float4 camPos;   // xyz camera, w time
  uint K; float cullMul; uint pad0, pad1;
};
StructuredBuffer<uint>   instList   : register(t0);
StructuredBuffer<Inst>   mainBuffer : register(t1);
StructuredBuffer<float4> objParams  : register(t2);
Buffer<uint>             countBuf   : register(t3);
StructuredBuffer<float4> flatVerts  : register(t4);

struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; nointerpolation uint id : TEXCOORD1; };

VSOut Body(float3 lp, float2 uv, uint id) {
  VSOut o;
  o.uv = uv; o.id = id;
  if (id >= countBuf[0]) { o.pos = float4(0, 0, 0, 0); return o; }   // tail: w = 0, like the stock instancer
  uint idx = instList[id];                                            // load 1
  Inst I = mainBuffer[idx];                                           // load 2 (dependent)
  float4 op = objParams[asuint(I.b.y) & 0xffffffu];                   // load 3 (dependent)
  float s = I.a.w * op.x;
  float3 toCam = camPos.xyz - I.a.xyz;
  float yaw = atan2(toCam.x, toCam.z) + I.b.x;
  float sn, cs; sincos(yaw, sn, cs);
  float3 p = lp * s;
  p.x += op.y * sin(camPos.w * op.z + I.a.x * 0.01) * lp.y * s * 0.02;
  float3 wp = float3(p.x * cs + p.z * sn, p.y, -p.x * sn + p.z * cs) + I.a.xyz;
  o.pos = mul(float4(wp, 1), viewProj) * cullMul;
  o.uv = uv * I.c.xy + I.c.zw;
  return o;
}
VSOut VSBase(float3 lp : POSITION, float2 uv : TEXCOORD0, uint iid : SV_InstanceID) { return Body(lp, uv, iid); }
VSOut VSPacked(float3 lp : POSITION, float2 uv : TEXCOORD0, uint vid : SV_VertexID, uint iid : SV_InstanceID) {
  return Body(lp, uv, iid * K + vid / 10u);
}
VSOut VSFlat(uint vid : SV_VertexID) {
  uint l = vid % 18u;
  float4 a = flatVerts[l * 2u], b = flatVerts[l * 2u + 1u];
  return Body(a.xyz, b.xy, vid / 18u);
}
float4 Col(VSOut i) {
  uint h = i.id * 2654435761u;
  return float4(((h >> 8) & 255u) / 255.0, ((h >> 16) & 255u) / 255.0, frac(i.uv.x), 1);
}
float4 PSColor(VSOut i) : SV_Target { return Col(i); }
float4 PSAlpha(VSOut i) : SV_Target {
  float2 d = frac(i.uv * 3.0) - 0.5;
  clip(0.22 - dot(d, d));
  return Col(i);
}
)";

struct Vtx { float x, y, z, u, v; };
// 10 vertices, 18 indices = 6 triangles: two crossed vertical quads + two side "wings".
static const Vtx kBill[10] = {
    {-0.5f, 0, 0, 0, 1}, {-0.5f, 1, 0, 0, 0}, {0.5f, 1, 0, 1, 0}, {0.5f, 0, 0, 1, 1},
    {0, 0, -0.5f, 0, 1}, {0, 1, -0.5f, 0, 0}, {0, 1, 0.5f, 1, 0}, {0, 0, 0.5f, 1, 1},
    {-0.35f, 0.6f, -0.35f, 0.2f, 0.4f}, {0.35f, 0.6f, 0.35f, 0.8f, 0.4f}};
static const uint16_t kBillIdx[18] = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 8, 1, 5, 9, 2, 6};

struct PackCB { M4 vp; float cam[4]; uint32_t K; float cullMul; uint32_t pad[2]; };
struct Inst { float a[4], b[4], c[4], d[4]; };

struct PackVariant {
  std::string name;
  int kind;  // 0 indexed K=1 (stock-like), 1 indexed packed, 2 non-indexed instanced, 3 non-indexed flat
  int K;
  ComPtr<ID3D11Buffer> vb, ib, args;
};

struct PackRow {
  std::string res; int w, h; uint32_t N; std::string dist, ps, variant; int K; uint32_t drawInst;
  Stats st; double saving; UINT64 vsInv, psInv, cPrim; size_t misCol, misDep; int reps;
};

static std::vector<Inst> genInstances(uint32_t n, int dist, uint64_t seed) {
  // dist 0 "scene": ground disc sector +-65 deg, r 150 m .. 15 km, area-uniform (many far / sub-pixel).
  // dist 1 "far": all at 20-30 km within +-35 deg (all tiny, sub-pixel).
  Rng rng(seed);
  std::vector<Inst> v(n);
  const float deg = 3.14159265f / 180.0f;
  float yawMax = dist == 0 ? 65 * deg : 35 * deg;
  float r0 = dist == 0 ? 150.f : 20000.f, r1 = dist == 0 ? 15000.f : 30000.f;
  for (uint32_t i = 0; i < n; ++i) {
    float yaw = rng.range(-yawMax, yawMax);
    float r = std::sqrt(rng.range(r0 * r0, r1 * r1));
    Inst& I = v[i];
    I.a[0] = r * std::sin(yaw); I.a[1] = 0; I.a[2] = r * std::cos(yaw); I.a[3] = rng.range(8, 25);
    I.b[0] = rng.range(-0.2f, 0.2f);
    uint32_t obj = (uint32_t)(rng.next() % 16) | 0x5a000000u;  // high byte = junk, masked off by the VS
    memcpy(&I.b[1], &obj, 4);
    I.b[2] = rng.uf(); I.b[3] = 0;
    I.c[0] = 0.25f; I.c[1] = 1; I.c[2] = 0.25f * (float)(rng.next() % 4); I.c[3] = 0;
    for (int k = 0; k < 4; ++k) I.d[k] = rng.uf();
  }
  return v;
}

static void runPack(bool smoke, int warm, int reps, std::vector<PackRow>& rows, std::string& log) {
  ComPtr<ID3DBlob> vsBase = compile(kPackHlsl, "VSBase", "vs_5_0"), vsPacked = compile(kPackHlsl, "VSPacked", "vs_5_0"),
                   vsFlat = compile(kPackHlsl, "VSFlat", "vs_5_0"), psCol = compile(kPackHlsl, "PSColor", "ps_5_0"),
                   psAlp = compile(kPackHlsl, "PSAlpha", "ps_5_0");
  ComPtr<ID3D11VertexShader> vsB, vsP, vsF;
  ComPtr<ID3D11PixelShader> pC, pA;
  HR(g_dev->CreateVertexShader(vsBase->GetBufferPointer(), vsBase->GetBufferSize(), nullptr, &vsB));
  HR(g_dev->CreateVertexShader(vsPacked->GetBufferPointer(), vsPacked->GetBufferSize(), nullptr, &vsP));
  HR(g_dev->CreateVertexShader(vsFlat->GetBufferPointer(), vsFlat->GetBufferSize(), nullptr, &vsF));
  HR(g_dev->CreatePixelShader(psCol->GetBufferPointer(), psCol->GetBufferSize(), nullptr, &pC));
  HR(g_dev->CreatePixelShader(psAlp->GetBufferPointer(), psAlp->GetBufferSize(), nullptr, &pA));
  D3D11_INPUT_ELEMENT_DESC ied[2] = {
      {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  ComPtr<ID3D11InputLayout> il;
  HR(g_dev->CreateInputLayout(ied, 2, vsBase->GetBufferPointer(), vsBase->GetBufferSize(), &il));

  // variants and their geometry
  std::vector<PackVariant> vars;
  auto addIndexed = [&](int K) {
    PackVariant v; v.kind = K == 1 ? 0 : 1; v.K = K; v.name = "K" + std::to_string(K);
    std::vector<Vtx> vb; std::vector<uint16_t> ib;
    for (int k = 0; k < K; ++k) {
      for (auto& x : kBill) vb.push_back(x);
      for (auto i : kBillIdx) ib.push_back((uint16_t)(i + 10 * k));
    }
    v.vb = makeBuf((UINT)(vb.size() * sizeof(Vtx)), D3D11_BIND_VERTEX_BUFFER, vb.data());
    v.ib = makeBuf((UINT)(ib.size() * 2), D3D11_BIND_INDEX_BUFFER, ib.data());
    vars.push_back(v);
  };
  for (int K : {1, 2, 3, 4, 8, 12, 16}) addIndexed(K);
  std::vector<Vtx> exp;
  for (auto i : kBillIdx) exp.push_back(kBill[i]);
  {
    PackVariant v; v.kind = 2; v.K = 1; v.name = "NI1";
    v.vb = makeBuf((UINT)(exp.size() * sizeof(Vtx)), D3D11_BIND_VERTEX_BUFFER, exp.data());
    vars.push_back(v);
    PackVariant f; f.kind = 3; f.K = 1; f.name = "FLAT";
    vars.push_back(f);
  }
  std::vector<float> flat;
  for (auto& x : exp) { float a[8] = {x.x, x.y, x.z, 0, x.u, x.v, 0, 0}; flat.insert(flat.end(), a, a + 8); }
  auto flatBuf = makeBuf((UINT)(flat.size() * 4), D3D11_BIND_SHADER_RESOURCE, flat.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
  auto flatSrv = srvStructured(flatBuf.Get(), (UINT)flat.size() / 4);
  for (auto& v : vars) {
    uint32_t a[5] = {0, 0, 0, 0, 0};
    v.args = makeBuf(20, 0, a, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
  }

  std::vector<uint32_t> Ns = smoke ? std::vector<uint32_t>{100000} : std::vector<uint32_t>{1000000, 500000};
  uint32_t nMax = Ns[0];

  // instance data (scene + far), list, object params, count
  std::vector<uint32_t> list(nMax);
  std::iota(list.begin(), list.end(), 0u);
  auto listBuf = makeBuf(nMax * 4, D3D11_BIND_SHADER_RESOURCE, list.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4);
  auto listSrv = srvStructured(listBuf.Get(), nMax);
  ComPtr<ID3D11Buffer> instBuf[2];
  ComPtr<ID3D11ShaderResourceView> instSrv[2];
  for (int d = 0; d < 2; ++d) {
    auto inst = genInstances(nMax, d, 1234 + d);
    instBuf[d] = makeBuf((UINT)(inst.size() * sizeof(Inst)), D3D11_BIND_SHADER_RESOURCE, inst.data(),
                         D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, sizeof(Inst));
    instSrv[d] = srvStructured(instBuf[d].Get(), nMax);
  }
  std::vector<float> obj(16 * 4);
  { Rng r(77); for (int i = 0; i < 16; ++i) { obj[i * 4] = r.range(0.9f, 1.1f); obj[i * 4 + 1] = r.range(0.5f, 1.5f); obj[i * 4 + 2] = r.range(0.5f, 2.f); obj[i * 4 + 3] = 0; } }
  auto objBuf = makeBuf((UINT)obj.size() * 4, D3D11_BIND_SHADER_RESOURCE, obj.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
  auto objSrv = srvStructured(objBuf.Get(), 16);
  uint32_t cnt0 = 0;
  auto cntBuf = makeBuf(4, D3D11_BIND_SHADER_RESOURCE, &cnt0);
  auto cntSrv = srvTyped(cntBuf.Get(), DXGI_FORMAT_R32_UINT, 1);
  auto cb = makeBuf(sizeof(PackCB), D3D11_BIND_CONSTANT_BUFFER, nullptr);

  // fixed state
  D3D11_DEPTH_STENCIL_DESC dsd{};
  dsd.DepthEnable = TRUE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dsd.DepthFunc = D3D11_COMPARISON_GREATER;
  ComPtr<ID3D11DepthStencilState> dss;
  HR(g_dev->CreateDepthStencilState(&dsd, &dss));
  D3D11_RASTERIZER_DESC rd{};
  rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
  ComPtr<ID3D11RasterizerState> rs;
  HR(g_dev->CreateRasterizerState(&rd, &rs));

  struct Res { const char* name; int w, h; float fovY; };
  const Res resList[2] = {{"focus 1952x1928", 1952, 1928, 50.f}, {"periferia 624x616", 624, 616, 100.f}};
  const char* distNames[3] = {"scene", "far", "w0"};
  const char* psNames[3] = {"color", "alphatest", "depthonly"};

  for (auto& R : resList) {
    Target tg = makeTarget(R.w, R.h, true);
    const float deg = 3.14159265f / 180.0f;
    V3 eye{0, 300, 0}, at{0, 300 - std::tan(10 * deg) * 1000, 1000};
    PackCB c{};
    c.vp = mul(lookAt(eye, at, {0, 1, 0}), persRev(R.fovY * deg, (float)R.w / R.h, 0.5f, 40000.f));
    c.cam[0] = eye.x; c.cam[1] = eye.y; c.cam[2] = eye.z; c.cam[3] = 12.5f;
    for (uint32_t N : Ns) {
      g_ctx->UpdateSubresource(cntBuf.Get(), 0, nullptr, &N, 0, 0);
      for (auto& v : vars) {
        uint32_t a[5] = {0, 0, 0, 0, 0};
        if (v.kind == 0 || v.kind == 1) { a[0] = 18u * v.K; a[1] = (N + v.K - 1) / v.K; }
        else if (v.kind == 2) { a[0] = 18; a[1] = N; }
        else { a[0] = 18 * N; a[1] = 1; }
        g_ctx->UpdateSubresource(v.args.Get(), 0, nullptr, a, 0, 0);
      }
      for (int dist = 0; dist < 3; ++dist) {
        for (int ps = 0; ps < 3; ++ps) {
          c.cullMul = dist == 2 ? 0.f : 1.f;
          D3D11_VIEWPORT vp{0, 0, (float)R.w, (float)R.h, 0, 1};
          g_ctx->RSSetViewports(1, &vp);
          g_ctx->RSSetState(rs.Get());
          g_ctx->OMSetDepthStencilState(dss.Get(), 0);
          g_ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
          ID3D11RenderTargetView* rtv = ps == 2 ? nullptr : tg.rtv.Get();
          g_ctx->OMSetRenderTargets(rtv ? 1 : 0, rtv ? &rtv : nullptr, tg.dsv.Get());
          ID3D11ShaderResourceView* srvs[5] = {listSrv.Get(), instSrv[dist == 1 ? 1 : 0].Get(), objSrv.Get(), cntSrv.Get(), flatSrv.Get()};
          g_ctx->VSSetShaderResources(0, 5, srvs);
          g_ctx->PSSetShader(ps == 0 ? pC.Get() : ps == 1 ? pA.Get() : nullptr, nullptr, 0);
          g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

          auto bind = [&](size_t i) {
            PackVariant& v = vars[i];
            c.K = (uint32_t)v.K;
            g_ctx->UpdateSubresource(cb.Get(), 0, nullptr, &c, 0, 0);
            ID3D11Buffer* cbs = cb.Get();
            g_ctx->VSSetConstantBuffers(0, 1, &cbs);
            UINT stride = sizeof(Vtx), off = 0;
            if (v.kind == 3) {
              g_ctx->IASetInputLayout(nullptr);
              ID3D11Buffer* nb = nullptr; g_ctx->IASetVertexBuffers(0, 1, &nb, &stride, &off);
              g_ctx->VSSetShader(vsF.Get(), nullptr, 0);
            } else {
              g_ctx->IASetInputLayout(il.Get());
              ID3D11Buffer* b = v.vb.Get(); g_ctx->IASetVertexBuffers(0, 1, &b, &stride, &off);
              g_ctx->VSSetShader(v.kind == 1 ? vsP.Get() : vsB.Get(), nullptr, 0);
            }
            if (v.kind <= 1) g_ctx->IASetIndexBuffer(v.ib.Get(), DXGI_FORMAT_R16_UINT, 0);
          };
          auto clear = [&](size_t i) {
            bind(i);  // state + CB update outside the timed region
            float z[4] = {0, 0, 0, 0};
            if (rtv) g_ctx->ClearRenderTargetView(tg.rtv.Get(), z);
            g_ctx->ClearDepthStencilView(tg.dsv.Get(), D3D11_CLEAR_DEPTH, 0.0f, 0);
          };
          auto draw = [&](size_t i) {
            PackVariant& v = vars[i];
            if (v.kind <= 1) g_ctx->DrawIndexedInstancedIndirect(v.args.Get(), 0);
            else g_ctx->DrawInstancedIndirect(v.args.Get(), 0);
          };

          // correctness: every variant vs K1, plus K1 twice (determinism baseline)
          std::vector<uint32_t> refC, refD;
          std::vector<size_t> misC(vars.size(), 0), misD(vars.size(), 0);
          for (size_t i = 0; i < vars.size(); ++i) {
            clear(i); draw(i);
            auto dd = readback(tg.dep.Get(), tg.depStage.Get(), R.w, R.h);
            std::vector<uint32_t> cc;
            if (rtv) cc = readback(tg.col.Get(), tg.colStage.Get(), R.w, R.h);
            if (i == 0) {
              refC = cc; refD = dd;
              clear(0); draw(0);
              auto d2 = readback(tg.dep.Get(), tg.depStage.Get(), R.w, R.h);
              size_t nd = countDiff(d2, refD);
              if (nd) { char b[256]; snprintf(b, sizeof b, "WARN nondeterministic K1 depth (%zu px) %s N=%u %s %s\n", nd, R.name, N, distNames[dist], psNames[ps]); log += b; printf("%s", b); }
            } else {
              misD[i] = countDiff(dd, refD);
              if (rtv) misC[i] = countDiff(cc, refC);
            }
          }
          size_t covered = 0;
          for (auto d : refD) covered += d != 0;

          std::vector<D3D11_QUERY_DATA_PIPELINE_STATISTICS> ps_(vars.size());
          for (size_t i = 0; i < vars.size(); ++i) { clear(i); ps_[i] = pipeStats([&] { draw(i); }); }

          auto ms = timeRounds(vars.size(), warm, reps, clear, draw);
          Stats base = stats(ms[0]);
          printf("%-18s N=%-7u %-5s %-9s covered %5.1f%%  K1 %.3f ms |", R.name, N, distNames[dist], psNames[ps],
                 100.0 * covered / refD.size(), base.med);
          for (size_t i = 0; i < vars.size(); ++i) {
            PackRow row;
            row.res = R.name; row.w = R.w; row.h = R.h; row.N = N; row.dist = distNames[dist]; row.ps = psNames[ps];
            row.variant = vars[i].name; row.K = vars[i].K;
            row.drawInst = vars[i].kind <= 1 ? (N + vars[i].K - 1) / vars[i].K : vars[i].kind == 2 ? N : 1;
            row.st = stats(ms[i]);
            row.saving = base.med > 0 ? 100.0 * (1.0 - row.st.med / base.med) : 0;
            row.vsInv = ps_[i].VSInvocations; row.psInv = ps_[i].PSInvocations; row.cPrim = ps_[i].CPrimitives;
            row.misCol = misC[i]; row.misDep = misD[i]; row.reps = (int)ms[i].size();
            rows.push_back(row);
            if (i) printf(" %s %.3f%s", vars[i].name.c_str(), row.st.med, (misC[i] || misD[i]) ? "(DIFF)" : "");
          }
          printf("\n");
          fflush(stdout);
        }
      }
    }
  }
}

// ================================================================ suite 2: shadow crown order
static const char* kShadowHlsl = R"(
cbuffer CB : register(b0) { row_major float4x4 lightVP; float alphaRef; float mipScale; float2 pad; };
struct TI { float4 a; float4 b; };   // a.xyz pos, a.w scale; b.x yaw, b.y LOD fade
StructuredBuffer<TI> trees : register(t0);
Texture2D<float4> leafTex : register(t1);
SamplerState samp : register(s0);
struct SO { float4 pos : SV_Position; float2 uv : TEXCOORD0; nointerpolation float fade : TEXCOORD1; };
SO VSShadow(float3 lp : POSITION, float2 uv : TEXCOORD0, uint iid : SV_InstanceID) {
  TI t = trees[iid];
  float sn, cs; sincos(t.b.x, sn, cs);
  float3 p = lp * t.a.w;
  float3 wp = float3(p.x * cs + p.z * sn, p.y, -p.x * sn + p.z * cs) + t.a.xyz;
  SO o; o.pos = mul(float4(wp, 1), lightVP); o.uv = uv; o.fade = t.b.y;
  return o;
}
static const float bayer[64] = {
   0,32, 8,40, 2,34,10,42, 48,16,56,24,50,18,58,26, 12,44, 4,36,14,46, 6,38, 60,28,52,20,62,30,54,22,
   3,35,11,43, 1,33, 9,41, 51,19,59,27,49,17,57,25, 15,47, 7,39,13,45, 5,37, 63,31,55,23,61,29,53,21 };
void PSShadow(SO i) {
  float a = leafTex.Sample(samp, i.uv).a;
  float lod = leafTex.CalculateLevelOfDetail(samp, i.uv);
  a *= 1.0 + lod * mipScale;                 // mip-scaled alpha threshold
  clip(a - alphaRef);
  uint2 q = (uint2)i.pos.xy & 7u;            // 8x8 Bayer LOD-dither
  clip(i.fade - (bayer[q.y * 8u + q.x] + 0.5) / 64.0);
}
// Control only (different output): same PS forced to test depth before shading. Shows what the order
// would save if the hardware did the depth test early; proves the PS-invocation counter sees early-Z.
[earlydepthstencil] void PSShadowEarly(SO i) { PSShadow(i); }
// Same VS, with the output signature of DCS's speedtree5.1.shadows CascadedShadowMap VS (COLOR0, SV_Position,
// TEXCOORD0.x fade, TEXCOORD1.yz uv, TEXCOORD2.w fade scale, packed in register 2), so DCS's own PS can be used.
struct SOD { float4 c : COLOR0; float4 pos : SV_Position; float fade : TEXCOORD0; float2 uv : TEXCOORD1; float fs : TEXCOORD2; };
SOD VSShadowDcs(float3 lp : POSITION, float2 uv : TEXCOORD0, uint iid : SV_InstanceID) {
  SO s = VSShadow(lp, uv, iid);
  SOD o; o.c = float4(0, 0, 0, 0); o.pos = s.pos; o.fade = s.fade; o.uv = s.uv; o.fs = 1.0; return o;
}
)";

struct ShadowRow {
  std::string cascade; float elev; int trees, cards; std::string variant;
  Stats st; UINT64 psInv, cInv; double psDrop, timeSave; size_t covered; double overdraw; size_t misDep; int reps;
};

static bool findMeta2(const char* fx, const std::vector<std::string>& needDefines, const wchar_t* preferred,
                      std::vector<uint8_t>& out, std::string& which);
static bool blobsAfter(const std::vector<uint8_t>& f, const char* tech, std::vector<uint8_t>& vs, std::vector<uint8_t>& ps);
static std::string g_shadowDcsInfo;

static void runShadow(bool smoke, int warm, int reps, std::vector<ShadowRow>& rows) {
  ComPtr<ID3DBlob> vsb = compile(kShadowHlsl, "VSShadow", "vs_5_0"), psb = compile(kShadowHlsl, "PSShadow", "ps_5_0"),
                   pseb = compile(kShadowHlsl, "PSShadowEarly", "ps_5_0"), vsdb = compile(kShadowHlsl, "VSShadowDcs", "vs_5_0");
  ComPtr<ID3D11VertexShader> vs, vsDcs; ComPtr<ID3D11PixelShader> ps, psEarly, psDcs;
  HR(g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs));
  HR(g_dev->CreateVertexShader(vsdb->GetBufferPointer(), vsdb->GetBufferSize(), nullptr, &vsDcs));
  HR(g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps));
  HR(g_dev->CreatePixelShader(pseb->GetBufferPointer(), pseb->GetBufferSize(), nullptr, &psEarly));
  // DCS's own cascade PS (speedtree5.1.shadows.fx, CascadedShadowMap_Technique), read from the local shader cache
  {
    std::vector<uint8_t> meta, v, p; std::string which;
    if (!findMeta2("speedtree5.1.shadows.fx", {"USE_3D_AO", "USE_PALETTE"}, L"3fef8e975e833cc59de33d45a7358da4.meta2", meta, which))
      g_shadowDcsInfo = "PS di DCS non trovato (metashaders2): solo PS replica";
    else if (!blobsAfter(meta, "CascadedShadowMap_Technique", v, p))
      g_shadowDcsInfo = "tecnica CascadedShadowMap_Technique non trovata in " + which;
    else {
      // the bench VS must put fade/uv/scale in the registers and components DCS's PS reads (v2.x, v2.yz, v2.w)
      ComPtr<ID3D11ShaderReflection> rv;
      bool sigOk = SUCCEEDED(D3DReflect(vsdb->GetBufferPointer(), vsdb->GetBufferSize(), IID_PPV_ARGS(&rv)));
      if (sigOk) {
        D3D11_SHADER_DESC d; rv->GetDesc(&d);
        const struct { const char* n; UINT idx, reg; BYTE mask; } want[5] = {{"COLOR", 0, 0, 0xf}, {"SV_Position", 0, 1, 0xf}, {"TEXCOORD", 0, 2, 0x1}, {"TEXCOORD", 1, 2, 0x6}, {"TEXCOORD", 2, 2, 0x8}};
        sigOk = d.OutputParameters == 5;
        for (UINT i = 0; sigOk && i < 5; ++i) {
          D3D11_SIGNATURE_PARAMETER_DESC pd; rv->GetOutputParameterDesc(i, &pd);
          sigOk = _stricmp(pd.SemanticName, want[i].n) == 0 && pd.SemanticIndex == want[i].idx && pd.Register == want[i].reg && pd.Mask == want[i].mask;
        }
      }
      if (!sigOk) g_shadowDcsInfo = "firma VS diversa da quella di DCS: PS di DCS non usato";
      else if (FAILED(g_dev->CreatePixelShader(p.data(), p.size(), nullptr, &psDcs))) g_shadowDcsInfo = "CreatePixelShader rifiuta il PS di DCS";
      else g_shadowDcsInfo = "PS di DCS da " + which + " (speedtree5.1.shadows.fx, CascadedShadowMap_Technique), " + std::to_string(p.size()) + " byte";
    }
  }
  D3D11_INPUT_ELEMENT_DESC ied[2] = {
      {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  ComPtr<ID3D11InputLayout> il;
  HR(g_dev->CreateInputLayout(ied, 2, vsb->GetBufferPointer(), vsb->GetBufferSize(), &il));

  // leaf alpha texture with full mip chain (box-filtered), ~half covered by leaf ellipses
  const int TS = 256, mips = 9;
  std::vector<std::vector<uint32_t>> lv(mips);
  {
    std::vector<float> a((size_t)TS * TS, 0.f);
    Rng r(4242);
    for (int k = 0; k < 46; ++k) {
      float cx = r.range(0, TS), cy = r.range(0, TS), rx = r.range(14, 30), ry = r.range(6, 13), an = r.range(0, 3.14159f);
      float s = std::sin(an), c = std::cos(an);
      for (int y = 0; y < TS; ++y)
        for (int x = 0; x < TS; ++x) {
          float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
          float u = (dx * c + dy * s) / rx, v = (-dx * s + dy * c) / ry;
          if (u * u + v * v < 1) a[(size_t)y * TS + x] = 1;
        }
    }
    std::vector<float> cur = a;
    int w = TS;
    for (int m = 0; m < mips; ++m) {
      lv[m].resize((size_t)w * w);
      for (size_t i = 0; i < lv[m].size(); ++i) lv[m][i] = 0x00ffffffu | ((uint32_t)std::lround(cur[i] * 255) << 24);
      if (w == 1) break;
      int nw = w / 2;
      std::vector<float> nx((size_t)nw * nw);
      for (int y = 0; y < nw; ++y)
        for (int x = 0; x < nw; ++x)
          nx[(size_t)y * nw + x] = 0.25f * (cur[(size_t)(2 * y) * w + 2 * x] + cur[(size_t)(2 * y) * w + 2 * x + 1] +
                                            cur[(size_t)(2 * y + 1) * w + 2 * x] + cur[(size_t)(2 * y + 1) * w + 2 * x + 1]);
      cur.swap(nx); w = nw;
    }
  }
  D3D11_TEXTURE2D_DESC td{};
  td.Width = TS; td.Height = TS; td.MipLevels = mips; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA sd[mips];
  for (int m = 0; m < mips; ++m) { sd[m].pSysMem = lv[m].data(); sd[m].SysMemPitch = (UINT)(std::max(1, TS >> m) * 4); sd[m].SysMemSlicePitch = 0; }
  ComPtr<ID3D11Texture2D> leaf; HR(g_dev->CreateTexture2D(&td, sd, &leaf));
  ComPtr<ID3D11ShaderResourceView> leafSrv; HR(g_dev->CreateShaderResourceView(leaf.Get(), nullptr, &leafSrv));
  D3D11_SAMPLER_DESC smp{};
  smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
  smp.MaxLOD = D3D11_FLOAT32_MAX; smp.ComparisonFunc = D3D11_COMPARISON_NEVER;
  ComPtr<ID3D11SamplerState> ss; HR(g_dev->CreateSamplerState(&smp, &ss));

  // crown mesh: 135 cards (270 triangles, ~DCS c0 67k tris / 248 instances), random orientation in an ellipsoid
  const int Q = 135;
  struct Card { V3 c; Vtx v[4]; };
  std::vector<Card> cards(Q);
  {
    Rng r(99);
    for (auto& cd : cards) {
      V3 p;
      do { p = {r.range(-1, 1), r.range(-1, 1), r.range(-1, 1)}; } while (dot(p, p) > 1);
      cd.c = {p.x * 3.2f, 6.5f + p.y * 3.5f, p.z * 3.2f};
      V3 n;
      do { n = {r.range(-1, 1), r.range(-1, 1), r.range(-1, 1)}; } while (dot(n, n) > 1 || dot(n, n) < 0.01f);
      n = norm(n);
      V3 t = norm(cross(std::fabs(n.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0}, n)), b = cross(n, t);
      float h = r.range(0.6f, 0.9f);
      V3 q[4] = {cd.c - t * h - b * h, cd.c - t * h + b * h, cd.c + t * h + b * h, cd.c + t * h - b * h};
      float uv[4][2] = {{0, 1}, {0, 0}, {1, 0}, {1, 1}};
      for (int k = 0; k < 4; ++k) cd.v[k] = {q[k].x, q[k].y, q[k].z, uv[k][0], uv[k][1]};
    }
  }
  std::vector<Vtx> vbData;
  for (auto& cd : cards) for (auto& v : cd.v) vbData.push_back(v);
  auto vb = makeBuf((UINT)(vbData.size() * sizeof(Vtx)), D3D11_BIND_VERTEX_BUFFER, vbData.data());
  // index orders: original (generation order = no height order), bottom-up, top-down (by card centre height;
  // trees only rotate around Y, so one sorted IB is valid for every instance)
  std::vector<int> ordOrig(Q), ordUp, ordDown;
  std::iota(ordOrig.begin(), ordOrig.end(), 0);
  ordUp = ordOrig;
  std::stable_sort(ordUp.begin(), ordUp.end(), [&](int a, int b) { return cards[a].c.y < cards[b].c.y; });
  ordDown = ordUp; std::reverse(ordDown.begin(), ordDown.end());
  // kind: 0 replica PS (stock-like state), 1 control ([earlydepthstencil], not part of the verdict), 2 DCS's own PS
  struct SV { const char* name; std::vector<int>* ord; ComPtr<ID3D11Buffer> ib; int kind; };
  const size_t NVall = 8;
  SV sv[NVall] = {{"originale", &ordOrig, {}, 0}, {"dal_basso", &ordUp, {}, 0}, {"dall_alto", &ordDown, {}, 0},
                  {"ctrl_early_originale", &ordOrig, {}, 1}, {"ctrl_early_dall_alto", &ordDown, {}, 1},
                  {"dcs_originale", &ordOrig, {}, 2}, {"dcs_dal_basso", &ordUp, {}, 2}, {"dcs_dall_alto", &ordDown, {}, 2}};
  const size_t NV = psDcs ? 8 : 5;
  auto groupBase = [&](size_t i) -> size_t { return sv[i].kind == 0 ? 0 : sv[i].kind == 1 ? 3 : 5; };
  for (auto& s : sv) {
    std::vector<uint16_t> ib;
    for (int ci : *s.ord) { uint16_t b = (uint16_t)(ci * 4); uint16_t t6[6] = {b, (uint16_t)(b + 1), (uint16_t)(b + 2), b, (uint16_t)(b + 2), (uint16_t)(b + 3)}; ib.insert(ib.end(), t6, t6 + 6); }
    s.ib = makeBuf((UINT)ib.size() * 2, D3D11_BIND_INDEX_BUFFER, ib.data());
  }

  D3D11_DEPTH_STENCIL_DESC dsd{};
  dsd.DepthEnable = TRUE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dsd.DepthFunc = D3D11_COMPARISON_GREATER;
  ComPtr<ID3D11DepthStencilState> dss; HR(g_dev->CreateDepthStencilState(&dsd, &dss));
  D3D11_RASTERIZER_DESC rd{};
  rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
  ComPtr<ID3D11RasterizerState> rs; HR(g_dev->CreateRasterizerState(&rd, &rs));
  struct SCB { M4 vp; float alphaRef, mipScale, pad[2]; };
  auto cb = makeBuf(sizeof(SCB), D3D11_BIND_CONSTANT_BUFFER, nullptr);

  const int SM = smoke ? 2048 : 4096;
  Target tg = makeTarget(SM, SM, false);
  // c0: dense near cascade, ~250 trees in a 50 m box; c1: ~850 trees in a 150 m box (DCS F1: 248 / 846 instances)
  struct Casc { const char* name; float W; int grid; };
  const Casc cascList[2] = {{"c0", 50.f, 16}, {"c1", 110.f, 29}};
  const float elevs[2] = {45.f, 65.f};
  for (auto& C : cascList) {
    std::vector<float> tr;
    Rng r(555 + C.grid);
    float sp = C.W / C.grid;
    for (int gy = 0; gy < C.grid; ++gy)
      for (int gx = 0; gx < C.grid; ++gx) {
        float x = -C.W * 0.5f + (gx + 0.5f) * sp + r.range(-0.3f, 0.3f) * sp;
        float z = -C.W * 0.5f + (gy + 0.5f) * sp + r.range(-0.3f, 0.3f) * sp;
        float fade = r.uf() < 0.85f ? 1.0f : r.range(0.05f, 1.0f);
        float t[8] = {x, 0, z, r.range(0.8f, 1.2f), r.range(0, 6.2832f), fade, 0, 0};
        tr.insert(tr.end(), t, t + 8);
      }
    int T = C.grid * C.grid;
    auto tb = makeBuf((UINT)tr.size() * 4, D3D11_BIND_SHADER_RESOURCE, tr.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 32);
    auto tsrv = srvStructured(tb.Get(), T);
    for (float el : elevs) {
      const float deg = 3.14159265f / 180.0f;
      V3 L{std::cos(el * deg) * std::sin(30 * deg), std::sin(el * deg), std::cos(el * deg) * std::cos(30 * deg)};
      V3 ctr{0, 6, 0};
      SCB c{};
      // box a bit larger than the forest so long tilted crowns stay inside
      c.vp = mul(lookAt(ctr + L * 200.f, ctr, {0, 0, 1}), orthoRev(C.W * 1.1f, C.W * 1.1f, 1.f, 400.f));
      c.alphaRef = 0.5f; c.mipScale = 0.25f;
      g_ctx->UpdateSubresource(cb.Get(), 0, nullptr, &c, 0, 0);

      auto clear = [&](size_t) {
        g_ctx->OMSetRenderTargets(0, nullptr, tg.dsv.Get());
        D3D11_VIEWPORT vp{0, 0, (float)SM, (float)SM, 0, 1};
        g_ctx->RSSetViewports(1, &vp);
        g_ctx->RSSetState(rs.Get());
        g_ctx->OMSetDepthStencilState(dss.Get(), 0);
        g_ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        g_ctx->IASetInputLayout(il.Get());
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        UINT stride = sizeof(Vtx), off = 0; ID3D11Buffer* b = vb.Get();
        g_ctx->IASetVertexBuffers(0, 1, &b, &stride, &off);
        g_ctx->VSSetShader(vs.Get(), nullptr, 0);
        g_ctx->PSSetShader(ps.Get(), nullptr, 0);
        ID3D11Buffer* cbs = cb.Get();
        g_ctx->VSSetConstantBuffers(0, 1, &cbs);
        g_ctx->PSSetConstantBuffers(0, 1, &cbs);
        ID3D11ShaderResourceView* vsr = tsrv.Get(); g_ctx->VSSetShaderResources(0, 1, &vsr);
        ID3D11ShaderResourceView* psr[2] = {leafSrv.Get(), leafSrv.Get()}; g_ctx->PSSetShaderResources(0, 2, psr);  // t0: DCS PS, t1: replica
        ID3D11SamplerState* sp_ = ss.Get(); g_ctx->PSSetSamplers(0, 1, &sp_); g_ctx->PSSetSamplers(15, 1, &sp_);
        g_ctx->ClearDepthStencilView(tg.dsv.Get(), D3D11_CLEAR_DEPTH, 0.0f, 0);
      };
      auto draw = [&](size_t i) {
        g_ctx->VSSetShader(sv[i].kind == 2 ? vsDcs.Get() : vs.Get(), nullptr, 0);
        g_ctx->PSSetShader(sv[i].kind == 1 ? psEarly.Get() : sv[i].kind == 2 ? psDcs.Get() : ps.Get(), nullptr, 0);
        g_ctx->IASetIndexBuffer(sv[i].ib.Get(), DXGI_FORMAT_R16_UINT, 0);
        g_ctx->DrawIndexedInstanced(Q * 6, T, 0, 0, 0);
      };
      // reference: the first variant of each group (replica 0, control 3, DCS PS 5)
      std::vector<uint32_t> refs[NVall];
      size_t mis[NVall] = {}, covered = 0;
      for (size_t i = 0; i < NV; ++i) {
        clear(i); draw(i);
        auto d = readback(tg.dep.Get(), tg.depStage.Get(), SM, SM);
        if (i == 0) for (auto x : d) covered += x != 0;
        if (groupBase(i) == i) refs[i] = d;
        else mis[i] = countDiff(d, refs[groupBase(i)]);
      }
      D3D11_QUERY_DATA_PIPELINE_STATISTICS st[NVall];
      for (size_t i = 0; i < NV; ++i) { clear(i); st[i] = pipeStats([&] { draw(i); }); }
      auto ms = timeRounds(NV, warm, reps, clear, draw);
      double od = covered ? (double)st[0].PSInvocations / covered : 0;
      printf("shadow %s %dx%d elev %2.0f  trees %d  covered %.1f%%  overdraw %.1f:1 |", C.name, SM, SM, el, T,
             100.0 * covered / refs[0].size(), od);
      for (size_t i = 0; i < NV; ++i) {
        size_t b = groupBase(i);
        Stats base = stats(ms[b]);
        ShadowRow row;
        row.cascade = C.name; row.elev = el; row.trees = T; row.cards = Q; row.variant = sv[i].name;
        row.st = stats(ms[i]); row.psInv = st[i].PSInvocations; row.cInv = st[i].CInvocations;
        row.psDrop = st[b].PSInvocations ? 100.0 * (1.0 - (double)st[i].PSInvocations / st[b].PSInvocations) : 0;
        row.timeSave = base.med > 0 ? 100.0 * (1.0 - row.st.med / base.med) : 0;
        row.covered = covered; row.overdraw = od; row.misDep = mis[i]; row.reps = (int)ms[i].size();
        rows.push_back(row);
        printf(" %s %.3f ms PS %.1fM (%+.1f%%)%s", sv[i].name, row.st.med, row.psInv / 1e6, -row.psDrop, mis[i] ? " DIFF" : "");
      }
      printf("\n");
      fflush(stdout);
    }
  }
}

// ================================================================ DCS's own bytecode (read-only from the local shader cache)
// DCS writes every metashader variant it compiles to Saved Games\DCS\metashaders2\*.meta2 (R28 §1). The bench reads
// the SpeedTree VS/PS from there at run time (nothing of DCS is copied into this folder) and, for the packed variants,
// patches only the instance id of the stock VS: v1.x (SV_InstanceID) -> r33.x = SV_InstanceID*K + SV_VertexID/10.
static uint32_t rd32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
static void wr32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
// MD5 block + DXBC checksum: same algorithm as DcsQvCull dxbc_container.h (DxbcChecksum).
static void md5Block(uint32_t st[4], const uint8_t* blk) {
  static const uint32_t K[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
  static const uint8_t S[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                                14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
  uint32_t m[16];
  memcpy(m, blk, 64);
  uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
  for (uint32_t i = 0; i < 64; ++i) {
    uint32_t f, g;
    if (i < 16) f = (b & c) | (~b & d), g = i;
    else if (i < 32) f = (d & b) | (~d & c), g = (5 * i + 1) & 15;
    else if (i < 48) f = b ^ c ^ d, g = (3 * i + 5) & 15;
    else f = c ^ (b | ~d), g = (7 * i) & 15;
    const uint32_t x = a + f + K[i] + m[g];
    a = d, d = c, c = b;
    b = b + ((x << S[i]) | (x >> (32 - S[i])));
  }
  st[0] += a, st[1] += b, st[2] += c, st[3] += d;
}
static void dxbcChecksum(const uint8_t* blob, size_t size, uint8_t out[16]) {
  uint32_t st[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
  const uint8_t* p = blob + 20;
  const size_t n = size - 20, full = n / 64, left = n % 64;
  for (size_t i = 0; i < full; ++i) md5Block(st, p + 64 * i);
  const uint32_t bits = (uint32_t)(n * 8), bits2 = (bits >> 2) | 1;
  uint8_t blk[64] = {};
  if (left >= 56) {
    memcpy(blk, p + 64 * full, left); blk[left] = 0x80; md5Block(st, blk);
    memset(blk, 0, 64); wr32(blk, bits); wr32(blk + 60, bits2); md5Block(st, blk);
  } else {
    wr32(blk, bits); if (left) memcpy(blk + 4, p + 64 * full, left); blk[4 + left] = 0x80; wr32(blk + 60, bits2); md5Block(st, blk);
  }
  memcpy(out, st, 16);
}
static bool readAll(const std::wstring& path, std::vector<uint8_t>& out) {
  FILE* f = _wfopen(path.c_str(), L"rb");
  if (!f) return false;
  fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
  out.resize(n > 0 ? (size_t)n : 0);
  bool ok = n > 0 && fread(out.data(), 1, out.size(), f) == out.size();
  fclose(f);
  return ok;
}
// The two DXBC containers (VS, PS) that follow the technique name `tech` in a meta2 file.
static bool blobsAfter(const std::vector<uint8_t>& f, const char* tech, std::vector<uint8_t>& vs, std::vector<uint8_t>& ps) {
  std::string key = std::string(tech) + '\0';
  auto it = std::search(f.begin(), f.end(), key.begin(), key.end());
  if (it == f.end()) return false;
  size_t pos = (size_t)(it - f.begin());
  std::vector<uint8_t>* dst[2] = {&vs, &ps};
  for (auto* d : dst) {
    const char dx[4] = {'D', 'X', 'B', 'C'};
    auto j = std::search(f.begin() + pos, f.end(), dx, dx + 4);
    if (j == f.end() || (size_t)(f.end() - j) < 32) return false;
    size_t o = (size_t)(j - f.begin());
    uint32_t sz = rd32(&f[o + 24]);
    if (sz < 32 || o + sz > f.size()) return false;
    d->assign(f.begin() + o, f.begin() + o + sz);
    pos = o + sz;
  }
  return true;
}
// meta2 key: u32 length then "metashaders/...fx|transform|DEFINES;...". Finds a file whose fx name and defines match.
static bool findMeta2(const char* fx, const std::vector<std::string>& needDefines, const wchar_t* preferred,
                      std::vector<uint8_t>& out, std::string& which) {
  wchar_t prof[MAX_PATH]; DWORD n = GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH);
  if (!n || n >= MAX_PATH) return false;
  std::wstring dir = std::wstring(prof) + L"\\Saved Games\\DCS\\metashaders2\\";
  auto matches = [&](const std::vector<uint8_t>& b) {
    const char ms[] = "metashaders/";
    auto k = std::search(b.begin(), b.end(), ms, ms + sizeof(ms) - 1);
    if (k == b.end() || k - b.begin() < 4) return false;
    size_t o = (size_t)(k - b.begin());
    uint32_t len = rd32(&b[o - 4]);
    if (o + len > b.size()) return false;
    std::string key((const char*)&b[o], len);
    size_t bar = key.find('|');
    std::string name = key.substr(0, bar);
    std::string tail = "/" + std::string(fx);
    if (name.size() < tail.size() || name.compare(name.size() - tail.size(), tail.size(), tail) != 0) return false;
    for (auto& d : needDefines) if (key.find(";" + d + "=") == std::string::npos && key.find("|" + d + "=") == std::string::npos) return false;
    return true;
  };
  if (preferred && readAll(dir + preferred, out) && matches(out)) { char b[64]; WideCharToMultiByte(CP_UTF8, 0, preferred, -1, b, 64, 0, 0); which = b; return true; }
  WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((dir + L"*.meta2").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return false;
  bool found = false;
  do {
    if (readAll(dir + fd.cFileName, out) && matches(out)) {
      char b[MAX_PATH]; WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, b, MAX_PATH, 0, 0); which = b; found = true; break;
    }
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  return found;
}

// Operand decoding (d3d11TokenizedProgramFormat), enough for vs_4_x/5_0 code.
struct Opnd { uint32_t len = 0, type = 0, dim = 0, rep0 = 0, imm0 = 0; };
static bool decodeOperand(const uint32_t* t, uint32_t n, Opnd& o, int depth = 0) {
  o = Opnd();
  if (!n || depth > 3) return false;
  const uint32_t tok = t[0];
  uint32_t p = 1;
  uint32_t ncomp = tok & 3;
  o.type = (tok >> 12) & 0xff; o.dim = (tok >> 20) & 3;
  for (bool ext = (tok >> 31) != 0; ext; ++p) { if (p >= n) return false; ext = (t[p] >> 31) != 0; }
  if (o.type == 4 || o.type == 5) {  // immediate32 / immediate64
    uint32_t c = ncomp == 1 ? 1u : ncomp == 2 ? 4u : 0u;
    if (!c) return false;
    if (o.type == 5) c *= 2;
    p += c; if (p > n) return false; o.len = p; return true;
  }
  for (uint32_t d = 0; d < o.dim; ++d) {
    const uint32_t rep = (tok >> (22 + 3 * d)) & 7;
    if (d == 0) { o.rep0 = rep; o.imm0 = p; }
    if (rep == 0 || rep == 3) p += 1;
    else if (rep == 1 || rep == 4) p += 2;
    if (rep > 4 || p > n) return false;
    if (rep >= 2) { Opnd s; if (p >= n || !decodeOperand(t + p, n - p, s, depth + 1)) return false; p += s.len; }
  }
  if (p > n) return false;
  o.len = p;
  return true;
}
static bool isDecl(uint32_t op) { return (op >= 88 && op <= 106) || (op >= 143 && op <= 162) || op == 53; }

// Stock VS -> packed VS: declares SV_VertexID (already in DCS's input signature, register 0, unused), adds one temp,
// computes r<T>.x = imad(SV_InstanceID, K, udiv(SV_VertexID, 10)) first, and replaces every read of v1 (the
// instance id) by r<T>. Nothing else changes. K = 1 gives the patch with the stock id (measures the patch's cost).
// K1p investigation modes (2026-12-03): what part of the patch makes K1p faster than stock K1?
enum PatchMode {
  PM_VIDDIV = 0,  // the lever: decl vid; r = imad(iid, K, udiv(vid, 10)); reads of iid -> r
  PM_DECL,        // decl vid + signature mark only; no code, no replacement
  PM_MOV,         // r = mov iid; reads of iid -> r; no vid
  PM_MOVDECL,     // PM_MOV + decl vid (declared, never read)
  PM_SHR31,       // decl vid; r = iadd(iid, ushr(vid, 31)) (= iid); reads -> r; no udiv
};
static bool patchInstanceIdEx(const std::vector<uint8_t>& in, PatchMode mode, uint32_t K, std::vector<uint8_t>& out, std::string& why);
static bool patchInstanceId(const std::vector<uint8_t>& in, uint32_t K, std::vector<uint8_t>& out, std::string& why) {
  return patchInstanceIdEx(in, PM_VIDDIV, K, out, why);
}
static bool patchInstanceIdEx(const std::vector<uint8_t>& in, PatchMode mode, uint32_t K, std::vector<uint8_t>& out, std::string& why) {
  const bool declVid = mode != PM_MOV, replace = mode != PM_DECL;
  if (in.size() < 32 || memcmp(in.data(), "DXBC", 4)) { why = "not DXBC"; return false; }
  uint32_t nch = rd32(&in[28]);
  struct Ch { uint32_t fcc; std::vector<uint8_t> d; };
  std::vector<Ch> ch;
  for (uint32_t i = 0; i < nch; ++i) {
    uint32_t o = rd32(&in[32 + 4 * i]);
    if (o + 8 > in.size()) { why = "chunk"; return false; }
    uint32_t sz = rd32(&in[o + 4]);
    if (o + 8 + (size_t)sz > in.size()) { why = "chunk size"; return false; }
    ch.push_back({rd32(&in[o]), std::vector<uint8_t>(in.begin() + o + 8, in.begin() + o + 8 + sz)});
  }
  const uint32_t SHDR = 'S' | 'H' << 8 | 'D' << 16 | 'R' << 24, SHEX = 'S' | 'H' << 8 | 'E' << 16 | 'X' << 24,
                 ISGN = 'I' | 'S' << 8 | 'G' << 16 | 'N' << 24;
  Ch* sh = nullptr;
  for (auto& c : ch) if (c.fcc == SHDR || c.fcc == SHEX) sh = &c;
  if (!sh || sh->d.size() < 8) { why = "no SHDR"; return false; }
  std::vector<uint32_t> t(sh->d.size() / 4);
  memcpy(t.data(), sh->d.data(), t.size() * 4);
  if (((t[0] >> 16) & 0xffff) != 1) { why = "not a vertex shader"; return false; }
  if (t[1] > t.size()) { why = "length"; return false; }
  t.resize(t[1]);
  size_t pos = 2, tempsPos = 0, sgvEnd = 0, firstCode = 0;
  uint32_t temps = 0;
  std::vector<uint32_t> vidDecl;
  while (pos < t.size()) {
    uint32_t op = t[pos] & 0x7ff;
    uint32_t L = op == 53 ? t[pos + 1] : (t[pos] >> 24) & 0x7f;
    if (!L || pos + L > t.size()) { why = "tokens"; return false; }
    if (!isDecl(op)) { firstCode = pos; break; }
    if (op == 104) { tempsPos = pos; temps = t[pos + 1]; }
    if (op == 96 && L == 4 && ((t[pos + 1] >> 12) & 0xff) == 1 && t[pos + 2] == 1 && t[pos + 3] == 8) {  // dcl_input_sgv v1.x, instance_id
      vidDecl.assign(t.begin() + pos, t.begin() + pos + 4);
      vidDecl[2] = 0; vidDecl[3] = 6;  // v0.x, vertex_id
      sgvEnd = pos + 4;
    }
    pos += L;
  }
  if (!firstCode || !tempsPos || !sgvEnd) { why = "declarations"; return false; }
  int repl = 0;
  for (pos = replace ? firstCode : t.size(); pos < t.size();) {
    uint32_t op = t[pos] & 0x7ff;
    uint32_t L = op == 53 ? t[pos + 1] : (t[pos] >> 24) & 0x7f;
    if (!L || pos + L > t.size()) { why = "tokens"; return false; }
    if (op != 53) {
      uint32_t p = 1;
      for (bool ext = (t[pos] >> 31) != 0; ext; ++p) ext = (t[pos + p] >> 31) != 0;
      while (p < L) {
        Opnd o;
        if (!decodeOperand(&t[pos + p], L - p, o)) { char b[64]; snprintf(b, sizeof b, "operand of opcode %u", op); why = b; return false; }
        if (o.type == 1 && o.dim == 1 && o.rep0 == 0 && t[pos + p + o.imm0] == 1) {
          t[pos + p] &= ~(0xffu << 12);       // input -> temp
          t[pos + p + o.imm0] = temps;         // v1 -> r<temps>
          ++repl;
        }
        p += o.len;
      }
    }
    pos += L;
  }
  if (replace && !repl) { why = "SV_InstanceID never read"; return false; }
  if (replace) t[tempsPos + 1] = temps + 1;
  const uint32_t dstX = 0x00100012, srcV0x = 0x0010100A, srcV1x = 0x0010100A, srcTx = 0x0010000A, imm1 = 0x4001;
  std::vector<uint32_t> code;
  if (mode == PM_VIDDIV)
    code = {78u | (8u << 24), dstX, temps, 0x0000D000u, srcV0x, 0, imm1, 10,            // udiv r.x, null, v0.x, 10
            35u | (9u << 24), dstX, temps, srcV1x, 1, imm1, K, srcTx, temps};           // imad r.x, v1.x, K, r.x
  else if (mode == PM_MOV || mode == PM_MOVDECL)
    code = {54u | (5u << 24), dstX, temps, srcV1x, 1};                                  // mov r.x, v1.x
  else if (mode == PM_SHR31)
    code = {85u | (7u << 24), dstX, temps, srcV0x, 0, imm1, 31,                         // ushr r.x, v0.x, l(31)
            30u | (7u << 24), dstX, temps, srcV1x, 1, srcTx, temps};                    // iadd r.x, v1.x, r.x
  std::vector<uint32_t> nt;
  nt.insert(nt.end(), t.begin(), t.begin() + sgvEnd);
  if (declVid) nt.insert(nt.end(), vidDecl.begin(), vidDecl.end());
  nt.insert(nt.end(), t.begin() + sgvEnd, t.begin() + firstCode);
  nt.insert(nt.end(), code.begin(), code.end());
  nt.insert(nt.end(), t.begin() + firstCode, t.end());
  nt[1] = (uint32_t)nt.size();
  sh->d.resize(nt.size() * 4);
  memcpy(sh->d.data(), nt.data(), sh->d.size());
  for (auto& c : ch)  // input signature: mark SV_VertexID (system value 6) as read
    if (declVid && c.fcc == ISGN && c.d.size() >= 8) {
      uint32_t ne = rd32(&c.d[0]);
      for (uint32_t e = 0; e < ne && 8 + 24 * (e + 1) <= c.d.size(); ++e)
        if (rd32(&c.d[8 + 24 * e + 8]) == 6) c.d[8 + 24 * e + 21] = 1;
    }
  size_t size = 32 + 4 * ch.size();
  for (auto& c : ch) size += 8 + ((c.d.size() + 3) & ~size_t{3});
  out.assign(size, 0);
  memcpy(out.data(), "DXBC", 4);
  wr32(&out[20], 1); wr32(&out[24], (uint32_t)size); wr32(&out[28], (uint32_t)ch.size());
  size_t o = 32 + 4 * ch.size();
  for (size_t i = 0; i < ch.size(); ++i) {
    size_t padded = (ch[i].d.size() + 3) & ~size_t{3};
    wr32(&out[32 + 4 * i], (uint32_t)o); wr32(&out[o], ch[i].fcc); wr32(&out[o + 4], (uint32_t)padded);
    memcpy(&out[o + 8], ch[i].d.data(), ch[i].d.size());
    o += 8 + padded;
  }
  dxbcChecksum(out.data(), out.size(), &out[4]);
  why = "ok (" + std::to_string(repl) + " reads of SV_InstanceID replaced)";
  return true;
}

// Leaf / silhouette alpha texture (RGBA8, full mip chain, box filtered); ~half of the texels opaque.
static ComPtr<ID3D11ShaderResourceView> makeLeafTexture(uint64_t seed, int count) {
  const int TS = 256, mips = 9;
  std::vector<std::vector<uint32_t>> lv(mips);
  std::vector<float> a((size_t)TS * TS, 0.f);
  Rng r(seed);
  for (int k = 0; k < count; ++k) {
    float cx = r.range(0, TS), cy = r.range(0, TS), rx = r.range(14, 30), ry = r.range(6, 13), an = r.range(0, 3.14159f);
    float s = std::sin(an), c = std::cos(an);
    for (int y = 0; y < TS; ++y)
      for (int x = 0; x < TS; ++x) {
        float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
        float u = (dx * c + dy * s) / rx, v = (-dx * s + dy * c) / ry;
        if (u * u + v * v < 1) a[(size_t)y * TS + x] = 1;
      }
  }
  std::vector<float> cur = a;
  int w = TS;
  for (int m = 0; m < mips; ++m) {
    lv[m].resize((size_t)w * w);
    for (size_t i = 0; i < lv[m].size(); ++i) lv[m][i] = 0x00808080u | ((uint32_t)std::lround(cur[i] * 255) << 24);
    if (w == 1) break;
    int nw = w / 2;
    std::vector<float> nx((size_t)nw * nw);
    for (int y = 0; y < nw; ++y)
      for (int x = 0; x < nw; ++x)
        nx[(size_t)y * nw + x] = 0.25f * (cur[(size_t)(2 * y) * w + 2 * x] + cur[(size_t)(2 * y) * w + 2 * x + 1] +
                                          cur[(size_t)(2 * y + 1) * w + 2 * x] + cur[(size_t)(2 * y + 1) * w + 2 * x + 1]);
    cur.swap(nx); w = nw;
  }
  D3D11_TEXTURE2D_DESC td{};
  td.Width = TS; td.Height = TS; td.MipLevels = mips; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA sd[mips];
  for (int m = 0; m < mips; ++m) { sd[m].pSysMem = lv[m].data(); sd[m].SysMemPitch = (UINT)(std::max(1, TS >> m) * 4); sd[m].SysMemSlicePitch = 0; }
  ComPtr<ID3D11Texture2D> tex; HR(g_dev->CreateTexture2D(&td, sd, &tex));
  ComPtr<ID3D11ShaderResourceView> srv; HR(g_dev->CreateShaderResourceView(tex.Get(), nullptr, &srv));
  return srv;
}

// ================================================================ suite "dcs": packed billboards with DCS's own shaders
struct DcsRow {
  std::string view; int w, h; uint32_t N; std::string variant; int K; uint32_t drawInst;
  Stats st; double saving; UINT64 vsInv, psInv, cPrim; size_t mis; int reps; double coveredPct;
};
struct DcsInfo { bool ok = false; std::string source, vsPatch, why; };

#pragma pack(push, 1)
struct DVtx { float p[3]; float n[3]; int32_t flags; float uv[2]; float lp[4]; float type; float tan[3]; int32_t obj; };
#pragma pack(pop)
static_assert(sizeof(DVtx) == 72, "DCS billboard vertex is 72 bytes (cap_draws.csv vb_stride)");

static const char* kDcsAuxHlsl = R"(
float4 VSFull(uint vid : SV_VertexID) : SV_Position {
  float2 p = float2((vid & 1u) ? 3.0 : -1.0, (vid & 2u) ? -3.0 : 1.0);
  return float4(p, 0.0, 1.0);
}
)";

// K1p investigation rows (suite "k1p")
struct K1pRow {
  std::string view, variant; uint32_t N; Stats inter, iso; D3D11_QUERY_DATA_PIPELINE_STATISTICS ps; size_t mis; bool checked;
};
static std::vector<K1pRow> g_k1p;
static int g_objMode = 0;
static int g_alignMode = 0, g_alignStep = 4;  // 5 = k1ppin
static bool g_setupOnly = false;  // --setup-only: build every row, draw the byte compare, stop before any timing
static const char* kPinProbeHlsl = R"(
struct VI { float3 a : TEXCOORD0; float3 b : TEXCOORD1; int c : TEXCOORD2; float2 d : TEXCOORD3; float4 e : TEXCOORD4; float f : TEXCOORD5; float3 g : TEXCOORD6; int h : TEXCOORD7; };
float4 VSPin(VI v, uint iid : SV_InstanceID) : SV_Position {
  float s = v.a.x + v.b.y + (float)v.c + v.d.x + v.e.w + v.f + v.g.z + (float)v.h + (float)(iid & 1u) * 1e-30;
  return float4(s * 1e-30, 0.0, 0.5, 1.0);
}
)";  // suite k1palign  // suite k1pobj: 1 = S,P alternating creation, 2 = 16 S then 16 P, 3 = alternating + filler objects
static std::string g_k1pAsm;  // where the disassemblies were written

static void runDcs(bool smoke, int warm, int reps, std::vector<DcsRow>& rows, DcsInfo& info, std::string& log, bool k1pMode = false,
                   const std::string& outDir = ".") {
  std::vector<uint8_t> meta, vsStock, psStock;
  std::string which;
  if (!findMeta2("speedtree5.1.fx", {"USE_3D_AO", "USE_PALETTE"}, L"9cff895a16104e4cf1c59011cbb40687.meta2", meta, which)) {
    info.why = "metashaders2 di DCS non trovato (speedtree5.1.fx con USE_3D_AO+USE_PALETTE)"; return;
  }
  if (!blobsAfter(meta, "FinalColor_Technique_EnableMotionVectorsStatic", vsStock, psStock)) {
    info.why = "tecnica FinalColor_Technique_EnableMotionVectorsStatic non trovata in " + which; return;
  }
  info.source = which + " (speedtree5.1.fx, FinalColor_Technique_EnableMotionVectorsStatic)";
  // sanity: a VS with 12 outputs and a PS with 6 targets
  {
    ComPtr<ID3D11ShaderReflection> rv, rp;
    if (FAILED(D3DReflect(vsStock.data(), vsStock.size(), IID_PPV_ARGS(&rv))) || FAILED(D3DReflect(psStock.data(), psStock.size(), IID_PPV_ARGS(&rp)))) { info.why = "reflection"; return; }
    D3D11_SHADER_DESC dv, dp; rv->GetDesc(&dv); rp->GetDesc(&dp);
    if (D3D11_SHVER_GET_TYPE(dv.Version) != D3D11_SHVER_VERTEX_SHADER || D3D11_SHVER_GET_TYPE(dp.Version) != D3D11_SHVER_PIXEL_SHADER ||
        dv.OutputParameters != 12 || dp.OutputParameters != 6) {
      char b[160]; snprintf(b, sizeof b, "shader inattesi: VS out %u, PS out %u", dv.OutputParameters, dp.OutputParameters); info.why = b; return;
    }
  }
  const int Ks[] = {1, 2, 3, 4, 8, 12, 16};
  struct V { std::string name; int K; bool patched, deg; ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11Buffer> vb, ib, args; bool scissor0 = false;
             UINT ibOff = 0, vbOff = 0, argOff = 0, stride = 72; bool probe = false; };
  std::vector<V> vars;
  ComPtr<ID3D11VertexShader> vsS;
  HR(g_dev->CreateVertexShader(vsStock.data(), vsStock.size(), nullptr, &vsS));
  vars.push_back({"K1", 1, false, false, vsS});
  if (k1pMode && g_alignMode == 5) {
    // k1ppin: 64 VBs, each with the real VS (even rows) and the probe (odd rows, empty scissor, no PS)
    vars.clear();
    ComPtr<ID3DBlob> pb = compile(kPinProbeHlsl, "VSPin", "vs_5_0");
    ComPtr<ID3D11VertexShader> vsP;
    HR(g_dev->CreateVertexShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &vsP));
    for (int i = 0; i < 64; ++i) {
      char nm[16];
      snprintf(nm, sizeof nm, "vb%02d", i);
      vars.push_back({nm, 1, false, false, vsS});
      V p{std::string(nm) + "_p", 1, false, false, vsP};
      p.scissor0 = true, p.probe = true;
      vars.push_back(p);
    }
  } else if (k1pMode && g_alignMode == 4) {
    vars.clear();
    for (UINT s : {72u, 256u}) for (int K : {1, 2, 4, 8, 16}) {
      ComPtr<ID3D11VertexShader> vk = vsS;
      if (K > 1) { std::vector<uint8_t> pb; std::string why; if (!patchInstanceIdEx(vsStock, PM_VIDDIV, (uint32_t)K, pb, why)) { info.why = why; return; }
                   HR(g_dev->CreateVertexShader(pb.data(), pb.size(), nullptr, &vk)); }
      for (UINT o : {0u, 512u}) {
        if (s == 256 && o) continue;
        V v{"K" + std::to_string(K) + "_s" + std::to_string(s) + "@" + std::to_string(o), K, K > 1, false, vk}; v.stride = s; v.vbOff = o; vars.push_back(v);
      }
    }
  } else if (k1pMode && g_alignMode == 3) {
    vars.clear();
    const UINT S[] = {72, 128, 256, 512, 1024, 2048};
    for (UINT s : S) for (UINT o = 0; o < 1024; o += 256) {
      V v{"s" + std::to_string(s) + "@" + std::to_string(o), 1, false, false, vsS}; v.stride = s; v.vbOff = o; vars.push_back(v);
    }
  } else if (k1pMode && g_alignMode) {
    // alignment sweep, stock VS only: IB / VB / args at byte offsets 0..252 (step g_alignStep) inside 4 KB-aligned regions
    vars.clear();
    for (int kind = g_alignMode == 2 ? 1 : 0; kind < 3; ++kind)
      for (UINT o = 0; o < (g_alignMode == 2 ? 32768u : 256u); o += g_alignStep) {
        if (g_alignMode == 2 && kind != 1) break;
        if (kind && !o && g_alignMode != 2) continue;  // "ib@0" doubles as the base for vb / args
        V v{(kind == 0 ? "ib@" : kind == 1 ? "vb@" : "arg@") + std::to_string(o), 1, false, false, vsS};
        (kind == 0 ? v.ibOff : kind == 1 ? v.vbOff : v.argOff) = o;
        vars.push_back(v);
      }
  } else if (k1pMode && g_objMode) {
    // per-object test: many VS objects from identical bytecode; creation order controlled by g_objMode
    std::vector<uint8_t> pb; std::string why;
    if (!patchInstanceIdEx(vsStock, PM_VIDDIV, 1, pb, why)) { info.why = why; return; }
    const int M = 16;
    std::vector<std::pair<std::string, const std::vector<uint8_t>*>> plan;
    if (g_objMode == 1) for (int i = 0; i < M; ++i) { plan.push_back({"S" + std::to_string(i), &vsStock}); plan.push_back({"P" + std::to_string(i), &pb}); }
    else { for (int i = 0; i < M; ++i) plan.push_back({"S" + std::to_string(i), &vsStock}); for (int i = 0; i < M; ++i) plan.push_back({"P" + std::to_string(i), &pb}); }
    // filler objects of other bytecode between creations (mode 3): a small compiled VS
    ComPtr<ID3DBlob> filler = g_objMode == 3 ? compile(kDcsAuxHlsl, "VSFull", "vs_5_0") : nullptr;
    std::vector<ComPtr<ID3D11VertexShader>> keep;
    vars.clear();
    for (auto& p : plan) {
      ComPtr<ID3D11VertexShader> v;
      HR(g_dev->CreateVertexShader(p.second->data(), p.second->size(), nullptr, &v));
      vars.push_back({p.first, 1, p.second != &vsStock, false, v});
      if (filler) { ComPtr<ID3D11VertexShader> f; HR(g_dev->CreateVertexShader(filler->GetBufferPointer(), filler->GetBufferSize(), nullptr, &f)); keep.push_back(f); }
    }
    vars.insert(vars.begin(), vars[0]); vars[0].name = "K1";  // index 0 = reference for the byte compare (= S0)
    static std::vector<ComPtr<ID3D11VertexShader>> s_keep; s_keep = keep;
  } else if (k1pMode) {
    auto mk =[&](PatchMode m, uint32_t K, const char* name) -> ComPtr<ID3D11VertexShader> {
      std::vector<uint8_t> pb; std::string why;
      if (!patchInstanceIdEx(vsStock, m, K, pb, why)) { fprintf(stderr, "patch %s: %s\n", name, why.c_str()); exit(5); }
      ComPtr<ID3DBlob> dis;
      if (SUCCEEDED(D3DDisassemble(pb.data(), pb.size(), 0, nullptr, &dis))) {
        FILE* f = fopen((outDir + "\\vs_" + name + ".asm").c_str(), "wb");
        if (f) { fwrite(dis->GetBufferPointer(), 1, dis->GetBufferSize(), f); fclose(f); }
      }
      ComPtr<ID3D11VertexShader> v;
      if (FAILED(g_dev->CreateVertexShader(pb.data(), pb.size(), nullptr, &v))) { fprintf(stderr, "CreateVertexShader %s failed\n", name); exit(5); }
      return v;
    };
    {
      ComPtr<ID3DBlob> dis;
      if (SUCCEEDED(D3DDisassemble(vsStock.data(), vsStock.size(), 0, nullptr, &dis))) {
        FILE* f = fopen((outDir + "\\vs_K1.asm").c_str(), "wb");
        if (f) { fwrite(dis->GetBufferPointer(), 1, dis->GetBufferSize(), f); fclose(f); }
      }
    }
    auto k1p = mk(PM_VIDDIV, 1, "K1p");
    vars.push_back({"K1p", 1, true, false, k1p});
    ComPtr<ID3D11VertexShader> vsS2; HR(g_dev->CreateVertexShader(vsStock.data(), vsStock.size(), nullptr, &vsS2));
    vars.push_back({"K1b", 1, false, false, vsS2});                        // stock, second object created later
    vars.push_back({"DECL", 1, true, false, mk(PM_DECL, 1, "DECL")});
    vars.push_back({"MOV", 1, true, false, mk(PM_MOV, 1, "MOV")});
    vars.push_back({"MOVDECL", 1, true, false, mk(PM_MOVDECL, 1, "MOVDECL")});
    vars.push_back({"SHR31", 1, true, false, mk(PM_SHR31, 1, "SHR31")});
    vars.push_back({"K1p2", 1, true, false, mk(PM_VIDDIV, 1, "K1p2")});  // second K1p object
    vars.push_back({"K2", 2, true, false, mk(PM_VIDDIV, 2, "K2")});
    vars.push_back({"K16", 16, true, false, mk(PM_VIDDIV, 16, "K16")});
    vars.push_back({"DEG", 1, false, true, vsS});
    vars.push_back({"DEGp", 1, true, true, k1p});
    { V v{"K1_sc0", 1, false, false, vsS}; v.scissor0 = true; vars.push_back(v); }
    { V v{"K1p_sc0", 1, true, false, k1p}; v.scissor0 = true; vars.push_back(v); }
  }
  for (int K : (k1pMode ? std::vector<int>{} : std::vector<int>(Ks, Ks + 7))) {
    std::vector<uint8_t> pb; std::string why;
    if (!patchInstanceId(vsStock, (uint32_t)K, pb, why)) { info.why = "patch VS: " + why; return; }
    if (K == 12) {  // check the patch in the disassembly once
      ComPtr<ID3DBlob> dis;
      if (SUCCEEDED(D3DDisassemble(pb.data(), pb.size(), 0, nullptr, &dis))) {
        std::string s((const char*)dis->GetBufferPointer(), dis->GetBufferSize());
        bool okv = s.find("vertex_id") != std::string::npos,
             oki = s.find("udiv") != std::string::npos && s.find(", v1.x, l(12),") != std::string::npos;
        info.vsPatch = why + (okv && oki ? ", disassembly ok (dcl vertex_id, imad ... l(12))" : ", DISASSEMBLY CHECK FAILED");
        if (!(okv && oki)) { info.why = "patch non verificato nel disassemblato"; return; }
      }
    }
    ComPtr<ID3D11VertexShader> v;
    if (FAILED(g_dev->CreateVertexShader(pb.data(), pb.size(), nullptr, &v))) { info.why = "CreateVertexShader rifiuta il VS patchato (K" + std::to_string(K) + ")"; return; }
    vars.push_back({K == 1 ? "K1p" : "K" + std::to_string(K), K, true, false, v});
  }
  if (!k1pMode) vars.push_back({"DEG", 1, false, true, vsS});
  ComPtr<ID3D11PixelShader> psS;
  HR(g_dev->CreatePixelShader(psStock.data(), psStock.size(), nullptr, &psS));

  // input layout: 8 attributes, 72 bytes (cap_draws.csv: vb_stride 72, vb_bytes 720 = 10 vertices)
  D3D11_INPUT_ELEMENT_DESC ied[8] = {
      {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 2, DXGI_FORMAT_R32_SINT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 3, DXGI_FORMAT_R32G32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 4, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 5, DXGI_FORMAT_R32_FLOAT, 0, 52, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 6, DXGI_FORMAT_R32G32B32_FLOAT, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 7, DXGI_FORMAT_R32_SINT, 0, 68, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  ComPtr<ID3D11InputLayout> il;
  HR(g_dev->CreateInputLayout(ied, 8, vsStock.data(), vsStock.size(), &il));

  // billboard mesh, the real index pattern (cap_ib of the 18-index draws): 0,1,2 0,2,3 3,2,4 3,4,5 6,7,8 8,9,6.
  // Vertices 0-5: camera-facing card (geometryType 4: x across, z height); 6-9: the top-down card (type 5).
  static const uint32_t kIdx[18] = {0, 1, 2, 0, 2, 3, 3, 2, 4, 3, 4, 5, 6, 7, 8, 8, 9, 6};
  DVtx bv[10] = {};
  const float H = 18.f, W = 6.f;
  float vp4[6][3] = {{-W, 0, 0}, {-W, 0, H}, {0, 0, H}, {0, 0, 0}, {W, 0, H}, {W, 0, 0}};
  float uv4[6][2] = {{0, 1}, {0, 0}, {0.5f, 0}, {0.5f, 1}, {1, 0}, {1, 1}};
  for (int i = 0; i < 6; ++i) {
    DVtx& v = bv[i];
    memcpy(v.p, vp4[i], 12); v.n[2] = -1; v.uv[0] = uv4[i][0]; v.uv[1] = uv4[i][1]; v.type = 4; v.tan[0] = 1;
  }
  float vp5[4][3] = {{-W, H * 0.5f, -W}, {-W, H * 0.5f, W}, {W, H * 0.5f, W}, {W, H * 0.5f, -W}};
  for (int i = 0; i < 4; ++i) {
    DVtx& v = bv[6 + i];
    memcpy(v.p, vp5[i], 12); v.n[1] = 1; v.uv[0] = (i >> 1) ? 1.f : 0.f; v.uv[1] = (i == 1 || i == 2) ? 0.f : 1.f; v.type = 5; v.tan[0] = 1;
  }
  ComPtr<ID3D11Buffer> argBig;
  if (g_alignMode && g_alignMode != 5) {
    const size_t R = g_alignMode >= 2 ? 49152 : 4096, nv = vars.size();
    std::vector<uint8_t> ibd(nv * R, 0), vbd(nv * R, 0);
    for (size_t i = 0; i < nv; ++i) {
      V& v = vars[i];
      v.ibOff += (UINT)(i * R); v.vbOff += (UINT)(i * R); v.argOff += (UINT)(i * R);
      for (int c = 0; c < v.K; ++c) for (int j = 0; j < 18; ++j) { uint32_t x = kIdx[j] + 10u * c; memcpy(&ibd[v.ibOff + 4 * (18 * c + j)], &x, 4); }
      for (int k = 0; k < 10 * v.K; ++k) memcpy(&vbd[v.vbOff + k * v.stride], &bv[k % 10], sizeof(DVtx));
    }
    auto ibB = makeBuf((UINT)ibd.size(), D3D11_BIND_INDEX_BUFFER, ibd.data());
    auto vbB = makeBuf((UINT)vbd.size(), D3D11_BIND_VERTEX_BUFFER, vbd.data());
    std::vector<uint8_t> z(nv * R, 0);
    argBig = makeBuf((UINT)z.size(), 0, z.data(), D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
    for (auto& v : vars) { v.ib = ibB; v.vb = vbB; v.args = argBig; }
  }
  for (size_t vi = 0; vi < vars.size(); ++vi) {
    V& v = vars[vi];
    if (g_alignMode && g_alignMode != 5) break;
    if (v.probe) {  // k1ppin: the probe row uses the previous row's buffers
      v.vb = vars[vi - 1].vb, v.ib = vars[vi - 1].ib, v.args = vars[vi - 1].args;
      continue;
    }
    std::vector<DVtx> vb; std::vector<uint32_t> ib;
    for (int k = 0; k < v.K; ++k) {
      for (auto& x : bv) vb.push_back(x);
      for (auto i : kIdx) ib.push_back(v.deg ? 0u : i + 10u * k);
    }
    if (g_alignMode == 5) {  // DCS's billboard VBs are IMMUTABLE
      D3D11_BUFFER_DESC d{};
      d.ByteWidth = (UINT)(vb.size() * sizeof(DVtx)); d.Usage = D3D11_USAGE_IMMUTABLE; d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
      D3D11_SUBRESOURCE_DATA sd{vb.data(), 0, 0};
      HR(g_dev->CreateBuffer(&d, &sd, &v.vb));
    } else
      v.vb = makeBuf((UINT)(vb.size() * sizeof(DVtx)), D3D11_BIND_VERTEX_BUFFER, vb.data());
    v.ib = makeBuf((UINT)(ib.size() * 4), D3D11_BIND_INDEX_BUFFER, ib.data());
    uint32_t a[5] = {};
    v.args = makeBuf(20, 0, a, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
  }

  // views and instance counts: capture c_f1 (F-4E on the ramp, Germany), 18-index billboard instances per G-buffer call
  struct View { const char* name; int w, h; float fovY; uint32_t N; };
  const View views[2] = {{"periferia 624x616", 624, 616, 100.f, 355629}, {"fovea 1132x1120", 1132, 1120, 40.f, 133766}};
  // distance of the billboard instances from the eye, chain dump c_f1 cap0_v0 (buckets 19475+19507), percentiles
  const double dq[10] = {0, 0.01, 0.05, 0.10, 0.25, 0.50, 0.75, 0.90, 0.99, 1.0};
  const double dv[10] = {1900, 1952, 3015, 4094, 6058, 8425, 10352, 11656, 12827, 13000};
  auto distAt = [&](double u) { for (int i = 1; i < 10; ++i) if (u <= dq[i]) return dv[i - 1] + (dv[i] - dv[i - 1]) * (u - dq[i - 1]) / (dq[i] - dq[i - 1]); return dv[9]; };

  // common resources
  auto leaf = makeLeafTexture(4242, 46), nrm = makeLeafTexture(777, 30);
  ComPtr<ID3D11ShaderResourceView> tex3d, pal, base;
  {
    std::vector<uint32_t> d(8 * 8 * 8); Rng r(5); for (auto& x : d) x = (uint32_t)r.next() | 0xff000000u;
    D3D11_TEXTURE3D_DESC t{}; t.Width = t.Height = t.Depth = 8; t.MipLevels = 1; t.Format = DXGI_FORMAT_R8G8B8A8_UNORM; t.Usage = D3D11_USAGE_IMMUTABLE; t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA s{d.data(), 8 * 4, 8 * 8 * 4}; ComPtr<ID3D11Texture3D> x; HR(g_dev->CreateTexture3D(&t, &s, &x)); HR(g_dev->CreateShaderResourceView(x.Get(), nullptr, &tex3d));
  }
  auto tex2d = [&](int w, int h, uint64_t seed) {
    std::vector<uint32_t> d((size_t)w * h); Rng r(seed); for (auto& x : d) x = (uint32_t)r.next() | 0xff000000u;
    D3D11_TEXTURE2D_DESC t{}; t.Width = w; t.Height = h; t.MipLevels = 1; t.ArraySize = 1; t.Format = DXGI_FORMAT_R8G8B8A8_UNORM; t.SampleDesc.Count = 1; t.Usage = D3D11_USAGE_IMMUTABLE; t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA s{d.data(), (UINT)w * 4, 0}; ComPtr<ID3D11Texture2D> x; HR(g_dev->CreateTexture2D(&t, &s, &x));
    ComPtr<ID3D11ShaderResourceView> v; HR(g_dev->CreateShaderResourceView(x.Get(), nullptr, &v)); return v;
  };
  pal = tex2d(16, 16, 6); base = tex2d(64, 4, 7);
  D3D11_SAMPLER_DESC smp{};
  smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
  smp.MaxLOD = D3D11_FLOAT32_MAX; smp.ComparisonFunc = D3D11_COMPARISON_NEVER;
  ComPtr<ID3D11SamplerState> ss; HR(g_dev->CreateSamplerState(&smp, &ss));
  // per-object table (t1, stride 1536): rows 0-2 AO transform, @384 (fade 0 = none, -, 1/gamma 1), @464.z atlas cells (int 8)
  std::vector<float> obj(384 * 4, 0.f);
  for (int o = 0; o < 4; ++o) {
    float* b = &obj[(size_t)o * 384];
    b[0] = 0.05f; b[3] = 0.5f; b[5] = 0.05f; b[7] = 0.5f; b[10] = 0.05f; b[11] = 0.5f;
    b[96] = 0; b[97] = 0; b[98] = 1;
    int32_t cells = 8; memcpy(&b[118], &cells, 4);
  }
  auto objBuf = makeBuf((UINT)obj.size() * 4, D3D11_BIND_SHADER_RESOURCE, obj.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 1536);
  auto objSrv = srvStructured(objBuf.Get(), 4);
  std::vector<float> atlas(16 * 4);
  for (int k = 0; k < 16; ++k) { atlas[k * 4] = (k % 8) / 8.f; atlas[k * 4 + 1] = 0; atlas[k * 4 + 2] = 1 / 8.f; atlas[k * 4 + 3] = 1; }
  auto atlasBuf = makeBuf((UINT)atlas.size() * 4, D3D11_BIND_SHADER_RESOURCE, atlas.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
  auto atlasSrv = srvStructured(atlasBuf.Get(), 16);
  std::vector<float> t8(8 * 8, 0.f);
  auto t8Buf = makeBuf((UINT)t8.size() * 4, D3D11_BIND_SHADER_RESOURCE, t8.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 32);
  auto t8Srv = srvStructured(t8Buf.Get(), 8);
  uint32_t zero4[4] = {0, 0, 0, 0};
  auto offBuf = makeBuf(16, D3D11_BIND_SHADER_RESOURCE, zero4);
  auto offSrv = srvTyped(offBuf.Get(), DXGI_FORMAT_R32_UINT, 1);
  auto cntBuf = makeBuf(16, D3D11_BIND_SHADER_RESOURCE, nullptr);
  auto cntSrv = srvTyped(cntBuf.Get(), DXGI_FORMAT_R32_UINT, 1);
  auto cb0 = makeBuf(33 * 16, D3D11_BIND_CONSTANT_BUFFER, nullptr);
  auto cb10 = makeBuf(60 * 16, D3D11_BIND_CONSTANT_BUFFER, nullptr);
  auto cb11 = makeBuf(120 * 16, D3D11_BIND_CONSTANT_BUFFER, nullptr);
  auto cb6 = makeBuf(8 * 16, D3D11_BIND_CONSTANT_BUFFER, nullptr);
  auto cb7 = makeBuf(107 * 16 + 16, D3D11_BIND_CONSTANT_BUFFER, nullptr);
  {
    std::vector<float> c0(33 * 4, 0.f); g_ctx->UpdateSubresource(cb0.Get(), 0, nullptr, c0.data(), 0, 0);  // [31].z bucket 0, [32].x 0
    std::vector<float> c6(8 * 4, 0.f); c6[7 * 4 + 1] = 1; g_ctx->UpdateSubresource(cb6.Get(), 0, nullptr, c6.data(), 0, 0);
  }
  // depth: R32G8X24 reverse-Z infinite, GREATER_EQUAL + write, 1 sample (R51/R68, R38R1)
  D3D11_DEPTH_STENCIL_DESC dsd{};
  dsd.DepthEnable = TRUE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dsd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
  ComPtr<ID3D11DepthStencilState> dss; HR(g_dev->CreateDepthStencilState(&dsd, &dss));
  D3D11_RASTERIZER_DESC rd{};
  rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;  // DOUBLESIDED variant
  ComPtr<ID3D11RasterizerState> rs; HR(g_dev->CreateRasterizerState(&rd, &rs));
  rd.ScissorEnable = TRUE;  // with an empty scissor rect: VS + setup only, no pixels
  ComPtr<ID3D11RasterizerState> rsSc; HR(g_dev->CreateRasterizerState(&rd, &rsSc));
  const DXGI_FORMAT rtFmt[6] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM,
                                DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16G16_UNORM, DXGI_FORMAT_R16G16_FLOAT};
  (void)kDcsAuxHlsl;

  for (const View& Vw : views) {
    if (g_alignMode == 5 && &Vw != &views[0]) continue;  // k1ppin: periphery only
    const uint32_t N = smoke ? std::min<uint32_t>(Vw.N, 120000) : Vw.N;
    // render targets
    ComPtr<ID3D11Texture2D> rt[6], rtS[6], dep, depS;
    ComPtr<ID3D11RenderTargetView> rtv[6];
    for (int i = 0; i < 6; ++i) {
      D3D11_TEXTURE2D_DESC d{}; d.Width = Vw.w; d.Height = Vw.h; d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1;
      d.Format = rtFmt[i]; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET;
      HR(g_dev->CreateTexture2D(&d, nullptr, &rt[i])); HR(g_dev->CreateRenderTargetView(rt[i].Get(), nullptr, &rtv[i]));
      d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; HR(g_dev->CreateTexture2D(&d, nullptr, &rtS[i]));
    }
    ComPtr<ID3D11DepthStencilView> dsv;
    {
      D3D11_TEXTURE2D_DESC d{}; d.Width = Vw.w; d.Height = Vw.h; d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1;
      d.Format = DXGI_FORMAT_R32G8X24_TYPELESS; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
      HR(g_dev->CreateTexture2D(&d, nullptr, &dep));
      D3D11_DEPTH_STENCIL_VIEW_DESC dv_{}; dv_.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT; dv_.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
      HR(g_dev->CreateDepthStencilView(dep.Get(), &dv_, &dsv));
      d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; HR(g_dev->CreateTexture2D(&d, nullptr, &depS));
    }
    // camera at the origin, level, looking +z (pilot on the ramp); reverse-Z infinite, near 0.02 m
    const float deg = 3.14159265f / 180.0f;
    float ys = 1.0f / std::tan(Vw.fovY * 0.5f * deg), xs = ys * Vw.h / Vw.w;
    M4 P{}; P.m[0][0] = xs; P.m[1][1] = ys; P.m[2][3] = 1; P.m[3][2] = 0.02f;
    M4 VP = mul(lookAt({0, 0, 0}, {0, 0, 1}, {0, 1, 0}), P);
    std::vector<float> c10(60 * 4, 0.f), c11(120 * 4, 0.f), c7(108 * 4, 0.f);
    c10[10 * 4 + 0] = c10[11 * 4 + 1] = c10[12 * 4 + 2] = c10[13 * 4 + 3] = 1;           // COLOR1 transform
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) c11[(20 + r) * 4 + c] = VP.m[c][r];  // TerrainContext VP rows
    c11[42 * 4] = 12.5f; c11[44 * 4 + 2] = (float)Vw.w; c11[44 * 4 + 3] = (float)Vw.h;
    c11[117 * 4 + 2] = 1; c11[118 * 4] = c11[118 * 4 + 1] = c11[118 * 4 + 2] = 1;
    c7[32 * 4] = c7[33 * 4 + 1] = c7[34 * 4 + 2] = c7[35 * 4 + 3] = 1;
    uint32_t wh[2] = {(uint32_t)Vw.w, (uint32_t)Vw.h}; memcpy(&c7[106 * 4], wh, 8);
    g_ctx->UpdateSubresource(cb10.Get(), 0, nullptr, c10.data(), 0, 0);
    g_ctx->UpdateSubresource(cb11.Get(), 0, nullptr, c11.data(), 0, 0);
    g_ctx->UpdateSubresource(cb7.Get(), 0, nullptr, c7.data(), 0, 0);
    // instances inside the view's frustum; distance from the c_f1 percentiles; height -10..175 m around the eye
    // (c_f1: pivot height above the camera 5/50/95 % = -2/114/169 m); scale 0.96-1.2; list in 500 m block order
    float hHalf = std::atan(std::tan(Vw.fovY * 0.5f * deg) * Vw.w / Vw.h) * 0.97f;
    struct I { float pos[3], s; uint32_t blk; };
    std::vector<I> ins(N);
    Rng rng(9000 + Vw.w);
    for (auto& x : ins) {
      float az = rng.range(-hHalf, hHalf); double d = distAt(rng.uf());
      x.pos[0] = (float)(d * std::sin(az)); x.pos[2] = (float)(d * std::cos(az)); x.pos[1] = rng.range(-10.f, 175.f);
      x.s = rng.range(0.96f, 1.2f);
      x.blk = ((uint32_t)((x.pos[0] + 20000) / 500) << 16) | (uint32_t)((x.pos[2] + 20000) / 500);
    }
    std::stable_sort(ins.begin(), ins.end(), [](const I& a, const I& b) { return a.blk < b.blk; });
    std::vector<float> mb((size_t)N * 16, 0.f);
    for (uint32_t i = 0; i < N; ++i) {
      float* r = &mb[(size_t)i * 16]; const I& x = ins[i];
      uint32_t hdr = 0xff004c13u; memcpy(&r[0], &hdr, 4);
      r[2] = x.pos[0]; r[3] = x.pos[1]; r[4] = x.pos[2]; r[5] = 0;        // @8: position, X.z
      r[6] = x.s; r[7] = 0; r[8] = 0; r[9] = 0;                           // @24: X.x X.y Z.x Z.y
      r[10] = x.s; uint32_t none = 0xffffffffu; memcpy(&r[11], &none, 4); // @40: Z.z, t8 index (-1)
      r[12] = 0.5f; r[13] = rng.uf();                                     // blend sign (+), frac
      r[15] = 1.0f;                                                       // @60: blend 1
    }
    auto mbBuf = makeBuf((UINT)(mb.size() * 4), D3D11_BIND_SHADER_RESOURCE, mb.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 64);
    auto mbSrv = srvStructured(mbBuf.Get(), N);
    std::vector<uint32_t> list(N); std::iota(list.begin(), list.end(), 0u);
    auto listBuf = makeBuf(N * 4, D3D11_BIND_SHADER_RESOURCE, list.data());
    auto listSrv = srvTyped(listBuf.Get(), DXGI_FORMAT_R32_UINT, N);
    uint32_t n4[4] = {N, 0, 0, 0};
    g_ctx->UpdateSubresource(cntBuf.Get(), 0, nullptr, n4, 0, 0);
    if (g_alignMode && g_alignMode != 5) {  // k1ppin (5): one args buffer per VB, argBig is null (crashed here)
      std::vector<uint8_t> ad(vars.size() * (g_alignMode >= 2 ? 49152 : 4096), 0);
      for (auto& v : vars) { uint32_t a[5] = {18u * v.K, (N + v.K - 1) / v.K, 0, 0, 0}; memcpy(&ad[v.argOff], a, sizeof a); }
      g_ctx->UpdateSubresource(argBig.Get(), 0, nullptr, ad.data(), 0, 0);
    } else
    for (auto& v : vars) {
      uint32_t a[5] = {18u * v.K, (N + v.K - 1) / v.K, 0, 0, 0};
      g_ctx->UpdateSubresource(v.args.Get(), 0, nullptr, a, 0, 0);
    }

    auto bind = [&](size_t i) {
      V& v = vars[i];
      D3D11_VIEWPORT vp{0, 0, (float)Vw.w, (float)Vw.h, 0, 1};
      g_ctx->RSSetViewports(1, &vp); g_ctx->RSSetState(v.scissor0 ? rsSc.Get() : rs.Get());
      D3D11_RECT sc{0, 0, 0, 0}; g_ctx->RSSetScissorRects(1, &sc);
      g_ctx->OMSetDepthStencilState(dss.Get(), 0); g_ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
      ID3D11RenderTargetView* r6[6]; for (int k = 0; k < 6; ++k) r6[k] = rtv[k].Get();
      g_ctx->OMSetRenderTargets(6, r6, dsv.Get());
      g_ctx->IASetInputLayout(il.Get()); g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      UINT stride = v.stride, off = v.vbOff; ID3D11Buffer* b = v.vb.Get();
      g_ctx->IASetVertexBuffers(0, 1, &b, &stride, &off);
      g_ctx->IASetIndexBuffer(v.ib.Get(), DXGI_FORMAT_R32_UINT, v.ibOff);
      g_ctx->VSSetShader(v.vs.Get(), nullptr, 0);
      g_ctx->PSSetShader(v.probe ? nullptr : psS.Get(), nullptr, 0);
      ID3D11Buffer* vcb[12] = {cb0.Get(), 0, 0, 0, 0, 0, 0, 0, 0, 0, cb10.Get(), cb11.Get()};
      g_ctx->VSSetConstantBuffers(0, 12, vcb);
      ID3D11Buffer* pcb[12] = {0, 0, 0, 0, 0, 0, cb6.Get(), cb7.Get(), 0, 0, cb10.Get(), cb11.Get()};
      g_ctx->PSSetConstantBuffers(0, 12, pcb);
      ID3D11ShaderResourceView* vsr[9] = {leaf.Get(), objSrv.Get(), atlasSrv.Get(), base.Get(), mbSrv.Get(), listSrv.Get(), offSrv.Get(), cntSrv.Get(), t8Srv.Get()};
      g_ctx->VSSetShaderResources(0, 9, vsr);
      ID3D11ShaderResourceView* psr[5] = {leaf.Get(), tex3d.Get(), pal.Get(), base.Get(), nrm.Get()};
      g_ctx->PSSetShaderResources(0, 5, psr);
      ID3D11SamplerState* s1 = ss.Get();
      g_ctx->VSSetSamplers(15, 1, &s1);
      g_ctx->PSSetSamplers(5, 1, &s1); g_ctx->PSSetSamplers(14, 1, &s1); g_ctx->PSSetSamplers(15, 1, &s1);
    };
    auto clear = [&](size_t i) {
      bind(i);
      float z[4] = {0, 0, 0, 0};
      for (int k = 0; k < 6; ++k) g_ctx->ClearRenderTargetView(rtv[k].Get(), z);
      g_ctx->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0);
    };
    auto draw = [&](size_t i) { g_ctx->DrawIndexedInstancedIndirect(vars[i].args.Get(), vars[i].argOff); };
    auto grab = [&]() {
      std::vector<uint8_t> all;
      auto add = [&](ID3D11Texture2D* src, ID3D11Texture2D* st, int bpp) {
        g_ctx->CopyResource(st, src);
        D3D11_MAPPED_SUBRESOURCE m{}; HR(g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m));
        for (int y = 0; y < Vw.h; ++y) {
          const uint8_t* row = (const uint8_t*)m.pData + (size_t)y * m.RowPitch;
          if (bpp == 8) for (int x = 0; x < Vw.w; ++x) all.insert(all.end(), row + x * 8, row + x * 8 + 5);  // depth float + stencil
          else all.insert(all.end(), row, row + (size_t)Vw.w * bpp);
        }
        g_ctx->Unmap(st, 0);
      };
      add(dep.Get(), depS.Get(), 8);
      for (int k = 0; k < 6; ++k) add(rt[k].Get(), rtS[k].Get(), 4);
      return all;
    };
    // correctness: every variant except DEG against stock K1 (depth + 6 targets, byte for byte); K1 twice first
    std::vector<uint8_t> ref;
    std::vector<size_t> mis(vars.size(), 0);
    size_t covered = 0;
    for (size_t i = 0; i < vars.size(); ++i) {
      if (vars[i].deg || vars[i].scissor0) continue;
      clear(i); draw(i);
      auto g = grab();
      if (i == 0) {
        ref = g;
        clear(0); draw(0);
        auto g2 = grab();
        size_t nd = 0; for (size_t k = 0; k < g.size(); ++k) nd += g[k] != g2[k];
        if (nd) { char b[200]; snprintf(b, sizeof b, "WARN dcs K1 non deterministico (%zu byte) %s\n", nd, Vw.name); log += b; printf("%s", b); }
        for (int p = 0; p < Vw.w * Vw.h; ++p) { float d; memcpy(&d, &g[(size_t)p * 5], 4); covered += d != 0.f; }
      } else {
        size_t nd = 0; for (size_t k = 0; k < g.size() && k < ref.size(); ++k) nd += g[k] != ref[k];
        mis[i] = nd + (g.size() != ref.size() ? 1 : 0);
      }
    }
    std::vector<D3D11_QUERY_DATA_PIPELINE_STATISTICS> pst(vars.size());
    for (size_t i = 0; i < vars.size(); ++i) { clear(i); pst[i] = pipeStats([&] { draw(i); }); }
    if (g_setupOnly) {
      size_t mm = 0, drawn = 0;
      for (size_t i = 0; i < vars.size(); ++i) mm += mis[i], drawn += pst[i].IAPrimitives != 0;
      printf("setup-only %s N=%u: %zu rows built, %zu drew primitives, %zu mismatching bytes; no timing run\n", Vw.name, N,
             vars.size(), drawn, mm);
      fflush(stdout);
      continue;
    }
    auto ms = timeRounds(vars.size(), warm, reps, clear, draw);
    if (k1pMode && g_alignMode == 5) {
      const int nr = 5;
      std::vector<std::vector<double>> med(nr, std::vector<double>(vars.size(), 0.0));
      auto take = [&](int r, const std::vector<std::vector<double>>& m) { for (size_t i = 0; i < vars.size(); ++i) med[r][i] = stats(m[i]).med; };
      take(0, ms);
      printf("k1ppin round 0 done\n"); fflush(stdout);
      Sleep(30000);
      take(1, timeRounds(vars.size(), warm, reps, clear, draw));
      printf("k1ppin round 1 done (after 30 s)\n"); fflush(stdout);
      {  // allocator churn: 4000 buffers of 64 B - 256 KB, every other one kept alive until the end of round 2
        std::vector<ComPtr<ID3D11Buffer>> keep;
        Rng cr(4711);
        for (int k = 0; k < 4000; ++k) {
          D3D11_BUFFER_DESC d{};
          d.ByteWidth = 64u << (cr.next() % 13); d.Usage = (k % 3) ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
          d.BindFlags = (k % 2) ? D3D11_BIND_VERTEX_BUFFER : D3D11_BIND_SHADER_RESOURCE;
          std::vector<uint8_t> z(d.ByteWidth, 0);
          D3D11_SUBRESOURCE_DATA sd{z.data(), 0, 0};
          ComPtr<ID3D11Buffer> b;
          if (SUCCEEDED(g_dev->CreateBuffer(&d, &sd, &b)) && (k & 1)) keep.push_back(b);
        }
        take(2, timeRounds(vars.size(), warm, reps, clear, draw));
      }
      printf("k1ppin round 2 done (after churn)\n"); fflush(stdout);
      Sleep(60000);
      take(3, timeRounds(vars.size(), warm, reps, clear, draw));
      Sleep(30000);
      take(4, timeRounds(vars.size(), warm, reps, clear, draw));
      FILE* f = fopen((outDir + "\\k1ppin.csv").c_str(), "w");
      if (f) fprintf(f, "vb,real_r0,real_r1,real_r2,real_r3,real_r4,probe_r0,probe_r1,probe_r2,probe_r3,probe_r4\n");
      printf("k1ppin %s N=%u: per VB median ms, real shader r0..r4 | probe r0..r4\n", Vw.name, N);
      for (size_t i = 0; i + 1 < vars.size(); i += 2) {
        printf("  %s", vars[i].name.c_str());
        for (int r = 0; r < nr; ++r) printf(" %.3f", med[r][i]);
        printf(" |");
        for (int r = 0; r < nr; ++r) printf(" %.3f", med[r][i + 1]);
        printf("\n");
        if (f) {
          fprintf(f, "%s", vars[i].name.c_str());
          for (int r = 0; r < nr; ++r) fprintf(f, ",%.5f", med[r][i]);
          for (int r = 0; r < nr; ++r) fprintf(f, ",%.5f", med[r][i + 1]);
          fprintf(f, "\n");
        }
      }
      if (f) fclose(f);
      size_t mism = 0;
      for (size_t i = 0; i < vars.size(); ++i) mism += mis[i];
      printf("k1ppin byte compare: %zu mismatching bytes over the real-shader rows\n", mism);
      fflush(stdout);
      continue;
    }
    if (k1pMode) {
      // isolated: each variant alone (no interleaving), in reverse creation order, then K1/K1p pairs only
      std::vector<Stats> iso(vars.size());
      for (size_t j = g_alignMode ? 0 : vars.size(); j-- > 0;) {
        auto m1 = timeRounds(1, warm, reps, [&](size_t) { clear(j); }, [&](size_t) { draw(j); });
        iso[j] = stats(m1[0]);
      }
      auto pr = timeRounds(2, warm, reps, [&](size_t k) { clear(k ? 0 : 1); }, [&](size_t k) { draw(k ? 0 : 1); });  // K1p listed first
      printf("k1p %-18s N=%-7u (interleaved / isolated ms; pair-only K1 %.3f K1p %.3f)\n", Vw.name, N, stats(pr[1]).med, stats(pr[0]).med);
      for (size_t i = 0; i < vars.size(); ++i) {
        K1pRow r; r.view = Vw.name; r.variant = vars[i].name; r.N = N; r.inter = stats(ms[i]); r.iso = iso[i]; r.ps = pst[i];
        r.mis = mis[i]; r.checked = !(vars[i].deg || vars[i].scissor0) && i;
        g_k1p.push_back(r);
        printf("  %-8s %.3f / %.3f  VSinv %llu IAv %llu IAp %llu Cinv %llu Cprim %llu PSinv %llu%s\n", r.variant.c_str(), r.inter.med, r.iso.med,
               (unsigned long long)r.ps.VSInvocations, (unsigned long long)r.ps.IAVertices, (unsigned long long)r.ps.IAPrimitives,
               (unsigned long long)r.ps.CInvocations, (unsigned long long)r.ps.CPrimitives, (unsigned long long)r.ps.PSInvocations,
               r.checked ? (r.mis ? "  DIFF" : "  identical") : "");
      }
      K1pRow pa; pa.view = Vw.name; pa.variant = "pair_K1"; pa.N = N; pa.inter = stats(pr[1]); pa.iso = pa.inter; pa.ps = pst[0]; pa.mis = 0; pa.checked = false;
      g_k1p.push_back(pa);
      pa.variant = "pair_K1p"; pa.inter = stats(pr[0]); pa.iso = pa.inter; pa.ps = pst[1]; g_k1p.push_back(pa);
      fflush(stdout);
      continue;
    }
    Stats base1 = stats(ms[0]);
    printf("dcs %-18s N=%-7u covered %5.2f%%  K1 %.3f ms |", Vw.name, N, 100.0 * covered / ((double)Vw.w * Vw.h), base1.med);
    for (size_t i = 0; i < vars.size(); ++i) {
      DcsRow r;
      r.view = Vw.name; r.w = Vw.w; r.h = Vw.h; r.N = N; r.variant = vars[i].name; r.K = vars[i].K;
      r.drawInst = (N + vars[i].K - 1) / vars[i].K; r.st = stats(ms[i]);
      r.saving = base1.med > 0 ? 100.0 * (1.0 - r.st.med / base1.med) : 0;
      r.vsInv = pst[i].VSInvocations; r.psInv = pst[i].PSInvocations; r.cPrim = pst[i].CPrimitives;
      r.mis = mis[i]; r.reps = (int)ms[i].size(); r.coveredPct = 100.0 * covered / ((double)Vw.w * Vw.h);
      rows.push_back(r);
      if (i) printf(" %s %.3f%s", vars[i].name.c_str(), r.st.med, mis[i] ? "(DIFF)" : "");
    }
    printf("\n");
    fflush(stdout);
  }
  info.ok = true;
}

// ================================================================ main
int main(int argc, char** argv) {
  bool smoke = false;
  std::string suite = "all", outDir = ".";
  int reps = -1, warm = -1;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--smoke") smoke = true;
    else if (a == "--suite" && i + 1 < argc) suite = argv[++i];
    else if (a == "--reps" && i + 1 < argc) reps = atoi(argv[++i]);
    else if (a == "--warm" && i + 1 < argc) warm = atoi(argv[++i]);
    else if (a == "--out" && i + 1 < argc) outDir = argv[++i];
    else if (a == "--setup-only") g_setupOnly = true;
    else { fprintf(stderr, "usage: bench [--smoke] [--setup-only] [--suite all|dcs|pack|shadow|k1p|k1ppin|...] [--reps N] [--warm N] [--out DIR]\n"); return 1; }
  }
  if (reps < 0) reps = smoke ? 5 : 200;
  if (warm < 0) warm = smoke ? 2 : 20;
  auto t0 = std::chrono::steady_clock::now();
  if (suite == "dump") {  // no GPU: disassemble stock and patched VS (all modes) into outDir
    std::vector<uint8_t> meta, vs, ps; std::string which;
    if (!findMeta2("speedtree5.1.fx", {"USE_3D_AO", "USE_PALETTE"}, L"9cff895a16104e4cf1c59011cbb40687.meta2", meta, which) ||
        !blobsAfter(meta, "FinalColor_Technique_EnableMotionVectorsStatic", vs, ps)) { fprintf(stderr, "meta2 not found\n"); return 6; }
    auto dump = [&](const std::vector<uint8_t>& b, const char* name) {
      ComPtr<ID3DBlob> dis;
      if (FAILED(D3DDisassemble(b.data(), b.size(), 0, nullptr, &dis))) { printf("%s: disassembly failed\n", name); return; }
      FILE* f = fopen((outDir + "\\vs_" + name + ".asm").c_str(), "wb"); fwrite(dis->GetBufferPointer(), 1, dis->GetBufferSize(), f); fclose(f);
      f = fopen((outDir + "\\vs_" + name + ".dxbc").c_str(), "wb"); fwrite(b.data(), 1, b.size(), f); fclose(f);
      printf("%s: %zu bytes\n", name, b.size());
    };
    dump(vs, "K1");
    const struct { PatchMode m; uint32_t K; const char* n; } ms[] = {{PM_VIDDIV, 1, "K1p"}, {PM_DECL, 1, "DECL"}, {PM_MOV, 1, "MOV"},
                                                                     {PM_MOVDECL, 1, "MOVDECL"}, {PM_SHR31, 1, "SHR31"}, {PM_VIDDIV, 2, "K2"}};
    for (auto& m : ms) { std::vector<uint8_t> pb; std::string why; if (patchInstanceIdEx(vs, m.m, m.K, pb, why)) dump(pb, m.n); else printf("%s: %s\n", m.n, why.c_str()); }
    printf("source %s\n", which.c_str());
    std::vector<uint8_t> sm, svs, sps; std::string sw;
    if (findMeta2("speedtree5.1.shadows.fx", {"USE_3D_AO"}, L"3fef8e975e833cc59de33d45a7358da4.meta2", sm, sw) &&
        blobsAfter(sm, "CascadedShadowMap_Technique", svs, sps)) {
      dump(svs, "shadow_K1");
      std::vector<uint8_t> pb; std::string why;
      if (patchInstanceIdEx(svs, PM_VIDDIV, 1, pb, why)) dump(pb, "shadow_K1p"); else printf("shadow_K1p: %s\n", why.c_str());
      printf("shadow source %s\n", sw.c_str());
    }
    return 0;
  }

  // NVIDIA adapter, explicitly
  ComPtr<IDXGIFactory1> fac;
  HR(CreateDXGIFactory1(IID_PPV_ARGS(&fac)));
  ComPtr<IDXGIAdapter1> best;
  DXGI_ADAPTER_DESC1 bestDesc{};
  for (UINT i = 0;; ++i) {
    ComPtr<IDXGIAdapter1> a;
    if (fac->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
    DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d);
    if (d.VendorId == 0x10DE && d.DedicatedVideoMemory > bestDesc.DedicatedVideoMemory) { best = a; bestDesc = d; }
  }
  if (!best) { fprintf(stderr, "no NVIDIA adapter found\n"); return 4; }
  LARGE_INTEGER umd{};
  best->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd);
  unsigned p3 = HIWORD(umd.LowPart), p4 = LOWORD(umd.LowPart);
  char gpuName[256]; WideCharToMultiByte(CP_UTF8, 0, bestDesc.Description, -1, gpuName, sizeof gpuName, nullptr, nullptr);
  char drv[128];
  snprintf(drv, sizeof drv, "%u.%u.%u.%u (NVIDIA %u.%02u)", HIWORD(umd.HighPart), LOWORD(umd.HighPart), p3, p4,
           (p3 % 10) * 100 + p4 / 100, p4 % 100);
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1, got;
  HR(D3D11CreateDevice(best.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, &got, &g_ctx));
  printf("GPU: %s  driver %s  VRAM %llu MB\nmode: %s  reps %d  warm %d  suite %s\n", gpuName, drv,
         (unsigned long long)(bestDesc.DedicatedVideoMemory >> 20), smoke ? "SMOKE" : "FULL", reps, warm, suite.c_str());
  fflush(stdout);

  std::vector<PackRow> prow;
  std::vector<ShadowRow> srow;
  std::string log;
  std::vector<DcsRow> drow;
  DcsInfo dinfo;
  if (suite == "all" || suite == "dcs") {
    runDcs(smoke, warm, reps, drow, dinfo, log);
    if (!dinfo.ok) { printf("dcs suite SKIPPED: %s\n", dinfo.why.c_str()); fflush(stdout); }
  }
  if (suite == "k1pkfair") { g_alignMode = 4; suite = "k1p"; }
  if (suite == "k1pstride") { g_alignMode = 3; suite = "k1p"; }
  if (suite == "k1ppin") { g_alignMode = 5; suite = "k1p"; }
  if (suite.rfind("k1pvbhi", 0) == 0) { g_alignMode = 2; g_alignStep = suite.size() > 7 ? atoi(suite.c_str() + 7) : 256; suite = "k1p"; }
  if (suite.rfind("k1palign", 0) == 0) { g_alignMode = 1; if (suite.size() > 8) g_alignStep = atoi(suite.c_str() + 8); suite = "k1p"; }
  if (suite.rfind("k1pobj", 0) == 0) { g_objMode = suite.size() > 6 ? suite[6] - '0' : 1; suite = "k1p"; }
  if (suite == "k1p") {
    runDcs(smoke, warm, reps, drow, dinfo, log, true, outDir);
    if (!dinfo.ok) { printf("k1p suite SKIPPED: %s\n", dinfo.why.c_str()); return 6; }
    if (g_setupOnly) { printf("setup-only: done, nothing written\n"); return 0; }
    time_t now = time(nullptr); tm lt; localtime_s(&lt, &now);
    char ts[32]; strftime(ts, sizeof ts, "%Y%m%d-%H%M%S", &lt);
    FILE* f = fopen((outDir + "\\k1p_" + ts + ".csv").c_str(), "w");
    fprintf(f, "view,N,variant,inter_med_ms,inter_p10,inter_p90,iso_med_ms,iso_p10,iso_p90,ia_vertices,ia_primitives,vs_invocations,c_invocations,c_primitives,ps_invocations,checked,mismatch_bytes\n");
    size_t mis = 0;
    for (auto& r : g_k1p) {
      fprintf(f, "%s,%u,%s,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%llu,%llu,%llu,%llu,%llu,%llu,%d,%zu\n", r.view.c_str(), r.N, r.variant.c_str(),
              r.inter.med, r.inter.p10, r.inter.p90, r.iso.med, r.iso.p10, r.iso.p90, (unsigned long long)r.ps.IAVertices,
              (unsigned long long)r.ps.IAPrimitives, (unsigned long long)r.ps.VSInvocations, (unsigned long long)r.ps.CInvocations,
              (unsigned long long)r.ps.CPrimitives, (unsigned long long)r.ps.PSInvocations, r.checked ? 1 : 0, r.mis);
      mis += r.mis;
    }
    fclose(f);
    printf("written k1p_%s.csv  mismatches %zu  elapsed %.1f s\n", ts, mis, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    return mis ? 10 : 0;
  }
  if (suite == "all" || suite == "pack") runPack(smoke, warm, reps, prow, log);
  if (suite == "all" || suite == "shadow") runShadow(smoke, warm, reps, srow);
  double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

  // ---------------- outputs
  time_t now = time(nullptr); tm lt; localtime_s(&lt, &now);
  char ts[32]; strftime(ts, sizeof ts, "%Y%m%d-%H%M%S", &lt);
  char when[64]; strftime(when, sizeof when, "%Y-%m-%d %H:%M", &lt);
  std::string base = outDir + "\\";
  size_t totalMis = 0;
  if (!prow.empty()) {
    FILE* f = fopen((base + "pack_" + ts + ".csv").c_str(), "w");
    fprintf(f, "res,w,h,N,dist,ps,variant,K,draw_instances,median_ms,p10_ms,p90_ms,mean_ms,saving_vs_K1_pct,vs_invocations,ps_invocations,c_primitives,mismatch_color_px,mismatch_depth_px,reps\n");
    for (auto& r : prow) {
      fprintf(f, "%s,%d,%d,%u,%s,%s,%s,%d,%u,%.5f,%.5f,%.5f,%.5f,%.2f,%llu,%llu,%llu,%zu,%zu,%d\n", r.res.c_str(), r.w, r.h, r.N,
              r.dist.c_str(), r.ps.c_str(), r.variant.c_str(), r.K, r.drawInst, r.st.med, r.st.p10, r.st.p90, r.st.mean, r.saving,
              (unsigned long long)r.vsInv, (unsigned long long)r.psInv, (unsigned long long)r.cPrim, r.misCol, r.misDep, r.reps);
      totalMis += r.misCol + r.misDep;
    }
    fclose(f);
  }
  size_t dcsMis = 0;
  if (!drow.empty()) {
    FILE* f = fopen((base + "dcs_" + ts + ".csv").c_str(), "w");
    fprintf(f, "view,w,h,N,variant,K,draw_instances,median_ms,p10_ms,p90_ms,mean_ms,saving_vs_K1_pct,vs_invocations,ps_invocations,c_primitives,covered_pct,mismatch_bytes,reps\n");
    for (auto& r : drow) {
      fprintf(f, "%s,%d,%d,%u,%s,%d,%u,%.5f,%.5f,%.5f,%.5f,%.2f,%llu,%llu,%llu,%.3f,%zu,%d\n", r.view.c_str(), r.w, r.h, r.N, r.variant.c_str(), r.K,
              r.drawInst, r.st.med, r.st.p10, r.st.p90, r.st.mean, r.saving, (unsigned long long)r.vsInv, (unsigned long long)r.psInv,
              (unsigned long long)r.cPrim, r.coveredPct, r.mis, r.reps);
      dcsMis += r.mis;
    }
    fclose(f);
  }
  size_t shadowMis = 0;
  if (!srow.empty()) {
    FILE* f = fopen((base + "shadow_" + ts + ".csv").c_str(), "w");
    fprintf(f, "cascade,elev_deg,trees,cards,variant,median_ms,p10_ms,p90_ms,mean_ms,time_saving_pct,ps_invocations,ps_drop_pct,c_invocations,covered_texels,overdraw,mismatch_depth_px,reps\n");
    for (auto& r : srow) {
      fprintf(f, "%s,%.0f,%d,%d,%s,%.5f,%.5f,%.5f,%.5f,%.2f,%llu,%.2f,%llu,%zu,%.2f,%zu,%d\n", r.cascade.c_str(), r.elev, r.trees, r.cards,
              r.variant.c_str(), r.st.med, r.st.p10, r.st.p90, r.st.mean, r.timeSave, (unsigned long long)r.psInv, r.psDrop,
              (unsigned long long)r.cInv, r.covered, r.overdraw, r.misDep, r.reps);
      shadowMis += r.misDep;
    }
    fclose(f);
  }

  // RESULTS markdown (Italian)
  FILE* md = fopen((base + "RESULTS_" + ts + ".md").c_str(), "w");
  fprintf(md, "# Microbench geometria: billboard impacchettati (#1) e ordine chioma nelle ombre (#2)\n\n");
  fprintf(md, "- Data: %s. GPU: %s, driver %s.\n", when, gpuName, drv);
  fprintf(md, "- Modo: %s, %d ripetizioni per variante dopo %d di riscaldamento, ordine alternato (ABAB/BABA). Durata %s s.\n",
          smoke ? "**SMOKE (numeri non validi per il verdetto)**" : "completo", reps, warm, it(secs, 0).c_str());
  fprintf(md, "- Tempi = mediana GPU per draw (timestamp D3D11), p10-p90 nel CSV. Fonti: `pack_%s.csv`, `shadow_%s.csv`.\n\n", ts, ts);

  if (suite == "all" || suite == "dcs") {
    fprintf(md, "## #1 Billboard impacchettati con gli shader di DCS (suite fedele: decide il verdetto)\n\n");
    if (!dinfo.ok) {
      fprintf(md, "**Suite non eseguita:** %s. Senza questa suite il verdetto #1 NON è valido (la suite semplificata sotto non è fedele).\n\n", dinfo.why.c_str());
    } else {
      fprintf(md, "VS e PS G-buffer **di DCS** letti dalla cache locale `%s`; il VS impacchettato è lo stesso bytecode con la sola "
                  "sostituzione `SV_InstanceID -> SV_InstanceID*K + SV_VertexID/10` (%s). Vertice 72 byte / 8 attributi, indici R32 "
                  "con lo schema reale, 6 render target, depth R32G8X24 reverse-Z GREATER_EQUAL, 1 sample. Istanze per vista e distanze "
                  "(1,9-13 km) dalla cattura c_f1. K1 = bytecode stock; K1p = patch con K=1 (costo della patch); DEG = stock con 18 indici a zero "
                  "(come la prova `T_deg` in DCS).%s\n\n",
              dinfo.source.c_str(), dinfo.vsPatch.c_str(), smoke ? " **SMOKE: N limitato a 120.000 per vista, la stima per frame non vale.**" : "");
      fprintf(md, "Risparmio = 1 - miglior K / il più veloce tra K1 e K1p (conservativo: un effetto della sola patch non conta come guadagno).\n\n");
      fprintf(md, "| Vista | N | Copertura | K1 ms | K1p | K2 | K3 | K4 | K8 | K12 | K16 | DEG | Miglior K | Risparmio |\n|---|---|---|---|---|---|---|---|---|---|---|---|---|---|\n");
      std::vector<double> frame(9, 0.0);
      for (size_t g = 0; g + 9 <= drow.size(); g += 9) {
        const DcsRow& k1 = drow[g];
        int bestK = 1; double bestMs = k1.st.med;
        for (size_t i = g + 2; i < g + 8; ++i) if (drow[i].st.med < bestMs) { bestMs = drow[i].st.med; bestK = drow[i].K; }
        fprintf(md, "| %s | %u | %s %% | %s |", k1.view.c_str(), k1.N, it(k1.coveredPct, 2).c_str(), it(k1.st.med, 3).c_str());
        for (size_t i = g + 1; i < g + 9; ++i) fprintf(md, " %s |", it(drow[i].st.med, 3).c_str());
        double b0 = std::min(k1.st.med, drow[g + 1].st.med);  // conservative: faster of K1 and K1p
        fprintf(md, " K%d | %s %% |\n", bestK, it(b0 > 0 ? 100.0 * (1 - bestMs / b0) : 0, 1).c_str());
        for (size_t i = 0; i < 9; ++i) frame[i] += 2.0 * drow[g + i].st.med;  // two eyes per view type
      }
      size_t bi = 0; for (size_t i = 2; i < 8; ++i) if (!bi || frame[i] < frame[bi]) bi = i;
      // conservative baseline: the faster of stock K1 and patched K1p (so a patch side effect cannot create a gain)
      double baseF = std::min(frame[0], frame[1]);
      double savMs = baseF - frame[bi], savPct = baseF > 0 ? 100.0 * savMs / baseF : 0;
      fprintf(md, "\n**Per frame (2 periferie + 2 fovee):** K1 %s ms, K1p %s ms (base = il più veloce dei due), DEG %s ms, miglior %s %s ms: risparmio **%s ms (%s %%)**. "
                  "Riferimento DCS F1 (ATMOSX, tutti gli alberi, non solo billboard): foresta G-buffer 2,06 ms, di cui 1,56 ms restano con indici degeneri. "
                  "Se K1/DEG del bench sono lontani da questi numeri, il bench non riproduce il costo per istanza di DCS.\n\n",
              it(frame[0], 3).c_str(), it(frame[1], 3).c_str(), it(frame[8], 3).c_str(), drow[bi].variant.c_str(), it(frame[bi], 3).c_str(), it(savMs, 3).c_str(), it(savPct, 1).c_str());
      fprintf(md, "**Correttezza:** %s\n\n", dcsMis == 0 ? "tutti i K danno depth+stencil e i 6 target identici byte per byte al K1 stock."
                                                         : "ci sono byte diversi: vedi `mismatch_bytes` nel CSV (il verdetto non vale).");
      fprintf(md, "**Verdetto #1 (kill se il risparmio per frame < 30 %%):** %s\n\n",
              dcsMis ? "non valido (uscita diversa)." : savPct >= 30.0 ? "passa: si va alla lettura DXBC delle varianti usate e all'A/B live." : "**kill**.");
    }
  }
  if (!prow.empty()) {
    fprintf(md, "## #1 (suite semplificata, solo riferimento) Billboard impacchettati con VS leggero\n\n");
    fprintf(md, "**Non decide il verdetto:** VS di ~30 istruzioni con 3 uscite, vertice 20 byte, indici R16, 1 target, alberi da 150 m: "
                "non è il carico di DCS (vedi FIDELITY.md). Serve solo a confrontare un VS leggero con quello reale.\n\n");
    fprintf(md, "Mesh 10 vertici / 18 indici. K1 = come DCS (`DrawIndexedInstancedIndirect`, VS indicizza la lista con `SV_InstanceID`, 3 load dipendenti). "
                "Kn = mesh con n copie, istanze ceil(N/n), id = `SV_InstanceID*n + SV_VertexID/10`, coda a w=0. "
                "NI1 = non indicizzato istanziato (18 vertici); FLAT = un solo draw da 18N vertici senza istanze. "
                "`scene` = alberi su settore 150 m-15 km (molti sub-pixel), `far` = tutti a 20-30 km, `w0` = tutti collassati a w=0 (solo front end). "
                "Risparmio = 1 - tempo(miglior variante impacchettata)/tempo(K1).\n\n");
    fprintf(md, "| Vista | N | Distr. | PS | K1 ms | K2 | K3 | K4 | K8 | K12 | K16 | NI1 | FLAT | Miglior K | Risparmio | Verdetto (kill < 30 %%) |\n");
    fprintf(md, "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|\n");
    bool mainPass = false, anyMain = false;
    std::vector<int> bestCount(17, 0);
    for (size_t g = 0; g < prow.size(); g += 9) {
      const PackRow& k1 = prow[g];
      int bestK = 1; double bestMs = k1.st.med;
      for (size_t i = g + 1; i < g + 7; ++i) if (prow[i].st.med < bestMs) { bestMs = prow[i].st.med; bestK = prow[i].K; }
      double sav = k1.st.med > 0 ? 100.0 * (1 - bestMs / k1.st.med) : 0;
      bool pass = sav >= 30.0;
      bool isMain = k1.dist == "scene" && k1.ps != "depthonly";
      if (isMain) { anyMain = true; mainPass = mainPass || pass; bestCount[bestK]++; }
      fprintf(md, "| %s | %u | %s | %s | %s |", k1.res.c_str(), k1.N, k1.dist.c_str(), k1.ps.c_str(), it(k1.st.med, 3).c_str());
      for (size_t i = g + 1; i < g + 9; ++i) fprintf(md, " %s |", it(prow[i].st.med, 3).c_str());
      fprintf(md, " K%d | %s %% | %s |\n", bestK, it(sav, 1).c_str(), pass ? "passa" : "kill");
    }
    fprintf(md, "\n**Correttezza:** %s\n\n", totalMis == 0 ? "tutte le varianti danno colore e profondità identici bit per bit a K1 (0 pixel diversi)."
                                                            : "ci sono pixel diversi: vedi colonne `mismatch_*` nel CSV.");
    if (!log.empty()) fprintf(md, "Note: %s\n", log.c_str());
    int bk = 1, bc = -1;
    for (int k = 1; k <= 16; ++k) if (bestCount[k] > bc) { bc = bestCount[k]; bk = k; }
    if (anyMain)
      fprintf(md, "**Esito della suite semplificata (non è il verdetto):** %s Nelle righe principali (`scene`, colore e alpha-test) il K migliore più frequente è **K%d**.\n\n",
              mainPass ? "almeno una configurazione principale risparmia ≥ 30 %: l'ipotesi regge, si passa alla lettura DXBC e all'A/B live."
                       : "nessuna configurazione principale arriva al 30 %: **kill**.",
              bk);
  }
  if (!srow.empty()) {
    fprintf(md, "## #2 Ombre foresta: triangoli della chioma dall'alto\n\n");
    fprintf(md, "Shadow map %dx%d depth-only, GREATER, niente RTV né blend; PS con alpha-test a soglia scalata per mip e dither Bayer 8x8 (15 %% degli alberi in dissolvenza LOD). "
                "Chioma da 135 card (270 triangoli), alberi ruotati solo attorno a Y. Ordine indici: originale (nessun ordine in altezza), dal basso, dall'alto. "
                "Calo PS = 1 - invocazioni PS / invocazioni PS dell'ordine originale. "
                "Le righe `ctrl_early_*` sono solo un controllo (stesso PS con `[earlydepthstencil]`, uscita diversa da DCS): "
                "mostrano quanto l'ordine farebbe risparmiare se il test di profondità avvenisse prima del PS, e che il contatore lo vede; "
                "il loro calo è relativo a `ctrl_early_originale` e non entra nel verdetto. "
                "Le righe `dcs_*` usano **il PS di cascade di DCS** (bytecode dalla cache locale: %s) con lo stesso stato; il loro calo è relativo a `dcs_originale` "
                "e sono loro a decidere il verdetto quando ci sono.\n\n", smoke ? 2048 : 4096, smoke ? 2048 : 4096, g_shadowDcsInfo.c_str());
    fprintf(md, "| Cascade | Elev. sole | Alberi | Overdraw | Ordine | ms | PS (M) | Calo PS | Risparmio tempo | Profondità diversa (px) |\n|---|---|---|---|---|---|---|---|---|---|\n");
    bool pass = false, haveDcs = false;
    for (auto& r : srow) haveDcs = haveDcs || r.variant == "dcs_dall_alto";
    const char* judge = haveDcs ? "dcs_dall_alto" : "dall_alto";
    for (auto& r : srow) {
      fprintf(md, "| %s | %.0f° | %d | %s:1 | %s | %s | %s | %s %% | %s %% | %zu |\n", r.cascade.c_str(), r.elev, r.trees, it(r.overdraw, 1).c_str(),
              r.variant.c_str(), it(r.st.med, 3).c_str(), it(r.psInv / 1e6, 1).c_str(), it(r.psDrop, 1).c_str(), it(r.timeSave, 1).c_str(), r.misDep);
      if (r.variant == judge && r.psDrop >= 40.0) pass = true;
    }
    fprintf(md, "\nVerdetto calcolato sulle righe `%s`.\n", judge);
    fprintf(md, "\n**Correttezza:** %s\n\n", shadowMis == 0 ? "profondità identica bit per bit in tutti gli ordini." : "profondità diversa: vedi CSV.");
    fprintf(md, "**Verdetto #2 (kill se le invocazioni PS calano < 40 %%):** %s\n", pass ? "almeno un caso cala ≥ 40 %: passa." : "nessun caso arriva al 40 %: **kill**.");
  }
  fclose(md);
  printf("\nwritten: %sRESULTS_%s.md (+ csv)  elapsed %.1f s  mismatches dcs %zu pack %zu shadow %zu  dcs suite %s\n", base.c_str(), ts, secs,
         dcsMis, totalMis, shadowMis, dinfo.ok ? "ok" : dinfo.why.c_str());
  totalMis += dcsMis;
  printf("RESULT_FILE=%sRESULTS_%s.md\n", base.c_str(), ts);
  return (totalMis || shadowMis) ? 10 : 0;
}
