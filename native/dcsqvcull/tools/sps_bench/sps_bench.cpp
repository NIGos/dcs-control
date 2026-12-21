// Vendor multi-view (NVAPI single-pass stereo with a full second position) on DCS's own surface draws: what a merged pass
// saves, and where the prototype of 2026-11-19 lost it (EVALUATION.md 1.1). Arms, costs and the go / no-go line: README.md.
//   sps_bench.exe SCENE.sps [--pair lr|pf] [--reps N] [--off 1|5] [--verify-only] [--warp]
// The scene (make_scene.py) holds the recorded draws of all four views in DCS's order, with the terrain's own geometry, the
// recorded constants of every slot the shaders read, and DCS's own vertex and pixel shader. Textures are noise. The forest is
// synthetic: 90,000 trees of 48 triangles on the recorded surface, a list per view as DCS has.
// A merged draw uses the clones of src/per_eye_pass.h (vertex: a second position from the other view's rows; pixel: the view's
// own constants by slice). Without the vendor mode a geometry shader does the same from the same clones: that is how WARP
// checks the images, and it is the portable arm on any card.
#define main ccull_bench_main
#include "../compute_cull_bench/compute_cull_bench.cpp"
#undef main
#define DCSQV_PEP_NO_RUNTIME
#include <atomic>
#include <unordered_set>
#include "../../src/nvapi_sps_min.h"
#include "../../src/per_eye_pass.h"
#include "../../src/sps_rows.h"

static UINT OFF = 1;  // slices between the two views (1: layers interleaved; 5: DCS's five colour slices stay in one block)
struct View { uint32_t w, h; uint8_t cb[5][4096]; ComPtr<ID3D11Buffer> b[5]; };
static const int kSlots5[5] = {1, 7, 10, 11, 12};
static View views[4];
static std::vector<uint8_t> vsCode, psCode;

static bool loadSps(const char* p) {
  FILE* f = fopen(p, "rb");
  if (!f) return false;
  char mg[4]; uint32_t h[4];
  bool ok = fread(mg, 4, 1, f) == 1 && !memcmp(mg, "SPS1", 4) && fread(h, 16, 1, f) == 1;
  if (!ok) { fclose(f); return false; }
  vsCode.resize(h[2]); psCode.resize(h[3]);
  ok = fread(vsCode.data(), 1, h[2], f) == h[2] && fread(psCode.data(), 1, h[3], f) == h[3];
  for (auto& v : views) ok = ok && fread(&v.w, 8, 1, f) == 1 && fread(v.cb, sizeof v.cb, 1, f) == 1;
  patches.resize(h[0]); draws.resize(h[1]);
  for (auto& q : patches) {
    uint32_t n[2]; ok = ok && fread(n, 8, 1, f) == 1; if (!ok) break;
    q.v.resize(n[0]); q.idx.resize(n[1]);
    ok = fread(q.v.data(), 36, n[0], f) == n[0] && fread(q.idx.data(), 4, n[1], f) == n[1];
  }
  for (auto& d : draws) ok = ok && fread(&d, sizeof d, 1, f) == 1;
  fclose(f); return ok;
}
static const uint8_t* rowOf(int view, uint32_t cb, uint32_t row) {
  for (int s = 0; s < 5; ++s) if (kSlots5[s] == (int)cb && row < 256) return views[view].cb[s] + row * 16;
  return nullptr;
}

// ---- the rows that differ between the views (four recorded frames, both pairings); everything else must be equal: checked
static const auto kRows11 = spsrows::Rows11(), kRows7 = spsrows::Rows7();

static const char* kX = R"H(
cbuffer P : register(b0) { uint4 q; };   // q.x: slices between the views, q.y: vertical flip unused
Texture2DArray<float2> tc : register(t0); Texture2DArray<float2> tm : register(t1); Texture2DArray<float> td : register(t2); Texture2D<float> tp : register(t3);
float4 vsFull(uint i:SV_VertexID):SV_Position { return float4(i==1?3:-1, i==2?-3:1, 0, 1); }
float psDepth(float4 p:SV_Position):SV_Depth { return tp[p.xy]; }                                    // prefill, and the occluders before the clock
float psDepthA(float4 p:SV_Position):SV_Depth { return td[uint3(p.xy,q.y)]; }                         // depth from a slice
struct O { float2 c[5]:SV_Target0; float2 m:SV_Target5; float d:SV_Depth; };
O comp(float4 p, bool pre) {
  float d=td[uint3(p.xy,q.x)]; if (d==0) discard; if (pre && d==tp[p.xy]) discard;
  O o; o.d=d; o.m=tm[uint3(p.xy,q.x)];
  [unroll] for (uint i=0;i<5;++i) o.c[i]=tc[uint3(p.xy, q.x==1 ? 2*i+1 : i+q.x)];
  return o;
}
O psComp(float4 p:SV_Position) { return comp(p,false); }
O psCompP(float4 p:SV_Position) { return comp(p,true); }

struct V { float4 a:COLOR0; float4 b:COLOR1; float4 p:SV_Position; float3 t:TEXCOORD0; };
struct I { V v; float4 r:NV_XYZW_RIGHT; nointerpolation uint m:NV_VIEWPORT_MASK; };
struct G { V v; nointerpolation uint rt:SV_RenderTargetArrayIndex; nointerpolation uint vp:SV_ViewportArrayIndex; };
[maxvertexcount(6)] void gsTwo(triangle I i[3], inout TriangleStream<G> s) {
  G o; uint k;
  if (i[0].m&0xffff) { for (k=0;k<3;++k) { o.v=i[k].v; o.rt=0; o.vp=0; s.Append(o); } s.RestartStrip(); }
  if (i[0].m>>16) { for (k=0;k<3;++k) { o.v=i[k].v; o.v.p=i[k].r; o.rt=q.x; o.vp=1; s.Append(o); } }
}

// DCS's surface vertex shader written out (what its pixel shader reads: COLOR0 and the position), the view by instance
struct SurfV { float3 P; uint next; float3 N; float maxEdge; float depth; };
StructuredBuffer<SurfV> cur : register(t0); StructuredBuffer<SurfV> nxt : register(t1);
cbuffer D0 : register(b1) { float4 d[11]; }; cbuffer C10 : register(b10) { float4 c10[14]; }; cbuffer C11 : register(b11) { float4 c11[49]; };
cbuffer Two : register(b2) { float4 vr[8]; uint4 sel; };   // clip rows of both views; sel.x: first view, sel.y: slices between
G vsIndex(uint vid:SV_VertexID, uint inst:SV_InstanceID) {
  precise float4 r2,r3; SurfV c=cur[vid], n=nxt[c.next]; float4 q4=float4(n.P,1);
  r3=float4(dot(q4,d[1]),dot(q4,d[2]),dot(q4,d[3]),1);
  float3 w=float3(dot(r3,d[7]),dot(r3,d[8]),dot(r3,d[9]))-c10[9].xyz; float f=1;
  if (c11[44].x!=1) {
    int l=(int)d[0].x; float3 s=c11[clamp(l,0,3)+45].xzw; if (l<0) s*=exp2((float)-l);
    float lo=max(s.x,s.y-n.maxEdge), hi=max((s.z-s.x)*.1+s.x,s.z-n.maxEdge); f=1-saturate((length(w)-lo)/(hi-lo));
  }
  float4 m=float4(f*(c.P-r3.xyz)+r3.xyz,1); r2=float4(dot(m,d[7]),dot(m,d[8]),dot(m,d[9]),dot(m,d[10]));
  uint v=sel.x+inst; G o; o.v.a=r2; o.v.b=0; o.v.t=0; o.rt=v*sel.y; o.vp=v;
  o.v.p=float4(dot(r2,vr[v*4]),dot(r2,vr[v*4+1]),dot(r2,vr[v*4+2]),dot(r2,vr[v*4+3])); return o;
}

