// Phase 2: lighting split at the cockpit's stencil
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Phase 2: stencil-split lighting (render thread, inside GBufferLightingPass)
// ---------------------------------------------------------------------------

struct LightRes {
  ID3D11Resource* tex = nullptr;          // identity (held by dsv)
  ID3D11DepthStencilView* dsv = nullptr;  // read-only depth and stencil
  // ne / eq were derived from this description of DCS's bound state (compared by value: a released state whose
  // address is reused by another one cannot hand its derived states over).
  D3D11_DEPTH_STENCIL_DESC srcDesc{};
  bool haveSrc = false;
  ID3D11DepthStencilState* ne = nullptr;
  ID3D11DepthStencilState* eq = nullptr;
  ID3D11Buffer* cb = nullptr;  // private b7 (same size as DCS's)
  UINT cbSize = 0;
};
LightRes g_light[4];

void ReleaseLight() {
  for (LightRes& l : g_light) {
    if (l.dsv) l.dsv->Release();
    if (l.ne) l.ne->Release();
    if (l.eq) l.eq->Release();
    if (l.cb) l.cb->Release();
    l = LightRes{};
  }
}

// GBufferLightingPass begins: true when the draw entries (and uploads) should be armed.
// Only for a view whose G-buffer moved with Dw != 0 in this frame: the split
// uses that view's Dw / Dp (the same h), nothing else.
bool LightBegin(void* pass) {
  if (!WantUploads() || !g_f.lighting || g_f.observe || t_cls != kClsNone) return false;
  const int t = g_s.hmdOrd;
  if (t < 0 || t > 3 || g_f.off || !g_f.v[t].patched || g_f.v[t].failed || !NonZero(g_f.v[t].dw)) return false;
  if (!g_f.v[t].depthTex) {
    g_st.lightNoDepth++;
    g_f.v[t].lightWhy = kLwNoDepth;
    return false;
  }
  t_cls = kClsLight;
  t_view = t;
  t_pass = pass;
  t_lightDraws = t_lightSplits = 0;
  t_lightUploads = t_lightFwdN = 0;
  t_lightBusy = false;
  for (LightCopy& l : g_lightCopy) l.valid = false;
  g_st.lightArms++;
  return true;
}
bool LightOwns(void* pass) { return t_cls == kClsLight && t_pass == pass; }
void LightClose() {
  t_cls = kClsNone;
  t_view = -1;
  t_pass = nullptr;
  t_lightDraws = t_lightSplits = 0;
  t_lightUploads = t_lightFwdN = 0;
  t_lightBusy = false;
}
// The in-pass arm (OM / viewport / upload and draw entries) was not obtained.
void LightArmFailed() {
  if (t_cls == kClsLight && t_view >= 0 && t_view <= 3) g_f.v[t_view].lightWhy = kLwArmFail;
  g_st.lightArmFail++;
  LightClose();
}
// A draw of the open lighting arm reached the draw hooks (before it is split or forwarded).
void LightDrawSeen() {
  if (t_cls != kClsLight) return;
  ++t_lightDraws;
}
// Every cPerView upload of the open lighting arm went to the GPU at the true eye: whatever DCS draws with it
// (seen or not, split or not) lights the cockpit pixels from the camera the G-buffer was drawn with.
inline bool LightB7True() { return t_lightUploads > 0 && t_lightFwdN == t_lightUploads; }

DXGI_FORMAT DsvFormatOf(DXGI_FORMAT tex) {
  switch (tex) {
    case DXGI_FORMAT_R24G8_TYPELESS:
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
      return DXGI_FORMAT_D24_UNORM_S8_UINT;
    case DXGI_FORMAT_R32G8X24_TYPELESS:
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
      return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    default:
      return DXGI_FORMAT_UNKNOWN;  // no stencil plane
  }
}

