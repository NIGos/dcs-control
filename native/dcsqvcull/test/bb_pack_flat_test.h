// Billboard packing in the flat shadow pass (k16flat, 2026-12-06; bb_pack.h "Flat shadows"; [D3D] BillboardPack + 256)
// with DCS's OWN flat-pass shaders, read from this PC's shader cache (speedtree5.1.shadows.fx: VS a7697f1f, PS 92b45e18
// on 2.9.31; QV_BBPK_FLAT_VS_SUM / QV_BBPK_FLAT_PS_SUM name others after a DCS update). No cache: SKIP.
//  - Run() (WARP, in the suite): the patch of DCS's flat VS adds exactly two integer instructions and renames v1, every
//    other instruction byte-identical in the disassembly (no float operation added, removed or reordered); DCS's flat PS
//    does not read SV_PrimitiveID; a synthetic flat scene drawn by DCS's VS / PS stock (stride 72), spread (256) and
//    packed (K 8 / 16, patched VS, packed VB / IB / arguments) gives byte-identical colour + depth for N with tails;
//    the stream outputs of DCS's VS stock and packed are equal; then the module's own path on a SimpleFlatShadowPass
//    stand-in with this PC's whole speedtree cache read as the payload reads it: DCS's flat VS identified among the
//    flat candidates by output, the draw packed, the picture byte-identical, DCS's state and every reference count back.
//  - Perf() (QV_BBPK_FLAT_PERF=1: the hardware GPU; take artifacts\.lane\quiet.lock, DCS closed): the same byte
//    compares on the real GPU's driver-compiled shaders (the WARP-is-not-enough rule: FMA fusion), then GPU time per
//    frame of the flat billboard draws, spread (the A/B's OFF arm) against packed K16, alternating order.
#pragma once

