void PerfOnToggle(bool off) { perfmon::OnToggle(off); }

void StartBench() {
  if (g_perceptionOnly.load()) return;  // no benchmark or suite in PerceptionOnly
  if (g_benchRunningFlag.exchange(true)) return;
  perfmon::GovForBench();  // stage 0: the benchmark measures the features as configured
  HANDLE t = CreateThread(nullptr, 0, qvexit::Thread<SuiteThread>, nullptr, 0, nullptr);
  if (t)
    CloseHandle(t);
  else
    g_benchRunningFlag = false;
}

// [Perception] CockpitTrueIpdOwnship as applied. Stage 2 hands the ownship
// executions to the G-buffer recorder (gb_rec.h), which PerceptionOnly never
// installs: there it runs as stage 1 (cockpit_ipd.h OwnBegin; its GbBegin
// also takes stage 1 whenever gbrec::Active() is false), logged once.
int OwnshipMode(int configured, bool perceptionOnly) {
  if (configured != 2 || !perceptionOnly) return configured;
  static bool logged = false;
  if (!logged) Log("cockpit ipd: CockpitTrueIpdOwnship=2 runs as stage 1 (perception only: no G-buffer recorder)");
  logged = true;
  return 1;
}

// [D3D] RtLeanOff's bits applied: plain flag stores only (the worker's second, or a frame-block A/B's arm switch on the
// render thread). Bit 4096's hook variant is swapped by texbind::ApplyVariant in ConfigurePerception, never here.
void ApplyRtLeanOffBits(uint32_t bits) {
  fixdepth::ckipd::SetRtLeanOff(bits);
  // rt-audit 2026-12-05 (A_RENDERTHREAD.md levers 1 and 2): 4 / 8 the G-buffer probe's VS memo and back-off, 16 the
  // table-write region cache.
  gbrec::g_probeLeanOff.store(bits & (gbrec::kLeanVsMemo | gbrec::kLeanBackoff), std::memory_order_relaxed);
  d3ds::g_tableWriteCache.store((bits & d3ds::kLeanTableWrite) == 0, std::memory_order_relaxed);
  // Small render-thread round (2026-12-06, config.inc kSr*): 32 mask replay save, 64 texture-check prefetch, 128 pass
  // record cache, 256 pass name compare in place; small RT 2 (kSr2*): 512 command lists released off the render
  // thread, 1024 observer lanes, 2048 DrawPre counters; 8192 mask replay reuse.
  SetSmallRtOff(bits);
  // Payload hygiene (config.inc kSr4*): 16384 the idle log writer woken by queued lines (qvalog's own flag: log.inc
  // comes before config.inc).
  qvalog::g_kickOn.store(SmallRt(kSr4LogKick), std::memory_order_relaxed);
  // Prefilter size cache (config.inc kSr5*): 32768.
  vbsp::g_sizeCacheLeanOff.store((bits & kSr5PrefilterSize) != 0, std::memory_order_relaxed);
}
// frame_ab.h: a frame-block A/B's arm value, on the render thread at an arm switch.
void FrameAbApply(int lever, uint32_t value) {
  if (lever == frameab::kLeverRtLeanOff) ApplyRtLeanOffBits(value);
}

// The worker's per-second perception steps (with PerceptionOnly=1 the only
// ones that install anything). Cockpit at the true eye distance (R31) is
// configured before fixdepth::Tick, which installs it.
// Whether a gaze reader is alive: the pupil shift layer's GazeOut block (fixdepth::GazeName) exists and its seq changed
// within the last 10 s. Opened read-only from the worker tick (a block the engine created itself counts the same).
bool GazeConsumerAliveAt(uint64_t seq, ULONGLONG now, uint64_t* lastSeq, ULONGLONG* lastChange) {
  if (seq != 0 && seq != *lastSeq) {
    *lastSeq = seq;
    *lastChange = now;
  }
  return *lastChange != 0 && now - *lastChange < 10000;
}
// Offline tests: 1 a reader is assumed (no pupil shift layer runs there), 0 none; -1 the real GazeOut block.
std::atomic<int> g_testGazeReader{-1};
bool GazeConsumerAlive() {
  if (const int t = g_testGazeReader.load(std::memory_order_relaxed); t >= 0) return t == 1;
  static HANDLE map = nullptr;
  static const volatile uint64_t* seq = nullptr;
  static uint64_t lastSeq = 0;
  static ULONGLONG lastChange = 0, lastTry = 0;
  const ULONGLONG now = GetTickCount64();
  if (!seq && now - lastTry >= 1000) {
    lastTry = now;
    map = OpenFileMappingW(FILE_MAP_READ, FALSE, fixdepth::GazeName().c_str());
    if (map) {
      seq = static_cast<const volatile uint64_t*>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, sizeof(uint64_t)));
      if (!seq) {
        CloseHandle(map);
        map = nullptr;
      }
    }
  }
  const bool alive = GazeConsumerAliveAt(seq ? *seq : 0, now, &lastSeq, &lastChange);
  static int logged = -1;
  if (logged != (alive ? 1 : 0) && g_cfg.fixationDepth) {
    logged = alive ? 1 : 0;
    Log("fixation depth: %s", alive ? "a gaze reader is publishing: the cone runs" : "no gaze reader (no GazeOut for 10 s): the cone pauses");
  }
  return alive;
}

