// f7 [D3D] ShaderVariants (shcat_variants.h). Always: the variant compiles here to the pinned code (fnv / length), DCS's
// recognition refuses other bytes, and on WARP the variant's depth image is bit-identical to the stock order's over
// synthetic overlapping quads where both kills fire (anisotropic wrap sampler, mipped random alpha, mixed fade / ref).
// With QV_SHCAT_STOCK_DIR = a folder holding DCS's blob (<id>.dxbc, the local catalog's blobs folder; never in the repo):
// the blob is recognised and its image is compared too. QV_SHCAT_ONLY=1 also runs the substitution through the shared
// creation record. Pending GPU checks (quiet lock, not in any default run): QV_SHCAT_HW=1 = the same comparisons on the
// real GPU (driver code generation), QV_SHCAT_BENCH=1 = GPU time of stock vs variant on a shadow-like overdraw load.
#pragma once

namespace shvartest {

const char kVs[] =
    "struct I { float3 p : POSITION; float4 c : COLOR0; float fade : TEXCOORD0; float2 uv : TEXCOORD1; float ref : TEXCOORD2; };\n"
    "struct O { float4 c : COLOR0; float4 pos : SV_Position; float fade : TEXCOORD0; float2 uv : TEXCOORD1; float ref : TEXCOORD2; };\n"
    "O main(I i) { O o; o.c = i.c; o.pos = float4(i.p, 1); o.fade = i.fade; o.uv = i.uv; o.ref = i.ref; return o; }\n";
const char kPsNone[] = "void main() {}\n";  // no kill at all: the coverage ceiling

struct Vtx {
  float p[3], c[4], fade, uv[2], ref;
};

std::vector<uint8_t> Build(const char* src, const char* target) { return shcattest::Build(src, target); }

std::vector<uint8_t> ReadFile(const std::wstring& path) {
  std::vector<uint8_t> b;
  FILE* f = nullptr;
  if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return b;
  fseek(f, 0, SEEK_END);
  const long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (n > 0 && n < (1 << 24)) {
    b.resize(static_cast<size_t>(n));
    if (fread(b.data(), 1, b.size(), f) != b.size()) b.clear();
  }
  fclose(f);
  return b;
}

uint32_t Lcg(uint32_t& s) { return s = s * 1664525u + 1013904223u; }
float Rnd(uint32_t& s) { return static_cast<float>(Lcg(s) >> 8) / 16777216.0f; }

// A small scene: quads of random place, depth, uv scale (minified and anisotropic), fade (0 = no dither) and ref.
std::vector<Vtx> Scene(int quads, uint32_t seed, bool noDither, float area) {
  std::vector<Vtx> v;
  uint32_t s = seed;
  for (int q = 0; q < quads; ++q) {
    const float cx = Rnd(s) * 2 - 1, cy = Rnd(s) * 2 - 1, hw = area * (0.2f + Rnd(s)), hh = area * (0.2f + Rnd(s));
    const float z = Rnd(s);
    const float su = 0.5f + Rnd(s) * 24.0f, sv = su * (0.25f + Rnd(s) * 2.0f);
    const float fade = noDither ? 0.0f : (Rnd(s) < 0.2f ? 0.0f : Rnd(s));
    const float ref = 0.3f + Rnd(s) * 1.2f;
    const float px[4] = {cx - hw, cx + hw, cx + hw, cx - hw}, py[4] = {cy - hh, cy - hh, cy + hh, cy + hh};
    const float pu[4] = {0, su, su, 0}, pv[4] = {0, 0, sv, sv};
    const int idx[6] = {0, 1, 2, 0, 2, 3};
    for (int k : idx) v.push_back({{px[k], py[k], z}, {1, 1, 1, 1}, fade, {pu[k], pv[k]}, ref});
  }
  return v;
}

struct Rig {
  ID3D11Device* d = nullptr;
  ID3D11DeviceContext* c = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  ID3D11SamplerState* smp = nullptr;
  ID3D11DepthStencilState* dss = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  ID3D11Texture2D* depth = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11Texture2D* staging = nullptr;
  int w = 0, h = 0;
  bool ok = false;
  template <class T>
  static void Rel(T*& p) {
    if (p) p->Release();
    p = nullptr;
  }
  ~Rig() {
    Rel(staging), Rel(dsv), Rel(depth), Rel(rs), Rel(dss), Rel(smp), Rel(srv), Rel(il), Rel(vs);
    if (c) c->ClearState();
    Rel(c), Rel(d);
  }
  bool Init(D3D_DRIVER_TYPE type, int size, bool alwaysDepth) {
    w = h = size;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, type, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &d, nullptr, &c))) return false;
    const std::vector<uint8_t> vb = Build(kVs, "vs_5_0");
    if (vb.empty() || FAILED(d->CreateVertexShader(vb.data(), vb.size(), nullptr, &vs))) return false;
    const D3D11_INPUT_ELEMENT_DESC ie[5] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    if (FAILED(d->CreateInputLayout(ie, 5, vb.data(), vb.size(), &il))) return false;
    // 128x128 RGBA8, full mip chain, a different random alpha per texel and level
    const int ts = 128, levels = 8;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = td.Height = ts;
    td.MipLevels = levels;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<std::vector<uint32_t>> mips(levels);
    D3D11_SUBRESOURCE_DATA sd[levels] = {};
    uint32_t s = 12345;
    for (int m = 0; m < levels; ++m) {
      const int e = ts >> m;
      mips[m].resize(static_cast<size_t>(e) * e);
      for (auto& t : mips[m]) t = 0x00ffffffu | ((Lcg(s) >> 24) << 24);
      sd[m] = {mips[m].data(), static_cast<UINT>(e * 4), 0};
    }
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(d->CreateTexture2D(&td, sd, &tex))) return false;
    const HRESULT hv = d->CreateShaderResourceView(tex, nullptr, &srv);
    tex->Release();
    if (FAILED(hv)) return false;
    D3D11_SAMPLER_DESC sm = {};
    sm.Filter = D3D11_FILTER_ANISOTROPIC;
    sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sm.MaxAnisotropy = 16;
    sm.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sm.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(d->CreateSamplerState(&sm, &smp))) return false;
    D3D11_DEPTH_STENCIL_DESC ds = {};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ds.DepthFunc = alwaysDepth ? D3D11_COMPARISON_ALWAYS : D3D11_COMPARISON_LESS;
    if (FAILED(d->CreateDepthStencilState(&ds, &dss))) return false;
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    if (FAILED(d->CreateRasterizerState(&rd, &rs))) return false;
    D3D11_TEXTURE2D_DESC dd = {};
    dd.Width = w;
    dd.Height = h;
    dd.MipLevels = dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D32_FLOAT;
    dd.SampleDesc.Count = 1;
    dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(d->CreateTexture2D(&dd, nullptr, &depth)) || FAILED(d->CreateDepthStencilView(depth, nullptr, &dsv))) return false;
    dd.BindFlags = 0;
    dd.Usage = D3D11_USAGE_STAGING;
    dd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(d->CreateTexture2D(&dd, nullptr, &staging))) return false;
    ok = true;
    return true;
  }
  ID3D11Buffer* Vb(const std::vector<Vtx>& v) {
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = static_cast<UINT>(v.size() * sizeof(Vtx));
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA s = {v.data(), 0, 0};
    ID3D11Buffer* b = nullptr;
    return SUCCEEDED(d->CreateBuffer(&bd, &s, &b)) ? b : nullptr;
  }
  void Draw(ID3D11PixelShader* ps, ID3D11Buffer* vb, UINT n) {
    c->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
    c->OMSetRenderTargets(0, nullptr, dsv);
    c->OMSetDepthStencilState(dss, 0);
    D3D11_VIEWPORT vp = {0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
    c->RSSetViewports(1, &vp);
    c->RSSetState(rs);
    c->IASetInputLayout(il);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const UINT stride = sizeof(Vtx), off = 0;
    c->IASetVertexBuffers(0, 1, &vb, &stride, &off);
    c->VSSetShader(vs, nullptr, 0);
    c->PSSetShader(ps, nullptr, 0);
    c->PSSetShaderResources(0, 1, &srv);
    c->PSSetSamplers(15, 1, &smp);
    c->Draw(n, 0);
  }
  // Depth image after drawing the scene with ps; empty on failure.
  std::vector<uint8_t> Image(ID3D11PixelShader* ps, const std::vector<Vtx>& scene) {
    std::vector<uint8_t> out;
    ID3D11Buffer* vb = Vb(scene);
    if (!vb) return out;
    Draw(ps, vb, static_cast<UINT>(scene.size()));
    vb->Release();
    c->CopyResource(staging, depth);
    D3D11_MAPPED_SUBRESOURCE m = {};
    if (FAILED(c->Map(staging, 0, D3D11_MAP_READ, 0, &m))) return out;
    out.resize(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) memcpy(out.data() + static_cast<size_t>(y) * w * 4, static_cast<uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, static_cast<size_t>(w) * 4);
    c->Unmap(staging, 0);
    return out;
  }
  ID3D11PixelShader* Ps(const std::vector<uint8_t>& b) {
    ID3D11PixelShader* p = nullptr;
    return !b.empty() && SUCCEEDED(d->CreatePixelShader(b.data(), b.size(), nullptr, &p)) ? p : nullptr;
  }
};

