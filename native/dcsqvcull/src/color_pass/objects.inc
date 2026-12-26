// Compilation and the D3D objects
// Part of color_pass.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Compilation (any thread; d3dcompiler_47 from System32 as fixation_depth.h)
// ---------------------------------------------------------------------------
// Update-robust F3: the identity check's vertex shader (a full-screen triangle with the tone map's VSO layout).
inline const char kIdVsHlsl[] = R"(
struct VSO {
  noperspective float4 pos : SV_POSITION0;
  noperspective float4 projPos : TEXCOORD0;
  noperspective float3 worldPos : TEXCOORD1;
};
VSO main(uint id : SV_VertexID) {
  float2 t = float2((id << 1) & 2, id & 2);
  VSO o;
  o.pos = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
  o.projPos = o.pos;
  o.worldPos = 0;
  return o;
}
)";
struct Blobs {
  std::vector<uint8_t> idVs;        // F3: the identity check's VS
  std::vector<uint8_t> psFx, prep;  // R51: the tone map with the VrFx block; the DoF prep CS
  std::vector<uint8_t> psFxStock;   // R57: psFx with vrfx::StockCb's values as constants (Mode 0 + effects)
  std::vector<uint8_t> ps, meterPeri, meterFocus, adapt;
  std::vector<uint8_t> glare[7];  // R50: down, half, blur, streak; the night low-pass; down at 8 and at 16 px a texel
  std::vector<uint8_t> psSym[3];  // R95: ps, psFx, psFxStock with QV_SYM (CompileSym; only while the export is wanted)
};
// R51: the tone-map source with the VrFx block at its marker (compiled with VRFX=1).
inline std::string PsFxSource() {
  std::string s(kPsHlsl);
  const std::string m = "// @VRFX_BLOCK@";
  const size_t k = s.find(m);
  if (k != std::string::npos) s.replace(k, m.size(), vrfx::PsBlock());
  return s;
}
inline bool CompileOne(pD3DCompile compile, const char* src, const char* target, const D3D_SHADER_MACRO* m,
                       std::vector<uint8_t>& out, std::string& err) {
  ID3DBlob *code = nullptr, *e = nullptr;
  const HRESULT hr = compile(src, strlen(src), "qv_color", m, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                             &code, &e);
  if (FAILED(hr) || !code) {
    err = e ? std::string(static_cast<const char*>(e->GetBufferPointer()), e->GetBufferSize()) : "D3DCompile failed";
    if (e) e->Release();
    if (code) code->Release();
    return false;
  }
  const uint8_t* p = static_cast<const uint8_t*>(code->GetBufferPointer());
  out.assign(p, p + code->GetBufferSize());
  code->Release();
  if (e) e->Release();
  return true;
}
inline bool CompileAll(Blobs& b, std::string& err) {
  wchar_t sys[MAX_PATH];
  GetSystemDirectoryW(sys, MAX_PATH);
  HMODULE m = LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str());
  const pD3DCompile compile = m ? reinterpret_cast<pD3DCompile>(GetProcAddress(m, "D3DCompile")) : nullptr;
  if (!compile) {
    err = "d3dcompiler_47.dll / D3DCompile not available";
    return false;
  }
  const D3D_SHADER_MACRO peri[] = {{"CENTER", "0"}, {"SLOT", "16"}, {nullptr, nullptr}};
  const D3D_SHADER_MACRO foc[] = {{"CENTER", "1"}, {"SLOT", "20"}, {nullptr, nullptr}};
  const D3D_SHADER_MACRO gk[4][2] = {{{"KERNEL", "0"}, {nullptr, nullptr}}, {{"KERNEL", "1"}, {nullptr, nullptr}},
                                     {{"KERNEL", "2"}, {nullptr, nullptr}}, {{"KERNEL", "3"}, {nullptr, nullptr}}};
  char low[32];
  snprintf(low, sizeof(low), "%.8f", cgrade::kLowSigmaTan);
  const D3D_SHADER_MACRO gLow[] = {{"KERNEL", "4"}, {"QV_LOW_SIGMA", low}, {nullptr, nullptr}};
  const D3D_SHADER_MACRO gWide2[] = {{"KERNEL", "0"}, {"QV_WIDE", "2"}, {nullptr, nullptr}};
  const D3D_SHADER_MACRO gWide4[] = {{"KERNEL", "0"}, {"QV_WIDE", "4"}, {nullptr, nullptr}};
  const D3D_SHADER_MACRO fx[] = {{"VRFX", "1"}, {nullptr, nullptr}};
  const D3D_SHADER_MACRO fxStock[] = {{"VRFX", "1"}, {"QV_STOCK", "1"}, {nullptr, nullptr}};
  const std::string psFx = PsFxSource(), prep = vrfx::PrepSource();
  return CompileOne(compile, kPsHlsl, "ps_5_0", nullptr, b.ps, err) &&
         CompileOne(compile, kIdVsHlsl, "vs_5_0", nullptr, b.idVs, err) &&
         CompileOne(compile, kMeterHlsl, "cs_5_0", peri, b.meterPeri, err) &&
         CompileOne(compile, kMeterHlsl, "cs_5_0", foc, b.meterFocus, err) &&
         CompileOne(compile, kAdaptHlsl, "cs_5_0", nullptr, b.adapt, err) &&
         CompileOne(compile, kGlareHlsl, "cs_5_0", gk[0], b.glare[0], err) &&
         CompileOne(compile, kGlareHlsl, "cs_5_0", gk[1], b.glare[1], err) &&
         CompileOne(compile, kGlareHlsl, "cs_5_0", gk[2], b.glare[2], err) &&
         CompileOne(compile, kGlareHlsl, "cs_5_0", gk[3], b.glare[3], err) &&
         CompileOne(compile, kGlareHlsl, "cs_5_0", gLow, b.glare[4], err) &&
         CompileOne(compile, kGlareHlsl, "cs_5_0", gWide2, b.glare[5], err) &&
         CompileOne(compile, kGlareHlsl, "cs_5_0", gWide4, b.glare[6], err) &&
         CompileOne(compile, psFx.c_str(), "ps_5_0", fx, b.psFx, err) &&
         CompileOne(compile, psFx.c_str(), "ps_5_0", fxStock, b.psFxStock, err) &&
         CompileOne(compile, prep.c_str(), "cs_5_0", nullptr, b.prep, err);
}
// R95: the symbology export's tone maps (QV_SYM: the second evaluation, the emission atlas UAV), [0] ps, [1] psFx,
// [2] psFxStock; test: QV_SYM_TEST too (C's bytes to u2: the tests' check of the identity, never in DCS).
inline bool CompileSym(Blobs& b, std::string& err, bool test = false) {
  wchar_t sys[MAX_PATH];
  GetSystemDirectoryW(sys, MAX_PATH);
  HMODULE m = LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str());
  const pD3DCompile compile = m ? reinterpret_cast<pD3DCompile>(GetProcAddress(m, "D3DCompile")) : nullptr;
  if (!compile) {
    err = "d3dcompiler_47.dll / D3DCompile not available";
    return false;
  }
  const char* t = test ? "1" : "0";
  const D3D_SHADER_MACRO base[] = {{"QV_SYM", "1"}, {"QV_SYM_TEST", t}, {nullptr, nullptr}};
  const D3D_SHADER_MACRO fx[] = {{"VRFX", "1"}, {"QV_SYM", "1"}, {"QV_SYM_TEST", t}, {nullptr, nullptr}};
  const D3D_SHADER_MACRO fxStock[] = {{"VRFX", "1"}, {"QV_STOCK", "1"}, {"QV_SYM", "1"}, {"QV_SYM_TEST", t},
                                      {nullptr, nullptr}};
  const std::string psFx = PsFxSource();
  return CompileOne(compile, kPsHlsl, "ps_5_0", base, b.psSym[0], err) &&
         CompileOne(compile, psFx.c_str(), "ps_5_0", fx, b.psSym[1], err) &&
         CompileOne(compile, psFx.c_str(), "ps_5_0", fxStock, b.psSym[2], err);
}