namespace bbflattest {
using namespace bbpk;

// --- DCS's flat VS / PS from this PC's cache ---------------------------------------------------------------------------
inline bool Hex16(const char* h, uint8_t out[16]) {
  if (!h || strlen(h) != 32) return false;
  for (int i = 0; i < 16; ++i) {
    unsigned v = 0;
    if (sscanf_s(h + 2 * i, "%2x", &v) != 1) return false;
    out[i] = static_cast<uint8_t>(v);
  }
  return true;
}
struct DcsFlat {
  std::vector<uint8_t> vs, ps;
  std::string where;
};
inline std::wstring CacheDir() {
  wchar_t prof[MAX_PATH];
  const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH);
  return n && n < MAX_PATH ? std::wstring(prof) + L"\\Saved Games\\DCS\\metashaders2" : std::wstring();
}
inline bool LoadDcsFlat(DcsFlat& out) {
  uint8_t vsSum[16], psSum[16];
  const char* ev = getenv("QV_BBPK_FLAT_VS_SUM");
  const char* ep = getenv("QV_BBPK_FLAT_PS_SUM");
  if (!Hex16(ev ? ev : "a7697f1f84233aa1c4bce913abc060ac", vsSum) || !Hex16(ep ? ep : "92b45e18302cacf464656bf176e3c4c6", psSum))
    return false;
  const std::wstring dir = CacheDir();
  if (dir.empty()) return false;
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW((dir + L"\\*.meta2").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return false;
  do {
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    std::vector<uint8_t> b;
    if (!pep::ReadFileBytes(dir + L"\\" + fd.cFileName, b, 64ull << 20)) continue;
    if (!SpeedtreeShadowKey(Meta2Key(b.data(), b.size()))) continue;
    for (size_t p = 0; p + 32 <= b.size();) {
      const uint8_t* d = static_cast<const uint8_t*>(memchr(b.data() + p, 'D', b.size() - p));
      if (!d) break;
      const size_t o = static_cast<size_t>(d - b.data());
      const uint32_t size = pep::ContainerSize(d, b.size() - o);
      if (!size) {
        p = o + 1;
        continue;
      }
      if (out.vs.empty() && memcmp(d + 4, vsSum, 16) == 0) out.vs.assign(d, d + size);
      if (out.ps.empty() && memcmp(d + 4, psSum, 16) == 0) out.ps.assign(d, d + size);
      p = o + size;
    }
    if (!out.vs.empty() && !out.ps.empty()) {
      char nm[MAX_PATH];
      WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, nm, sizeof(nm), nullptr, nullptr);
      out.where = nm;
      break;
    }
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  return !out.vs.empty() && !out.ps.empty();
}

// --- a flat-pass scene for DCS's flat VS / PS ---------------------------------------------------------------------------
// Inputs as the VS reads them (its disassembly): v2 TEXCOORD0 float3 @0, v3 TEXCOORD1 int @24, v4 TEXCOORD2 float2 @28,
// v5 TEXCOORD3 float4 @36, v6 TEXCOORD4 float (geometry type) @52, v7 TEXCOORD5 int (object) @68: DCS's 72-byte
// billboard vertex. t5[cb0[31].y] + SV_InstanceID indexes the list t4, the record t3 (64 bytes: position @8, basis
// @20..@40, blend @60); t6[cb0[31].y] = the count (ids >= it zero the basis); t1 object table (1536 bytes, atlas cells
// @472); t2 atlas; cb10[44] the light; cb11[20..23] the light's view-projection, cb11[35].w the lowest height. The PS
// discards below the pivot and on the leaf texture's alpha (t0), writes (0, 0, 0, cb7[108].w). Blend and depth are
// order-dependent on purpose: a primitive drawn in another order or a vertex moved by one ulp changes the bytes.
#pragma pack(push, 1)
struct FVtx {
  float p[3];
  float n[3];
  int32_t flags;
  float uv[2];
  float lp[4];
  float type;
  float tan[3];
  int32_t obj;
};
#pragma pack(pop)
static_assert(sizeof(FVtx) == 72, "DCS's billboard vertex");
inline uint32_t Xs(uint32_t& x) {
  x ^= x << 13, x ^= x >> 17, x ^= x << 5;
  return x;
}
inline float Uf(uint32_t& x) { return (Xs(x) & 0xffffff) / float(0x1000000); }

struct Scene {
  ID3D11Device* d = nullptr;
  ID3D11DeviceContext* c = nullptr;
  std::vector<uint8_t> vsBlob;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11Buffer *vb = nullptr, *ib = nullptr, *args = nullptr;  // DCS's: IMMUTABLE 720 / 72 bytes, the GPU-side arguments
  uint8_t vbBytes[720] = {};
  uint32_t idx[18] = {0, 1, 2, 0, 2, 3, 3, 2, 4, 3, 4, 5, 6, 7, 8, 8, 9, 6};
  ID3D11Buffer *cb0 = nullptr, *cb7 = nullptr, *cb10 = nullptr, *cb11 = nullptr;
  ID3D11Buffer *obj = nullptr, *atlas = nullptr, *rec = nullptr, *lst = nullptr, *off = nullptr, *cnt = nullptr, *t8 = nullptr;
  ID3D11ShaderResourceView* srv[8] = {};  // t0..t7
  ID3D11ShaderResourceView *leaf = nullptr, *height = nullptr;
  ID3D11SamplerState* smp = nullptr;
  ID3D11Texture2D *rt = nullptr, *rtSt = nullptr, *dep = nullptr, *depSt = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11BlendState* bs = nullptr;
  ID3D11DepthStencilState* ds = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  UINT W = 0, H = 0, nMax = 0;
  std::vector<IUnknown*> own;

  template <class T>
  T* Keep(T* p) {
    if (p) own.push_back(p);
    return p;
  }
  ID3D11Buffer* Buf(UINT bytes, UINT bind, const void* init, UINT misc = 0, UINT stride = 0,
                    D3D11_USAGE usage = D3D11_USAGE_DEFAULT) {
    D3D11_BUFFER_DESC bd{bytes, usage, bind, 0, misc, stride};
    D3D11_SUBRESOURCE_DATA sd{init, 0, 0};
    ID3D11Buffer* b = nullptr;
    if (FAILED(d->CreateBuffer(&bd, init ? &sd : nullptr, &b))) return nullptr;
    return Keep(b);
  }
  ID3D11ShaderResourceView* Srv(ID3D11Buffer* b, DXGI_FORMAT f, UINT n) {
    if (!b) return nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC v{};
    v.Format = f, v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, v.Buffer.NumElements = n;
    ID3D11ShaderResourceView* s = nullptr;
    if (FAILED(d->CreateShaderResourceView(b, &v, &s))) return nullptr;
    return Keep(s);
  }
  ID3D11ShaderResourceView* Tex(UINT w, UINT h, DXGI_FORMAT f, const void* data, UINT pitch) {
    D3D11_TEXTURE2D_DESC t{w, h, 1, 1, f, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_SUBRESOURCE_DATA s{data, pitch, 0};
    ID3D11Texture2D* x = nullptr;
    if (FAILED(d->CreateTexture2D(&t, &s, &x))) return nullptr;
    Keep(x);
    ID3D11ShaderResourceView* v = nullptr;
    if (FAILED(d->CreateShaderResourceView(x, nullptr, &v))) return nullptr;
    return Keep(v);
  }
  // n: the largest instance count; seed: the instances; area: the half-width of the light's view in metres (trees
  // ~ 18 m).
  bool Make(ID3D11Device* dev, ID3D11DeviceContext* ctx, const DcsFlat& dcs, UINT w, UINT h, UINT n, uint32_t seed, float area) {
    d = dev, c = ctx, W = w, H = h, nMax = n;
    vsBlob = dcs.vs;
    if (FAILED(d->CreateVertexShader(dcs.vs.data(), dcs.vs.size(), nullptr, &vs)) ||
        FAILED(d->CreatePixelShader(dcs.ps.data(), dcs.ps.size(), nullptr, &ps)))
      return false;
    Keep(vs), Keep(ps);
    const D3D11_INPUT_ELEMENT_DESC ied[6] = {
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32_SINT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 4, DXGI_FORMAT_R32_FLOAT, 0, 52, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 5, DXGI_FORMAT_R32_SINT, 0, 68, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    if (FAILED(d->CreateInputLayout(ied, 6, dcs.vs.data(), dcs.vs.size(), &il))) return false;
    Keep(il);
    // the billboard: local x is up (the VS's height above the pivot), z across; vertices 0-5 the light-facing card
    // (type 4), 6-9 the top card (type 5); DCS's index pattern
    const float Ht = 18.f, Wd = 6.f;
    const float card[6][3] = {{0, 0, -Wd}, {Ht, 0, -Wd}, {Ht, 0, 0}, {0, 0, 0}, {Ht, 0, Wd}, {0, 0, Wd}};
    const float uv4[6][2] = {{0, 1}, {0, 0}, {0.5f, 0}, {0.5f, 1}, {1, 0}, {1, 1}};
    const float top[4][3] = {{Ht * 0.6f, -Wd, -Wd}, {Ht * 0.6f, -Wd, Wd}, {Ht * 0.6f, Wd, Wd}, {Ht * 0.6f, Wd, -Wd}};
    FVtx v[10] = {};
    for (int i = 0; i < 6; ++i) {
      memcpy(v[i].p, card[i], 12);
      v[i].uv[0] = uv4[i][0], v[i].uv[1] = uv4[i][1], v[i].type = 4.f, v[i].n[2] = -1, v[i].tan[0] = 1;
    }
    for (int i = 0; i < 4; ++i) {
      memcpy(v[6 + i].p, top[i], 12);
      v[6 + i].uv[0] = (i >> 1) ? 1.f : 0.f, v[6 + i].uv[1] = (i == 1 || i == 2) ? 0.f : 1.f, v[6 + i].type = 5.f;
      v[6 + i].n[1] = 1, v[6 + i].tan[0] = 1;
    }
    memcpy(vbBytes, v, 720);
    vb = Buf(720, D3D11_BIND_VERTEX_BUFFER, vbBytes, 0, 0, D3D11_USAGE_IMMUTABLE);
    ib = Buf(72, D3D11_BIND_INDEX_BUFFER, idx, 0, 0, D3D11_USAGE_IMMUTABLE);
    const uint32_t a0[5] = {18, 0, 0, 0, 0};
    args = Buf(20, 0, a0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
    // constants
    std::vector<float> c0(32 * 4, 0.f), c7(150 * 4, 0.f), c10(60 * 4, 0.f), c11(43 * 4, 0.f);
    const float L[3] = {0.36f, -0.8f, 0.48f};
    c10[44 * 4 + 0] = L[0], c10[44 * 4 + 1] = L[1], c10[44 * 4 + 2] = L[2];  // light direction; [52].x = 0: no height map
    const float sx = 1.f / (0.95f * (area + 40.f));
    c11[20 * 4 + 0] = sx;          // clip x from world x
    c11[21 * 4 + 2] = sx;          // clip y from world z
    c11[22 * 4 + 1] = 0.95f / 60.f, c11[22 * 4 + 3] = 0.1f;  // depth from the projected height
    c11[23 * 4 + 3] = 1.f;
    c11[35 * 4 + 3] = -1e9f;       // the lowest height: none
    c7[108 * 4 + 3] = 0.6f;        // gFlatShadowAlpha
    c7[149 * 4 + 2] = 1e9f;        // FlatShadowDistance.z: nothing discarded by distance
    cb0 = Buf(32 * 16, D3D11_BIND_CONSTANT_BUFFER, c0.data());
    cb7 = Buf(150 * 16, D3D11_BIND_CONSTANT_BUFFER, c7.data());
    cb10 = Buf(60 * 16, D3D11_BIND_CONSTANT_BUFFER, c10.data());
    cb11 = Buf(48 * 16, D3D11_BIND_CONSTANT_BUFFER, nullptr);
    if (cb11) {
      std::vector<float> c11b(48 * 4, 0.f);
      memcpy(c11b.data(), c11.data(), c11.size() * 4);
      c->UpdateSubresource(cb11, 0, nullptr, c11b.data(), 0, 0);
    }
    // the object table (atlas cells 8 @472), the atlas, the records, the list (a permutation), offset 0, the count
    std::vector<float> ob(384 * 4, 0.f);
    for (int o = 0; o < 4; ++o) {
      float* b = &ob[static_cast<size_t>(o) * 384];
      b[96] = 0, b[97] = 0, b[98] = 1;
      const int32_t cells = 8;
      memcpy(&b[118], &cells, 4);
    }
    obj = Buf(static_cast<UINT>(ob.size() * 4), D3D11_BIND_SHADER_RESOURCE, ob.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 1536);
    std::vector<float> at(16 * 4);
    for (int k = 0; k < 16; ++k) at[k * 4] = (k % 8) / 8.f, at[k * 4 + 1] = 0, at[k * 4 + 2] = 1 / 8.f, at[k * 4 + 3] = 1;
    atlas = Buf(static_cast<UINT>(at.size() * 4), D3D11_BIND_SHADER_RESOURCE, at.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
    uint32_t x = seed | 1u;
    std::vector<float> mb(static_cast<size_t>(n) * 16, 0.f);
    for (UINT i = 0; i < n; ++i) {
      float* r = &mb[static_cast<size_t>(i) * 16];
      const float s = 0.96f + 0.24f * Uf(x);
      const uint32_t hdr = 0xff004c13u, none = 0xffffffffu;
      memcpy(&r[0], &hdr, 4);
      r[2] = (Uf(x) * 2 - 1) * area, r[3] = Uf(x) * 40.f, r[4] = (Uf(x) * 2 - 1) * area;  // @8 position (y: ground height)
      r[5] = 0, r[6] = s, r[7] = 0, r[8] = 0, r[9] = 0, r[10] = s;                         // @20..@40 the basis, scale s
      memcpy(&r[11], &none, 4);                                                             // @44 no extra record
      r[12] = 0.5f, r[13] = Uf(x), r[15] = 1.f;                                             // @48 blend sign, frac; @60 blend
    }
    rec = Buf(static_cast<UINT>(mb.size() * 4), D3D11_BIND_SHADER_RESOURCE, mb.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 64);
    std::vector<uint32_t> l(n);
    for (UINT i = 0; i < n; ++i) l[i] = i;
    for (UINT i = n; i > 1; --i) std::swap(l[i - 1], l[Xs(x) % i]);
    lst = Buf(n * 4, D3D11_BIND_SHADER_RESOURCE, l.data());
    const uint32_t z4[4] = {};
    off = Buf(16, D3D11_BIND_SHADER_RESOURCE, z4);
    cnt = Buf(16, D3D11_BIND_SHADER_RESOURCE, z4);
    std::vector<uint8_t> t8z(8 * 32, 0);
    t8 = Buf(8 * 32, D3D11_BIND_SHADER_RESOURCE, t8z.data(), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 32);
    // textures: t0 of the VS (wind noise, not read by billboards) and of the PS (the leaf alpha), the height map (t110)
    std::vector<uint32_t> lf(64 * 64);
    for (uint32_t& p : lf) p = 0x00808080u;
    for (int k = 0; k < 24; ++k) {
      const float cx = Uf(x) * 64, cy = Uf(x) * 64, rx = 6 + Uf(x) * 8, ry = 3 + Uf(x) * 4;
      for (int yy = 0; yy < 64; ++yy)
        for (int xx = 0; xx < 64; ++xx) {
          const float u = (xx + 0.5f - cx) / rx, w2 = (yy + 0.5f - cy) / ry;
          if (u * u + w2 * w2 < 1) lf[static_cast<size_t>(yy) * 64 + xx] |= 0xff000000u;
        }
    }
    leaf = Tex(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, lf.data(), 64 * 4);
    std::vector<float> hm(16 * 16, 0.f);
    height = Tex(16, 16, DXGI_FORMAT_R32_FLOAT, hm.data(), 16 * 4);
    srv[0] = leaf;
    srv[1] = obj ? [&] {
      D3D11_SHADER_RESOURCE_VIEW_DESC v{};
      v.Format = DXGI_FORMAT_UNKNOWN, v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, v.Buffer.NumElements = 4;
      ID3D11ShaderResourceView* s = nullptr;
      return SUCCEEDED(d->CreateShaderResourceView(obj, &v, &s)) ? Keep(s) : nullptr;
    }() : nullptr;
    srv[2] = Srv(atlas, DXGI_FORMAT_UNKNOWN, 16);
    srv[3] = Srv(rec, DXGI_FORMAT_UNKNOWN, n);
    srv[4] = Srv(lst, DXGI_FORMAT_R32_UINT, n);
    srv[5] = Srv(off, DXGI_FORMAT_R32_UINT, 4);
    srv[6] = Srv(cnt, DXGI_FORMAT_R32_UINT, 4);
    srv[7] = Srv(t8, DXGI_FORMAT_UNKNOWN, 8);
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.MaxLOD = D3D11_FLOAT32_MAX, sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    if (FAILED(d->CreateSamplerState(&sd, &smp))) return false;
    Keep(smp);
    // targets: colour RGBA16F with alpha blending (order-dependent), depth D32 LESS_EQUAL with writes
    D3D11_TEXTURE2D_DESC td{W, H, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    if (FAILED(d->CreateTexture2D(&td, nullptr, &rt)) || FAILED(d->CreateRenderTargetView(Keep(rt), nullptr, &rtv))) return false;
    Keep(rtv);
    td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(d->CreateTexture2D(&td, nullptr, &rtSt))) return false;
    Keep(rtSt);
    td = {W, H, 1, 1, DXGI_FORMAT_R32_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
    if (FAILED(d->CreateTexture2D(&td, nullptr, &dep))) return false;
    Keep(dep);
    D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
    dv.Format = DXGI_FORMAT_D32_FLOAT, dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    if (FAILED(d->CreateDepthStencilView(dep, &dv, &dsv))) return false;
    Keep(dsv);
    td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(d->CreateTexture2D(&td, nullptr, &depSt))) return false;
    Keep(depSt);
    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE,
                          D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = TRUE, dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL, dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, FALSE};
    if (FAILED(d->CreateBlendState(&bd, &bs)) || FAILED(d->CreateDepthStencilState(&dd, &ds)) || FAILED(d->CreateRasterizerState(&rd, &rs)))
      return false;
    Keep(bs), Keep(ds), Keep(rs);
    for (ID3D11ShaderResourceView* s : srv)
      if (!s) return false;
    return vb && ib && args && cb0 && cb7 && cb10 && cb11 && height;
  }
  // N instances: DCS's arguments (18, N, 0, 0, 0) and the count the VS compares ids with.
  void SetN(UINT n) {
    const uint32_t a[5] = {18, n, 0, 0, 0}, k[4] = {n, 0, 0, 0};
    c->UpdateSubresource(args, 0, nullptr, a, 0, 0);
    c->UpdateSubresource(cnt, 0, nullptr, k, 0, 0);
  }
  void Clear() {
    const float z[4] = {0.25f, 0.5f, 0.75f, 1.f};
    c->ClearRenderTargetView(rtv, z);
    c->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.f, 0);
  }
  // DCS's flat-pass state with the given VS / slot-0 VB / IB (the stock binding: vs, vb stride 72, ib).
  void Bind(ID3D11VertexShader* v, ID3D11Buffer* vbuf, UINT stride, ID3D11Buffer* ibuf) {
    D3D11_VIEWPORT vp{0, 0, float(W), float(H), 0, 1};
    c->RSSetViewports(1, &vp);
    c->RSSetState(rs);
    c->OMSetRenderTargets(1, &rtv, dsv);
    c->OMSetBlendState(bs, nullptr, 0xffffffff);
    c->OMSetDepthStencilState(ds, 0);
    c->IASetInputLayout(il);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const UINT o = 0;
    c->IASetVertexBuffers(0, 1, &vbuf, &stride, &o);
    c->IASetIndexBuffer(ibuf, DXGI_FORMAT_R32_UINT, 0);
    c->VSSetShader(v, nullptr, 0);
    c->PSSetShader(ps, nullptr, 0);
    ID3D11Buffer* vcb[12] = {cb0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, cb10, cb11};
    c->VSSetConstantBuffers(0, 12, vcb);
    ID3D11Buffer* pcb[12] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, cb7, nullptr, nullptr, nullptr, cb11};
    c->PSSetConstantBuffers(0, 12, pcb);
    c->VSSetShaderResources(0, 8, srv);
    c->VSSetShaderResources(110, 1, &height);
    c->PSSetShaderResources(0, 1, &leaf);
    c->VSSetSamplers(0, 1, &smp);
    c->VSSetSamplers(15, 1, &smp);
    c->PSSetSamplers(15, 1, &smp);
  }
  void BindStock() { Bind(vs, vb, 72, ib); }
  // colour (RGBA16F) then depth (D32) bytes
  std::vector<uint8_t> Read() {
    std::vector<uint8_t> out;
    for (int k = 0; k < 2; ++k) {
      ID3D11Texture2D* s = k ? depSt : rtSt;
      c->CopyResource(s, k ? dep : rt);
      D3D11_MAPPED_SUBRESOURCE m{};
      if (FAILED(c->Map(s, 0, D3D11_MAP_READ, 0, &m))) return Check(false, "bbflat readback: Map"), std::vector<uint8_t>();
      const UINT row = W * (k ? 4u : 8u);
      for (UINT y = 0; y < H; ++y) {
        const uint8_t* r = static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch;
        out.insert(out.end(), r, r + row);
      }
      c->Unmap(s, 0);
    }
    return out;
  }
  // pixels whose depth was written (the comparison covers something)
  double Covered(const std::vector<uint8_t>& img) const {
    const size_t colour = static_cast<size_t>(W) * H * 8;
    if (img.size() < colour + static_cast<size_t>(W) * H * 4) return 0;
    size_t n = 0;
    for (size_t i = 0; i < static_cast<size_t>(W) * H; ++i) {
      float z;
      memcpy(&z, &img[colour + i * 4], 4);
      n += z < 1.f;
    }
    return double(n) / (double(W) * H);
  }
  ~Scene() {
    for (auto it = own.rbegin(); it != own.rend(); ++it) (*it)->Release();
  }
};

// The packed draw's objects for K, made as the payload makes them (PatchInstanceId, PackPlan at the stride,
// PackedIndices, PackArgs). Also the spread-only VB (the OFF arm: stock VS, stride copy).
struct Packed {
  ID3D11VertexShader* vs = nullptr;
  ID3D11Buffer *vb = nullptr, *ib = nullptr, *args = nullptr, *spread = nullptr;
  UINT K = 0, stride = 0;
  int reads = 0;
  bool Make(Scene& s, UINT k, UINT str) {
    K = k, stride = str;
    std::vector<uint8_t> p;
    std::string why;
    if (!PatchInstanceId(s.vsBlob, K, p, why, &reads) || FAILED(s.d->CreateVertexShader(p.data(), p.size(), nullptr, &vs))) return false;
    s.Keep(vs);
    std::vector<uint8_t> pv(PackedVbBytes(stride, K), 0);
    for (const Box& b : PackPlan(stride, K)) memcpy(&pv[b.dst], s.vbBytes + b.src0, kVBytes);
    std::vector<uint32_t> pi;
    if (!PackedIndices(s.idx, kIdx, K, pi)) return false;
    vb = s.Buf(static_cast<UINT>(pv.size()), D3D11_BIND_VERTEX_BUFFER, pv.data(), 0, 0, D3D11_USAGE_IMMUTABLE);
    ib = s.Buf(static_cast<UINT>(pi.size() * 4), D3D11_BIND_INDEX_BUFFER, pi.data(), 0, 0, D3D11_USAGE_IMMUTABLE);
    const uint32_t a0[5] = {};
    args = s.Buf(20, 0, a0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
    const std::vector<uint8_t> sp = vbsp::SpreadOnCpu(s.vbBytes, 720, stride);
    spread = s.Buf(static_cast<UINT>(sp.size()), D3D11_BIND_VERTEX_BUFFER, sp.data(), 0, 0, D3D11_USAGE_IMMUTABLE);
    return vb && ib && args && spread;
  }
  void SetN(Scene& s, UINT n) {
    const Args a = PackArgs(Args{18, n, 0, 0, 0}, K);
    const uint32_t w[5] = {a.idx, a.inst, a.startIdx, static_cast<uint32_t>(a.baseVtx), a.startInst};
    s.c->UpdateSubresource(args, 0, nullptr, w, 0, 0);
  }
};

// One picture: 0 stock (DCS's VS, VB stride 72), 1 spread (DCS's VS, the stride copy), 2 packed.
inline std::vector<uint8_t> Draw(Scene& s, Packed& p, int arm, UINT n) {
  s.SetN(n);
  p.SetN(s, n);
  if (arm == 0) s.BindStock();
  else if (arm == 1) s.Bind(s.vs, p.spread, p.stride, s.ib);
  else s.Bind(p.vs, p.vb, p.stride, p.ib);
  s.Clear();
  s.c->DrawIndexedInstancedIndirect(arm == 2 ? p.args : s.args, 0);
  return s.Read();
}

// The stream outputs (every VS output, every vertex, primitive order) of DCS's VS stock against the packed VS, M
// instances (a multiple of K). False with why when they differ or the stream output does not link.
inline bool StreamEqual(Scene& s, Packed& p, UINT M, std::string& why) {
  std::vector<SigElem> osg;
  if (!ReadSig(s.vsBlob.data(), s.vsBlob.size(), FourCC('O', 'S', 'G', 'N'), osg)) return why = "no output signature", false;
  std::vector<D3D11_SO_DECLARATION_ENTRY> decl;
  UINT stride = 0;
  ID3D11GeometryShader* gs = nullptr;
  for (bool rel : {false, true}) {
    if (!SoDecl(osg, decl, &stride, rel)) return why = "stream-output declaration", false;
    UINT st = stride;
    if (SUCCEEDED(s.d->CreateGeometryShaderWithStreamOutput(s.vsBlob.data(), s.vsBlob.size(), decl.data(),
                                                            static_cast<UINT>(decl.size()), &st, 1,
                                                            D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &gs)) && gs)
      break;
  }
  if (!gs) return why = "stream-output GS not created", false;
  const UINT bytes = M * 18 * stride;
  ID3D11Buffer *so[2] = {}, *st[2] = {};
  ID3D11Query* q[2] = {};
  bool ok = true;
  for (int i = 0; i < 2 && ok; ++i) {
    D3D11_BUFFER_DESC bd{bytes, D3D11_USAGE_DEFAULT, D3D11_BIND_STREAM_OUTPUT, 0, 0, 0};
    D3D11_BUFFER_DESC sd{bytes, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    D3D11_QUERY_DESC qd{D3D11_QUERY_SO_STATISTICS, 0};
    ok = SUCCEEDED(s.d->CreateBuffer(&bd, nullptr, &so[i])) && SUCCEEDED(s.d->CreateBuffer(&sd, nullptr, &st[i])) &&
         SUCCEEDED(s.d->CreateQuery(&qd, &q[i]));
  }
  D3D11_QUERY_DATA_SO_STATISTICS r[2] = {};
  std::vector<uint8_t> a, b;
  if (ok) {
    s.SetN(M);
    const UINT zero = 0;
    for (int i = 0; i < 2; ++i) {
      if (i == 0) s.BindStock();
      else s.Bind(p.vs, p.vb, p.stride, p.ib);
      s.c->GSSetShader(gs, nullptr, 0);
      s.c->SOSetTargets(1, &so[i], &zero);
      s.c->Begin(q[i]);
      if (i == 0) s.c->DrawIndexedInstanced(kIdx, M, 0, 0, 0);
      else s.c->DrawIndexedInstanced(kIdx * p.K, M / p.K, 0, 0, 0);
      s.c->End(q[i]);
      s.c->SOSetTargets(0, nullptr, nullptr);
      s.c->GSSetShader(nullptr, nullptr, 0);
      s.c->CopyResource(st[i], so[i]);
      while (s.c->GetData(q[i], &r[i], sizeof(r[i]), 0) == S_FALSE) YieldProcessor();
      D3D11_MAPPED_SUBRESOURCE m{};
      if (SUCCEEDED(s.c->Map(st[i], 0, D3D11_MAP_READ, 0, &m))) {
        (i ? b : a).assign(static_cast<const uint8_t*>(m.pData), static_cast<const uint8_t*>(m.pData) + bytes);
        s.c->Unmap(st[i], 0);
      }
    }
  }
  for (int i = 0; i < 2; ++i) Rel(so[i]), Rel(st[i]), Rel(q[i]);
  gs->Release();
  if (!ok) return why = "buffers not created", false;
  if (r[0].NumPrimitivesWritten != 6ull * M || r[1].NumPrimitivesWritten != 6ull * M) {
    char w[96];
    snprintf(w, sizeof(w), "primitives written %llu / %llu (want %u)", static_cast<unsigned long long>(r[0].NumPrimitivesWritten),
             static_cast<unsigned long long>(r[1].NumPrimitivesWritten), 6 * M);
    return why = w, false;
  }
  if (a.empty() || a != b) return why = "streamed bytes differ", false;
  char w[64];
  snprintf(w, sizeof(w), "%u triangles x 3 vertices x %u bytes equal", 6 * M, stride);
  return why = w, true;
}

// The patch, read in the disassembly: the patched VS is DCS's with exactly two instructions added before the first one
// (udiv, imad: integers only), one more temp, v0 declared as vertex_id, and v1 renamed to that temp; every other line
// equal in order. True with the counts.
inline bool PatchIsMinimal(const std::vector<uint8_t>& stock, uint32_t K, std::string& why) {
  std::vector<uint8_t> p;
  int reads = 0;
  if (!PatchInstanceId(stock, K, p, why, &reads)) return false;
  const std::string a = bbpktest::Disasm(stock), b = bbpktest::Disasm(p);
  if (a.empty() || b.empty()) return why = "no disassembler", false;
  auto lines = [](const std::string& s) {
    std::vector<std::string> v;
    size_t i = 0;
    while (i < s.size()) {
      size_t j = s.find('\n', i);
      if (j == std::string::npos) j = s.size();
      std::string l = s.substr(i, j - i);
      while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
      if (!l.empty() && l.rfind("//", 0) != 0) v.push_back(l);
      i = j + 1;
    }
    return v;
  };
  std::vector<std::string> la = lines(a), lb = lines(b);
  int temps = -1;
  for (const std::string& l : la)
    if (l.rfind("dcl_temps ", 0) == 0) temps = atoi(l.c_str() + 10);
  if (temps < 0) return why = "no dcl_temps", false;
  const std::string r = "r" + std::to_string(temps) + ".x";
  // expected = stock with: dcl_temps + 1, dcl_input_sgv v0.x vertex_id after the instance_id one, udiv / imad first,
  // v1.x -> r<temps>.x in the code
  std::vector<std::string> want;
  bool code = false, added = false;
  int renamed = 0;
  for (const std::string& l : la) {
    const bool decl = l.rfind("dcl_", 0) == 0 || l.rfind("vs_", 0) == 0;
    if (!decl && !code) {
      code = true;
      char u[96], m[96];
      snprintf(u, sizeof(u), "udiv %s, null, v0.x, l(10)", r.c_str());
      snprintf(m, sizeof(m), "imad %s, v1.x, l(%u), %s", r.c_str(), K, r.c_str());
      want.push_back(u), want.push_back(m), added = true;
    }
    if (l.rfind("dcl_temps ", 0) == 0) {
      want.push_back("dcl_temps " + std::to_string(temps + 1));
      continue;
    }
    std::string x = l;
    if (code)
      for (size_t at; (at = x.find("v1.x")) != std::string::npos;) x.replace(at, 4, r), ++renamed;
    want.push_back(x);
    if (l == "dcl_input_sgv v1.x, instance_id") want.push_back("dcl_input_sgv v0.x, vertex_id");
  }
  if (!added) return why = "no code", false;
  if (lb != want) {
    for (size_t i = 0; i < (std::max)(lb.size(), want.size()); ++i)
      if (i >= lb.size() || i >= want.size() || lb[i] != want[i]) {
        why = "line " + std::to_string(i) + ": patched '" + (i < lb.size() ? lb[i] : "<end>") + "' expected '" +
              (i < want.size() ? want[i] : "<end>") + "'";
        break;
      }
    return false;
  }
  why = std::to_string(la.size()) + " stock lines, +2 integer instructions, +1 declaration, " + std::to_string(renamed) +
        " reads of v1.x renamed, every other line equal and in order";
  return renamed == reads;
}

// The byte compares of one device: stock = spread = packed (K 8, 16) for N with tails, and the stream outputs.
// Returns the number of differing pictures; covered: the coverage of the largest N's picture.
inline int Compare(ID3D11Device* d, ID3D11DeviceContext* c, const DcsFlat& dcs, UINT W, UINT H, const std::vector<UINT>& ns,
                   const char* dev, double* covered, std::string* soWhy) {
  Scene s;
  UINT nMax = 1;
  for (UINT n : ns) nMax = (std::max)(nMax, n);
  if (!s.Make(d, c, dcs, W, H, nMax + 64, 0x5eed1234u, 300.f)) {
    Check(false, (std::string("bbflat ") + dev + ": the scene with DCS's flat VS / PS is made").c_str());
    return -1;
  }
  int bad = 0;
  *covered = 0.0;
  for (UINT K : {8u, 16u}) {
    Packed p;
    if (!p.Make(s, K, 256)) {
      Check(false, (std::string("bbflat ") + dev + ": the packed objects are made").c_str());
      return -1;
    }
    for (UINT n : ns) {
      const std::vector<uint8_t> stock = Draw(s, p, 0, n), spread = Draw(s, p, 1, n), packed = Draw(s, p, 2, n);
      if (n == nMax) *covered = s.Covered(stock);
      const bool eq = !stock.empty() && stock == spread && stock == packed;
      if (!eq) {
        ++bad;
        size_t first = 0;
        while (first < stock.size() && first < packed.size() && stock[first] == packed[first]) ++first;
        printf("  bbflat %s: K %u N %u: stock %s spread, stock %s packed (first differing byte %zu of %zu)\n", dev, K, n,
               stock == spread ? "=" : "!=", stock == packed ? "=" : "!=", first, stock.size());
      }
    }
    if (soWhy && K == 16) {
      std::string w;
      if (!StreamEqual(s, p, 1024, w)) ++bad;
      *soWhy = w;
    }
  }
  // negative controls (the comparison sees a wrong packed draw): (1) the K 8 VS on the K 16 mesh and arguments;
  // (2) K 16 with the count raised past N, so the tail ids are NOT collapsed by DCS's VS: both must change the picture
  {
    Packed p8, p16;
    const UINT n = nMax % 16 ? nMax : nMax - 3;  // a tail at K 16
    if (!p8.Make(s, 8, 256) || !p16.Make(s, 16, 256)) return -1;
    const std::vector<uint8_t> stock = Draw(s, p16, 0, n);
    p16.SetN(s, n);
    s.SetN(n);
    s.Bind(p8.vs, p16.vb, 256, p16.ib);
    s.Clear();
    s.c->DrawIndexedInstancedIndirect(p16.args, 0);
    const std::vector<uint8_t> wrongVs = s.Read();
    const uint32_t k[4] = {n + 16, 0, 0, 0};
    s.c->UpdateSubresource(s.cnt, 0, nullptr, k, 0, 0);  // the VS's count only; the packed arguments still for N
    s.Bind(p16.vs, p16.vb, 256, p16.ib);
    s.Clear();
    s.c->DrawIndexedInstancedIndirect(p16.args, 0);
    const std::vector<uint8_t> tails = s.Read();
    const bool neg = wrongVs != stock && tails != stock;
    printf("  bbflat %s: negative controls at N %u: K 8 VS on the K 16 mesh %s, tail ids not collapsed %s\n", dev, n,
           wrongVs != stock ? "differs" : "EQUAL", tails != stock ? "differs" : "EQUAL");
    if (!neg) ++bad;
  }
  return bad;
}

// --- WARP (the suite) ----------------------------------------------------------------------------------------------------
// The module's own path with DCS's flat VS: a SimpleFlatShadowPass stand-in, this PC's cache read as the payload reads
// it (both sets), the draw through early_shaders.h's arm.
inline void HookPath(const DcsFlat& dcs) {
  estest::Warp w;
  if (!w.Make()) return QvSkip("bbflat: WARP not available: the module path\n");
  Scene s;
  if (!s.Make(w.d, w.c, dcs, 192, 192, 4200, 0x0badf00du, 120.f)) return Check(false, "bbflat hook: the scene is made");
  auto refs = [](IUnknown* p) {
    p->AddRef();
    return p->Release();
  };
  s.BindStock();  // the context's own references (DCS's binding) in the baseline too
  const ULONG r0vs = refs(s.vs), r0vb = refs(s.vb), r0ib = refs(s.ib), r0args = refs(s.args), r0il = refs(s.il), r0ps = refs(s.ps);
  ID3D11DeviceContext* const savedCtx = eshd::g_ctx;
  ID3D11Device* const savedDev = eshd::g_dev;
  const DWORD savedTop = ptiming::g_topTid.load();
  const uint64_t savedFrame = ptiming::g_execFrame.load();
  eshd::g_ctx = w.c, eshd::g_dev = w.d;
  for (int k = 0; k < eshd::kDkCount; ++k) eshd::g_slot[k] = DcsQv_ContextSlot(eshd::kDkNames[k]);
  eshd::g_stopping = false, eshd::g_fault = false;
  ptiming::g_topTid = GetCurrentThreadId();
  vbsptest::FakePass flat{&vbsptest::g_vt[0], 20, "SimpleFlatShadowPass"};
  void* fp = &flat;
  eshd::g_passLabel[fp] = "SimplePassData:SimpleFlatShadowPass";
  eshd::g_passSsao[fp] = false;
  vbsp::g_disabled = false, vbsp::g_resetReq = false;
  vbsp::ReleaseAll();
  vbsp::g_passes = 5, vbsp::g_timing = 0, vbsp::g_timePasses = 0;
  // the payload's build on WARP: both sets from this PC's cache, K 16
  g_metaDir = CacheDir();
  g_flatWanted = true;
  Scan(w.d);
  Scan(w.d, true);
  BuildK(w.d, 16);
  {
    std::vector<std::string> lines;
    std::lock_guard<std::mutex> lock(g_logMu);
    lines.swap(g_workerLines);
    for (const std::string& l : lines)
      if (l.find("flat") != std::string::npos) printf("  %s\n", l.c_str());
  }
  int dcsIsCand = -1;
  for (int i = 0; i < g_nFCands.load(); ++i)
    if (g_fcands[i]->blob == dcs.vs) dcsIsCand = i;
  Check(g_fscanned.load() && g_nFCands.load() > 0 && dcsIsCand >= 0 && g_fkReady[KIndex(16)].load() && !g_flatPrimId.load() &&
            g_fscan.psPrimId == 0,
        "bbflat hook: this PC's speedtree shadow files read as the payload reads them: DCS's flat VS is a flat candidate, "
        "patched for K 16 with its stream-output GS; no shadow PS reads SV_PrimitiveID");
  struct After {
    bool vs = false, vb = false, ib = false, gs = false, so = false;
  };
  auto frame = [&](uint64_t f, UINT n, After* af) {
    ptiming::g_execFrame = f;
    s.SetN(n);
    s.BindStock();
    s.Clear();
    eshd::OnBoundaryBody(fp, true, 0);
    s.c->IASetIndexBuffer(s.ib, DXGI_FORMAT_R32_UINT, 0);  // DCS sets the IB before each instancer draw (a re-arm point)
    s.c->DrawIndexedInstancedIndirect(s.args, 0);
    if (af) {
      ID3D11VertexShader* v = nullptr;
      s.c->VSGetShader(&v, nullptr, nullptr);
      ID3D11Buffer* b = nullptr;
      UINT st = 0, of = 1;
      s.c->IAGetVertexBuffers(0, 1, &b, &st, &of);
      ID3D11Buffer* i = nullptr;
      DXGI_FORMAT fm = DXGI_FORMAT_UNKNOWN;
      UINT io = 1;
      s.c->IAGetIndexBuffer(&i, &fm, &io);
      ID3D11GeometryShader* g = nullptr;
      s.c->GSGetShader(&g, nullptr, nullptr);
      ID3D11Buffer* so = nullptr;
      s.c->SOGetTargets(1, &so);
      af->vs = v == s.vs, af->vb = b == s.vb && st == 72 && of == 0, af->ib = i == s.ib && fm == DXGI_FORMAT_R32_UINT && io == 0;
      af->gs = !g, af->so = !so;
      Rel(v), Rel(b), Rel(i), Rel(g), Rel(so);
    }
    eshd::OnBoundaryBody(fp, false, 0);
    std::vector<uint8_t> img = s.Read();
    s.c->Flush();
    vbsp::FrameStep(s.c, s.d, f * 10 + 1);
    return img;
  };
  uint64_t f = 500;
  bool allEq = true, allBack = true, packedAll = true;
  for (UINT n : {37u, 4099u, 4096u, 1u}) {
    vbsp::g_stride = 256, vbsp::g_packK = 16, vbsp::g_packFlat = false;  // the OFF arm of the A/B: spread, no packing
    const uint64_t pf0 = c_packedFlat.load();
    const std::vector<uint8_t> off = frame(f++, n, nullptr);
    if (c_packedFlat.load() != pf0) packedAll = false;
    vbsp::g_packFlat = true;
    std::vector<uint8_t> on;
    After af;
    int tries = 0;
    const uint64_t p0 = c_packedFlat.load();
    for (; tries < 60 && c_packedFlat.load() == p0; ++tries) {
      on = frame(f++, n, &af);
      Sleep(1);
    }
    const uint64_t p1 = c_packedFlat.load();
    on = frame(f++, n, &af);  // a steady packed frame
    const bool packed = c_packedFlat.load() == p1 + 1;
    printf("  bbflat hook: N %u: packed after %d frames, coverage %.1f %%, picture %s\n", n, tries, 100.0 * s.Covered(off),
           on == off ? "equal" : "DIFFERS");
    packedAll = packedAll && packed;
    allEq = allEq && on == off && !off.empty();
    allBack = allBack && af.vs && af.vb && af.ib && af.gs && af.so && !vbsp::g_rt.argsOverride;
  }
  const int vi = FindVs(s.vs, true);
  Check(vi >= 0 && g_vs[vi].state == 2 && g_vs[vi].cand == dcsIsCand && g_vsIdentFlat.load() >= 1 && FindVs(s.vs, false) < 0,
        "bbflat hook: DCS's flat VS identified by output as itself among the flat candidates (a flat-pass entry only)");
  Check(packedAll, "bbflat hook: every billboard draw in the flat pass packed once identified; none at BillboardPack 16 alone");
  Check(allEq, "bbflat hook: DCS's flat VS / PS, N 37 / 4099 / 4096 / 1: the packed flat pass is byte-identical (colour + depth) "
               "to the spread-only pass");
  Check(allBack, "bbflat hook: after each packed draw DCS's VS, VB (stride 72), IB, no GS / SO and DCS's argument buffer are bound");
  // reference counts: steady across packed frames, and back to DCS's own after a release
  const ULONG rvs = refs(s.vs), rvb = refs(s.vb), rib = refs(s.ib), rargs = refs(s.args), ril = refs(s.il), rps = refs(s.ps);
  for (int k = 0; k < 3; ++k) frame(f++, 4099, nullptr);
  const bool steady = refs(s.vs) == rvs && refs(s.vb) == rvb && refs(s.ib) == rib && refs(s.args) == rargs &&
                      refs(s.il) == ril && refs(s.ps) == rps;
  for (int k = 0; k < 20 && !g_argChecks.empty(); ++k) {
    s.c->Flush();
    Sleep(2);
    vbsp::FrameStep(s.c, s.d, 9000 + k);
  }
  Check(g_argsFail.load() == 0 && g_anomalies.load() == 0 && g_meshFail.load() == 0 && g_off.load() == kOffNone,
        "bbflat hook: argument checks, meshes and anomalies clean in the flat pass");
  vbsp::g_stride = 0, vbsp::g_packK = 0, vbsp::g_packFlat = false;
  vbsp::ReleaseAll();
  s.BindStock();
  Check(steady && refs(s.vs) == r0vs && refs(s.vb) == r0vb && refs(s.ib) == r0ib && refs(s.args) == r0args &&
            refs(s.il) == r0il && refs(s.ps) == r0ps,
        "bbflat hook: reference counts steady across packed frames, DCS's own again after the release");
  g_metaDir.clear();
  if (eshd::g_tiny) eshd::g_tiny->Release(), eshd::g_tiny = nullptr;
  eshd::g_passLabel.erase(fp), eshd::g_passSsao.erase(fp);
  eshd::g_ctx = savedCtx, eshd::g_dev = savedDev;
  ptiming::g_topTid = savedTop;
  ptiming::g_execFrame = savedFrame;
}

inline void Run() {
  DcsFlat dcs;
  if (!LoadDcsFlat(dcs)) return QvSkip("bbflat: DCS's flat-pass VS / PS (a7697f1f / 92b45e18) not in this PC's shader cache\n");
  printf("  bbflat: DCS's flat VS %zu bytes, PS %zu bytes (%s)\n", dcs.vs.size(), dcs.ps.size(), dcs.where.c_str());
  for (uint32_t K : {8u, 16u}) {
    std::string why;
    const bool ok = PatchIsMinimal(dcs.vs, K, why);
    if (why == "no disassembler") QvSkip("bbflat: D3DDisassemble not available\n");
    else Check(ok, ("bbflat: K" + std::to_string(K) + " patch of DCS's flat VS is minimal: " + why).c_str());
  }
  Check(ShaderType(dcs.ps.data(), dcs.ps.size()) == 0 && !PsReadsPrimitiveId(dcs.ps.data(), dcs.ps.size()),
        "bbflat: DCS's flat PS does not read SV_PrimitiveID");
  estest::Warp w;
  if (!w.Make()) return QvSkip("bbflat: WARP not available\n");
  double cov = 0;
  std::string so;
  const int bad = Compare(w.d, w.c, dcs, 256, 256, {37, 4099, 4096, 15, 1, 0}, "WARP", &cov, &so);
  printf("  bbflat WARP: coverage at N 4099 %.1f %%, stream outputs: %s\n", 100.0 * cov, so.c_str());
  Check(bad == 0 && cov > 0.05, "bbflat WARP: DCS's flat VS / PS: stock = spread 256 = packed K 8 / 16, colour + depth byte for "
                                "byte (N 37, 4099, 4096, 15, 1, 0); stream outputs stock = packed (1024 instances); the negative "
                                "controls (a wrong K, tails not collapsed) change the picture");
  HookPath(dcs);
}

// --- the real GPU (QV_BBPK_FLAT_PERF=1) ---------------------------------------------------------------------------------
inline void Perf() {
  printf("-- K16 in the flat shadow pass on the GPU: byte compare (DCS's flat VS / PS) and GPU time, spread vs packed --\n");
  DcsFlat dcs;
  if (!LoadDcsFlat(dcs)) return QvSkip("bbflat perf: DCS's flat-pass VS / PS not in this PC's shader cache\n");
  ID3D11Device* d = nullptr;
  ID3D11DeviceContext* c = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &d, nullptr, &c)))
    return QvSkip("bbflat perf: no hardware device\n");
  {
    IDXGIDevice* xd = nullptr;
    IDXGIAdapter* ad = nullptr;
    DXGI_ADAPTER_DESC desc{};
    if (SUCCEEDED(d->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&xd))) && SUCCEEDED(xd->GetAdapter(&ad)))
      ad->GetDesc(&desc);
    Rel(ad), Rel(xd);
    printf("  GPU: %ls\n", desc.Description);
  }
  // 1. bytes on the GPU: the driver compiles DCS's VS and the patched VS itself
  {
    double cov = 0;
    std::string so;
    const int bad = Compare(d, c, dcs, 1024, 1024, {1, 15, 16, 17, 64, 4099, 13086, 40001}, "GPU", &cov, &so);
    printf("  bbflat GPU: coverage at N 40001 %.1f %%, stream outputs: %s\n", 100.0 * cov, so.c_str());
    Check(bad == 0 && cov > 0.05, "bbflat GPU: DCS's flat VS / PS: stock = spread 256 = packed K 8 / 16, colour + depth byte for "
                                  "byte (N 1 .. 40001); stream outputs stock = packed; the negative controls change the "
                                  "picture");
  }
  // 2. time: a frame of D flat billboard draws of N instances each (F-4E Germany ramp F1: 26 draws, 340 k instances;
  // F2 125 k), spread-only (the OFF arm) against packed K16, both on the stride-256 copy, order alternating
  const int frames = getenv("QV_BBPK_FLAT_PERF_FRAMES") ? atoi(getenv("QV_BBPK_FLAT_PERF_FRAMES")) : 300;
  struct Cfg {
    const char* name;
    UINT draws, n, size;
  };
  const Cfg cfgs[] = {{"F1 ramp 26 x 13086", 26, 13086, 2048}, {"F2 ramp 26 x 4805", 26, 4805, 2048}, {"flight 26 x 9600", 26, 9600, 2048}};
  for (const Cfg& g : cfgs) {
    Scene s;
    Packed p;
    if (!s.Make(d, c, dcs, g.size, g.size, g.n + 64, 0x7a11u, 1500.f) || !p.Make(s, 16, 256)) {
      Check(false, "bbflat perf: scene made");
      break;
    }
    s.SetN(g.n);
    p.SetN(s, g.n);
    ID3D11Query* dj[4] = {};
    ID3D11Query* ts[4][2][2] = {};
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, qt{D3D11_QUERY_TIMESTAMP, 0};
    bool ok = true;
    for (int r = 0; r < 4 && ok; ++r) {
      ok = SUCCEEDED(d->CreateQuery(&qd, &dj[r]));
      for (auto& a : ts[r])
        for (auto*& q : a) ok = ok && SUCCEEDED(d->CreateQuery(&qt, &q));
    }
    std::vector<double> us[2];
    const int warm = 16;
    for (int t = 0; t < warm + frames && ok; ++t) {
      const int r = t & 3;
      c->Begin(dj[r]);
      for (int k = 0; k < 2; ++k) {
        const int arm = (t & 1) ? 1 - k : k;  // 0 spread, 1 packed
        if (arm == 0) s.Bind(s.vs, p.spread, 256, s.ib);
        else s.Bind(p.vs, p.vb, 256, p.ib);
        s.Clear();
        c->End(ts[r][arm][0]);
        for (UINT i = 0; i < g.draws; ++i) c->DrawIndexedInstancedIndirect(arm ? p.args : s.args, 0);
        c->End(ts[r][arm][1]);
      }
      c->End(dj[r]);
      if (t >= 3) {
        const int rr = (t - 3) & 3;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd{};
        while (c->GetData(dj[rr], &dd, sizeof(dd), 0) == S_FALSE) YieldProcessor();
        UINT64 q[2][2] = {};
        for (int a = 0; a < 2; ++a)
          for (int b = 0; b < 2; ++b)
            while (c->GetData(ts[rr][a][b], &q[a][b], sizeof(UINT64), 0) == S_FALSE) YieldProcessor();
        if (t - 3 >= warm && !dd.Disjoint && dd.Frequency)
          for (int a = 0; a < 2; ++a) us[a].push_back(static_cast<double>(q[a][1] - q[a][0]) * 1e6 / static_cast<double>(dd.Frequency));
      }
    }
    auto med = [](std::vector<double> x, double f) {
      if (x.empty()) return 0.0;
      std::sort(x.begin(), x.end());
      return x[static_cast<size_t>(f * (x.size() - 1))];
    };
    const double m0 = med(us[0], 0.5), m1 = med(us[1], 0.5);
    const double inst = double(g.draws) * g.n;
    printf("  %-22s us/frame  spread: median %7.1f (p10 %7.1f p90 %7.1f) | packed K16: median %7.1f (p10 %7.1f p90 %7.1f) | "
           "saved %6.1f us (%4.1f %%, %.3f ns per instance) | %zu frames\n",
           g.name, m0, med(us[0], 0.1), med(us[0], 0.9), m1, med(us[1], 0.1), med(us[1], 0.9), m0 - m1,
           m0 > 0 ? 100.0 * (m0 - m1) / m0 : 0.0, inst > 0 ? (m0 - m1) * 1000.0 / inst : 0.0, us[0].size());
    for (int r = 0; r < 4; ++r) {
      Rel(dj[r]);
      for (auto& a : ts[r])
        for (auto*& q : a) Rel(q);
    }
  }
  Rel(c), Rel(d);
}

}  // namespace bbflattest
