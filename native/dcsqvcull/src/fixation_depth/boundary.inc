// DCS's pass boundaries: what waits is flushed, the frame's end, each feature's part per pass
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

void FlushPending(bool afterWater, bool seaEnd) {
  State& s = g_s;
  if (s.hasFarPending) {
    s.hasFarPending = false;
    FarCapture(s.farPending, s.farIdx, seaEnd);
    ReleaseRun(s.farPending);
  }
  if (s.hasGridPending) {
    s.hasGridPending = false;
    SampleGrid(s.gridPending, afterWater);
    ReleaseRun(s.gridPending);
  }
  if (!s.hasPending) return;
  s.hasPending = false;
  Sample(s.pending, s.pendingIdx, s.pendingW, s.pendingH, s.pendingHmd, afterWater);
  ReleaseRun(s.pending);
}

// Small render-thread round, kSrPassIs (config.inc): the name compared where it lies, with PassName + strcmp's answer in
// every case. PassName copies the n bytes (0 < n < 40, else "") and strcmp stops at the copy's first NUL: so the name
// (length len, no NUL inside) is equal iff len <= n, the first len bytes are the name's, and the byte after them is a
// NUL or the end (len == n). The first and the last of the n bytes are read as the copy reads them (the n bytes span at
// most two pages): an unreadable name faults exactly when the copy did, and the answer is then the copy's "" (len 0).
uint64_t g_passIsInPlace = 0;  // tests, bench
bool PassIsInPlace(void* pass, const char* name, size_t len) {
  __try {
    const uint8_t* b = static_cast<const uint8_t*>(pass);
    const uint64_t n = *reinterpret_cast<const uint64_t*>(b + 8);
    if (n == 0 || n >= 40) return len == 0;
    (void)*reinterpret_cast<const volatile uint8_t*>(b + 0x10);
    (void)*reinterpret_cast<const volatile uint8_t*>(b + 0x10 + n - 1);
    if (len > n || memcmp(b + 0x10, name, len) != 0) return false;
    return len == n || b[0x10 + len] == 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return len == 0;
  }
}
inline bool PassIs(void* pass, const char* name) {
  if (SmallRt(kSrPassIs)) {
    ++g_passIsInPlace;
    return PassIsInPlace(pass, name, strlen(name));
  }
  char n[48];
  PassName(pass, n, sizeof(n));
  return strcmp(n, name) == 0;
}

// R46: hmdOrd is stale until the next frame start after an install from the config thread (g_cpSynced false).
// R48: a re-install (Depth boost off and on again while flying) also kept the previous install's hmdOrd and
// lastHmdCount: the rest of that frame's views were numbered from the old count and cockpit ipd (its guard:
// lastHmdCount >= 2, hmdOrd <= 3) took a pass for another HMD view (another eye's shift) for a frame. Now every
// install starts from the counts of the first one (no HMD view known until a frame start).
void UnsyncViewCount() {
  g_cpSynced = false;
  g_s.hmdOrd = 0;
  g_s.lastHmdCount = 0;
}

