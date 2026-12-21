// Where should DCS's per-object model data live? (artifacts/levers-plan-2026-12-21/GPU-EMPTY-TIME.md, candidate 1)
//
// NGModel writes one 96-byte element per object into a DYNAMIC structured buffer (4 MB pages with [Model] BigModelPages),
// maps it with WRITE_DISCARD once a frame, and every vertex of every model draw reads its object's element from it. The
// Nsight capture of 2026-12-08 shows the shader units full but hardly issuing exactly where the bus reads peak. This bench
// asks whether a video-memory copy of the page, made once a frame, pays for itself. Three modes, same draws, same bytes:
//   dynamic   the draws read the mapped DYNAMIC buffer (as DCS does)
//   copied    the same Map / memcpy / Unmap, then CopySubresourceRegion of the used bytes into a DEFAULT buffer the draws
//             read; the copy is INSIDE the timed span
//   floor     the draws read the DEFAULT buffer, its copy is outside the span: the most any placement could give
// Load: --draws model draws a frame of a --grid x --grid vertex mesh (the ramp in outside view: about 2,000 G-buffer draws,
// 7,300 indices each), one element each, a 304-byte constant buffer written per draw. The modes run in turn, in an order
// that rotates every round, so clock drift falls on all alike.
// --verify: renders the same frames in every mode and compares the colour and depth bytes. --warp: software adapter (for
// --verify; its times mean nothing and are not printed).
// Usage: dynsrv.exe [--warp] [--verify] [--draws 2000] [--grid 36] [--used-mb 1,4] [--rounds 40] [--per-round 10] [--size 1024]
// Exit: 0 done (verify: all equal), 2 setup failure, 3 a byte differs, 4 too few valid timings.
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
using Microsoft::WRL::ComPtr;

static void Req(HRESULT r, const char* what) {
  if (FAILED(r)) { std::printf("FAIL %s %08lx\n", what, static_cast<unsigned long>(r)); std::exit(2); }
}

struct Elem { float world[12]; float prev[12]; };  // 96 bytes, as sbPositions
static_assert(sizeof(Elem) == 96);
constexpr UINT kPage = 4u << 20;
constexpr UINT kElems = kPage / sizeof(Elem);
constexpr UINT kCb = 304;

static const char kSrc[] = R"(
struct Elem { float4 w0, w1, w2, p0, p1, p2; };
StructuredBuffer<Elem> sbPositions : register(t0);
cbuffer Obj : register(b0) { uint at; float scale; float2 pad; float4 rest[18]; };
struct V { float3 p : POSITION; float3 n : NORMAL; };
struct O { float4 pos : SV_Position; float3 n : TEXCOORD0; float4 cur : TEXCOORD1; float4 old : TEXCOORD2; };
O vs(V v) {
  Elem e = sbPositions[at];
  float4 l = float4(v.p * scale, 1);
  O o;
  o.cur = float4(dot(e.w0, l), dot(e.w1, l), dot(e.w2, l), 1);
  o.old = float4(dot(e.p0, l), dot(e.p1, l), dot(e.p2, l), 1);
  o.n = float3(dot(e.w0.xyz, v.n), dot(e.w1.xyz, v.n), dot(e.w2.xyz, v.n));
  o.pos = o.cur;
  return o;
}
float4 ps(O i) : SV_Target { return float4(i.n * 0.5 + 0.5, frac((i.cur.x - i.old.x) * 64 + i.cur.z)); }
)";

enum Mode { kDynamic, kCopied, kFloor, kModes };
static const char* const kName[kModes] = {"dynamic", "copied", "floor"};

static uint32_t Mix(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; return x ^ (x >> 16); }
static float Rnd(uint32_t x) { return static_cast<float>(Mix(x) & 0xffffff) / 16777216.0f; }

