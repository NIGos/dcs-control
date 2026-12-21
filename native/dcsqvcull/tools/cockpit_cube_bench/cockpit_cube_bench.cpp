// Replay bench: the filter of DCS's cockpit reflection cube (environmentCompute.fx prefilterEnvCubeTech P1-P7).
// Seven dispatches write mips 1-7 of a 256 cube (R11G11B10F); every one reads mip 0 only, through a one-mip view of
// the same texture, so none reads what another writes. D3D11 still waits between them (same resource as UAV).
//   stock    DCS's own seven kernels, as DCS issues them (reference)
//   overlap  the same kernels and bindings, NvAPI UAV overlap from after the first dispatch to after the last
//   merged   one dispatch, seven UAVs, our kernel (a switch over the same loop with the same seven literal counts)
//   control  merged with one roughness 0.01 % off: must differ, or the compare proves nothing
// Each round: poison mips 1-7, draw a new mip 0, the filter, then a consumer that reads mips 1-7 at once (a missing
// wait on either side shows in its output). Default device: WARP. The real GPU only with --gpu.
//   cockpit_cube_bench --stock DIR [--gpu] [--rounds N] [--seconds S]
// Exit: 0 pass, 1 bytes differ, 2 cannot run, 3 exact but below the pass line (0.1 ms). DIR: see run.ps1.
#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <windows.h>
#include <tlhelp32.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
using Microsoft::WRL::ComPtr;

static const char* kStock[7] = {"0b171506fc6acff21acaf12123407fec", "abd432248c79cb842bf8c3097505ffce",
                                "2eb687325541e68a74ea2fe4f7d63aeb", "640720609c54807fb73d100f150fff49",
                                "c0a4ed2da7a095cd1d18f37ebb91b62e", "c0a4ed2da7a095cd1d18f37ebb91b62e",
                                "07df65e4e3ac94045ff9a0ad1b1a0bba"};
constexpr UINT kTexels = 131064;  // mips 1-7: 6 * (128^2 + ... + 2^2)
static_assert(kTexels == 6u * (16384 + 4096 + 1024 + 256 + 64 + 16 + 4));
constexpr double kPassMs = 0.100;

