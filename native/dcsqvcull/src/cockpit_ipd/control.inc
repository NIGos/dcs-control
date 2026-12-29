// Dormant mode; config thread: Configure, Start, Stop, statistics lines
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// R128: dormant mode (render thread; the counters are read by LogStats)
// ---------------------------------------------------------------------------

// One eligible frame in 32 runs the full work (the cost line's reference): a frame-number hash, independent of the
// learner's (OvlLearnFrameH0), so both kinds hold the learner's frames alike.
inline bool DormRefFrame(uint64_t frame) { return ((frame * 0xd6e8feb86659fd93ull) >> 59) == 0; }
std::atomic<uint64_t> g_dormFrames{0}, g_dormEligible{0}, g_dormRefFrames{0};  // since the last cost line
std::atomic<uint64_t> g_dormToDormant{0}, g_dormToActive{0}, g_dormLogSuppressed{0};  // session
std::atomic<int> g_dormLogBudget{10};  // transition lines left in this cost-line window
// The render-thread cost (TSC ticks, the cost line's parts summed) of eligible frames run dormant / in full, session.
std::atomic<uint64_t> g_dormCostTicks{0}, g_dormCostN{0}, g_fullCostTicks{0}, g_fullCostN{0};
// LogStats resets g_cost: odd while it does; a frame across a reset gives no sample.
std::atomic<uint32_t> g_costEpoch{0};
uint32_t g_costEpochSeen = 0;
uint64_t g_costBase = 0;
bool g_costBaseOk = false;
bool g_dormKnown = false, g_dormWasEligible = false;

void DormReset() {
  g_dormKnown = g_dormWasEligible = false;
  g_costBaseOk = false;
  g_dormFrames = g_dormEligible = g_dormRefFrames = 0;
  g_dormToDormant = g_dormToActive = g_dormLogSuppressed = 0;
  g_dormLogBudget = 10;
  g_dormCostTicks = g_dormCostN = g_fullCostTicks = g_fullCostN = 0;
}

