// The tone map draw: our pixel shader in, DCS's back
// Part of color_pass.h, included there in its place (inside its namespace); not a header of its own.

// Before DCS's tone-map draw of HMD view v (render thread, inside the draw hook). Returns 1: our shader is bound
// (ToneDrawPost restores), 2: timing only, 0: nothing.
inline int ToneDrawPre(ID3D11DeviceContext* c, int v) {
  if (g_fault.load(std::memory_order_relaxed) || v < 0 || v > kViewUnknown) return 0;
  if (g_tp.open) g_tp.reached = true;  // R47 miss cause
  Objects* o = g_obj.load(std::memory_order_acquire);
  const int mode = g_mode.load(std::memory_order_relaxed);
  const bool timing = g_timing.load(std::memory_order_relaxed) != 0;
  if (!o) {
    g_rejects[kRjNoObjects]++;
    return 0;
  }
  Bound b;
  const int why = g_cbOn.load(std::memory_order_relaxed) ? CheckBoundCached(c, v, b) : CheckBound(c, v, b);
  if (why == kRjTarget) {  // no HMD view's: a camera's or a display's tone map. No miss, and no frame begins with it
    g_tp.modeOn = false;
    g_rejects[why]++;
    b.Release();
    return 0;
  }
  const bool known = v <= 3;
  const bool newFrame = known && v <= g_rt.lastView;
  if (known) g_rt.lastView = v;
  if (newFrame) {
    g_rt.frameCbDone = false;
    ++g_rt.frame;
    if (timing) TimingFrameStart(c, o);
    else g_rt.qCur = -1;
    ReadbackStep(c, o);
    ResetLogStep(c, o);  // R81
    FxStep(g_sunValid.load(std::memory_order_relaxed), g_sunY.load(std::memory_order_relaxed));  // R51, R62
  }
  // R83 D1: whether this pass is due, from the same state the swap below goes by (this frame's FxStep has run). A Mode 0
  // pass whose effects went inactive at this frame's step (VrFx turned off, the G shape neutral, vrfx::Wanted flipped
  // since the pass began) is DCS's own tone map by design, not a miss.
  const bool fxDue = vrfx::Wanted() && FxActive();
  if (g_tp.open) g_tp.modeOn = mode != 0 || fxDue, g_tp.mode = mode;
  // The view's own tone map, also where DCS's colour grading keeps ours out of it.
  if (g_tp.open && (why == kRjCount || why == kRjLut)) g_tp.image = true;
  if (why != kRjCount) {
    static bool lutHint = false;
    if (why == kRjLut && !lutHint && g_log) {
      lutHint = true;
      g_log("colour: DCS colour grading is active; turn it off in DCS graphics settings to use DCS Control's colour and tone-map effects");
    }
    g_rejects[why]++;
    b.Release();
    // A size not seen yet at any CopyToHMDPass (a resolution change): learn again at once (1 s cooldown: a target
    // that is not an HMD view's never learns its size, so it keeps being rejected without re-arming every frame).
    if ((why == kRjSize || why == kRjUnknownSize) && GetTickCount64() - g_rt.lastRelearn > 1000) {
      g_rt.lastRelearn = GetTickCount64();
      g_rt.learnFrames = 32;
    }
    return 0;
  }
  Timestamp(c, o, v, false);
  const bool fx = fxDue && o->psFx;  // R51: the effects (with DCS's own tone map in Mode 0)
  // R95: the symbology's second evaluation in this draw (only a known view with E due this frame).
  SymBind sb;
  bool symV = false;
  if (known && g_symQuery) {
    if (g_symPsReady.load(std::memory_order_acquire) != 1) {
      if (g_symQuery(v, b.t0Res, &sb)) g_symNoPs++;  // E was due, the shaders are not made yet
    } else {
      symV = g_symQuery(v, b.t0Res, &sb);
    }
  }
  if (mode == 0 && !fx && !symV) {
    // R77: Mode 0 counts as a mode: Enhanced -> Off -> Enhanced resets the adaptation (lastMode stayed 2 here, so
    // Enhanced resumed from the luminance it had when it was turned off).
    g_rt.lastMode = 0;
    b.Release();
    return timing ? 2 : 0;
  }
  static const cgrade::ModeParams kStockState = [] {  // Mode 0 + effects: no EC copy, meter or adaptation
    cgrade::ModeParams s;
    s.equalizeEc = 0;
    return s;
  }();
  const cgrade::ModeParams& p = mode ? CurParams(mode) : kStockState;
  if (mode != g_rt.lastMode) {
    if (!(g_rt.resetWhy & kRsMode)) g_rt.resetFrom = g_rt.lastMode;
    g_rt.lastMode = mode;
    g_rt.resetNext = true;
    g_rt.resetWhy |= kRsMode;
  }
  if (const uint32_t gen = g_modeGen.load(std::memory_order_acquire); gen != g_rt.modeGen) {
    g_rt.modeGen = gen;  // R81: the config thread switched the mode (also through a Mode 0 we never saw)
    if (!(g_rt.resetWhy & kRsMode)) g_rt.resetFrom = g_modeFrom.load(std::memory_order_relaxed);
    g_rt.resetNext = true;
    g_rt.resetWhy |= kRsMode;
  }
  if (const uint32_t gen = g_adaptResetGen.load(std::memory_order_acquire); gen != g_rt.adaptGen) {
    g_rt.adaptGen = gen;  // R77: a mission event since the last tone map
    g_rt.resetNext = true;
    g_rt.resetWhy |= kRsMission;
  }
  if (!g_rt.frameCbDone) {
    LARGE_INTEGER now, f;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&f);
    const double dt = g_rt.lastQpc.QuadPart ? (now.QuadPart - g_rt.lastQpc.QuadPart) / static_cast<double>(f.QuadPart) : 0;
    g_rt.lastQpc = now;
    if (dt > kAdaptGapSec) {  // R77: no tone map of ours for a while (a mode / VrFx gap, a load)
      g_rt.resetNext = true;
      g_rt.resetWhy |= kRsGap;
      g_rt.resetGap = dt;
    }
    cgrade::ColorCb cb = mode ? cgrade::BuildCb(p, g_sunValid.load(std::memory_order_relaxed),
                                                g_sunY.load(std::memory_order_relaxed), g_rt.frame, dt, g_rt.resetNext,
                                                g_rt.ldrW[2] != 0 || g_rt.ldrW[3] != 0)
                              : vrfx::StockCb(g_rt.frame);  // R51: Mode 0 + effects = DCS's tone map
    // Only a new scene waits for DCS's luminance (kAdaptHlsl): 1. A mode switch or changed parameters: 2, the scene goes
    // on. A gap alone: 3, the shader sees by DCS's value whether it does.
    if (cb.reset > 0 && !(g_rt.resetWhy & (kRsStart | kRsMission))) cb.reset = g_rt.resetWhy & kRsGap ? 3.0f : 2.0f;
    if (g_glareDebug.load(std::memory_order_relaxed)) cb.debug = 1.0f;  // tests / preview (the ini: GlareDebug)
    g_rt.auxOn = cgrade::UsesAux(cb);
    g_rt.glareOn = cb.glareOn > 0;
    g_rt.streakOn = cb.glareOn > 0 && cb.glareStreak > 0;
    g_rt.lowOn = cb.nvW > 0 && cb.nvBlur > 0;
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(c->Map(o->cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
      memcpy(m.pData, &cb, sizeof(cb));
      c->Unmap(o->cb, 0);
      g_rt.cbStock = mode == 0 && cb.debug == 0;  // R57
    }
    // R81: this frame's constants reset the adaptation (Mode 0 + effects: the stock constants, no adaptation)
    g_rt.cbReset = mode != 0 && g_rt.resetNext;
    g_rt.cbWhy = g_rt.resetWhy, g_rt.cbFrom = g_rt.resetFrom, g_rt.cbGap = g_rt.resetGap;
    // R77: the reset is consumed by the adaptation dispatch, which runs at view 0 only: constants built at another
    // view (a switch seen mid-frame) keep it for the next frame.
    if (v == 0) {
      g_rt.resetNext = false;
      g_rt.resetWhy = 0, g_rt.resetFrom = -1, g_rt.resetGap = 0;
    }
    g_rt.frameCbDone = true;
  }
  if (v == 1 && p.equalizeEc) {
    const D3D11_BOX box{0, 0, 0, 16, 1, 1};
    c->CopySubresourceRegion(o->state, 0, kStEcRow, 0, 0, b.b0, 0, &box);
  }
  const bool adapt = cgrade::UsesState(p) && v == 0;
  const bool meter = adapt || (p.meterFocus > 0 && v == 2);  // the periphery's also tells whether DCS's value is far off
  // R50: each known view's projection (the focus views map their pixels into the eye's periphery field with it);
  // the eye's glare / low-pass chain at its periphery view (views 0 / 1 come before 2 / 3 in every frame).
  if (g_rt.auxOn && known) CopyProj(c, o, v);
  const bool glareRun = g_rt.auxOn && (v == 0 || v == 1);
  if (meter || adapt || glareRun) {
    WithCs(c, [&] {
      ID3D11UnorderedAccessView* u = o->stateUav;
      const UINT keep = static_cast<UINT>(-1);
      c->CSSetUnorderedAccessViews(0, 1, &u, &keep);
      if (meter) {
        c->CSSetShader(o->meter[v == 2 ? 1 : 0], nullptr, 0);
        c->CSSetShaderResources(0, 1, &b.srv[0]);
        c->Dispatch(1, 1, 1);
      }
      if (adapt) {
        const D3D11_BOX rsBox{0, 0, 0, kRsBytes, 1, 1};
        if (g_rt.cbReset) {  // R81 reset log: the state before the reset (once per logged reset; reasons merged)
          if (g_rt.rsPhase == 0) {
            c->CopySubresourceRegion(o->rsStage[0], 0, 0, 0, 0, o->state, 0, &rsBox);
            g_rt.rsPhase = 1, g_rt.rsWhy = 0, g_rt.rsFrom = g_rt.cbFrom, g_rt.rsGap = 0;
          }
          if (g_rt.rsPhase == 1) {
            g_rt.rsWhy |= g_rt.cbWhy, g_rt.rsTo = mode;
            if (g_rt.cbGap > g_rt.rsGap) g_rt.rsGap = g_rt.cbGap;
          }
        }
        ID3D11ShaderResourceView* s2[2] = {nullptr, b.srv[1]};
        c->CSSetShaderResources(0, 2, s2);
        c->CSSetConstantBuffers(0, 1, &o->cb);
        c->CSSetShader(o->adapt, nullptr, 0);
        c->Dispatch(1, 1, 1);
        if (!g_rt.cbReset && g_rt.rsPhase == 1) {  // R81: the first dispatch after the reset frame: the snap
          c->CopySubresourceRegion(o->rsStage[1], 0, 0, 0, 0, o->state, 0, &rsBox);
          g_rt.rsPhase = 2, g_rt.rsAge = 0;
        }
      }
      if (glareRun) RunGlare(c, o, v, b.rtd.Width, b.rtd.Height, b.srv[0], b.srv[1], b.b0);
    });
  }
  // Update-robust F3: Mode 0 replaces DCS's tone map only with a replica proven equal to it (above).
  // Mode 1 / 2 stay on until it is proven different.
  const int id = IdVerdict(c, o, v, mode != 0);
  if (mode == 0 ? id != kIdSame : id == kIdDiffers) {
    if (mode != 0) {
      g_tp.modeOn = false;  // DCS's own tone map by decision, not a miss
      static bool said = false;
      if (!said && g_log) g_log("colour: build mismatch (DCS's tone map is not the one the colour mode was made for); off");
      said = true;
    }
    b.Release();
    return timing ? 2 : 0;
  }
  // The swap: DCS's pixel shader, our b13 / t16 slots saved first.
  Rt& r = g_rt;
  r.oldInstN = 8;
  c->PSGetShader(&r.oldPs, r.oldInst, &r.oldInstN);
  c->PSGetConstantBuffers(kPsCbSlot, 1, &r.oldCb);
  c->PSGetShaderResources(kPsStateSlot, 1, &r.oldSrv);
  c->PSGetConstantBuffers(kPsViewSlot, 1, &r.oldViewCb);
  c->PSGetShaderResources(kPsAuxSlot, kPsAuxN, r.oldAux);
  c->PSGetSamplers(kPsSamplerSlot, 1, &r.oldSampler);
  // R51; R95: Mode 0 with the symbology alone runs the stock replica psFxStock too (no effect on in its constants)
  const bool fxOn = (fx || (symV && mode == 0)) && FxViewPre(c, v, o, b);
  // R57: the stock-constant variant while the bound constant buffer is the stock one (g_fxStockShader 0: off)
  const bool stockPs = g_rt.cbStock && o->psFxStock && g_fxStockShader.load(std::memory_order_relaxed);
  ID3D11PixelShader* const fxPs = stockPs ? o->psFxStock : o->psFx;
  // R95: the QV_SYM variant of the shader this draw runs anyway (Mode 0 without FxViewPre: ps with the stock constants)
  ID3D11PixelShader* ps = fxOn ? fxPs : o->ps;
  if (symV) ps = o->psSym[fxOn ? (stockPs ? 2 : 1) : 0];
  c->PSSetShader(ps, nullptr, 0);
  if (symV) {  // b10, t25, OM UAV 1 (2 in tests) saved, ours bound (the target stays bound: UAVs after RTV 0)
    LARGE_INTEGER q0{}, q1{};
    const bool bindTimed = qvcost::On();  // [Log] CostTiming (see ToneDrawPost)
    if (bindTimed) QueryPerformanceCounter(&q0);
    Rt& rr = g_rt;
    c->PSGetConstantBuffers(kPsSymCbSlot, 1, &rr.oldSymCb);
    c->PSGetShaderResources(kPsSymSrvSlot, 1, &rr.oldSymSrv);
    const UINT nu = g_symTestC ? 2 : 1;
    c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, kPsSymUavSlot, nu, rr.oldSymUav);
    c->PSSetConstantBuffers(kPsSymCbSlot, 1, &sb.cb);
    c->PSSetShaderResources(kPsSymSrvSlot, 1, &sb.acc);
    ID3D11UnorderedAccessView* u[2] = {sb.out, g_symTestC};
    c->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, nullptr, nullptr,
                                                 kPsSymUavSlot, nu, u, nullptr);
    rr.symView = v;
    g_symDraws++;
    if (bindTimed) QueryPerformanceCounter(&q1);
    if (bindTimed) g_symBindQpc += q1.QuadPart - q0.QuadPart;
  }
  c->PSSetConstantBuffers(kPsCbSlot, 1, &o->cb);
  c->PSSetShaderResources(kPsStateSlot, 1, &o->stateSrv);
  {  // R50: this view's index and its eye's levels (t17 G0, t18 G1, t19 G2, t20 streak, t21 low-pass)
    c->PSSetConstantBuffers(kPsViewSlot, 1, &o->viewCb[known ? v : 4]);
    const int e = known ? (v & 1) : 0;
    ID3D11ShaderResourceView* aux[kPsAuxN] = {o->texSrv[e][Objects::kTxG0], o->texSrv[e][Objects::kTxG1],
                                              o->texSrv[e][Objects::kTxG2], o->texSrv[e][Objects::kTxStreak],
                                              o->texSrv[e][Objects::kTxLow]};
    c->PSSetShaderResources(kPsAuxSlot, kPsAuxN, aux);
    c->PSSetSamplers(kPsSamplerSlot, 1, &o->linClamp);
  }
  if (symV && g_symDrawBegin) g_symDrawBegin(v);  // R97: the GPU time of this draw (the symbology's cost line)
  r.swapped = true;
  if (known) g_swaps[v]++;
  else g_swapUnknown++;
  if (g_tp.open) g_tp.swapped = true;
  b.Release();
  return 1;
}