// the forest: a list of (position, views) per draw; 48 triangles a tree
StructuredBuffer<float4> trees : register(t0);
V tree(uint vid, uint inst, out float4 w, out uint bits) {
  float4 t=trees[inst]; bits=asuint(t.w); uint tri=vid/3, k=vid%3; float a=tri*.7853982, h=tri/48.0*9, r=(1-h/11)*3.2;
  w=float4(t.xyz+float3(cos(a+(k==1)*.6)*(k?r:0),h+(k==2)*2.2,sin(a+(k==1)*.6)*(k?r:0)),1); V o; o.a=w; o.b=float4(k&1,k>>1,tri,0); o.t=0; o.p=0; return o;
}
V vsTree(uint vid:SV_VertexID, uint inst:SV_InstanceID) { float4 w; uint b; V o=tree(vid,inst,w,b); o.p=float4(dot(w,vr[0]),dot(w,vr[1]),dot(w,vr[2]),dot(w,vr[3])); return o; }
struct S { V v; float4 r:NV_XYZW_RIGHT; nointerpolation uint m:NV_VIEWPORT_MASK; };
S vsTree2(uint vid:SV_VertexID, uint inst:SV_InstanceID) {
  float4 w; uint b; S o; o.v=tree(vid,inst,w,b); o.v.p=float4(dot(w,vr[0]),dot(w,vr[1]),dot(w,vr[2]),dot(w,vr[3]));
  o.r=float4(dot(w,vr[4]),dot(w,vr[5]),dot(w,vr[6]),dot(w,vr[7])); o.m=sel.z ? (b&1)|((b&2)<<16) : 0x20001; return o;
}
struct T { float4 c[5]:SV_Target0; float4 m:SV_Target5; };
T psTree(V i) { float n=frac(sin(dot(floor(i.b.xy*9)+i.b.z,float2(12.9,78.2)))*43758.5); if (n<.3) discard; T o; o.m=i.a.x*.001; for (uint k=0;k<5;++k) o.c[k]=frac(n*(k+1)+i.a*.01); return o; }
)H";

// ---- targets as DCS has them: five R8G8 slices, motion vectors, D32S8; one = one view, two = both in arrays
struct GB {
  UINT w = 0, h = 0; bool two = false; ComPtr<ID3D11Texture2D> c, m, d;
  ComPtr<ID3D11RenderTargetView> rtv[3][6]; ComPtr<ID3D11DepthStencilView> dsv[3];  // view 0, view 1, both
  ComPtr<ID3D11ShaderResourceView> sc, sm, sd;
};
static UINT layer(bool two, UINT i, UINT v) { return !two ? i : OFF == 1 ? 2 * i + v : i + v * OFF; }
static GB makeGB(UINT w, UINT h, bool two) {
  GB g; g.w = w; g.h = h; g.two = two; const UINT RT = D3D11_BIND_RENDER_TARGET | SR, n = two ? OFF + 1 : 1;
  D3D11_TEXTURE2D_DESC d{w, h, 1, two ? 5 + (OFF == 1 ? 5 : OFF) : 5, DXGI_FORMAT_R8G8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, RT, 0, 0}; HR(dev->CreateTexture2D(&d, nullptr, &g.c));
  HR(dev->CreateShaderResourceView(g.c.Get(), nullptr, &g.sc));
  d.ArraySize = n; d.Format = DXGI_FORMAT_R16G16_FLOAT; HR(dev->CreateTexture2D(&d, nullptr, &g.m));
  D3D11_SHADER_RESOURCE_VIEW_DESC s{}; s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY; s.Texture2DArray = {0, 1, 0, n}; s.Format = d.Format; HR(dev->CreateShaderResourceView(g.m.Get(), &s, &g.sm));
  d.Format = DXGI_FORMAT_R32G8X24_TYPELESS; d.BindFlags = D3D11_BIND_DEPTH_STENCIL | SR; HR(dev->CreateTexture2D(&d, nullptr, &g.d));
  s.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS; HR(dev->CreateShaderResourceView(g.d.Get(), &s, &g.sd));
  for (UINT v = 0; v < (two ? 3u : 1u); ++v) {
    const UINT at = v == 1 ? 1 : 0, cnt = v == 2 ? OFF + 1 : 1;
    for (UINT i = 0; i < 6; ++i) {
      D3D11_RENDER_TARGET_VIEW_DESC r{}; r.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY; r.Format = i < 5 ? DXGI_FORMAT_R8G8_UNORM : DXGI_FORMAT_R16G16_FLOAT;
      r.Texture2DArray = {0, i < 5 ? layer(two, i, at) : at * OFF, cnt}; HR(dev->CreateRenderTargetView(i < 5 ? g.c.Get() : g.m.Get(), &r, &g.rtv[v][i]));
    }
    D3D11_DEPTH_STENCIL_VIEW_DESC z{}; z.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT; z.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY; z.Texture2DArray = {0, at * OFF, cnt};
    HR(dev->CreateDepthStencilView(g.d.Get(), &z, &g.dsv[v]));
  }
  return g;
}
static std::vector<uint32_t> readSlice(ID3D11Texture2D* t, UINT slice, UINT w, UINT h, UINT bpp, UINT keep) {
  D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); d.ArraySize = 1; d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ComPtr<ID3D11Texture2D> s; HR(dev->CreateTexture2D(&d, nullptr, &s)); ctx->CopySubresourceRegion(s.Get(), 0, 0, 0, 0, t, slice, nullptr);
  D3D11_MAPPED_SUBRESOURCE m; HR(ctx->Map(s.Get(), 0, D3D11_MAP_READ, 0, &m)); std::vector<uint32_t> o((size_t)w * h, 0);
  for (UINT y = 0; y < h; ++y) for (UINT x = 0; x < w; ++x) memcpy(&o[(size_t)y * w + x], (char*)m.pData + (size_t)y * m.RowPitch + x * bpp, keep);
  ctx->Unmap(s.Get(), 0); return o;
}
using Img = std::array<std::vector<uint32_t>, 7>;
static Img readView(const GB& g, UINT v, UINT w, UINT h) {
  Img o; for (UINT i = 0; i < 5; ++i) o[i] = readSlice(g.c.Get(), layer(g.two, i, v), w, h, 2, 2);
  o[5] = readSlice(g.m.Get(), g.two ? v * OFF : 0, w, h, 4, 4); o[6] = readSlice(g.d.Get(), g.two ? v * OFF : 0, w, h, 8, 4); return o;
}