static const char* kHlsl = R"(
#define PI 3.141592653589793238462
cbuffer M : register(b0) { float4 pass_[7]; float4 ambient; float4 surfaceN; }
TextureCube cube : register(t0);
SamplerState pointClamp : register(s8);
RWTexture2DArray<float4> o1 : register(u0); RWTexture2DArray<float4> o2 : register(u1);
RWTexture2DArray<float4> o3 : register(u2); RWTexture2DArray<float4> o4 : register(u3);
RWTexture2DArray<float4> o5 : register(u4); RWTexture2DArray<float4> o6 : register(u5);
RWTexture2DArray<float4> o7 : register(u6);
static const float3 axisN[6] = {float3(1,0,0), float3(-1,0,0), float3(0,1,0), float3(0,-1,0), float3(0,0,1), float3(0,0,-1)};
static const float3 axisB[6] = {float3(0,1,0), float3(0,1,0), float3(0,0,-1), float3(0,0,1), float3(0,1,0), float3(0,1,0)};
float3 Filter(float rough, float3 N, uniform uint samples) {
  float4 color = 0; float weight = 0; float3 V = N;
  rough *= rough * rough * rough;
  [loop] for (uint i = 0; i < samples; ++i) {
    float den = reversebits(i) * 2.3283064365386963e-10;
    float2 E = float2(float(i) / float(samples), den);
    float phi = 2.0f * PI * E.x;
    float cosT = sqrt((1 - E.y) / (1 + (rough - 1.0) * E.y));
    float sinT = sqrt(1 - cosT * cosT);
    float3 h = {sinT * cos(phi), sinT * sin(phi), cosT};
    float3 up = abs(N.y) < 0.999 ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 tx = normalize(cross(up, N)); float3 ty = cross(N, tx);
    float3 H = tx * h.x + ty * h.y + N * h.z;
    float3 L = 2 * dot(V, H) * H - V;
    float NoL = saturate(dot(N, L));
    if (NoL > 0) { color += cube.SampleLevel(pointClamp, L, 0).rgba * NoL; weight += NoL; }
  }
  return color.rgb / max(weight, 0.001);
}
[numthreads(16, 16, 1)] void Merged(uint3 g : SV_GroupID, uint3 t : SV_GroupThreadID) {
  // the small mips (the longest loops) come first in group order
  uint k, first, side;
  if (g.x < 6)        { k = 6; first = 0;   side = 1; }
  else if (g.x < 12)  { k = 5; first = 6;   side = 1; }
  else if (g.x < 18)  { k = 4; first = 12;  side = 1; }
  else if (g.x < 24)  { k = 3; first = 18;  side = 1; }
  else if (g.x < 48)  { k = 2; first = 24;  side = 2; }
  else if (g.x < 144) { k = 1; first = 48;  side = 4; }
  else                { k = 0; first = 144; side = 8; }
  uint r = g.x - first;
  uint3 id = uint3(uint2(r % side, (r / side) % side) * 16 + t.xy, r / (side * side));
  if (any(id.xy >= (128u >> k))) return;
  float rough = pass_[k].y; float2 size = pass_[k].zw;
  float2 uv = (float2(id.xy) + 0.5) / size; uv = uv * 2.0 - 1.0;
  float3 n = axisN[id.z], b = axisB[id.z], tg = cross(n, b);
  float3 N = normalize(n - uv.y * b - uv.x * tg);
  float3 lo = ambient.rgb * ambient.a * (max(0.01, dot(surfaceN.xyz, N) * 0.7 + 0.01) * rough);
  [branch] switch (k) {
    case 0: o1[id] = float4(max(lo, Filter(rough, N, 42)), 1); break;
    case 1: o2[id] = float4(max(lo, Filter(rough, N, 120)), 1); break;
    case 2: o3[id] = float4(max(lo, Filter(rough, N, 220)), 1); break;
    case 3: o4[id] = float4(max(lo, Filter(rough, N, 256)), 1); break;
    case 4: o5[id] = float4(max(lo, Filter(rough, N, 200)), 1); break;
    case 5: o6[id] = float4(max(lo, Filter(rough, N, 200)), 1); break;
    default: o7[id] = float4(max(lo, Filter(rough, N, 300)), 1); break;
  }
}
)";

static const char* kAux = R"(
cbuffer P : register(b0) { uint seed; uint face; uint2 pad; }
float4 Vs(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? 3 : -1, 0, 1); }
uint Mix(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; return x ^ (x >> 16); }
float4 Ps(float4 p : SV_Position) : SV_Target {
  uint2 q = uint2(p.xy); uint h = Mix(seed * 7919u + face);
  uint a = Mix(q.x + q.y * 256u + face * 65536u + seed * 2654435761u);
  [loop] for (uint i = 0; i < 64; ++i) a = Mix(a + i);
  float3 n = float3(a & 1023, (a >> 10) & 1023, (a >> 20) & 1023) / 1023.0;
  float2 s = 0.5 + 0.5 * sin(p.xy * (0.01 + 0.05 * float2(h & 255, (h >> 8) & 255) / 255.0) + (h >> 16));
  float3 c = (seed & 1) ? exp2(n * 14 - 8) : float3(s, s.x * s.y) * 4 + n * 0.05;  // odd: noise 2^-8..2^6; even: smooth
  if ((seed % 5) == 4 && q.y > 128) c = 0;
  return float4(c, 1);
}
Texture2DArray<float4> src : register(t0);
RWByteAddressBuffer dst : register(u0);
[numthreads(64, 1, 1)] void Consume(uint3 d : SV_DispatchThreadID) {
  uint i = d.x, m = 1, w = 128;
  if (i >= 131064) return;
  [loop] while (i >= 6 * w * w) { i -= 6 * w * w; w >>= 1; ++m; }
  dst.Store3(d.x * 12, asuint(src.Load(int4(i % w, (i / w) % w, i / (w * w), m)).rgb));
}
)";

