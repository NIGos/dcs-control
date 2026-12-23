// The compute cull's core (compute_cull.h): colour and depth of the culled draws against DCS's own way of drawing, over many
// cameras, on WARP; planted faults that this comparison must see; the boxes against every vertex they stand for; refusals; the
// compute stage left as it was. In QV_CCULL_ONLY=1. Also:
//   QV_CCULL_SCENE=<x.ccr> QV_CCULL_SCENE_VS=<vs.dxbc>  a recorded scene with DCS's own vertex shader (both stay off the repository)
//   QV_CCULL_CAMS=<n>  cameras; QV_CCULL_HW=1  the PC's GPU instead of WARP (the proof WARP cannot give: its driver may round otherwise)
#pragma once
#include <wrl/client.h>

namespace ccoretest {
using namespace ccull;
using Microsoft::WRL::ComPtr;

struct Vtx {
  float P[3];
  uint32_t next;
  float N[3];
  float maxEdge, depth;
};
struct SPatch {
  std::vector<Vtx> v;
  std::vector<uint32_t> ix;
  ComPtr<ID3D11Buffer> vb, ib;
  ComPtr<ID3D11ShaderResourceView> srv;
  bool pooled = false;
  uint32_t grp0 = 0;
  float N[3] = {};
};
struct SDraw {
  uint32_t view, patch, next, count;
  float us;
  uint8_t cb[176];
};
float& At(uint8_t* cb, int row, int k) { return reinterpret_cast<float*>(cb)[row * 4 + k]; }

// The surface shader's arithmetic, read from its instructions (compute_cull_bench, csVert), with its inputs where DCS has them.
const char kSurfVs[] = R"(
struct V { float3 P; uint next; float3 N; float maxEdge; float depth; };
StructuredBuffer<V> a : register(t0); StructuredBuffer<V> b : register(t1);
cbuffer C : register(b0) { float4 r[11]; }; cbuffer F : register(b10) { float4 f10[14]; }; cbuffer G : register(b11) { float4 g[49]; };
void main(uint i : SV_VertexID, out float4 col : COLOR0, out float4 pos : SV_Position, out float3 n : TEXCOORD0) {
  V c = a[i], x = b[c.next]; float3 N = float3(r[1].w, r[2].w, r[3].w), T = float3(r[7].w, r[8].w, r[9].w);
  float3 nl = x.P + N, nw = nl + T - f10[9].xyz; float dn = length(nw);
  float4 s = g[45 + clamp((int)r[0].x, 0, 3)]; float lo = max(s.x, s.z - x.maxEdge), hi = max((s.w - s.x) * .1 + s.x, s.w - x.maxEdge);
  float f = 1 - saturate((dn - lo) / (hi - lo)); float4 w = float4(f * (c.P - nl) + nl + T, 1);
  pos = float4(dot(w, g[20]), dot(w, g[21]), dot(w, g[22]), dot(w, g[23])); col = w; n = c.N; })";
const char kSurfPs[] = "float4 main(float4 c : COLOR0, float4 p : SV_Position, float3 n : TEXCOORD0) : SV_Target { return float4(frac(c.xyz * .0123), saturate(n.y * .5 + .5)); }";
const char kIdPs[] = "float4 main(float4 c : COLOR0, float4 p : SV_Position, float3 n : TEXCOORD0, uint i : SV_PrimitiveID) : SV_Target { return float4(frac(i * float3(.013, .17, .37)), 1); }";

struct Scene {
  ComPtr<ID3D11Device> d;
  ComPtr<ID3D11DeviceContext> c;
  std::vector<SPatch> p;
  std::vector<SDraw> draws;
  uint8_t k10[2][224] = {}, k11[2][784] = {};
  ComPtr<ID3D11VertexShader> vs;
  ComPtr<ID3D11PixelShader> ps, idPs;
  ComPtr<ID3D11Buffer> b0, b10, b11;
  ComPtr<ID3D11RasterizerState> rs;
  ComPtr<ID3D11DepthStencilState> dss;
  ComPtr<ID3D11Texture2D> ct, zt, cs, zs;
  ComPtr<ID3D11RenderTargetView> rtv;
  ComPtr<ID3D11DepthStencilView> dsv;
  UINT w = 624, h = 616;
  Core own;
  Core* core = &own;
  uint64_t tris = 0, kept = 0;  // of the culled draws: before, after