// DCS's pipeline state SplitDraw reads and changes, with the references it
// took (plain data: fixation_depth.h's SEH handler puts it back after a fault).
struct SplitCap {
  ID3D11DeviceContext* c = nullptr;
  ID3D11RenderTargetView* rtv[8] = {};
  UINT nrtv = 0;
  ID3D11DepthStencilView* dsv0 = nullptr;
  ID3D11DepthStencilState* dss0 = nullptr;
  UINT ref0 = 0;
  ID3D11Buffer* b7 = nullptr;  // PS b7
  UINT first = 0, num = 0;
  ID3D11Buffer* vs7 = nullptr;  // VS b7
  UINT vsFirst = 0, vsNum = 0;
  bool active = false;  // state changed: to be put back
  int cls = kClsNone;   // t_cls while SplitDraw runs
  int draws = 0;        // draws issued
};
inline bool CbOffsets(UINT first, UINT num) { return !(first == 0 && (num == 4096 || num == 0)); }
// Puts DCS's state back exactly (when changed) and releases the references. Idempotent.
void FinishSplit(SplitCap& k) {
  State& s = g_s;
  if (k.active && k.c && s.ctx1) {
    if (CbOffsets(k.first, k.num))
      s.ctx1->PSSetConstantBuffers1(7, 1, &k.b7, &k.first, &k.num);
    else
      k.c->PSSetConstantBuffers(7, 1, &k.b7);
    if (k.vs7 && k.vs7 == k.b7) {
      if (CbOffsets(k.vsFirst, k.vsNum))
        s.ctx1->VSSetConstantBuffers1(7, 1, &k.vs7, &k.vsFirst, &k.vsNum);
      else
        k.c->VSSetConstantBuffers(7, 1, &k.vs7);
    }
    k.c->OMSetRenderTargetsAndUnorderedAccessViews(k.nrtv, k.rtv, k.dsv0, k.nrtv, D3D11_KEEP_UNORDERED_ACCESS_VIEWS,
                                                  nullptr, nullptr);
    k.c->OMSetDepthStencilState(k.dss0, k.ref0);
    t_cls = k.cls;
  }
  k.active = false;
  t_lightBusy = false;
  for (ID3D11RenderTargetView*& r : k.rtv)
    if (r) r->Release(), r = nullptr;
  if (k.dsv0) k.dsv0->Release(), k.dsv0 = nullptr;
  if (k.dss0) k.dss0->Release(), k.dss0 = nullptr;
  if (k.b7) k.b7->Release(), k.b7 = nullptr;
  if (k.vs7) k.vs7->Release(), k.vs7 = nullptr;
}

