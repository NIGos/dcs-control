// W-9: compute cull of the periphery terrain, on REAL data (docs/MEASUREMENTS.md, row W-9).
//   compute_cull_bench.exe SCENE.ccr SURF_VS.dxbc [--reps N] [--cpu-reps N] [--min-tris N] [--cams N] [--verify-only] [--fuzz N] [--warp]
// SCENE.ccr (make_scene.py): the surface5.0 draws of both periphery views of a recorded DCS frame, in order, with the
// recorded per-draw $Globals and per-view SharedParams / TerrainContext; vertices, next-LOD vertices and indices come
// from the installed terrain file. SURF_VS.dxbc: DCS's own G-buffer vertex shader from the local shader cache.
// Arms; a "frame" is the left view, then the right view, each with its own dispatches, as it would be in DCS:
//   stock / stockB  UpdateSubresource(b0), t0/t1, index buffer, DrawIndexed per draw (B = the same again: A/A)
//   tri             per-vertex pass, per-triangle test, scan, ordered scatter (the method of 2026-12-03, per view)
//   c4 c8 c16       cluster reject only: a box per 256 triangles, 4 of 64, leaves of 4 / 8 / 16; only live groups are
//                   scattered (DispatchIndirect). Boxes hold the current and the next-LOD position of every vertex, so
//                   every morph factor stays inside. 8-bit child boxes; indices packed as 3 x 21 bits (on
//                   real patches 1-5 % of the groups span more than 65535 vertices: 16-bit deltas do not fit).
//   swap lazy kept  c8 without deferral, as designed in notes/compute-cull.md: real hooks in the context's table, the cull
//                   for the patches of the last frame is dispatched at the first draw, every draw is then changed at its own
//                   place. swap: DCS's index buffer is bound, then ours, then DCS's again. lazy: DCS's bind is held back
//                   while ours stays. kept: lazy, and the draw records of an unchanged patch set are not uploaded again.
// Charged in every cull arm: per-frame uploads, save/restore of the compute stage, compaction, one indirect draw per
// stock draw (draws under --min-tris stay stock). Calling-thread part: the recording hook included.
// Rule, written before the first timed run: KILL if the upper bound of the net GPU saving is <= 0.05 ms, or any colour or
// depth value differs, or the calling thread pays more than 0.03 ms; GO to a prototype if the cautious net (lower bound)
// is >= 0.10 ms. Net = stock minus the whole cull arm, both views.
// Second rule (2026-12-15, the cheapest kill named by the Codex review; written before the first timed run of the in-place
// arms): the lever stops here, before any observer, if in a heavy scene (low_f2, low_f1) none of swap / lazy / kept keeps
// the upper bound of its added calling-thread time, cold caches, at or under 0.03 ms in both runs. The arm that passes is
// the design; its GPU saving, with the wider margin of the boxes, must still meet the first rule.
#define NOMINMAX
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <numeric>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>
#include "cull_shaders.h"
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
using Microsoft::WRL::ComPtr;
#define HR(x) do { HRESULT h_ = (x); if (FAILED(h_)) { printf("FAIL 0x%08lx line %d: %s\n", (unsigned long)h_, __LINE__, #x); exit(2); } } while (0)

static ComPtr<ID3D11Device> dev;
static ComPtr<ID3D11DeviceContext> ctx;
static const UINT VW = 624, VH = 616;
static const UINT SR = D3D11_BIND_SHADER_RESOURCE, UA = D3D11_BIND_UNORDERED_ACCESS, CBB = D3D11_BIND_CONSTANT_BUFFER;
static const UINT ST = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, RAW = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;

struct Vtx { float P[3]; uint32_t next; float N[3]; float maxEdge, depth; };
static_assert(sizeof(Vtx) == 36, "vertex");
struct Patch {
  std::vector<Vtx> v; std::vector<uint32_t> idx;
  ComPtr<ID3D11Buffer> vb, ib; ComPtr<ID3D11ShaderResourceView> srv;
  uint32_t vbOff = 0, tri0 = 0, grp0 = 0; bool pooled = false; int next = -1; float N[3] = {};
};
struct Draw { uint32_t view, patch, next, count; float us; uint8_t cb0[176]; };
static_assert(sizeof(Draw) == 196, "draw");
static float F(const uint8_t* cb, int row, int col) { float f; memcpy(&f, cb + row * 16 + col * 4, 4); return f; }

static ComPtr<ID3D11Buffer> buf(size_t size, UINT bind, const void* data, UINT misc = 0, UINT stride = 0, D3D11_USAGE u = D3D11_USAGE_DEFAULT) {
  D3D11_BUFFER_DESC d{(UINT)size, u, bind, u == D3D11_USAGE_DYNAMIC ? (UINT)D3D11_CPU_ACCESS_WRITE : 0u, misc, stride};
  D3D11_SUBRESOURCE_DATA s{data, 0, 0};
  ComPtr<ID3D11Buffer> b;
  HR(dev->CreateBuffer(&d, data ? &s : nullptr, &b));
  return b;
}
static ComPtr<ID3D11ShaderResourceView> srvS(ID3D11Buffer* b) { ComPtr<ID3D11ShaderResourceView> v; HR(dev->CreateShaderResourceView(b, nullptr, &v)); return v; }
static ComPtr<ID3D11ShaderResourceView> srvR(ID3D11Buffer* b) {
  D3D11_BUFFER_DESC bd; b->GetDesc(&bd);
  D3D11_SHADER_RESOURCE_VIEW_DESC d{}; d.Format = DXGI_FORMAT_R32_TYPELESS; d.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
  d.BufferEx.NumElements = bd.ByteWidth / 4; d.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
  ComPtr<ID3D11ShaderResourceView> v; HR(dev->CreateShaderResourceView(b, &d, &v)); return v;
}
static ComPtr<ID3D11UnorderedAccessView> uavS(ID3D11Buffer* b) { ComPtr<ID3D11UnorderedAccessView> v; HR(dev->CreateUnorderedAccessView(b, nullptr, &v)); return v; }
static ComPtr<ID3D11UnorderedAccessView> uavR(ID3D11Buffer* b) {
  D3D11_BUFFER_DESC bd; b->GetDesc(&bd);
  D3D11_UNORDERED_ACCESS_VIEW_DESC d{}; d.Format = DXGI_FORMAT_R32_TYPELESS; d.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
  d.Buffer.NumElements = bd.ByteWidth / 4; d.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
  ComPtr<ID3D11UnorderedAccessView> v; HR(dev->CreateUnorderedAccessView(b, &d, &v)); return v;
}
static ComPtr<ID3DBlob> comp(const char* e, const char* t, int leaf) {
  std::string l = std::to_string(leaf);
  D3D_SHADER_MACRO m[2] = {{"LEAF", l.c_str()}, {nullptr, nullptr}};
  ComPtr<ID3DBlob> b, er;
  if (FAILED(D3DCompile(kHlsl, strlen(kHlsl), "cull", m, nullptr, e, t, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &er))) { printf("%s: %s\n", e, er ? (char*)er->GetBufferPointer() : "?"); exit(3); }
  return b;
}
static ComPtr<ID3D11ComputeShader> cs(const char* e, int leaf) {
  auto b = comp(e, "cs_5_0", leaf); ComPtr<ID3D11ComputeShader> s;
  HR(dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s)); return s;
}

struct DrawRec { float T[3]; uint32_t tris, tri0, grp0, first, slot; float N[4]; uint32_t vb, vbNext, verts; float lod; };
struct FrameCB { float X[4], Y[4], W[4], lodZero[4], sl[4][4]; uint32_t G, nDraws, p0, p1; };
static_assert(sizeof(DrawRec) == 64 && sizeof(FrameCB) == 144, "layout");