  ComPtr<ID3DBlob> Comp(const char* s, const char* prof) {
    ComPtr<ID3DBlob> b, e;
    chainfast::g_compile(s, strlen(s), "ccore", nullptr, nullptr, "main", prof, 0, 0, &b, &e);
    if (e) printf("%s\n", static_cast<const char*>(e->GetBufferPointer()));
    return b;
  }
  ComPtr<ID3D11Buffer> Buf(size_t n, UINT bind, const void* data, UINT misc = 0, UINT stride = 0, D3D11_USAGE u = D3D11_USAGE_DEFAULT) {
    ComPtr<ID3D11Buffer> b;
    const D3D11_BUFFER_DESC bd{static_cast<UINT>(n), u, bind, u == D3D11_USAGE_STAGING ? UINT(D3D11_CPU_ACCESS_READ) : 0u, misc, stride};
    const D3D11_SUBRESOURCE_DATA sd{data};
    d->CreateBuffer(&bd, data ? &sd : nullptr, &b);
    return b;
  }
  bool Targets(UINT nw, UINT nh) {
    w = nw, h = nh;
    D3D11_TEXTURE2D_DESC t{w, h, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
    d->CreateTexture2D(&t, nullptr, &ct);
    t.Format = DXGI_FORMAT_D32_FLOAT, t.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    d->CreateTexture2D(&t, nullptr, &zt);
    t.Usage = D3D11_USAGE_STAGING, t.BindFlags = 0, t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d->CreateTexture2D(&t, nullptr, &zs);
    t.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d->CreateTexture2D(&t, nullptr, &cs);
    return ct && zt && cs && zs && SUCCEEDED(d->CreateRenderTargetView(ct.Get(), nullptr, &rtv)) && SUCCEEDED(d->CreateDepthStencilView(zt.Get(), nullptr, &dsv));
  }
  bool Device() {
    if (d) return chainfast::LoadCompiler();  // another rig's device (all_levers_test.h)
    const bool hw = getenv("QV_CCULL_HW") != nullptr;
    return SUCCEEDED(D3D11CreateDevice(nullptr, hw ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c)) && chainfast::LoadCompiler();
  }
  void Upload(SPatch& q) {
    q.vb = Buf(q.v.size() * 36, D3D11_BIND_SHADER_RESOURCE, q.v.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 36);
    d->CreateShaderResourceView(q.vb.Get(), nullptr, &q.srv);
    q.ib = Buf(q.ix.size() * 4, D3D11_BIND_INDEX_BUFFER, q.ix.data(), 0, 0, D3D11_USAGE_IMMUTABLE);
  }
  bool Pipeline(const void* code, size_t n) {
    ComPtr<ID3DBlob> v, a = Comp(kSurfPs, "ps_5_0"), i = Comp(kIdPs, "ps_5_0");
    if (!code) v = Comp(kSurfVs, "vs_5_0"), code = v ? v->GetBufferPointer() : nullptr, n = v ? v->GetBufferSize() : 0;
    if (!code || !a || !i) return false;
    d->CreateVertexShader(code, n, nullptr, &vs);
    d->CreatePixelShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &ps);
    d->CreatePixelShader(i->GetBufferPointer(), i->GetBufferSize(), nullptr, &idPs);
    b0 = Buf(176, D3D11_BIND_CONSTANT_BUFFER, nullptr), b10 = Buf(224, D3D11_BIND_CONSTANT_BUFFER, nullptr), b11 = Buf(784, D3D11_BIND_CONSTANT_BUFFER, nullptr);
    D3D11_RASTERIZER_DESC r{D3D11_FILL_SOLID, D3D11_CULL_NONE};
    r.DepthClipEnable = TRUE;
    d->CreateRasterizerState(&r, &rs);
    D3D11_DEPTH_STENCIL_DESC z{TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_GREATER};
    d->CreateDepthStencilState(&z, &dss);
    return vs && ps && idPs && b0 && b10 && b11 && rs && dss && Targets(w, h);
  }
  // Every patch drawn with at least kMinTris triangles into the pool, as the lever would. Returns the refused ones.
  int Fill() {
    int bad = 0;
    for (SDraw& x : draws) {
      SPatch& q = p[x.patch];
      if (q.pooled || x.count / 3 < kMinTris) continue;
      for (int k = 0; k < 3; ++k) q.N[k] = At(x.cb, 1 + k, 3);
      int t = -1;
      if (!core->Take(x.count / 3, q.grp0) || (t = core->Build(c.Get(), q.ib.Get(), x.count / 3, q.srv.Get(), p[x.next].srv.Get(), q.N, q.grp0)) < 0 ||
          core->Poll(c.Get(), t, true) != Core::kGood)
        ++bad;
      else
        q.pooled = true;
    }
    return bad;
  }
  void Start(ID3D11PixelShader* pix) {
    const float zero[4] = {};
    c->ClearRenderTargetView(rtv.Get(), zero), c->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 0, 0);
    const D3D11_VIEWPORT vp{0, 0, float(w), float(h), 0, 1};
    c->RSSetViewports(1, &vp), c->RSSetState(rs.Get()), c->OMSetDepthStencilState(dss.Get(), 0), c->OMSetRenderTargets(1, rtv.GetAddressOf(), dsv.Get());
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST), c->IASetInputLayout(nullptr), c->VSSetShader(vs.Get(), nullptr, 0), c->PSSetShader(pix, nullptr, 0);
    c->VSSetConstantBuffers(0, 1, b0.GetAddressOf()), c->VSSetConstantBuffers(10, 1, b10.GetAddressOf()), c->VSSetConstantBuffers(11, 1, b11.GetAddressOf());
  }
  std::vector<uint32_t> Image() {
    std::vector<uint32_t> o;
    for (auto [a, s] : {std::pair{ct.Get(), cs.Get()}, std::pair{zt.Get(), zs.Get()}}) {
      c->CopyResource(s, a);
      D3D11_MAPPED_SUBRESOURCE m{};
      if (FAILED(c->Map(s, 0, D3D11_MAP_READ, 0, &m))) return {};
      for (UINT y = 0; y < h; ++y) o.insert(o.end(), reinterpret_cast<uint32_t*>(static_cast<char*>(m.pData) + size_t(y) * m.RowPitch), reinterpret_cast<uint32_t*>(static_cast<char*>(m.pData) + size_t(y) * m.RowPitch) + w);
      c->Unmap(s, 0);
    }
    return o;
  }
  // One view, DCS's way or culled. off: added to the culled record's T.x (a planted fault). Draws keep their order.
  std::vector<uint32_t> View(int v, bool cull, float off = 0, ID3D11PixelShader* pix = nullptr) {
    Start(pix ? pix : ps.Get());
    std::vector<CullRec> r;
    std::vector<int> slot(draws.size(), -1);
    if (cull) {
      for (size_t i = 0; i < draws.size(); ++i) {
        SDraw& x = draws[i];
        if (x.view != uint32_t(v) || !p[x.patch].pooled || x.count / 3 < kMinTris) continue;
        slot[i] = int(r.size());
        const float* N = p[x.patch].N;
        r.push_back(CullRec{{At(x.cb, 7, 3) + off, At(x.cb, 8, 3), At(x.cb, 9, 3)}, x.count / 3, {N[0], N[1], N[2]}, p[x.patch].grp0});
        tris += x.count / 3;
      }
      if (!core->Cull(c.Get(), r.data(), uint32_t(r.size()), b11.Get(), w, h)) return {};
    }
    for (size_t i = 0; i < draws.size(); ++i) {
      SDraw& x = draws[i];
      if (x.view != uint32_t(v)) continue;
      ID3D11ShaderResourceView* s[2] = {p[x.patch].srv.Get(), p[x.next].srv.Get()};
      c->UpdateSubresource(b0.Get(), 0, nullptr, x.cb, 0, 0), c->VSSetShaderResources(0, 2, s), c->IASetIndexBuffer(p[x.patch].ib.Get(), DXGI_FORMAT_R32_UINT, 0);
      if (slot[i] >= 0)
        core->DrawOne(c.Get(), slot[i], p[x.patch].ib.Get(), DXGI_FORMAT_R32_UINT, 0);
      else
        c->DrawIndexed(x.count, 0, 0);
    }
    if (cull) {
      const auto a = Read(core->Args());
      for (size_t i = 0; i < r.size(); ++i) kept += a[4 + 5 * i] / 3;
    }
    return Image();
  }
  std::vector<uint32_t> Read(ID3D11Buffer* b) {
    D3D11_BUFFER_DESC bd{};
    b->GetDesc(&bd);
    const auto s = Buf(bd.ByteWidth, 0, nullptr, 0, 0, D3D11_USAGE_STAGING);
    std::vector<uint32_t> o(bd.ByteWidth / 4);
    D3D11_MAPPED_SUBRESOURCE m{};
    c->CopyResource(s.Get(), b);
    if (SUCCEEDED(c->Map(s.Get(), 0, D3D11_MAP_READ, 0, &m))) memcpy(o.data(), m.pData, o.size() * 4), c->Unmap(s.Get(), 0);
    return o;
  }
};