struct Arm {
  std::string n; std::string what;
  bool merged = false, arrays = false, modeOn = false, offTarget = false, only0 = false, nullPs = false, stockPs = false;
  bool occ1 = true;                                  // the second view's occluders in its slice
  bool cost = false, native0 = false, native1 = false;  // every added pass; the first view's motion vectors and depth are the array itself; all of the second's
  int path = 0;                                      // 0 vendor mode, 1 geometry shader, 2 the view from the vertex shader
  bool cull = false; int forest = 0;                 // 1 a list per view, 2 the whole list to both, 3 the union with two bits a tree
  bool check = true;
};

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 2) { printf("usage: sps_bench SCENE.sps [--pair lr|pf] [--reps N] [--off 1|5] [--verify-only] [--warp]\n"); return 1; }
  int reps = 200; bool verifyOnly = false, warp = false, pf = false;
  for (int i = 2; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--reps") reps = atoi(argv[++i]);
    else if (a == "--pair") pf = !strcmp(argv[++i], "pf");
    else if (a == "--off") OFF = (UINT)atoi(argv[++i]);
    else if (a == "--verify-only") verifyOnly = true;
    else if (a == "--warp") warp = true;
  }
  if (OFF != 1 && OFF != 5) return 1;
  QueryPerformanceFrequency(&qf);
  if (!loadSps(argv[1])) { printf("cannot read %s\n", argv[1]); return 5; }
  const int V[2] = {0, pf ? 2 : 1};
  ComPtr<IDXGIFactory4> fac; HR(CreateDXGIFactory1(IID_PPV_ARGS(&fac))); ComPtr<IDXGIAdapter1> ad; DXGI_ADAPTER_DESC1 dd{};
  if (warp) { HR(fac->EnumWarpAdapter(IID_PPV_ARGS(&ad))); ad->GetDesc1(&dd); }
  else for (UINT i = 0; fac->EnumAdapters1(i, &ad) == S_OK; ++i) { ad->GetDesc1(&dd); if (!(dd.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) break; ad.Reset(); }
  if (!ad) return 4;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1; HR(D3D11CreateDevice(ad.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, getenv("SPS_DEBUG") ? D3D11_CREATE_DEVICE_DEBUG : 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx));
  // The vendor mode: only on NVIDIA, only when the driver says yes; else its arms are left out and nothing of it is called.
  nvsps::Api api; bool sps = false;
  if (dd.VendorId == 0x10DE && !warp) {
    nvsps::QuerySps qs{nvsps::kQuerySpsVer, 0}; const int b = nvsps::Bind(LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), api);
    sps = !b && api.query(dev.Get(), &qs) == nvsps::kOk && (qs.bits & 3) == 3;
  }
  D3D11_FEATURE_DATA_D3D11_OPTIONS3 o3{}; dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS3, &o3, sizeof o3);
  printf("scene %s, pair %s, %ls, vendor multi-view %s, view index from the vertex shader %s, %u slices apart\n", argv[1], pf ? "left periphery + left focus" : "left + right periphery",
         dd.Description, sps ? "yes" : "no (not used)", o3.VPAndRTArrayIndexFromAnyShaderFeedingRasterizer ? "yes" : "no", OFF);

  // ---- can one array serve DCS's own views? colour: DCS reads arrays; motion vectors and depth: it declares Texture2D
  {
    GB t = makeGB(64, 64, true); ComPtr<ID3D11ShaderResourceView> v; D3D11_SHADER_RESOURCE_VIEW_DESC s{}; s.Format = DXGI_FORMAT_R16G16_FLOAT; s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; s.Texture2D = {0, 1};
    const HRESULT a = dev->CreateShaderResourceView(t.m.Get(), &s, &v); D3D11_DEPTH_STENCIL_VIEW_DESC z{}; z.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT; z.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D; ComPtr<ID3D11DepthStencilView> zv;
    const HRESULT b = dev->CreateDepthStencilView(t.d.Get(), &z, &zv);
    printf("a Texture2D view on slice 0 of an array: motion vectors 0x%08lx, depth 0x%08lx (0: DCS's own views would work on it; slice 1 has no such view in D3D11)\n", (unsigned long)a, (unsigned long)b);
  }

  // ---- shaders
  pep::PatchOpts po; po.rows = kRows11.data(); po.nRows = (uint32_t)kRows11.size(); const auto vp2 = pep::PatchVsDualPosition(vsCode.data(), vsCode.size(), po);
  const pep::PsViewBuffer pb[2] = {{11, kRows11.data(), (uint32_t)kRows11.size()}, {7, kRows7.data(), (uint32_t)kRows7.size()}};
  pep::PsPatchOpts ppo; ppo.bufs = pb; ppo.nBufs = 2; ppo.viewStep = OFF; const auto pp2 = pep::PatchPsViewSelect(psCode.data(), psCode.size(), ppo);
  printf("clones: vertex shader %s (%u rows, varyings per view 0x%x), pixel shader %s (%zu rows)\n", pep::PatchWhyName(vp2.why), (unsigned)vp2.rows.size(), vp2.viewVaryings, pep::PatchWhyName(pp2.why), pp2.rows.size());
  if (vp2.why != pep::kPwOk || pp2.why != pep::kPwOk) return 6;
  auto cc = [&](const char* e, const char* t) { ComPtr<ID3DBlob> b, er; if (FAILED(D3DCompile(kX, strlen(kX), "x", nullptr, nullptr, e, t, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &er))) { printf("%s: %s\n", e, er ? (char*)er->GetBufferPointer() : "?"); exit(3); } return b; };
  auto mkV = [&](const char* e) { auto b = cc(e, "vs_5_0"); ComPtr<ID3D11VertexShader> s; HR(dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s)); return s; };
  auto mkP = [&](const char* e) { auto b = cc(e, "ps_5_0"); ComPtr<ID3D11PixelShader> s; HR(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s)); return s; };
  auto stereo = [&](const void* p, size_t n) {
    nvsps::CustomSemantic sem[2] = {nvsps::MakeSemantic(nvsps::kSemXyzwRight, "NV_XYZW_RIGHT"), nvsps::MakeSemantic(nvsps::kSemViewportMask, "NV_VIEWPORT_MASK")}; nvsps::CreateVsEx x{nvsps::kCreateVsExVer, 2, sem, FALSE, FALSE};
    ComPtr<ID3D11VertexShader> s; const int st = api.createVsEx(dev.Get(), p, n, nullptr, &x, &s); if (st || !s) { printf("vendor shader refused: %d\n", st); exit(7); } return s;
  };
  ComPtr<ID3D11VertexShader> vs, vsC, vsS, vsFull = mkV("vsFull"), vsTree = mkV("vsTree"), vsTreeC = mkV("vsTree2"), vsTreeS, vsIdx; ComPtr<ID3D11PixelShader> ps, psC;
  HR(dev->CreateVertexShader(vsCode.data(), vsCode.size(), nullptr, &vs)); HR(dev->CreateVertexShader(vp2.blob.data(), vp2.blob.size(), nullptr, &vsC));
  HR(dev->CreatePixelShader(psCode.data(), psCode.size(), nullptr, &ps)); HR(dev->CreatePixelShader(pp2.blob.data(), pp2.blob.size(), nullptr, &psC));
  if (sps) { vsS = stereo(vp2.blob.data(), vp2.blob.size()); auto b = cc("vsTree2", "vs_5_0"); vsTreeS = stereo(b->GetBufferPointer(), b->GetBufferSize()); }
  const bool index = o3.VPAndRTArrayIndexFromAnyShaderFeedingRasterizer; if (index) vsIdx = mkV("vsIndex");
  auto psTree = mkP("psTree"), psDepth = mkP("psDepth"), psDepthA = mkP("psDepthA"), psComp = mkP("psComp"), psCompP = mkP("psCompP");
  ComPtr<ID3D11GeometryShader> gs; { auto b = cc("gsTwo", "gs_5_0"); HR(dev->CreateGeometryShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &gs)); }

  // ---- constants
  auto cbuf = [&](const void* p, size_t n) { n = (n + 15) & ~(size_t)15; return buf(n, CBB, p); };
  for (int v : V) for (int s = 0; s < 5; ++s) views[v].b[s] = buf(4096, CBB, views[v].cb[s]);
  for (uint32_t r : {9u, 10u, 11u, 12u, 13u, 77u}) if (memcmp(rowOf(V[0], 10, r), rowOf(V[1], 10, r), 16)) printf("NOTE b10 row %u differs between the views\n", r);
  for (uint32_t r : {35u, 40u, 45u, 46u, 47u, 48u, 68u, 108u, 109u, 110u, 120u, 121u, 122u, 123u, 128u, 129u}) if (memcmp(rowOf(V[0], 11, r), rowOf(V[1], 11, r), 16)) printf("NOTE b11 row %u differs between the views\n", r);
  if (memcmp(rowOf(V[0], 12, 0), rowOf(V[1], 12, 0), 16)) printf("NOTE b12 row 0 differs between the views\n");
  ComPtr<ID3D11Buffer> inj[3], injPs, two[3], tree1[2], qcb[2]; const uint32_t masks[3] = {0x20001, 1, 0x20000};
  for (int k = 0; k < 3; ++k) { std::vector<uint8_t> b((vp2.rows.size() + 1) * 16); for (size_t i = 0; i < vp2.rows.size(); ++i) memcpy(&b[i * 16], rowOf(V[1], 11, vp2.rows[i]), 16); memcpy(&b[vp2.rows.size() * 16], &masks[k], 4); inj[k] = cbuf(b.data(), b.size()); }
  { std::vector<uint8_t> b((pp2.rows.size() * 2 + OFF) * 16); for (size_t i = 0; i < pp2.rows.size(); ++i) for (UINT v = 0; v < 2; ++v) memcpy(&b[(2 * i + v * OFF) * 16], rowOf(V[v], pp2.rows[i].first, pp2.rows[i].second), 16); injPs = cbuf(b.data(), b.size()); }
  for (int k = 0; k < 5; ++k) {  // clip rows of both views; k 0-2: both / first / second by index; 3, 4: one view first (the trees' own passes)
    struct { float r[8][4]; uint32_t s[4]; } t; for (int v = 0; v < 2; ++v) memcpy(t.r[v * 4], rowOf(V[k == 4 ? v ^ 1 : v], 11, 20), 64);
    t.s[0] = k == 2; t.s[1] = OFF; t.s[2] = 1; t.s[3] = 0; (k < 3 ? two[k] : tree1[k - 3]) = cbuf(&t, sizeof t);
  }
  ComPtr<ID3D11Buffer> whole; { struct { float r[8][4]; uint32_t s[4]; } t{}; for (int v = 0; v < 2; ++v) memcpy(t.r[v * 4], rowOf(V[v], 11, 20), 64); whole = cbuf(&t, sizeof t); }
  for (UINT k = 0; k < 2; ++k) { const uint32_t q[4] = {OFF, k * OFF, 0, 0}; qcb[k] = cbuf(q, 16); }

  // ---- patches, the draw lists and their union (two subsequences of one order)
  for (auto& q : patches) { q.vb = buf(q.v.size() * 36, SR, q.v.data(), ST, 36, D3D11_USAGE_IMMUTABLE); q.srv = srvS(q.vb.Get()); q.ib = buf(q.idx.size() * 4, D3D11_BIND_INDEX_BUFFER, q.idx.data(), 0, 0, D3D11_USAGE_IMMUTABLE); }
  std::vector<uint32_t> list[2]; for (uint32_t i = 0; i < draws.size(); ++i) for (int k = 0; k < 2; ++k) if ((int)draws[i].view == V[k]) list[k].push_back(i);
  struct U { uint32_t d; int m; }; std::vector<U> uni; size_t common = 0; uint64_t tr[2] = {}, tu = 0;
  {
    auto same = [&](uint32_t a, uint32_t b) { return draws[a].patch == draws[b].patch && draws[a].next == draws[b].next && draws[a].count == draws[b].count && !memcmp(draws[a].cb0, draws[b].cb0, 176); };
    size_t j = 0;
    for (uint32_t a : list[0]) { size_t k = j; while (k < list[1].size() && !same(a, list[1][k])) ++k; if (k == list[1].size()) { uni.push_back({a, 1}); continue; } for (; j < k; ++j) uni.push_back({list[1][j], 2}); uni.push_back({a, 0}); ++j; ++common; }
    for (; j < list[1].size(); ++j) uni.push_back({list[1][j], 2});
    for (int k = 0; k < 2; ++k) for (uint32_t i : list[k]) tr[k] += draws[i].count / 3; for (auto& u : uni) tu += draws[u.d].count / 3;
  }
  printf("draws %zu + %zu, %zu in both, union %zu; triangles %.2f + %.2f M, union %.2f M (a perfect front end would go from %.2f to %.2f)\n", list[0].size(), list[1].size(), common, uni.size(), tr[0] / 1e6, tr[1] / 1e6, tu / 1e6, (tr[0] + tr[1]) / 1e6, tu / 1e6);

  // ---- the forest
  std::vector<std::array<float, 4>> tl[3]; const int kTrees = 90000; ComPtr<ID3D11ShaderResourceView> tsrv[3];  // per view, union
  {
    std::mt19937 r(3); std::vector<uint32_t> src; for (auto& u : uni) src.push_back(u.d);
    auto sees = [&](int v, const float* p) { float c[4]; for (int k = 0; k < 4; ++k) { float w[4]; memcpy(w, rowOf(V[v], 11, 20 + k), 16); c[k] = w[0] * p[0] + w[1] * p[1] + w[2] * p[2] + w[3]; } const float e = 14 * 2.5f; return c[3] > 1 && std::fabs(c[0]) < c[3] + e && std::fabs(c[1]) < c[3] + e; };
    for (int tries = 0; (int)tl[2].size() < kTrees && tries < 60000000; ++tries) {
      const Draw& d = draws[src[r() % src.size()]]; const Vtx& x = patches[d.patch].v[((uint64_t)r() << 8 | (r() & 255)) % patches[d.patch].v.size()]; std::array<float, 4> t; for (int k = 0; k < 3; ++k) t[k] = x.P[k] + F(d.cb0, 7 + k, 3);
      const uint32_t bits = (sees(0, t.data()) ? 1u : 0u) | (sees(1, t.data()) ? 2u : 0u); if (!bits) continue; memcpy(&t[3], &bits, 4); tl[2].push_back(t); for (int v = 0; v < 2; ++v) if (bits >> v & 1) tl[v].push_back(t);
    }
    for (int k = 0; k < 3; ++k) { if (tl[k].empty()) tl[k].push_back({0, 0, 0, 0}); tsrv[k] = srvS(buf(tl[k].size() * 16, SR, tl[k].data(), ST, 16).Get()); }
    printf("trees %zu + %zu, union %zu\n", tl[0].size(), tl[1].size(), tl[2].size());
  }

  // ---- the compute cull of W-9 (c8), one view or the union of two (a leaf goes only when it is invisible in both)
  std::string cs1 = kHlsl; auto rep = [&](const char* a, const char* b) { const size_t p = cs1.find(a); if (p == std::string::npos) { printf("cull shader changed: %s\n", a); exit(3); } cs1.replace(p, strlen(a), b); };
  rep("float4 X, Y, Wr;", "float4 Xa, Ya, Wa;"); rep("StructuredBuffer<DrawRec> draws", "cbuffer Other : register(b1) { float4 Xb, Yb, Wb; };\nstatic float4 X, Y, Wr;\nStructuredBuffer<DrawRec> draws");
  rep("bool reject(float3 lo", "bool rejectV(float3 lo"); rep("struct FuzzBox", "bool reject(float3 lo, float3 hi, float3 T, float3 N) {\n X=Xa; Y=Ya; Wr=Wa; if (!rejectV(lo,hi,T,N)) return false;\n#ifdef UNION\n X=Xb; Y=Yb; Wr=Wb; return rejectV(lo,hi,T,N);\n#else\n return true;\n#endif\n}\nstruct FuzzBox");
  auto csx = [&](const char* e, bool u) { D3D_SHADER_MACRO m[3] = {{"LEAF", "8"}, {u ? "UNION" : nullptr, "1"}, {nullptr, nullptr}}; ComPtr<ID3DBlob> b, er; if (FAILED(D3DCompile(cs1.c_str(), cs1.size(), "cull", m, nullptr, e, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &er))) { printf("%s: %s\n", e, er ? (char*)er->GetBufferPointer() : "?"); exit(3); } ComPtr<ID3D11ComputeShader> s; HR(dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s)); return s; };
  ComPtr<ID3D11ComputeShader> cCl[2], cScan, cScat; const UINT kMin = 1024; uint32_t nt = 0, ng = 0; ComPtr<ID3D11ShaderResourceView> sIdx, sBox;
  struct CullList { std::vector<U> l; ComPtr<ID3D11Buffer> fcb, ocb; ComPtr<ID3D11ShaderResourceView> rec, chunk; uint32_t nChunk = 0; std::vector<int> slot; } cl[3];
  ComPtr<ID3D11Buffer> bArgs, bOut; ComPtr<ID3D11UnorderedAccessView> cu[6];
  if (!pf) {
    cCl[0] = csx("csCluster", false); cCl[1] = csx("csCluster", true); cScan = csx("csScan", false); cScat = csx("csScatterC", false);
    std::vector<uint32_t> mi21;
    for (auto& u : uni) { auto& d = draws[u.d]; auto& q = patches[d.patch]; if (d.count / 3 >= kMin) { q.pooled = true; q.next = (int)d.next; for (int k = 0; k < 3; ++k) q.N[k] = F(d.cb0, 1 + k, 3); } }
    for (auto& q : patches) if (q.pooled) { const uint32_t t = (uint32_t)q.idx.size() / 3; q.tri0 = nt; q.grp0 = ng; nt += t; ng += (t + 255) / 256; for (uint32_t k = 0; k < t; ++k) { const uint32_t* p = &q.idx[k * 3]; mi21.push_back(p[0] | p[1] << 21); mi21.push_back(p[1] >> 11 | p[2] << 10); } }
    sIdx = srvR(buf(mi21.size() * 4, SR, mi21.data(), RAW).Get()); auto bx = boxesFor(8, ng); sBox = srvR(buf(bx.size(), SR, bx.data(), RAW).Get()); uint32_t maxG = 0, maxT = 0;
    for (int k = 0; k < 3; ++k) {
      auto& c = cl[k]; if (k == 2) c.l = uni; else for (uint32_t i : list[k]) c.l.push_back({i, 0});
      std::vector<DrawRec> R; std::vector<uint32_t> C; uint32_t g = 0, T = 0;
      for (auto& u : c.l) {
        const Draw& d = draws[u.d]; const Patch& q = patches[d.patch]; const uint32_t t = d.count / 3; if (t < kMin) { c.slot.push_back(-1); continue; }
        DrawRec o{}; for (int j = 0; j < 3; ++j) { o.T[j] = F(d.cb0, 7 + j, 3); o.N[j] = q.N[j]; } o.tris = t; o.tri0 = q.tri0; o.grp0 = q.grp0; o.first = g; o.slot = (uint32_t)R.size(); c.slot.push_back((int)R.size());
        for (uint32_t j = 0; j < (t + 255) / 256; j += 64) { C.push_back(o.slot); C.push_back(j); } g += (t + 255) / 256; T += t; R.push_back(o);
      }
      maxG = std::max(maxG, g); maxT = std::max(maxT, T); c.nChunk = (uint32_t)C.size() / 2; c.rec = srvS(buf(R.size() * 64, SR, R.data(), ST, 64).Get()); c.chunk = srvS(buf(C.size() * 4, SR, C.data(), ST, 8).Get());
      FrameCB f{}; const int v = k == 1 ? V[1] : V[0]; memcpy(f.X, rowOf(v, 11, 20), 16); memcpy(f.Y, rowOf(v, 11, 21), 16); memcpy(f.W, rowOf(v, 11, 23), 16); f.G = g; f.nDraws = (uint32_t)R.size(); c.fcb = cbuf(&f, sizeof f);
      float o[3][4]; memcpy(o[0], rowOf(V[1], 11, 20), 16); memcpy(o[1], rowOf(V[1], 11, 21), 16); memcpy(o[2], rowOf(V[1], 11, 23), 16); c.ocb = cbuf(o, 48);
    }
    bArgs = buf(16 + 20 * 1024, UA, nullptr, RAW | D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS); bOut = buf((size_t)maxT * 12, UA | D3D11_BIND_INDEX_BUFFER, nullptr, RAW);
    cu[0] = uavS(buf((size_t)maxG * 8, UA, nullptr, ST, 4).Get()); cu[1] = uavS(buf((size_t)maxG * 8, UA, nullptr, ST, 8).Get()); cu[2] = uavS(buf((size_t)maxG * 4, UA, nullptr, ST, 4).Get()); cu[3] = uavR(bArgs.Get()); cu[4] = uavR(bOut.Get()); cu[5] = uavS(buf((size_t)maxG * 8, UA, nullptr, ST, 8).Get());
  }
  auto dispatch = [&](int k) {
    auto& c = cl[k]; ctx->IASetIndexBuffer(nullptr, DXGI_FORMAT_R32_UINT, 0); const UINT ini[4] = {0, 1, 1, 0}; const D3D11_BOX bx{0, 0, 0, 16, 1, 1}; ctx->UpdateSubresource(bArgs.Get(), 0, &bx, ini, 0, 0);
    ID3D11ShaderResourceView* s[5] = {c.rec.Get(), c.chunk.Get(), sIdx.Get(), nullptr, sBox.Get()}, *z[5] = {}; ID3D11UnorderedAccessView* u[6], *zu[6] = {}; for (int i = 0; i < 6; ++i) u[i] = cu[i].Get(); ID3D11Buffer* b[2] = {c.fcb.Get(), c.ocb.Get()};
    ctx->CSSetShaderResources(0, 5, s); ctx->CSSetUnorderedAccessViews(0, 6, u, nullptr); ctx->CSSetConstantBuffers(0, 2, b); ctx->CSSetShader(cCl[k == 2].Get(), nullptr, 0); ctx->Dispatch(c.nChunk, 1, 1); ctx->CSSetShader(cScan.Get(), nullptr, 0); ctx->Dispatch(1, 1, 1);
    ctx->CSSetUnorderedAccessViews(3, 1, zu, nullptr); ctx->CSSetShader(cScat.Get(), nullptr, 0); ctx->DispatchIndirect(bArgs.Get(), 0); ctx->CSSetUnorderedAccessViews(0, 6, zu, nullptr); ctx->CSSetShaderResources(0, 5, z);
  };

  // ---- textures of the pixel shader: noise, BC-free, with mip levels; samplers, states, targets
  ComPtr<ID3D11ShaderResourceView> noise[2];
  { std::mt19937 r(9); std::vector<uint32_t> px(512 * 512 * 12); for (auto& p : px) p = r(); std::vector<D3D11_SUBRESOURCE_DATA> none;
    for (int a = 0; a < 2; ++a) { D3D11_TEXTURE2D_DESC d{512, 512, 0, a ? 12u : 1u, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, SR | D3D11_BIND_RENDER_TARGET, 0, D3D11_RESOURCE_MISC_GENERATE_MIPS}; ComPtr<ID3D11Texture2D> t; HR(dev->CreateTexture2D(&d, nullptr, &t)); t->GetDesc(&d); for (UINT i = 0; i < d.ArraySize; ++i) ctx->UpdateSubresource(t.Get(), i * d.MipLevels, nullptr, &px[i * 512 * 512], 2048, 0); HR(dev->CreateShaderResourceView(t.Get(), nullptr, &noise[a])); ctx->GenerateMips(noise[a].Get()); } }
  ComPtr<ID3D11SamplerState> smp[3]; for (int k = 0; k < 3; ++k) { D3D11_SAMPLER_DESC d{}; d.Filter = k == 0 ? D3D11_FILTER_MIN_MAG_MIP_POINT : k == 1 ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_ANISOTROPIC; d.MaxAnisotropy = k == 2 ? 16 : 1; d.AddressU = d.AddressV = d.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; d.MaxLOD = 100; HR(dev->CreateSamplerState(&d, &smp[k])); }
  ComPtr<ID3D11RasterizerState> rs; { D3D11_RASTERIZER_DESC r{}; r.FillMode = D3D11_FILL_SOLID; r.CullMode = D3D11_CULL_NONE; r.DepthClipEnable = TRUE; HR(dev->CreateRasterizerState(&r, &rs)); }
  ComPtr<ID3D11DepthStencilState> dss[2]; for (int k = 0; k < 2; ++k) { D3D11_DEPTH_STENCIL_DESC d{}; d.DepthEnable = TRUE; d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; d.DepthFunc = k ? D3D11_COMPARISON_ALWAYS : D3D11_COMPARISON_GREATER_EQUAL; HR(dev->CreateDepthStencilState(&d, &dss[k])); }
  const UINT W[2] = {views[V[0]].w, views[V[1]].w}, H[2] = {views[V[0]].h, views[V[1]].h}, MW = std::max(W[0], W[1]), MH = std::max(H[0], H[1]);
  GB one[2] = {makeGB(W[0], H[0], false), makeGB(W[1], H[1], false)}, both = makeGB(MW, MH, true);
  // the occluders DCS has drawn before the terrain, a made-up shape laid by the scene's own terrain (placed below): the cockpit from an
  // edge down that hides 60 % of each view's terrain, and a frame; outside, the aircraft in the middle of the terrain. at > 1: none
  const bool cockpit = strstr(argv[1], "_f1") != nullptr; ComPtr<ID3D11ShaderResourceView> occ[2];
  auto shape = [&](float at0, float at1) {
    for (int v = 0; v < 2; ++v) {
      const float at = v ? at1 : at0;
      std::vector<float> z((size_t)W[v] * H[v]);
      if (at <= 1) for (UINT y = 0; y < H[v]; ++y) for (UINT x = 0; x < W[v]; ++x) { const float u = (x + .5f) / W[v] * 2 - 1, w = (y + .5f) / H[v] * 2 - 1 - at; z[(size_t)y * W[v] + x] = (cockpit ? (w > 0 || std::fabs(u - .4f) < .04f) : (u * u * 3 + w * w * 12 < 1)) ? .5f : 0; }
      D3D11_TEXTURE2D_DESC d{W[v], H[v], 1, 1, DXGI_FORMAT_R32_FLOAT, {1, 0}, D3D11_USAGE_IMMUTABLE, SR, 0, 0}; D3D11_SUBRESOURCE_DATA s{z.data(), W[v] * 4, 0}; ComPtr<ID3D11Texture2D> t; HR(dev->CreateTexture2D(&d, &s, &t)); HR(dev->CreateShaderResourceView(t.Get(), nullptr, &occ[v]));
    }
  };
  shape(2, 2);

  auto b0 = buf(176, CBB, nullptr); const DXGI_FORMAT R32 = DXGI_FORMAT_R32_UINT;
  auto viewport = [&](int v, bool out = false) { D3D11_VIEWPORT p{out ? 20000.f : 0, 0, (float)W[v], (float)H[v], 0, 1}; return p; };
  ID3D11ShaderResourceView* const zs[8] = {};
  auto full = [&](ID3D11PixelShader* p, int nq) { ctx->GSSetShader(nullptr, nullptr, 0); ctx->VSSetShader(vsFull.Get(), nullptr, 0); ctx->PSSetShader(p, nullptr, 0); ctx->PSSetConstantBuffers(0, 1, qcb[nq].GetAddressOf()); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->IASetInputLayout(nullptr); ctx->RSSetState(rs.Get()); ctx->Draw(3, 0); };
  auto target = [&](const GB& g, int which, bool colour) { ID3D11RenderTargetView* r[6]; for (int i = 0; i < 6; ++i) r[i] = g.rtv[which][i].Get(); ctx->OMSetRenderTargets(colour ? 6 : 0, r, g.dsv[which].Get()); };
  auto occlude = [&](const GB& g, int which, int v) { ctx->OMSetRenderTargets(0, nullptr, nullptr); target(g, which, false); auto p = viewport(v); ctx->RSSetViewports(1, &p); ctx->OMSetDepthStencilState(dss[1].Get(), 0); ctx->PSSetShaderResources(3, 1, occ[v].GetAddressOf()); full(psDepth.Get(), 0); };
  auto common2 = [&](int v, bool clonePs, bool nullPs) {  // the pass's constants, textures, samplers as DCS binds them (view v's)
    ctx->RSSetState(rs.Get()); ctx->OMSetDepthStencilState(dss[0].Get(), 0); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); ctx->IASetInputLayout(nullptr);
    ctx->VSSetConstantBuffers(0, 1, b0.GetAddressOf()); ctx->PSSetConstantBuffers(0, 1, b0.GetAddressOf());
    for (int s = 0; s < 5; ++s) { ctx->PSSetConstantBuffers(kSlots5[s], 1, views[V[v]].b[s].GetAddressOf()); if (s) ctx->VSSetConstantBuffers(kSlots5[s], 1, views[V[v]].b[s].GetAddressOf()); }
    if (clonePs) ctx->PSSetConstantBuffers(pp2.slot, 1, injPs.GetAddressOf());
    ID3D11ShaderResourceView* t[7] = {noise[0].Get(), noise[1].Get(), noise[1].Get(), noise[1].Get(), noise[1].Get(), noise[1].Get(), noise[1].Get()}; ctx->PSSetShaderResources(0, 7, t); ctx->PSSetShaderResources(72, 4, t + 1); ctx->PSSetShaderResources(80, 2, t + 1);
    ctx->PSSetSamplers(9, 1, smp[0].GetAddressOf()); ctx->PSSetSamplers(13, 1, smp[1].GetAddressOf()); ctx->PSSetSamplers(15, 1, smp[2].GetAddressOf()); ctx->PSSetShader(nullPs ? nullptr : clonePs ? psC.Get() : ps.Get(), nullptr, 0);
  };
  auto item = [&](const Draw& d) { ID3D11ShaderResourceView* s[2] = {patches[d.patch].srv.Get(), patches[d.next].srv.Get()}; ctx->UpdateSubresource(b0.Get(), 0, nullptr, d.cb0, 0, 0); ctx->VSSetShaderResources(0, 2, s); };
  auto bad = [&](int st, const char* w) { if (st) { printf("the vendor mode answered %d (%s)\n", st, w); exit(8); } };

  // ---- before the clock: cleared targets with the occluders DCS had drawn
  auto prepare = [&](const Arm& a) {
    ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->PSSetShaderResources(0, 8, zs); const float z[4] = {};
    auto wipe = [&](const GB& g) { const int k = g.two ? 2 : 0; for (int i = 0; i < 6; ++i) ctx->ClearRenderTargetView(g.rtv[k][i].Get(), z); ctx->ClearDepthStencilView(g.dsv[k].Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0, 0); };
    if (a.arrays || a.merged) { wipe(both); if (!a.cost || a.native0) occlude(both, 0, 0); if (!a.cost ? a.occ1 : a.native1) occlude(both, 1, 1); }
    if ((!a.arrays && !a.merged) || a.cost) { wipe(one[0]); wipe(one[1]); occlude(one[0], 0, 0); occlude(one[1], 0, 1); }
    ctx->OMSetRenderTargets(0, nullptr, nullptr); ctx->PSSetShaderResources(0, 8, zs);
  };
  auto run = [&](const Arm& a) {
    if (!a.merged) {
      for (int v = 0; v < (a.only0 ? 1 : 2); ++v) {
        if (a.cull) dispatch(v);
        target(a.arrays ? both : one[v], a.arrays ? v : 0, true); auto p = viewport(v, a.offTarget && v); ctx->RSSetViewports(1, &p); ctx->GSSetShader(nullptr, nullptr, 0); common2(v, false, a.nullPs); ctx->VSSetShader(vs.Get(), nullptr, 0);
        if (a.modeOn) bad(api.setMode(ctx.Get(), 2, OFF, 1), "on");
        for (size_t i = 0; i < list[v].size(); ++i) { const Draw& d = draws[list[v][i]]; item(d); const int s = a.cull ? cl[v].slot[i] : -1; ctx->IASetIndexBuffer(s < 0 ? patches[d.patch].ib.Get() : bOut.Get(), R32, 0); if (s < 0) ctx->DrawIndexed(d.count, 0, 0); else ctx->DrawIndexedInstancedIndirect(bArgs.Get(), 16 + 20 * (UINT)s); }
        if (a.modeOn) bad(api.setMode(ctx.Get(), 1, 0, 0), "off");
        if (a.forest) { ctx->VSSetShader(vsTree.Get(), nullptr, 0); ctx->PSSetShader(psTree.Get(), nullptr, 0); ctx->VSSetConstantBuffers(2, 1, tree1[v].GetAddressOf()); ctx->VSSetShaderResources(0, 1, tsrv[v].GetAddressOf()); ctx->DrawInstanced(144, (UINT)tl[v].size(), 0, 0); }
      }
      return;
    }
    const D3D11_BOX box{0, 0, 0, W[0], H[0], 1}; const bool whole0 = W[0] == MW && H[0] == MH;
    if (a.cost) {
      ctx->OMSetRenderTargets(0, nullptr, nullptr);
      for (UINT i = 0; i < 5; ++i) ctx->CopySubresourceRegion(both.c.Get(), layer(true, i, 0), 0, 0, 0, one[0].c.Get(), i, &box);  // the first view's targets into the array
      if (!a.native0) {  // motion vectors, depth and stencil (a pass where the sizes differ)
        ctx->CopySubresourceRegion(both.m.Get(), 0, 0, 0, 0, one[0].m.Get(), 0, &box);
        if (whole0) ctx->CopySubresourceRegion(both.d.Get(), 0, 0, 0, 0, one[0].d.Get(), 0, nullptr);
        else { target(both, 0, false); auto p = viewport(0); ctx->RSSetViewports(1, &p); ctx->OMSetDepthStencilState(dss[1].Get(), 0); ctx->PSSetShaderResources(2, 1, one[0].sd.GetAddressOf()); full(psDepthA.Get(), 0); ctx->PSSetShaderResources(2, 1, zs); }
      }
      if (!a.native1) { ctx->ClearDepthStencilView(both.dsv[1].Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0, 0); if (a.occ1) occlude(both, 1, 1); }
    }
    if (a.cull) dispatch(2);
    target(both, 2, true); D3D11_VIEWPORT p[2] = {viewport(0), viewport(1)}; ctx->RSSetViewports(2, p); common2(0, !a.stockPs, a.nullPs);
    if (a.path == 0) bad(api.setMode(ctx.Get(), 2, OFF, 1), "on");
    ctx->GSSetShader(a.path == 1 ? gs.Get() : nullptr, nullptr, 0); ctx->GSSetConstantBuffers(0, 1, qcb[0].GetAddressOf()); ctx->VSSetShader(a.path == 0 ? vsS.Get() : a.path == 1 ? vsC.Get() : vsIdx.Get(), nullptr, 0);
    if (a.path == 2) ctx->VSSetConstantBuffers(1, 1, b0.GetAddressOf());
    int m = -1;
    for (size_t i = 0; i < uni.size(); ++i) {
      const Draw& d = draws[uni[i].d]; item(d); if (m != uni[i].m) { m = uni[i].m; if (a.path == 2) ctx->VSSetConstantBuffers(2, 1, two[m].GetAddressOf()); else ctx->VSSetConstantBuffers(vp2.slot, 1, inj[m].GetAddressOf()); }
      const int s = a.cull ? cl[2].slot[i] : -1; ctx->IASetIndexBuffer(s < 0 ? patches[d.patch].ib.Get() : bOut.Get(), R32, 0);
      if (s >= 0) ctx->DrawIndexedInstancedIndirect(bArgs.Get(), 16 + 20 * (UINT)s); else if (a.path == 2) ctx->DrawIndexedInstanced(d.count, m ? 1 : 2, 0, 0, 0); else ctx->DrawIndexed(d.count, 0, 0);
    }
    if (a.forest) { ctx->VSSetShader(a.path == 0 ? vsTreeS.Get() : vsTreeC.Get(), nullptr, 0); ctx->PSSetShader(psTree.Get(), nullptr, 0); ctx->VSSetConstantBuffers(2, 1, a.forest == 2 ? whole.GetAddressOf() : two[0].GetAddressOf()); ctx->VSSetShaderResources(0, 1, tsrv[a.forest == 2 && pf ? 0 : 2].GetAddressOf()); ctx->DrawInstanced(144, (UINT)tl[a.forest == 2 && pf ? 0 : 2].size(), 0, 0); }
    ctx->VSSetShader(nullptr, nullptr, 0); ctx->GSSetShader(nullptr, nullptr, 0); if (a.path == 0) bad(api.setMode(ctx.Get(), 1, 0, 0), "off");
    if (!a.cost) return;
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    for (UINT i = 0; i < 5; ++i) ctx->CopySubresourceRegion(one[0].c.Get(), i, 0, 0, 0, both.c.Get(), layer(true, i, 0), &box);
    if (!a.native0) {
      ctx->CopySubresourceRegion(one[0].m.Get(), 0, 0, 0, 0, both.m.Get(), 0, &box);
      if (whole0) ctx->CopySubresourceRegion(one[0].d.Get(), 0, 0, 0, 0, both.d.Get(), 0, nullptr);
      else { target(one[0], 0, false); auto q = viewport(0); ctx->RSSetViewports(1, &q); ctx->OMSetDepthStencilState(dss[1].Get(), 0); ctx->PSSetShaderResources(2, 1, both.sd.GetAddressOf()); full(psDepthA.Get(), 0); }
    }
    if (!a.native1) {  // the second view, laid over its own models where DCS would have drawn the terrain
      ctx->PSSetShaderResources(0, 8, zs); target(one[1], 0, true); auto q = viewport(1); ctx->RSSetViewports(1, &q); ctx->OMSetDepthStencilState(dss[0].Get(), 0);
      ID3D11ShaderResourceView* s[4] = {both.sc.Get(), both.sm.Get(), both.sd.Get(), occ[1].Get()}; ctx->PSSetShaderResources(0, 4, s); full(a.occ1 ? psCompP.Get() : psComp.Get(), 0); ctx->PSSetShaderResources(0, 8, zs);
    }
  };

  std::vector<Arm> A; auto add = [&](const char* n, const char* w, std::function<void(Arm&)> f) { Arm a; a.n = n; a.what = w; f(a); if (a.path == 0 && (a.merged || a.modeOn) && !sps) { if (a.modeOn || warp == false) return; a.path = 1; } if (a.path == 2 && !index) return; if (a.cull && pf) return; A.push_back(a); };
  add("A", "two passes, DCS's targets", [](Arm&) {}); add("A2", "the same again", [](Arm&) {});
  add("A0", "first view alone", [](Arm& a) { a.only0 = true; a.check = false; }); add("Aoff", "second view off target: its front end", [](Arm& a) { a.offTarget = true; a.check = false; });
  add("An", "two passes, no pixel shader", [](Arm& a) { a.nullPs = true; a.check = false; });
  add("B", "two passes into slices", [](Arm& a) { a.arrays = true; }); add("Bon", "the same, mode on", [](Arm& a) { a.arrays = a.modeOn = true; });
  add("S", "merged, both views' occluders there", [](Arm& a) { a.merged = true; }); add("Sno", "merged, second view without occluders", [](Arm& a) { a.merged = true; a.occ1 = false; a.check = false; });
  add("Sn", "merged, no pixel shader", [](Arm& a) { a.merged = a.nullPs = true; a.check = false; }); add("Sps", "merged, DCS's pixel shader", [](Arm& a) { a.merged = a.stockPs = true; a.check = false; });
  add("X", "merged + copies in/out + clear + composite", [](Arm& a) { a.merged = a.cost = true; a.occ1 = false; }); add("Xp", "X + depth prefill", [](Arm& a) { a.merged = a.cost = true; });
  add("X0", "X, first view's motion and depth are the array", [](Arm& a) { a.merged = a.cost = a.native0 = true; a.occ1 = false; }); add("X0p", "X0 + depth prefill", [](Arm& a) { a.merged = a.cost = a.native0 = true; });
  add("G", "merged by a geometry shader", [](Arm& a) { a.merged = true; a.path = 1; }); add("D", "merged by instances, index from the vertex shader", [](Arm& a) { a.merged = true; a.path = 2; });
  add("C", "compute cull a view (E3), two passes", [](Arm& a) { a.cull = true; }); add("CS", "one union cull, merged", [](Arm& a) { a.cull = a.merged = true; });
  add("CX", "CS + copies + clear + composite", [](Arm& a) { a.cull = a.merged = a.cost = true; a.occ1 = false; }); add("CX0", "CX, first view's motion and depth are the array", [](Arm& a) { a.cull = a.merged = a.cost = a.native0 = true; a.occ1 = false; });
  add("FA", "A + trees, a list per view", [](Arm& a) { a.forest = 1; }); add("FA0", "A0 + trees", [](Arm& a) { a.forest = 1; a.only0 = true; a.check = false; });
  add("FW", "S + trees, whole list to both", [](Arm& a) { a.merged = true; a.forest = 2; }); add("FB", "S + trees, union with two bits", [](Arm& a) { a.merged = true; a.forest = 3; });
  add("FX0", "X0 + trees, union with two bits", [](Arm& a) { a.merged = a.cost = a.native0 = true; a.occ1 = false; a.forest = 3; });

  if (OFF != 1) {  // five slices of a view in one block, as DCS's shaders read them: the five target views overlap
    target(both, 2, true); ID3D11RenderTargetView* got[8] = {}; ID3D11DepthStencilView* z = nullptr; ctx->OMGetRenderTargets(8, got, &z); int n = 0; for (auto* p : got) if (p) ++n, p->Release(); if (z) z->Release(); ctx->OMSetRenderTargets(0, nullptr, nullptr);
    printf("%u slices between the views: D3D11 keeps %d of 6 targets bound%s\n", OFF, n, n == 6 ? "" : " (a slice cannot be in two of them): this layout cannot be drawn to in one pass"); if (n != 6) return 11;
  }
  // ---- images: every arm that must be exact against two stock passes
  Img ref[2][2]; bool ok = true;
  auto cap = [&](const Arm& a, Img* o) { prepare(a); run(a); ctx->OMSetRenderTargets(0, nullptr, nullptr); for (UINT v = 0; v < 2; ++v) { const bool arr = (a.arrays || a.merged) && !(a.cost && !(v == 0 && a.native0)); o[v] = readView(arr ? both : one[v], arr ? v : 0, W[v], H[v]); if (a.cost && a.native0 && !v) { const Img c = readView(one[0], 0, W[0], H[0]); for (int i = 0; i < 5; ++i) o[0][i] = c[i]; } } };
  size_t bare[2] = {}; auto ground = [](const Img& o) { size_t n = 0; for (uint32_t z : o[6]) n += z != 0 && z != 0x3f000000; return n; };
  {
    Img o[2]; cap(Arm{}, o); float at[2];
    for (int v = 0; v < 2; ++v) {
      std::vector<size_t> row(H[v]); size_t sum = 0; bare[v] = ground(o[v]);
      for (size_t k = 0; k < o[v][6].size(); ++k) row[k / W[v]] += o[v][6][k] != 0;
      UINT y = H[v]; const double part = cockpit ? .6 : .5; while (y && sum < part * bare[v]) sum += row[--y];
      at[v] = (y + .5f) / H[v] * 2 - 1;
    }
    shape(at[0], at[1]);
  }
  for (int f = 0; f < 2; ++f) { Arm a; a.forest = f; cap(a, ref[f]); }
  for (int v = 0; v < 2; ++v) {  // nothing to compare without terrain in the picture
    const size_t n = ground(ref[0][v]), all = ref[0][v][6].size(); printf("view %d: terrain in %.1f %% of the picture, %.1f %% without the occluders\n", v, 100. * n / all, 100. * bare[v] / all);
    if (n * 200 < all) { printf("too little terrain in the picture: the check says nothing\n"); ok = false; }
  }
  for (auto& a : A) {
    if (!a.check) continue; Img o[2]; cap(a, o); size_t c = 0, m = 0, z = 0;
    for (int v = 0; v < 2; ++v) for (int i = 0; i < 7; ++i) for (size_t k = 0; k < o[v][i].size(); ++k) if (o[v][i][k] != ref[a.forest != 0][v][i][k]) ++(i < 5 ? c : i == 5 ? m : z);
    const bool may = a.path == 2 || a.forest == 2;   // our own spelling of the vertex shader; trees DCS's list of that view would not hold
    if ((c || m || z) && !may) ok = false;
    printf("%-4s colour %zu, motion %zu, depth %zu texels differ%s\n", a.n.c_str(), c, m, z, !(c || m || z) ? "" : may ? " (allowed: not an exact arm)" : "  DIFFERENT");
  }
  printf("images: %s\n", ok ? "every exact arm is bit-identical" : "DIFFERENT"); if (!ok) return 10; if (verifyOnly) return 0;

  // ---- GPU and calling-thread time, arms in random order in every round
  ComPtr<ID3D11Query> dj; D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}; HR(dev->CreateQuery(&qd, &dj)); qd.Query = D3D11_QUERY_TIMESTAMP; std::vector<ComPtr<ID3D11Query>> q0(A.size()), q1(A.size()); for (size_t i = 0; i < A.size(); ++i) { HR(dev->CreateQuery(&qd, &q0[i])); HR(dev->CreateQuery(&qd, &q1[i])); }
  auto get = [&](ID3D11Query* q, void* p, UINT n) { for (;;) { const HRESULT h = ctx->GetData(q, p, n, 0); if (h == S_OK) return; HR(h); YieldProcessor(); } };
  std::vector<std::vector<double>> ms(A.size()), cpu(A.size()); std::mt19937 rng(1); std::vector<size_t> ord(A.size()); std::iota(ord.begin(), ord.end(), (size_t)0); int lost = 0;
  for (int r = -20; r < reps; ++r) {
    std::shuffle(ord.begin(), ord.end(), rng); std::vector<double> ct(A.size()); ctx->Begin(dj.Get());
    for (size_t i : ord) { prepare(A[i]); ctx->End(q0[i].Get()); const double t = now(); run(A[i]); ct[i] = now() - t; ctx->End(q1[i].Get()); }
    ctx->End(dj.Get()); D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{}; get(dj.Get(), &d, sizeof d); if (r < 0) continue; if (d.Disjoint) { if (++lost > reps) return 9; --r; continue; }
    for (size_t i = 0; i < A.size(); ++i) { UINT64 a, b; get(q0[i].Get(), &a, 8); get(q1[i].Get(), &b, 8); ms[i].push_back((double)(b - a) * 1e3 / (double)d.Frequency); cpu[i].push_back(ct[i]); }
  }
  auto at = [&](const char* n) { for (size_t i = 0; i < A.size(); ++i) if (A[i].n == n) return (int)i; return -1; };
  printf("%d rounds; saved = against A (trees: FA; union cull: C), paired median [95 %%], ms for this pair of views\n%-4s %8s %8s   %-28s %8s\n", reps, "arm", "GPU", "p90", "saved", "CPU");
  for (size_t i = 0; i < A.size(); ++i) { const int base = A[i].forest ? at("FA") : A[i].cull && A[i].merged ? at("C") : 0; double m, l, h; paired(ms[base], ms[i], m, l, h); printf("%-4s %8.4f %8.4f   %+.4f [%+.4f, %+.4f]   %8.4f   %s\n", A[i].n.c_str(), pct(ms[i], .5), pct(ms[i], .9), m, l, h, pct(cpu[i], .5), A[i].what.c_str()); }
  auto med = [&](const char* n) { const int i = at(n); return i < 0 ? 0. : pct(ms[i], .5); };
  const double front = med("Aoff") - med("A0");
  printf("second view's front end %.4f ms", front); if (at("S") >= 0) printf("; merged saves %.0f %% of it, %.0f %% without its occluders, %.0f %% without pixel shaders; all costs: copies %.4f, composite and clear %.4f, prefill %.4f, pixel shader clone %.4f ms", 100 * (med("A") - med("S")) / front, 100 * (med("A") - med("Sno")) / front, 100 * (med("An") - med("Sn")) / front, med("X") - med("X0"), med("X0") - med("Sno"), med("X0p") - med("X0"), med("S") - med("Sps")); printf("\n");
  return 0;
}