struct Target { ComPtr<ID3D11Texture2D> c, d, cs, ds; ComPtr<ID3D11RenderTargetView> rtv; ComPtr<ID3D11DepthStencilView> dsv; };
static Target target() {
  Target t;
  D3D11_TEXTURE2D_DESC d{VW, VH, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
  HR(dev->CreateTexture2D(&d, nullptr, &t.c)); HR(dev->CreateRenderTargetView(t.c.Get(), nullptr, &t.rtv));
  auto s = d; s.Usage = D3D11_USAGE_STAGING; s.BindFlags = 0; s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  HR(dev->CreateTexture2D(&s, nullptr, &t.cs));
  d.Format = DXGI_FORMAT_R32_TYPELESS; d.BindFlags = D3D11_BIND_DEPTH_STENCIL; HR(dev->CreateTexture2D(&d, nullptr, &t.d));
  D3D11_DEPTH_STENCIL_VIEW_DESC v{}; v.Format = DXGI_FORMAT_D32_FLOAT; v.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
  HR(dev->CreateDepthStencilView(t.d.Get(), &v, &t.dsv));
  s.Format = DXGI_FORMAT_R32_TYPELESS; HR(dev->CreateTexture2D(&s, nullptr, &t.ds));
  return t;
}
static std::vector<uint32_t> readTex(ID3D11Texture2D* a, ID3D11Texture2D* s) {
  ctx->CopyResource(s, a); D3D11_MAPPED_SUBRESOURCE m; HR(ctx->Map(s, 0, D3D11_MAP_READ, 0, &m));
  std::vector<uint32_t> o((size_t)VW * VH);
  for (UINT y = 0; y < VH; ++y) memcpy(&o[(size_t)y * VW], (char*)m.pData + (size_t)y * m.RowPitch, VW * 4);
  ctx->Unmap(s, 0); return o;
}
static std::vector<uint32_t> readBuf(ID3D11Buffer* b) {
  D3D11_BUFFER_DESC d; b->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.MiscFlags = 0; d.StructureByteStride = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ComPtr<ID3D11Buffer> s; HR(dev->CreateBuffer(&d, nullptr, &s)); ctx->CopyResource(s.Get(), b);
  D3D11_MAPPED_SUBRESOURCE m; HR(ctx->Map(s.Get(), 0, D3D11_MAP_READ, 0, &m));
  std::vector<uint32_t> o(d.ByteWidth / 4); memcpy(o.data(), m.pData, o.size() * 4); ctx->Unmap(s.Get(), 0); return o;
}

static std::vector<Patch> patches;
static std::vector<Draw> draws;
static uint8_t cb10[2][224], cb11[2][784];
static bool load(const char* p) {
  FILE* f = fopen(p, "rb");
  if (!f) return false;
  char mg[4]; uint32_t h[3];
  bool ok = fread(mg, 4, 1, f) == 1 && !memcmp(mg, "CCR1", 4) && fread(h, 12, 1, f) == 1;
  for (int v = 0; ok && v < 2; ++v) ok = fread(cb10[v], 224, 1, f) == 1 && fread(cb11[v], 784, 1, f) == 1;
  if (!ok) { fclose(f); return false; }
  patches.resize(h[0]); draws.resize(h[1]);
  for (auto& q : patches) {
    uint32_t n[2]; ok = ok && fread(n, 8, 1, f) == 1; if (!ok) break;
    q.v.resize(n[0]); q.idx.resize(n[1]);
    ok = fread(q.v.data(), 36, n[0], f) == n[0] && fread(q.idx.data(), 4, n[1], f) == n[1];
  }
  for (auto& d : draws) ok = ok && fread(&d, sizeof d, 1, f) == 1;
  fclose(f); return ok;
}

// one method: its static pool
struct Method {
  std::string name; bool tri = false;
  ComPtr<ID3D11ShaderResourceView> idx, box, vtx;
  ComPtr<ID3D11ComputeShader> a, b, scan, scat;
  double poolMB = 0, outMB = 0;
};
static uint8_t quantLo(float v, float lo, float st) { float q = st > 0 ? std::clamp(std::floor((v - lo) / st), 0.f, 255.f) : 0; while (q > 0 && lo + q * st > v) --q; return (uint8_t)q; }
static uint8_t quantHi(float v, float lo, float st) { float q = st > 0 ? std::clamp(std::ceil((v - lo) / st), 0.f, 255.f) : 0; while (q < 255 && lo + q * st < v) ++q; return (uint8_t)q; }
static std::vector<uint8_t> boxesFor(int leaf, uint32_t ng) {
  const int leaves = 256 / leaf, gbytes = 48 + leaves * 6;
  std::vector<uint8_t> o((size_t)ng * gbytes + 8);
  for (auto& q : patches) {
    if (!q.pooled) continue;
    const auto& nx = patches[q.next].v; const uint32_t t = (uint32_t)q.idx.size() / 3;
    auto bound = [&](uint32_t a, uint32_t b, float* lo, float* hi) {
      for (int k = 0; k < 3; ++k) { lo[k] = 1e30f; hi[k] = -1e30f; }
      for (uint32_t i = a * 3; i < std::min(b, t) * 3; ++i) {
        const Vtx& v = q.v[q.idx[i]];
        for (int k = 0; k < 3; ++k) { float m = nx[v.next].P[k] + q.N[k]; lo[k] = std::min({lo[k], v.P[k], m}); hi[k] = std::max({hi[k], v.P[k], m}); }
      }
    };
    for (uint32_t g = 0; g * 256 < t; ++g) {
      uint8_t* w = &o[(size_t)(q.grp0 + g) * gbytes]; float lo[3], hi[3], st[3];
      bound(g * 256, g * 256 + 256, lo, hi); memcpy(w, lo, 12); memcpy(w + 12, hi, 12);
      for (int k = 0; k < 3; ++k) st[k] = (hi[k] - lo[k]) / 255;
      auto put = [&](uint8_t* p, uint32_t a, uint32_t n) {
        if (a >= t) return;
        float l[3], h[3]; bound(a, a + n, l, h);
        for (int k = 0; k < 3; ++k) { p[k] = quantLo(l[k], lo[k], st[k]); p[3 + k] = quantHi(h[k], lo[k], st[k]); }
      };
      for (int j = 0; j < 4; ++j) put(w + 24 + j * 6, g * 256 + j * 64, 64);
      for (int j = 0; j < leaves; ++j) put(w + 48 + j * 6, g * 256 + j * leaf, leaf);
    }
  }
  return o;
}

static LARGE_INTEGER qf;
static double now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return (double)t.QuadPart * 1e3 / (double)qf.QuadPart; }
static double pct(std::vector<double> v, double p) { if (v.empty()) return 0; std::sort(v.begin(), v.end()); return v[(size_t)std::floor(p * (v.size() - 1) + .5)]; }
// median of the paired differences a - b; 95 % interval by a bootstrap over blocks of 10 neighbouring rounds
static void paired(const std::vector<double>& a, const std::vector<double>& b, double& med, double& lo, double& hi) {
  std::vector<double> d(a.size());
  for (size_t i = 0; i < d.size(); ++i) d[i] = a[i] - b[i];
  med = pct(d, .5);
  std::mt19937 r(7); size_t nb = std::max<size_t>(1, d.size() / 10); std::vector<double> m;
  for (int k = 0; k < 1000; ++k) {
    std::vector<double> s;
    for (size_t j = 0; j < nb; ++j) { size_t q = r() % nb; for (size_t i = q * 10; i < std::min(d.size(), q * 10 + 10); ++i) s.push_back(d[i]); }
    m.push_back(pct(s, .5));
  }
  lo = pct(m, .025); hi = pct(m, .975);
}