double Height(double x, double z) {
  double y = 0, a = 90, f = 0.0011;
  for (int k = 0; k < 7; ++k, a *= .48, f *= 2.13) y += a * std::sin(x * f + 1.7 * k) * std::cos(z * f * 1.1 + .6 * k);
  return y;
}
// 3 x 3 patches of 2 km, 32,768 triangles each, every one with a coarser next surface of another origin; one patch is small.
bool Synthetic(Scene& s) {
  const int kSide = 129, kNext = 33;
  const double kSize = 2000;
  const auto mesh = [&](int n, double ox, double oy, double oz, double px, double pz) {
    SPatch q;
    for (int j = 0; j < n; ++j)
      for (int i = 0; i < n; ++i) {
        const double x = px + kSize * i / (n - 1), z = pz + kSize * j / (n - 1);
        Vtx v{{float(x - ox), float(Height(x, z) - oy), float(z - oz)}, 0, {float(std::sin(x)), .8f, float(std::cos(z))}, float(kSize / (n - 1) * 1.5), 0};
        v.next = uint32_t(j / 4 * kNext + i / 4);
        q.v.push_back(v);
      }
    for (int j = 0; j + 1 < n; ++j)
      for (int i = 0; i + 1 < n; ++i) {
        const uint32_t a = j * n + i, b = a + 1, c = a + n, d = c + 1;
        for (uint32_t k : {a, c, b, b, c, d}) q.ix.push_back(k);
      }
    if (n == kSide) q.ix.resize(q.ix.size() - 3 * 5);  // a short last group and a short last leaf
    return q;
  };
  for (int k = 0; k < 9; ++k) {
    const double px = (k % 3 - 1.5) * kSize, pz = (k / 3 - 1.5) * kSize, o[3] = {px + 700, 40, pz + 300}, m[3] = {px - 512, -25, pz + 1024};
    s.p.push_back(mesh(kSide, o[0], o[1], o[2], px, pz)), s.p.push_back(mesh(kNext, m[0], m[1], m[2], px, pz));
    if (k == 8) s.p[16].ix.resize(kMinTris * 3 - 3);
    SDraw d{0, uint32_t(k * 2), uint32_t(k * 2 + 1), uint32_t(s.p[k * 2].ix.size())};
    memset(d.cb, 0, 176);
    At(d.cb, 0, 0) = float(k % 4);
    for (int r = 0; r < 3; ++r) At(d.cb, 1 + r, r) = At(d.cb, 7 + r, r) = 1, At(d.cb, 1 + r, 3) = float(m[r] - o[r]), At(d.cb, 7 + r, 3) = float(o[r]);
    At(d.cb, 10, 3) = 1;
    s.draws.push_back(d);
  }
  for (int l = 0; l < 4; ++l) At(s.k11[0], 45 + l, 0) = 200.f, At(s.k11[0], 45 + l, 2) = 800.f + 300 * l, At(s.k11[0], 45 + l, 3) = 3000.f + 500 * l;
  for (SPatch& q : s.p) s.Upload(q);
  return true;
}
bool Recorded(Scene& s, const char* path, std::vector<uint8_t>& vs) {
  FILE* f = nullptr;
  if (fopen_s(&f, getenv("QV_CCULL_SCENE_VS") ? getenv("QV_CCULL_SCENE_VS") : "", "rb") || !f) return false;
  for (int ch; (ch = fgetc(f)) != EOF;) vs.push_back(uint8_t(ch));
  fclose(f), f = nullptr;
  if (fopen_s(&f, path, "rb") || !f) return false;
  char mg[4];
  uint32_t n[3];
  bool ok = fread(mg, 4, 1, f) == 1 && !memcmp(mg, "CCR1", 4) && fread(n, 12, 1, f) == 1;
  for (int v = 0; ok && v < 2; ++v) ok = fread(s.k10[v], 224, 1, f) == 1 && fread(s.k11[v], 784, 1, f) == 1;
  if (ok) s.p.resize(n[0]), s.draws.resize(n[1]);
  for (SPatch& q : s.p) {
    uint32_t k[2];
    if (!(ok = ok && fread(k, 8, 1, f) == 1)) break;
    q.v.resize(k[0]), q.ix.resize(k[1]);
    ok = fread(q.v.data(), 36, k[0], f) == k[0] && fread(q.ix.data(), 4, k[1], f) == k[1];
    if (ok) s.Upload(q);
  }
  for (SDraw& x : s.draws) ok = ok && fread(&x, sizeof(SDraw), 1, f) == 1;
  fclose(f);
  return ok;
}

