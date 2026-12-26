// Config thread: Tick
// Part of color_pass.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Config thread (once per second)
// ---------------------------------------------------------------------------
struct Cfg {
  int mode = 0, timing = 0;
  cgrade::ModeParams fix = cgrade::FixDefaults(), enh = cgrade::EnhancedDefaults();
};
inline Blobs g_blobs;
inline bool g_blobsTried = false, g_blobsOk = false;
inline ID3D11Device* g_objDev = nullptr;

inline const char* ModeName(int m) { return m == 1 ? "Fix" : m == 2 ? "Enhanced" : "off (DCS's own)"; }
inline void LogParams(int mode, const cgrade::ModeParams& p) {
  if (!g_log) return;
  g_log("colour: mode %d %s: SrgbMatch %d EqualizeEc %d NightFloor %.4f (gate %d) ExposureEV %+.2f NightEV %+.2f curve %s "
        "(%.3f/%.3f/%.3f/%.3f) HueKeep %.2f/%.2f (mid-high/shadow) ChromaNorm %.2f WhiteStart %.2f GamutKeepSat %.2f Saturation %.2f Warmth %.2f "
        "DarkDesat %.2f/%.2f (night/day) Dither %d AdaptBright %.2f s AdaptDark %.2f s MeterFocus %.2f; NightVision %d "
        "(strength %.2f blue %.2f blur %.2f, scotopic %.4f / photopic %.2f cd/m2) Glare %d (strength %.2f threshold %+.1f EV "
        "radius %.1f deg streak %.2f)",
        mode, ModeName(mode), p.srgbMatch, p.equalizeEc, p.nightFloor, p.nightGate, p.exposureEv, p.nightEv,
        cgrade::OwnCurve(p) ? "own" : "DCS's", p.slope, p.toe, p.shoulder, p.whiteClip, p.hueKeep, p.hueShadow, p.chromaNorm,
        p.whiteStart, p.gamutKeepSat, p.saturation, p.warmth, p.darkDesat, p.darkDesatDay, p.dither, p.adaptBright,
        p.adaptDark, p.meterFocus, p.nightVision, p.nvStrength, p.nvBlue, p.nvBlur, p.nvScotopic, p.nvPhotopic, p.glare,
        p.glareStrength, p.glareThresholdEv, p.glareRadiusDeg, p.glareStreak);
  if (p.panelGamut)  // R111 (its own line: the line above is parsed by DCS Control)
    g_log("colour: mode %d %s: PanelGamut %d = sRGB -> DCI-P3 compensation at %.0f %% (HUD / MFD symbology drawn after "
          "the pass stays uncorrected)",
          mode, ModeName(mode), p.panelGamut, 100.0 * cgrade::PanelGamutStrength(p.panelGamut));
}