static bool Ok(HRESULT h, const char* what) {
  if (FAILED(h)) printf("FAILED %s 0x%08lx\n", what, static_cast<unsigned long>(h));
  return SUCCEEDED(h);
}

static ComPtr<ID3DBlob> Compile(const char* src, const char* entry, const char* target) {
  ComPtr<ID3DBlob> b, e;
  if (FAILED(D3DCompile(src, strlen(src), entry, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e)))
    printf("compile %s: %s\n", entry, e ? static_cast<const char*>(e->GetBufferPointer()) : "?");
  return b;
}

static bool DcsRuns() {
  HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (s == INVALID_HANDLE_VALUE) return true;  // unknown counts as running
  PROCESSENTRY32W p{sizeof(p)};
  bool hit = false;
  for (BOOL ok = Process32FirstW(s, &p); ok; ok = Process32NextW(s, &p)) hit |= !_wcsicmp(p.szExeFile, L"DCS.exe");
  CloseHandle(s);
  return hit;
}

struct Nv {
  int (*begin)(IUnknown*) = nullptr;
  int (*end)(IUnknown*) = nullptr;
  bool Load() {
    HMODULE m = LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto q = m ? reinterpret_cast<void* (*)(unsigned)>(reinterpret_cast<void*>(GetProcAddress(m, "nvapi_QueryInterface"))) : nullptr;
    if (!q) return false;
    auto init = reinterpret_cast<int (*)()>(q(0x0150e828));
    begin = reinterpret_cast<int (*)(IUnknown*)>(q(0x65b93ca8));
    end = reinterpret_cast<int (*)(IUnknown*)>(q(0x2216a357));
    return init && init() == 0 && begin && end;
  }
};

// What an engine lever would check at each dispatch, from the bound views alone (no shader identity): a whole-cube
// one-mip view of mip 0 at t0, UAV u0 on the same texture at the expected mip, no other UAV. The other inputs (cb0,
// cb7, sampler) cannot be written by a dispatch whose only UAV is this one.
static bool OverlapProvable(ID3D11DeviceContext* c, UINT mip) {
  ID3D11ShaderResourceView* s[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = {};
  ID3D11UnorderedAccessView* u[D3D11_PS_CS_UAV_REGISTER_COUNT] = {};
  c->CSGetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, s);
  c->CSGetUnorderedAccessViews(0, D3D11_PS_CS_UAV_REGISTER_COUNT, u);
  ComPtr<ID3D11Resource> target;
  bool ok = u[0] && s[0];
  if (u[0]) {
    D3D11_UNORDERED_ACCESS_VIEW_DESC d;
    u[0]->GetDesc(&d);
    u[0]->GetResource(&target);
    ok &= d.ViewDimension == D3D11_UAV_DIMENSION_TEXTURE2DARRAY && d.Texture2DArray.MipSlice == mip && mip > 0;
  }
  for (auto*& v : s) {
    if (!v) continue;
    ComPtr<ID3D11Resource> r;
    v->GetResource(&r);
    if (r == target) {  // the written texture may be read through mip 0 only
      D3D11_SHADER_RESOURCE_VIEW_DESC d;
      v->GetDesc(&d);
      ok &= d.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBE && d.TextureCube.MostDetailedMip == 0 && d.TextureCube.MipLevels == 1;
    } else if (&v == &s[0]) {
      ok = false;
    }
    v->Release();
  }
  for (auto*& v : u)
    if (v) { ok &= &v == &u[0]; v->Release(); }
  return ok;
}

enum Variant { kStockV, kOverlap, kMerged, kControl, kVariants };
static const char* kNames[kVariants] = {"stock", "overlap", "merged", "control"};