struct Rand {
  std::mt19937 r{5};
  double operator()(double a, double b) { return a + (b - a) * (r() % 1000001) / 1e6; }
};
// A synthetic view: any heading, steep to grazing; every third world is moved far away.
void Aim(Scene& s, Rand& u, int cam, const std::vector<SDraw>& was) {
  const double S[3] = {cam % 3 == 2 ? 65536. * int(u(-4, 5)) : 0, cam % 3 == 2 ? 8192. : 0, cam % 3 == 2 ? 65536. * int(u(-4, 5)) : 0};
  // It looks at a point of the terrain from 20 m to 30 km away: triangles of many pixels to far smaller than one.
  const double ya = u(0, 6.2831853), pi = u(-1.4, -.03), fx = u(.8, 5), fy = fx * s.w / s.h, away = 20 * std::pow(1500., u(0, 1));
  const double F[3] = {std::cos(pi) * std::sin(ya), std::sin(pi), std::cos(pi) * std::cos(ya)}, R[3] = {std::cos(ya), 0, -std::sin(ya)};
  const double U[3] = {F[1] * R[2] - F[2] * R[1], F[2] * R[0] - F[0] * R[2], F[0] * R[1] - F[1] * R[0]};
  const double tx = u(-2800, 2800), tz = u(-2800, 2800), ex = tx - F[0] * away, ez = tz - F[2] * away;
  const double E[3] = {ex + S[0], std::max(Height(tx, tz) - F[1] * away, Height(ex, ez) + 3) + S[1], ez + S[2]};
  double w[3] = {};
  for (int k = 0; k < 3; ++k) {
    At(s.k11[0], 20, k) = float(fx * R[k]), At(s.k11[0], 21, k) = float(fy * U[k]), At(s.k11[0], 23, k) = float(F[k]), At(s.k11[0], 22, k) = 0;
    w[0] -= fx * R[k] * E[k], w[1] -= fy * U[k] * E[k], w[2] -= F[k] * E[k];
  }
  At(s.k11[0], 20, 3) = float(w[0]), At(s.k11[0], 21, 3) = float(w[1]), At(s.k11[0], 22, 3) = .5f, At(s.k11[0], 23, 3) = float(w[2]);
  for (int k = 0; k < 3; ++k) At(s.k10[0], 9, k) = float(E[k] + (k == 1 ? 0 : u(-1500, 1500)));
  for (size_t i = 0; i < s.draws.size(); ++i)
    for (int k = 0; k < 3; ++k) At(s.draws[i].cb, 7 + k, 3) = float(At(const_cast<uint8_t*>(was[i].cb), 7 + k, 3) + S[k]);
  s.c->UpdateSubresource(s.b10.Get(), 0, nullptr, s.k10[0], 0, 0), s.c->UpdateSubresource(s.b11.Get(), 0, nullptr, s.k11[0], 0, 0);
}
size_t Diff(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
  if (a.empty() || a.size() != b.size()) return ~size_t(0);
  size_t n = 0;
  for (size_t i = 0; i < a.size(); ++i) n += a[i] != b[i];
  return n;
}

void Pure() {
  Runs r;
  uint32_t a = 0, b = 0, c = 0, d = 0;
  r.Reset(100);
  Check(r.Take(40, a) && r.Take(40, b) && !r.Take(21, c) && r.Take(20, c) && !r.Free() && a == 0 && b == 40 && c == 80, "ccull core: places in the pool, none twice, none past its end");
  r.Give(b, 40), r.Give(a, 40);
  Check(r.Free() == 80 && r.Pieces() == 1 && r.Take(80, d) && d == 0, "ccull core: neighbours given back are one place again");
  r.Give(c, 20), r.Give(d, 80);
  Check(r.Free() == 100 && r.Pieces() == 1, "ccull core: all given back: whole again");
  bool under = true;
  for (uint64_t mb : {48, 96, 156, 192}) under = under && SizesFor(mb << 20).pool && SizesFor(mb << 20).Bytes() <= mb << 20 && SizesFor(mb << 20).Bytes() > (mb - 1) << 20;
  Check(under && !SizesFor(4 << 20).pool, "ccull core: 48, 96, 156, 192 MB hold everything it allocates; too little: nothing");
  const Sizes z = SizesFor(kLeverBytes);
  printf("     the lever: pool %.1f M triangles, a view %.1f M\n", z.pool * 256 / 1e6, z.view * 256 / 1e6);
  Check(z.pool * 256ull >= 9300000 && z.view * 256ull >= 6000000, "ccull core: the lever's memory: a pool of 9.3 M triangles, 6 M a cull");
}

