// Per HMD view: the tone map's inputs, the colour modes' and the star size's pass boundaries
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// R46: s.hmdOrd counts CopyToHMDPass ends since a frame start this install saw (EndFrame). Fixation depth installs
// from the config thread at any point of a frame (it does at each colour mode 0 -> 1/2 switch): until the next frame
// start hmdOrd is stale, and the views of that partial frame were numbered wrongly (the R46 log: view 0 "learnt"
// the focus size 2028x2004, then the focus views' tone maps were rejected as "size not the view's": a grey fovea for
// a frame). Until then a tone map's view is kViewUnknown: swapped all the same, nothing learnt.
bool g_cpSynced = false;
// The colour pass's view for a boundary: 0..3, cpass::kViewUnknown (frame not synced yet), -1: not an HMD view (a
// pass begin after the 4th CopyToHMDPass of a synced frame: left alone, as before R46).
int ColorView(bool synced, int hmdOrd, bool begin) {
  if (!synced) return cpass::kViewUnknown;
  if (hmdOrd >= 0 && hmdOrd <= 3) return hmdOrd;
  return begin ? -1 : cpass::kViewUnknown;  // an end still closes what its begin opened
}

// R51 VrFx: the inputs of HMD view v's tone map (render thread, at its ToneMappingPass begin): the view's depth SRV
// and depth viewport; at view 0 the frame's gaze (GazeOut, newest) and FixationDepth's newest published record.
void FxInputs(int v) {
  if (v < 0 || v > 3) return;
  cpass::FxViewIn& vi = cpass::g_fxView[v];
  vi = cpass::FxViewIn{};
  if (g_fxRunValid[v] && g_fxRun[v].variant == 0 && g_fxRun[v].tex) {  // Texture2D depth only (the PS's fxDepth)
    if (const SrvEntry* e = FindSrv(g_fxRun[v])) {
      vi.depth = e->srv;
      vi.depthTex = g_fxRun[v].tex;
      const D3D11_VIEWPORT& p = g_fxRun[v].vp;
      vi.dv[0] = p.TopLeftX, vi.dv[1] = p.TopLeftY, vi.dv[2] = p.Width, vi.dv[3] = p.Height;
      vi.valid = vi.depth != nullptr && p.Width > 0 && p.Height > 0;
    }
  }
  if (v != 0) return;
  static uint64_t lastGazeSeq = 0, gazeSeqFrame = 0, lastDepthSeq = 0, depthSeqFrame = 0;
  const uint64_t frame = g_s.frame;
  cpass::FxFrameIn& in = cpass::g_fxIn;
  in = cpass::FxFrameIn{};
  GazeOut g{};
  if (void* gv = g_gazeView.load()) {
    if (SeqRead(gv, g)) {
      if (g.seq != lastGazeSeq) lastGazeSeq = g.seq, gazeSeqFrame = frame;
      in.gazeValid = (g.flags & kGazeValid) && frame - gazeSeqFrame <= 30;
      in.saccade = (g.flags & kGazeSaccade) != 0;
      in.displayTime = g.displayTime;
      const uint32_t n = std::min<uint32_t>(g.viewCount, 4);
      for (uint32_t i = 0; i < n; ++i) in.gaze[i][0] = g.gazeTan[i][0], in.gaze[i][1] = g.gazeTan[i][1];
      if (n == 2) in.gaze[2][0] = in.gaze[0][0], in.gaze[2][1] = in.gaze[0][1];  // two views: the left eye's
    }
  }
  DepthIn d{};
  if (void* dv = g_depthView.load()) {
    if (SeqRead(dv, d)) {
      if (d.seq != lastDepthSeq) lastDepthSeq = d.seq, depthSeqFrame = frame;
      in.depthValid = (d.flags & kDepthValid) && d.medianM > 0 && frame - depthSeqFrame <= 10;
      in.medianM = d.medianM;
      in.conf = vrfx::HistConf(d.histogram);
    }
  }
}