// Publishes the configuration and the sun, compiles and creates when wanted, logs every 10 s.
inline void Tick(const Cfg& cfg, bool sunValid, float sunY) {
  if (static bool said = false; !said && g_log && g_fault.load(std::memory_order_relaxed)) {  // the handlers that set it log nothing
    said = true;
    g_log("colour: a fault in our part of the tone map: colour modes and effects are off until DCS is started again (DCS's own picture)");
  }
  static int lastMode = -1, lastTiming = -1;
  static cgrade::ModeParams lastFix{}, lastEnh{};
  static bool first = true;
  const bool paramsChanged = first || !cgrade::SameMode(cfg.fix, lastFix) || !cgrade::SameMode(cfg.enh, lastEnh);
  if (paramsChanged) {
    {
      std::lock_guard<std::mutex> lock(g_paramMutex);
      g_params[1] = cfg.fix;
      g_params[2] = cfg.enh;
    }
    g_paramVer++;
    lastFix = cfg.fix, lastEnh = cfg.enh;
  }
  first = false;
  if (cfg.mode != lastMode) {  // R81 (before the mode is published)
    g_modeFrom.store(lastMode, std::memory_order_relaxed);
    g_modeGen.fetch_add(1, std::memory_order_acq_rel);
  }
  g_mode = cfg.mode;
  g_timing = cfg.timing;
  g_sunY = sunY;
  g_sunValid = sunValid;
  if (cfg.mode != lastMode || (paramsChanged && cfg.mode)) {
    if (cfg.mode) LogParams(cfg.mode, cfg.mode == 2 ? cfg.enh : cfg.fix);
    else if (lastMode > 0 && g_log) g_log("colour: mode 0 (DCS's own tone map)");
  }
  if (cfg.timing != lastTiming && g_log && (cfg.timing || lastTiming > 0))
    g_log("colour: GPU timing of the tone-map draws %s", cfg.timing ? "on" : "off");
  lastMode = cfg.mode, lastTiming = cfg.timing;
  if (!Wanted()) return;
  if (!g_blobsTried) {
    g_blobsTried = true;
    std::string err;
    g_blobsOk = CompileAll(g_blobs, err);
    if (!g_blobsOk && g_log) g_log("colour: shaders not compiled (%s); colour modes off", err.c_str());
  }
  ID3D11Device* dev = g_devSeen.load();
  if (g_blobsOk && dev && dev != g_objDev && !g_obj.load()) {
    std::string err;
    if (g_objStore.Create(dev, g_blobs, err)) {
      g_objDev = dev;
      g_obj.store(&g_objStore, std::memory_order_release);
      if (g_log)  // R97: its VRAM (made whenever the pass is wanted: a [Color] mode, VrFx, or the symbology export)
        g_log("colour: pass ready (pixel shader swap at each HMD view's ToneMappingPass draw); VRAM %.1f MB (the glare / "
              "night-vision textures, level 0 %u x %u, made on first use of Glare / NightVisionBlur; GazeDof's targets come when it runs)",
              g_objStore.GlareMb(), g_objStore.LevelAlloc(0), g_objStore.LevelAlloc(0));
    } else {
      g_blobsOk = false;
      if (g_log) g_log("colour: D3D objects not created (%s); colour modes off", err.c_str());
    }
  }
  // R95: the symbology export's shader variants (the config thread; the render thread uses them after g_symPsReady).
  {
    static bool symTried = false, symOk = false;
    static Blobs symBlobs;
    Objects* so = g_obj.load(std::memory_order_acquire);
    if (g_symWant.load() && so && g_symPsReady.load() == 0 && (!symTried || symOk)) {
      if (!symTried) {
        symTried = true;
        std::string err;
        symOk = CompileSym(symBlobs, err);
        if (!symOk && g_log) g_log("colour: symbology tone-map shaders not compiled (%s); no symbology export", err.c_str());
      }
      if (symOk) {
        bool made = true;
        for (int i = 0; i < 3 && made; ++i)
          made = SUCCEEDED(so->dev->CreatePixelShader(symBlobs.psSym[i].data(), symBlobs.psSym[i].size(), nullptr, &so->psSym[i]));
        if (made) {
          g_symPsReady.store(1, std::memory_order_release);
          if (g_log) g_log("colour: symbology tone maps ready (the second evaluation in each HMD view's tone-map draw)");
        } else {
          for (auto*& p : so->psSym)
            if (p) p->Release(), p = nullptr;
          symOk = false;
          if (g_log) g_log("colour: symbology tone-map shaders not created; no symbology export");
        }
      }
    }
  }
  static ULONGLONG lastLog = 0;
  static uint64_t missLogged = 0;
  const ULONGLONG now = GetTickCount64();
  // R46: a missed HMD tone map (a stock, grey image in that view for a frame) is logged within a second.
  {
    const uint64_t mt = g_missTotal.load();
    if (mt != missLogged && g_log)
      g_log("colour: MISSED HMD tone-map swaps while mode %d%s on: %llu since start (per view since the last 10 s line "
            "%llu/%llu/%llu/%llu, view unknown %llu; why: rejected %llu, arm refused %llu, draw bypassed the hook %llu)",
            g_missMode.load(), g_missMode.load() == 0 ? " + VrFx" : "", static_cast<unsigned long long>(mt), static_cast<unsigned long long>(g_miss[0].load()),
            static_cast<unsigned long long>(g_miss[1].load()), static_cast<unsigned long long>(g_miss[2].load()),
            static_cast<unsigned long long>(g_miss[3].load()), static_cast<unsigned long long>(g_miss[4].load()),
            static_cast<unsigned long long>(g_missWhy[kMissReject].load()),
            static_cast<unsigned long long>(g_missWhy[kMissArm].load()),
            static_cast<unsigned long long>(g_missWhy[kMissBypass].load()));
    missLogged = mt;
  }
  if (now - lastLog >= 2000) g_rbWant = true;
  if (now - lastLog < 10000) return;
  lastLog = now;
  uint64_t sw[4], ms[5];
  for (int v = 0; v < 4; ++v) sw[v] = g_swaps[v].exchange(0);
  for (int v = 0; v < 5; ++v) ms[v] = g_miss[v].exchange(0);
  const uint64_t swu = g_swapUnknown.exchange(0);
  uint64_t why[kMissWhyCount];
  for (int i = 0; i < kMissWhyCount; ++i) why[i] = g_missWhy[i].exchange(0);
  const uint64_t pend = g_missPending.exchange(0);
  char rj[512] = {};
  int n = 0;
  for (int i = 0; i < kRjCount; ++i)
    if (const uint64_t k = g_rejects[i].exchange(0))
      n += snprintf(rj + n, sizeof(rj) - n, "%s%s %llu", n ? ", " : "", kRejectNames[i], static_cast<unsigned long long>(k));
  if (g_log)
    g_log("colour: mode %d, swapped draws per view %llu/%llu/%llu/%llu (view unknown %llu) in 10 s; not swapped: %s; "
          "missed per view %llu/%llu/%llu/%llu (unknown %llu, %llu since start; rejected %llu, arm refused %llu, draw "
          "bypassed %llu; while the pass was being created %llu); sun y %s%.3f",
          cfg.mode, static_cast<unsigned long long>(sw[0]), static_cast<unsigned long long>(sw[1]),
          static_cast<unsigned long long>(sw[2]), static_cast<unsigned long long>(sw[3]),
          static_cast<unsigned long long>(swu), n ? rj : "none", static_cast<unsigned long long>(ms[0]),
          static_cast<unsigned long long>(ms[1]), static_cast<unsigned long long>(ms[2]),
          static_cast<unsigned long long>(ms[3]), static_cast<unsigned long long>(ms[4]),
          static_cast<unsigned long long>(g_missTotal.load()), static_cast<unsigned long long>(why[kMissReject]),
          static_cast<unsigned long long>(why[kMissArm]), static_cast<unsigned long long>(why[kMissBypass]),
          static_cast<unsigned long long>(pend), sunValid ? "" : "unknown ", sunValid ? sunY : 0.0f);
  if (g_rbFresh.exchange(false) && g_log && cfg.mode)
    g_log("colour: exposure state: adapted %.5f (ours) / %.5f (DCS's, t1[1]) target %.5f, log-avg periphery %.5f focus "
          "%.5f, EC used %+.3f EV; valid %u, DCS's value waited for %.2f s after the last reset",
          g_rbAdapted.load(), g_rbDcs.load(), g_rbTarget.load(), g_rbPeri.load(), g_rbFocus.load(), g_rbEc.load(),
          g_rbValid.load(), g_rbWaited.load());
  {  // R50: glare / night-vision state (only when something used it)
    uint64_t runs[2], cp[4], cm[4];
    for (int e = 0; e < 2; ++e) runs[e] = g_glareRuns[e].exchange(0);
    for (int v = 0; v < 4; ++v) cp[v] = g_projCopied[v].exchange(0), cm[v] = g_projMissing[v].exchange(0);
    const uint64_t big = g_glareTooBig.exchange(0);
    if (g_log && cfg.mode && (runs[0] | runs[1] | cp[0] | cm[0] | big)) {
      const cgrade::ModeParams& lp = cfg.mode == 2 ? cfg.enh : cfg.fix;
      const cgrade::ColorCb lc = cgrade::BuildCb(lp, sunValid, sunY, 0, 0, false);
      g_log("colour: night vision rod share %.2f (adaptation %.4g cd/m2 from the sun), glare %s: runs per eye %llu/%llu, "
            "periphery over 2560 px (coarser first step) %llu, too large %llu; projection copies per view %llu/%llu/%llu/%llu, missing %llu/%llu/%llu/%llu; "
            "read back P00/P11/ox/oy v0 %.3f/%.3f/%+.3f/%+.3f v1 %.3f/%.3f/%+.3f/%+.3f v2 %.3f/%.3f/%+.3f/%+.3f "
            "v3 %.3f/%.3f/%+.3f/%+.3f, eye stamps %.0f/%.0f (-1 = projection not usable)",
            lc.nvW, sunValid ? cgrade::AdaptationCdm2(sunY) : 0.0, lp.glare ? "on" : "off",
            static_cast<unsigned long long>(runs[0]), static_cast<unsigned long long>(runs[1]),
            static_cast<unsigned long long>(g_glareWide.exchange(0)), static_cast<unsigned long long>(big),
            static_cast<unsigned long long>(cp[0]),
            static_cast<unsigned long long>(cp[1]), static_cast<unsigned long long>(cp[2]),
            static_cast<unsigned long long>(cp[3]), static_cast<unsigned long long>(cm[0]),
            static_cast<unsigned long long>(cm[1]), static_cast<unsigned long long>(cm[2]),
            static_cast<unsigned long long>(cm[3]), g_rbProj[0][0].load(), g_rbProj[0][1].load(), g_rbProj[0][2].load(),
            g_rbProj[0][3].load(), g_rbProj[1][0].load(), g_rbProj[1][1].load(), g_rbProj[1][2].load(),
            g_rbProj[1][3].load(), g_rbProj[2][0].load(), g_rbProj[2][1].load(), g_rbProj[2][2].load(),
            g_rbProj[2][3].load(), g_rbProj[3][0].load(), g_rbProj[3][1].load(), g_rbProj[3][2].load(),
            g_rbProj[3][3].load(), g_rbStamp[0].load(), g_rbStamp[1].load());
    }
  }
  if (vrfx::Wanted() && g_log)  // R51
    g_log("vrfx: GazeDof %s: gain %.2f (max %.2f in 10 s), focus %.3f D, pupil %.1f mm; frames %llu, blurred %llu; "
          "releases: saccade %llu, new plane %llu, low confidence %llu, no gaze %llu; prep dispatches %llu, views "
          "without depth %llu / projection %llu / depth still bound %llu / targets %llu. GVision %s: Gy %.2f, loss "
          "%.2f (max %.2f in 10 s), red %.2f, mode %d (DCS G-EFFECT %d)",
          vrfx::g_wantDof.load() ? "on" : "off", g_fxGain.load(), g_fxGainMax.exchange(0), g_fxFocusD.load(),
          g_fxPupil.load(), static_cast<unsigned long long>(g_fxFrames.load()),
          static_cast<unsigned long long>(g_fxBlurFrames.load()), static_cast<unsigned long long>(g_fxSacc.load()),
          static_cast<unsigned long long>(g_fxPlanes.load()), static_cast<unsigned long long>(g_fxLowConf.load()),
          static_cast<unsigned long long>(g_fxNoGaze.load()), static_cast<unsigned long long>(g_fxPrep.exchange(0)),
          static_cast<unsigned long long>(g_fxNoDepth.exchange(0)), static_cast<unsigned long long>(g_fxNoProj.exchange(0)),
          static_cast<unsigned long long>(g_fxDepthBound.exchange(0)),
          static_cast<unsigned long long>(g_fxNoTargets.exchange(0)), vrfx::g_wantGv.load() ? "on" : "off",
          g_fxGz.load(), g_fxLoss.load(), g_fxLossMax.exchange(0), g_fxRed.load(),
          vrfx::EffectiveGvMode(g_fx.p.gvMode, vrfx::g_dcsGEffect.load()), vrfx::g_dcsGEffect.load());
  if (cfg.timing) {
    const uint64_t f = g_timedFrames.exchange(0), lost = g_lostSets.exchange(0);
    const double us = g_gpuUs.exchange(0.0);
    double pv[4];
    for (int v = 0; v < 4; ++v) pv[v] = g_gpuViewUs[v].exchange(0.0);
    if (g_log && f)
      g_log("colour: GPU time of the four tone-map draws (mode %d%s): %.4f ms per frame (views %.4f/%.4f/%.4f/%.4f ms), "
            "%llu frames, %llu sets not ready",
            cfg.mode, cfg.mode ? ", our shader and dispatches included" : ", DCS's shader", us / 1000.0 / f,
            pv[0] / 1000.0 / f, pv[1] / 1000.0 / f, pv[2] / 1000.0 / f, pv[3] / 1000.0 / f,
            static_cast<unsigned long long>(f), static_cast<unsigned long long>(lost));
  }
}

// Payload stop (config thread, after the render-thread hooks are out).
inline void Shutdown() {
  {  // small exact 2: the verdict cache's references on DCS's views
    g_cbOn = false;
    const std::unique_lock<std::mutex> lock(g_cbMu, std::try_to_lock);
    if (lock) CbDropAll();  // taken: left as they are, a leak
  }
  g_symPsReady = 0;  // R95
  g_obj.store(nullptr);
  for (int v = 0; v < 4; ++v) g_fxProjSeen[v] = false, g_fxView[v] = FxViewIn{};  // R51
  IdReset();  // F3: the verdicts' references on DCS's shaders (the render-thread hooks are out)
  g_objStore.Release();
  g_objDev = nullptr;
  if (ID3D11Device* d = g_devSeen.exchange(nullptr)) d->Release();
}