struct Bench {
  ComPtr<ID3D11Device> dev;
  ComPtr<ID3D11DeviceContext> ctx;
  ComPtr<ID3D11Buffer> dyn, def, vb, ib, cb;
  ComPtr<ID3D11ShaderResourceView> dynSrv, defSrv;
  ComPtr<ID3D11Texture2D> rt, ds;
  ComPtr<ID3D11RenderTargetView> rtv;
  ComPtr<ID3D11DepthStencilView> dsv;
  ComPtr<ID3D11VertexShader> vs;
  ComPtr<ID3D11PixelShader> ps;
  ComPtr<ID3D11InputLayout> il;
  UINT size = 1024, draws = 2000, grid = 36, indices = 0;
  std::vector<Elem> heap;

  void Init(bool warp) {
    ComPtr<IDXGIAdapter1> ad;
    if (!warp) {
      ComPtr<IDXGIFactory6> f;
      Req(CreateDXGIFactory1(IID_PPV_ARGS(&f)), "factory");
      Req(f->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&ad)), "adapter");
      DXGI_ADAPTER_DESC1 d;
      ad->GetDesc1(&d);
      if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) { std::printf("FAIL no hardware adapter\n"); std::exit(2); }
      std::printf("adapter %ls\n", d.Description);
    }
    const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    Req(D3D11CreateDevice(ad.Get(), warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1,
                          D3D11_SDK_VERSION, &dev, nullptr, &ctx), "device");
    auto structured = [&](D3D11_USAGE u, UINT cpu, ComPtr<ID3D11Buffer>& b, ComPtr<ID3D11ShaderResourceView>& s) {
      const D3D11_BUFFER_DESC d{kElems * sizeof(Elem), u, D3D11_BIND_SHADER_RESOURCE, cpu,
                                D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, sizeof(Elem)};
      Req(dev->CreateBuffer(&d, nullptr, &b), "structured buffer");
      Req(dev->CreateShaderResourceView(b.Get(), nullptr, &s), "srv");
    };
    structured(D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE, dyn, dynSrv);
    structured(D3D11_USAGE_DEFAULT, 0, def, defSrv);

    struct Vtx { float p[3], n[3]; };
    std::vector<Vtx> v;
    std::vector<uint16_t> ix;
    for (UINT y = 0; y < grid; ++y)
      for (UINT x = 0; x < grid; ++x) {
        const float a = static_cast<float>(x) / (grid - 1) * 2 - 1, b = static_cast<float>(y) / (grid - 1) * 2 - 1;
        v.push_back({{a, b, 0.3f * a * b}, {0.3f * b, 0.3f * a, 1}});
      }
    for (UINT y = 0; y + 1 < grid; ++y)
      for (UINT x = 0; x + 1 < grid; ++x) {
        const auto i = static_cast<uint16_t>(y * grid + x), j = static_cast<uint16_t>(i + grid);
        for (const uint16_t k : {i, j, static_cast<uint16_t>(i + 1), j, static_cast<uint16_t>(j + 1), static_cast<uint16_t>(i + 1)})
          ix.push_back(k);
      }
    indices = static_cast<UINT>(ix.size());
    auto fixed = [&](const void* p, size_t n, UINT bind, ComPtr<ID3D11Buffer>& b) {
      const D3D11_BUFFER_DESC d{static_cast<UINT>(n), D3D11_USAGE_IMMUTABLE, bind, 0, 0, 0};
      const D3D11_SUBRESOURCE_DATA s{p, 0, 0};
      Req(dev->CreateBuffer(&d, &s, &b), "geometry");
    };
    fixed(v.data(), v.size() * sizeof(Vtx), D3D11_BIND_VERTEX_BUFFER, vb);
    fixed(ix.data(), ix.size() * 2, D3D11_BIND_INDEX_BUFFER, ib);
    const D3D11_BUFFER_DESC cd{kCb, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    Req(dev->CreateBuffer(&cd, nullptr, &cb), "cb");

    auto compile = [&](const char* fn, const char* target) {
      ComPtr<ID3DBlob> b, e;
      const HRESULT hr = D3DCompile(kSrc, sizeof(kSrc) - 1, nullptr, nullptr, nullptr, fn, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e);
      if (e) std::printf("%s", static_cast<const char*>(e->GetBufferPointer()));
      Req(hr, fn);
      return b;
    };
    const auto bv = compile("vs", "vs_5_0"), bp = compile("ps", "ps_5_0");
    Req(dev->CreateVertexShader(bv->GetBufferPointer(), bv->GetBufferSize(), nullptr, &vs), "vs");
    Req(dev->CreatePixelShader(bp->GetBufferPointer(), bp->GetBufferSize(), nullptr, &ps), "ps");
    const D3D11_INPUT_ELEMENT_DESC le[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                           {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    Req(dev->CreateInputLayout(le, 2, bv->GetBufferPointer(), bv->GetBufferSize(), &il), "layout");
    D3D11_TEXTURE2D_DESC td{size, size, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    Req(dev->CreateTexture2D(&td, nullptr, &rt), "rt");
    Req(dev->CreateRenderTargetView(rt.Get(), nullptr, &rtv), "rtv");
    td.Format = DXGI_FORMAT_D32_FLOAT, td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    Req(dev->CreateTexture2D(&td, nullptr, &ds), "ds");
    Req(dev->CreateDepthStencilView(ds.Get(), nullptr, &dsv), "dsv");
    heap.resize(kElems);
  }

  // The objects of a frame: small, spread over the target, moving a little from frame to frame.
  void Fill(uint32_t frame, UINT used) {
    const float t = static_cast<float>(frame % 1024) * 0.001f;
    for (UINT i = 0; i < used / sizeof(Elem); ++i) {
      const float x = Rnd(i * 3) * 1.8f - 0.9f, y = Rnd(i * 3 + 1) * 1.8f - 0.9f, z = Rnd(i * 3 + 2) * 0.8f + 0.1f;
      const float s = 0.02f + 0.03f * Rnd(i + 77777);
      const Elem e{{s, 0, 0, x + t, 0, s, 0, y, 0, 0, 0.01f, z}, {s, 0, 0, x + t - 0.001f, 0, s, 0, y, 0, 0, 0.01f, z}};
      heap[i] = e;
    }
  }
  void Upload(UINT used) {
    D3D11_MAPPED_SUBRESOURCE m;
    Req(ctx->Map(dyn.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m), "map");
    memcpy(m.pData, heap.data(), used);
    ctx->Unmap(dyn.Get(), 0);
  }
  void Copy(UINT used) {
    const D3D11_BOX b{0, 0, 0, used, 1, 1};
    ctx->CopySubresourceRegion(def.Get(), 0, 0, 0, 0, dyn.Get(), 0, &b);
  }
  void Clear() {
    const float c[4] = {};
    ctx->ClearRenderTargetView(rtv.Get(), c);
    ctx->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
  }
  void Draw(Mode mode, UINT used) {
    const D3D11_VIEWPORT vp{0, 0, static_cast<float>(size), static_cast<float>(size), 0, 1};
    const UINT stride = 24, zero = 0;
    ctx->RSSetViewports(1, &vp);
    ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), dsv.Get());
    ctx->IASetInputLayout(il.Get());
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetVertexBuffers(0, 1, vb.GetAddressOf(), &stride, &zero);
    ctx->IASetIndexBuffer(ib.Get(), DXGI_FORMAT_R16_UINT, 0);
    ctx->VSSetShader(vs.Get(), nullptr, 0);
    ctx->PSSetShader(ps.Get(), nullptr, 0);
    ctx->VSSetShaderResources(0, 1, mode == kDynamic ? dynSrv.GetAddressOf() : defSrv.GetAddressOf());
    ctx->VSSetConstantBuffers(0, 1, cb.GetAddressOf());
    const UINT n = used / sizeof(Elem);
    struct { uint32_t at; float scale; float pad[74]; } c{0, 1, {}};
    static_assert(sizeof(c) == kCb);
    for (UINT i = 0; i < draws; ++i) {
      c.at = static_cast<uint32_t>(static_cast<uint64_t>(i) * n / draws);  // spread over the used part of the page
      D3D11_MAPPED_SUBRESOURCE m;
      Req(ctx->Map(cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m), "map cb");
      memcpy(m.pData, &c, sizeof(c));
      ctx->Unmap(cb.Get(), 0);
      ctx->DrawIndexed(indices, 0, 0);
    }
    ID3D11ShaderResourceView* none = nullptr;
    ctx->VSSetShaderResources(0, 1, &none);
  }
  std::vector<uint8_t> Read(ID3D11Texture2D* t, UINT bpp) {
    D3D11_TEXTURE2D_DESC d;
    t->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> s;
    Req(dev->CreateTexture2D(&d, nullptr, &s), "staging");
    ctx->CopyResource(s.Get(), t);
    D3D11_MAPPED_SUBRESOURCE m;
    Req(ctx->Map(s.Get(), 0, D3D11_MAP_READ, 0, &m), "map staging");
    std::vector<uint8_t> out;
    for (UINT y = 0; y < size; ++y) {
      const auto* p = static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch;
      out.insert(out.end(), p, p + static_cast<size_t>(size) * bpp);
    }
    ctx->Unmap(s.Get(), 0);
    return out;
  }
};