void EndFrame() {
  State& s = g_s;
  CloseRun();
  FlushPending(s.waterSeen);
  if (!s.sampled && ConeSampling()) {
    g_noTarget++;
    QueueInvalid(nullptr, 2, false);
  }
  // The cone paused (no gaze reader): one record that is not valid, so the block never holds a stale depth meanwhile.
  static bool pausedInvalid = false;
  if (g_coneOn.load() && !ConeSampling()) {
    if (!pausedInvalid && s.count < 3) {  // (the ring full: tried again next frame)
      QueueInvalid(nullptr, 2, false);
      pausedInvalid = true;
    }
  } else {
    pausedInvalid = false;
  }
  s.decided = false;
  s.periphery = false;
  s.lastSizes.swap(s.sizes);
  s.sizes.clear();
  s.runsThisFrame = 0;
  s.sampled = false;
  hmdtr::FrameEnd(s.frame, s.hmdOrd, s.lastHmdCount, g_hmdOffset.load(std::memory_order_relaxed));  // #64 round 5
  s.lastHmdCount = s.hmdOrd;
  s.hmdOrd = 0;
  g_cpSynced = true;  // R46: hmdOrd counts from a frame start from here on
  s.content = false;
  g_dlssSeen[0] = g_dlssSeen[1] = false;
  if (fdexport::g_on.load(std::memory_order_relaxed)) {
    zerotiles::HdrEnd(g_s.ctx);  // GPU map plan line "hdr" only
    fdexport::EndFrame();
    HdrWatchFrame();
  }
  if (ckipd::g_on.load(std::memory_order_relaxed)) ckipd::EndFrame();
  if (cmask::g_on.load(std::memory_order_relaxed)) cmask::OnEndFrame();  // R65: a frame xrEndFrame did not commit
  ++s.verifyCounter;
  ++s.frame;
  ::dmask::g_frame.store(s.frame, std::memory_order_relaxed);  // [DLSS] masks: last frame's no longer match (FindViewMasks)
  g_frames++;
  symtr::EndFrame();  // R94: the traced frame's text out, its copies polled, the next frame's role (cheap while idle)
  Poll();
  PollGrid();
  if ((s.frame & 63) == 0) EvictSrvs();
}

// [Perception] FixationDepthVerify=2: one trace of the top-level passes
// (name, begin/end, at a GBufferPass end the bound DSV and viewport), logged
// by Tick.
std::atomic<int> g_traceLeft{0};
std::vector<std::string> g_trace;  // render thread fills, Tick reads after g_traceDone
std::atomic<bool> g_traceDone{false};


void TraceStep(void* pass, bool begin, int depth) {
  State& s = g_s;
  char name[48];
  PassName(pass, name, sizeof(name));
  char line[300];
  const bool gb = plod::KindRaw(pass) == plod::kGBuffer;
  if (begin && depth == 0) {
    g_traceDsvN = 0;
    if (!gb) {
      if (g_passDsv) g_passDsv->Release();
      g_passDsv = nullptr;
      ArmOm();
    }
  }
  char binds[160] = "";
  if (!begin && depth == 0) {
    if (!gb) DisarmOm();
    for (int i = 0; i < g_traceDsvN; ++i) {
      ID3D11Resource* res = nullptr;
      g_traceDsv[i]->GetResource(&res);
      char one[40];
      snprintf(one, sizeof(one), " %p(tex %p)", static_cast<void*>(g_traceDsv[i]), static_cast<void*>(res));
      if (res) res->Release();
      strncat_s(binds, one, _TRUNCATE);
    }
  }
  if (!begin && gb && s.ctx) {
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    s.ctx->OMGetRenderTargets(1, &rtv, &dsv);
    D3D11_VIEWPORT vp{};
    UINT n = 1;
    s.ctx->RSGetViewports(&n, &vp);
    snprintf(line, sizeof(line), "%d end   %s dsv %p rtv %p vp %.0fx%.0f, DSVs bound in the pass:%s", depth, name,
             static_cast<void*>(dsv), static_cast<void*>(rtv), vp.Width, vp.Height, binds);
    if (dsv) dsv->Release();
    if (rtv) rtv->Release();
  } else {
    snprintf(line, sizeof(line), "%d %s %s%s%s", depth, begin ? "begin" : "end  ", name, binds[0] ? " DSVs:" : "",
             binds);
    if (!begin && depth == 0 && !gb && g_passDsv) {
      g_passDsv->Release();
      g_passDsv = nullptr;
    }
  }
  g_trace.emplace_back(line);
  if (g_traceLeft.fetch_sub(1) == 1) g_traceDone = true;
}