int Written(const std::vector<uint8_t>& img) {
  int n = 0;
  for (size_t i = 0; i + 4 <= img.size(); i += 4) {
    float f;
    memcpy(&f, &img[i], 4);
    n += f < 1.0f;
  }
  return n;
}

std::vector<uint8_t> StockBlob() {
  wchar_t dir[MAX_PATH] = {};
  if (!GetEnvironmentVariableW(L"QV_SHCAT_STOCK_DIR", dir, MAX_PATH) || !dir[0]) return {};
  std::wstring p = dir;
  if (p.back() != L'\\' && p.back() != L'/') p += L'\\';
  return ReadFile(p + L"3bf4626a74fab0ec01f765f385062413.dxbc");
}

// Images of the stock order, the variant and (when present) DCS's blob over two scenes; both kills must fire.
void Compare(D3D_DRIVER_TYPE type, const char* where) {
  Rig r;
  if (!r.Init(type, 256, false)) {
    QvSkip("shader variants: no %s device\n", where);
    return;
  }
  ID3D11PixelShader* stock = r.Ps(Build(shvar::kForestShadowStockOrderSrc, "ps_4_1"));
  ID3D11PixelShader* var = r.Ps(Build(shvar::kForestShadowSrc, "ps_4_1"));
  ID3D11PixelShader* none = r.Ps(Build(kPsNone, "ps_4_1"));
  const std::vector<uint8_t> dcs = StockBlob();
  ID3D11PixelShader* dcsPs = r.Ps(dcs);
  bool same = stock && var && none, dcsSame = true;
  int wA = 0, wB = 0, wN = 0;
  for (uint32_t seed = 1; seed <= 4 && same; ++seed) {
    const std::vector<Vtx> sc = Scene(96, seed, false, 0.35f), nd = Scene(96, seed, true, 0.35f);
    const std::vector<uint8_t> a = r.Image(stock, sc), b = r.Image(var, sc);
    same = same && !a.empty() && a == b;
    if (dcsPs) dcsSame = dcsSame && r.Image(dcsPs, sc) == b;
    wA += Written(a);
    wB += Written(r.Image(var, nd));
    wN += Written(r.Image(none, sc));
    const std::vector<uint8_t> a2 = r.Image(stock, nd), b2 = r.Image(var, nd);
    same = same && a2 == b2;
    if (dcsPs) dcsSame = dcsSame && r.Image(dcsPs, nd) == b2;
  }
  printf("  shader variants (%s): pixels written: no kill %d, alpha kill only %d, alpha + dither %d%s\n", where, wN, wB, wA,
         dcsPs ? "; DCS's blob compared" : "; DCS's blob not on this machine (QV_SHCAT_STOCK_DIR)");
  char what[160];
  snprintf(what, sizeof(what), "shader variants (%s): forest shadow dither-first = stock order, depth bit-identical", where);
  Check(same, what);
  snprintf(what, sizeof(what), "shader variants (%s): both kills fire in the test scene (no kill > alpha only > both > 0)", where);
  Check(wN > wB && wB > wA && wA > 0, what);
  if (dcsPs) {
    snprintf(what, sizeof(what), "shader variants (%s): DCS's blob gives the variant's depth image bit for bit", where);
    Check(dcsSame, what);
  }
  for (ID3D11PixelShader* p : {stock, var, none, dcsPs})
    if (p) p->Release();
}