// Each leaf, 64 and group box against the triangles it stands for, decoded with a rounding and with a fused step.
void Boxes(Scene& s) {
  std::mt19937 r(3);
  const auto u = [&](double a, double b) { return a + (b - a) * (r() % 1000001) / 1e6; };
  uint64_t looked = 0, out = 0, wide = 0;
  int refused = 0;
  for (int k = 0; k < 24; ++k) {
    SPatch q, x;
    const double size = std::pow(10., u(-2, 6)), at = std::pow(10., u(0, 6));
    const float N[3] = {float(u(-1, 1) * at), 0, float(u(-1, 1) * at)};
    for (int i = 0; i < 3000; ++i) {
      Vtx v{};
      for (float& f : v.P) f = float(at * (k & 1) + u(-size, size) * (i % 7 ? .01 : 1));
      if (k == 0) v.P[0] = i & 1 ? -1048576.f : 0.015625f;  // the subtraction loses the upper corner
      if (k == 2) v.P[1] = 7.3f;                             // flat
      v.next = uint32_t(r() % 3000);
      q.v.push_back(v), x.v.push_back(v);
      for (float& f : x.v.back().P) f = float(f + u(-size, size) * .01);
      if (k == 0) x.v.back().P[0] = v.P[0] - N[0];
    }
    for (int i = 0; i < 2999; ++i) {
      const uint32_t b = uint32_t(r() % 2990);
      for (int j = 0; j < 3; ++j) q.ix.push_back(b + r() % 9);
    }
    x.ix = {0, 1, 2};
    s.Upload(q), s.Upload(x);
    uint32_t g = 0;
    const uint32_t n = uint32_t(q.ix.size() / 3);
    if (!s.core->Take(n, g)) return Check(false, "ccull core boxes: room");
    const int t = s.core->Build(s.c.Get(), q.ib.Get(), n, q.srv.Get(), x.srv.Get(), N, g);
    refused += t < 0 || s.core->Poll(s.c.Get(), t, true) != Core::kGood;
    const auto raw = s.Read(s.core->Boxes());
    const auto* bytes = reinterpret_cast<const uint8_t*>(raw.data()) + size_t(g) * 240;
    for (uint32_t tri = 0; tri < n; ++tri) {
      const uint8_t* b = bytes + size_t(tri / 256) * 240;
      float lo[3], hi[3];
      memcpy(lo, b, 12), memcpy(hi, b + 12, 12);
      const uint8_t* of[2] = {b + 24 + tri % 256 / 64 * 6, b + 48 + tri % 256 / 8 * 6};
      for (int j = 0; j < 3; ++j) {
        const Vtx& v = q.v[q.ix[tri * 3 + j]];
        for (int a = 0; a < 3; ++a) {
          const volatile float m = x.v[v.next].P[a] + N[a];
          const float mn = std::min(v.P[a], float(m)), mx = std::max(v.P[a], float(m));
          const volatile float ext = hi[a] - lo[a], st = ext / 255;
          ++looked, out += !(lo[a] <= mn && hi[a] >= mx);
          for (const uint8_t* c : of)
            for (int fused = 0; fused < 2; ++fused) {
              const auto dec = [&](uint8_t code) {
                if (!code || code == 255) return code ? hi[a] : lo[a];
                const volatile float p = st * code, z = lo[a] + p;
                return fused ? std::fma(float(st), float(code), lo[a]) : float(z);
              };
              ++looked, out += !(dec(c[a]) <= mn && dec(c[3 + a]) >= mx);
              wide += dec(c[a]) == lo[a] && dec(c[3 + a]) == hi[a];
            }
        }
      }
    }
    s.core->Give(g, n);
  }
  printf("     boxes: %llu bounds of 24 patches, %llu do not hold, %.1f %% as wide as their group\n", (unsigned long long)looked, (unsigned long long)out, 100. * wide / looked);
  Check(!refused && looked > 1000000 && !out && wide * 2 < looked, "ccull core: every box holds its triangles and their next surface, rounded or fused, at any size");
}

// What Build must refuse, one fault at a time in the last triangle.
void Refusals(Scene& s) {
  const SPatch& good = s.p[0];
  const uint32_t n = uint32_t(good.ix.size() / 3);
  uint32_t g = 0;
  s.core->Take(n, g);
  const float N[3] = {1, 2, 3}, nan = std::numeric_limits<float>::quiet_NaN(), badN[3] = {1, nan, 3};
  const auto ask = [&](const std::function<void(SPatch&, SPatch&)>& f, const float* nn) {
    SPatch q, x;
    q.v = good.v, q.ix = good.ix, x.v = s.p[1].v, x.ix = s.p[1].ix;
    f(q, x);
    s.Upload(q), s.Upload(x);
    const int t = s.core->Build(s.c.Get(), q.ib.Get(), n, q.srv.Get(), x.srv.Get(), nn, g);
    return t < 0 ? Core::kBad : s.core->Poll(s.c.Get(), t, true);
  };
  const uint32_t last = good.ix.back();
  Check(ask([](SPatch&, SPatch&) {}, N) == Core::kGood, "ccull core build: the patch as it is: good");
  Check(ask([](SPatch& q, SPatch&) { q.ix.back() = uint32_t(q.v.size()); }, N) == Core::kBad, "ccull core build: one index past the vertices: refused");
  Check(ask([&](SPatch& q, SPatch& x) { q.v[last].next = uint32_t(x.v.size()); }, N) == Core::kBad, "ccull core build: one next index past the next surface: refused");
  Check(ask([&](SPatch& q, SPatch&) { q.v[last].P[1] = nan; }, N) == Core::kBad, "ccull core build: one position not finite: refused");
  Check(ask([&](SPatch& q, SPatch& x) { x.v[q.v[last].next].P[2] = -std::numeric_limits<float>::infinity(); }, N) == Core::kBad, "ccull core build: one next position not finite: refused");
  Check(ask([](SPatch&, SPatch&) {}, badN) == Core::kBad, "ccull core build: an offset that is not finite: refused");
  Check(ask([](SPatch& q, SPatch&) { q.ix.push_back(0); }, N) == Core::kBad, "ccull core build: not the whole index buffer: refused");
  s.core->Give(g, n);

  CullRec r{{0, 0, 0}, 5000, {0, 0, 0}, 0};
  std::vector<CullRec> many(kMaxDraws + 1, r);
  Check(!s.core->Cull(s.c.Get(), many.data(), kMaxDraws + 1, s.b11.Get(), 624, 616) && !s.core->DrawOne(s.c.Get(), 0, nullptr, DXGI_FORMAT_R32_UINT, 0), "ccull core: too many draws: no cull, nothing to draw from it");
  r.grp0 = s.core->Room().pool - 3;
  Check(!s.core->Cull(s.c.Get(), &r, 1, s.b11.Get(), 624, 616), "ccull core: a patch past the pool's end: no cull");
  std::vector<CullRec> big(s.core->Room().view / 2000 + 1, CullRec{{0, 0, 0}, 2000 * 256, {0, 0, 0}, 0});
  Check(!s.core->Cull(s.c.Get(), big.data(), uint32_t(big.size()), s.b11.Get(), 624, 616), "ccull core: more triangles than a view has room for: no cull");
  ComPtr<ID3D11Predicate> pr;
  const D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION_PREDICATE};
  s.d->CreatePredicate(&qd, &pr);
  s.c->Begin(pr.Get()), s.c->End(pr.Get());
  s.c->SetPredication(pr.Get(), TRUE);
  r.grp0 = 0;
  const bool culled = s.core->Cull(s.c.Get(), &r, 1, s.b11.Get(), 624, 616);
  const int built = s.core->Build(s.c.Get(), good.ib.Get(), n, good.srv.Get(), s.p[1].srv.Get(), N, 0);
  s.c->SetPredication(nullptr, FALSE);
  Check(!culled && built < 0, "ccull core: under a predicate nothing is built or culled");
}

