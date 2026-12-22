// The seven filter passes of DCS's cockpit reflection cube as ONE dispatch with seven UAVs: cube_overlap.h's way on a GPU without
// NvAPI's UAV overlap (AMD, Intel), and with CubeOverlap=3 on NVIDIA. One dispatch has nothing to wait for inside itself, on any driver.
//
// DCS binds a pass's constants just before that pass, so the passes are held: each one's inputs are taken over as it comes (Hold; the
// 32 bytes of b0 are copied on the GPU, their values are never guessed) and the whole runs at the seventh (Finish). A run that stops
// early runs what it holds: the views of the passes that did not come are null, and D3D11 drops writes through a null view.
//
// The kernel is ours (environmentCompute.fx prefilterEnvCubeTech P1-P7, one loop per literal sample count, the same operations in the
// same order), so "the same bytes" is this GPU's compiler's word, and it is asked: DCS's own seven shaders and ours filter the same
// noise with DCS's live constants into 32-bit float textures of our own, and every bit is compared (ShadowPass, EndCheck, Poll). DCS's
// cube is R11G11B10F: a last-bit difference shows there about once in tens of rounds, in 32-bit floats it shows at once.
// The check knows no shader by name: whatever DCS runs there, other results than ours keep DCS's passes.
//
// Used by the engine and by tools/cockpit_cube_bench. Render thread, but Prepare (any thread) and Release (nothing runs any more).
#pragma once

#include <d3d11_1.h>
#include <d3dcompiler.h>

#include <cstdint>
#include <cstring>

namespace cubemerge {

constexpr int kPasses = 7;
constexpr UINT kTexels = 131064;  // mips 1-7: 6 * (128^2 + ... + 2^2)
constexpr UINT kB7Bytes = 102 * 16;

inline constexpr char kHlsl[] = R"(
#define PI 3.141592653589793238462
struct Inputs { float4 p; float4 ambient; };  // DCS's $Globals: knotId, gRoughness, gMipSize; ambientColor
cbuffer M : register(b0) { Inputs pass_[7]; }
cbuffer V : register(b7) { float4 view_[102]; }  // DCS's cPerView: [101].xyz = gSurfaceNormal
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
  rough *= rough; rough *= rough;  // the grouping here and of cosT, sinT is DCS's compiled one: another is off in the last bits
  [loop] for (uint i = 0; i < samples; ++i) {
    float den = reversebits(i) * 2.3283064365386963e-10;
    float2 E = float2(float(i) / float(samples), den);
    float phi = 2.0f * PI * E.x;
    float q = (1 - E.y) / (1 + (rough - 1.0) * E.y);
    float cosT = sqrt(q), sinT = sqrt(1 - q);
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
  float rough = pass_[k].p.y; float2 size = pass_[k].p.zw;
  float2 uv = (float2(id.xy) + 0.5) / size; uv = uv * 2.0 - 1.0;
  float3 n = axisN[id.z], b = axisB[id.z], tg = cross(n, b);
  float3 N = normalize(n - uv.y * b - uv.x * tg);
  float3 lo = pass_[k].ambient.rgb * pass_[k].ambient.a * (max(0.01, dot(view_[101].xyz, N) * 0.7 + 0.01) * rough);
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

// The check's own: the noise to filter, and the compare (texels that differ, texels seen, texels of DCS's that are not black).
inline constexpr char kCheckHlsl[] = R"(
cbuffer P : register(b0) { uint seed; }
RWTexture2DArray<float4> noise : register(u0);
uint Mix(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; return x ^ (x >> 16); }
[numthreads(16, 16, 1)] void Fill(uint3 q : SV_DispatchThreadID) {
  uint a = Mix(Mix(q.x + q.y * 256u + q.z * 65536u) + seed * 2654435761u);
  float3 n = float3(a & 1023, (a >> 10) & 1023, (a >> 20) & 1023) / 1023.0;
  float2 s = 0.5 + 0.5 * sin(q.xy * (0.02 + 0.01 * q.z) + seed);
  float3 c = (seed % 3) == 1 ? float3(s, s.x * s.y) * 4 + n * 0.05 : exp2(n * 14 - 8);  // smooth, or noise of 2^-8..2^6
  if ((seed % 3) == 2 && q.y > 128) c = 0;                                              // half of it dark: the ambient floor
  noise[q] = float4(c, 1);
}
Texture2DArray<uint4> a_ : register(t0);
Texture2DArray<uint4> b_ : register(t1);
RWByteAddressBuffer sum : register(u0);
[numthreads(64, 1, 1)] void Compare(uint3 d : SV_DispatchThreadID) {
  uint i = d.x, m = 0, w = 128, was;
  if (i >= 131064) return;
  [loop] while (i >= 6 * w * w) { i -= 6 * w * w; w >>= 1; ++m; }
  int4 at = int4(i % w, (i / w) % w, i / (w * w), m);
  uint4 x = a_.Load(at), y = b_.Load(at);
  sum.InterlockedAdd(0, any(x != y) ? 1 : 0, was);
  sum.InterlockedAdd(4, 1, was);
  sum.InterlockedAdd(8, any(x.rgb & 0x7fffffff) ? 1 : 0, was);
}
)";

using DispatchFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT);
using SetFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11ComputeShader*, ID3D11ClassInstance* const*, UINT);