// The split of one draw. drawFn issues DCS's draw on the context. True when
// the draw was issued here (twice); false: the caller issues it once as DCS's.
// The lighting pass's cPerView normally reached the GPU at the true eye
// (OnUploadImpl): draw 1 (world pixels, stencil NOT_EQUAL) binds a private b7
// with DCS's own bytes, draw 2 (cockpit pixels, EQUAL) DCS's bound one. When
// it did not (no restore entry), the other way round: draw 1 with DCS's b7,
// draw 2 with a private b7 patched with the view's Dw / Dp. `cap` holds what
// was changed until FinishSplit puts it back (also after a fault: the caller's
// handler calls it).
template <class DrawFn>
bool SplitDraw(ID3D11DeviceContext* c, UINT count, UINT start, DrawFn drawFn, SplitCap* cap = nullptr) {
  SplitCap own;  // callers without a fault handler of their own (tests)
  if (!cap) cap = &own;
  State& s = g_s;
  const int t = t_view;
  // Callers hold g_busy (Stop releases g_light only after draining it).
  if (!Active() || t_cls != kClsLight || t < 0 || t > 3 || c != s.ctx || !s.ctx1 || !s.dev) return false;
  ViewFrame& vf = g_f.v[t];
  SplitCap& k = *cap;
  k.c = c;
  k.cls = t_cls;
  auto refused = [&] {
    FinishSplit(k);
    g_st.lightSkip++;
    vf.lightWhy = kLwUnsplit;
    return false;
  };
  if (!(count == 3 || count == 4) || start != 0) return refused();
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  c->IAGetPrimitiveTopology(&topo);
  // PS b7 a known cPerView, its lighting-pass bytes captured.
  s.ctx1->PSGetConstantBuffers1(7, 1, &k.b7, &k.first, &k.num);
  if (!k.b7) return refused();
  ID3D11Resource* b7r = k.b7;
  // The struct the lighting shader reads: b7's own offset (*SetConstantBuffers1).
  const bool psOffB = CbOffsets(k.first, k.num);
  const UINT psBase = psOffB ? k.first * 16 : 0;
  Known* kn = (!psOffB || k.num * 16 >= kCbBytes) ? FindKnown(b7r, psBase) : nullptr;
  const LightCopy* lc = nullptr;
  for (const LightCopy& l : g_lightCopy)
    if (l.valid && l.res == b7r && l.base == psBase) lc = &l;
  if (!kn || !lc) {
    g_st.lightNoCopy++;
    return refused();
  }
  // The depth texture: single-sample, with a stencil plane; RTV 0 of its size.
  ID3D11Texture2D* dt = nullptr;
  D3D11_TEXTURE2D_DESC td{};
  if (FAILED(vf.depthTex->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&dt))) || !dt)
    return refused();
  dt->GetDesc(&td);
  dt->Release();
  c->OMGetRenderTargets(8, k.rtv, &k.dsv0);
  for (UINT i = 0; i < 8; ++i)
    if (k.rtv[i]) k.nrtv = i + 1;
  if (!(td.SampleDesc.Count == 1 && DsvFormatOf(td.Format) != DXGI_FORMAT_UNKNOWN && k.rtv[0] && td.ArraySize == 1))
    return refused();
  {
    ID3D11Resource* rr = nullptr;
    k.rtv[0]->GetResource(&rr);
    ID3D11Texture2D* rt = nullptr;
    bool ok = false;
    if (rr && SUCCEEDED(rr->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&rt))) && rt) {
      D3D11_TEXTURE2D_DESC rd{};
      rt->GetDesc(&rd);
      rt->Release();
      ok = rd.Width == td.Width && rd.Height == td.Height && rd.SampleDesc.Count == 1;
    }
    if (rr) rr->Release();
    if (!ok) return refused();
  }
  // A PS SRV views the view's depth texture (the lighting reads the G-buffer depth).
  {
    ID3D11ShaderResourceView* srv[16] = {};
    c->PSGetShaderResources(0, 16, srv);
    bool reads = false;
    for (ID3D11ShaderResourceView* v : srv) {
      if (!v) continue;
      ID3D11Resource* r = nullptr;
      v->GetResource(&r);
      if (r == vf.depthTex) reads = true;
      if (r) r->Release();
      v->Release();
    }
    if (!reads) return refused();
  }
  // The bound depth-stencil state: no stencil use, no depth write; a depth
  // test only against this very depth texture.
  c->OMGetDepthStencilState(&k.dss0, &k.ref0);
  D3D11_DEPTH_STENCIL_DESC dd{};
  if (k.dss0)
    k.dss0->GetDesc(&dd);
  else
    dd = CD3D11_DEPTH_STENCIL_DESC(D3D11_DEFAULT);
  if (dd.StencilEnable || (dd.DepthEnable && dd.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ZERO)) return refused();
  if (dd.DepthEnable) {
    ID3D11Resource* dr = nullptr;
    if (k.dsv0) k.dsv0->GetResource(&dr);
    const bool same = dr == vf.depthTex;
    if (dr) dr->Release();
    if (!same) return refused();
  }
  LightRes& L = g_light[t];
  if (L.tex != vf.depthTex || !L.dsv) {
    if (L.dsv) L.dsv->Release();
    L.dsv = nullptr;
    D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
    vd.Format = DsvFormatOf(td.Format);
    vd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    vd.Flags = D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL;
    const bool ok = SUCCEEDED(s.dev->CreateDepthStencilView(vf.depthTex, &vd, &L.dsv)) && L.dsv;
    L.tex = ok ? vf.depthTex : nullptr;
    if (!ok) return refused();
  }
  if (!L.ne || !L.eq || !L.haveSrc || memcmp(&L.srcDesc, &dd, sizeof(dd)) != 0) {
    if (L.ne) L.ne->Release();
    if (L.eq) L.eq->Release();
    L.ne = L.eq = nullptr;
    L.haveSrc = false;
    D3D11_DEPTH_STENCIL_DESC d = dd;
    d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    d.StencilEnable = TRUE;
    d.StencilReadMask = 0x38;
    d.StencilWriteMask = 0;
    d.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_COMPARISON_NOT_EQUAL};
    d.BackFace = d.FrontFace;
    bool ok = SUCCEEDED(s.dev->CreateDepthStencilState(&d, &L.ne));
    d.FrontFace.StencilFunc = d.BackFace.StencilFunc = D3D11_COMPARISON_EQUAL;
    ok = ok && SUCCEEDED(s.dev->CreateDepthStencilState(&d, &L.eq));
    if (!ok) return refused();
    L.srcDesc = dd;
    L.haveSrc = true;
  }
  D3D11_BUFFER_DESC bd{};
  k.b7->GetDesc(&bd);
  if (!L.cb || L.cbSize != bd.ByteWidth) {
    if (L.cb) L.cb->Release();
    L.cb = nullptr;
    D3D11_BUFFER_DESC nd{};
    nd.ByteWidth = bd.ByteWidth;
    nd.Usage = D3D11_USAGE_DEFAULT;
    nd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const bool ok = SUCCEEDED(s.dev->CreateBuffer(&nd, nullptr, &L.cb)) && L.cb;
    L.cbSize = ok ? bd.ByteWidth : 0;
    if (!ok) return refused();
  }
  if (kn->base + kCbBytes > L.cbSize || L.cbSize > kMaxSrc) return refused();
  // The private b7: DCS's lighting-pass bytes (draw 1) when its own upload went out at the true eye, else those
  // bytes patched with this frame's Dw / Dp (draw 2).
  const bool b7True = lc->fwdPatched;
  memset(g_scratch, 0, L.cbSize);
  memcpy(g_scratch + kn->base, lc->bytes, kCbBytes);
  if (!b7True) PatchStruct(g_scratch + kn->base, vf.dw, vf.dp);
  t_cls = kClsNone;  // our own upload passes the hook unchanged
  c->UpdateSubresource(L.cb, 0, nullptr, g_scratch, 0, 0);
  t_cls = k.cls;
  s.ctx1->VSGetConstantBuffers1(7, 1, &k.vs7, &k.vsFirst, &k.vsNum);
  auto bindB7 = [&](ID3D11Buffer* b) {
    if (psOffB)
      s.ctx1->PSSetConstantBuffers1(7, 1, &b, &k.first, &k.num);
    else
      c->PSSetConstantBuffers(7, 1, &b);
    if (k.vs7 && k.vs7 == k.b7) {
      if (CbOffsets(k.vsFirst, k.vsNum))
        s.ctx1->VSSetConstantBuffers1(7, 1, &b, &k.vsFirst, &k.vsNum);
      else
        c->VSSetConstantBuffers(7, 1, &b);
    }
  };
  k.active = true;
  t_lightBusy = true;  // our OM calls below pass the OM hooks unexamined
  c->OMSetRenderTargetsAndUnorderedAccessViews(k.nrtv, k.rtv, L.dsv, k.nrtv, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr,
                                              nullptr);
  // Draw 1: world pixels, DCS's camera.
  if (b7True) bindB7(L.cb);
  c->OMSetDepthStencilState(L.ne, 0x28);
  drawFn();
  ++k.draws;
  // Draw 2: cockpit pixels, the true eye's camera.
  bindB7(b7True ? k.b7 : L.cb);
  c->OMSetDepthStencilState(L.eq, 0x28);
  drawFn();
  ++k.draws;
  FinishSplit(k);  // everything back exactly
  g_st.lightSplit++;
  ++t_lightSplits;
  vf.lit = true;  // this view's lighting used its own Dw / Dp (the G-buffer's)
  vf.lightWhy = kLwNone;
  g_lightCount = count;
  g_lightTopo = topo;
  return true;
}