struct Bench {
  ComPtr<ID3D11Device> dev;
  ComPtr<ID3D11DeviceContext> ctx;
  ComPtr<ID3D11Texture2D> cube;
  ComPtr<ID3D11RenderTargetView> rtv[6];
  ComPtr<ID3D11ShaderResourceView> mip0, all;
  ComPtr<ID3D11UnorderedAccessView> uav[8], outUav;
  ComPtr<ID3D11Buffer> cb0, cb7, cbM, cbC, cbP, out, staging;
  ComPtr<ID3D11SamplerState> samp;
  ComPtr<ID3D11ComputeShader> cs[7], merged, consume;
  ComPtr<ID3D11VertexShader> vs;
  ComPtr<ID3D11PixelShader> ps;
  float pass[7][8] = {};
  Nv nv;
  bool provable = true, nvOk = true;

  ComPtr<ID3D11Buffer> Cb(UINT bytes) {
    D3D11_BUFFER_DESC d{bytes, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ComPtr<ID3D11Buffer> b;
    Ok(dev->CreateBuffer(&d, nullptr, &b), "constant buffer");
    return b;
  }
  void Put(ID3D11Buffer* b, const void* p, size_t n) {
    D3D11_MAPPED_SUBRESOURCE m;
    if (Ok(ctx->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m), "map")) { memcpy(m.pData, p, n); ctx->Unmap(b, 0); }
  }