void ConfigurePerception() {
  scenecut::Tick(g_cfg.sceneCutReset);
  qvagl::Configure(g_cfg.altitudeExport);  // Depth boost's low-altitude gate
  fixdepth::ckipd::Configure(g_cfg.cockpitTrueIpd, g_cfg.cockpitTrueIpdLighting, g_cfg.cockpitTrueIpdForward,
                             g_cfg.cockpitTrueIpdLog, g_cfg.cockpitTrueIpdTestShiftMm,
                             // audit 2026-12-14 Codex 1.6 B: only GPU pass timing's full mode hooks the context
                             // table; its timestamps mode leaves cockpit ipd as in an untimed flight
                             g_cfg.d3dMeter || GpuTimingHooksContext(g_cfg.suiteGpuPassTiming, g_cfg.suiteGpuPassTimingMode),
                             g_cfg.cockpitTrueIpdPrevLog, g_cfg.cockpitTrueIpdOverlays,
                             g_cfg.cockpitTrueIpdOverlayMvp, g_cfg.cockpitTrueIpdFrameDump,
                             g_cfg.cockpitTrueIpdMvpDump, g_dir, g_cfg.cockpitTrueIpdOverlayRestore,
                             g_cfg.cockpitTrueIpdFrameDumpViews, g_cfg.cockpitTrueIpdOverlayPath);
  fixdepth::ckipd::g_cfgHelmet = g_cfg.cockpitTrueIpdHelmet;
  const int ownship = OwnshipMode(g_cfg.cockpitTrueIpdOwnship, g_perceptionOnly.load());
  fixdepth::ckipd::SetOwnship(ownship);
  static bool attachmentHook = false;
  if (ownship && !attachmentHook) {
    const HMODULE objects = GetModuleHandleW(L"edObjects.dll");
    const auto parent = objects ? reinterpret_cast<ownattach::ParentFn>(
        GetProcAddress(objects, "?Parent@viObjectNode@@QEBAPEAV1@XZ")) : nullptr;
    if (parent && frameheap::Install() && mtiming::Install()) {
      ownattach::g_parent = parent;
      attachmentHook = true;
      Log("cockpit ipd: mounted-model ownership available from DCS's scene graph");
    } else {
      static bool logged = false;  // tried again only when the configuration is read again (not on a timer); logged once
      if (!logged && objects)
        Log("cockpit ipd: mounted-model ownership unavailable (%s); stores and pylons stay at DCS's camera",
            !parent ? "viObjectNode::Parent not exported" : "frame heap or NGModel parse hook not installed");
      logged = logged || objects;
    }
  }
  ownattach::g_enabled.store(ownship != 0 && attachmentHook, std::memory_order_release);
  fixdepth::ckipd::SetDormant(g_cfg.cockpitIpdDormant);  // R128: [Perception] CockpitIpdDormant
  fixdepth::ckipd::SetLearnSparse(g_cfg.cockpitIpdLearnSparse && !g_engineOff.load());  // [D3D] CockpitIpdLearnSparse
  // Small exact lever R3: [Perception] CockpitTrueIpdOwnshipOneRead; [D3D] SmallExactOff (the A/B) holds it off.
  fixdepth::ckipd::SetOwnOneRead(g_cfg.cockpitTrueIpdOwnshipOneRead && !g_cfg.smallExactOff);
  // Render-thread efficiency round: [D3D] RtLeanOff (the A/B's kill bits; logged when it changes). While a frame-block
  // A/B ([Bench] FrameAb, frame_ab.inc) alternates it, the run applies it per frame block on the render thread instead.
  {
    static uint32_t logged = ~0u;
    if (!frameab::g_ownsRtLean.load(std::memory_order_acquire)) ApplyRtLeanOffBits(g_cfg.rtLeanOff);
    // Small RT 2 (config.inc kSr2*): 4096 texture-bind one flag load (the hook variant swapped here; a frame-block A/B
    // holds this bit at its configured value); [D3D] SmallRt2Timing its scopes.
    srt2::g_timing.store(g_cfg.smallRt2Timing, std::memory_order_relaxed);
    texbind::ApplyVariant();
    if (logged != g_cfg.rtLeanOff) {
      if (logged != ~0u || g_cfg.rtLeanOff)
        Log("rt lean: RtLeanOff=%u (ownship scan prefetch %s, masks-only draw path %s, G-buffer probe VS memo %s, "
            "G-buffer probe back-off %s, table-write region cache %s, mask replay save %s, texture-check prefetch %s, "
            "pass record cache %s, pass name compare %s, command lists off the render thread %s, observer lanes %s, "
            "DrawPre counters %s, texture-bind flags %s, mask replay reuse %s, log writer kick %s, prefilter size cache %s)",
            g_cfg.rtLeanOff, (g_cfg.rtLeanOff & 1) ? "off" : "on", (g_cfg.rtLeanOff & 2) ? "off" : "on",
            (g_cfg.rtLeanOff & 4) ? "off" : "on", (g_cfg.rtLeanOff & 8) ? "off" : "on",
            (g_cfg.rtLeanOff & 16) ? "off" : "on", (g_cfg.rtLeanOff & kSrMaskSave) ? "off" : "on",
            (g_cfg.rtLeanOff & kSrTexPrefetch) ? "off" : "on", (g_cfg.rtLeanOff & kSrPassRec) ? "off" : "on",
            (g_cfg.rtLeanOff & kSrPassIs) ? "off" : "on", (g_cfg.rtLeanOff & kSr2ClRelease) ? "off" : "on",
            (g_cfg.rtLeanOff & kSr2ObsLane) ? "off" : "on", (g_cfg.rtLeanOff & kSr2VbCount) ? "off" : "on",
            (g_cfg.rtLeanOff & kSr2TexFlags) ? "off" : "on", (g_cfg.rtLeanOff & kSr3MaskReplay) ? "off" : "on",
            (g_cfg.rtLeanOff & kSr4LogKick) ? "off" : "on", (g_cfg.rtLeanOff & kSr5PrefilterSize) ? "off" : "on");
      logged = g_cfg.rtLeanOff;
    }
  }
  // Small payload savings (config.inc kPl*): [D3D] PayloadLean, live; like RtLeanOff the engine kill switch leaves it
  // (a part inside a lever the switch turns off stops with that lever). Logged when it changes.
  {
    static int logged = 0;
    SetPayloadLean(PayloadLeanBits(g_cfg.payloadLean));
    if (logged != g_cfg.payloadLean) {
      logged = g_cfg.payloadLean;
      const uint32_t b = g_payloadLean.load(std::memory_order_relaxed);
      Log("payload lean: PayloadLean=%d (hook counts per thread %s, material check prefetch %s, G-buffer observer early leave %s, "
          "recorder event calls %s, one texture check per segment %s, buffer guard counts per thread %s)",
          g_cfg.payloadLean, (b & kPlBusy) ? "on" : "off", (b & kPlPrefetch) ? "on" : "off",
          (b & kPlObserver) ? "on" : "off", (b & kPlEvents) ? "on" : "off", (b & kPlOneCheck) ? "on" : "off",
          (b & kPlGuard) ? "on" : "off");
    }
  }
  {
    static int logged = 0;
    SetHookLean(HookLeanBits(g_cfg.hookLean));
    if (logged != g_cfg.hookLean) {
      logged = g_cfg.hookLean;
      const uint32_t b = g_hookLean.load(std::memory_order_relaxed);
      Log("hook lean: HookLean=%d (upload statistics %s, other locks %s, one upload chain %s; PayloadLean's own counts %s)", g_cfg.hookLean, (b & kHlCounts) ? "on" : "off",
          (b & kHlLocks) ? "on" : "off", (b & kHlChain) ? "on" : "off", PayloadLean(kPlBusy) ? "on" : "off");
    }
  }
}
void TickFixationDepth() {
  // R65: the cockpit mask export rides on fixation depth's callback (fixdepth::Tick installs it).
  // R69: its depth companion first (CockpitDepthExport needs CockpitMaskExport; without it nothing is mapped).
  {
    static bool loggedNoMask = false;
    if (g_cfg.cockpitDepthExport && !g_cfg.cockpitMaskExport && !loggedNoMask) {
      loggedNoMask = true;
      Log("config: [Perception] CockpitDepthExport=1 needs CockpitMaskExport=1; depth companion off");
    }
    fixdepth::cmask::ConfigureDepth(g_cfg.cockpitDepthExport && g_cfg.cockpitMaskExport, g_cfg.cockpitDepthDump);
    // R70: the motion companion (CockpitMotionExport needs CockpitMaskExport; independent of the depth).
    static bool loggedNoMaskMv = false;
    if (g_cfg.cockpitMotionExport && !g_cfg.cockpitMaskExport && !loggedNoMaskMv) {
      loggedNoMaskMv = true;
      Log("config: [Perception] CockpitMotionExport=1 needs CockpitMaskExport=1; motion companion off");
    }
    // Motion contract revision 4: CockpitMotionFocus / CockpitMotionDepth act only with the motion companion.
    static bool loggedNoMotion = false;
    if ((g_cfg.cockpitMotionFocus || g_cfg.cockpitMotionDepth) && !(g_cfg.cockpitMotionExport && g_cfg.cockpitMaskExport) &&
        !loggedNoMotion) {
      loggedNoMotion = true;
      Log("config: [Perception] CockpitMotionFocus / CockpitMotionDepth need CockpitMotionExport=1 (and "
          "CockpitMaskExport=1); off");
    }
    fixdepth::cmask::ConfigureMotion(g_cfg.cockpitMotionExport && g_cfg.cockpitMaskExport, g_cfg.cockpitMotionClass,
                                     g_cfg.cockpitMotionDump, g_cfg.cockpitMotionFocus, g_cfg.cockpitMotionDepth,
                                     g_cfg.cockpitMotionFocusAssumeJitterFree);
    // R71: the frame-generation fixture dump (dev folder in dev mode; a new value > 0 starts a session).
    fixdepth::cmask::ConfigureFg(g_cfg.cockpitMaskExport ? g_cfg.cockpitFgDump : 0, g_devDir.empty() ? g_dir : g_devDir);
    // R95: the symbology emission companion (SymbologyExport needs CockpitMaskExport).
    static bool loggedNoMaskSym = false;
    if (g_cfg.symbologyExport && !g_cfg.cockpitMaskExport && !loggedNoMaskSym) {
      loggedNoMaskSym = true;
      Log("config: [Perception] SymbologyExport=1 needs CockpitMaskExport=1; symbology companion off");
    }
    fixdepth::cmask::ConfigureSymbology(g_cfg.symbologyExport && g_cfg.cockpitMaskExport, g_cfg.symbologyAlpha,
                                        g_cfg.symbologyPublishAlways, g_cfg.symbologyHelmetOnly);
  }
  fixdepth::cmask::Configure(g_cfg.cockpitMaskExport, g_cfg.cockpitMaskDivisor, g_cfg.cockpitMaskViews,
                             g_cfg.cockpitMaskNearM, g_cfg.cockpitMaskDilate, g_cfg.cockpitMaskDump, g_cfg.cockpitMaskLog,
                             g_devDir.empty() ? g_dir : g_devDir);
  // R51: GazeDof needs FixationDepth's published cone (DepthIn): [VrFx] GazeDof turns it on by itself.
  // Perception audit 2026-11-28: FixationDepth's cone runs only while its reader, the pupil shift layer, publishes a
  // gaze (GazeOut changed in the last 10 s); a test gaze (FixationTestGaze) or GazeDof keeps it on regardless.
  // Review 2026-11-29 (2): the reader only pauses the sampling (fixdepth::g_coneReader); the install follows the
  // config alone, so a gap of the reader never reinstalls fixation depth or restarts the dual camera.
  const bool wantDof = vrfx::g_wantDof.load();
  const bool coneConsumer = g_cfg.fixationTestGaze.empty() ? GazeConsumerAlive() : true;
  fixdepth::g_coneReader = coneConsumer || wantDof;
  fixdepth::Tick(g_cfg.fixationDepth || wantDof, g_cfg.depthGrid, g_cfg.fixationDepthVerify, g_cfg.fixationTestGaze.c_str(),
                 g_cfg.fixationDepthDump, g_devDir.empty() ? g_dir : g_devDir, g_cfg.farDepthExport,
                 g_cfg.farDepthSlots, g_cfg.farDepthLogProj, g_cfg.farDepthPreOverlay, g_cfg.farDepthOverlayTrace,
                 g_cfg.farDepthPostOverlay, g_cfg.farDepthCoverageMode, g_cfg.farDepthOverlayMask);
  fixdepth::fdexport::g_maskInPlace = g_cfg.farDepthMaskPostInPlace;
  fixdepth::dxtrim::g_afterSec = g_cfg.devTrimAfterFlySec;  // f7 vram-engine item H  // f7 vram-engine (far_depth.h 5g)
}

