// The device's objects and the depth SRV cache
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Render thread
// ---------------------------------------------------------------------------

namespace cmask {  // R65 cockpit_mask.h (included after RunCs)
void DropPending();
}
void ReleaseOverlayMaskCs();  // far depth 5f (defined after FarPostOverlay's helpers)
void ReleaseRun(Run& r) {
  if (r.dsv) r.dsv->Release();
  if (r.cb) r.cb->Release();
  r = Run{};
}

void ReleaseD3D() {
  State& s = g_s;
  for (int i = 0; i < 4; ++i) {  // R51
    if (g_fxRunValid[i]) ReleaseRun(g_fxRun[i]);
    g_fxRunValid[i] = false;
    cpass::g_fxView[i] = cpass::FxViewIn{};
  }
  // Far depth: the layer's references first (every generation pushed), then
  // our copies (before the device reference goes).
  fdexport::ReleaseAll();
  ReleaseOverlayMaskCs();  // 5f
  cmask::DropPending();  // R65: DCS's targets held for the mask (its own objects: cmask::Uninstall / EnsureBase)
  ReleaseRun(s.farPending);
  ReleaseRun(s.run);
  ReleaseRun(s.pending);
  ReleaseRun(s.gridPending);
  for (Slot& sl : s.gridRing) {
    if (sl.staging) sl.staging->Release();
    if (sl.ts0) sl.ts0->Release();
    if (sl.ts1) sl.ts1->Release();
    if (sl.dj) sl.dj->Release();
    sl = Slot{};
  }
  for (auto*& c : s.gridCs) {
    if (c) c->Release();
    c = nullptr;
  }
  if (s.gridUav) s.gridUav->Release();
  if (s.gridOut) s.gridOut->Release();
  if (s.gridParams) s.gridParams->Release();
  for (Slot& sl : s.ring) {
    if (sl.staging) sl.staging->Release();
    if (sl.ts0) sl.ts0->Release();
    if (sl.ts1) sl.ts1->Release();
    if (sl.dj) sl.dj->Release();
    sl = Slot{};
  }
  s.head = s.count = 0;
  for (SrvEntry& e : s.srv) {
    if (e.srv) e.srv->Release();
    if (e.stencil) e.stencil->Release();
    e = SrvEntry{};
  }
  for (auto*& c : s.cs) {
    if (c) c->Release();
    c = nullptr;
  }
  if (s.uav) s.uav->Release();
  if (s.out) s.out->Release();
  if (s.params) s.params->Release();
  if (s.ctx1) s.ctx1->Release();
  if (s.ctx) s.ctx->Release();
  if (s.dev) s.dev->Release();
  s = State{};
}