// ---------------------------------------------------------------------------
// D3D objects (created on any thread from the device; used on the render thread)
// ---------------------------------------------------------------------------
constexpr int kQSets = 4;
struct QSet {
  ID3D11Query* disjoint = nullptr;
  ID3D11Query* ts[8] = {};
  unsigned mask = 0;  // views with both stamps issued
  bool open = false, issued = false;
};
struct Objects {
  // Update-robust F3: the identity check (DCS's tone-map PS against our stock replica `ps` on a synthetic HDR image).
  static constexpr UINT kIdSize = 64;
  ID3D11VertexShader* idVs = nullptr;
  ID3D11RasterizerState* idRs = nullptr;
  ID3D11Texture2D* idTex = nullptr;
  ID3D11ShaderResourceView* idSrv = nullptr;
  ID3D11Texture2D* idRt[2] = {};
  ID3D11RenderTargetView* idRtv[2] = {};
  ID3D11Texture2D* idStage[2] = {};
  ID3D11Buffer* idCb = nullptr;  // the stock constants (vrfx::StockCb)
  bool idReady = false;
  bool CreateIdentity(ID3D11Device* d, const Blobs& b) {
    if (b.idVs.empty() || FAILED(d->CreateVertexShader(b.idVs.data(), b.idVs.size(), nullptr, &idVs))) return false;
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = D3D11_CULL_NONE, rd.DepthClipEnable = TRUE;
    if (FAILED(d->CreateRasterizerState(&rd, &idRs))) return false;
    const cgrade::ColorCb stock = vrfx::StockCb(1);
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(stock), bd.Usage = D3D11_USAGE_IMMUTABLE, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const D3D11_SUBRESOURCE_DATA sc{&stock, 0, 0};
    if (FAILED(d->CreateBuffer(&bd, &sc, &idCb))) return false;
    // The synthetic HDR image: luminance 1e-3 .. 1e3 (log) along x, hue and saturation along y, alpha 1.
    std::vector<uint16_t> px(static_cast<size_t>(kIdSize) * kIdSize * 4);
    auto half = [](float f) {
      uint32_t u;
      memcpy(&u, &f, 4);
      const uint32_t sign = (u >> 16) & 0x8000u;
      int e = static_cast<int>((u >> 23) & 0xff) - 127 + 15;
      uint32_t m = u & 0x7fffffu;
      if (e <= 0) return static_cast<uint16_t>(sign);
      if (e >= 31) return static_cast<uint16_t>(sign | 0x7bffu);
      return static_cast<uint16_t>(sign | (static_cast<uint32_t>(e) << 10) | (m >> 13));
    };
    for (UINT y = 0; y < kIdSize; ++y)
      for (UINT x = 0; x < kIdSize; ++x) {
        const float l = powf(10.0f, -3.0f + 6.0f * x / (kIdSize - 1));
        const float t = static_cast<float>(y) / (kIdSize - 1);
        const float rgb[3] = {l * (0.25f + 1.5f * t), l * (1.0f - 0.5f * t), l * (0.5f + 0.75f * (1.0f - t))};
        uint16_t* pq = &px[(static_cast<size_t>(y) * kIdSize + x) * 4];
        for (int k = 0; k < 3; ++k) pq[k] = half(rgb[k]);
        pq[3] = half(1.0f);
      }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = kIdSize, td.MipLevels = 1, td.ArraySize = 1, td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    td.SampleDesc.Count = 1, td.Usage = D3D11_USAGE_IMMUTABLE, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd{px.data(), kIdSize * 8, 0};
    if (FAILED(d->CreateTexture2D(&td, &sd, &idTex)) || FAILED(d->CreateShaderResourceView(idTex, nullptr, &idSrv)))
      return false;
    td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT, td.Usage = D3D11_USAGE_DEFAULT, td.BindFlags = D3D11_BIND_RENDER_TARGET;
    D3D11_TEXTURE2D_DESC sd2 = td;
    sd2.Usage = D3D11_USAGE_STAGING, sd2.BindFlags = 0, sd2.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (int k = 0; k < 2; ++k)
      if (FAILED(d->CreateTexture2D(&td, nullptr, &idRt[k])) || FAILED(d->CreateRenderTargetView(idRt[k], nullptr, &idRtv[k])) ||
          FAILED(d->CreateTexture2D(&sd2, nullptr, &idStage[k])))
        return false;
    return true;
  }
  void ReleaseIdentity() {
    auto rel = [](auto*& p) {
      if (p) p->Release();
      p = nullptr;
    };
    rel(idVs), rel(idRs), rel(idSrv), rel(idTex), rel(idCb);
    for (int k = 0; k < 2; ++k) rel(idRtv[k]), rel(idRt[k]), rel(idStage[k]);
    idReady = false;
  }
  ID3D11Device* dev = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11ComputeShader* meter[2] = {};
  ID3D11ComputeShader* adapt = nullptr;
  ID3D11Buffer* cb = nullptr;
  ID3D11Buffer* state = nullptr;
  ID3D11ShaderResourceView* stateSrv = nullptr;
  ID3D11UnorderedAccessView* stateUav = nullptr;
  ID3D11Buffer* stStage[2] = {};
  ID3D11Buffer* rsStage[2] = {};  // R81: the reset log's readback (state bytes 0..31 before the reset / at the snap)
  QSet q[kQSets];
  // R50: the glare / low-pass chain. Per eye: level 0 glare and low-pass, level 1 glare and streak, level 2 glare
  // (index kTx*); temporaries for the separable blur (shared by the eyes). SRV + UAV each.
  enum { kTxG0, kTxLow, kTxG1, kTxStreak, kTxG2, kTxPerEye };
  ID3D11Texture2D* tex[2][kTxPerEye] = {};
  ID3D11ShaderResourceView* texSrv[2][kTxPerEye] = {};
  ID3D11UnorderedAccessView* texUav[2][kTxPerEye] = {};
  ID3D11Texture2D* tmp[3] = {};
  ID3D11ShaderResourceView* tmpSrv[3] = {};
  ID3D11UnorderedAccessView* tmpUav[3] = {};
  ID3D11ComputeShader* glare[7] = {};
  ID3D11SamplerState* linClamp = nullptr;
  ID3D11Buffer* viewCb[5] = {};     // PS b12: uint view 0..4
  ID3D11Buffer* dispCb[2][8] = {};  // CS b2: (eye, level, dir) at [e][level * 2 + dir]; [e][6] down / streak
  static UINT LevelAlloc(int level) { return kGlareAlloc >> level; }
  double GlareMb() const {
    const int lvl[kTxPerEye] = {0, 0, 1, 1, 2};
    double mb = 0;
    for (int k = 0; k < kTxPerEye; ++k) mb += 2.0 * LevelAlloc(lvl[k]) * LevelAlloc(lvl[k]) * 8;
    for (int l = 0; l < 3; ++l) mb += 1.0 * LevelAlloc(l) * LevelAlloc(l) * 8;
    return mb / 1e6;
  }
  // The glare / low-pass textures (zero-filled).
  bool MakeGlareTextures() {
    auto mk = [&](UINT size, ID3D11Texture2D** tx, ID3D11ShaderResourceView** s, ID3D11UnorderedAccessView** u) {
      D3D11_TEXTURE2D_DESC td{};
      td.Width = td.Height = size, td.MipLevels = 1, td.ArraySize = 1, td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
      td.SampleDesc.Count = 1, td.Usage = D3D11_USAGE_DEFAULT;
      td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
      // zeros: a bilinear tap with weight 0 just outside the used part must never read a NaN
      const std::vector<uint8_t> zero(static_cast<size_t>(size) * size * 8, 0);
      D3D11_SUBRESOURCE_DATA zd{zero.data(), size * 8, 0};
      return SUCCEEDED(dev->CreateTexture2D(&td, &zd, tx)) && SUCCEEDED(dev->CreateShaderResourceView(*tx, nullptr, s)) &&
             SUCCEEDED(dev->CreateUnorderedAccessView(*tx, nullptr, u));
    };
    const int lvl[kTxPerEye] = {0, 0, 1, 1, 2};
    for (int e = 0; e < 2; ++e)
      for (int k = 0; k < kTxPerEye; ++k)
        if (!mk(LevelAlloc(lvl[k]), &tex[e][k], &texSrv[e][k], &texUav[e][k])) return false;
    for (int l = 0; l < 3; ++l)
      if (!mk(LevelAlloc(l), &tmp[l], &tmpSrv[l], &tmpUav[l])) return false;
    return true;
  }
  // C3: the textures on the first glare / low-pass run (render thread, RunGlare); a
  // failure is latched until the objects are made again (that eye's chain does not run: no glare).
  bool glareTexFailed = false;
  bool EnsureGlareTextures() {
    if (tex[0][0]) return true;
    if (glareTexFailed || !dev) return false;
    if (MakeGlareTextures()) return true;
    ReleaseGlareTextures();
    glareTexFailed = true;
    return false;
  }
  void ReleaseGlareTextures() {
    auto rel = [](auto*& p) {
      if (p) p->Release();
      p = nullptr;
    };
    for (int e = 0; e < 2; ++e)
      for (int k = 0; k < kTxPerEye; ++k) rel(texUav[e][k]), rel(texSrv[e][k]), rel(tex[e][k]);
    for (int l = 0; l < 3; ++l) rel(tmpUav[l]), rel(tmpSrv[l]), rel(tmp[l]);
  }
  // R51 VrFx: the tone map with the effects, the DoF prep, the per-view constants; the prep targets are sized on the
  // render thread for the largest view seen (EnsureFxTargets).
  ID3D11PixelShader* psFx = nullptr;
  ID3D11PixelShader* psFxStock = nullptr;  // R57: Mode 0 + effects
  ID3D11PixelShader* psSym[3] = {};  // R95: ps / psFx / psFxStock with QV_SYM (made by Tick; g_symPsReady)
  ID3D11ComputeShader* prep = nullptr;
  ID3D11Buffer* fxCb = nullptr;
  ID3D11Texture2D* prepTex = nullptr;
  ID3D11UnorderedAccessView* prepUav = nullptr;
  ID3D11ShaderResourceView* prepSrv = nullptr;
  ID3D11Texture2D* tileTex = nullptr;
  ID3D11UnorderedAccessView* tileUav = nullptr;
  ID3D11ShaderResourceView* tileSrv = nullptr;
  UINT prepW = 0, prepH = 0, tileW = 0, tileH = 0;
  bool fxTargetsFailed = false;
  bool EnsureFxTargets(UINT hw, UINT hh, UINT tw, UINT th) {
    if (prepTex && hw <= prepW && hh <= prepH && tw <= tileW && th <= tileH) return true;
    if (fxTargetsFailed || !dev) return false;
    // R58: grow only, per dimension. Sized to the requesting view alone, a periphery taller and a focus wider than
    // the other recreated all four targets twice per frame on the render thread (the PS and the prep use the view's
    // own halfW/H and tilesX/Y, so a larger target is fine).
    if (prepTex) hw = std::max(hw, prepW), hh = std::max(hh, prepH), tw = std::max(tw, tileW), th = std::max(th, tileH);
    ReleaseFxTargets();
    D3D11_TEXTURE2D_DESC d{};
    d.Width = hw, d.Height = hh, d.MipLevels = 1, d.ArraySize = 1, d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    d.SampleDesc.Count = 1, d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    D3D11_TEXTURE2D_DESC t = d;
    t.Width = tw, t.Height = th, t.Format = DXGI_FORMAT_R32_FLOAT;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &prepTex)) || FAILED(dev->CreateUnorderedAccessView(prepTex, nullptr, &prepUav)) ||
        FAILED(dev->CreateShaderResourceView(prepTex, nullptr, &prepSrv)) || FAILED(dev->CreateTexture2D(&t, nullptr, &tileTex)) ||
        FAILED(dev->CreateUnorderedAccessView(tileTex, nullptr, &tileUav)) ||
        FAILED(dev->CreateShaderResourceView(tileTex, nullptr, &tileSrv))) {
      ReleaseFxTargets();
      fxTargetsFailed = true;
      return false;
    }
    prepW = hw, prepH = hh, tileW = tw, tileH = th;
    return true;
  }
  void ReleaseFxTargets() {
    auto rel = [](auto*& p) {
      if (p) p->Release();
      p = nullptr;
    };
    rel(prepSrv), rel(prepUav), rel(prepTex), rel(tileSrv), rel(tileUav), rel(tileTex);
    prepW = prepH = tileW = tileH = 0;
  }
  bool Create(ID3D11Device* d, const Blobs& b, std::string& err) {
    Release();
    d->AddRef();
    dev = d;
    auto fail = [&](const char* what) {
      err = what;
      Release();
      return false;
    };
    if (FAILED(d->CreatePixelShader(b.ps.data(), b.ps.size(), nullptr, &ps))) return fail("pixel shader");
    idReady = CreateIdentity(d, b);  // F3: without it Mode 0 never replaces DCS's tone map (the identity is unproven)
    if (!idReady) ReleaseIdentity();
    if (FAILED(d->CreateComputeShader(b.meterPeri.data(), b.meterPeri.size(), nullptr, &meter[0])) ||
        FAILED(d->CreateComputeShader(b.meterFocus.data(), b.meterFocus.size(), nullptr, &meter[1])) ||
        FAILED(d->CreateComputeShader(b.adapt.data(), b.adapt.size(), nullptr, &adapt)))
      return fail("compute shaders");
    D3D11_BUFFER_DESC cd{};
    cd.ByteWidth = sizeof(cgrade::ColorCb);
    cd.Usage = D3D11_USAGE_DYNAMIC;
    cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(d->CreateBuffer(&cd, nullptr, &cb))) return fail("constant buffer");
    D3D11_BUFFER_DESC sd{};
    sd.ByteWidth = kStateBytes;
    sd.Usage = D3D11_USAGE_DEFAULT;
    sd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    sd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    const uint8_t zero[kStateBytes] = {};
    D3D11_SUBRESOURCE_DATA init{zero, 0, 0};
    if (FAILED(d->CreateBuffer(&sd, &init, &state))) return fail("state buffer");
    D3D11_SHADER_RESOURCE_VIEW_DESC rv{};
    rv.Format = DXGI_FORMAT_R32_TYPELESS;
    rv.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    rv.BufferEx.NumElements = kStateBytes / 4;
    rv.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    if (FAILED(d->CreateShaderResourceView(state, &rv, &stateSrv))) return fail("state SRV");
    D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};
    uv.Format = DXGI_FORMAT_R32_TYPELESS;
    uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    uv.Buffer.NumElements = kStateBytes / 4;
    uv.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    if (FAILED(d->CreateUnorderedAccessView(state, &uv, &stateUav))) return fail("state UAV");
    D3D11_BUFFER_DESC rd{};
    rd.ByteWidth = kStateBytes;
    rd.Usage = D3D11_USAGE_STAGING;
    rd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (auto& s : stStage)
      if (FAILED(d->CreateBuffer(&rd, nullptr, &s))) return fail("state readback");
    rd.ByteWidth = kRsBytes;
    for (auto& s : rsStage)
      if (FAILED(d->CreateBuffer(&rd, nullptr, &s))) return fail("reset readback");
    if (FAILED(d->CreatePixelShader(b.psFx.data(), b.psFx.size(), nullptr, &psFx)) ||
        FAILED(d->CreatePixelShader(b.psFxStock.data(), b.psFxStock.size(), nullptr, &psFxStock)) ||
        FAILED(d->CreateComputeShader(b.prep.data(), b.prep.size(), nullptr, &prep)))
      return fail("VrFx shaders");
    D3D11_BUFFER_DESC fd{};
    fd.ByteWidth = sizeof(vrfx::FxCb);
    fd.Usage = D3D11_USAGE_DYNAMIC;
    fd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    fd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(d->CreateBuffer(&fd, nullptr, &fxCb))) return fail("VrFx constant buffer");
    for (QSet& s : q) {
      D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
      if (FAILED(d->CreateQuery(&qd, &s.disjoint))) return fail("queries");
      qd.Query = D3D11_QUERY_TIMESTAMP;
      for (auto& t : s.ts)
        if (FAILED(d->CreateQuery(&qd, &t))) return fail("queries");
    }
    // R50 glare / night-vision objects: the shaders here; the textures (about 21 MB of VRAM) on first use
    // of Glare or NightVisionBlur (EnsureGlareTextures, render thread)
    for (int k = 0; k < 7; ++k)
      if (FAILED(d->CreateComputeShader(b.glare[k].data(), b.glare[k].size(), nullptr, &glare[k])))
        return fail("glare compute shaders");
    D3D11_SAMPLER_DESC sm{};
    sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sm.MaxLOD = D3D11_FLOAT32_MAX;
    sm.ComparisonFunc = D3D11_COMPARISON_NEVER;
    if (FAILED(d->CreateSamplerState(&sm, &linClamp))) return fail("glare sampler");
    auto icb = [&](UINT a, UINT b2, UINT c2, ID3D11Buffer** out) {
      const UINT v[4] = {a, b2, c2, 0};
      D3D11_BUFFER_DESC bd{};
      bd.ByteWidth = 16, bd.Usage = D3D11_USAGE_IMMUTABLE, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      D3D11_SUBRESOURCE_DATA sd2{v, 0, 0};
      return SUCCEEDED(d->CreateBuffer(&bd, &sd2, out));
    };
    for (UINT v = 0; v < 5; ++v)
      if (!icb(v, 0, 0, &viewCb[v])) return fail("view constants");
    for (UINT e = 0; e < 2; ++e)
      for (UINT k = 0; k < 8; ++k)
        if (!icb(e, k < 6 ? k / 2 : 1, k < 6 ? k % 2 : 0, &dispCb[e][k])) return fail("dispatch constants");
    return true;
  }
  void Release() {
    auto rel = [](auto*& p) {
      if (p) p->Release();
      p = nullptr;
    };
    ReleaseIdentity();
    rel(ps), rel(meter[0]), rel(meter[1]), rel(adapt), rel(cb), rel(stateSrv), rel(stateUav), rel(state);
    rel(stStage[0]), rel(stStage[1]), rel(rsStage[0]), rel(rsStage[1]);
    ReleaseFxTargets();
    rel(psFx), rel(psFxStock), rel(prep), rel(fxCb);
    for (auto*& p : psSym) rel(p);  // R95
    fxTargetsFailed = false;
    glareTexFailed = false;
    for (QSet& s : q) {
      rel(s.disjoint);
      for (auto& t : s.ts) rel(t);
      s = QSet{};
    }
    for (int e = 0; e < 2; ++e)
      for (int k = 0; k < kTxPerEye; ++k) rel(texUav[e][k]), rel(texSrv[e][k]), rel(tex[e][k]);
    for (int l = 0; l < 3; ++l) rel(tmpUav[l]), rel(tmpSrv[l]), rel(tmp[l]);
    for (auto& g : glare) rel(g);
    rel(linClamp);
    for (auto& v : viewCb) rel(v);
    for (auto& r : dispCb)
      for (auto& v : r) rel(v);
    rel(dev);
  }
};