void Pure() {
  Check(shvar::Prepare() && shvar::g_ready.load() && shvar::g_var.size() > 0,
        "shader variants: the variant compiles here to the pinned code (d3dcompiler_47, ps_4_1, fnv and length)");
  const std::vector<uint8_t> so = Build(shvar::kForestShadowStockOrderSrc, "ps_4_1");
  Check(!so.empty() && !shvar::IsStock(shvar::kForestShadow, so.data(), so.size()) &&
            !shvar::IsStock(shvar::kForestShadow, shvar::g_var.data(), shvar::g_var.size()) &&
            !shvar::IsStock(shvar::kForestShadow, nullptr, 100),
        "shader variants: other bytes (our own builds, null) are not taken for DCS's program");
  const std::vector<uint8_t> dcs = StockBlob();
  if (dcs.empty()) {
    QvSkip("shader variants: DCS's blob check (QV_SHCAT_STOCK_DIR not set or without the blob)\n");
  } else {
    Check(shvar::IsStock(shvar::kForestShadow, dcs.data(), dcs.size()), "shader variants: DCS's blob recognised (id, fnv, length)");
    std::vector<uint8_t> bad = dcs;
    const uint8_t* p = nullptr;
    uint32_t len = 0;
    if (chainfast::ShexChunk(bad.data(), bad.size(), &p, &len) && len > 8)
      bad[static_cast<size_t>(p - bad.data()) + len / 2] ^= 1;  // one bit in the code chunk (container checksum kept)
    Check(!shvar::IsStock(shvar::kForestShadow, bad.data(), bad.size()), "shader variants: one bit changed -> not recognised");
  }
}