  bool Init(bool gpu, const std::string& dir) {
    UINT flags = 0;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (!Ok(D3D11CreateDevice(nullptr, gpu ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr, flags, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx), "device")) return false;
    ComPtr<IDXGIDevice> dx; ComPtr<IDXGIAdapter> ad; DXGI_ADAPTER_DESC desc{};
    if (SUCCEEDED(dev.As(&dx)) && SUCCEEDED(dx->GetAdapter(&ad))) ad->GetDesc(&desc);
    printf("adapter: %ls\n", desc.Description);
    if (gpu && desc.VendorId != 0x10de) { printf("not an NVIDIA adapter\n"); return false; }
    D3D11_TEXTURE2D_DESC t{256, 256, 8, 6, DXGI_FORMAT_R11G11B10_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT,
                           D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_TEXTURECUBE};
    if (!Ok(dev->CreateTexture2D(&t, nullptr, &cube), "cube")) return false;
    for (UINT f = 0; f < 6; ++f) {
      D3D11_RENDER_TARGET_VIEW_DESC d{t.Format, D3D11_RTV_DIMENSION_TEXTURE2DARRAY};
      d.Texture2DArray = {0, f, 1};
      if (!Ok(dev->CreateRenderTargetView(cube.Get(), &d, &rtv[f]), "rtv")) return false;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC s{t.Format, D3D11_SRV_DIMENSION_TEXTURECUBE};
    s.TextureCube = {0, 1};
    if (!Ok(dev->CreateShaderResourceView(cube.Get(), &s, &mip0), "srv mip 0")) return false;
    s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    s.Texture2DArray = {0, 8, 0, 6};
    if (!Ok(dev->CreateShaderResourceView(cube.Get(), &s, &all), "srv all")) return false;
    for (UINT m = 1; m < 8; ++m) {
      D3D11_UNORDERED_ACCESS_VIEW_DESC d{t.Format, D3D11_UAV_DIMENSION_TEXTURE2DARRAY};
      d.Texture2DArray = {m, 0, 6};
      if (!Ok(dev->CreateUnorderedAccessView(cube.Get(), &d, &uav[m]), "uav")) return false;
      ComPtr<ID3DBlob> b;
      std::string path = dir + "\\" + kStock[m - 1] + ".dxbc";
      if (!Ok(D3DReadFileToBlob(std::wstring(path.begin(), path.end()).c_str(), &b), path.c_str()) ||
          !Ok(dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs[m - 1]), "stock kernel")) return false;
      // DCS: exp2f(mip / 7) - 1, the mip size, the ambient colour of the census
      float r = exp2f(static_cast<float>(m) / 7.0f) - 1.0f, z = static_cast<float>(256 >> m), a = 0.1034063920378685f;
      const float v[8] = {0, r, z, z, a, a, a, 0.01f};
      memcpy(pass[m - 1], v, sizeof v);
    }
    D3D11_BUFFER_DESC bd{kTexels * 12, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
    if (!Ok(dev->CreateBuffer(&bd, nullptr, &out), "out")) return false;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER};
    ud.Buffer = {0, kTexels * 3, D3D11_BUFFER_UAV_FLAG_RAW};
    if (!Ok(dev->CreateUnorderedAccessView(out.Get(), &ud, &outUav), "out uav")) return false;
    bd.Usage = D3D11_USAGE_STAGING; bd.BindFlags = 0; bd.MiscFlags = 0; bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (!Ok(dev->CreateBuffer(&bd, nullptr, &staging), "staging")) return false;
    D3D11_SAMPLER_DESC sd{D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, 0, 1, D3D11_COMPARISON_NEVER, {}, 0, D3D11_FLOAT32_MAX};
    if (!Ok(dev->CreateSamplerState(&sd, &samp), "sampler")) return false;
    cb0 = Cb(32); cb7 = Cb(102 * 16); cbM = Cb(9 * 16); cbC = Cb(9 * 16); cbP = Cb(16);
    auto a = Compile(kHlsl, "Merged", "cs_5_0"), b = Compile(kAux, "Vs", "vs_5_0"), c = Compile(kAux, "Ps", "ps_5_0"), e = Compile(kAux, "Consume", "cs_5_0");
    if (!a || !b || !c || !e) return false;
    if (!Ok(dev->CreateComputeShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &merged), "merged") ||
        !Ok(dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &vs), "vs") ||
        !Ok(dev->CreatePixelShader(c->GetBufferPointer(), c->GetBufferSize(), nullptr, &ps), "ps") ||
        !Ok(dev->CreateComputeShader(e->GetBufferPointer(), e->GetBufferSize(), nullptr, &consume), "consume")) return false;
    if (gpu && !nv.Load()) { printf("NvAPI overlap entry points missing\n"); return false; }
    return cb0 && cb7 && cbM && cbC && cbP;
  }

  void Produce(UINT seed) {
    const float poison[4] = {768, 768, 768, 1};
    for (int m = 1; m < 8; ++m) ctx->ClearUnorderedAccessViewFloat(uav[m].Get(), poison);
    float n[3] = {sinf(seed * 1.7f), 1.0f + cosf(seed * 0.9f), sinf(seed * 0.6f)};
    float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    float v7[102 * 4] = {}, vm[36] = {};
    for (int i = 0; i < 3; ++i) v7[101 * 4 + i] = vm[32 + i] = n[i] / l;
    for (int k = 0; k < 7; ++k) memcpy(vm + k * 4, pass[k], 16);
    memcpy(vm + 28, pass[0] + 4, 16);
    Put(cb7.Get(), v7, sizeof v7);
    Put(cbM.Get(), vm, sizeof vm);
    vm[3 * 4 + 1] *= 1.0001f;
    Put(cbC.Get(), vm, sizeof vm);
    D3D11_VIEWPORT vp{0, 0, 256, 256, 0, 1};
    ctx->RSSetViewports(1, &vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs.Get(), nullptr, 0);
    ctx->PSSetShader(ps.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, cbP.GetAddressOf());
    for (UINT f = 0; f < 6; ++f) {
      UINT p[4] = {seed, f, 0, 0};
      Put(cbP.Get(), p, sizeof p);
      ctx->OMSetRenderTargets(1, rtv[f].GetAddressOf(), nullptr);
      ctx->Draw(3, 0);
    }
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    ctx->CSSetSamplers(8, 1, samp.GetAddressOf());
    ctx->CSSetShaderResources(0, 1, mip0.GetAddressOf());
  }

  void Filter(Variant v) {
    if (v == kMerged || v == kControl) {
      ID3D11UnorderedAccessView* u[7];
      for (int i = 0; i < 7; ++i) u[i] = uav[i + 1].Get();
      ctx->CSSetShader(merged.Get(), nullptr, 0);
      ctx->CSSetConstantBuffers(0, 1, v == kMerged ? cbM.GetAddressOf() : cbC.GetAddressOf());
      ctx->CSSetUnorderedAccessViews(0, 7, u, nullptr);
      ctx->Dispatch(528, 1, 1);
    } else {
      ctx->CSSetConstantBuffers(0, 1, cb0.GetAddressOf());
      ctx->CSSetConstantBuffers(7, 1, cb7.GetAddressOf());
      for (UINT m = 1; m < 8; ++m) {
        Put(cb0.Get(), pass[m - 1], 32);
        ctx->CSSetShader(cs[m - 1].Get(), nullptr, 0);
        ctx->CSSetUnorderedAccessViews(0, 1, uav[m].GetAddressOf(), nullptr);
        if (v == kOverlap) provable &= OverlapProvable(ctx.Get(), m);
        UINT g = std::max(1u, (256u >> m) / 16u);
        ctx->Dispatch(g, g, 6);
        if (v == kOverlap && nv.begin && m == 1) nvOk &= nv.begin(ctx.Get()) == 0;  // the first keeps its wait on the draw
      }
      if (v == kOverlap && nv.end) nvOk &= nv.end(ctx.Get()) == 0;
    }
    ID3D11UnorderedAccessView* none[7] = {};
    ctx->CSSetUnorderedAccessViews(0, 7, none, nullptr);
  }

  void Consume() {
    ctx->CSSetShader(consume.Get(), nullptr, 0);
    ctx->CSSetShaderResources(0, 1, all.GetAddressOf());
    ctx->CSSetUnorderedAccessViews(0, 1, outUav.GetAddressOf(), nullptr);
    ctx->Dispatch((kTexels + 63) / 64, 1, 1);
    ID3D11UnorderedAccessView* none = nullptr;
    ID3D11ShaderResourceView* noSrv = nullptr;
    ctx->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
    ctx->CSSetShaderResources(0, 1, &noSrv);
  }

  bool Read(std::vector<UINT>& v) {
    ctx->CopyResource(staging.Get(), out.Get());
    D3D11_MAPPED_SUBRESOURCE m;
    if (!Ok(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m), "read back")) return false;
    v.assign(static_cast<UINT*>(m.pData), static_cast<UINT*>(m.pData) + kTexels * 3);
    ctx->Unmap(staging.Get(), 0);
    return true;
  }
};