struct Own {
  ID3D11ComputeShader *merged = nullptr, *fill = nullptr, *compare = nullptr;
  ID3D11Buffer *hold = nullptr, *cb = nullptr, *seed = nullptr, *sum = nullptr, *read = nullptr;
  ID3D11Texture2D *noise = nullptr, *tex[2] = {};
  ID3D11ShaderResourceView *noiseSrv = nullptr, *srv[2] = {};
  ID3D11UnorderedAccessView *noiseUav = nullptr, *sumUav = nullptr, *uav[2][kPasses] = {};  // [0] by DCS's shaders, [1] by ours
} g_own;
struct Held {
  int n = 0;
  ID3D11DeviceContext1* c1 = nullptr;
  ID3D11UnorderedAccessView* u[kPasses] = {};
  ID3D11ShaderResourceView* src = nullptr;
  ID3D11SamplerState* samp = nullptr;
  ID3D11Buffer* b7 = nullptr;
  UINT first7 = 0, num7 = 0;
} g_held;
bool g_asked = false;  // a check's answer is on its way

template <class T>
void Free(T*& p) {
  if (p) p->Release(), p = nullptr;
}

// Null: ready.
const char* Prepare(ID3D11Device* d, pD3DCompile compile) {
  if (d->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) return "feature level";
  const auto shader = [&](const char* src, const char* entry, ID3D11ComputeShader** s) {
    ID3DBlob *b = nullptr, *e = nullptr;
    const HRESULT hr = compile(src, strlen(src), "cube_merge", nullptr, nullptr, entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &e);
    const bool ok = SUCCEEDED(hr) && b && SUCCEEDED(d->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, s));
    Free(b), Free(e);
    return ok;
  };
  Own& o = g_own;
  if (!shader(kHlsl, "Merged", &o.merged) || !shader(kCheckHlsl, "Fill", &o.fill) || !shader(kCheckHlsl, "Compare", &o.compare)) return "its shaders do not compile";
  const auto buffer = [&](UINT bytes, D3D11_USAGE usage, UINT bind, UINT cpu, UINT misc, ID3D11Buffer** b) {
    const D3D11_BUFFER_DESC bd{bytes, usage, bind, cpu, misc, 0};
    return SUCCEEDED(d->CreateBuffer(&bd, nullptr, b));
  };
  // hold: written 32 bytes at a time, which a constant buffer does not allow everywhere; copied whole into cb.
  bool ok = buffer(kPasses * 32, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, &o.hold) && buffer(kPasses * 32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, &o.cb) &&
            buffer(16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, &o.seed) &&
            buffer(16, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, &o.sum) &&
            buffer(16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, &o.read);
  D3D11_TEXTURE2D_DESC t{256, 256, 1, 6, DXGI_FORMAT_R11G11B10_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_TEXTURECUBE};
  ok = ok && SUCCEEDED(d->CreateTexture2D(&t, nullptr, &o.noise));
  t.Width = t.Height = 128, t.MipLevels = kPasses, t.Format = DXGI_FORMAT_R32G32B32A32_TYPELESS, t.MiscFlags = 0;
  for (auto*& x : o.tex) ok = ok && SUCCEEDED(d->CreateTexture2D(&t, nullptr, &x));
  if (!ok) return "no memory for its textures";
  D3D11_SHADER_RESOURCE_VIEW_DESC s{DXGI_FORMAT_R11G11B10_FLOAT, D3D11_SRV_DIMENSION_TEXTURECUBE};
  s.TextureCube = {0, 1};
  ok = SUCCEEDED(d->CreateShaderResourceView(o.noise, &s, &o.noiseSrv));
  s.Format = DXGI_FORMAT_R32G32B32A32_UINT, s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY, s.Texture2DArray = {0, kPasses, 0, 6};
  D3D11_UNORDERED_ACCESS_VIEW_DESC u{DXGI_FORMAT_R11G11B10_FLOAT, D3D11_UAV_DIMENSION_TEXTURE2DARRAY};
  u.Texture2DArray = {0, 0, 6};
  ok = ok && SUCCEEDED(d->CreateUnorderedAccessView(o.noise, &u, &o.noiseUav));
  u.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
  for (int i = 0; i < 2; ++i) {
    ok = ok && SUCCEEDED(d->CreateShaderResourceView(o.tex[i], &s, &o.srv[i]));
    for (UINT m = 0; m < kPasses; ++m) u.Texture2DArray.MipSlice = m, ok = ok && SUCCEEDED(d->CreateUnorderedAccessView(o.tex[i], &u, &o.uav[i][m]));
  }
  D3D11_UNORDERED_ACCESS_VIEW_DESC r{DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER};
  r.Buffer = {0, 4, D3D11_BUFFER_UAV_FLAG_RAW};
  return ok && SUCCEEDED(d->CreateUnorderedAccessView(o.sum, &r, &o.sumUav)) ? nullptr : "its views are refused";
}