bool EnsureDevice(ID3D11Device* dev) {
  State& s = g_s;
  if (s.dev == dev) return s.out != nullptr;
  if (s.dev) {
    Log("fixation depth: device changed, resources recreated");
    ReleaseD3D();
  }
  if (!g_blobsReady.load()) return false;
  dev->AddRef();
  s.dev = dev;
  dev->GetImmediateContext(&s.ctx);
  s.ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&s.ctx1));
  NoteContextTable(s.ctx);  // #61: a wrapper's table is foreign (ForeignTableHooks)
  for (int v = 0; v < 4; ++v)
    if (FAILED(dev->CreateComputeShader(g_blob[v].data(), g_blob[v].size(), nullptr, &s.cs[v]))) return false;
  D3D11_BUFFER_DESC pd{};
  pd.ByteWidth = 256;  // 16 constants: a whole *SetConstantBuffers1 range
  pd.Usage = D3D11_USAGE_DYNAMIC;
  pd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  pd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  if (FAILED(dev->CreateBuffer(&pd, nullptr, &s.params))) return false;
  const UINT bytes = (kHeader + 2 * kMaxG * kMaxG) * 4;  // depth, then stencil
  D3D11_BUFFER_DESC od{};
  od.ByteWidth = bytes;
  od.Usage = D3D11_USAGE_DEFAULT;
  od.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  if (FAILED(dev->CreateBuffer(&od, nullptr, &s.out))) return false;
  D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
  ud.Format = DXGI_FORMAT_R32_FLOAT;
  ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
  ud.Buffer.NumElements = kHeader + 2 * kMaxG * kMaxG;
  if (FAILED(dev->CreateUnorderedAccessView(s.out, &ud, &s.uav))) return false;
  for (Slot& sl : s.ring) {
    D3D11_BUFFER_DESC sd{};
    sd.ByteWidth = bytes;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(dev->CreateBuffer(&sd, nullptr, &sl.staging))) return false;
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP, 0};
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    dev->CreateQuery(&q, &sl.ts0);
    dev->CreateQuery(&q, &sl.ts1);
    dev->CreateQuery(&qd, &sl.dj);
  }
  for (int v = 0; v < 4; ++v)
    if (FAILED(dev->CreateComputeShader(g_gridBlob[v].data(), g_gridBlob[v].size(), nullptr, &s.gridCs[v])))
      return false;
  if (FAILED(dev->CreateBuffer(&pd, nullptr, &s.gridParams))) return false;
  D3D11_BUFFER_DESC gd{};
  gd.ByteWidth = kGridWords * 4;
  gd.Usage = D3D11_USAGE_DEFAULT;
  gd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  gd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
  if (FAILED(dev->CreateBuffer(&gd, nullptr, &s.gridOut))) return false;
  D3D11_UNORDERED_ACCESS_VIEW_DESC gu{};
  gu.Format = DXGI_FORMAT_R32_TYPELESS;
  gu.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
  gu.Buffer.NumElements = kGridWords;
  gu.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
  if (FAILED(dev->CreateUnorderedAccessView(s.gridOut, &gu, &s.gridUav))) return false;
  for (Slot& sl : s.gridRing) {
    D3D11_BUFFER_DESC sd{};
    sd.ByteWidth = kGridWords * 4;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(dev->CreateBuffer(&sd, nullptr, &sl.staging))) return false;
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP, 0};
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    dev->CreateQuery(&q, &sl.ts0);
    dev->CreateQuery(&q, &sl.ts1);
    dev->CreateQuery(&qd, &sl.dj);
  }
  return true;
}

const SrvEntry* FindSrv(const Run& r) {
  State& s = g_s;
  SrvEntry* freeE = nullptr;
  SrvEntry* oldest = &s.srv[0];
  for (SrvEntry& e : s.srv) {
    if (e.srv && e.tex == r.tex && e.slice == r.slice && e.variant == r.variant) {
      e.lastFrame = s.frame;
      return &e;
    }
    if (!e.srv && !freeE) freeE = &e;
    if (e.lastFrame < oldest->lastFrame) oldest = &e;
  }
  const DXGI_FORMAT f = SrvFormat(r.texFmt);
  if (f == DXGI_FORMAT_UNKNOWN) return nullptr;
  D3D11_SHADER_RESOURCE_VIEW_DESC d{};
  d.Format = f;
  switch (r.variant) {
    case 0:
      d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
      d.Texture2D.MipLevels = 1;
      break;
    case 1:
      d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
      d.Texture2DArray.MipLevels = 1;
      d.Texture2DArray.FirstArraySlice = r.slice;
      d.Texture2DArray.ArraySize = 1;
      break;
    case 2:
      d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
      break;
    default:
      d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY;
      d.Texture2DMSArray.FirstArraySlice = r.slice;
      d.Texture2DMSArray.ArraySize = 1;
      break;
  }
  ID3D11ShaderResourceView* srv = nullptr;
  if (FAILED(s.dev->CreateShaderResourceView(r.tex, &d, &srv)) || !srv) return nullptr;
  ID3D11ShaderResourceView* st = nullptr;
  d.Format = StencilSrvFormat(r.texFmt);
  if (d.Format != DXGI_FORMAT_UNKNOWN && FAILED(s.dev->CreateShaderResourceView(r.tex, &d, &st))) st = nullptr;
  SrvEntry* e = freeE ? freeE : oldest;
  if (e->srv) e->srv->Release();
  if (e->stencil) e->stencil->Release();
  *e = SrvEntry{r.tex, r.slice, r.variant, srv, st, s.frame};
  return e;
}

// Drops SRVs (and so DCS's old textures) unused for a while.
void EvictSrvs() {
  State& s = g_s;
  for (SrvEntry& e : s.srv)
    if (e.srv && s.frame - e.lastFrame > 120) {
      e.srv->Release();
      if (e.stencil) e.stencil->Release();
      e = SrvEntry{};
    }
}