// the hook's side: DCS's four calls per draw are recorded and replayed after the dispatches
struct RecDraw { uint8_t cb[176]; ID3D11ShaderResourceView* t[2]; ID3D11Buffer* ib; uint32_t count, start; int32_t base, slot; };
static RecDraw rec[1024], cur;
static const Patch* recP[1024];
static uint32_t nRec;
static std::unordered_map<ID3D11Buffer*, const Patch*> pool;
__declspec(noinline) static void HUpdate(const void* p) { memcpy(cur.cb, p, 176); }
__declspec(noinline) static void HSrv(ID3D11ShaderResourceView* const* s) { cur.t[0] = s[0]; cur.t[1] = s[1]; }
__declspec(noinline) static void HIb(ID3D11Buffer* b) { cur.ib = b; }
__declspec(noinline) static void HDraw(UINT n, UINT s, INT b) {
  cur.count = n; cur.start = s; cur.base = b;
  auto it = pool.find(cur.ib); recP[nRec] = it == pool.end() ? nullptr : it->second; rec[nRec++] = cur;
}

// ---- in place (swap, lazy, kept): hooks in the context's own table, the draws expected from the last frame
struct alignas(64) Exp { ID3D11Buffer* ib; ID3D11ShaderResourceView* t[2]; int32_t slot; uint32_t count; float m[24]; DrawRec r; };
struct ExpView { std::vector<Exp> e; std::vector<uint32_t> chunks; uint32_t groups = 0, nChunk = 0, recs = 0; bool uploaded = false; };
static ExpView ev2[2];
using FUpd = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);
using FSrv = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, ID3D11ShaderResourceView* const*);
using FIb = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, DXGI_FORMAT, UINT);
using FDraw = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
static FUpd oUpd; static FSrv oSrv; static FIb oIb; static FDraw oDraw;
static struct Win {
  ExpView* v = nullptr; std::function<void()>* dispatch = nullptr; ID3D11Buffer *ours = nullptr, *args = nullptr, *cb = nullptr;
  bool lazy = false, done = false, oursBound = false, held = false; uint32_t at = 0, swapped = 0, stock = 0;
  ID3D11Buffer* ib = nullptr; DXGI_FORMAT f{}; UINT off = 0; ID3D11ShaderResourceView* t[2] = {}; const void* data = nullptr; float m[24] = {};
} W;
static void STDMETHODCALLTYPE KUpd(ID3D11DeviceContext* c, ID3D11Resource* r, UINT s, const D3D11_BOX* b, const void* p, UINT rp, UINT dp) {
  if (r == W.cb && !b) { memcpy(W.m, (const char*)p + 16, 48); memcpy(W.m + 12, (const char*)p + 112, 48); }
  oUpd(c, r, s, b, p, rp, dp);
}
static void STDMETHODCALLTYPE KSrv(ID3D11DeviceContext* c, UINT s, UINT n, ID3D11ShaderResourceView* const* v) {
  for (UINT i = s; i < s + n && i < 2; ++i) W.t[i] = v[i - s];
  oSrv(c, s, n, v);
}
static void STDMETHODCALLTYPE KIb(ID3D11DeviceContext* c, ID3D11Buffer* b, DXGI_FORMAT f, UINT o) {
  W.ib = b; W.f = f; W.off = o;
  if (W.oursBound) { W.held = true; return; }
  oIb(c, b, f, o);
}
static void STDMETHODCALLTYPE KDraw(ID3D11DeviceContext* c, UINT n, UINT s, INT b) {
  if (!W.done) { W.done = true; (*W.dispatch)(); }
  auto& e = W.v->e; const uint32_t N = (uint32_t)e.size(); Exp* x = nullptr;
  for (uint32_t k = 0; k < N; ++k) { uint32_t i = W.at + k; if (i >= N) i -= N; if (e[i].ib == W.ib) { x = &e[i]; W.at = i + 1 == N ? 0 : i + 1; break; } }
  if (x && x->slot >= 0 && x->count == n && !s && !b && !W.off && W.f == DXGI_FORMAT_R32_UINT && x->t[0] == W.t[0] && x->t[1] == W.t[1] && !memcmp(x->m, W.m, 96)) {
    ++W.swapped;
    if (!W.oursBound) oIb(c, W.ours, DXGI_FORMAT_R32_UINT, 0);
    c->DrawIndexedInstancedIndirect(W.args, 16 + 20 * (UINT)x->slot);
    if (W.lazy) W.oursBound = true; else oIb(c, W.ib, W.f, W.off);
    return;
  }
  ++W.stock;
  if (W.oursBound) { oIb(c, W.ib, W.f, W.off); W.oursBound = W.held = false; }
  oDraw(c, n, s, b);
}