SetFn* g_set = nullptr;  // where the engine keeps d3d11's own CSSetShader (its hook would take our binds for DCS's)
void SetCs(ID3D11DeviceContext* c, ID3D11ComputeShader* s) {
  if (g_set && *g_set) (*g_set)(c, s, nullptr, 0);
  else c->CSSetShader(s, nullptr, 0);
}

void Drop() {
  for (auto*& x : g_held.u) Free(x);
  Free(g_held.src), Free(g_held.samp), Free(g_held.b7), Free(g_held.c1);
  g_held.n = 0;
}
void Release() {
  Drop();
  Own& o = g_own;
  Free(o.merged), Free(o.fill), Free(o.compare), Free(o.hold), Free(o.cb), Free(o.seed), Free(o.sum), Free(o.read), Free(o.noise), Free(o.noiseSrv), Free(o.noiseUav), Free(o.sumUav);
  for (int i = 0; i < 2; ++i) {
    Free(o.tex[i]), Free(o.srv[i]);
    for (auto*& x : o.uav[i]) Free(x);
  }
  g_asked = false;
}

// Takes over the pass bound now, the next of the run. False: not the shape we know; nothing of it is held.
bool Hold(ID3D11DeviceContext* c) {
  Held& h = g_held;
  if (h.n >= kPasses || (!h.n && FAILED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&h.c1))))) return false;
  ID3D11UnorderedAccessView* u = nullptr;
  ID3D11ShaderResourceView* s = nullptr;
  ID3D11SamplerState* p = nullptr;
  ID3D11Buffer *b0 = nullptr, *b7 = nullptr;
  UINT first0 = 0, num0 = 0, first7 = 0, num7 = 0;
  c->CSGetUnorderedAccessViews(0, 1, &u);
  c->CSGetShaderResources(0, 1, &s);
  c->CSGetSamplers(8, 1, &p);
  h.c1->CSGetConstantBuffers1(0, 1, &b0, &first0, &num0);
  h.c1->CSGetConstantBuffers1(7, 1, &b7, &first7, &num7);
  bool ok = u && s && p && b0 && b7;
  if (ok) {
    D3D11_UNORDERED_ACCESS_VIEW_DESC d;
    u->GetDesc(&d);
    ok = d.Format == DXGI_FORMAT_R11G11B10_FLOAT && d.ViewDimension == D3D11_UAV_DIMENSION_TEXTURE2DARRAY && d.Texture2DArray.MipSlice == static_cast<UINT>(h.n) + 1 &&
         d.Texture2DArray.FirstArraySlice == 0 && d.Texture2DArray.ArraySize == 6;
    D3D11_BUFFER_DESC a, b;
    b0->GetDesc(&a), b7->GetDesc(&b);
    ok = ok && a.ByteWidth >= first0 * 16 + 32 && b.ByteWidth >= first7 * 16 + kB7Bytes;
  }
  if (ok && !h.n) {
    ID3D11Resource *a = nullptr, *b = nullptr;
    ID3D11Texture2D* t = nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC d;
    s->GetDesc(&d), s->GetResource(&a), u->GetResource(&b);
    ok = a == b && d.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBE && d.TextureCube.MostDetailedMip == 0 && SUCCEEDED(b->QueryInterface(&t));
    if (ok) {
      D3D11_TEXTURE2D_DESC e;
      t->GetDesc(&e);
      ok = e.Width == 256 && e.Height == 256 && e.ArraySize == 6 && e.MipLevels > kPasses;
    }
    Free(t), Free(a), Free(b);
  } else if (ok) {
    ok = s == h.src && p == h.samp && b7 == h.b7 && first7 == h.first7;
  }
  if (ok) {
    const D3D11_BOX box{first0 * 16, 0, 0, first0 * 16 + 32, 1, 1};
    c->CopySubresourceRegion(g_own.hold, 0, static_cast<UINT>(h.n) * 32, 0, 0, b0, 0, &box);
    h.u[h.n] = u, u = nullptr;
    if (!h.n) h.src = s, h.samp = p, h.b7 = b7, h.first7 = first7, h.num7 = num7, s = nullptr, p = nullptr, b7 = nullptr;
    ++h.n;
  }
  Free(u), Free(s), Free(p), Free(b0), Free(b7);
  if (!h.n) Drop();
  return ok;
}