// GBufferLightingPass end (render thread, callers hold g_busy): the arm's
// outcome. A draw that went past the hooks (d3d11 toggles the draw entries
// after a Flush / ExecuteCommandList) was drawn once with the bound b7: with
// the lighting cPerView at the true eye (the default) the cockpit pixels are
// lit from the camera of their G-buffer (world pixels from the true eye too: a
// translation of every reconstructed position by Dw, at most ~13 mm, for that
// view and frame); only a b7 that went out as DCS's leaves the cockpit lit from
// the boosted eye (counted, lightMiss). Nothing is drawn again here: the
// pass-end / frame-buffer-change repairs of 2026-10-13 never succeeded live
// (DCS unbinds the lighting draw's SRVs before either point) and are gone.
void LightEnd() {
  const int t = t_view;
  if (t_cls == kClsLight && t >= 0 && t <= 3 && Active()) {
    ViewFrame& vf = g_f.v[t];
    if (t_lightDraws > 1) {
      g_st.lightMulti++;
      g_lightMultiSeen = true;
    }
    const bool b7True = LightB7True();
    if (t_lightSplits == 0) {
      if (t_lightDraws == 0) g_st.lightNoDraw++;
      if (b7True) {
        vf.lit = true;  // DCS's own draw(s) with the true eye's b7
        vf.lightWhy = kLwNone;
        if (t_lightDraws == 0) g_st.lightNoDrawTrue++;
      } else if (!vf.lit) {
        if (t_lightDraws > 0) g_st.lightUnsplit++;
        vf.lightWhy = t_lightDraws == 0 ? kLwNoDraw : (vf.lightWhy == kLwNone ? kLwUnsplit : vf.lightWhy);
      }
    }
  }
  LightClose();
}