// --fuzz N: the box test of the shader itself on N x 65536 random small patches (far worlds, steep cancellation) against
// the positions DCS's vertex shader computes in single precision, snapped to 1/256 pixel as the rasteriser does. A box
// that was rejected although its points span a sample line on both axes is a hole in the image.
static int fuzzTest(int batches) {
  struct Box { float lo[3], hi[3], T[3], N[3]; }; struct Pt { float P[3], Q[3], f; }; const uint32_t n = 65536, K = 5;
  std::mt19937_64 r(11); auto u = [&](double a, double b) { return a + (b - a) * (double)(r() >> 11) / 9007199254740992.0; };
  auto lg = [&](double a, double b) { return std::exp(u(std::log(a), std::log(b))); }; auto sg = [&] { return (r() & 1) ? 1. : -1.; };
  auto bb = buf((size_t)n * sizeof(Box), SR, nullptr, ST, sizeof(Box)), bm = buf((size_t)n * 4, UA, nullptr, ST, 4), bc = buf(sizeof(FrameCB), CBB, nullptr);
  auto sb = srvS(bb.Get()); auto um = uavS(bm.Get()); auto sh = cs("csFuzz", 8);
  std::vector<Box> B(n); std::vector<Pt> P((size_t)n * K); uint64_t rej = 0, hole = 0, visible = 0;
  for (int b = 0; b < batches; ++b) {
    const double far_ = lg(10, 400000); double E[3] = {sg() * lg(1, far_), sg() * lg(1, far_), sg() * lg(1, far_)};
    double ya = u(0, 6.2831853), pi = u(-1.4, 1.4), fx = u(.8, 4), fy = u(.8, 4); FrameCB f{};
    double F3[3] = {std::cos(pi) * std::sin(ya), std::sin(pi), std::cos(pi) * std::cos(ya)}, R3[3] = {std::cos(ya), 0, -std::sin(ya)};
    double U3[3] = {F3[1] * R3[2] - F3[2] * R3[1], F3[2] * R3[0] - F3[0] * R3[2], F3[0] * R3[1] - F3[1] * R3[0]}; double wx = 0, wy = 0, ww = 0;
    for (int k = 0; k < 3; ++k) { f.X[k] = (float)(fx * R3[k]); f.Y[k] = (float)(fy * U3[k]); f.W[k] = (float)F3[k]; wx -= f.X[k] * E[k]; wy -= f.Y[k] * E[k]; ww -= f.W[k] * E[k]; }
    f.X[3] = (float)wx; f.Y[3] = (float)wy; f.W[3] = (float)ww;
    for (uint32_t i = 0; i < n; ++i) {
      const double z = lg(.2, 60000), x = u(-1.05, 1.05) * z / fx, y = u(-1.05, 1.05) * z / fy, px = lg(1e-4, 3) * z / (fx * 312); Box& o = B[i];
      for (int k = 0; k < 3; ++k) {
        const double c = E[k] + F3[k] * z + R3[k] * x + U3[k] * y; o.T[k] = (float)(r() % 4 ? std::floor((c + u(-2000, 2000)) / 256) * 256 : sg() * lg(1, 500000)); o.N[k] = (float)(r() % 3 ? u(-2000, 2000) : 0);
        o.lo[k] = 1e30f; o.hi[k] = -1e30f; const double ext = (r() % 3) ? px : px * .01;
        for (uint32_t j = 0; j < K; ++j) {
          Pt& p = P[(size_t)i * K + j]; p.f = (r() & 1) ? (float)u(0, 1) : (float)(r() & 1); p.P[k] = (float)(c - o.T[k] + ext * u(-.5, .5)); p.Q[k] = (float)(c - o.T[k] - o.N[k] + ext * u(-.5, .5));
          volatile float m = p.Q[k] + o.N[k]; o.lo[k] = std::min({o.lo[k], p.P[k], (float)m}); o.hi[k] = std::max({o.hi[k], p.P[k], (float)m});
        }
      }
      for (uint32_t j = 1; j < K; ++j) P[(size_t)i * K + j].f = P[(size_t)i * K].f;
    }
    ctx->UpdateSubresource(bb.Get(), 0, nullptr, B.data(), 0, 0); ctx->UpdateSubresource(bc.Get(), 0, nullptr, &f, 0, 0);
    ctx->CSSetShader(sh.Get(), nullptr, 0); ctx->CSSetConstantBuffers(0, 1, bc.GetAddressOf()); ctx->CSSetShaderResources(3, 1, sb.GetAddressOf()); ctx->CSSetUnorderedAccessViews(0, 1, um.GetAddressOf(), nullptr); ctx->Dispatch(n / 64, 1, 1);
    auto m = readBuf(bm.Get());
    for (uint32_t i = 0; i < n; ++i) {
      double mn[2] = {1e300, 1e300}, mx[2] = {-1e300, -1e300}; int front = 0;
      for (uint32_t j = 0; j < K; ++j) {
        const Pt& p = P[(size_t)i * K + j]; volatile float w[3], a, d[3];
        for (int k = 0; k < 3; ++k) { volatile float nl = p.Q[k] + B[i].N[k]; a = p.P[k] - nl; a = p.f * a; a = a + nl; w[k] = a + B[i].T[k]; }
        const float* rows[3] = {f.X, f.Y, f.W};
        for (int k = 0; k < 3; ++k) { a = w[0] * rows[k][0]; volatile float q = w[1] * rows[k][1]; a = a + q; q = w[2] * rows[k][2]; a = a + q; d[k] = a + rows[k][3]; }
        if (d[2] <= 0) continue;
        ++front; const double s[2] = {std::round((312 + 312 * (double)d[0] / d[2]) * 256) / 256, std::round((308 - 308 * (double)d[1] / d[2]) * 256) / 256};
        for (int k = 0; k < 2; ++k) { mn[k] = std::min(mn[k], s[k]); mx[k] = std::max(mx[k], s[k]); }
      }
      const double size[2] = {624, 616}; bool line = front > 0;
      for (int k = 0; k < 2; ++k) line = line && std::max(0., std::ceil(mn[k] - .5)) <= std::min(size[k] - 1, std::floor(mx[k] - .5));
      visible += line; rej += m[i] != 0; hole += m[i] && line;
    }
  }
  printf("fuzz: %llu boxes, %llu span a sample line on both axes, %llu rejected, %llu HOLES\n", (unsigned long long)n * batches, (unsigned long long)visible, (unsigned long long)rej, (unsigned long long)hole);
  return hole ? 11 : 0;
}

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 3) { printf("usage: compute_cull_bench SCENE.ccr SURF_VS.dxbc [--reps N] [--cpu-reps N] [--min-tris N] [--verify-only] [--warp]\n"); return 1; }
  int reps = 300, cpuReps = 400; uint32_t minTris = 1024; bool verifyOnly = false, warp = false; int cams = 40, fz = 0;
  for (int i = 3; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--reps") reps = atoi(argv[++i]);
    else if (a == "--cpu-reps") cpuReps = atoi(argv[++i]);
    else if (a == "--min-tris") minTris = (uint32_t)atoi(argv[++i]);
    else if (a == "--cams") cams = atoi(argv[++i]);
    else if (a == "--fuzz") fz = atoi(argv[++i]);
    else if (a == "--verify-only") verifyOnly = true;
    else if (a == "--warp") warp = true;
  }
  QueryPerformanceFrequency(&qf);
  if (!load(argv[1])) { printf("cannot read %s\n", argv[1]); return 5; }
  std::vector<uint8_t> vsb;
  { FILE* f = fopen(argv[2], "rb"); if (!f) return 5; fseek(f, 0, SEEK_END); vsb.resize(ftell(f)); rewind(f); if (fread(vsb.data(), 1, vsb.size(), f) != vsb.size()) return 5; fclose(f); }
  ComPtr<IDXGIFactory4> fac; HR(CreateDXGIFactory1(IID_PPV_ARGS(&fac)));
  ComPtr<IDXGIAdapter1> ad; DXGI_ADAPTER_DESC1 dd{};
  if (warp) { HR(fac->EnumWarpAdapter(IID_PPV_ARGS(&ad))); ad->GetDesc1(&dd); }
  else for (UINT i = 0; fac->EnumAdapters1(i, &ad) == S_OK; ++i) { ad->GetDesc1(&dd); if (dd.VendorId == 0x10DE) break; ad.Reset(); }
  if (!ad) return 4;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  HR(D3D11CreateDevice(ad.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx));
  printf("scene %s, adapter %ls\n", argv[1], dd.Description);

  if (fz) return fuzzTest(fz);

  // ---- stock resources; the pool holds the patches drawn with at least --min-tris triangles
  for (auto& q : patches) {
    q.vb = buf(q.v.size() * 36, SR, q.v.data(), ST, 36, D3D11_USAGE_IMMUTABLE); q.srv = srvS(q.vb.Get());
    q.ib = buf(q.idx.size() * 4, D3D11_BIND_INDEX_BUFFER, q.idx.data(), 0, 0, D3D11_USAGE_IMMUTABLE);
  }
  for (auto& d : draws) {
    auto& q = patches[d.patch]; float N[3] = {F(d.cb0, 1, 3), F(d.cb0, 2, 3), F(d.cb0, 3, 3)};
    if (d.count / 3 < minTris) continue;
    if (q.next >= 0 && (q.next != (int)d.next || memcmp(q.N, N, 12))) { printf("a patch with two next surfaces\n"); return 6; }
    q.next = (int)d.next; memcpy(q.N, N, 12); q.pooled = true;
  }
  uint32_t nv = 0, nt = 0, ng = 0;
  std::vector<Vtx> mv; std::vector<uint32_t> mi, mi21;
  for (auto& q : patches) { q.vbOff = nv; nv += (uint32_t)q.v.size(); mv.insert(mv.end(), q.v.begin(), q.v.end()); }
  for (auto& q : patches) {
    if (!q.pooled) continue;
    const uint32_t t = (uint32_t)q.idx.size() / 3; q.tri0 = nt; q.grp0 = ng; nt += t; ng += (t + 255) / 256;
    mi.insert(mi.end(), q.idx.begin(), q.idx.end()); pool[q.ib.Get()] = &q;
    if (q.v.size() > 1u << 21) { printf("patch of %zu vertices: 21-bit indices do not fit\n", q.v.size()); return 7; }
    for (uint32_t k = 0; k < t; ++k) { const uint32_t* p = &q.idx[k * 3]; mi21.push_back(p[0] | p[1] << 21); mi21.push_back(p[1] >> 11 | p[2] << 10); }
  }
  auto i21 = buf(mi21.size() * 4, SR, mi21.data(), RAW), i32 = buf(mi.size() * 4, SR, mi.data(), RAW);
  auto mvb = buf((size_t)nv * 36, SR, mv.data(), ST, 36);
  std::vector<Method> M(4); const int lf[3] = {4, 8, 16}; auto scan = cs("csScan", 8);
  M[0].name = "tri"; M[0].tri = true; M[0].a = cs("csVert", 8); M[0].b = cs("csTri", 8); M[0].scan = scan; M[0].scat = cs("csScatterT", 8);
  M[0].idx = srvR(i32.Get()); M[0].vtx = srvS(mvb.Get()); M[0].poolMB = (nt * 12.0 + nv * 44.0) / 1048576;
  for (int k = 0; k < 3; ++k) {
    auto& m = M[k + 1]; m.name = "c" + std::to_string(lf[k]); auto o = boxesFor(lf[k], ng);
    m.box = srvR(buf(o.size(), SR, o.data(), RAW).Get()); m.idx = srvR(i21.Get());
    m.a = cs("csCluster", lf[k]); m.scan = scan; m.scat = cs("csScatterC", lf[k]); m.poolMB = (nt * 8.0 + o.size()) / 1048576;
  }

  // ---- per view: DCS's draw list; the transient buffers serve both views in turn
  std::vector<uint32_t> list[2]; uint32_t viewTris[2] = {}, maxG = 0, maxT = 0, pooledTris = 0;
  for (uint32_t i = 0; i < draws.size(); ++i) list[draws[i].view].push_back(i);
  for (int v = 0; v < 2; ++v) {
    uint32_t g = 0, t = 0;
    for (uint32_t i : list[v]) { uint32_t n = draws[i].count / 3; viewTris[v] += n; if (n >= minTris) { g += (n + 255) / 256; t += n; } }
    maxG = std::max(maxG, g); maxT = std::max(maxT, t); pooledTris += t;
  }
  double us[2] = {}; for (auto& d : draws) us[d.view] += d.us;
  printf("draws %zu + %zu, triangles %u + %u (%.2f %% in culled draws); DCS's GPU stamps of these draws %.0f + %.0f us\n", list[0].size(), list[1].size(), viewTris[0], viewTris[1], 100.0 * pooledTris / (viewTris[0] + viewTris[1]), us[0], us[1]);
  auto bMask = buf((size_t)maxG * 32, UA, nullptr, ST, 4), bCnt = buf((size_t)maxG * 8, UA, nullptr, ST, 8), bOff = buf((size_t)maxG * 4, UA, nullptr, ST, 4);
  auto bArgs = buf(16 + 20 * 1024, UA, nullptr, RAW | D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS), bOut = buf((size_t)maxT * 12, UA | D3D11_BIND_INDEX_BUFFER, nullptr, RAW);
  auto bLive = buf((size_t)maxG * 8, UA, nullptr, ST, 8), bScr = buf((size_t)nv * 8, UA, nullptr, ST, 8);
  ComPtr<ID3D11UnorderedAccessView> U[7] = {uavS(bMask.Get()), uavS(bCnt.Get()), uavS(bOff.Get()), uavR(bArgs.Get()), uavR(bOut.Get()), uavS(bLive.Get()), uavS(bScr.Get())};
  const auto DYN = D3D11_USAGE_DYNAMIC;
  auto dRec = buf(1024 * 64, SR, nullptr, ST, 64, DYN), dChunk = buf(((size_t)maxG + 1024) * 8, SR, nullptr, ST, 8, DYN), dV = buf(((size_t)nv / 256 + 1024) * 8, SR, nullptr, ST, 8, DYN);
  auto sRec = srvS(dRec.Get()), sChunk = srvS(dChunk.Get()), sV = srvS(dV.Get());
  auto fcb = buf(sizeof(FrameCB), CBB, nullptr, 0, 0, DYN), b0 = buf(176, CBB, nullptr);
  ComPtr<ID3D11Buffer> b10[2], b11[2];
  for (int v = 0; v < 2; ++v) { b10[v] = buf(224, CBB, cb10[v]); b11[v] = buf(784, CBB, cb11[v]); }
  ComPtr<ID3D11VertexShader> vs; HR(dev->CreateVertexShader(vsb.data(), vsb.size(), nullptr, &vs));
  ComPtr<ID3D11PixelShader> ps; { auto b = comp("psMain", "ps_5_0", 8); HR(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &ps)); }
  Target tg[2] = {target(), target()};
  ComPtr<ID3D11RasterizerState> rs; { D3D11_RASTERIZER_DESC r{}; r.FillMode = D3D11_FILL_SOLID; r.CullMode = D3D11_CULL_NONE; r.DepthClipEnable = TRUE; HR(dev->CreateRasterizerState(&r, &rs)); }
  ComPtr<ID3D11DepthStencilState> dss; { D3D11_DEPTH_STENCIL_DESC d{}; d.DepthEnable = TRUE; d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; d.DepthFunc = D3D11_COMPARISON_GREATER; HR(dev->CreateDepthStencilState(&d, &dss)); }

  const DXGI_FORMAT R32 = DXGI_FORMAT_R32_UINT;
  auto bindView = [&](int v) {
    D3D11_VIEWPORT vp{0, 0, (float)VW, (float)VH, 0, 1};
    ctx->RSSetViewports(1, &vp); ctx->RSSetState(rs.Get()); ctx->OMSetDepthStencilState(dss.Get(), 0); ctx->OMSetRenderTargets(1, tg[v].rtv.GetAddressOf(), tg[v].dsv.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->IASetInputLayout(nullptr); ctx->VSSetShader(vs.Get(), nullptr, 0); ctx->PSSetShader(ps.Get(), nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, b0.GetAddressOf()); ctx->VSSetConstantBuffers(10, 1, b10[v].GetAddressOf()); ctx->VSSetConstantBuffers(11, 1, b11[v].GetAddressOf());
  };
  auto stockView = [&](int v) {
    bindView(v);
    for (uint32_t i : list[v]) {
      const Draw& d = draws[i]; ID3D11ShaderResourceView* s[2] = {patches[d.patch].srv.Get(), patches[d.next].srv.Get()};
      ctx->UpdateSubresource(b0.Get(), 0, nullptr, d.cb0, 0, 0); ctx->VSSetShaderResources(0, 2, s);
      ctx->IASetIndexBuffer(patches[d.patch].ib.Get(), R32, 0); ctx->DrawIndexed(d.count, 0, 0);
    }
  };
  auto cullView = [&](const Method& m, int v, bool drawToo) {
    bindView(v); nRec = 0;
    for (uint32_t i : list[v]) {
      const Draw& d = draws[i]; ID3D11ShaderResourceView* s[2] = {patches[d.patch].srv.Get(), patches[d.next].srv.Get()};
      HUpdate(d.cb0); HSrv(s); HIb(patches[d.patch].ib.Get()); HDraw(d.count, 0, 0);
    }
    D3D11_MAPPED_SUBRESOURCE mr, mc, mf, mV{};
    HR(ctx->Map(dRec.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mr)); HR(ctx->Map(dChunk.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mc));
    if (m.tri) HR(ctx->Map(dV.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mV));
    auto* R = (DrawRec*)mr.pData; auto* C = (uint32_t*)mc.pData; auto* V = (uint32_t*)mV.pData;
    uint32_t n = 0, g = 0, c = 0, vc = 0;
    for (uint32_t i = 0; i < nRec; ++i) {
      auto& r = rec[i]; const Patch* q = recP[i]; const uint32_t t = r.count / 3, gr = (t + 255) / 256;
      r.slot = -1; if (!q || t < minTris) continue;
      r.slot = (int)n; DrawRec o;
      for (int k = 0; k < 3; ++k) { memcpy(&o.T[k], r.cb + (7 + k) * 16 + 12, 4); o.N[k] = q->N[k]; }
      o.N[3] = 0; o.tris = t; o.tri0 = q->tri0; o.grp0 = q->grp0; o.first = g; o.slot = n; o.vb = q->vbOff; o.vbNext = patches[q->next].vbOff; o.verts = (uint32_t)q->v.size(); memcpy(&o.lod, r.cb, 4);
      R[n] = o;
      if (m.tri) {
        for (uint32_t k = 0; k < gr; ++k, ++c) { C[2 * c] = n; C[2 * c + 1] = k; }
        for (uint32_t k = 0; k < o.verts; k += 256, ++vc) { V[2 * vc] = n; V[2 * vc + 1] = k; }
      } else for (uint32_t k = 0; k < gr; k += 64, ++c) { C[2 * c] = n; C[2 * c + 1] = k; }
      g += gr; ++n;
    }
    ctx->Unmap(dRec.Get(), 0); ctx->Unmap(dChunk.Get(), 0); if (m.tri) ctx->Unmap(dV.Get(), 0);
    FrameCB f{}; memcpy(f.X, cb11[v] + 320, 16); memcpy(f.Y, cb11[v] + 336, 16); memcpy(f.W, cb11[v] + 368, 16); memcpy(f.lodZero, cb10[v] + 144, 16); memcpy(f.sl, cb11[v] + 720, 64); f.G = g; f.nDraws = n;
    HR(ctx->Map(fcb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mf)); memcpy(mf.pData, &f, sizeof f); ctx->Unmap(fcb.Get(), 0);
    // what DCS may have on the compute stage: saved and put back
    ComPtr<ID3D11ComputeShader> oS; ID3D11ShaderResourceView* oR[7]; ID3D11UnorderedAccessView* oU[7]; ID3D11Buffer* oB;
    ctx->CSGetShader(&oS, nullptr, nullptr); ctx->CSGetShaderResources(0, 7, oR); ctx->CSGetUnorderedAccessViews(0, 7, oU); ctx->CSGetConstantBuffers(0, 1, &oB);
    ctx->IASetIndexBuffer(nullptr, R32, 0);
    const UINT ini[4] = {0, 1, 1, 0}; const D3D11_BOX bx{0, 0, 0, 16, 1, 1}; ctx->UpdateSubresource(bArgs.Get(), 0, &bx, ini, 0, 0);
    ID3D11ShaderResourceView* sr[7] = {sRec.Get(), sChunk.Get(), m.idx.Get(), nullptr, m.box.Get(), m.vtx.Get(), m.tri ? sV.Get() : nullptr};
    ID3D11UnorderedAccessView* ua[7]; for (int k = 0; k < 7; ++k) ua[k] = U[k].Get(); if (!m.tri) ua[6] = nullptr;
    ctx->CSSetShaderResources(0, 7, sr); ctx->CSSetUnorderedAccessViews(0, 7, ua, nullptr); ctx->CSSetConstantBuffers(0, 1, fcb.GetAddressOf());
    ctx->CSSetShader(m.a.Get(), nullptr, 0); ctx->Dispatch(m.tri ? vc : c, 1, 1);
    if (m.tri) { ctx->CSSetShader(m.b.Get(), nullptr, 0); ctx->Dispatch(c, 1, 1); }
    ctx->CSSetShader(m.scan.Get(), nullptr, 0); ctx->Dispatch(1, 1, 1);
    ID3D11UnorderedAccessView* none = nullptr; ctx->CSSetUnorderedAccessViews(3, 1, &none, nullptr);   // UAV or argument buffer, not both
    ctx->CSSetShader(m.scat.Get(), nullptr, 0); ctx->DispatchIndirect(bArgs.Get(), 0);
    ctx->CSSetUnorderedAccessViews(0, 7, oU, nullptr); ctx->CSSetShaderResources(0, 7, oR); ctx->CSSetConstantBuffers(0, 1, &oB); ctx->CSSetShader(oS.Get(), nullptr, 0);
    for (auto* p : oR) if (p) p->Release();
    for (auto* p : oU) if (p) p->Release();
    if (oB) oB->Release();
    if (!drawToo) return;
    bool ours = false;
    for (uint32_t i = 0; i < nRec; ++i) {
      const auto& r = rec[i]; ctx->UpdateSubresource(b0.Get(), 0, nullptr, r.cb, 0, 0); ctx->VSSetShaderResources(0, 2, r.t);
      if (r.slot < 0) { ctx->IASetIndexBuffer(r.ib, R32, 0); ctx->DrawIndexed(r.count, r.start, r.base); ours = false; continue; }
      if (!ours) { ctx->IASetIndexBuffer(bOut.Get(), R32, 0); ours = true; }
      ctx->DrawIndexedInstancedIndirect(bArgs.Get(), 16 + 20 * (UINT)r.slot);
    }
    if (ours) ctx->IASetIndexBuffer(rec[nRec - 1].ib, R32, 0);
  };
  // ---- in place: what the engine would know from the last frame, then one view
  for (int v = 0; v < 2; ++v) {
    auto& x = ev2[v];
    for (uint32_t i : list[v]) {
      const Draw& d = draws[i]; const Patch& q = patches[d.patch]; const uint32_t t = d.count / 3, gr = (t + 255) / 256; Exp e{};
      e.ib = q.ib.Get(); e.t[0] = q.srv.Get(); e.t[1] = patches[d.next].srv.Get(); e.count = d.count; e.slot = -1;
      memcpy(e.m, d.cb0 + 16, 48); memcpy(e.m + 12, d.cb0 + 112, 48);
      if (t >= minTris) {
        e.slot = (int)x.recs; for (int k = 0; k < 3; ++k) { e.r.T[k] = F(d.cb0, 7 + k, 3); e.r.N[k] = q.N[k]; }
        e.r.tris = t; e.r.tri0 = q.tri0; e.r.grp0 = q.grp0; e.r.first = x.groups; e.r.slot = x.recs; e.r.vb = q.vbOff; e.r.vbNext = patches[q.next].vbOff; e.r.verts = (uint32_t)q.v.size(); memcpy(&e.r.lod, d.cb0, 4);
        for (uint32_t k = 0; k < gr; k += 64, ++x.nChunk) { x.chunks.push_back(x.recs); x.chunks.push_back(k); }
        x.groups += gr; ++x.recs;
      }
      x.e.push_back(e);
    }
  }
  ComPtr<ID3D11Buffer> kRec[2], kChunk[2]; ComPtr<ID3D11ShaderResourceView> kRecS[2], kChunkS[2];
  for (int v = 0; v < 2; ++v) { kRec[v] = buf(1024 * 64, SR, nullptr, ST, 64, DYN); kChunk[v] = buf(((size_t)maxG + 1024) * 8, SR, nullptr, ST, 8, DYN); kRecS[v] = srvS(kRec[v].Get()); kChunkS[v] = srvS(kChunk[v].Get()); }
  const int kS[4] = {48, 25, 19, 12};   // UpdateSubresource, VSSetShaderResources, IASetIndexBuffer, DrawIndexed (d3d11.h order)
  void* const kH[4] = {(void*)&KUpd, (void*)&KSrv, (void*)&KIb, (void*)&KDraw};
  size_t lost = 0, swapped = 0, notSwapped = 0;
  auto inPlace = [&](int v, bool lazy, bool kept) {
    const Method& m = M[2]; ExpView& x = ev2[v];
    std::function<void()> dispatch = [&] {
      D3D11_MAPPED_SUBRESOURCE mr;
      if (!kept || !x.uploaded) {
        HR(ctx->Map(kRec[v].Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mr)); auto* R = (DrawRec*)mr.pData;
        for (auto& e : x.e) if (e.slot >= 0) R[e.slot] = e.r;
        ctx->Unmap(kRec[v].Get(), 0);
        HR(ctx->Map(kChunk[v].Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mr)); memcpy(mr.pData, x.chunks.data(), x.chunks.size() * 4); ctx->Unmap(kChunk[v].Get(), 0);
        x.uploaded = true;
      }
      FrameCB f{}; memcpy(f.X, cb11[v] + 320, 16); memcpy(f.Y, cb11[v] + 336, 16); memcpy(f.W, cb11[v] + 368, 16); memcpy(f.lodZero, cb10[v] + 144, 16); memcpy(f.sl, cb11[v] + 720, 64); f.G = x.groups; f.nDraws = x.recs;
      HR(ctx->Map(fcb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mr)); memcpy(mr.pData, &f, sizeof f); ctx->Unmap(fcb.Get(), 0);
      ComPtr<ID3D11ComputeShader> oS; ID3D11ShaderResourceView* oR[7]; ID3D11UnorderedAccessView* oU[7]; ID3D11Buffer* oB;
      ctx->CSGetShader(&oS, nullptr, nullptr); ctx->CSGetShaderResources(0, 7, oR); ctx->CSGetUnorderedAccessViews(0, 7, oU); ctx->CSGetConstantBuffers(0, 1, &oB);
      const UINT ini[4] = {0, 1, 1, 0}; const D3D11_BOX bx{0, 0, 0, 16, 1, 1}; oUpd(ctx.Get(), bArgs.Get(), 0, &bx, ini, 0, 0);
      ID3D11ShaderResourceView* sr[7] = {kRecS[v].Get(), kChunkS[v].Get(), m.idx.Get(), nullptr, m.box.Get(), nullptr, nullptr};
      ID3D11UnorderedAccessView* ua[7]; for (int k = 0; k < 7; ++k) ua[k] = k < 6 ? U[k].Get() : nullptr;
      ctx->CSSetShaderResources(0, 7, sr); ctx->CSSetUnorderedAccessViews(0, 7, ua, nullptr); ctx->CSSetConstantBuffers(0, 1, fcb.GetAddressOf());
      ctx->CSSetShader(m.a.Get(), nullptr, 0); ctx->Dispatch(x.nChunk, 1, 1); ctx->CSSetShader(m.scan.Get(), nullptr, 0); ctx->Dispatch(1, 1, 1);
      ID3D11UnorderedAccessView* none = nullptr; ctx->CSSetUnorderedAccessViews(3, 1, &none, nullptr);
      ctx->CSSetShader(m.scat.Get(), nullptr, 0); ctx->DispatchIndirect(bArgs.Get(), 0);
      ctx->CSSetUnorderedAccessViews(0, 7, oU, nullptr); ctx->CSSetShaderResources(0, 7, oR); ctx->CSSetConstantBuffers(0, 1, &oB); ctx->CSSetShader(oS.Get(), nullptr, 0);
      for (auto* p : oR) if (p) p->Release();
      for (auto* p : oU) if (p) p->Release();
      if (oB) oB->Release();
    };
    W = Win{}; W.v = &x; W.dispatch = &dispatch; W.ours = bOut.Get(); W.args = bArgs.Get(); W.cb = b0.Get(); W.lazy = lazy;
    D3D11_PRIMITIVE_TOPOLOGY tp; ctx->IAGetPrimitiveTopology(&tp);      // the table settled, as every arm of the engine does
    const uint32_t zero[44] = {}; ctx->UpdateSubresource(b0.Get(), 0, nullptr, zero, 0, 0);
    void** vt = *(void***)ctx.Get(); void* old[4];
    for (int k = 0; k < 4; ++k) old[k] = vt[kS[k]];
    oUpd = (FUpd)old[0]; oSrv = (FSrv)old[1]; oIb = (FIb)old[2]; oDraw = (FDraw)old[3];
    for (int k = 0; k < 4; ++k) vt[kS[k]] = kH[k];
    stockView(v);
    vt = *(void***)ctx.Get();
    for (int k = 0; k < 4; ++k) { if (vt[kS[k]] == kH[k]) vt[kS[k]] = old[k]; else ++lost; }
    if (W.oursBound) oIb(ctx.Get(), W.ib, W.f, W.off);
    swapped += W.swapped; notSwapped += W.stock;
  };
  auto clear = [&] { const float z[4] = {}; for (auto& t : tg) { ctx->ClearRenderTargetView(t.rtv.Get(), z); ctx->ClearDepthStencilView(t.dsv.Get(), D3D11_CLEAR_DEPTH, 0, 0); } };

  // ---- identity, every arm against stock
  std::vector<uint32_t> rc[2], rd[2]; clear();
  for (int v = 0; v < 2; ++v) { stockView(v); rc[v] = readTex(tg[v].c.Get(), tg[v].cs.Get()); rd[v] = readTex(tg[v].d.Get(), tg[v].ds.Get()); }
  printf("terrain pixels %.1f %% + %.1f %%\n", 100. - 100. * std::count(rd[0].begin(), rd[0].end(), 0u) / (VW * VH), 100. - 100. * std::count(rd[1].begin(), rd[1].end(), 0u) / (VW * VH));
  bool same = true;
  for (auto& m : M) {
    clear(); printf("%-4s", m.name.c_str()); double sv = 0;
    for (int v = 0; v < 2; ++v) {
      cullView(m, v, true); auto a = readBuf(bArgs.Get()); uint32_t n = 0; uint64_t s = 0;
      for (uint32_t i : list[v]) n += draws[i].count / 3 >= minTris;
      for (uint32_t k = 0; k < n; ++k) s += a[4 + 5 * k] / 3;
      sv += (double)s; m.outMB = std::max(m.outMB, s * 12.0 / 1048576);
      auto c = readTex(tg[v].c.Get(), tg[v].cs.Get()), d = readTex(tg[v].d.Get(), tg[v].ds.Get()); size_t dc = 0, dz = 0;
      for (size_t i = 0; i < c.size(); ++i) { dc += c[i] != rc[v][i]; dz += d[i] != rd[v][i]; }
      same = same && !dc && !dz; printf("  view %d: colour %zu, depth %zu px differ; %u live groups", v, dc, dz, a[0]);
    }
    printf("; survivors %.2f %%; pool %.1f MB, survivor indices %.1f MB (worst case %.1f MB)\n", 100 * sv / pooledTris, m.poolMB, m.outMB, maxT * 12.0 / 1048576);
  }
  const char* inN[3] = {"swap", "lazy", "kept"};
  for (int a = 0; a < 3; ++a) {
    clear(); printf("%-4s", inN[a]); swapped = notSwapped = 0;
    for (int v = 0; v < 2; ++v) {
      inPlace(v, a > 0, a > 1);
      auto c = readTex(tg[v].c.Get(), tg[v].cs.Get()), d = readTex(tg[v].d.Get(), tg[v].ds.Get()); size_t dc = 0, dz = 0;
      for (size_t i = 0; i < c.size(); ++i) { dc += c[i] != rc[v][i]; dz += d[i] != rd[v][i]; }
      same = same && !dc && !dz; printf("  view %d: colour %zu, depth %zu px differ", v, dc, dz);
    }
    printf("; draws changed in place %zu, left stock %zu, hooks lost %zu\n", swapped, notSwapped, lost);
  }
  printf("identity: %s\npool: %u triangles in %u groups, up to %u groups a view; %.2f M vertices with the next LOD\n", same ? "bit-identical in every arm" : "DIFFERENT", nt, ng, maxG, nv / 1e6);
  // the same check from other cameras: moved, shifted by fractions of a pixel, zoomed, with another morph centre
  uint8_t k10[2][224], k11[2][784]; memcpy(k10, cb10, sizeof k10); memcpy(k11, cb11, sizeof k11);
  std::mt19937 cr(5); auto rnd = [&](float a, float b) { return a + (b - a) * (float)(cr() % 100001) / 100000.f; };
  auto upload = [&] { for (int v = 0; v < 2; ++v) { ctx->UpdateSubresource(b10[v].Get(), 0, nullptr, cb10[v], 0, 0); ctx->UpdateSubresource(b11[v].Get(), 0, nullptr, cb11[v], 0, 0); } };
  std::vector<std::array<float, 3>> kT(draws.size()); for (size_t i = 0; i < draws.size(); ++i) for (int k = 0; k < 3; ++k) kT[i][k] = F(draws[i].cb0, 7 + k, 3);
  size_t bad = 0, imgs = 0; double cover = 0;
  for (int c = 0; c < cams; ++c) {
    const float mv3[3] = {rnd(-400, 400), rnd(-20, 400), rnd(-400, 400)}, sx = rnd(-200, 200) * 2 / VW, sy = rnd(-200, 200) * 2 / VH, zm = rnd(.5f, 3), lx = rnd(-3000, 3000), lz = rnd(-3000, 3000);
    // every other camera: the same view of a world moved far away, up too (the coordinates round more coarsely)
    const float S[3] = {c & 1 ? 65536.f * (float)(cr() % 9) - 262144.f : 0, c & 1 ? 8192.f * (float)(1 << (cr() % 6)) : 0, c & 1 ? 65536.f * (float)(cr() % 9) - 262144.f : 0};
    for (size_t i = 0; i < draws.size(); ++i) for (int k = 0; k < 3; ++k) { float t = kT[i][k] + S[k]; memcpy(draws[i].cb0 + (7 + k) * 16 + 12, &t, 4); }
    memcpy(cb10, k10, sizeof k10); memcpy(cb11, k11, sizeof k11);
    for (int v = 0; v < 2; ++v) {
      float* m = (float*)(cb11[v] + 320); float* z = (float*)(cb10[v] + 144);   // rows X, Y, Z, W; morph centre
      for (int i = 0; i < 4; ++i) for (int k = 0; k < 3; ++k) m[i * 4 + 3] -= m[i * 4 + k] * (mv3[k] + S[k]);
      for (int k = 0; k < 3; ++k) z[k] += S[k];
      for (int k = 0; k < 4; ++k) { m[k] = m[k] * zm + sx * m[12 + k]; m[4 + k] = m[4 + k] * zm + sy * m[12 + k]; }
      z[0] += lx; z[2] += lz;
    }
    upload(); clear();
    for (int v = 0; v < 2; ++v) { stockView(v); rc[v] = readTex(tg[v].c.Get(), tg[v].cs.Get()); rd[v] = readTex(tg[v].d.Get(), tg[v].ds.Get()); cover += 1 - (double)std::count(rd[v].begin(), rd[v].end(), 0u) / (VW * VH); }
    for (auto& m : M) { clear(); for (int v = 0; v < 2; ++v) { cullView(m, v, true); ++imgs; bad += readTex(tg[v].c.Get(), tg[v].cs.Get()) != rc[v] || readTex(tg[v].d.Get(), tg[v].ds.Get()) != rd[v]; } }
  }
  memcpy(cb10, k10, sizeof k10); memcpy(cb11, k11, sizeof k11); upload();
  for (size_t i = 0; i < draws.size(); ++i) for (int k = 0; k < 3; ++k) memcpy(draws[i].cb0 + (7 + k) * 16 + 12, &kT[i][k], 4);
  if (cams) printf("other cameras: %d, %zu images compared, %zu differ (every other camera in a world moved by up to 262 km); mean terrain cover %.0f %%\n", cams, imgs, bad, 50 * cover / cams);
  if (!same || bad) return 10;
  if (verifyOnly) return 0;

  // ---- GPU time
  struct Arm { std::string n; std::function<void()> f; };
  std::vector<Arm> A; auto st = [&] { stockView(0); stockView(1); };
  A.push_back({"stock", st}); A.push_back({"stockB", st});
  for (auto& m : M) A.push_back({m.name, [&, p = &m] { cullView(*p, 0, true); cullView(*p, 1, true); }});
  for (int a = 0; a < 3; ++a) A.push_back({inN[a], [&, a] { inPlace(0, a > 0, a > 1); inPlace(1, a > 0, a > 1); }});
  for (auto& m : M) A.push_back({m.name + "-cs", [&, p = &m] { cullView(*p, 0, false); cullView(*p, 1, false); }});
  ComPtr<ID3D11Query> dj, ev; D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}; HR(dev->CreateQuery(&qd, &dj));
  qd.Query = D3D11_QUERY_EVENT; HR(dev->CreateQuery(&qd, &ev)); qd.Query = D3D11_QUERY_TIMESTAMP;
  std::vector<ComPtr<ID3D11Query>> q0(A.size()), q1(A.size());
  for (size_t i = 0; i < A.size(); ++i) { HR(dev->CreateQuery(&qd, &q0[i])); HR(dev->CreateQuery(&qd, &q1[i])); }
  auto get = [&](ID3D11Query* q, void* p, UINT n) { while (ctx->GetData(q, p, n, 0) == S_FALSE) YieldProcessor(); };
  auto idle = [&] { ctx->End(ev.Get()); BOOL b = 0; get(ev.Get(), &b, sizeof b); };
  std::vector<std::vector<double>> ms(A.size()); std::mt19937 rng(1); std::vector<size_t> ord(A.size()); std::iota(ord.begin(), ord.end(), (size_t)0);
  for (int r = -30; r < reps; ++r) {
    std::shuffle(ord.begin(), ord.end(), rng); ctx->Begin(dj.Get());
    for (size_t i : ord) { clear(); ctx->End(q0[i].Get()); A[i].f(); ctx->End(q1[i].Get()); }
    ctx->End(dj.Get()); D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{}; get(dj.Get(), &d, sizeof d);
    if (r < 0) continue;
    if (d.Disjoint) { --r; continue; }
    for (size_t i = 0; i < A.size(); ++i) { UINT64 a, b; get(q0[i].Get(), &a, 8); get(q1[i].Get(), &b, 8); ms[i].push_back((double)(b - a) * 1e3 / (double)d.Frequency); }
  }
  printf("GPU, both periphery views, %d rounds in random order\n%-8s %8s %8s %8s   saved against stock: paired median [95 %%]\n", reps, "arm", "median", "p10", "p90");
  for (size_t i = 0; i < A.size(); ++i) { double m, l, h; paired(ms[0], ms[i], m, l, h); printf("%-8s %8.4f %8.4f %8.4f   %+.4f [%+.4f, %+.4f] ms\n", A[i].n.c_str(), pct(ms[i], .5), pct(ms[i], .1), pct(ms[i], .9), m, l, h); }

  // ---- calling thread, the GPU idle before each arm
  // twice: caches warm, and after 256 MB of other memory was walked (DCS does much other work between its two views' passes)
  std::vector<uint64_t> junk(32u << 20, 1); uint64_t sink = 0;
  for (int cold = 0; cold < 2; ++cold) {
    const size_t nc = 9; std::vector<std::vector<double>> cp(nc); std::vector<size_t> co(nc); std::iota(co.begin(), co.end(), (size_t)0); const int n = cold ? cpuReps / 2 : cpuReps;
    for (int r = -50; r < n; ++r) {
      std::shuffle(co.begin(), co.end(), rng);
      for (size_t i : co) {
        clear(); ctx->Flush(); idle();
        if (cold) for (size_t k = 0; k < junk.size(); k += 8) sink += junk[k]++;
        double t = now(); A[i].f(); double e = now() - t; ctx->Flush(); idle(); if (r >= 0) cp[i].push_back(e);
      }
    }
    printf("calling thread, both views (recording, uploads, dispatches, replay), %s caches, %d rounds\n", cold ? "cold" : "warm", n);
    for (size_t i = 0; i < nc; ++i) { double m, l, h; paired(cp[i], cp[0], m, l, h); printf("%-8s %8.4f %8.4f %8.4f   added %+.4f [%+.4f, %+.4f] ms\n", A[i].n.c_str(), pct(cp[i], .5), pct(cp[i], .1), pct(cp[i], .9), m, l, h); }
  }
  if (lost) printf("hooks lost %zu times\n", lost);
  if (sink == 42) printf(" ");
  return 0;
}
