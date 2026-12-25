// What runs before and after a draw while the draw entries are ours, and its fault guards
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// Before a draw DCS issues while the draw entries are ours. Returns 1 when the
// pre-overlay copy is due right after it.
int DrawPre(int kind, UINT count, UINT inst) {
  State& s = g_s;
  // First: the masks' replay of this draw (MaskDraw, FD_DRAW_BODY) then has the same geometry shader.
  if (g_szView >= 0 && s.ctx) starsz::Guarded([&] { starsz::DrawPre(s.ctx, kind, g_szView, s.frame); });
  if (!s.ctx || (!g_cmp.pending && !g_trOpen && g_hdrLearnView < 0 && g_tpView < 0 && g_spView < 0 && g_cpView < 0 &&
                 g_cpLearnView < 0 && g_fgView < 0 && g_stTmView < 0 && !g_etrPass && !g_mkPass))
    return 0;
  // Render-thread efficiency round, ckipd::kLeanDrawPre: a draw that only the DLSS masks look at (every transparent
  // pass's draw with the repair on, ~2,600 per frame in a heavy cockpit) needs none of the RTV / viewport reads below:
  // MaskDraw reads its own state. The reads set nothing, so the draw sees the same state without them.
  if (g_mkPass && !g_cmp.pending && !g_trOpen && g_hdrLearnView < 0 && g_tpView < 0 && g_spView < 0 && g_cpView < 0 &&
      g_cpLearnView < 0 && g_fgView < 0 && g_stTmView < 0 && !g_etrPass && ckipd::Lean(ckipd::kLeanDrawPre)) {
    ckipd::LeanCount(ckipd::g_leanDrawPreFast);
    const int64_t lmT0 = MaskCostStart();
    MaskDraw(kind, count);
    MaskCostAdd(lmT0, false);
    return 0;
  }
  ID3D11RenderTargetView* rtv = nullptr;
  s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
  ID3D11Resource* res = nullptr;
  if (rtv) {
    rtv->GetResource(&res);
    if (res) res->Release();  // identity: the RTV holds it
  }
  D3D11_VIEWPORT vp{};
  UINT nvp = 1;
  s.ctx->RSGetViewports(&nvp, &vp);
  if (!nvp) vp = D3D11_VIEWPORT{};
  if (g_trOpen) TraceDraw(kind, count, inst, rtv, res, vp, nvp);
  if (g_hdrLearnView >= 2) HdrLearnDraw(vp, nvp);
  if (g_tpView >= 0) ToneProbeDraw(vp);
  if (g_stTmView >= 0) SymTraceToneDraw(vp);  // R94: before the colour pass's pixel shader swap below
  if (g_etrPass) EffectsTraceDraw(kind, count, inst, rtv, vp);  // fg-ghosting effects trace
  if (g_mkPass) {  // [DLSS] EdgeRepairLightMask: an emitter is drawn again into the mask after it
    const int64_t lmT0 = MaskCostStart();
    MaskDraw(kind, count);
    MaskCostAdd(lmT0, false);
  }
  if (g_spView >= 0) SwapProbeDraw(vp);
  if (g_fgView >= 0) FgDraw(vp);  // R71: CockpitFgDump
  if (g_cpLearnView >= 0) ColorLearnDraw();  // R42: the view's image size (CopyToHMDPass source)
  if (const int cpv = g_cpView; cpv >= 0) {  // R42: the tone map's pixel shader swapped for this one draw
    // R47: the state-call toggle points have done their job (the draw reached the hook): out before our own state
    // and query calls (the swap, the timing queries), which must not go through them (a DCS crash at the first
    // timed frame with them armed).
    if (g_cpTpAdded && g_armTable) DisarmTpExtended(g_armTable);
    g_cpTpAdded = false;
    g_cpDrawView = cpv;  // R58: the value tested (the config thread's uninstall may clear g_cpView meanwhile)
    g_cpView = -1;
    g_cpAct = ColorPreSeh(g_cpDrawView);
  }
  int act = 0;
  if (g_cmp.pending) {
    if (!res || res != g_cmp.res) {
      if (++g_cmp.others > 64) {  // not this pass's pattern: give up for this frame
        fdexport::g_cmpGaveUp++;
        CmpFinish();
      }
    } else {
      g_cmp.pending = false;
      g_cmpPassObserved = true;
      D3D11_BOX box{};
      UINT tw = 0, th = 0;
      RtvSize(rtv, res, &tw, &th);
      const bool boxOk = fdexport::PreBox(g_cmp.vp, tw, th, box);
      const bool full = boxOk && fdexport::FullScreenDraw(kind, count, inst, vp, box.right - box.left,
                                                           box.bottom - box.top);
      const int view = g_cmp.view;
      int mode = fdexport::g_preMode[view - 2];
      if (g_cmp.learning) {
        mode = fdexport::Learn(view, full);
        LogCopyPoint(view, mode, kind, count);
      }
      if (full) {
        act = 1;  // copied after the forwarded draw
        g_cmp.rtv = rtv;
        rtv->AddRef();
      } else {
        if (!g_cmp.learning) {
          FarPreCopy(view, rtv, res, g_cmp.vp, 2);  // the target as the viewport point saw it
          fdexport::g_cmpMiss++;
        }
        CmpFinish();
      }
    }
  }
  if (rtv) rtv->Release();
  return act;
}