static double Pct(std::vector<double> v, double p) {
  if (v.empty()) return NAN;
  std::sort(v.begin(), v.end());
  return v[static_cast<size_t>(p * (v.size() - 1))];
}

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  std::string dir;
  bool gpu = false;
  int rounds = 0, seconds = 420;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--gpu") gpu = true;
    else if (a == "--stock" && i + 1 < argc) dir = argv[++i];
    else if (a == "--rounds" && i + 1 < argc) rounds = atoi(argv[++i]);
    else if (a == "--seconds" && i + 1 < argc) seconds = atoi(argv[++i]);
    else { printf("unknown argument %s\n", argv[i]); return 2; }
  }
  if (rounds <= 0) rounds = gpu ? 2000 : 10;
  if (gpu && DcsRuns()) { printf("REFUSED: DCS.exe is running\n"); return 2; }
  Bench b;
  if (!b.Init(gpu, dir)) return 2;

  // 1. bytes
  long long bad[kVariants] = {}, badRounds[kVariants] = {};
  std::vector<UINT> ref, got;
  for (int r = 0; r < rounds; ++r) {
    for (int v = 0; v < kVariants; ++v) {
      b.Produce(r); b.Filter(static_cast<Variant>(v)); b.Consume();
      if (!b.Read(v ? got : ref)) return 2;
      long long n = 0;
      if (v) for (size_t i = 0; i < ref.size(); ++i) n += ref[i] != got[i];
      else for (UINT x : ref) n += x == 0x44400000u;  // the poison, 768 (exact in this format; inputs stay below 65)
      bad[v] += n; badRounds[v] += n != 0;
    }
  }
  printf("bytes: %d rounds x %u texels\n", rounds, kTexels);
  for (int v = 0; v < kVariants; ++v)
    printf("  %-8s %s %lld values in %lld rounds\n", kNames[v], v ? "differs from stock in" : "left unwritten:", bad[v], badRounds[v]);
  if (!gpu) printf("  (WARP: overlap ran without NvAPI, so it only shows the bindings check: provable=%d)\n", b.provable);
  bool okO = !bad[kOverlap] && b.provable && b.nvOk, okM = !bad[kMerged], sound = !bad[kStockV] && bad[kControl];
  if (gpu) printf("  overlap: bindings provable=%d, NvAPI accepted=%d\n", b.provable, b.nvOk);
  if (!sound) { printf("RESULT: the compare itself is not sound\n"); return 1; }
  if (!gpu) { printf("RESULT: %s on WARP (no timing)\n", okO && okM ? "EXACT" : "DIFFERS"); return okO && okM ? 0 : 1; }

  // 2. time: draw, T0, filter, T1, consumer, T2; the verdict is T2 - T0 (a wait moved to the consumer counts)
  constexpr int kBlock = 60;
  ComPtr<ID3D11Query> dj, q[kBlock][3];
  D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
  if (!Ok(b.dev->CreateQuery(&qd, &dj), "query")) return 2;
  qd.Query = D3D11_QUERY_TIMESTAMP;
  for (auto& x : q) for (auto& y : x) if (!Ok(b.dev->CreateQuery(&qd, &y), "query")) return 2;
  std::vector<double> chain[3], total[3], save[3];
  ULONGLONG t0 = GetTickCount64();
  for (UINT blk = 0; GetTickCount64() - t0 < static_cast<ULONGLONG>(seconds) * 1000; ++blk) {
    if (blk % 64 == 0 && DcsRuns()) { printf("REFUSED: DCS.exe started\n"); return 2; }
    b.ctx->Begin(dj.Get());
    for (int i = 0; i < kBlock; ++i) {
      b.Produce(blk * kBlock + i / 3);
      b.ctx->End(q[i][0].Get());
      b.Filter(static_cast<Variant>((i + i / 3 + blk) % 3));
      b.ctx->End(q[i][1].Get());
      b.Consume();
      b.ctx->End(q[i][2].Get());
    }
    b.ctx->End(dj.Get());
    b.ctx->Flush();
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
    HRESULT h;
    while ((h = b.ctx->GetData(dj.Get(), &d, sizeof d, 0)) == S_FALSE) Sleep(0);
    if (!Ok(h, "timestamps")) return 2;
    if (d.Disjoint || GetTickCount64() - t0 < 5000) continue;  // clocks settle first
    double tri[3] = {};
    for (int i = 0; i < kBlock; ++i) {
      UINT64 t[3] = {};
      for (int j = 0; j < 3; ++j)
        if (b.ctx->GetData(q[i][j].Get(), &t[j], sizeof t[j], 0) != S_OK) return 2;
      int v = (i + i / 3 + blk) % 3;
      double f = 1000.0 / static_cast<double>(d.Frequency);
      chain[v].push_back((t[1] - t[0]) * f);
      total[v].push_back(tri[v] = (t[2] - t[0]) * f);
      if (i % 3 == 2) for (int k = 1; k < 3; ++k) save[k].push_back(tri[0] - tri[k]);
    }
  }
  bool pass = false;
  printf("time, ms GPU (median [p10 p90], n per variant %zu)\n", total[0].size());
  for (int v = 0; v < 3; ++v)
    printf("  %-8s filter %.4f  filter+consumer %.4f [%.4f %.4f]\n", kNames[v], Pct(chain[v], .5), Pct(total[v], .5), Pct(total[v], .1), Pct(total[v], .9));
  for (int v = 1; v < 3; ++v) {
    bool exact = v == kOverlap ? okO : okM;
    double s = Pct(save[v], .5);
    bool p = exact && s >= kPassMs;
    pass |= p;
    printf("RESULT %-8s saving %.4f ms [%.4f %.4f] (line %.3f), %s: %s\n", kNames[v], s, Pct(save[v], .1), Pct(save[v], .9), kPassMs, exact ? "exact" : "NOT exact", p ? "PASS" : "FAIL");
  }
  return pass ? 0 : (okO || okM) ? 3 : 1;
}
