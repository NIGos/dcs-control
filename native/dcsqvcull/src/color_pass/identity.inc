// Mode 0's check that our stock replica gives DCS's pixels
// Part of color_pass.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Update-robust F3: Mode 0 replaces DCS's tone-map pixel shader with our stock replica (ps / psFx / psFxStock / psSym,
// all the same tone map with the effects or the HUD export added) only for a DCS shader object whose output was
// proven equal to the replica's. At the first draw of each DCS shader object both are drawn on DCS's own
// bound state (constants b0 / b8, t1, samplers) with t0 replaced by a synthetic HDR image (1e-3 .. 1e3, a hue
// sweep) into two private 64 x 64 float targets, read back without waiting; until the verdict, and for ever after a
// mismatch, DCS draws its own tone map (no effects, no HUD export in Mode 0). An ED change to the tone map can no
// longer be replaced silently by a replica of the old one. Mode 1 / 2 (Fix, Enhanced) build on the same tone map: they
// are checked too. They keep their swap until the verdict, and end only after three checks in a row that differ.
// ---------------------------------------------------------------------------
using DrawFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT);
inline DrawFn (*g_drawOrig)() = nullptr;  // the draw hook's original Draw (fixation_depth.h); null: c->Draw (tests)
enum IdState : int { kIdNone = 0, kIdIssued, kIdSame, kIdDiffers, kIdAgain };
constexpr int kIdTries = 3;             // Mode 1 / 2: checks that must differ
constexpr uint32_t kIdAgainFrames = 90;  // ... and the frames between them
struct IdEntry {
  ID3D11PixelShader* ps = nullptr;  // held: the pointer cannot be reused while its verdict stands
  int state = kIdNone;
  uint32_t frame = 0;
  int differed = 0;
  bool noBloom = false;  // a colour mode's check: made without DCS's bloom, no proof for Mode 0
};
constexpr int kIdEntries = 8;
inline IdEntry g_id[kIdEntries];
inline std::atomic<uint64_t> g_idSame{0}, g_idDiffers{0}, g_idPendingDraws{0};
inline float g_idMaxDiff = 0;  // the last mismatch's largest difference (tests, log)
// Tests only: the rigs whose stand-in "DCS shader" is not a tone map (the colour tests' magenta) take the swap as
// before; test/resolve_test.h runs the check itself with this false. Never set in the payload.
inline bool g_idAssumeForTests = false;
inline void IdReset() {  // render thread / tests (objects released)
  for (IdEntry& e : g_id) {
    if (e.ps) e.ps->Release();
    e = IdEntry{};
  }
}
// Both targets compared: every channel within 2e-3 + 2e-3 |a| and neither still holds its clear colour.
inline bool IdCompare(const float* a, const float* b, size_t n, float* maxDiff) {
  bool ok = true;
  float worst = 0;
  for (size_t i = 0; i < n; ++i) {
    const float d = fabsf(a[i] - b[i]);
    if (!(d <= 2e-3f + 2e-3f * fabsf(a[i]))) ok = false;  // NaN fails too
    if (d > worst || d != d) worst = d != d ? 1e30f : d;
  }
  for (size_t p = 0; p + 4 <= n && ok; p += 4)
    if ((a[p] == 1 && a[p + 1] == 0 && a[p + 2] == 1) || (b[p] == 0 && b[p + 1] == 1 && b[p + 2] == 1)) ok = false;
  *maxDiff = worst;
  return ok;
}
// The two draws (render thread, inside DCS's draw hook, DCS's tone-map state bound; v: the view's constants; noBloom: a
// colour mode's check).
inline void IdIssue(ID3D11DeviceContext* c, Objects* o, ID3D11PixelShader* dcsPs, ID3D11ClassInstance* const* inst,
                    UINT instN, int v, bool noBloom) {
  // Save what the draws change.
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  c->OMGetRenderTargets(8, rtv, &dsv);
  D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
  UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
  c->RSGetViewports(&nvp, vp);
  ID3D11RasterizerState* rs = nullptr;
  c->RSGetState(&rs);
  ID3D11BlendState* bs = nullptr;
  float bf[4];
  UINT sm = 0;
  c->OMGetBlendState(&bs, bf, &sm);
  ID3D11DepthStencilState* dss = nullptr;
  UINT sref = 0;
  c->OMGetDepthStencilState(&dss, &sref);
  ID3D11VertexShader* vs = nullptr;
  ID3D11ClassInstance* vsInst[8] = {};
  UINT vsInstN = 8;
  c->VSGetShader(&vs, vsInst, &vsInstN);
  ID3D11GeometryShader* gs = nullptr;
  c->GSGetShader(&gs, nullptr, nullptr);
  ID3D11HullShader* hs = nullptr;
  c->HSGetShader(&hs, nullptr, nullptr);
  ID3D11DomainShader* ds = nullptr;
  c->DSGetShader(&ds, nullptr, nullptr);
  D3D11_PRIMITIVE_TOPOLOGY topo{};
  c->IAGetPrimitiveTopology(&topo);
  ID3D11InputLayout* il = nullptr;
  c->IAGetInputLayout(&il);
  ID3D11ShaderResourceView* t0 = nullptr;
  c->PSGetShaderResources(0, 1, &t0);
  ID3D11ShaderResourceView* t2 = nullptr;
  c->PSGetShaderResources(2, 1, &t2);
  ID3D11Buffer *b13 = nullptr, *b12 = nullptr;
  c->PSGetConstantBuffers(kPsCbSlot, 1, &b13);
  c->PSGetConstantBuffers(kPsViewSlot, 1, &b12);
  ID3D11ShaderResourceView* t16 = nullptr;
  c->PSGetShaderResources(kPsStateSlot, 1, &t16);
  ID3D11ShaderResourceView* aux[kPsAuxN] = {};
  c->PSGetShaderResources(kPsAuxSlot, kPsAuxN, aux);
  ID3D11SamplerState* s15 = nullptr;
  c->PSGetSamplers(kPsSamplerSlot, 1, &s15);
  // The probe state.
  const D3D11_VIEWPORT pvp{0, 0, static_cast<float>(Objects::kIdSize), static_cast<float>(Objects::kIdSize), 0, 1};
  c->RSSetViewports(1, &pvp);
  c->RSSetState(o->idRs);
  c->OMSetBlendState(nullptr, nullptr, 0xffffffffu);
  c->OMSetDepthStencilState(nullptr, 0);
  c->VSSetShader(o->idVs, nullptr, 0);
  c->GSSetShader(nullptr, nullptr, 0);
  c->HSSetShader(nullptr, nullptr, 0);
  c->DSSetShader(nullptr, nullptr, 0);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  c->IASetInputLayout(nullptr);
  c->PSSetShaderResources(0, 1, &o->idSrv);
  // DCS's shader samples its bloom at projPos.zw, which idVs does not give, and adds lens dirt times the bloom; the replica
  // loads one texel and has no dirt. So with DCS's Bloom on the two differ. Fix and Enhanced accept that and are checked
  // without it; Mode 0 must give DCS's own picture, and with that bloom the replica does not.
  ID3D11ShaderResourceView* const none = nullptr;
  if (noBloom) c->PSSetShaderResources(2, 1, &none);
  const DrawFn draw = g_drawOrig ? g_drawOrig() : nullptr;
  auto drawIt = [&] {
    if (draw) draw(c, 3, 0);
    else c->Draw(3, 0);
  };
  const float clearA[4] = {1, 0, 1, 1}, clearB[4] = {0, 1, 1, 1};  // a draw that did not happen cannot pass
  c->ClearRenderTargetView(o->idRtv[0], clearA);
  c->ClearRenderTargetView(o->idRtv[1], clearB);
  // A: DCS's shader on DCS's constants.
  c->OMSetRenderTargets(1, &o->idRtv[0], nullptr);
  c->PSSetShader(dcsPs, inst, instN);
  drawIt();
  // B: the replica with the stock constants (o->idCb: the frame's own o->cb may be a colour mode's), bound as the swap
  // binds it.
  c->OMSetRenderTargets(1, &o->idRtv[1], nullptr);
  c->PSSetShader(o->ps, nullptr, 0);
  c->PSSetConstantBuffers(kPsCbSlot, 1, &o->idCb);
  c->PSSetShaderResources(kPsStateSlot, 1, &o->stateSrv);
  c->PSSetConstantBuffers(kPsViewSlot, 1, &o->viewCb[v >= 0 && v <= 3 ? v : 4]);
  {
    const int e = v >= 0 && v <= 3 ? (v & 1) : 0;
    ID3D11ShaderResourceView* a[kPsAuxN] = {o->texSrv[e][Objects::kTxG0], o->texSrv[e][Objects::kTxG1],
                                            o->texSrv[e][Objects::kTxG2], o->texSrv[e][Objects::kTxStreak],
                                            o->texSrv[e][Objects::kTxLow]};
    c->PSSetShaderResources(kPsAuxSlot, kPsAuxN, a);
    c->PSSetSamplers(kPsSamplerSlot, 1, &o->linClamp);
  }
  drawIt();
  c->CopyResource(o->idStage[0], o->idRt[0]);
  c->CopyResource(o->idStage[1], o->idRt[1]);
  // Restore.
  c->PSSetShader(dcsPs, inst, instN);
  c->PSSetShaderResources(0, 1, &t0);
  c->PSSetShaderResources(2, 1, &t2);
  c->PSSetConstantBuffers(kPsCbSlot, 1, &b13);
  c->PSSetConstantBuffers(kPsViewSlot, 1, &b12);
  c->PSSetShaderResources(kPsStateSlot, 1, &t16);
  c->PSSetShaderResources(kPsAuxSlot, kPsAuxN, aux);
  c->PSSetSamplers(kPsSamplerSlot, 1, &s15);
  c->IASetInputLayout(il);
  c->IASetPrimitiveTopology(topo);
  c->DSSetShader(ds, nullptr, 0);
  c->HSSetShader(hs, nullptr, 0);
  c->GSSetShader(gs, nullptr, 0);
  c->VSSetShader(vs, vsInstN ? vsInst : nullptr, vsInstN);
  c->OMSetDepthStencilState(dss, sref);
  c->OMSetBlendState(bs, bf, sm);
  c->RSSetState(rs);
  c->RSSetViewports(nvp, vp);
  c->OMSetRenderTargets(8, rtv, dsv);
  auto rel = [](auto* p) {
    if (p) p->Release();
  };
  for (auto* r : rtv) rel(r);
  rel(dsv), rel(rs), rel(bs), rel(dss), rel(vs), rel(gs), rel(hs), rel(ds), rel(il), rel(t0), rel(t2), rel(b13), rel(b12);
  rel(t16), rel(s15);
  for (auto* a : aux) rel(a);
  for (UINT k = 0; k < vsInstN; ++k) rel(vsInst[k]);
}
// The verdict for the bound DCS shader: kIdSame (the swap may run), kIdIssued (pending: DCS draws its own this time)
// or kIdDiffers; kIdNone: not to be checked (no objects, no entry left). colourMode: Mode 1 / 2 runs. Render thread.
inline int IdVerdict(ID3D11DeviceContext* c, Objects* o, int v, bool colourMode = false) {
  if (g_idAssumeForTests) return kIdSame;
  ID3D11PixelShader* ps = nullptr;
  ID3D11ClassInstance* inst[8] = {};
  UINT instN = 8;
  c->PSGetShader(&ps, inst, &instN);
  auto done = [&](int r) {
    if (ps) ps->Release();
    for (UINT k = 0; k < instN; ++k)
      if (inst[k]) inst[k]->Release();
    return r;
  };
  if (!ps || !o->idReady) return done(kIdNone);
  IdEntry* e = nullptr;
  for (IdEntry& x : g_id)
    if (x.ps == ps) e = &x;
  // Mode 0's refusal comes from one check: a colour mode makes its own three.
  if (e && e->state == kIdDiffers && colourMode && e->differed < kIdTries) e->state = kIdAgain;
  // ... and a colour mode's check without the bloom proves nothing for Mode 0.
  if (e && e->state == kIdSame && e->noBloom && !colourMode) e->state = kIdAgain;
  if (e && e->state == kIdAgain && g_rt.frame - e->frame < kIdAgainFrames) return done(kIdIssued);
  if (!e || e->state == kIdAgain) {
    // C2: one check at a time (one pair of idRt / idStage): a pending check's read-back is not overwritten.
    for (IdEntry& x : g_id)
      if (x.ps && x.state == kIdIssued) return done(kIdIssued);
    if (!e) {
      for (IdEntry& x : g_id)
        if (!x.ps) {
          e = &x;
          break;
        }
      if (!e) return done(kIdNone);  // more DCS tone-map shaders than entries: not proven
      e->ps = ps;
      ps->AddRef();
    }
    e->state = kIdIssued;
    e->frame = g_rt.frame;
    e->noBloom = colourMode;
    IdIssue(c, o, ps, inst, instN, v, colourMode);
    g_idPendingDraws++;
    return done(kIdIssued);
  }
  if (e->state != kIdIssued) return done(e->state);
  D3D11_MAPPED_SUBRESOURCE m[2]{};
  if (FAILED(c->Map(o->idStage[0], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m[0]))) {
    g_idPendingDraws++;
    return done(kIdIssued);
  }
  if (FAILED(c->Map(o->idStage[1], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m[1]))) {
    c->Unmap(o->idStage[0], 0);
    g_idPendingDraws++;
    return done(kIdIssued);
  }
  constexpr UINT n = Objects::kIdSize;
  std::vector<float> a(n * n * 4), b(n * n * 4);
  for (UINT y = 0; y < n; ++y) {
    memcpy(&a[y * n * 4], static_cast<const uint8_t*>(m[0].pData) + y * m[0].RowPitch, n * 16);
    memcpy(&b[y * n * 4], static_cast<const uint8_t*>(m[1].pData) + y * m[1].RowPitch, n * 16);
  }
  c->Unmap(o->idStage[1], 0);
  c->Unmap(o->idStage[0], 0);
  float diff = 0;
  const bool same = IdCompare(a.data(), b.data(), a.size(), &diff);
  if (!same && colourMode && ++e->differed < kIdTries) {
    e->state = kIdAgain;
    e->frame = g_rt.frame;
    return done(kIdIssued);
  }
  if (same && e->noBloom && !colourMode) {  // the mode went to Mode 0 meanwhile
    e->state = kIdAgain;
    return done(kIdIssued);
  }
  e->state = same ? kIdSame : kIdDiffers;
  if (same) {
    g_idSame++;
    if (g_log) g_log("colour: DCS's tone-map shader %p matches the stock replica (Mode 0 effects may replace it)", ps);
  } else {
    g_idDiffers++;
    g_idMaxDiff = diff;
    if (g_log)
      g_log("colour: DCS's tone-map shader %p does not match the stock replica (largest difference %.4g); Mode 0 "
            "effects and the HUD export stay off for it, DCS draws its own tone map",
            ps, diff);
  }
  return done(e->state);
}