// What is bound where we bind. everywhere: a UAV bound here takes the same texture out of every stage's inputs; between DCS's passes
// that is what its own next bind does, behind them (a run that stopped) DCS may already read the cube.
struct Saved {
  ID3D11ComputeShader* cs = nullptr;
  ID3D11UnorderedAccessView* u[kPasses] = {};
  ID3D11Buffer *b0 = nullptr, *b7 = nullptr;
  UINT f0 = 0, n0 = 0, f7 = 0, n7 = 0;
  ID3D11SamplerState* p = nullptr;
  ID3D11ShaderResourceView* s[6][D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = {};
  UINT ns;
  bool all;
  Saved(ID3D11DeviceContext* c, bool everywhere) : ns(everywhere ? D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT : 2), all(everywhere) {
    UINT none = 0;
    c->CSGetShader(&cs, nullptr, &none);
    c->CSGetUnorderedAccessViews(0, kPasses, u);
    g_held.c1->CSGetConstantBuffers1(0, 1, &b0, &f0, &n0), g_held.c1->CSGetConstantBuffers1(7, 1, &b7, &f7, &n7);
    c->CSGetSamplers(8, 1, &p);
    c->CSGetShaderResources(0, ns, s[0]);
    if (all) c->VSGetShaderResources(0, ns, s[1]), c->PSGetShaderResources(0, ns, s[2]), c->GSGetShaderResources(0, ns, s[3]), c->HSGetShaderResources(0, ns, s[4]), c->DSGetShaderResources(0, ns, s[5]);
  }
  void Restore(ID3D11DeviceContext* c) {
    static const UINT keep[kPasses] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u};  // append buffers keep their counters
    ID3D11ShaderResourceView* const none[2] = {};
    c->CSSetShaderResources(0, 2, none);
    c->CSSetUnorderedAccessViews(0, kPasses, u, keep);
    c->CSSetShaderResources(0, ns, s[0]);
    if (all) c->VSSetShaderResources(0, ns, s[1]), c->PSSetShaderResources(0, ns, s[2]), c->GSSetShaderResources(0, ns, s[3]), c->HSSetShaderResources(0, ns, s[4]), c->DSSetShaderResources(0, ns, s[5]);
    g_held.c1->CSSetConstantBuffers1(0, 1, &b0, &f0, &n0), g_held.c1->CSSetConstantBuffers1(7, 1, &b7, &f7, &n7);
    c->CSSetSamplers(8, 1, &p);
    SetCs(c, cs);
    Free(cs), Free(b0), Free(b7), Free(p);
    for (auto*& x : u) Free(x);
    for (auto& a : s)
      for (auto*& x : a) Free(x);
  }
};
// One dispatch, with the held passes' constants. Between Saved and Restore.
void Merged(ID3D11DeviceContext* c, DispatchFn next, ID3D11ShaderResourceView* src, ID3D11UnorderedAccessView* const* to) {
  ID3D11UnorderedAccessView* const none[kPasses] = {};
  c->CopyResource(g_own.cb, g_own.hold);
  c->CSSetUnorderedAccessViews(0, kPasses, none, nullptr);
  c->CSSetShaderResources(0, 1, &src);
  c->CSSetUnorderedAccessViews(0, kPasses, to, nullptr);
  c->CSSetConstantBuffers(0, 1, &g_own.cb);
  g_held.c1->CSSetConstantBuffers1(7, 1, &g_held.b7, &g_held.first7, &g_held.num7);
  c->CSSetSamplers(8, 1, &g_held.samp);
  SetCs(c, g_own.merged);
  next(c, 528, 1, 1);
  c->CSSetUnorderedAccessViews(0, kPasses, none, nullptr);
}
// Runs the held passes. Behind the seventh everywhere = false; for a run that stopped: true.
void Finish(ID3D11DeviceContext* c, DispatchFn next, bool everywhere) {
  if (g_held.n) {
    Saved was(c, everywhere);
    Merged(c, next, g_held.src, g_held.u);
    was.Restore(c);
  }
  Drop();
}