// Everything bound on the compute stage, and an append buffer's counter, over a build and a cull.
void Stage(Scene& s) {
  ComPtr<ID3DBlob> b = s.Comp("RWStructuredBuffer<uint> u : register(u1); [numthreads(1,1,1)] void main() { u[0] = 1; }", "cs_5_0");
  ComPtr<ID3D11ComputeShader> cs;
  ComPtr<ID3D11DeviceContext1> c1;
  s.c.As(&c1);
  if (!b || !c1 || FAILED(s.d->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs))) return Check(false, "ccull core stage: set up");
  ComPtr<ID3D11Buffer> cb[2], sb[4], ub[6], cnt = s.Buf(4, 0, nullptr, 0, 0, D3D11_USAGE_STAGING);
  ComPtr<ID3D11ShaderResourceView> sv[4];
  ComPtr<ID3D11UnorderedAccessView> uv[6];
  for (auto& x : cb) x = s.Buf(4096, D3D11_BIND_CONSTANT_BUFFER, nullptr);
  for (int i = 0; i < 4; ++i) sb[i] = s.Buf(64, D3D11_BIND_SHADER_RESOURCE, nullptr, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4), s.d->CreateShaderResourceView(sb[i].Get(), nullptr, &sv[i]);
  for (int i = 0; i < 6; ++i) {
    ub[i] = s.Buf(64, D3D11_BIND_UNORDERED_ACCESS, nullptr, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4);
    D3D11_UNORDERED_ACCESS_VIEW_DESC v{DXGI_FORMAT_UNKNOWN, D3D11_UAV_DIMENSION_BUFFER};
    v.Buffer.NumElements = 16, v.Buffer.Flags = i == 4 ? D3D11_BUFFER_UAV_FLAG_APPEND : 0;
    s.d->CreateUnorderedAccessView(ub[i].Get(), &v, &uv[i]);
  }
  const UINT first[2] = {16, 32}, num[2] = {64, 128}, init[6] = {0, 0, 0, 0, 11, 0};
  s.c->CSSetShader(cs.Get(), nullptr, 0);
  ID3D11Buffer* two[2] = {cb[0].Get(), cb[1].Get()};
  c1->CSSetConstantBuffers1(0, 2, two, first, num);
  ID3D11ShaderResourceView* sr[4];
  ID3D11UnorderedAccessView* ur[6];
  for (int i = 0; i < 4; ++i) sr[i] = sv[i].Get();
  for (int i = 0; i < 6; ++i) ur[i] = uv[i].Get();
  s.c->CSSetShaderResources(0, 4, sr), s.c->CSSetUnorderedAccessViews(0, 6, ur, init);
  const auto same = [&] {
    ID3D11ComputeShader* a = nullptr;
    ID3D11Buffer* b2[2] = {};
    UINT f[2] = {}, n[2] = {};
    ID3D11ShaderResourceView* x[4] = {};
    ID3D11UnorderedAccessView* y[6] = {};
    s.c->CSGetShader(&a, nullptr, nullptr), c1->CSGetConstantBuffers1(0, 2, b2, f, n), s.c->CSGetShaderResources(0, 4, x), s.c->CSGetUnorderedAccessViews(0, 6, y);
    bool ok = a == cs.Get();
    for (int i = 0; i < 2; ++i) ok = ok && b2[i] == two[i] && f[i] == first[i] && n[i] == num[i];
    for (int i = 0; i < 4; ++i) ok = ok && x[i] == sr[i];
    for (int i = 0; i < 6; ++i) ok = ok && y[i] == ur[i];
    s.c->CopyStructureCount(cnt.Get(), 0, ur[4]);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(s.c->Map(cnt.Get(), 0, D3D11_MAP_READ, 0, &m))) ok = ok && *static_cast<uint32_t*>(m.pData) == 11, s.c->Unmap(cnt.Get(), 0);
    if (a) a->Release();
    for (auto* p : b2) p ? (void)p->Release() : (void)0;
    for (auto* p : x) p ? (void)p->Release() : (void)0;
    for (auto* p : y) p ? (void)p->Release() : (void)0;
    return ok;
  };
  const bool before = same();
  uint32_t g = 0;
  const uint32_t n = uint32_t(s.p[0].ix.size() / 3);
  s.core->Take(n, g);
  const int t = s.core->Build(s.c.Get(), s.p[0].ib.Get(), n, s.p[0].srv.Get(), s.p[1].srv.Get(), s.p[0].N, g);
  const bool built = t >= 0 && same();
  s.core->Poll(s.c.Get(), t, true), s.core->Give(g, n);
  CullRec r{{0, 0, 0}, 5000, {0, 0, 0}, 0};
  const bool cull = s.core->Cull(s.c.Get(), &r, 1, s.b11.Get(), 624, 616) && same();
  s.Start(s.ps.Get());  // a whole state: an indirect draw without a vertex shader hangs the RTX 5090 (DXGI_ERROR_DEVICE_HUNG, 2026-12-22)
  s.c->IASetIndexBuffer(s.p[2].ib.Get(), DXGI_FORMAT_R32_UINT, 0);
  s.core->DrawOne(s.c.Get(), 0, s.p[2].ib.Get(), DXGI_FORMAT_R32_UINT, 0);
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT f{};
  UINT o = 9;
  s.c->IAGetIndexBuffer(&ib, &f, &o);
  Check(before && built && cull, "ccull core: shader, constant ranges, views and an append counter are DCS's again behind a build and a cull");
  Check(ib == s.p[2].ib.Get() && f == DXGI_FORMAT_R32_UINT && !o, "ccull core: DCS's index buffer is bound again behind a replaced draw");
  if (ib) ib->Release();
  s.c->ClearState();
}