struct Stamp { ComPtr<ID3D11Query> dj, a, b; Mode mode = kDynamic; };

static double Pct(std::vector<double> v, double p) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[static_cast<size_t>(p * static_cast<double>(v.size() - 1))];
}

int main(int argc, char** argv) {
  bool warp = false, verify = false;
  int rounds = 40, per = 10;
  std::vector<UINT> used{1u << 20, 4u << 20};
  Bench b;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&] { if (++i >= argc) { std::printf("missing value for %s\n", a.c_str()); std::exit(2); } return argv[i]; };
    if (a == "--warp") warp = true;
    else if (a == "--verify") verify = true;
    else if (a == "--draws") b.draws = static_cast<UINT>(std::max(1, atoi(next())));
    else if (a == "--grid") b.grid = static_cast<UINT>(std::clamp(atoi(next()), 2, 250));
    else if (a == "--size") b.size = static_cast<UINT>(std::clamp(atoi(next()), 64, 4096));
    else if (a == "--rounds") rounds = std::max(1, atoi(next()));
    else if (a == "--per-round") per = std::max(1, atoi(next()));
    else if (a == "--used-mb") {
      used.clear();
      for (char* t = strtok(next(), ","); t; t = strtok(nullptr, ","))
        used.push_back(static_cast<UINT>(std::clamp(atof(t), 0.01, 4.0) * (1 << 20)));
    } else { std::printf("unknown argument %s\n", a.c_str()); return 2; }
  }
  for (UINT& u : used) u = std::min(u, kElems * static_cast<UINT>(sizeof(Elem))) / sizeof(Elem) * sizeof(Elem);
  b.Init(warp);
  std::printf("%u draws a frame, %u indices each, target %u\n", b.draws, b.indices, b.size);

  if (verify) {
    int bad = 0, frames = 0;
    for (const UINT u : used)
      for (uint32_t f = 0; f < 4; ++f) {
        std::vector<uint8_t> col[kModes], dep[kModes];
        for (int m = 0; m < kModes; ++m) {
          b.Fill(f * 37 + 1, u);
          b.Upload(u);
          if (m != kDynamic) b.Copy(u);
          b.Clear();
          b.Draw(static_cast<Mode>(m), u);
          col[m] = b.Read(b.rt.Get(), 8);
          dep[m] = b.Read(b.ds.Get(), 4);
        }
        size_t lit = 0;
        for (size_t i = 0; i < dep[0].size(); i += 4) { float z; memcpy(&z, &dep[0][i], 4); lit += z < 1; }
        if (lit < static_cast<size_t>(b.size) * b.size / 100) { std::printf("FAIL the frame is nearly empty (%zu pixels)\n", lit); return 3; }
        for (int m = 1; m < kModes; ++m) bad += col[m] != col[0] || dep[m] != dep[0];
        ++frames;
      }
    // The check must see a difference: another frame's elements.
    b.Fill(1, used[0]); b.Upload(used[0]); b.Clear(); b.Draw(kDynamic, used[0]);
    const auto x = b.Read(b.rt.Get(), 8);
    b.Fill(2, used[0]); b.Upload(used[0]); b.Clear(); b.Draw(kDynamic, used[0]);
    if (b.Read(b.rt.Get(), 8) == x) { std::printf("FAIL the comparison does not see other elements\n"); return 3; }
    std::printf("verify: %d frames, %d comparisons differ\n", frames, bad);
    if (bad) return 3;
  }
  if (warp) return 0;

  for (const UINT u : used) {
    std::vector<double> us[kModes], copyUs;
    std::vector<Stamp> st(static_cast<size_t>(per) * kModes);
    for (auto& s : st) {
      D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
      Req(b.dev->CreateQuery(&q, &s.dj), "query");
      q.Query = D3D11_QUERY_TIMESTAMP;
      Req(b.dev->CreateQuery(&q, &s.a), "query");
      Req(b.dev->CreateQuery(&q, &s.b), "query");
    }
    uint32_t frame = 0;
    for (int r = -4; r < rounds; ++r) {  // four rounds of warm-up
      size_t k = 0;
      for (int o = 0; o < kModes; ++o) {
        const Mode m = static_cast<Mode>((o + r + 4) % kModes);
        for (int j = 0; j < per; ++j) {
          Stamp& s = st[k++];
          s.mode = m;
          b.Fill(++frame, u);
          b.Upload(u);
          if (m == kFloor) b.Copy(u);
          b.Clear();
          b.ctx->Begin(s.dj.Get());
          b.ctx->End(s.a.Get());
          if (m == kCopied) b.Copy(u);
          b.Draw(m, u);
          b.ctx->End(s.b.Get());
          b.ctx->End(s.dj.Get());
          b.ctx->Flush();
        }
      }
      for (auto& s : st) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d;
        UINT64 a = 0, e = 0;
        while (b.ctx->GetData(s.dj.Get(), &d, sizeof(d), 0) == S_FALSE) Sleep(0);
        while (b.ctx->GetData(s.a.Get(), &a, 8, 0) == S_FALSE) Sleep(0);
        while (b.ctx->GetData(s.b.Get(), &e, 8, 0) == S_FALSE) Sleep(0);
        if (r >= 0 && !d.Disjoint && e > a) us[s.mode].push_back(static_cast<double>(e - a) * 1e6 / static_cast<double>(d.Frequency));
      }
    }
    for (const auto& v : us)
      if (v.size() < static_cast<size_t>(rounds * per) / 2) { std::printf("INVALID too few timings\n"); return 4; }
    std::printf("used %.2f MB\n", u / 1048576.0);
    for (int m = 0; m < kModes; ++m)
      std::printf("  %-8s n %zu  p10 %.1f  p50 %.1f  p90 %.1f us\n", kName[m], us[m].size(), Pct(us[m], .1), Pct(us[m], .5), Pct(us[m], .9));
    const double d = Pct(us[kDynamic], .5);
    std::printf("  RESULT copied - dynamic %+.1f us, floor - dynamic %+.1f us per frame of %u draws\n", Pct(us[kCopied], .5) - d,
                Pct(us[kFloor], .5) - d, b.draws);
  }
  return 0;
}