bool ArmUsOnly(bool draws);
void DisarmUsOnly();
// The forward cockpit pass's arm (its own, or its share of another feature's)
// still holds both upload entries of the table DCS's context uses at the pass
// end (no d3d11 switch took them after the last re-arm point).
bool UsOnlyArmIntact() {
  void** vt = g_armTable;
  if (!(g_usOnlyArm || g_fwdNested) || !g_usArmed || !vt || !g_s.ctx || *reinterpret_cast<void***>(g_s.ctx) != vt)
    return false;
  return vt[g_usSlot] == reinterpret_cast<void*>(&UsHook) && vt[g_us1Slot] == reinterpret_cast<void*>(&Us1Hook);
}
// Cockpit ipd (cockpit_ipd.h): the forward cockpit passes (ArmUsOnly: their
// own arm or nested in another feature's) and, in phase 2,
// GBufferLightingPass of a patched view (the in-pass arm with the draw
// entries: the OM / viewport calls re-arm them after a d3d11 table switch).
// The begin paths start nothing unless ckipd::Active(); the end paths run
// regardless (also after a fault), so a pass of ours is always closed:
// restore, class, arm. Order at a forward pass end: PassEnd (its restore
// uploads go through the still-armed hooks, forwarded unchanged), then the
// arm; this runs before far depth's boundary work for the same boundary
// (OnBoundaryInner), so a far depth arm ending at the same boundary finds
// the forward share already gone.
void CockpitIpdBoundary(void* pass, bool begin, int k) {
  ckipd::CostScope cost(ckipd::kCostBoundary);
  // Another pass's boundary inside an open forward cockpit pass: one more
  // re-arm point (never at the pass's own end: its intact check must see a loss).
  if ((g_usOnlyArm || g_fwdNested) && ckipd::PassOpen() && !ckipd::PassOwns(pass)) UsRearm();
  if (k != plod::kOther) return;
  // R32 (ovl_cpu.h): which overlay pass of which HMD view is open (the record replay's view); at its end the
  // backstop restore of DCS's camera bytes.
  if (ckipd::ocpu::Installed()) ckipd::ocpu::PassBoundary(pass, begin, g_s.hmdOrd);
  if (begin) {
    if (ckipd::PassBegin(pass)) {
      ckipd::PassArmed(ArmUsOnly(false));
    } else if (!ckipd::Dormant() && PassIs(pass, "GBufferLightingPass") && ckipd::LightBegin(pass)) {  // R128: no moved view
      bool ok = false;
      if (!g_armTable) {
        g_tpCk = true;  // cockpit ipd's lighting arm: R32's Unmap point too
        ArmOm();
        g_tpCk = false;
        g_ckLightArm = g_armTable != nullptr;
        ok = g_armTable && g_usArmed;
        if (ok) ArmDraws();
        ok = ok && g_drawArmed;
        if (!ok) DisarmOm();
      }
      if (!ok) ckipd::LightArmFailed();
    }
  } else if (ckipd::PassOwns(pass)) {
    ckipd::PassEnd(pass, UsOnlyArmIntact());
    DisarmUsOnly();
  } else if (ckipd::LightOwns(pass)) {
    LightEndSeh();  // before the disarm: a repair draw goes through the still-armed draw entries
    DisarmOm();
  }
}
// The cockpit ipd boundary as OnBoundaryInner calls it. Dual camera on: CockpitIpdBoundary (it also passes the overlay
// pass boundaries on to ovl_cpu.h). 0.7 Sharp HUD without the dual camera (ckipd::TickSymbologyOnly): ovl_cpu.h's hooks
// are in but g_on stays false, so only the overlay pass boundary goes on. Which overlay pass of which HMD view is open
// is what lets the record render point report records and replay ends to the symbology export (without it the export
// saw none: views present 0, live 2026-11-21).
void CockpitIpdGate(void* pass, bool begin, int k) {
  if (ckipd::g_on.load(std::memory_order_relaxed))
    CockpitIpdBoundary(pass, begin, k);
  else if (k == plod::kOther && ckipd::ocpu::Installed())
    ckipd::ocpu::PassBoundary(pass, begin, g_s.hmdOrd);
}
// Cockpit ipd's overlay passes (OverlayHDRPass, OverlayLDRPass, GUIPass of an
// HMD view): begun after far depth's own begin work for the same boundary, so
// far depth's overlay / trace arm (ArmOm, no upload entries) is already held
// and ours nests in it (ArmUsOnly adds the upload entries and removes them at
// our end, which comes first at the shared end boundary: CockpitIpdBoundary
// runs before far depth's end work). With no arm held, its own arm.
// The draw entries and the state-call toggle points (kTpBasic..: IASetVertexBuffers, PSSetShaderResources, ...)
// are armed in every overlay pass of a moved view (live 2026-10-13: a draw or state call that makes d3d11
// submit its command buffer leaves the table in the "after flush" state, and the next effect upload went past
// the hook: one frame of HUD / MFD symbols at the boosted eye, every few seconds). Each of these hooks puts the
// upload entries back right after the call (DrawPost -> InPassRearm, AfterToggle). The
// draw probe (OvlDrawProbe: the diagnostics of the bound constant buffers) runs for a budget of passes only.
void CockpitIpdOverlayBegin(void* pass) {
  ckipd::CostScope cost(ckipd::kCostBoundary);
  if (!ckipd::OvlBegin(pass)) return;
  const bool ovl = ckipd::t_cls == ckipd::kClsOvl;
  const bool own = !g_armTable;
  // The cpu path (R32): the arm only observes the effect uploads (the learner's samples): the upload entries and
  // the basic toggle points; no draw entries, no state-call toggle points (no image depends on them).
  // A text burst needs the actual D3D draw count and the state-call repairs
  // even at scale 1. Leave the normal CPU learner and LDR arm alone.
  const bool full = ovl && (!ckipd::PathCpu() || (!ckipd::t_ovlLdr && symtr::Helmet()));
  const bool ok = ArmUsOnly(full && own);
  ckipd::PassArmed(ok);
  if (!full) {
    if (ok && g_fwdNested && ovl) ckipd::g_st.ovlNested++;
    return;
  }
  if (ok && ovl && !own && g_fwdNested && !g_drawArmed) {  // nested in far depth's arm: its draw entries too
    ArmDraws();
    g_ovlAddedDraws = g_drawArmed;
  }
  if (ok && ovl && !own && g_fwdNested && g_armTable) ArmTpExtendedD3d11Only(g_armTable);  // its state-call points (R49: d3d11's own only)
  if (ok && ovl && !ckipd::PathCpu() && g_drawArmed && ckipd::OvlProbeDraws()) ckipd::OvlProbePassArmed();
  if (ok && g_fwdNested && ovl) ckipd::g_st.ovlNested++;
}