// At the end of LatchFrame (the frame's h fixed).
void DormantDecide() {
  Frame& f = g_f;
  bool quiet = true;  // no view moved in the previous frame: no gPrev tail in this one
  for (int t = 0; t < 4 && quiet; ++t) quiet = !NonZero(g_prevDw[t]);
  const bool diag = g_logLeft.load(std::memory_order_relaxed) > 0 || g_prevLogLeft.load(std::memory_order_relaxed) > 0 ||
                    g_dumpActive || g_dumpReq.load(std::memory_order_relaxed) > 0;
  const bool mode1 = g_cfgMode.load(std::memory_order_relaxed) == 1 && !f.observe;
  f.dormEligible = mode1 && !f.off && f.h == 0 && !f.lo.ambiguous && quiet && !diag;
  // The 1-in-32 full-work reference frames exist only to compare cost: with [Log] CostTiming=0 every eligible frame is dormant.
  f.dormRef = f.dormEligible && qvcost::On() && DormRefFrame(g_frame);
  const bool on = g_cfgDormant.load(std::memory_order_relaxed);
  f.dormant = f.dormEligible && on && !f.dormRef;
  if (f.dormEligible) g_dormEligible.fetch_add(1, std::memory_order_relaxed);
  if (f.dormant) g_dormFrames.fetch_add(1, std::memory_order_relaxed);
  if (f.dormRef && on) g_dormRefFrames.fetch_add(1, std::memory_order_relaxed);
  // The transitions (eligible <-> not; a reference frame is no transition), logged within a budget per window.
  if (g_dormKnown && f.dormEligible == g_dormWasEligible) return;
  const bool first = !g_dormKnown;
  g_dormKnown = true;
  g_dormWasEligible = f.dormEligible;
  if (first) return;
  (f.dormEligible ? g_dormToDormant : g_dormToActive).fetch_add(1, std::memory_order_relaxed);
  if (g_dormLogBudget.fetch_sub(1, std::memory_order_relaxed) <= 0) {
    g_dormLogSuppressed.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (f.dormEligible) {
    Log("cockpit ipd: frame %llu: %s (boost scale 1, h 0)", static_cast<unsigned long long>(g_frame),
        on ? "dormant: dual-camera work skipped, overlay render point and learner kept"
           : "unboosted (CockpitIpdDormant=0: full work)");
  } else {
    char why[96];
    if (!mode1)
      snprintf(why, sizeof(why), "observe");
    else if (f.h != 0)
      snprintf(why, sizeof(why), "boost h %.3f mm, scale %.4f", f.h * 1e3, g_lastScale);
    else if (f.lo.ambiguous)
      snprintf(why, sizeof(why), "ambiguous scale step");
    else if (!quiet)
      snprintf(why, sizeof(why), "gPrev tail of the previous frame's shift");
    else
      snprintf(why, sizeof(why), "trace or frame dump");
    Log("cockpit ipd: frame %llu: active (%s)", static_cast<unsigned long long>(g_frame), why);
  }
}

// At the end of EndFrame: the frame's render-thread cost (every part of the cost line) for an eligible frame, by
// kind. The window from the previous frame end: this frame's work before its latch included.
void DormEndFrame(const Frame& f) {
  if (!qvcost::On()) {  // no cost scopes ran: nothing to compare (the first frame after a live switch on starts a new base)
    g_costBaseOk = false;
    return;
  }
  const uint32_t e1 = g_costEpoch.load(std::memory_order_acquire);
  uint64_t sum = 0;
  for (int i = 0; i < kCostParts; ++i) sum += g_cost[i].load(std::memory_order_relaxed);
  const uint32_t e2 = g_costEpoch.load(std::memory_order_acquire);
  const bool ok = g_costBaseOk && !(e1 & 1) && e1 == e2 && e1 == g_costEpochSeen && sum >= g_costBase;
  if (ok && f.latched && f.dormEligible) {
    const uint64_t d = sum - g_costBase;
    if (f.dormant) {
      g_dormCostTicks.fetch_add(d, std::memory_order_relaxed);
      g_dormCostN.fetch_add(1, std::memory_order_relaxed);
    } else {
      g_fullCostTicks.fetch_add(d, std::memory_order_relaxed);
      g_fullCostN.fetch_add(1, std::memory_order_relaxed);
    }
  }
  g_costBase = sum;
  g_costEpochSeen = e2;
  g_costBaseOk = e1 == e2 && !(e2 & 1);
}

// ---------------------------------------------------------------------------
// Control (config thread)
// ---------------------------------------------------------------------------

bool g_refusedLogged = false, g_mismatchLogged = false, g_faultLoggedCk = false;
ULONGLONG g_lastStats = 0;

// From main.cpp each second (before fixdepth::Tick).
void Configure(int mode, bool lighting, bool forward, int logFrames, double shiftMm, bool foreignConfigured,
               int prevLogFrames = 0, bool overlays = true, bool overlayMvp = true, int frameDump = 0,
               int mvpDump = 0, const std::wstring& logDir = std::wstring(), bool overlayRestore = false,
               int frameDumpViews = 0x0C, int overlayPath = kOvlPathCpu) {
  mode = DrainDecide(mode, foreignConfigured);
  g_cfgOvlRestore = overlayRestore;
  g_cfgOvlPath = overlayPath == kOvlPathD3d11 ? kOvlPathD3d11 : kOvlPathCpu;
  g_cfgDumpViews = frameDumpViews;
  g_cfgMode = mode == 1 || mode == 2 ? mode : 0;
  g_cfgLighting = lighting;
  g_cfgForward = forward;
  g_cfgOverlays = overlays;
  g_cfgOvlMvp = overlayMvp;
  g_cfgShiftMm = std::clamp(shiftMm, -40.0, 40.0);
  g_cfgForeign = foreignConfigured;
  if (mode && foreignConfigured && !g_refusedLogged) {
    g_refusedLogged = true;
    Log("cockpit ipd: refused: GPU pass timing (full mode), GPU dedup or the D3D meter is configured (their context-table hooks "
        "would chain with ours)");
  }
  if (!mode || !foreignConfigured) g_refusedLogged = false;
  static int lastLog = 0;
  if (logFrames != lastLog) {
    lastLog = logFrames;
    g_logLeft = std::clamp(logFrames, 0, 600);
  }
  static int lastPrevLog = 0;  // [Perception] CockpitTrueIpdPrevLog: a new value (re)starts the gPrev trace
  if (prevLogFrames != lastPrevLog) {
    lastPrevLog = prevLogFrames;
    g_prevLogLeft = std::clamp(prevLogFrames, 0, 150);
  }
  // [Perception] CockpitTrueIpdMvpDump / CockpitTrueIpdFrameDump: a new value (re)starts the dump.
  if (mvpDump != g_cfgMvpDump.load()) {
    g_cfgMvpDump = mvpDump;
    g_mvpDumpLeft = std::clamp(mvpDump, 0, 2000);
  }
  if (!logDir.empty()) {
    std::lock_guard<std::mutex> lock(g_dumpDirMutex);
    g_dumpBase = logDir + L"cockpit_frames\\";
  }
  if (frameDump != g_cfgFrameDump.load()) {
    g_cfgFrameDump = frameDump;
    g_dumpReq = std::clamp(frameDump, 0, 600);
  }
}

// Configure's mode with the drain: off while correcting (1 -> 0) keeps mode 1 until DrainTick ends the drain.
int DrainDecide(int mode, bool foreignConfigured) {
  const int wanted = mode == 1 || mode == 2 ? mode : 0;
  if (wanted == 0 && (g_cfgMode.load() == 1 || g_draining.load()) && g_on.load() && !foreignConfigured) {
    if (!g_draining.exchange(true)) {
      g_drainDeadline = GetTickCount64() + kDrainMs;
      g_drains++;
      Log("cockpit ipd: CockpitTrueIpd %d asked while correcting: kept on until Depth boost's eye distance is back to "
          "x1 (at most %llu ms)", wanted, static_cast<unsigned long long>(kDrainMs));
    }
    g_drainTo = wanted;
    return 1;
  }
  // Any mode on again ends the drain (review 2026-11-29, item 5: 1 -> 0 -> 2 kept it set, and DrainTick then wrote the
  // drain's 0 over the 2).
  if (wanted != 0 && g_draining.exchange(false)) Log("cockpit ipd: drain ended: CockpitTrueIpd %d again", wanted);
  return mode;
}
// Once per second (fixation_depth.h's Tick, before it reads Wanted): a drain ends once the newest BoostOut record
// the render thread matched applies nothing (scale 1, or no fresh BoostOut at all) or at its deadline.
void DrainTick() {
  if (!g_draining.load()) return;
  const bool applied = g_on.load() && g_dcBoostOk.load(std::memory_order_relaxed) &&
                       g_dcScale.load(std::memory_order_relaxed) > 1.0005f;
  const bool late = GetTickCount64() >= g_drainDeadline.load();
  if (applied && !late) return;
  g_draining = false;
  g_cfgMode = g_drainTo.load();
  Log("cockpit ipd: drain ended (%s): CockpitTrueIpd %d", late ? "deadline" : "Depth boost back to x1",
      g_drainTo.load());
}

// True when the render thread left every path of ours (g_busy drained within 1 s).
bool ObserverOut() {
  gbpass::ObsFn me = &Observer;
  gbpass::g_obs.compare_exchange_strong(me, nullptr);
  for (int i = 0; i < 200 && !NoneInside(); ++i) Sleep(5);
  return NoneInside();
}

// Starts the render-thread paths (fixation_depth.h's Install, or Tick retries).
bool Start() {
  if (g_on.load()) return true;
  if (!Wanted() || g_fault.load()) return false;
  if (gbpass::g_state == 0) {
    g_gbInstallCalls++;
    gbpass::Install();
  }
  if (gbpass::g_state < 0) {
    if (!g_mismatchLogged) Log("cockpit ipd: build mismatch (G-buffer pass execute not hooked); off");
    g_mismatchLogged = true;
    return false;
  }
  if (gbpass::g_state == 0) return false;  // GraphicsCore not loaded yet: retried
  ResetRender();
  InitHelmetVtbl();
  OpenBoost(true);
  OpenAck(true);  // StereoAck (CockpitTrueIpd 1 or 2 only: Start needs Wanted())
  gbpass::g_obs = &Observer;
  if (PathCpu()) ocpu::Install();  // R32 (retried each second while DCS's modules load)
  g_on = true;
  g_starts++;
  Log("cockpit ipd: on (%s; forward cockpit passes %s, lighting split %s, overlay passes %s, overlay path %s%s)",
      Observe() ? "observe: nothing modified" : "cockpit passes at the true eye distance",
      g_cfgForward.load() ? "on" : "off", g_cfgLighting.load() ? "on" : "off", g_cfgOverlays.load() ? "on" : "off",
      PathCpu() ? "cpu (DCS's MVP camera per record)" : "d3d11 (A/B: uploads rewritten, the HUD de-collimated)",
      !PathCpu() && g_cfgOverlays.load() && g_cfgOvlMvp.load() ? ", effect MVPs on" : "");
  return true;
}

// fixation_depth.h's Uninstall, after its boundary callback is drained.
// Clearing g_on, then draining g_busy (the observer, the upload and the
// split-draw hooks count themselves in it before they read g_on), makes the
// render thread leave every object below alone before it is released or reset.
// outerDrained: fixation depth's boundary callback left within its wait (C4: else nothing below is released either).
// False: a call may still be inside (the callback, our observer or upload hooks, an overlay replay): fixation depth
// keeps its objects too and calls this again.
bool Stop(bool outerDrained = true) {
  const bool was = g_on.exchange(false);
  NoteDroppedShift();  // the last frame sent a shift its successor will not correct: a motion reset
  g_draining = false;
  ocpu::Uninstall();  // the replay / filter slots back to DCS's, its hooks drained
  const bool drained = ObserverOut() && outerDrained && ocpu::g_state.load() != ocpu::kStatePass;
  if (drained) {
    CloseBoost();
    CloseAck(g_frame);  // flags 0 once, then unmapped
  } else if (psh::CockpitStereo* b = g_ackView.load()) {
    // C4: the render thread may still read BoostOut / write the ack: both views stay mapped (as the lighting objects
    // below); the layer is told 'off' all the same. A later start reuses them.
    StereoAckWrite(b, StereoAckFields{0, g_frame, QpcNow()});
  }
  if (drained) {
    ReleaseLight();
    ReleaseHelmet();
    ReleaseDumpRing();
    g_dumpActive = false;
    t_lightBusy = false;
    t_cls = kClsNone;
    t_capOnly = false;
    g_restN = 0;
  } else {
    // The render thread is still inside one of our paths (a driver wait in a split draw?): its D3D objects and
    // state are left alone (leaked on purpose) rather than released under it.
    Log("cockpit ipd: the render thread did not leave our hooks within 1 s at the stop; lighting objects and the "
        "Depth boost / stereo ack views kept");
  }
  DumpWorkerStop();  // the queued frame-dump files written first
  g_faultLoggedCk = false;
  if (was) Log("cockpit ipd: off");
  return drained;
}

uint64_t g_costFrames0 = 0;
void LogStats() {
  auto u = [](const std::atomic<uint64_t>& a) { return static_cast<unsigned long long>(a.load()); };
  {
    const double tps = TscPerSec();  // R126: the scopes count TSC ticks
    const uint64_t fr = g_st.frames.load(), nf = fr > g_costFrames0 ? fr - g_costFrames0 : 1;
    double us[kCostParts];
    g_costEpoch.fetch_add(1, std::memory_order_acq_rel);  // R128: odd while the parts are reset
    for (int i = 0; i < kCostParts; ++i) us[i] = g_cost[i].exchange(0) * 1e6 / tps / nf;
    g_costEpoch.fetch_add(1, std::memory_order_acq_rel);
    g_costFrames0 = fr;
    // R128: the window's dormant share; the session's eligible-frame cost run in full (key 0, or the 1-in-32
    // reference frames) against dormant, and the difference per dormant frame and per frame of the window.
    const uint64_t dn = g_dormFrames.exchange(0), en = g_dormEligible.exchange(0), rn = g_dormRefFrames.exchange(0);
    const uint64_t cdN = g_dormCostN.load(), cfN = g_fullCostN.load();
    const double dUs = cdN ? g_dormCostTicks.load() * 1e6 / tps / cdN : 0.0;
    const double fUs = cfN ? g_fullCostTicks.load() * 1e6 / tps / cfN : 0.0;
    const double saved = cdN && cfN ? fUs - dUs : 0.0;
    g_dormLogBudget = 10;
    if (!qvcost::On()) {  // [Log] CostTiming=0 (default): no cost scopes ran, no full-work reference frames
      Log("cockpit ipd: render-thread cost per frame: not timed ([Log] CostTiming=1 times it); MVP scans full %llu "
          "cached %llu; dormant %.1f %% of frames (CockpitIpdDormant=%d; scale 1 frames %llu); transitions to dormant "
          "%llu, to active %llu (lines suppressed %llu)",
          static_cast<unsigned long long>(g_mvpFull.load()), static_cast<unsigned long long>(g_mvpFast.load()),
          100.0 * static_cast<double>(dn) / static_cast<double>(nf), g_cfgDormant.load() ? 1 : 0,
          static_cast<unsigned long long>(en), u(g_dormToDormant), u(g_dormToActive), u(g_dormLogSuppressed));
    } else
    Log("cockpit ipd: render-thread cost per frame: uploads %.0f us, overlay draw hooks %.0f us, G-buffer observer "
        "%.0f us, pass boundaries %.0f us, cpu overlay path (replay / filter hooks, frame end) %.0f us (total %.0f "
        "us); MVP scans full %llu cached %llu; dormant %.1f %% of frames (CockpitIpdDormant=%d; scale 1 frames %llu, "
        "full-work references %llu), saved %.1f us per dormant frame, %.1f us per frame (eligible frames in full "
        "%.1f us n %llu, dormant %.1f us n %llu); transitions to dormant %llu, to active %llu (lines suppressed %llu)",
        us[kCostUpload], us[kCostDraw], us[kCostObserver], us[kCostBoundary], us[kCostOvlCpu],
        us[kCostUpload] + us[kCostDraw] + us[kCostObserver] + us[kCostBoundary] + us[kCostOvlCpu],
        static_cast<unsigned long long>(g_mvpFull.load()),
        static_cast<unsigned long long>(g_mvpFast.load()), 100.0 * static_cast<double>(dn) / static_cast<double>(nf),
        g_cfgDormant.load() ? 1 : 0, static_cast<unsigned long long>(en), static_cast<unsigned long long>(rn), saved,
        saved * static_cast<double>(dn) / static_cast<double>(nf), fUs, static_cast<unsigned long long>(cfN), dUs,
        static_cast<unsigned long long>(cdN), u(g_dormToDormant), u(g_dormToActive), u(g_dormLogSuppressed));
    // Render-thread efficiency round: what its levers did in the window (RtLeanOff bits held off: 0 here).
    static uint64_t scans0 = 0, drop0 = 0, fast0 = 0, tw0 = 0, tq0 = 0;
    const uint64_t scans = g_ownLeanScans.load(), drop = g_ownLeanFar.load(), fast = g_leanDrawPreFast.load();
    const uint64_t tw = d3ds::g_tableWrites.Sum(),
                   tq = d3ds::g_tableQueries.load(std::memory_order_relaxed);
    Log("cockpit ipd: rt lean (RtLeanOff=%u): ownship scans with the prefetch %llu, items dropped before the norm test "
        "%.0f per frame; draws on the masks-only path %.0f per frame; table writes %.0f per frame, of them asking "
        "VirtualQuery %.1f per frame (region cache %s)",
        g_leanOff.load(), static_cast<unsigned long long>(scans - scans0),
        static_cast<double>(drop - drop0) / static_cast<double>(nf), static_cast<double>(fast - fast0) / static_cast<double>(nf),
        static_cast<double>(tw - tw0) / static_cast<double>(nf), static_cast<double>(tq - tq0) / static_cast<double>(nf),
        d3ds::g_tableWriteCache.load(std::memory_order_relaxed) ? "on" : "off");
    scans0 = scans, drop0 = drop, fast0 = fast, tw0 = tw, tq0 = tq;
  }
  const Matcher& m = g_match;
  Log("cockpit ipd: frames %llu patched %llu off(stale %llu scale1 %llu foreign %llu fault %llu inert %llu next %llu "
      "view0 %llu multi %llu big %llu) scale %.3f h %.2fmm k %.4f lag %d match same/fov/lag/test %llu/%llu/%llu/%llu "
      "(ambiguous step %llu: views 1-3 verified %llu, not %llu; while the stereo ack was active %llu) resid "
      "%.2f/%.2fmm bias %.2fmm; latches without a new record: carried %llu, late %llu, dry (h 0) %llu, unboosted by "
      "the measured eye separation (h 0) %llu, not measured %llu (separation vs |C1 - C0| agree %llu, differ %llu); "
      "ambiguous steps decided by it %llu, undecided %llu; records picked by it %llu (changed the lag's %llu, none %llu; "
      "deviation from |C1 - C0| EMA %.4f mm max %.4f mm); early records %llu, phase resyncs %llu; off frames "
      "with the gPrev tail %llu",
      u(g_st.frames), u(g_st.framesPatched), u(g_st.offStale), u(g_st.offScale1), u(g_st.offForeign),
      u(g_st.offFault), u(g_st.offInert), u(g_st.offNext), u(g_st.offView0), u(g_st.offMulti), u(g_st.tooBig),
      g_lastScale, g_lastH * 1e3, m.kEst, m.lag, static_cast<unsigned long long>(m.paths[kPathSame]),
      static_cast<unsigned long long>(m.paths[kPathFov]), static_cast<unsigned long long>(m.paths[kPathLag]),
      static_cast<unsigned long long>(m.paths[kPathTest]), u(g_st.pairAmb), u(g_st.pairAmbVerified),
      u(g_st.pairAmbUnverified), u(g_st.ambAckActive), m.residN ? m.residSum / m.residN : 0.0, m.residMax,
      m.bias * 1e3, u(g_st.carried), u(g_st.carriedLate), u(g_st.offDry), u(g_carriedUnboosted), u(g_carriedNoSep), u(g_cullAgree), u(g_cullDisagree), u(g_ambByCull),
      u(g_ambCullUndecided), u(g_pickMeas), u(g_pickChanged), u(g_pickNone), g_cullDevEma * 1e3, g_cullDevMax * 1e3,
      static_cast<unsigned long long>(m.early),
      static_cast<unsigned long long>(m.resyncs), u(g_st.offTail));
  if (g_st.lineFrames.load())
    Log("cockpit ipd: head-turn compensation: frames with the eye line from the layer %llu, another record's taken before the "
        "frame %llu, only at view 1 %llu (records behind %d); culling line vs C1 - C0 %.3f deg",
        u(g_st.lineFrames), u(g_st.linePicked), u(g_st.lineLate), g_lineBehind, g_cullLineEma * 57.29577951308232);
  Log("cockpit ipd: G-buffer execs %llu (cockpit %llu, not HMD %llu, other tag %llu, no identity %llu) passes "
      "gb/fwd %llu/%llu (forward passes %llu, not armed %llu, nested %llu, handed over %llu) uploads %llu patched %llu observed %llu tail %llu "
      "restored %llu; skipped: partialBox %llu sub %llu big %llu unknown %llu selfchk %llu (camera far %llu) no "
      "upload %llu ambiguous %llu restFull %llu fwdFail %llu (not armed %llu, arm lost %llu, unpatched %llu); stencil ok %llu mismatch %llu world40 %llu; legacy prev VP exact-equality (not a fault; the gPrevFrameViewProj line is the check) equal "
      "%llu differ %llu; boost reads %llu torn %llu dry %llu, gaze %llu; lightSplit %llu lightSkip %llu (no copy %llu) "
      "arms %llu; uploads from another thread %llu",
      u(g_st.gbExecs), u(g_st.ckExecs), u(g_st.ckNotHmd), u(g_st.tagOther), u(g_st.idFail), u(g_st.gbPatched),
      u(g_st.fwdPatched), u(g_st.fwdPasses), u(g_st.fwdNoArm), u(g_st.fwdNested), u(g_st.fwdHandover), u(g_st.uploadsSeen), u(g_st.patched),
      u(g_st.observed), u(g_st.tail), u(g_st.restored), u(g_st.partialBox), u(g_st.subNz), u(g_st.bigSrc),
      u(g_st.unknownBuf), u(g_st.selfFail), u(g_st.camFar), u(g_st.failNoUpload), u(g_st.ambiguous),
      u(g_st.restFull), u(g_st.fwdFail), u(g_st.fwdFailNoArm), u(g_st.fwdFailArmLost), u(g_st.fwdFailUnpatched), u(g_st.stencilOk), u(g_st.stencilMismatch), u(g_st.stencilWorld),
      u(g_st.prevOk), u(g_st.prevBad), u(g_st.boostReads), u(g_st.boostTorn), u(g_st.offDry), u(g_st.gazeReads),
      u(g_st.lightSplit), u(g_st.lightSkip), u(g_st.lightNoCopy),
      u(g_st.lightArms), u(g_st.usOtherThread));
  Log("cockpit ipd: gPrevFrameViewProj: camera of its eye ok %llu bad %llu (reference %llu, no store %llu, no "
      "centre %llu), store mismatch %llu, gated %llu, frames off %llu (%s); reference explained by gOrigin delta "
      "k0/+1/-1/none %llu/%llu/%llu/%llu; gPrevFrameTransform = VPI*PVP %llu other %llu (alt map used %llu); "
      "recorded-only uploads %llu",
      u(g_st.relOk), u(g_st.relBad), u(g_st.relRef), u(g_st.relNoStore), u(g_st.relNoCentre), u(g_st.storeMis),
      u(g_st.prevGate), u(g_st.offPrevRel), g_relRefuted ? "refuted now" : "established", u(g_st.rebase[0]),
      u(g_st.rebase[1]), u(g_st.rebase[2]), u(g_st.rebase[3]), u(g_st.xfStd), u(g_st.xfOther), u(g_st.xfAlt),
      u(g_st.capOnly));
  Log("cockpit ipd: lighting per view-frame: G-buffer moved but cockpit lit from the boosted eye %llu (no depth "
      "%llu, arm not obtained %llu, draws not split with DCS's b7 %llu); lighting b7 forwarded at the true eye %llu, "
      "draws not seen %llu (with the true eye's b7 bound %llu); passes with > 1 draw %llu%s; overlays %s: passes "
      "%llu (not armed %llu, nested %llu, failed %llu, no cPerView upload %llu, upload entries lost %llu) cPerView "
      "uploads %llu patched %llu other camera %llu; probe of their other constant buffers %llu: MVP of the view's "
      "camera %llu, its VP %llu; stereo ack drops %llu (BoostOut %llu, health %llu, paused %llu)",
      u(g_st.lightMiss), u(g_st.lightNoDepth), u(g_st.lightArmFail), u(g_st.lightUnsplit), u(g_st.lightFwd),
      u(g_st.lightNoDraw), u(g_st.lightNoDrawTrue), u(g_st.lightMulti), g_lightMultiSeen ? " (seen)" : "",
      !g_cfgOverlays.load() ? "off" : g_ovlInert.load() ? "INERT" : "on", u(g_st.ovlPasses), u(g_st.ovlNoArm),
      u(g_st.ovlNested), u(g_st.ovlFail), u(g_st.ovlNoUpload), u(g_st.ovlArmLost), u(g_st.ovlUploads),
      u(g_st.ovlPatched), u(g_st.ovlOtherCam), u(g_st.ovlProbe), u(g_st.ovlProbeMvp), u(g_st.ovlProbeVp),
      u(g_st.ackDrops), u(g_st.ackDropBoost), u(g_st.ackDropHealth), u(g_st.ackDropPause));
  Log("cockpit ipd: helmet models %s: passes with helmet items %llu, items %llu (last anchored to the %s eye), "
      "switches %llu, refused %llu (view failed); helmet instances seen without an anchor (off the head, or no same-frame eye pair yet) %llu, head-centred %llu; passes "
      "without a same-frame eye pair (anchor reused) %llu, anchors set without one (no pair for %llu frames, the 0.7.2 "
      "rule) %llu; materials named %d",
      g_cfgHelmet.load() ? "on" : "off", u(g_helmetLists), u(g_helmetItems),
      g_helmetLastAnchor.load() == 1 ? "right" : g_helmetLastAnchor.load() == 0 ? "left" : "-", u(g_helmetSwitches),
      u(g_helmetRefused), u(g_helmetFar), u(g_helmetHeadCentred), u(g_helmetStalePasses),
      static_cast<unsigned long long>(kHelmetPairWait), u(g_helmetFallbackAnchors), g_helmetMatN);
  Log("cockpit ipd: ownship %s: %s%s%s; passes moved %llu (transparent %llu), items %llu, switches %llu, no upload to "
      "switch %llu (from the view's cockpit struct %llu), re-uploads under a switch %llu, tail %llu; locks %llu unlocks "
      "%llu; recorder stepped aside %llu executions, jobs not started %llu; stage 2: requests %llu, recorded "
      "executions %llu (items %llu in %llu runs, %llu of them from command lists), stage-1 fallbacks %llu (outside the "
      "recorder's executions %llu, drawn stock anyway %llu, a ready job built for another instance %llu; no key %llu), "
      "unused %llu, idle switches %llu; switch-ins %llu, of a struct not bound at VS b7 then %llu (the bound one "
      "switched instead %llu); unlocks by a mission or slot event %llu, after a scene cut %llu; mounted models "
      "(scene graph) %s: last group %u, largest %u, recorded observations %llu (airframe node from DCS's layout %llu), "
      "groups over the cap (root alone) %llu, asked with an older frame heap %llu; view 0 near the eyes: airframe items "
      "%u, other model instances within %.0f m %u (largest %u)%s; rigid-follow models %u (largest %u, joins %llu, leaves "
      "%llu, of them not seen %llu, joined again at their place %llu, joined in slow flight by a turn or "
      "climb %llu, frames without a rigid reference %llu, radius %.1f m)",
      g_cfgOwnship.load() == 2 ? "stage 2" : g_cfgOwnship.load() ? "stage 1" : "off", g_ownLocked.load() ? "locked " : "not locked",
      g_ownLocked.load() ? g_own.path : "", g_ownLocked.load() ? "" : "", u(g_ownPasses), u(g_ownFwdPasses),
      u(g_ownItems), u(g_ownSwitches), u(g_ownNoSrc), u(g_ownFromCockpit), u(g_ownReupload), u(g_ownTail), u(g_ownLocks),
      u(g_ownUnlocks), u(gbrec::g_ownAsidePasses), u(gbrec::g_ownAsideJobsSkipped), u(g_own2Passes),
      u(gbrec::g_own2Live), u(gbrec::g_own2Items), u(gbrec::g_own2Runs), u(gbrec::g_own2RecItems),
      u(gbrec::g_own2Fallback), u(gbrec::g_own2FbWhy[gbrec::kOwnFbScope]), u(gbrec::g_own2FbWhy[gbrec::kOwnFbStock]),
      u(gbrec::g_own2FbWhy[gbrec::kOwnFbKey]), u(gbrec::g_own2NoKey), u(g_own2Unused), u(g_ownSwitchIdle),
      u(gbrec::g_ownSwIn), u(gbrec::g_ownSwBoundDiff), u(g_ownSwRetarget), u(g_ownEventUnlocks), u(g_ownCutUnlocks),
      ownattach::g_enabled.load() ? "on" : "off", ownattach::g_lastCount.load(), ownattach::g_maxCount.load(),
      u(ownattach::g_records), u(ownattach::g_rootByLayout), u(ownattach::g_capped), u(ownattach::g_staleEpoch),
      g_ownItemsLast.load(), kOwnNearDist, g_ownNearLast.load(), g_ownNearMax.load(),
      g_ownNearOff.load() ? " (OFF after a fault)" : "", ownattach::g_rigidLast.load(),
      ownattach::g_rigidMax.load(), static_cast<unsigned long long>(g_rigid.joins),
      static_cast<unsigned long long>(g_rigid.leaves), static_cast<unsigned long long>(g_rigid.forgotten),
      static_cast<unsigned long long>(g_rigid.recalled), static_cast<unsigned long long>(g_rigid.aloft),
      static_cast<unsigned long long>(g_rigid.skipped), g_rigid.Radius());
  Log("cockpit ipd: overlay MVPs %s: effect uploads examined %llu = patched %llu (%llu matrices, %llu with a "
      "refused one too) + observed %llu + no MVP of the view's camera %llu + only refused matrices %llu + restore "
      "full %llu + too big %llu; sub %llu; matrices refused %llu, patched far (> 100 km) %llu; overlay passes with "
      "none patched %llu; context-table toggles in our arms %llu (in overlay passes %llu), normalized %llu (at an arm "
      "%llu); overlay draw probe: passes %llu, draws %llu, upload entries lost at a draw %llu, draws with an effect "
      "buffer restored and not uploaded again %llu (passes %llu), upload entries found switched mid-pass %llu, "
      "constant-buffer Maps %llu; toggle points from another thread %llu; stereo ack held %llu frames (gaps "
      "bridged %llu)",
      !g_cfgOverlays.load() || !g_cfgOvlMvp.load() ? "off" : "on", u(g_st.mvpSeen), u(g_st.mvpPatched),
      u(g_st.mvpMatrices), u(g_st.mvpMixed), u(g_st.mvpObserved), u(g_st.mvpNone), u(g_st.mvpImplOnly),
      u(g_st.mvpRestFull), u(g_st.mvpBig), u(g_st.mvpSub), u(g_st.mvpRejMatrices), u(g_st.mvpFar),
      u(g_st.mvpPassNone), u(g_st.tblToggles), u(g_st.ovlToggles), u(g_st.tblNormalized), u(g_st.tblNormArm),
      u(g_st.ovlProbePasses), u(g_st.ovlProbeDraws), u(g_st.ovlDrawSlotLost), u(g_st.ovlStaleDraws),
      u(g_st.ovlStalePasses), u(g_st.ovlMidLoss), u(g_st.ovlMapCb), u(g_st.tpOtherThread), u(g_st.ackHeld),
      u(g_st.ackBridged));
  Log("cockpit ipd: toggle points: arms found normal-not-ours and repaired %llu; observer arms lost %llu; overlay "
      "passes armed at h 0 for the learner %llu",
      u(g_st.tpNormalRepair), u(g_st.ovlObsLost), u(g_st.ovlLearnPasses));
  ocpu::LogStats();
}

// DcsQvCull_DualCameraStatus (loader export; bits in loader_api.h and
// status_word.h's PackDualCamera). The payload's worker, about once per second.
struct DualRate {
  uint64_t last = 0;
  ULONGLONG lastMs = 0;
  bool have = false;
  uint64_t lastCk = 0;  // R62: g_dcCockpitFrames at the previous call
  bool haveCk = false;
};
DualRate g_dcRate;
uint64_t DualCameraStatusNow() {
  const int mode = g_cfgMode.load();
  if (mode != 1 && mode != 2) {
    g_dcRate = DualRate{};
    return 0;
  }
  // Frames patched in the last second (the delta since the previous call, per second).
  const uint64_t cur = g_st.framesPatched.load();
  const ULONGLONG nowMs = GetTickCount64();
  uint32_t perSec = 0;
  if (g_dcRate.have && cur >= g_dcRate.last)
    perSec = ::qvstatus::RatePerSecond(cur - g_dcRate.last, nowMs - g_dcRate.lastMs);
  g_dcRate.last = cur;
  g_dcRate.lastMs = nowMs;
  g_dcRate.have = true;
  // The render thread's last frame, when it ended less than 200 ms ago.
  LARGE_INTEGER fq;
  QueryPerformanceFrequency(&fq);
  const int64_t last = g_dcQpc.load(std::memory_order_acquire);
  const bool recent = g_on.load() && last != 0 && QpcNow() - last < fq.QuadPart / 5;
  const bool boostOk = recent && g_dcBoostOk.load(std::memory_order_relaxed);
  const double scale = boostOk ? g_dcScale.load(std::memory_order_relaxed) : 0.0;
  const bool paused = g_userOff.load();
  // R62: ON when the last frame or a frame of the last second was patched (the last frame alone flickered "no dual
  // camera" on the panel whenever the one sampled frame was gated: camera cut, gPrev check).
  const bool on = mode == 1 && recent && !paused && Active() &&
                  (g_dcPatched.load(std::memory_order_relaxed) || perSec > 0);
  const bool waiting = !boostOk || !(std::fabs(scale - 1.0) >= 1e-3);
  // R62: no cockpit pass in the last frame nor in the last second (external view): not a failure (status_word.h
  // bit 5); the panel warned "no dual camera" in amber for the whole external view.
  const uint64_t ckCur = g_dcCockpitFrames.load(std::memory_order_relaxed);
  const bool cockpitInSecond = g_dcRate.haveCk && ckCur != g_dcRate.lastCk;
  g_dcRate.lastCk = ckCur;
  g_dcRate.haveCk = true;
  const bool noCockpit = mode == 1 && recent && !paused && !g_dcCockpit.load(std::memory_order_relaxed) &&
                         !cockpitInSecond;
  return ::qvstatus::PackDualCamera(true, on, paused, waiting, mode == 2, scale, perSec, noCockpit);
}

// fixation_depth.h's Tick, each second while the option is wanted.
void TickCfg() {
  if (!g_on.load()) Start();
  // A fault (ours, or fixation_depth.h's) makes Active() false: nothing is
  // patched, split or classified any more. g_on stays set (and the gbpass
  // observer in) so the render thread still closes a pass that was open at the
  // fault (restore, disarm); Stop clears it at the uninstall.
  if ((g_fault.load() || ::fixdepth::g_fault.load()) && g_on.load() && !g_faultLoggedCk) {
    g_faultLoggedCk = true;
    Log(g_fault.load() ? "cockpit ipd: fault latched; off until the payload reloads"
                       : "cockpit ipd: off (fixation depth fault latched) until the payload reloads");
  }
  if (g_on.load() && Active()) OpenBoost();
  if (g_on.load()) OpenAck();  // retried while it could not be created
  // DCS's modules loaded, or hooks kept by an uninstall whose replay outlived the drain (taken back once it ended).
  if (g_on.load() && Active() && PathCpu() && ocpu::NeedsInstall()) ocpu::Install();
  std::vector<std::string> tl;
  {
    std::lock_guard<std::mutex> lock(g_traceMutex);
    tl.swap(g_trace);
  }
  for (const std::string& l : tl) Log("cockpit ipd trace: %s", l.c_str());
  const ULONGLONG now = GetTickCount64();
  if (g_on.load() && now - g_lastStats >= 10000) {
    if (g_lastStats) LogStats();
    g_lastStats = now;
  }
}

// 0.7: Sharp HUD without the dual camera. The symbology export (symbology.h) needs only the record render point of
// ovl_cpu.h (RenderObject::render inside DCS's overlay replay, with the replay's end), not the boosted eye. With
// CockpitTrueIpd=0 fixation_depth.h's Tick calls this each second while SymbologyExport (with the mask) is wanted:
// ocpu's hooks go in on their own and only pass through (ReplayBegin needs g_on, which stays false: no record is
// decided, moved or sampled; the filters see no open replay). Taken out by Stop, at fixation_depth.h's uninstall
// (any change of the outputs: SymbologyExport off, CockpitTrueIpd on).
std::atomic<uint64_t> g_symOnlyInstalls{0};
void TickSymbologyOnly() {
  if (g_on.load() || Wanted() || !ocpu::NeedsInstall()) return;
  if (ocpu::Install()) {
    g_symOnlyInstalls++;
    Log("cockpit ipd overlays (cpu): installed for Sharp HUD alone (no dual camera): the hooks pass DCS's records "
        "through and only report them to the symbology export");
  }
}