// --- the check: a run DCS's way, and beside each pass (behind its Hold and its own dispatch) the same shader into our texture ---------
void ShadowPass(ID3D11DeviceContext* c, DispatchFn next, UINT groups, UINT seed) {
  const int i = g_held.n - 1;
  if (!i) {
    Saved was(c, false);
    const UINT v[4] = {seed};
    c->UpdateSubresource(g_own.seed, 0, nullptr, v, 0, 0);
    ID3D11UnorderedAccessView* u[kPasses] = {g_own.noiseUav};
    c->CSSetUnorderedAccessViews(0, kPasses, u, nullptr);
    c->CSSetConstantBuffers(0, 1, &g_own.seed);
    SetCs(c, g_own.fill);
    next(c, 16, 16, 6);
    was.Restore(c);
    // no filter's result, and not the same on the two sides: a dispatch that did not run is no equal one
    const float poison[2][4] = {{-1, -1, -1, -1}, {-2, -2, -2, -2}};
    for (int k = 0; k < 2; ++k)
      for (auto* x : g_own.uav[k]) c->ClearUnorderedAccessViewFloat(x, poison[k]);
  }
  c->CSSetUnorderedAccessViews(0, 1, &g_own.uav[0][i], nullptr);
  c->CSSetShaderResources(0, 1, &g_own.noiseSrv);
  next(c, groups, groups, 6);
  c->CSSetUnorderedAccessViews(0, 1, &g_held.u[i], nullptr);
  c->CSSetShaderResources(0, 1, &g_held.src);
}
void EndCheck(ID3D11DeviceContext* c, DispatchFn next) {
  Saved was(c, false);
  Merged(c, next, g_own.noiseSrv, g_own.uav[1]);
  const UINT zero[4] = {};
  c->ClearUnorderedAccessViewUint(g_own.sumUav, zero);
  c->CSSetShaderResources(0, 2, g_own.srv);
  c->CSSetUnorderedAccessViews(0, 1, &g_own.sumUav, nullptr);
  SetCs(c, g_own.compare);
  next(c, (kTexels + 63) / 64, 1, 1);
  was.Restore(c);
  c->CopyResource(g_own.read, g_own.sum);
  g_asked = true;
  Drop();
}
struct Answer {
  UINT differ = 0, seen = 0, lit = 0;
  bool Sound() const { return seen == kTexels && lit > kTexels / 2; }
};
// True: a check's answer. wait: the tests and the bench.
bool Poll(ID3D11DeviceContext* c, Answer& a, bool wait = false) {
  D3D11_MAPPED_SUBRESOURCE m{};
  if (!g_asked || FAILED(c->Map(g_own.read, 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) return false;
  memcpy(&a, m.pData, sizeof(a));
  c->Unmap(g_own.read, 0);
  g_asked = false;
  return true;
}

}  // namespace cubemerge