// QV_SHCAT_ONLY: the substitution through the shared creation record, on WARP, with our stock-order build as "DCS's".
void Substitution() {
  const std::vector<uint8_t> so = Build(shvar::kForestShadowStockOrderSrc, "ps_4_1");
  static shvar::Recipe rec = shvar::kForestShadow;
  memcpy(rec.stockId, so.data() + 4, 16);
  shvar::ShexPin(so.data(), so.size(), &rec.stockFnv, &rec.stockBytes);
  shvar::g_testRecipe = &rec;
  shvar::AtStart(0);
  Check(!eshd::g_createSubst.load(), "shader variants: mask 0 at start installs nothing");
  shvar::AtStart(1);
  ID3D11Device* d = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (!eshd::g_createSubst.load() ||
      FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &d, nullptr, nullptr))) {
    QvSkip("shader variants: no creation record or WARP device\n");
    shvar::Shutdown();
    shvar::g_testRecipe = nullptr;
    return;
  }
  auto make = [&](const std::vector<uint8_t>& b) {
    ID3D11PixelShader* p = nullptr;
    const bool ok = SUCCEEDED(d->CreatePixelShader(b.data(), b.size(), nullptr, &p)) && p;
    if (p) p->Release();
    return ok;
  };
  const uint64_t s0 = shvar::g_subs.load();
  const bool c1 = make(so);
  const uint64_t s1 = shvar::g_subs.load();
  const bool c2 = make(Build(shcattest::kSrcPs, "ps_5_0"));
  const uint64_t s2 = shvar::g_subs.load();
  shvar::Tick(0);  // kill switch / key 0: the next creation is DCS's own
  const bool c3 = make(so);
  const uint64_t s3 = shvar::g_subs.load(), kept = shvar::g_stockKept.load();
  shvar::Shutdown();
  const bool c4 = make(so);
  d->Release();
  Check(c1 && s1 == s0 + 1, "shader variants: DCS's program created -> built from the variant (one substitution)");
  Check(c2 && s2 == s1, "shader variants: any other pixel shader passes untouched");
  Check(c3 && s3 == s2 && kept >= 1, "shader variants: mask 0 (kill switch) -> the next creation is stock");
  Check(c4 && !eshd::g_createSubst.load() && shvar::g_subs.load() == s3, "shader variants: Shutdown -> no substitution");
  shvar::g_testRecipe = nullptr;
}