// [Perception] CockpitTrueIpdFrameDump: an HMD view's OverlayLDRPass / GUIPass while a dump captures that view.
// Its render target binds are the view's own image (between passes DCS has its default frame buffer bound, the
// desktop mirror, the same for every view). Begun after far depth's begin work and before cockpit ipd's overlay
// begin for the same boundary: an arm already held (far depth's) is used as it is, else the dump takes its own
// (OM / viewport entries only, as far depth's overlay arm), and cockpit ipd's overlay arm nests in it as it nests
// in far depth's. Ended after cockpit ipd's and far depth's end work (their shares are gone by then).
void DumpPassBoundary(void* pass, bool begin) {
  State& s = g_s;
  if (begin) {
    if (g_dumpPass) return;  // (nested: the outer watched pass keeps it)
    char n[48];
    PassName(pass, n, sizeof(n));
    if (!ckipd::DumpPassWanted(s.hmdOrd, n)) return;
    ckipd::DumpPassOpen(s.hmdOrd);
    g_dumpPass = true;
    if (!g_armTable) g_dumpArm = ArmOm(true);
    return;
  }
  if (!g_dumpPass) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  if (strcmp(n, "OverlayLDRPass") != 0 && strcmp(n, "GUIPass") != 0) return;  // a nested pass
  ckipd::DumpPassClose();
  g_dumpPass = false;
  if (g_dumpArm) {
    g_dumpArm = false;
    DisarmOm();
  }
}