// With night vision goggles on DCS has a second ToneMappingPass in each view, right after the view's own: the goggles'
// picture, in one colour with their gain (SceneRenderer.dll, ldrBuffer_NVD; PostEffects\NVD_HDR.fx). It is left to DCS.
// Taken for the view's own it got our colours in place of its filter, and counted as a new frame in every view.
void ColorBoundary(void* pass, bool begin, int k) {
  State& s = g_s;
  if ((k == plod::kGBuffer && begin) || (k == plod::kHmd && !begin)) g_cpToned = false;  // the next view
  if (!s.ctx) return;
  const int v = ColorView(g_cpSynced, s.hmdOrd, begin);
  if (v < 0) return;
  if (k == plod::kHmd) {
    if (begin) {
      if (v <= 3 && cpass::Wanted() && cpass::NeedLearn() && g_cpLearnView < 0) {
        if (!g_armTable) g_cpLearnArmOwn = ArmOm(true);
        ArmDraws();
        if (g_drawArmed)
          g_cpLearnView = v;
        else
          ProbeDisarm(g_cpLearnArmOwn), g_cpArmFail++;
      }
    } else {
      g_cpLearnView = -1;
      ProbeDisarm(g_cpLearnArmOwn);
      cpass::HmdEnd(v);
    }
    return;
  }
  if (k != plod::kOther) return;
  char n[48];
  PassName(pass, n, sizeof(n));
  if (strcmp(n, "ToneMappingPass") != 0) return;
  if (!begin) {
    g_cpView = -1;
    if (g_cpTpAdded && g_armTable) DisarmTpExtended(g_armTable);  // R47
    g_cpTpAdded = false;
    const int tv = cpass::g_tp.v;
    if (cpass::g_tp.open && cpass::g_tp.image) g_cpToned = true;
    if (cpass::TonePassEnd() == cpass::kMissBypass) LogBypassOwners(tv);  // R46: a miss when a mode was on, not swapped
    ProbeDisarm(g_cpArmOwn);
    return;
  }
  if (!cpass::Wanted() || g_cpToned) return;
  cpass::NoteDevice(s.dev);
  if (g_cpView >= 0) return;
  if (vrfx::Wanted()) FxInputs(v);  // R51
  cpass::TonePassBegin(v);
  if (!g_armTable) g_cpArmOwn = ArmOm(true);
  // R47: this arm has no upload entries, so nothing put a table still in d3d11's "after flush" state (a Flush or a
  // submit since the last call through it, e.g. between two views) back to normal: the first upload / copy of the
  // pass (DCS's cbTonemapParams update) then wrote d3d11's normal draw entries over ours and the tone-map draw went
  // past the hook (live: 1-25 such misses per 10 s in steady Enhanced, none rejected). One private 16-byte upload
  // through the current entry normalizes it (a no-op on a normal table) and teaches UsToggled the normal entry.
  if ((cpass::g_armRepair.load(std::memory_order_relaxed) & 1) && g_armTable && !g_drawArmed && !ForeignTableHooks() &&
      UsSlots() &&
      GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed))
    NormalizeTable(g_armTable);
  g_cpInherited = g_drawArmed;
  if (g_cpInherited) g_cpInheritedN.fetch_add(1, std::memory_order_relaxed);
  ArmDraws();
  if (g_drawArmed) {
    g_cpView = v;
    // R47: the live miss (21:09:11, one focus view, no reject): a state call between this begin and the tone-map draw
    // made d3d11 submit and write its "after flush" draw entries over ours, so DCS's draw went past the hook. The
    // overlay passes' state-call toggle points (PSSetShaderResources, PSSetShader, ...) re-arm right after such a call.
    if (!g_tpAddedExt && g_armTable && (cpass::g_armRepair.load(std::memory_order_relaxed) & 2)) {
      ArmTpExtendedD3d11Only(g_armTable);
      g_cpTpAdded = g_tpAddedExt;
    }
  } else {
    ProbeDisarm(g_cpArmOwn), g_cpArmFail++;
  }
  cpass::TonePassArmed(g_drawArmed);
}
// CopyToHMDPass's first draw of view g_cpLearnView: the size of its PS SRV 0 (the view's tone-mapped image).
void ColorLearnDraw() {
  const int v = g_cpLearnView;
  g_cpLearnView = -1;
  // R95 (Dev's open item: Quad Views' swapchain format): the view's CopyToHMDPass target (DCS's swapchain image) as
  // bound, logged at each change of its view / resource format.
  {
    ID3D11RenderTargetView* rtv = nullptr;
    g_s.ctx->OMGetRenderTargets(1, &rtv, nullptr);
    if (rtv) {
      D3D11_RENDER_TARGET_VIEW_DESC rd{};
      rtv->GetDesc(&rd);
      ID3D11Resource* res = nullptr;
      rtv->GetResource(&res);
      D3D11_TEXTURE2D_DESC td{};
      D3D11_RESOURCE_DIMENSION dim{};
      if (res) res->GetType(&dim);
      if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) static_cast<ID3D11Texture2D*>(res)->GetDesc(&td);
      static int lastView = -1, lastRes = -1;
      if (static_cast<int>(rd.Format) != lastView || static_cast<int>(td.Format) != lastRes) {
        lastView = static_cast<int>(rd.Format), lastRes = static_cast<int>(td.Format);
        Log("colour: HMD view %d CopyToHMDPass target: view format %d, resource format %d (%ux%u)%s", v, lastView, lastRes,
            td.Width, td.Height,
            rd.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || rd.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
                ? ": sRGB view (the swapchain decodes as sRGB)"
                : "");
      }
      if (res) res->Release();
      rtv->Release();
    }
  }
  ID3D11ShaderResourceView* srv = nullptr;
  g_s.ctx->PSGetShaderResources(0, 1, &srv);
  if (!srv) return;
  ID3D11Resource* r = nullptr;
  srv->GetResource(&r);
  srv->Release();
  if (!r) return;
  D3D11_RESOURCE_DIMENSION dim{};
  r->GetType(&dim);
  if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
    D3D11_TEXTURE2D_DESC td{};
    static_cast<ID3D11Texture2D*>(r)->GetDesc(&td);
    cpass::NoteLdr(v, td.Width, td.Height);
  }
  r->Release();
}
int ColorPreSeh(int v) {
  __try {
    return cpass::ToneDrawPre(g_s.ctx, v);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    cpass::g_fault = true;
    return 0;
  }
}
void ColorPostSeh(int v, int act) {
  __try {
    cpass::ToneDrawPost(g_s.ctx, v, act);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    cpass::g_fault = true;
  }
}