// QV_SHCAT_BENCH=1 (pending, quiet lock): GPU time per order on a full-screen shadow-like overdraw (depth ALWAYS, so
// every layer runs the shader), 2048x2048, 64 layers, fade on most layers. DCS's blob when present, else the stock order.
void Bench() {
  Rig r;
  if (!r.Init(D3D_DRIVER_TYPE_HARDWARE, 2048, true)) {
    QvSkip("shader variants bench: no hardware device\n");
    return;
  }
  const std::vector<uint8_t> dcs = StockBlob();
  ID3D11PixelShader* stock = r.Ps(dcs.empty() ? Build(shvar::kForestShadowStockOrderSrc, "ps_4_1") : dcs);
  ID3D11PixelShader* var = r.Ps(Build(shvar::kForestShadowSrc, "ps_4_1"));
  std::vector<Vtx> sc = Scene(64, 7, false, 4.0f);
  for (size_t i = 0; i < sc.size(); ++i) sc[i].fade = (i / 6) % 8 == 0 ? 0.0f : 0.5f + 0.4f * ((i / 6) % 3) / 2.0f;
  ID3D11Buffer* vb = r.Vb(sc);
  D3D11_QUERY_DESC qd = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
  ID3D11Query *dj = nullptr, *t0 = nullptr, *t1 = nullptr;
  r.d->CreateQuery(&qd, &dj);
  qd.Query = D3D11_QUERY_TIMESTAMP;
  r.d->CreateQuery(&qd, &t0);
  r.d->CreateQuery(&qd, &t1);
  auto time = [&](ID3D11PixelShader* ps) {
    r.c->Begin(dj);
    r.c->End(t0);
    for (int k = 0; k < 8; ++k) r.Draw(ps, vb, static_cast<UINT>(sc.size()));
    r.c->End(t1);
    r.c->End(dj);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT j = {};
    while (r.c->GetData(dj, &j, sizeof(j), 0) == S_FALSE) Sleep(0);
    UINT64 a = 0, b = 0;
    while (r.c->GetData(t0, &a, sizeof(a), 0) == S_FALSE) Sleep(0);
    while (r.c->GetData(t1, &b, sizeof(b), 0) == S_FALSE) Sleep(0);
    return j.Disjoint || !j.Frequency ? -1.0 : 1000.0 * static_cast<double>(b - a) / j.Frequency / 8.0;
  };
  std::vector<double> ts, tv;
  if (stock && var && vb && dj && t0 && t1) {
    for (int w = 0; w < 5; ++w) time(stock), time(var);  // warm up
    for (int rep = 0; rep < 40; ++rep) {
      ts.push_back(time(stock));
      tv.push_back(time(var));
    }
  }
  std::sort(ts.begin(), ts.end());
  std::sort(tv.begin(), tv.end());
  if (!ts.empty())
    printf("  shader variants bench (%s): median ms per pass, 2048^2 x 64 layers: stock order %.4f, dither-first %.4f\n",
           dcs.empty() ? "our stock-order build" : "DCS's blob", ts[ts.size() / 2], tv[tv.size() / 2]);
  Check(!ts.empty(), "shader variants bench: timed both orders on the GPU");
  for (IUnknown* p : std::initializer_list<IUnknown*>{stock, var, vb, dj, t0, t1})
    if (p) p->Release();
}

bool Env(const wchar_t* n) {
  wchar_t v[8] = {};
  return GetEnvironmentVariableW(n, v, 8) && v[0] == L'1';
}

void Run(bool hooks) {
  Pure();
  Compare(D3D_DRIVER_TYPE_WARP, "WARP");
  if (hooks) Substitution();
  if (Env(L"QV_SHCAT_HW")) Compare(D3D_DRIVER_TYPE_HARDWARE, "GPU");
  if (Env(L"QV_SHCAT_BENCH")) Bench();
}

}  // namespace shvartest