void OnBoundaryInner(void* pass, bool begin) {
  State& s = g_s;
  const int k = plod::KindRaw(pass);
  // #64 round 5: the boundary trace (a frame-ending pass goes into the next frame's trace, after EndFrame)
  const bool endsFrame = begin && (k == plod::kCascade || k == plod::kHeight) && s.content;
  if (!endsFrame) hmdtr::Boundary(k, begin);
  // R74b: mask v1.1 overlay symbology, an HMD view's OverlayHDRPass begin: its pre signature and its arm, before any
  // other work of this boundary (no arm held yet; far depth's and cockpit ipd's overlay arms nest in ours).
  if (begin && k == plod::kOther && cmask::covl::Wanted()) cmask::covl::Boundary(pass, true, s.hmdOrd);
  // R95: the symbology export's view windows (OverlayHDRPass begin, before any arm of this boundary: its constant
  // uploads), its pass watch until the tone map, the overlay pass's end (an open run closes).
  if (k == plod::kOther && cmask::SymWanted() && cmask::Active()) cmask::sym::Boundary(pass, begin, s.hmdOrd);
  if (ProbesWanted()) ProbeBoundary(pass, begin, k);  // R41 live probes (dev, measure only)
  if (symtr::Busy() || g_stTmView >= 0 || g_stArmOwn) SymTraceBoundary(pass, begin, k);  // R94 (dev, measure only)
  if ((symtr::g_on.load(std::memory_order_relaxed) && symtrcfg::g_fx.load(std::memory_order_relaxed) > 0) || g_etrPass ||
      g_etrArmOwn)
    EffectsTraceBoundary(pass, begin, k);  // fg-ghosting effects trace (dev, measure only)
  if (::dmask::g_masksOn.load(std::memory_order_relaxed) || g_mkPass || g_mkArmOwn)
    MaskBoundary(pass, begin, k);  // [DLSS] EdgeRepairLightMask
  if (starsz::Wanted() || g_szView >= 0 || g_szArmOwn || starsz::FrameOn(s.frame)) StarBoundary(pass, begin, k);  // [Color] StarSize
  if (cpass::Wanted() || g_cpView >= 0 || g_cpLearnView >= 0 || g_cpArmOwn || g_cpLearnArmOwn || cpass::g_tp.open)
    ColorBoundary(pass, begin, k);  // R42 colour modes
  if (ckipd::g_dumpActive && k == plod::kOther && s.hmdOrd >= 0 && s.hmdOrd <= 3) {  // CockpitTrueIpdFrameDump
    char pn[48];
    PassName(pass, pn, sizeof(pn));
    ckipd::DumpNotePass(s.hmdOrd, pn, begin);
  }
  CockpitIpdGate(pass, begin, k);  // (0.7: also the Sharp HUD alone's overlay pass boundaries)
  // [Perception] CockpitTrueIpdFrameDump: the views' final image at their CopyToHMDPass begin.
  if (begin && k == plod::kHmd && ckipd::g_on.load(std::memory_order_relaxed) && ckipd::Active())
    ckipd::DumpAtHmd(s.hmdOrd);
  // Far depth export: Quad Views' wanted views, once per frame at its first boundary.
  if (fdexport::g_on.load(std::memory_order_relaxed)) {
    fdexport::DecideFrame();
    if (k == plod::kOther) {
      if (begin) TraceBoundary(pass, true);
      HdrBoundary(pass, begin);
      OverlayPassBoundary(pass, begin);
      if (!begin) TraceBoundary(pass, false);
    } else if (begin && g_trOpen && (k == plod::kGBuffer || k == plod::kHmd)) {
      TraceClose();  // the window's OverlayLDRPass end did not come
    }
    // 5c: after the view's last overlay pass, before CopyToHMDPass: the
    // post-overlay copy, then the push (same frame, before xrEndFrame).
    if (begin && k == plod::kHmd && (s.hmdOrd == 2 || s.hmdOrd == 3) && fdexport::g_pend[s.hmdOrd - 2].postSrc) {
      fdexport::PendingPush& p = fdexport::g_pend[s.hmdOrd - 2];
      if (fdexport::ViewHdr(s.hmdOrd)) {  // 5d: no ToneMappingPass came after the pre copy: no colour this frame
        p.d.flags &= ~static_cast<uint32_t>(DCSVR_DEPTH_HAS_PRE_OVERLAY | DCSVR_DEPTH_PRE_POST_OVERLAY);
        p.postSrc->Release();
        p.postSrc = nullptr;
        fdexport::g_hdrNoPost++;
      } else {
        FarPostOverlay(s.hmdOrd);
      }
      fdexport::DoPush(s.hmdOrd);
    }
  }
  // R74b: the OverlayHDRPass end, after cockpit ipd's and far depth's end work: post signature and the 128 texels.
  if (!begin && k == plod::kOther && (g_cmOvlArm || cmask::covl::g_passView >= 0)) cmask::covl::Boundary(pass, false, s.hmdOrd);
  // [Perception] CockpitTrueIpdFrameDump: the views' overlay pass render targets (their own images).
  if (k == plod::kOther &&
      (g_dumpPass || (begin && (ckipd::g_dumpActive || ckipd::g_dumpReq.load(std::memory_order_relaxed) > 0) &&
                      ckipd::g_on.load(std::memory_order_relaxed) && ckipd::Active())))
    DumpPassBoundary(pass, begin);
  if (begin && k == plod::kOther && ckipd::g_on.load(std::memory_order_relaxed)) CockpitIpdOverlayBegin(pass);
  if (s.hasPending || s.hasGridPending || s.hasFarPending || cmask::HasPending()) {
    // The water passes of the target view: depth with water after WaterSeaPass.
    if (!begin && (PassIs(pass, "WaterSeaPass") || PassIs(pass, "RiversPass"))) {
      s.waterSeen = true;
      if (PassIs(pass, "WaterSeaPass")) {
        cmask::Flush(0);  // R65
        FlushPending(true, true);
      }
    } else if (begin && (k == plod::kGBuffer || k == plod::kLights || k == plod::kHmd || k == plod::kCascade ||
                         k == plod::kHeight || PassIs(pass, "GBufferLightingPass"))) {
      if (cmask::HasPending()) cmask::Flush(PassIs(pass, "GBufferLightingPass") ? 1 : 3);  // R65
      FlushPending(s.waterSeen);
    } else if (begin && k == plod::kOther && cmask::HasPending()) {
      // R65: never after a transparent pass of the view (DCS's transparent cockpit materials write COCKPIT into the
      // stencil: the canopy glass would become cockpit).
      char pn[48];
      PassName(pass, pn, sizeof(pn));
      if (strstr(pn, "Transparent")) cmask::Flush(2);
    }
  }
  if (begin) {
    if (k == plod::kGBuffer) {
      cmask::covl::Abort();  // R74b: an OverlayHDRPass whose end did not come
      cmask::sym::Abort();   // R95: the same for the symbology's runs
      if (g_hdrArmOwn || g_hdrLearnView >= 0) {  // a ToneMappingPass whose end did not come
        g_hdrLearnView = -1;
        if (g_hdrArmOwn && !g_overlayArm && !g_trOpen) DisarmOm();
        g_hdrArmOwn = false;
      }
      if (g_overlayArm) {  // an overlay pass whose end did not come
        CmpFinish();
        g_cmpPassView = -1;
        g_trOpen = false;
        DisarmOm();
        g_overlayArm = false;
      }
      if (g_cpView >= 0 || g_cpLearnView >= 0 || g_cpArmOwn || g_cpLearnArmOwn) {  // R42: a pass whose end did not come
        if (g_cpTpAdded && g_armTable) DisarmTpExtended(g_armTable);  // R47
        g_cpTpAdded = false;
        g_cpView = g_cpLearnView = -1;
        if ((g_cpArmOwn || g_cpLearnArmOwn) && !g_overlayArm && !g_trOpen && !g_hdrArmOwn) DisarmOm();
        g_cpArmOwn = g_cpLearnArmOwn = false;
      }
      if (g_dumpPass || g_dumpArm) {  // a frame dump's watched pass whose end did not come
        ckipd::DumpPassClose();
        g_dumpPass = false;
        if (g_dumpArm) DisarmOm();
        g_dumpArm = false;
      }
      if (g_szView >= 0 || g_szArmOwn) StarClose();  // [Color] StarSize: a pass whose end did not come
      if (g_mkPass || g_mkArmOwn) {  // [DLSS] EdgeRepair's masks: a transparent pass whose end did not come
        g_mkPass = false;
        g_mkView = -1;
        g_mkReplay = false;
        g_mkDepthNext = false;
        MaskCarryDrop();
        MaskKeepDisarm();
        MaskDisarm();
        MaskTargetDrop();
        CensusDrop();
      }
      if (g_etrPass || g_etrArmOwn) {  // the effects trace: the same
        EffectsTraceCloseClass();
        g_etrPass = false;
        EffectsTraceDisarm();
      }
      if (g_passDsv) g_passDsv->Release();
      g_passDsv = nullptr;
      if (g_passMv) g_passMv->Release();  // R70
      g_passMv = nullptr;
      g_seqN = 0;
      g_gbBegun = true;  // R69
      g_beginDsv = nullptr;
      if (s.ctx) {
        s.ctx->OMGetRenderTargets(0, nullptr, &g_beginDsv);
        if (g_beginDsv) g_beginDsv->Release();  // identity only: DCS keeps it bound
      }
      fdexport::BeginGBufferPass();
      ArmOm();
      return;
    }
    if (s.run.open) CloseRun();
    if ((k == plod::kCascade || k == plod::kHeight) && s.content) {
      EndFrame();
      hmdtr::Boundary(k, true);  // #64 round 5
    }
    return;
  }
  if (k == plod::kHmd) {
    // Far depth: the view's last chance before xrEndFrame (no pre-overlay copy came).
    if (fdexport::g_on.load(std::memory_order_relaxed) && (s.hmdOrd == 2 || s.hmdOrd == 3)) {
      fdexport::DoPush(s.hmdOrd);
      fdexport::g_hw[s.hmdOrd - 2].rendered = true;  // 5e: this frame counts for the view
    }
    ++s.hmdOrd;
    s.content = true;
    return;
  }
  if (k != plod::kGBuffer) return;
  DisarmOm();
  if (s.ctx && !g_passDsv && g_gbBegun) PickPassDsv();  // R69: only for a pass whose begin this install saw
  if (!g_gbBegun) g_seqN = 0;
  g_gbBegun = false;
  if (!s.ctx) {
    // DCS's device (shadow instancing or the split filter found it); its
    // immediate context is the one the passes run on.
    ID3D11Device* dev = shadowinst::g_device;
    if (dev)
      dev->AddRef();
    else if (sfilt::Ctx* c = sfilt::g_ctx.load())
      c->GetDevice(&dev);
    else
      dev = pdev::Device();  // [General] PerceptionOnly: neither of them is installed
    if (!dev) return;
    const bool ok = EnsureDevice(dev);
    dev->Release();
    if (!ok) {
      g_fault = true;
      Log("fixation depth: D3D resources could not be created; off");
      return;
    }
  }
  Run nr;
  ID3D11RenderTargetView* mv = g_passMv;  // R70: this pass's MV target (reference), with its DSV
  g_passMv = nullptr;
  if (!CaptureRun(nr)) {
    if (mv) mv->Release();
    return;
  }
  if (const fcttap::DepthFn ct = fcttap::g_depth.load(std::memory_order_relaxed)) ct(nr.tex, nr.texW);  // contract
  s.content = true;
  if (s.run.open && !SameTarget(s.run, nr.tex, nr.slice, nr.vp)) CloseRun();
  nr.passes = 1;
  if (s.run.open) {
    // Same view: keep the latest pass's state (the main pass after the cockpit).
    nr.passes = s.run.passes + 1;
    ReleaseRun(s.run);
  } else if (g_runMv) {  // R70: a new run; the previous run's MV target goes
    g_runMv->Release();
    g_runMv = nullptr;
  }
  if (mv) {  // R70: the latest pass of the run that had an MV target
    if (g_runMv) g_runMv->Release();
    g_runMv = mv;
  }
  s.run = nr;
}