// Right after DCS's (swapped) draw: DCS's pixel shader and slots back; timing stamp.
inline void ToneDrawPost(ID3D11DeviceContext* c, int v, int act) {
  Rt& r = g_rt;
  if (r.swapped) {
    c->PSSetShader(r.oldPs, r.oldInstN ? r.oldInst : nullptr, r.oldInstN);
    c->PSSetConstantBuffers(kPsCbSlot, 1, &r.oldCb);
    c->PSSetShaderResources(kPsStateSlot, 1, &r.oldSrv);
    c->PSSetConstantBuffers(kPsViewSlot, 1, &r.oldViewCb);
    c->PSSetShaderResources(kPsAuxSlot, kPsAuxN, r.oldAux);
    c->PSSetSamplers(kPsSamplerSlot, 1, &r.oldSampler);
    if (r.oldViewCb) r.oldViewCb->Release(), r.oldViewCb = nullptr;
    for (auto*& a : r.oldAux)
      if (a) a->Release(), a = nullptr;
    if (r.oldSampler) r.oldSampler->Release(), r.oldSampler = nullptr;
    if (r.oldPs) r.oldPs->Release();
    for (UINT i = 0; i < r.oldInstN && i < 8; ++i)
      if (r.oldInst[i]) r.oldInst[i]->Release(), r.oldInst[i] = nullptr;
    if (r.oldCb) r.oldCb->Release();
    if (r.oldSrv) r.oldSrv->Release();
    r.oldPs = nullptr, r.oldCb = nullptr, r.oldSrv = nullptr, r.oldInstN = 0;
    r.swapped = false;
    FxViewPost(c);  // R51
    if (r.symView >= 0) {  // R95: the symbology's slots back, then the export learns that E was written
      LARGE_INTEGER q0{}, q1{};
      const bool bindTimed = qvcost::On();  // [Log] CostTiming: the symbology slots' binding time (cost line only)
      if (bindTimed) QueryPerformanceCounter(&q0);
      const UINT nu = g_symTestC ? 2 : 1;
      c->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, nullptr, nullptr,
                                                   kPsSymUavSlot, nu, r.oldSymUav, nullptr);
      c->PSSetConstantBuffers(kPsSymCbSlot, 1, &r.oldSymCb);
      c->PSSetShaderResources(kPsSymSrvSlot, 1, &r.oldSymSrv);
      for (auto*& u : r.oldSymUav)
        if (u) u->Release(), u = nullptr;
      if (r.oldSymCb) r.oldSymCb->Release(), r.oldSymCb = nullptr;
      if (r.oldSymSrv) r.oldSymSrv->Release(), r.oldSymSrv = nullptr;
      if (bindTimed) QueryPerformanceCounter(&q1);
      if (bindTimed) g_symBindQpc += q1.QuadPart - q0.QuadPart;
      if (g_symDone) g_symDone(r.symView, true);
      r.symView = -1;
    }
  }
  Objects* o = g_obj.load(std::memory_order_acquire);
  if (o && act && g_timing.load(std::memory_order_relaxed)) {
    Timestamp(c, o, v, true);
    if (v == 3 && r.qCur >= 0 && o->q[r.qCur].open) {
      c->End(o->q[r.qCur].disjoint);
      o->q[r.qCur].open = false;
      o->q[r.qCur].issued = true;
    }
  }
  if (o && v > 0 && r.rbPending < 0 && g_rbWant.load(std::memory_order_relaxed)) ReadbackStep(c, o);
}