void Images(Scene& s) {
  const std::vector<SDraw> was = s.draws;
  const int cams = getenv("QV_CCULL_CAMS") ? atoi(getenv("QV_CCULL_CAMS")) : 48;
  const UINT size[4][2] = {{624, 616}, {624, 616}, {1001, 333}, {1920, 1080}};
  Rand u;
  int bad = 0, seen = 0, empty = 0;
  int caught[5] = {}, tried = 0;
  Core planted, *idle = &planted;
  const bool have = !planted.Init(s.d.Get(), SizesFor(48ull << 20), "#define PLANT(e) e*=.9;\n");
  for (int k = 0; k < cams; ++k) {
    if (k % 4 != 1) s.Targets(size[k % 4][0], size[k % 4][1]);
    Aim(s, u, k, was);
    const auto a = s.View(0, false), b = s.View(0, true);
    ++seen, bad += Diff(a, b) != 0;
    size_t cover = 0;
    for (size_t i = a.size() / 2; i < a.size(); ++i) cover += a[i] != 0;
    empty += !cover;
    if (k % 4) continue;
    ++tried;
    const uint64_t t0 = s.tris, k0 = s.kept;
    caught[0] += Diff(a, s.View(0, true, 40)) != 0;  // culled for another place (40 m) than it is drawn at
    // culled with another camera than it is drawn with
    uint8_t other[784];
    memcpy(other, s.k11[0], 784);
    for (int i = 0; i < 4; ++i) At(other, 20, i) += .02f * At(other, 23, i);
    const auto real = s.b11;
    s.b11 = s.Buf(784, D3D11_BIND_CONSTANT_BUFFER, other);
    {
      std::vector<CullRec> r;
      for (SDraw& x : s.draws)
        if (s.p[x.patch].pooled) r.push_back(CullRec{{At(x.cb, 7, 3), At(x.cb, 8, 3), At(x.cb, 9, 3)}, x.count / 3, {s.p[x.patch].N[0], s.p[x.patch].N[1], s.p[x.patch].N[2]}, s.p[x.patch].grp0});
      const bool ok = s.core->Cull(s.c.Get(), r.data(), uint32_t(r.size()), s.b11.Get(), s.w, s.h);
      s.b11 = real;
      s.Start(s.ps.Get());
      uint32_t slot = 0;
      for (SDraw& x : s.draws) {
        ID3D11ShaderResourceView* v[2] = {s.p[x.patch].srv.Get(), s.p[x.next].srv.Get()};
        s.c->UpdateSubresource(s.b0.Get(), 0, nullptr, x.cb, 0, 0), s.c->VSSetShaderResources(0, 2, v), s.c->IASetIndexBuffer(s.p[x.patch].ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        if (ok && s.p[x.patch].pooled) s.core->DrawOne(s.c.Get(), slot++, s.p[x.patch].ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        else s.c->DrawIndexed(x.count, 0, 0);
      }
      caught[1] += ok && Diff(a, s.Image()) != 0;
    }
    // a vertex buffer written behind the boxes: DCS's way against the stale boxes, both with the new vertices
    std::vector<std::vector<Vtx>> moved;
    for (SPatch& q : s.p) {
      moved.push_back(q.v);
      for (Vtx& v : moved.back()) v.P[1] += 40 * std::sin(v.P[0] * .05f);
      s.c->UpdateSubresource(q.vb.Get(), 0, nullptr, moved.back().data(), 0, 0);
    }
    const auto c = s.View(0, false);
    caught[2] += Diff(c, s.View(0, true)) != 0;
    for (SPatch& q : s.p) s.c->UpdateSubresource(q.vb.Get(), 0, nullptr, q.v.data(), 0, 0);
    // a pixel shader that reads the triangle's number: the culled draw renumbers it, so such a shader must be refused
    caught[3] += Diff(s.View(0, false, 0, s.idPs.Get()), s.View(0, true, 0, s.idPs.Get())) != 0;
    if (have) {  // the shader's own boxes a tenth too small
      std::swap(s.core, idle);
      std::vector<std::pair<bool, uint32_t>> at;
      for (SPatch& q : s.p) at.push_back({q.pooled, q.grp0}), q.pooled = false;
      if (!s.Fill()) caught[4] += Diff(a, s.View(0, true)) != 0;
      for (size_t i = 0; i < s.p.size(); ++i) {
        if (s.p[i].pooled) s.core->Give(s.p[i].grp0, uint32_t(s.p[i].ix.size() / 3));
        s.p[i].pooled = at[i].first, s.p[i].grp0 = at[i].second;
      }
      std::swap(s.core, idle);
    }
    s.tris = t0, s.kept = k0;
  }
  s.draws = was;
  printf("     %d views (every third in a world moved by up to 260 km, three sizes): %d differ in colour or depth; %d show no terrain; %.1f %% of the triangles left\n", seen, bad, empty,
         s.tris ? 100. * s.kept / s.tris : -1.);
  printf("     planted, seen in %d views: another place %d, another camera %d, rewritten vertices %d, the triangle's number %d, boxes too small %d\n", tried, caught[0], caught[1], caught[2],
         caught[3], caught[4]);
  Check(seen && !bad, "ccull core: colour and depth are the same bits as DCS's draws, whatever the camera");
  Check(empty * 4 < seen && s.kept && s.kept * 2 < s.tris, "ccull core: the views show terrain, and most triangles are gone");
  Check(caught[0] && caught[1] && caught[2] && caught[3] && caught[4], "ccull core: each planted fault is seen by the same comparison");
}

// A recorded scene: DCS's own shader and constants, moved as compute_cull_bench --cams moves them.
void Real(const char* path) {
  Scene s;
  std::vector<uint8_t> vs;
  if (!s.Device() || !Recorded(s, path, vs) || !s.Pipeline(vs.data(), vs.size()) || s.core->Init(s.d.Get(), SizesFor(kLeverBytes))) return Check(false, "ccull core: the recorded scene loads");
  const int refused = s.Fill();
  const std::vector<SDraw> was = s.draws;
  uint8_t k10[2][224], k11[2][784];
  memcpy(k10, s.k10, sizeof(k10)), memcpy(k11, s.k11, sizeof(k11));
  Rand u;
  int seen = 0, bad = 0;
  const int cams = getenv("QV_CCULL_CAMS") ? atoi(getenv("QV_CCULL_CAMS")) : 6;
  for (int k = 0; k <= cams; ++k) {
    double mv[3] = {}, S[3] = {}, zm = 1;
    if (k) mv[0] = u(-400, 400), mv[1] = u(-20, 400), mv[2] = u(-400, 400), zm = u(.5, 3);
    if (k && k % 2 == 0) S[0] = 65536 * std::floor(u(-4, 5)), S[1] = 8192, S[2] = 65536 * std::floor(u(-4, 5));
    for (int v = 0; v < 2; ++v) {
      memcpy(s.k10[v], k10[v], 224), memcpy(s.k11[v], k11[v], 784);
      for (int r = 20; r < 24; ++r)
        for (int i = 0; i < 3; ++i) At(s.k11[v], r, 3) -= At(s.k11[v], r, i) * float(mv[i] + S[i]);
      for (int r = 20; r < 22; ++r)
        for (int i = 0; i < 4; ++i) At(s.k11[v], r, i) *= float(zm);
      for (int i = 0; i < 3; ++i) At(s.k10[v], 9, i) += float(S[i] + (k && i != 1 ? mv[i] * 5 : 0));
    }
    for (size_t i = 0; i < was.size(); ++i)
      for (int a = 0; a < 3; ++a) At(s.draws[i].cb, 7 + a, 3) = At(const_cast<uint8_t*>(was[i].cb), 7 + a, 3) + float(S[a]);
    for (int v = 0; v < 2; ++v) {
      s.c->UpdateSubresource(s.b10.Get(), 0, nullptr, s.k10[v], 0, 0), s.c->UpdateSubresource(s.b11.Get(), 0, nullptr, s.k11[v], 0, 0);
      const auto a = s.View(v, false), b = s.View(v, true);
      ++seen, bad += Diff(a, b) != 0;
    }
  }
  printf("     recorded scene: %d patches refused, %d views, %d differ, %.1f %% of %.1f M triangles a view left\n", refused, seen, bad, s.tris ? 100. * s.kept / s.tris : -1., s.tris / 1e6 / seen);
  Check(!refused && !bad && s.kept, "ccull core: a recorded scene with DCS's own vertex shader: colour and depth the same bits");
}

void Run() {
  Pure();
  Scene s;
  if (!s.Device() || !Synthetic(s) || !s.Pipeline(nullptr, 0)) return Check(false, "ccull core: the scene on this device");
  const char* why = s.core->Init(s.d.Get(), SizesFor(96ull << 20));
  if (why) printf("  %s\n", why);
  Check(!why, "ccull core: buffers and shaders");
  if (why) return;
  Boxes(s);
  {
    CullRec q[3] = {{{}, 5000}, {{}, s.core->Room().view * 256 - 20 * 256}, {{}, 1}};
    const uint32_t all = s.core->Fit(q, 3), two = (q[1].tris -= 256, s.core->Fit(q, 3));
    q[0].tris = s.core->Room().view * 256 + 1;
    Check(all == 2 && two == 3 && !s.core->Fit(q, 3) && !s.core->Fit(q, 0), "ccull core: how much of a list one cull takes");
  }
  Check(!s.Fill() && s.p[0].pooled && !s.p[16].pooled, "ccull core: the patches' boxes are made, the small one stays DCS's");
  Stage(s);
  Images(s);
  Refusals(s);
  s.core->Release();
  CullRec r{{0, 0, 0}, 5000, {0, 0, 0}, 0};
  Check(!s.core->Ready() && !s.core->Cull(s.c.Get(), &r, 1, s.b11.Get(), 624, 616), "ccull core: released: nothing is culled");
  if (const char* p = getenv("QV_CCULL_SCENE")) Real(p);
}
}  // namespace ccoretest