qvbusy::InFlight g_busy;  // OnBoundary: two locked adds a pass boundary, or with [D3D] HookLean (kHlLocks) this thread's lane
std::atomic<bool> g_installed{false};  // written before g_busy is asked, read after a boundary counted itself in (busy_lanes.h)

// Uninstall (config thread): a cockpit ipd pass of ours still open is closed
// on the render thread at its next pass boundary (its restore and its arm),
// so no patched bytes stay in a buffer DCS does not upload again.
std::atomic<bool> g_ckCloseReq{false}, g_ckCloseDone{false};
void CkCloseOnRenderThread() {
  if (ckipd::PassOpen()) {
    if (ckipd::t_cls == ckipd::kClsLight) {
      LightEndSeh();
      DisarmOm();
    } else {
      void* pass = ckipd::t_pass;
      ckipd::PassEnd(pass, UsOnlyArmIntact());
      DisarmUsOnly();
    }
  }
  if (ckipd::g_restN) RestoreAllSeh();
}

// The boundary work (OnBoundary's __try).
void OnBoundaryBody(void* pass, bool begin, int depth) {
  // Far depth export, uninstall: the layer's references and our copies
  // are released here, on the thread Quad Views reads them on.
  if (g_ckCloseReq.load()) {
    CkCloseOnRenderThread();
    g_ckCloseReq = false;
    g_ckCloseDone = true;
  }
  if (fdexport::g_releaseReq.load()) {
    fdexport::ReleaseAll();
    if (g_s.hasFarPending) {
      g_s.hasFarPending = false;
      ReleaseRun(g_s.farPending);
    }
    fdexport::g_releaseReq = false;
    fdexport::g_releaseDone = true;
  }
  // The DLSS masks after a latched injection fault (dlss_masks.h g_masksReleaseReq): outside a mask pass only.
  if (::dmask::g_masksReleaseReq.load(std::memory_order_acquire) && !g_mkPass && !g_mkArmOwn &&
      !::dmask::g_masksOn.load(std::memory_order_relaxed)) {
    MaskRelease();
    ::dmask::g_masksReleaseReq.store(false, std::memory_order_release);
    Log("dlss repair: mask textures released (the injection is off for this session)");
  }
  MaskPartsDrop();  // B5: an alpha-effect / glass mask whose part is off (cheap: four pointer tests each)
  if (g_traceLeft.load(std::memory_order_relaxed) > 0 && depth <= 1) TraceStep(pass, begin, depth);
  if (depth == 0 && ckipd::Active()) ckipd::Poll();  // BoostOut / GazeOut records
  hmdtr::g_depth = depth;  // #64 round 5
  OnBoundaryInner(pass, begin);
}

// Its own function: no destructor beside a __try (OnBoundary's Scope).
void OnBoundaryGuarded(void* pass, bool begin, int depth, bool faulted) {
  __try {
    if (faulted)
      CockpitIpdBoundary(pass, begin, plod::KindRaw(pass));
    else
      OnBoundaryBody(pass, begin, depth);
  } __except (FaultNote(GetExceptionInformation(), kFaultBoundary)) {
    g_fault = true;
  }
}

void OnBoundary(void* pass, bool begin, int depth) {
  if (GetCurrentThreadId() != ptiming::g_topTid.load(std::memory_order_relaxed)) return;
  // After a fault only a cockpit ipd pass that is still open is closed (its
  // restore, its class and its arm); everything else stops as before.
  const bool faulted = g_fault.load(std::memory_order_relaxed);
  if (faulted && !(ckipd::g_on.load(std::memory_order_relaxed) && ckipd::PassOpen())) return;
  const qvbusy::Scope in(g_busy, HookLean(kHlLocks));
  // A pass that loaded the callback before Uninstall took it out (its end
  // still arrives here): nothing may be created or bound any more.
  if (!g_installed.load()) return;
  OnBoundaryGuarded(pass, begin, depth, faulted);
}