// [Color] StarSize (star_size.h): the draw entries armed in each HMD view's TransparentDecalPass, where DCS draws the stars; until they
// are found, one frame in kSearchEvery also in the view's other passes, but for those our other features arm for themselves.
bool PassIs(void* pass, const char* name);
int g_szView = -1;  // the view of the open pass, -1 none
bool g_szArmOwn = false;
void* g_szPass = nullptr;  // the open pass
bool StarPass(void* pass) {
  if (PassIs(pass, starsz::kStarPass) || (starsz::g_passAlso[0] && PassIs(pass, starsz::g_passAlso))) return true;
  if (!starsz::g_search.load(std::memory_order_relaxed) || g_s.frame % starsz::kSearchEvery || g_armTable) return false;
  char n[48];
  PassName(pass, n, sizeof(n));
  for (const char* own : {"ToneMappingPass", "GBufferLightingPass", "TransparentCockpitPass", "GUIPass"})
    if (strcmp(n, own) == 0) return false;
  return n[0] && strncmp(n, "Overlay", 7) != 0;
}
void StarClose() {
  if (starsz::g_held.on && g_s.ctx) starsz::Guarded([] { starsz::GiveBack(g_s.ctx, true); });  // DCS's geometry shader back
  DisarmTpGs(g_armTable);
  g_szView = -1, g_szPass = nullptr;
  if (g_szArmOwn && g_mkPass) g_mkArmOwn = true;  // the masks still use this arm: their end takes it out
  else if (g_szArmOwn && !g_trOpen && !g_overlayArm && !g_hdrArmOwn && !g_dumpPass && !g_tpArmOwn && !g_spArmOwn &&
           !g_fgArmOwn && !g_cpArmOwn && !g_cpLearnArmOwn && !g_stArmOwn && !g_etrArmOwn && !g_mkArmOwn)
    DisarmOm();
  g_szArmOwn = false;
}
void StarBoundary(void* pass, bool begin, int k) {
  if (k != plod::kOther) return;
  State& s = g_s;
  if (begin && !g_armTable && s.ctx && starsz::g_jobStep) starsz::g_jobStep(s.ctx);
  if (!begin) {
    if (pass == g_szPass) StarClose();
    return;
  }
  if (g_szView >= 0 || !StarPass(pass)) return;
  const int v = s.hmdOrd;
  if (g_szView >= 0 || v < 0 || v > 3 || !s.ctx || !g_cpSynced || s.lastHmdCount != 4 || !(starsz::Wanted() || starsz::FrameOn(s.frame))) return;  // a frame begun by angle ends so
  starsz::NoteDevice(s.dev);
  if (!starsz::g_ready.load(std::memory_order_acquire)) return;
  if (starsz::g_refused.load(std::memory_order_relaxed) || WrappedTableForMasks()) return;  // #61: a D3D wrapper
  if (!g_armTable) g_szArmOwn = ArmOm(true);
  ArmDraws();
  bool points = false;
  if (g_drawArmed) UsSlots(), points = ArmTpGs(g_armTable);
  starsz::Guarded([&] { starsz::BeginPass(s.ctx, v, s.frame, g_drawArmed, points); });
  if (g_drawArmed) {
    InPassRearm();  // our own calls above may have met a toggled table
    g_szView = v, g_szPass = pass;
    PassName(pass, starsz::g_passNow, sizeof(starsz::g_passNow));
    starsz::g_passesLooked.fetch_add(1, std::memory_order_relaxed);
  } else {
    starsz::g_noArm.fetch_add(1, std::memory_order_relaxed);
    StarClose();
  }
}