void DrawPost(int act) {
  if (g_cpDrawView >= 0) {  // R42: DCS's pixel shader back first
    ColorPostSeh(g_cpDrawView, g_cpAct);
    g_cpDrawView = -1;
    g_cpAct = 0;
  }
  if (act == 1 && g_cmp.rtv && g_cmp.view >= 2) {
    const int view = g_cmp.view;
    ID3D11Resource* res = nullptr;
    g_cmp.rtv->GetResource(&res);
    if (res) {
      res->Release();  // the RTV holds it
      if (g_cmp.learning) fdexport::g_learnCopies++;
      FarPreCopy(view, g_cmp.rtv, res, g_cmp.vp, 1);  // this frame's scene, before any overlay
      fdexport::g_cmpCopies++;
    }
    // The draw hooks go right below (CmpFinish), before the re-arm at the end: re-arm them here, after our own copy.
    // With d3d11's table still in its after-flush state (a flushing call before the pass), our pre copy goes through
    // d3d11's after-flush copy entry, which writes d3d11's normal entries over all 24 slots, our draw hooks included
    // (5090, QV_FAR_HW: a learning frame's copy). DrawRearm learns those entries, so the disarm puts back exactly what
    // d3d11 wrote; no DCS call runs between the copy and the disarm (was counted as a lost hook).
    g_lastCall = 3;
    DrawRearm();
    CmpFinish();
  }
  g_lastCall = 3;  // (before the re-arm: a toggle found here came from this draw, repaired before any upload)
  InPassRearm();  // the upload entries too: a draw is also a point where d3d11 may have toggled them
}

int DrawPreSeh(int kind, UINT count, UINT inst) {
  __try {
    return DrawPre(kind, count, inst);
  } __except (FaultNote(GetExceptionInformation(), kFaultDrawPre)) {
    g_fault = true;
    return 0;
  }
}
void DrawPostSeh(int act) {
  __try {
    DrawPost(act);
  } __except (FaultNote(GetExceptionInformation(), kFaultDrawPost)) {
    g_fault = true;
  }
}
// Cockpit ipd phase 2: true when the draw was issued (split in two) here.
// After a fault inside the split DCS's state goes back exactly (the capture
// FinishSplit restores) and the references are released; a fault after a
// draw was issued counts as drawn (never DCS's draw a second time on top).
void FinishSplitSeh(ckipd::SplitCap* cap) {
  __try {
    ckipd::FinishSplit(*cap);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    ckipd::t_lightBusy = false;
  }
}
bool SplitDrawGuarded(ID3D11DeviceContext* c, UINT n, UINT sv) {
  ckipd::SplitCap cap;
  __try {
    return ckipd::SplitDraw(
        c, n, sv, [c, n, sv] { DrawPast(c, n, sv); }, &cap);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    ckipd::g_fault = true;
    FinishSplitSeh(&cap);
    return cap.draws > 0;
  }
}
// Counted in ckipd::g_busy before g_on is read: ckipd::Stop clears g_on and
// drains g_busy before it releases the phase-2 objects SplitDraw binds.
bool SplitDrawSeh(ID3D11DeviceContext* c, UINT n, UINT sv) {
  ckipd::g_busy.fetch_add(1);
  const bool r = ckipd::g_on.load() && ckipd::Active() && SplitDrawGuarded(c, n, sv);
  ckipd::g_busy.fetch_sub(1);
  return r;
}
// The lighting pass end (cockpit ipd phase 2): its outcome, then DCS's bytes
// back into the cPerView buffer the arm forwarded at the true eye (before the
// disarm: the restore goes through the still-armed upload entries, forwarded
// unchanged). The class is always closed and the restore always done, also
// after a fault.
void RestoreAllSeh() {
  __try {
    ckipd::RestoreAll();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    ckipd::g_fault = true;
    ckipd::g_restN = 0;
  }
}
void LightEndSeh() {
  ckipd::g_busy.fetch_add(1);
  if (ckipd::g_on.load()) {
    __try {
      ckipd::LightEnd();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      ckipd::g_fault = true;
    }
  }
  ckipd::LightClose();
  if (ckipd::g_on.load()) RestoreAllSeh();
  ckipd::g_busy.fetch_sub(1);
}
// Cockpit ipd: a draw of an open overlay pass (draw entries armed only for the
// draw probe, ckipd::OvlProbeDraws). The upload entries must still be ours: a
// table toggle that nothing repaired would have sent the effect uploads before
// this draw past the hooks (counted, then re-armed); the probe of the bound
// constant buffers (ckipd::OvlDrawProbe).
void OvlDrawSeh(ID3D11DeviceContext* c) {
  if (GetCurrentThreadId() != ptiming::g_topTid.load(std::memory_order_relaxed)) return;
  ckipd::g_busy.fetch_add(1);
  if (ckipd::g_on.load() && ckipd::Active()) {
    __try {
      if (symtr::g_rep.inHelmet) ++symtr::g_rep.calls;
      void** vt = g_armTable;
      if (g_usArmed && vt && *reinterpret_cast<void***>(c) == vt &&
          (vt[g_usSlot] != reinterpret_cast<void*>(&UsHook) || vt[g_us1Slot] != reinterpret_cast<void*>(&Us1Hook))) {
        ckipd::g_st.ovlDrawSlotLost++;
        UsRearm();
      }
      ckipd::OvlDrawProbe(c);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      ckipd::g_fault = true;
    }
  }
  ckipd::g_busy.fetch_sub(1);
}
