// R142 (docs/research/R142_live_reload.md): the ini's keys at the last reload (ini_diff.h), what the last reload
// changed, and the frame-time captures armed by reloads ([Log] ReloadFrameTimes, default 0).
inidiff::Snapshot g_iniSnap;
int g_iniStartTries = 30;  // of 100 ms: an ini that cannot be read at the start (tests: fewer)
int g_iniSnapFails = 0;  // consecutive unreadable snapshots (a forced re-read each, at most 3 in a row)
std::vector<inidiff::Change> g_lastIniChanges;
bool g_lastIniEngineChange = false;
std::atomic<uint64_t> g_iniReloads{0};  // non-initial reloads (tests)
void ArmReloadFrameTimes(const std::string& when, const std::vector<inidiff::Change>& changes);
void ApplyLoadedConfig(const Config& c);
void VbPinAtStart();  // worker.inc (Q7): the VB pin's bind and hook, before the initial Apply chain

std::string LocalTimeText() {
  SYSTEMTIME st;
  GetLocalTime(&st);
  char b[32];
  snprintf(b, sizeof(b), "%02d:%02d:%02d.%03d", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
  return b;
}

void LoadConfig(bool initial) {
  // A benchmark / suite reads g_cfg and switches the kill switch on its own thread: the file is read when it has ended
  // (its time still differs then), so nothing of a change made meanwhile is lost.
  if (!initial && g_benchRunningFlag.load()) return;
  std::wstring ini = g_dir + L"DcsQvCull.ini";
  const std::wstring deployedIni = ini;  // R97: [Dev] keys may live only in the deployed ini (dev mirrors drop [Dev])
  WIN32_FILE_ATTRIBUTE_DATA fad{};
  // A missing ini is read like an empty one: every key takes its fallback
  // below, and the same Apply* calls run. Before, the payload kept the bare
  // Config defaults (which had peripheral exclusion and the D3D meter on)
  // and applied none of the features. Parsed once until the file appears.
  static bool missing = false;
  if (!GetFileAttributesExW(ini.c_str(), GetFileExInfoStandard, &fad)) {
    if (missing && !initial) return;
    missing = true;
    if (!initial) {
      // D3: gone after a load (the app replacing it): the last settings stay; read again once it is back.
      g_iniTime = FILETIME{};
      Log("config: %ls not found; the last settings kept", ini.c_str());
      return;
    }
    Log("config: %ls not found, using defaults", ini.c_str());
    fad = WIN32_FILE_ATTRIBUTE_DATA{};
  } else {
    missing = false;
  }
  // R62: read whole (a path of 260+ characters was cut and dev mode stayed off silently); an unusable one is logged.
  const qvdev::DevPath devPath = qvdev::ReadDevPath(L"IniPath", ini);
  static std::wstring s_devIniReported;
  if (qvdev::ReportOnce(devPath, &s_devIniReported))
    Log("config: [Dev] IniPath ignored (%s): %ls; settings from the deployed ini", qvdev::Why(devPath),
        devPath.path.c_str());
  const wchar_t* devIni = devPath.path.c_str();
  WIN32_FILE_ATTRIBUTE_DATA dfad{};
  const bool dev = devPath.state == qvdev::kDevOk && GetFileAttributesExW(devIni, GetFileExInfoStandard, &dfad);
  const FILETIME devTime = dev ? dfad.ftLastWriteTime : FILETIME{};
  if (!initial && CompareFileTime(&fad.ftLastWriteTime, &g_iniTime) == 0 &&
      CompareFileTime(&devTime, &g_devIniTime) == 0)
    return;
  g_iniTime = fad.ftLastWriteTime;
  g_devIniTime = devTime;
  std::wstring devDir;
  if (dev) {
    ini = devIni;
    devDir = ini.substr(0, ini.find_last_of(L"\\/") + 1);
  }
  if (devDir != g_devDir) {
    g_devDir = devDir;
    if (dev) Log("config: dev mode, settings from %ls", ini.c_str());
    else if (!initial) Log("config: dev mode off, settings from the deployed ini");
  }
  // R142: what this reload changed, key by key (the effective ini; under dev mode plus the deployed ini's [Dev]
  // keys the dev ini lacks). The kill switch below resets only on an engine key's change (ini_diff.h).
  bool engineKeyChanged = false, reloadChanged = false, initialUnreadable = false;
  const std::string reloadWhen = LocalTimeText();
  {
    inidiff::Snapshot snap = inidiff::ReadFile(ini.c_str());
    // At the start a writer or a scanner may hold it for a moment: up to 3 s. Read as it is, every key would take its
    // default, and the engine's optimizations would start although the profile has them off.
    for (int i = 0; initial && !snap.ok && i < g_iniStartTries; ++i) {
      Sleep(100);
      snap = inidiff::ReadFile(ini.c_str());
    }
    initialUnreadable = initial && !snap.ok;
    if (snap.ok && dev) {
      const inidiff::Snapshot dep = inidiff::ReadFile(deployedIni.c_str());
      if (dep.ok) inidiff::MergeSection(snap, dep, L"Dev");
    }
    if (!snap.ok) {
      // Unreadable now (a writer holds it): no key is known to have changed, so the kill switch stays. The initial
      // load reads the keys below as before (at most 3 forced re-reads in a row); a reload keeps the last settings.
      g_lastIniChanges.clear();
      g_lastIniEngineChange = false;
      // D3: a reload keeps the settings in effect (read now, every key would take its module default for a second)
      // and is read again every second until it can be read (logged the first 3 times in a row).
      const bool logIt = ++g_iniSnapFails <= 3;
      if (logIt || !initial) {
        g_iniTime = FILETIME{};
        g_devIniTime = FILETIME{};
      }
      if (logIt)
        Log("config: ini reloaded at %s, keys changed: unknown (%ls could not be read; %sread again in 1 s)",
            reloadWhen.c_str(), ini.c_str(), initial ? "" : "the last settings kept, ");
      if (!initial) return;
    } else {
      g_iniSnapFails = 0;
      if (initial) {
        g_lastIniChanges.clear();
        g_lastIniEngineChange = false;
        Log("config: ini loaded at %s, %zu keys", reloadWhen.c_str(), snap.keys.size());
      } else {
        g_iniReloads.fetch_add(1);
        g_lastIniChanges = inidiff::Diff(g_iniSnap, snap);
        g_lastIniEngineChange = inidiff::AnyEngine(g_lastIniChanges);
        engineKeyChanged = g_lastIniEngineChange;
        reloadChanged = !g_lastIniChanges.empty();
        const std::vector<std::string> parts = inidiff::FormatChanges(g_lastIniChanges);
        size_t nEngine = 0;
        for (const inidiff::Change& ch : g_lastIniChanges) nEngine += ch.engine ? 1 : 0;
        Log("config: ini reloaded at %s, keys changed: %s (%zu keys, %zu engine)", reloadWhen.c_str(),
            parts[0].c_str(), g_lastIniChanges.size(), nEngine);
        for (size_t i = 1; i < parts.size(); ++i)
          Log("config: ini reloaded at %s, keys changed (cont.): %s", reloadWhen.c_str(), parts[i].c_str());
      }
      g_iniSnap = std::move(snap);
    }
  }

  NoteRetiredKeys(ini);  // R107: keys of removed research features: ignored, a non-zero one logged once
  Config c;
  c.enabled = GetPrivateProfileIntW(L"Cull", L"Enabled", 0, ini.c_str()) != 0;
  c.debugHole = GetPrivateProfileIntW(L"Cull", L"DebugHole", 0, ini.c_str()) != 0;
  c.keepFraction = ReadDouble(L"Cull", L"FocusKeepFraction", c.keepFraction, ini);
  c.safetyNdc = ReadDouble(L"Cull", L"SafetyNdc", c.safetyNdc, ini);
  c.nativeKeepFraction = ReadDouble(L"Cull", L"NativeKeepFraction", c.nativeKeepFraction, ini);
  c.saccadeDeg = ReadDouble(L"Cull", L"SaccadeDeg", c.saccadeDeg, ini);
  c.saccadeHoldFrames = GetPrivateProfileIntW(L"Cull", L"SaccadeHoldFrames", 6, ini.c_str());
  c.focusRatio = ReadDouble(L"Cull", L"FocusRatio", c.focusRatio, ini);
  c.apexTolerance = ReadDouble(L"Cull", L"ApexTolerance", c.apexTolerance, ini);
  c.collectThreadsMax = GetPrivateProfileIntW(L"Scene", L"CollectThreadsMax", 0, ini.c_str());
  c.statsIntervalSec = GetPrivateProfileIntW(L"Log", L"StatsIntervalSec", 10, ini.c_str());
  c.dumpViews = GetPrivateProfileIntW(L"Log", L"DumpViews", 0, ini.c_str());
  c.benchBlocks = GetPrivateProfileIntW(L"Bench", L"Blocks", c.benchBlocks, ini.c_str());
  c.benchBlockSec = GetPrivateProfileIntW(L"Bench", L"BlockSec", c.benchBlockSec, ini.c_str());
  c.benchSettleSec = ReadDouble(L"Bench", L"SettleSec", c.benchSettleSec, ini);
  c.benchAutoStartSec = GetPrivateProfileIntW(L"Bench", L"AutoStartSec", 0, ini.c_str());
  c.benchThreadsB = GetPrivateProfileIntW(L"Bench", L"ThreadsB", c.benchThreadsB, ini.c_str());
  c.suiteProfile = GetPrivateProfileIntW(L"Suite", L"Profile", 0, ini.c_str()) != 0;
  c.suiteSelfTest = GetPrivateProfileIntW(L"Suite", L"SelfTest", 0, ini.c_str()) != 0;
  c.suiteBenchPartition = GetPrivateProfileIntW(L"Suite", L"BenchPartition", 0, ini.c_str()) != 0;
  c.suiteBenchIsolation = GetPrivateProfileIntW(L"Suite", L"BenchIsolation", 0, ini.c_str()) != 0;
  c.diagnostics = GetPrivateProfileIntW(L"General", L"Diagnostics", 0, ini.c_str()) != 0;
  g_beeps = GetPrivateProfileIntW(L"General", L"Beeps", 1, ini.c_str()) != 0;
  {
    wchar_t hk[64];
    GetPrivateProfileStringW(L"Hotkeys", L"Toggle", L"122:6", hk, 64, ini.c_str());
    if (!ParseHotkey(hk, c.toggleVk, c.toggleMods)) Log("config: [Hotkeys] Toggle=%ls is invalid; key disabled", hk);
    c.developerKeys = GetPrivateProfileIntW(L"Hotkeys", L"DeveloperKeys", 0, ini.c_str()) != 0;
  }
  c.shadowTight = GetPrivateProfileIntW(L"Shadow", L"TightCasters", 0, ini.c_str()) != 0;
  c.shadowDebugInvert = GetPrivateProfileIntW(L"Shadow", L"DebugInvert", 0, ini.c_str()) != 0;
  c.shadowMarginFrac = ReadDouble(L"Shadow", L"MarginFrac", 0.03, ini);
  c.shadowMarginMin = ReadDouble(L"Shadow", L"MarginMin", 2.0, ini);
  c.shadowFloorY = ReadDouble(L"Shadow", L"FloorY", -1000.0, ini);
  c.suiteBenchShadow = GetPrivateProfileIntW(L"Suite", L"BenchShadow", 0, ini.c_str()) != 0;
  c.allocSlabs = GetPrivateProfileIntW(L"Model", L"AllocSlabs", 0, ini.c_str()) != 0;
  c.slabBytes = GetPrivateProfileIntW(L"Model", L"SlabBytes", 4096, ini.c_str());
  if (c.slabBytes < 256) c.slabBytes = 256;
  if (c.slabBytes > 65536) c.slabBytes = 65536;
  c.suiteBenchAllocSlabs = GetPrivateProfileIntW(L"Suite", L"BenchAllocSlabs", 0, ini.c_str()) != 0;
  c.texDedupe = GetPrivateProfileIntW(L"Texture", L"StreamDedupe", 0, ini.c_str()) != 0;
  c.suiteBenchTexDedupe = GetPrivateProfileIntW(L"Suite", L"BenchTexDedupe", 0, ini.c_str()) != 0;
  c.suiteBenchEngine = GetPrivateProfileIntW(L"Suite", L"BenchEngine", 1, ini.c_str()) != 0;
  // R90: at most 10 min (a motion_*.csv grows ~3 KB/s; the key was unclamped above).
  c.motionSeconds = std::min(600, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"MotionSeconds", 60, ini.c_str())));
  c.suiteQuick = GetPrivateProfileIntW(L"Suite", L"Quick", 1, ini.c_str()) != 0;
  c.triPlain = GetPrivateProfileIntW(L"Model", L"PlainTriangleCounter", 0, ini.c_str()) != 0;
  c.suiteBenchTriPlain = GetPrivateProfileIntW(L"Suite", L"BenchTriPlain", 0, ini.c_str()) != 0;
  c.cbSkip = GetPrivateProfileIntW(L"Effects", L"SkipSameConstantBuffer", 0, ini.c_str()) != 0;
  c.suiteBenchCbSkip = GetPrivateProfileIntW(L"Suite", L"BenchCbSkip", 0, ini.c_str()) != 0;
  c.suiteBenchMicro = GetPrivateProfileIntW(L"Suite", L"BenchMicro", 0, ini.c_str()) != 0;
  c.costWeights = GetPrivateProfileIntW(L"Scene", L"CostWeights", 0, ini.c_str()) != 0;
  g_costWeightsSanity = GetPrivateProfileIntW(L"Scene", L"CostWeightsSanity", 0, ini.c_str()) != 0;
  c.suiteBenchCostWeights = GetPrivateProfileIntW(L"Suite", L"BenchCostWeights", 0, ini.c_str()) != 0;
  c.suiteTerrain = GetPrivateProfileIntW(L"Suite", L"Terrain", 0, ini.c_str()) != 0;
  c.cbUploadSkip = GetPrivateProfileIntW(L"Effects", L"SkipSameConstantUpload", 0, ini.c_str()) != 0;
  c.suiteBenchCbUpload = GetPrivateProfileIntW(L"Suite", L"BenchCbUpload", 0, ini.c_str()) != 0;
  c.pacerLowPower = GetPrivateProfileIntW(L"General", L"LowPowerPacer", 0, ini.c_str()) != 0;
  c.pacerTimeoutUs = GetPrivateProfileIntW(L"General", L"LowPowerPacerTimeoutUs", 10, ini.c_str());
  c.suiteBenchPacer = GetPrivateProfileIntW(L"Suite", L"BenchPacer", 0, ini.c_str()) != 0;
  c.motionSweep = GetPrivateProfileIntW(L"Suite", L"MotionSweep", 0, ini.c_str()) != 0;
  c.motionProfile = GetPrivateProfileIntW(L"Suite", L"MotionProfile", 0, ini.c_str()) != 0;
  c.motionTaxi = GetPrivateProfileIntW(L"Suite", L"MotionTaxi", 0, ini.c_str()) != 0;
  c.taskClock = GetPrivateProfileIntW(L"Timing", L"TaskQueueClock", 0, ini.c_str()) != 0;
  c.frameHeapSlabs = GetPrivateProfileIntW(L"Model", L"FrameHeapSlabs", 0, ini.c_str()) != 0;
  c.suiteBenchFrameHeap = GetPrivateProfileIntW(L"Suite", L"BenchFrameHeap", 0, ini.c_str()) != 0;
  c.shadowTexSkip = GetPrivateProfileIntW(L"Model", L"ShadowTextureSkip", 1, ini.c_str()) != 0;
  c.suiteBenchShadowTex = GetPrivateProfileIntW(L"Suite", L"BenchShadowTex", 0, ini.c_str()) != 0;
  c.suiteBenchTexTable = GetPrivateProfileIntW(L"Suite", L"BenchTexTable", 0, ini.c_str()) != 0;
  c.suiteBenchBigPages = GetPrivateProfileIntW(L"Suite", L"BenchBigPages", 0, ini.c_str()) != 0;
  c.bigPages = GetPrivateProfileIntW(L"Model", L"BigModelPages", 1, ini.c_str()) != 0;
  c.parUpload = GetPrivateProfileIntW(L"Model", L"ParallelUpload", 0, ini.c_str()) != 0;
  c.suiteBenchParUpload = GetPrivateProfileIntW(L"Suite", L"BenchParallelUpload", 0, ini.c_str()) != 0;
  c.directUpload = GetPrivateProfileIntW(L"Model", L"DirectUpload", 0, ini.c_str()) != 0;
  c.suiteDirectUploadVerify = GetPrivateProfileIntW(L"Suite", L"DirectUploadVerify", 0, ini.c_str()) != 0;
  c.suiteBenchDirectUpload = GetPrivateProfileIntW(L"Suite", L"BenchDirectUpload", 0, ini.c_str()) != 0;
  c.motionCounters = GetPrivateProfileIntW(L"Suite", L"MotionCounters", 1, ini.c_str()) != 0;
  c.shadowInst = GetPrivateProfileIntW(L"Model", L"ShadowInstancing", 1, ini.c_str()) != 0;
  c.suiteShadowInstCompile = GetPrivateProfileIntW(L"Suite", L"ShadowInstCompile", 0, ini.c_str()) != 0;
  c.suiteGBufferInstCompile = GetPrivateProfileIntW(L"Suite", L"GBufferInstCompile", 0, ini.c_str()) != 0;
  c.suiteGBufferTexCount = GetPrivateProfileIntW(L"Suite", L"GBufferTexCount", 0, ini.c_str()) != 0;
  c.terrainPrefetch = GetPrivateProfileIntW(L"D3D", L"TerrainPrefetch", 0, ini.c_str()) != 0;
  c.terrainPrefetchAhead = (std::max)(1, (std::min)(32, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"TerrainPrefetchAhead", 16, ini.c_str()))));
  c.terrainPrefetchSpanSec = (std::max)(0, (std::min)(3600, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"TerrainPrefetchSpanSec", 0, ini.c_str()))));
  c.suiteCbShareCount = GetPrivateProfileIntW(L"Suite", L"CbShareCount", 0, ini.c_str()) != 0;
  c.suiteFxApplyCount = GetPrivateProfileIntW(L"Suite", L"FxApplyCount", 0, ini.c_str()) != 0;
  c.suitePerEyePassCensus = GetPrivateProfileIntW(L"Suite", L"PerEyePassCensus", 0, ini.c_str()) != 0;
  c.suiteDirectUploadCount = GetPrivateProfileIntW(L"Suite", L"DirectUploadCount", 0, ini.c_str()) != 0;
  c.suiteSrvSpanCount = GetPrivateProfileIntW(L"Suite", L"SrvSpanCount", 0, ini.c_str()) != 0;
  c.suiteJoinTailCount = GetPrivateProfileIntW(L"Suite", L"JoinTailCount", 0, ini.c_str()) != 0;
  c.suiteShadowRecCount = GetPrivateProfileIntW(L"Suite", L"ShadowRecCount", 0, ini.c_str()) != 0;
  c.suiteGBufferRecCount = GetPrivateProfileIntW(L"Suite", L"GBufferRecCount", 0, ini.c_str()) != 0;
  c.suiteForwardRecCount = GetPrivateProfileIntW(L"Suite", L"ForwardRecCount", 0, ini.c_str()) != 0;
  c.suiteForwardSplit = std::max(0, std::min(3600, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"ForwardSplit", 0, ini.c_str()))));
  c.suiteGpuPassTiming = GetPrivateProfileIntW(L"Suite", L"GpuPassTiming", 0, ini.c_str()) != 0;
  c.suiteGpuPassStats = GetPrivateProfileIntW(L"Suite", L"GpuPassStats", 0, ini.c_str()) != 0;
  {  // audit 2026-12-14 Codex 1.6 B: full (default) or timestamps (the word or 1)
    wchar_t v[32] = {};
    GetPrivateProfileStringW(L"Suite", L"GpuPassTimingMode", L"0", v, 32, ini.c_str());
    c.suiteGpuPassTimingMode = ParseGpuPassTimingMode(v);
  }
  // GPU map (G1, measure only, default 0): between-pass gap attribution, and the dev-only draw ablation's switch.
  c.suiteGapAttrib = (std::max)(0, (std::min)(60, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"GapAttrib", 0, ini.c_str()))));
  c.suiteGapAttribCalEvery = (std::max)(0, (std::min)(1000, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"GapAttribCalEvery", 40, ini.c_str()))));
  c.suiteGapAttribDump = GetPrivateProfileIntW(L"Suite", L"GapAttribDump", 0, ini.c_str()) != 0;
  c.gapDev = GetPrivateProfileIntW(L"GapDev", L"Enable", 0, ini.c_str()) != 0;
  c.peripheralLodScale = (std::max)(0, (std::min)(99, static_cast<int>(GetPrivateProfileIntW(L"Model", L"PeripheralLodScale", 0, ini.c_str()))));
  c.suitePeriphLodTiming = (std::max)(0, (std::min)(99, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"PeriphLodTiming", 0, ini.c_str()))));
  c.suitePeriphLodImage = (std::max)(0, (std::min)(120, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"PeriphLodImage", 0, ini.c_str()))));
  c.suiteBenchPeripheralLod = GetPrivateProfileIntW(L"Suite", L"BenchPeripheralLod", 0, ini.c_str()) != 0;
  {  // R122 [DLSS]: parsed by dlss_views.h (dlssv::ParsePreset) at each worker tick
    wchar_t v[32] = {};
    GetPrivateProfileStringW(L"DLSS", L"PeripheryPreset", L"0", v, 32, ini.c_str());
    c.dlssPeripheryPreset = v;
    GetPrivateProfileStringW(L"DLSS", L"FocusPreset", L"0", v, 32, ini.c_str());
    c.dlssFocusPreset = v;
    c.dlssIgnoreDriverPreset = GetPrivateProfileIntW(L"DLSS", L"IgnoreDriverPreset", 0, ini.c_str()) != 0;
    c.dlssInstrument = GetPrivateProfileIntW(L"DLSS", L"Instrument", 0, ini.c_str()) != 0;  // R130 (dev, read-only)
    c.dlssReplayLegacy = GetPrivateProfileIntW(L"DLSS", L"ReplayLegacy", 0, ini.c_str()) != 0;  // R1-R2 A/B (dev)
    c.dlssReplayVerify = GetPrivateProfileIntW(L"DLSS", L"ReplayVerify", 0, ini.c_str()) != 0;  // RtLeanOff 8192 check (dev)
    c.dlssReplayLean = GetPrivateProfileIntW(L"DLSS", L"ReplayLean", 1, ini.c_str()) != 0;  // dlss_masks.h g_replayLean (dev)
    c.dlssReleaseIdleSets = GetPrivateProfileIntW(L"DLSS", L"ReleaseIdleSets", 0, ini.c_str()) != 0;  // R132 (opt-in)
    c.dlssForceAutoExposure = GetPrivateProfileIntW(L"DLSS", L"ForceAutoExposure", 0, ini.c_str()) != 0;
    // [DLSS] edge repair and injection: every key read into c.dlss through its row of dkeys::kKeys (dlss_keys.h;
    // Values::Set clamps it). The section and name stay literal here (scripts/check-written-keys.ps1 reads them);
    // QV_DLSS_KEY checks the name against the table's row at compile time.
#define QV_DLSS_KEY(id, section, name)                                                                         \
  [&] {                                                                                                        \
    static_assert(dkeys::NameIs(dkeys::id, name), "[DLSS] key name differs from dlss_keys.h");                 \
    c.dlss.Set(dkeys::id, static_cast<int>(GetPrivateProfileIntW(section, name, dkeys::Def(dkeys::id), ini.c_str()))); \
  }()
    QV_DLSS_KEY(kEdgeRepair, L"DLSS", L"EdgeRepair");
    QV_DLSS_KEY(kEdgeRepairFrames, L"DLSS", L"EdgeRepairFrames");
    QV_DLSS_KEY(kEdgeRepairStrength, L"DLSS", L"EdgeRepairStrength");
    QV_DLSS_KEY(kEdgeRepairDepthRatio, L"DLSS", L"EdgeRepairDepthRatio");
    QV_DLSS_KEY(kEdgeRepairFlatFrames, L"DLSS", L"EdgeRepairFlatFrames");
    QV_DLSS_KEY(kEdgeRepairGlass, L"DLSS", L"EdgeRepairGlass");
    QV_DLSS_KEY(kEdgeRepairParticles, L"DLSS", L"EdgeRepairParticles");
    QV_DLSS_KEY(kEdgeRepairInjectReach, L"DLSS", L"EdgeRepairInjectReach");
    QV_DLSS_KEY(kEdgeRepairLightMask, L"DLSS", L"EdgeRepairLightMask");
    QV_DLSS_KEY(kEdgeRepairInject, L"DLSS", L"EdgeRepairInject");  // 0 off, else 110..2000
    QV_DLSS_KEY(kEdgeRepairLightMotion, L"DLSS", L"EdgeRepairLightMotion");
    QV_DLSS_KEY(kEdgeRepairLights, L"DLSS", L"EdgeRepairLights");
    QV_DLSS_KEY(kEdgeRepairLowLight, L"DLSS", L"EdgeRepairLowLight");
    QV_DLSS_KEY(kEdgeRepairLowLightLevel, L"DLSS", L"EdgeRepairLowLightLevel");
    QV_DLSS_KEY(kEdgeRepairParkAfter, L"DLSS", L"EdgeRepairParkAfter");  // f7 VRAM: 0 keeps the textures (the old behaviour)
#undef QV_DLSS_KEY
    c.dlssReleaseAfterEvals = (std::max)(100, (std::min)(1000000, static_cast<int>(GetPrivateProfileIntW(L"DLSS", L"ReleaseAfterEvals", 300, ini.c_str()))));
  }
  c.cascadeCache = GetPrivateProfileIntW(L"Shadows", L"CascadeCache", 0, ini.c_str()) != 0;
  c.cascadeCacheMask = qvini::Mask(L"Shadows", L"CascadeCacheMask", 0xc, 0xf, ini.c_str());  // decimal or 0x hex
  c.cascadeCacheMaxAge = (std::max)(1, (std::min)(64, static_cast<int>(GetPrivateProfileIntW(L"Shadows", L"CascadeCacheMaxAge", 4, ini.c_str()))));
  c.cascadeCacheMarginPct = (std::max)(0, (std::min)(25, static_cast<int>(GetPrivateProfileIntW(L"Shadows", L"CascadeCacheMarginPct", 3, ini.c_str()))));
  c.cascadeCacheVerify = (std::max)(0, (std::min)(10000, static_cast<int>(GetPrivateProfileIntW(L"Shadows", L"CascadeCacheVerify", 0, ini.c_str()))));
  c.cascadeCacheNear = GetPrivateProfileIntW(L"Shadows", L"CascadeCacheNear", 0, ini.c_str()) != 0;
  c.suiteCascadeCacheTiming = GetPrivateProfileIntW(L"Suite", L"CascadeCacheTiming", 0, ini.c_str()) != 0;
  c.chainFast = qvini::Mask(L"D3D", L"ChainFast", 7, 0x7, ini.c_str());  // decimal or 0x hex
  c.suiteChainFastTiming = GetPrivateProfileIntW(L"Suite", L"ChainFastTiming", 0, ini.c_str()) != 0;
  c.suiteChainFastVerify = (std::max)(0, (std::min)(600, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"ChainFastVerify", 0, ini.c_str()))));
  {  // chain_derive.h (audit A2/B4): seconds per census line, 0 = off (values 1..4 are taken as 5)
    const int s = static_cast<int>(GetPrivateProfileIntW(L"Suite", L"ChainDeriveCensus", 0, ini.c_str()));
    c.suiteChainDeriveCensus = s <= 0 ? 0 : (std::max)(5, (std::min)(3600, s));
    c.suiteChainDeriveCensusMB = (std::max)(1, (std::min)(256, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"ChainDeriveCensusMB", 24, ini.c_str()))));
  }
  c.earlyShaders = qvini::Mask(L"D3D", L"EarlyShaders", 0, 0x1F, ini.c_str());  // 0.7 early_shaders.h, decimal or 0x hex
  c.suiteEarlyShaderCensus = static_cast<int>(GetPrivateProfileIntW(L"Suite", L"EarlyShaderCensus", 0, ini.c_str()));
  // billboard VB spread (vb_spread.h, "Faster distant trees"); live (the worker applies a changed value within a second)
  c.billboardVbSpread = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"BillboardVbSpread", 0, ini.c_str()));
  c.billboardVbSpreadPasses = qvini::Mask(L"D3D", L"BillboardVbSpreadPasses", 5, 0x7, ini.c_str());
  c.billboardVbSpreadTimePasses = qvini::Mask(L"D3D", L"BillboardVbSpreadTimePasses", 0, 0x7, ini.c_str());
  c.billboardVbSpreadTiming = qvini::Mask(L"D3D", L"BillboardVbSpreadTiming", 0, 0x3F, ini.c_str());  // bits 2-4: IA prefilter A/B, DrawPre CPU cost, size cache A/B; bit 5: the trees' cull inside bit 1's time (vb_spread.h)
  c.billboardVbSpreadBlock = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"BillboardVbSpreadBlock", 0, ini.c_str()));
  c.billboardVbSpreadLogSec = (std::max)(2, (std::min)(3600, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"BillboardVbSpreadLogSec", 60, ini.c_str()))));
  // billboard packing (bb_pack.h, "Packed distant trees"; acts only with the spread on); live
  c.billboardPack = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"BillboardPack", 0, ini.c_str()));
  c.billboardPackShippedOnly = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"BillboardPackShippedOnly", 0, ini.c_str()));  // dev
  c.billboardSmallMeshes = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"BillboardSmallMeshes", 0, ini.c_str()));
  c.threeViews = GetPrivateProfileIntW(L"Views", L"ThreeViews", 0, ini.c_str()) != 0;  // 0.7 three_views.h
  c.farGroundShade = GetPrivateProfileIntW(L"Views", L"FarGroundShade", 0, ini.c_str()) != 0;  // ... the same
  c.sunGlare = GetPrivateProfileIntW(L"Views", L"SunGlare", 0, ini.c_str()) != 0;  // ... the same
  c.lampLight = GetPrivateProfileIntW(L"Views", L"LampLight", 0, ini.c_str()) != 0;  // view_fix.h, live
  c.threeViewsStripNdc = std::clamp(ReadDouble(L"Views", L"ThreeViewsStripNdc", 0.55, ini), 0.2, 0.9);
  c.threeViewsIsolate = static_cast<int>(GetPrivateProfileIntW(L"Views", L"ThreeViewsIsolate", 0, ini.c_str())) & 31;
  {
    wchar_t hk[64];
    GetPrivateProfileStringW(L"Views", L"ThreeViewsKey", L"0:0", hk, 64, ini.c_str());
    if (!ParseHotkey(hk, c.threeViewsKeyVk, c.threeViewsKeyMods) && wcscmp(hk, L"0:0") != 0)
      Log("config: [Views] ThreeViewsKey=%ls is invalid; key disabled", hk);
  }
  c.suiteThreeViewsTiming = (std::max)(0, (std::min)(60, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"ThreeViewsTiming", 0, ini.c_str()))));
  {  // periph_census.h (audit B6): seconds per census line, 0 = off (values 1..4 are taken as 5)
    const int s = static_cast<int>(GetPrivateProfileIntW(L"Suite", L"PeriphCensus", 0, ini.c_str()));
    c.suitePeriphCensus = s <= 0 ? 0 : (std::max)(5, (std::min)(3600, s));
  }
  c.shaderFast = qvini::Mask(L"D3D", L"ShaderFast", 3, 0x3, ini.c_str());  // R36, decimal or 0x hex
  // addsubobjects grid (asub_grid.h, "Faster object culling"); live (the worker applies a change within a second)
  c.asubGpuGrid = GetPrivateProfileIntW(L"ChainFast", L"AsubGpuGrid", 0, ini.c_str()) != 0 ? 1 : 0;
  c.asubGpuGridTiming = static_cast<int>(GetPrivateProfileIntW(L"ChainFast", L"AsubGpuGridTiming", 0, ini.c_str())) & 1;
  c.asubGpuGridVerifySec = (std::max)(0, (std::min)(3600, static_cast<int>(GetPrivateProfileIntW(L"ChainFast", L"AsubGpuGridVerifySec", 300, ini.c_str()))));
  c.asubGpuGridLogSec = (std::max)(2, (std::min)(3600, static_cast<int>(GetPrivateProfileIntW(L"ChainFast", L"AsubGpuGridLogSec", 60, ini.c_str()))));
  c.asubGpuGridBlock = static_cast<int>(GetPrivateProfileIntW(L"ChainFast", L"AsubGpuGridBlock", 0, ini.c_str()));
  // The small exact levers' A/B (measure only, live): the master switch, the window line and its block tag.
  c.smallExactOff = GetPrivateProfileIntW(L"D3D", L"SmallExactOff", 0, ini.c_str()) != 0;
  c.rtLeanOff = GetPrivateProfileIntW(L"D3D", L"RtLeanOff", kRtLeanOffDefault, ini.c_str()) & kRtLeanOffMask;
  c.submitThread = GetPrivateProfileIntW(L"D3D", L"SubmitThread", 0, ini.c_str()) != 0 ? 1 : 0;  // f7 d3d11 submission thread (prototype)
  {
    const int ls = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"SubmitThreadLogSec", 10, ini.c_str()));
    c.submitThreadLogSec = ls <= 0 ? 0 : ls < 2 ? 2 : ls > 3600 ? 3600 : ls;
  }
  c.submitThreadPause = GetPrivateProfileIntW(L"D3D", L"SubmitThreadPause", 0, ini.c_str()) != 0 ? 1 : 0;  // live: pause / resume the submit window
  c.mtLockBench = GetPrivateProfileIntW(L"D3D", L"MtLockBench", 0, ini.c_str()) != 0 ? 1 : 0;  // live: the d3d11 lock probe (measure only)
  c.smallRt2Timing = GetPrivateProfileIntW(L"D3D", L"SmallRt2Timing", 0, ini.c_str()) != 0;  // small RT 2 scopes (measure only)
  {
    const int ls = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"SmallExactLogSec", 0, ini.c_str()));
    c.smallExactLogSec = ls <= 0 ? 0 : (std::max)(2, (std::min)(3600, ls));
  }
  c.smallExactBlock = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"SmallExactBlock", 0, ini.c_str()));
  // Own terrain renderer, the census (terrain_own.h): [OwnCensus], a section the app never writes; all live.
  c.ownCensusOn = GetPrivateProfileIntW(L"OwnCensus", L"On", 0, ini.c_str()) != 0;
  c.ownCensusLogSec = (std::max)(2, (std::min)(3600, static_cast<int>(GetPrivateProfileIntW(L"OwnCensus", L"LogSec", 10, ini.c_str()))));
  c.ownCensusBlock = static_cast<int>(GetPrivateProfileIntW(L"OwnCensus", L"Block", 0, ini.c_str()));
  // Terrain binder census (terrain_census.h): [TerrainCensus], a section the app never writes; all live.
  c.tcenOn = GetPrivateProfileIntW(L"TerrainCensus", L"On", 0, ini.c_str()) != 0;
  c.tcenSec = (std::max)(5, (std::min)(300, static_cast<int>(GetPrivateProfileIntW(L"TerrainCensus", L"Sec", 30, ini.c_str()))));
  c.tcenEvery = (std::max)(2, (std::min)(1000, static_cast<int>(GetPrivateProfileIntW(L"TerrainCensus", L"Every", 30, ini.c_str()))));
  c.tcenBlock = static_cast<int>(GetPrivateProfileIntW(L"TerrainCensus", L"Block", 0, ini.c_str()));
  // Terrain shadow recorder, observe mode (terrain_rec.h): [TerrainRec], a section the app never writes; all live.
  c.trecObserve = GetPrivateProfileIntW(L"TerrainRec", L"Observe", 0, ini.c_str()) != 0;
  c.trecReplay = GetPrivateProfileIntW(L"TerrainRec", L"Replay", 0, ini.c_str()) != 0;
  c.trecVerify = GetPrivateProfileIntW(L"TerrainRec", L"Verify", 0, ini.c_str()) != 0;
  c.trecVerifySec = (std::max)(0, (std::min)(3600, static_cast<int>(GetPrivateProfileIntW(L"TerrainRec", L"VerifySec", 2, ini.c_str()))));
  c.trecAlternate = GetPrivateProfileIntW(L"TerrainRec", L"Alternate", 0, ini.c_str()) != 0;
  c.trecLogSec = (std::max)(2, (std::min)(3600, static_cast<int>(GetPrivateProfileIntW(L"TerrainRec", L"LogSec", 10, ini.c_str()))));
  c.trecBlock = static_cast<int>(GetPrivateProfileIntW(L"TerrainRec", L"Block", 0, ini.c_str()));
  // Terrain items across the views of a frame, the census (terrain_hold.h): [TerrainHold], a section the app never writes; all live.
  c.tholdOn = GetPrivateProfileIntW(L"TerrainHold", L"On", 0, ini.c_str()) != 0;
  c.tholdWithSkip = GetPrivateProfileIntW(L"TerrainHold", L"WithSkip", 0, ini.c_str()) == 1;
  c.tholdSample = (std::max)(16, (std::min)(4096, static_cast<int>(GetPrivateProfileIntW(L"TerrainHold", L"Sample", 64, ini.c_str()))));
  c.tholdLogSec = (std::max)(2, (std::min)(3600, static_cast<int>(GetPrivateProfileIntW(L"TerrainHold", L"LogSec", 10, ini.c_str()))));
  c.tholdBlock = static_cast<int>(GetPrivateProfileIntW(L"TerrainHold", L"Block", 0, ini.c_str()));
  // rt-audit 2026-12-05 measurement round (rt_measure.h): [RtMeasure], a section the app never writes; all live.
  c.rtmLightDiag = GetPrivateProfileIntW(L"RtMeasure", L"LightDiag", 0, ini.c_str()) != 0;
  c.rtmEmptyOracle = GetPrivateProfileIntW(L"RtMeasure", L"EmptyOracle", 0, ini.c_str()) != 0;
  c.rtmEmptyOracleEvery = (std::max)(1, (std::min)(1000, static_cast<int>(GetPrivateProfileIntW(L"RtMeasure", L"EmptyOracleEvery", 30, ini.c_str()))));
  c.rtmEmptyItemsCount = (std::max)(0, (std::min)(50, static_cast<int>(GetPrivateProfileIntW(L"RtMeasure", L"EmptyItemsCount", 0, ini.c_str()))));
  {
    wchar_t dir[MAX_PATH] = {};
    GetPrivateProfileStringW(L"RtMeasure", L"EmptyItemsCountDir", L"", dir, MAX_PATH, ini.c_str());
    c.rtmEmptyItemsCountDir = dir;
    c.rtmEmptyItemSkipSplit = GetPrivateProfileIntW(L"RtMeasure", L"EmptyItemSkipSplit", 0, ini.c_str()) != 0;
    c.rtmEmptyItemsSkip = GetPrivateProfileIntW(L"RtMeasure", L"EmptyItemsSkip", 0, ini.c_str()) != 0;
    GetPrivateProfileStringW(L"RtMeasure", L"EmptyItemsSkipList", L"", dir, MAX_PATH, ini.c_str());
    c.rtmEmptyItemsSkipList = dir;
  }
  c.rtmEmptyOracleDump = (std::max)(0, (std::min)(20, static_cast<int>(GetPrivateProfileIntW(L"RtMeasure", L"EmptyOracleDump", 0, ini.c_str()))));
  {  // REVIEW-3 §4: EmptySkip is a research lever with known open defects (empty_skip_live.h TODO): it also needs
     // [Dev] EmptySkipResearch=1 in the same ini, so a stray EmptySkip=1 alone never turns it on.
    const bool asked = GetPrivateProfileIntW(L"RtMeasure", L"EmptySkip", 0, ini.c_str()) != 0;
    const bool research = GetPrivateProfileIntW(L"Dev", L"EmptySkipResearch", 0, ini.c_str()) != 0;
    c.rtmEmptySkip = asked && research;
    if (asked && !research) Log("config: [RtMeasure] EmptySkip=1 ignored: it also needs [Dev] EmptySkipResearch=1 (research only)");
  }
  // v2 (empty_skip_live.h, empty_skip2.h, empty_skip_watch.h): its own key, default 0 = nothing installed
  c.rtmEmptySkip2 = GetPrivateProfileIntW(L"RtMeasure", L"EmptySkip2", 0, ini.c_str()) != 0;
  c.rtmEmptyIndirect = GetPrivateProfileIntW(L"RtMeasure", L"EmptyIndirect", 0, ini.c_str()) != 0;
  c.rtmEmptyEvery = (std::max)(1, (std::min)(1000, static_cast<int>(GetPrivateProfileIntW(L"RtMeasure", L"EmptyIndirectEvery", 8, ini.c_str()))));
  c.rtmTerrainRt = GetPrivateProfileIntW(L"RtMeasure", L"TerrainRt", 0, ini.c_str()) != 0;
  c.rtmLogSec = (std::max)(2, (std::min)(3600, static_cast<int>(GetPrivateProfileIntW(L"RtMeasure", L"LogSec", 10, ini.c_str()))));
  c.rtmBlock = static_cast<int>(GetPrivateProfileIntW(L"RtMeasure", L"Block", 0, ini.c_str()));
  // Small exact levers, second round: [D3D] PassInfoCache and [Color] CheckBoundCache (the app writes 1), their verify
  // keys and the master [D3D] SmallExact2Off (measure only); all live.
  c.passInfoCache = GetPrivateProfileIntW(L"D3D", L"PassInfoCache", 0, ini.c_str()) != 0;
  c.suitePassInfoCacheVerify = (std::max)(0, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"PassInfoCacheVerify", 0, ini.c_str())));
  c.colorCheckBoundCache = GetPrivateProfileIntW(L"Color", L"CheckBoundCache", 0, ini.c_str()) != 0;
  c.suiteCheckBoundCacheVerify = (std::max)(0, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"CheckBoundCacheVerify", 0, ini.c_str())));
  c.smallExact2Off = GetPrivateProfileIntW(L"D3D", L"SmallExact2Off", 0, ini.c_str()) != 0;
  c.suiteShaderFastTiming = GetPrivateProfileIntW(L"Suite", L"ShaderFastTiming", 0, ini.c_str()) != 0;
  c.suiteShaderFastVerify = (std::max)(0, (std::min)(600, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"ShaderFastVerify", 0, ini.c_str()))));
  c.nightTone = static_cast<int>(GetPrivateProfileIntW(L"Night", L"NightTone", 0, ini.c_str()));  // R37
  c.nightFloor = ReadDouble(L"Night", L"NightExposureFloor", 0.0, ini);
  c.nightToe = ReadDouble(L"Night", L"NightToe", 0.0, ini);
  c.nightEv = ReadDouble(L"Night", L"NightExposureEV", 0.0, ini);
  c.nightGate = GetPrivateProfileIntW(L"Night", L"NightGate", 1, ini.c_str()) != 0;
  c.suiteVramCount = GetPrivateProfileIntW(L"Suite", L"VramCount", 0, ini.c_str()) != 0;
  c.suiteVramCountSec = static_cast<int>(GetPrivateProfileIntW(L"Suite", L"VramCountSec", 20, ini.c_str()));
  c.suiteVramCountCreates = GetPrivateProfileIntW(L"Suite", L"VramCountCreates", 1, ini.c_str()) != 0;
  c.splitFilter = GetPrivateProfileIntW(L"D3D", L"SplitFilter", 1, ini.c_str()) != 0;  // R49: default 1 (shipped)
  c.splitFilterOps = qvini::Mask(L"D3D", L"SplitFilterOps", 0x4ff, 0x7ff, ini.c_str());  // decimal or 0x hex
  c.proxyGuard = GetPrivateProfileIntW(L"D3D", L"ProxyGuard", 1, ini.c_str()) != 0;  // R146: d3d_proxy.h
  c.suiteSplitFilterVerify = GetPrivateProfileIntW(L"Suite", L"SplitFilterVerify", 0, ini.c_str()) != 0;
  c.suiteBenchSplitFilter = GetPrivateProfileIntW(L"Suite", L"BenchSplitFilter", 0, ini.c_str()) != 0;
  c.shadowBatch = GetPrivateProfileIntW(L"Model", L"ShadowBatching", 1, ini.c_str()) != 0;
  c.suiteShadowInstVerify = GetPrivateProfileIntW(L"Suite", L"ShadowInstVerify", 0, ini.c_str()) != 0;
  c.suiteBenchShadowInst = GetPrivateProfileIntW(L"Suite", L"BenchShadowInst", 0, ini.c_str()) != 0;
  c.shadowPlanAsync = GetPrivateProfileIntW(L"Model", L"ShadowPlanAsync", 1, ini.c_str()) != 0;
  c.suiteBenchShadowPlanAsync = GetPrivateProfileIntW(L"Suite", L"BenchShadowPlanAsync", 0, ini.c_str()) != 0;
  c.shadowRecorder = GetPrivateProfileIntW(L"Model", L"ShadowRecorder", 0, ini.c_str()) != 0;
  c.shadowRecorderScope = qvini::Mask(L"Model", L"ShadowRecorderScope", 0x30f, 0x3ff, ini.c_str());  // decimal or 0x hex
  c.shadowRecorderWaitUs = GetPrivateProfileIntW(L"Model", L"ShadowRecorderWaitUs", 200, ini.c_str());
  if (c.shadowRecorderWaitUs < 0) c.shadowRecorderWaitUs = 0;
  if (c.shadowRecorderWaitUs > 20000) c.shadowRecorderWaitUs = 20000;
  c.shadowRecorderPriority = static_cast<int>(GetPrivateProfileIntW(L"Model", L"ShadowRecorderPriority", 0, ini.c_str()));
  if (c.shadowRecorderPriority < -2) c.shadowRecorderPriority = -2;
  if (c.shadowRecorderPriority > 2) c.shadowRecorderPriority = 2;
  c.shadowRecorderSplit = qvini::Mask(L"Model", L"ShadowRecorderSplit", 0xf, 0xf, ini.c_str());
  c.shadowRecorderHelpers = static_cast<int>(GetPrivateProfileIntW(L"Model", L"ShadowRecorderHelpers", 3, ini.c_str()));
  if (c.shadowRecorderHelpers < 0) c.shadowRecorderHelpers = 0;
  if (c.shadowRecorderHelpers > 3) c.shadowRecorderHelpers = 3;
  c.shadowRecorderInstancing = GetPrivateProfileIntW(L"Model", L"ShadowRecorderInstancing", 1, ini.c_str()) != 0;
  c.shadowRecorderNest = GetPrivateProfileIntW(L"Model", L"ShadowRecorderNest", 0, ini.c_str()) != 0;
  c.smallGpuBundle = GetPrivateProfileIntW(L"Model", L"SmallGpuBundle", 0, ini.c_str()) != 0;
  // Opt-in, default 0: the recorders on the runtime's emulated command lists (deferred_rec.h kUpdatePlain); read when
  // a recorder installs. DCS Control rewrites DcsQvCull.ini at every Launch, so an empty recorders_emulated_lists.flag
  // next to the DLL turns it on as well (it stays across launches).
  c.recordersEmulatedLists =
      GetPrivateProfileIntW(L"Model", L"RecordersEmulatedLists", 0, ini.c_str()) != 0 ||
      GetFileAttributesW((g_dir + L"recorders_emulated_lists.flag").c_str()) != INVALID_FILE_ATTRIBUTES;
  c.suiteShadowRecVerify = GetPrivateProfileIntW(L"Suite", L"ShadowRecVerify", 0, ini.c_str()) != 0;
  c.suiteShadowRecVerifySec = GetPrivateProfileIntW(L"Suite", L"ShadowRecVerifySec", 5, ini.c_str());
  if (c.suiteShadowRecVerifySec < 1) c.suiteShadowRecVerifySec = 1;
  if (c.suiteShadowRecVerifySec > 120) c.suiteShadowRecVerifySec = 120;
  c.suiteBenchShadowRecorder = GetPrivateProfileIntW(L"Suite", L"BenchShadowRecorder", 0, ini.c_str()) != 0;
  c.gbufferBatch = GetPrivateProfileIntW(L"Model", L"GBufferBatching", 0, ini.c_str()) != 0;
  c.suiteGBufferInstVerify = GetPrivateProfileIntW(L"Suite", L"GBufferInstVerify", 0, ini.c_str()) != 0;
  c.suiteBenchGBufferInst = GetPrivateProfileIntW(L"Suite", L"BenchGBufferInst", 0, ini.c_str()) != 0;
  c.gbufferRecorder = GetPrivateProfileIntW(L"Model", L"GBufferRecorder", 0, ini.c_str()) != 0;
  {  // R123 focus twin (focus_twin.h), opt-in
    const int ft = static_cast<int>(GetPrivateProfileIntW(L"Model", L"FocusTwin", 0, ini.c_str()));
    c.focusTwin = ft == 1 ? 1 : 0;
    if (ft != 0 && ft != 1 && initial) Log("config: [Model] FocusTwin=%d is not 0 or 1; off", ft);
    c.suiteFocusTwinTapBaseline = GetPrivateProfileIntW(L"Suite", L"FocusTwinTapBaseline", 0, ini.c_str()) != 0;
    c.suiteFocusTwinEarlyStop = GetPrivateProfileIntW(L"Suite", L"FocusTwinEarlyStop", 1, ini.c_str()) != 0;
    c.suiteFocusTwinShadow = GetPrivateProfileIntW(L"Suite", L"FocusTwinShadow", 0, ini.c_str()) != 0;
    c.suiteFocusTwinAuditEvery =
        (std::max)(0, (std::min)(100000, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"FocusTwinAuditEvery", 64, ini.c_str()))));
    c.suiteFocusTwinTrust =
        (std::max)(1, (std::min)(1000, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"FocusTwinTrust", 4, ini.c_str()))));
    c.suiteFocusTwinIsland =
        (std::max)(1, (std::min)(4096, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"FocusTwinIsland", 16, ini.c_str()))));
    c.suiteFocusTwinChunk =
        (std::max)(8, (std::min)(4096, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"FocusTwinChunk", 64, ini.c_str()))));
    c.suiteFocusTwinPredTol = ReadDouble(L"Suite", L"FocusTwinPredTol", 5e-5, ini);
    c.suiteFocusTwinVerify =
        (std::max)(0, (std::min)(100000, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"FocusTwinVerify", 0, ini.c_str()))));
    if (!(c.suiteFocusTwinPredTol > 0) || c.suiteFocusTwinPredTol > 1e-2) c.suiteFocusTwinPredTol = 5e-5;
    // R125: the instancer part (MetaMaterial_Instancer2 items), opt-in on top of FocusTwin.
    const int fti = static_cast<int>(GetPrivateProfileIntW(L"Model", L"FocusTwinInstancer", 0, ini.c_str()));
    c.focusTwinInstancer = fti == 1 ? 1 : 0;
    if (fti != 0 && fti != 1 && initial) Log("config: [Model] FocusTwinInstancer=%d is not 0 or 1; off", fti);
    if (c.focusTwinInstancer && !c.focusTwin && initial)
      Log("config: [Model] FocusTwinInstancer=1 needs FocusTwin=1; nothing installed");
    c.suiteFocusTwinPatches = GetPrivateProfileIntW(L"Suite", L"FocusTwinPatches", 1, ini.c_str()) != 0;
  }
  pepl::ReadConfig(ini.c_str());  // [Suite] PerEyeC2 / C4 / C5 / C7 / PerEyeLogSec (measure only, default 0)
  vrsp::ReadConfig(ini.c_str());  // R139: [Suite] VrsProbe* (measure-only VRS probe, default 0: nothing installed)
  c.gbufferRecorderScope = qvini::Mask(L"Model", L"GBufferRecorderScope", 0x10055, 0x1ffff, ini.c_str());  // dec or 0x hex
  c.gbufferRecorderWaitUs = GetPrivateProfileIntW(L"Model", L"GBufferRecorderWaitUs", 300, ini.c_str());
  if (c.gbufferRecorderWaitUs < 0) c.gbufferRecorderWaitUs = 0;
  if (c.gbufferRecorderWaitUs > 20000) c.gbufferRecorderWaitUs = 20000;
  c.gbufferRecorderIsland = GetPrivateProfileIntW(L"Model", L"GBufferRecorderIsland", 30, ini.c_str());
  if (c.gbufferRecorderIsland < 1) c.gbufferRecorderIsland = 1;
  if (c.gbufferRecorderIsland > 100000) c.gbufferRecorderIsland = 100000;
  c.gbufferRecorderMaxSegments = GetPrivateProfileIntW(L"Model", L"GBufferRecorderMaxSegments", 12, ini.c_str());
  if (c.gbufferRecorderMaxSegments < 1) c.gbufferRecorderMaxSegments = 1;
  if (c.gbufferRecorderMaxSegments > 16) c.gbufferRecorderMaxSegments = 16;
  c.gbufferRecorderHelpers = GetPrivateProfileIntW(L"Model", L"GBufferRecorderHelpers", 2, ini.c_str());
  if (c.gbufferRecorderHelpers < 0) c.gbufferRecorderHelpers = 0;
  if (c.gbufferRecorderHelpers > 2) c.gbufferRecorderHelpers = 2;
  c.gbufferRecorderCockpit = GetPrivateProfileIntW(L"Model", L"GBufferRecorderCockpit", 1, ini.c_str()) != 0;  // on since 2026-12-03 (GROUND #1: exact, RT -0.16 ms in G-buffer passes, F-4E)
  c.gbufferRecorderByOrdinal = GetPrivateProfileIntW(L"Model", L"GBufferRecorderByOrdinal", 1, ini.c_str()) != 0;
  c.suiteGBufferRecVerify = GetPrivateProfileIntW(L"Suite", L"GBufferRecVerify", 0, ini.c_str()) != 0;
  c.suiteGBufferRecVerifySec = GetPrivateProfileIntW(L"Suite", L"GBufferRecVerifySec", 6, ini.c_str());
  c.suiteGBufferRecVerifyLive = GetPrivateProfileIntW(L"Suite", L"GBufferRecVerifyLive", 0, ini.c_str()) != 0;
  c.suiteGBufferRecVerifyNoLatch = GetPrivateProfileIntW(L"Suite", L"GBufferRecVerifyNoLatch", 0, ini.c_str()) != 0;
  c.suiteGBufferRecVerifyDump = (std::max)(
      0, (std::min)(64, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"GBufferRecVerifyDump", 0, ini.c_str()))));
  c.suiteGBufferRecVerifyDumpAll = GetPrivateProfileIntW(L"Suite", L"GBufferRecVerifyDumpAll", 0, ini.c_str()) != 0;
  if (c.suiteGBufferRecVerifySec < 1) c.suiteGBufferRecVerifySec = 1;
  if (c.suiteGBufferRecVerifySec > 120) c.suiteGBufferRecVerifySec = 120;
  c.suiteGBufferRecVerifyStride = GetPrivateProfileIntW(L"Suite", L"GBufferRecVerifyStride", 0, ini.c_str());
  if (c.suiteGBufferRecVerifyStride < 0 || c.suiteGBufferRecVerifyStride == 1) c.suiteGBufferRecVerifyStride = 0;
  c.suiteBenchGBufferRecorder = GetPrivateProfileIntW(L"Suite", L"BenchGBufferRecorder", 0, ini.c_str()) != 0;
  c.passFlush = qvini::Mask(L"Model", L"PassFlush", 0, 0xff, ini.c_str());  // decimal or 0x hex
  c.suiteBenchPassFlushMask = qvini::Mask(L"Suite", L"BenchPassFlushMask", 0, 0xff, ini.c_str());
  c.suiteBenchPassFlush = GetPrivateProfileIntW(L"Suite", L"BenchPassFlush", 0, ini.c_str()) != 0;
  c.srvTailTrim = GetPrivateProfileIntW(L"Model", L"SrvTailTrim", 0, ini.c_str()) != 0;
  c.suiteSrvTailTrimVerify = GetPrivateProfileIntW(L"Suite", L"SrvTailTrimVerify", 0, ini.c_str()) != 0;
  c.suiteSrvTailTrimVerifySec = GetPrivateProfileIntW(L"Suite", L"SrvTailTrimVerifySec", 10, ini.c_str());
  if (c.suiteSrvTailTrimVerifySec < 1) c.suiteSrvTailTrimVerifySec = 1;
  if (c.suiteSrvTailTrimVerifySec > 120) c.suiteSrvTailTrimVerifySec = 120;
  c.suiteBenchSrvTailTrim = GetPrivateProfileIntW(L"Suite", L"BenchSrvTailTrim", 0, ini.c_str()) != 0;
  c.fxApplySkip = GetPrivateProfileIntW(L"D3D", L"FxApplySkip", 0, ini.c_str());
  if (c.fxApplySkip < 0 || c.fxApplySkip > 3) c.fxApplySkip = 0;
  c.fxApplySkipVerify = GetPrivateProfileIntW(L"D3D", L"FxApplySkipVerify", 0, ini.c_str()) != 0;
  c.fxApplySkipVerifyEvery = GetPrivateProfileIntW(L"D3D", L"FxApplySkipVerifyEvery", 64, ini.c_str());
  if (c.fxApplySkipVerifyEvery < 1) c.fxApplySkipVerifyEvery = 1;
  if (c.fxApplySkipVerifyEvery > 100000) c.fxApplySkipVerifyEvery = 100000;
  c.fxApplySkipLogSec = GetPrivateProfileIntW(L"D3D", L"FxApplySkipLogSec", 10, ini.c_str());
  if (c.fxApplySkipLogSec < 1) c.fxApplySkipLogSec = 1;
  if (c.fxApplySkipLogSec > 600) c.fxApplySkipLogSec = 600;
  c.suiteBenchFxApplySkip = GetPrivateProfileIntW(L"Suite", L"BenchFxApplySkip", 0, ini.c_str()) != 0;
  // W1 (w1_water.h): [Water] SkipHiddenWater 0 off, 1 on, 2 verify, 3 no-submit, 4 verify of 3; any other value is off.
  c.waterSkip = static_cast<int>(GetPrivateProfileIntW(L"Water", L"SkipHiddenWater", 0, ini.c_str()));
  if (c.waterSkip < 1 || c.waterSkip > 4) c.waterSkip = 0;
  c.waterProbe = (std::max)(1, (std::min)(16, static_cast<int>(GetPrivateProfileIntW(L"Water", L"NoSubmitProbe", 4, ini.c_str()))));
  c.suiteWaterSkipTiming = (std::max)(0, (std::min)(60, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"WaterSkipTiming", 0, ini.c_str()))));
  c.suiteWaterSkipTimingFrames = (std::max)(20, (std::min)(1000, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"WaterSkipTimingFrames", 90, ini.c_str()))));
  // F9 (water_merge.h): [Water] MergeWaterSample 0 off, 1 merge if contained, 2 dry views (W1 mode 3), 3 observe.
  c.waterMerge = static_cast<int>(GetPrivateProfileIntW(L"Water", L"MergeWaterSample", 0, ini.c_str()));
  if (c.waterMerge < 1 || c.waterMerge > 3) c.waterMerge = 0;
  c.waterMergeLogSec = (std::max)(1, (std::min)(600, static_cast<int>(GetPrivateProfileIntW(L"Water", L"MergeLogSec", 10, ini.c_str()))));
  c.waterFrustumLog = (std::max)(0, (std::min)(100000, static_cast<int>(GetPrivateProfileIntW(L"Water", L"FrustumLogEvery", 0, ini.c_str()))));
  c.logicWait = GetPrivateProfileIntW(L"Log", L"LogicWait", 0, ini.c_str()) != 0;
  {
    wchar_t mode[32] = {};
    GetPrivateProfileStringW(L"Prefetch", L"Mode", L"off", mode, 32, ini.c_str());
    c.prefetchMode = _wcsicmp(mode, L"skip") == 0 ? 2 : _wcsicmp(mode, L"observe") == 0 ? 1 : 0;
    if (c.prefetchMode == 0 && _wcsicmp(mode, L"off") != 0 && mode[0])
      Log("config: [Prefetch] Mode=%ls not understood (off, observe or skip); off", mode);
    const int w = static_cast<int>(GetPrivateProfileIntW(L"Prefetch", L"WindowMs", 5000, ini.c_str()));
    c.prefetchWindowMs = static_cast<uint32_t>(std::max(1, std::min(60000, w)));
    const int tb = static_cast<int>(GetPrivateProfileIntW(L"Prefetch", L"TableBits", 20, ini.c_str()));
    c.prefetchTableBits = std::max(16, std::min(22, tb));
    const int sc = static_cast<int>(GetPrivateProfileIntW(L"Prefetch", L"SpinCap", 600, ini.c_str()));
    c.prefetchSpinCap = sc <= 0 ? 0 : std::max(64, std::min(100000, sc));
  }
  c.suiteBenchPrefetch = GetPrivateProfileIntW(L"Suite", L"BenchPrefetch", 0, ini.c_str()) != 0;
  // Measurement kit (measure_kit.h, LIVE_MEASUREMENT_PLAN.md): measure-only, default off.
  c.benchPassMs = GetPrivateProfileIntW(L"Bench", L"PassMs", 0, ini.c_str()) != 0;
  // Frame-block A/B (frame_ab.h, final audit T1 / T2): measure only, live, default off.
  {
    const int m = static_cast<int>(GetPrivateProfileIntW(L"Bench", L"FrameAb", 0, ini.c_str()));
    c.frameAb = m == frameab::kModeAB || m == frameab::kModeAA ? m : frameab::kModeOff;
    wchar_t lv[64] = {};
    GetPrivateProfileStringW(L"Bench", L"FrameAbLever", L"RtLeanOff", lv, 64, ini.c_str());
    c.frameAbLever = frameab::ParseLever(lv);
    c.frameAbMask = GetPrivateProfileIntW(L"Bench", L"FrameAbMask", 0, ini.c_str());
    c.frameAbFrames = std::max(static_cast<int>(frameab::kMinFrames),
                               std::min(static_cast<int>(frameab::kMaxFrames),
                                        static_cast<int>(GetPrivateProfileIntW(L"Bench", L"FrameAbFrames", 32, ini.c_str()))));
    c.frameAbGuard = std::max(static_cast<int>(frameab::kMinGuard), std::min(static_cast<int>(frameab::kMaxGuard),
                                          static_cast<int>(GetPrivateProfileIntW(L"Bench", L"FrameAbGuard", 4, ini.c_str()))));
    c.frameAbPassMs = GetPrivateProfileIntW(L"Bench", L"FrameAbPassMs", 1, ini.c_str()) != 0;
    c.frameAbLogSec = std::max(2, std::min(600, static_cast<int>(GetPrivateProfileIntW(L"Bench", L"FrameAbLogSec", 10, ini.c_str()))));
  }
  c.treeCull = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"TreeCull", 0, ini.c_str()));  // tree_cull_observe.h, tree_cull.h
  if (c.treeCull < 0 || c.treeCull > 3) c.treeCull = 0;
  c.treeCullCheck = (std::max)(0, (std::min)(100000, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"TreeCullCheck", 0, ini.c_str()))));
  c.treeCullLogSec = (std::max)(2, (std::min)(600, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"TreeCullLogSec", 10, ini.c_str()))));
  c.emptyItemSkip = GetPrivateProfileIntW(L"D3D", L"EmptyItemSkip", 0, ini.c_str()) == 1;  // empty_item_lever.h
  c.emptyItemSkipMove = (std::max)(25, (std::min)(2000, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"EmptyItemSkipMove", 250, ini.c_str()))));
  c.emptyItemSkipLogSec = (std::max)(2, (std::min)(600, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"EmptyItemSkipLogSec", 10, ini.c_str()))));
  c.emptyItemSkipFlight = GetPrivateProfileIntW(L"D3D", L"EmptyItemSkipFlight", 0, ini.c_str()) == 1;  // notes/empty-items-flight.md
  c.emptyItemSkipAhead = (std::max)(3, (std::min)(60, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"EmptyItemSkipAhead", 15, ini.c_str()))));
  c.emptyItemSkipLean = GetPrivateProfileIntW(L"D3D", L"EmptyItemSkipLean", 0, ini.c_str()) == 1;  // the same decisions for less; needs EmptyItemSkip
  c.rtmEmptyItemSkipLeanSplit = GetPrivateProfileIntW(L"RtMeasure", L"EmptyItemSkipLeanSplit", 0, ini.c_str()) == 1;
  c.emptyItemSkipVert = GetPrivateProfileIntW(L"D3D", L"EmptyItemSkipVert", 0, ini.c_str()) == 1;  // the third class of terrain items; needs EmptyItemSkip
  c.rtmEmptyItemSkipVertSplit = GetPrivateProfileIntW(L"RtMeasure", L"EmptyItemSkipVertSplit", 0, ini.c_str()) == 1;
  c.emptyItemSkipCascade = GetPrivateProfileIntW(L"D3D", L"EmptyItemSkipCascade", 0, ini.c_str()) == 1;  // notes/empty-items-cascade.md; needs EmptyItemSkip
  c.rtmEmptyItemSkipCascadeSplit = GetPrivateProfileIntW(L"RtMeasure", L"EmptyItemSkipCascadeSplit", 0, ini.c_str()) == 1;
  c.emptyItemSkipView = GetPrivateProfileIntW(L"D3D", L"EmptyItemSkipView", 0, ini.c_str()) == 1;  // notes/empty-items-view.md
  c.cubeOverlap = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"CubeOverlap", 0, ini.c_str()));  // cube_overlap.h
  if (c.cubeOverlap < 0 || c.cubeOverlap > 4) c.cubeOverlap = 0;
  c.cubeOverlapLogSec = (std::max)(2, (std::min)(600, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"CubeOverlapLogSec", 10, ini.c_str()))));
  c.lateDrawRuns = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"LateDrawRuns", 0, ini.c_str()));  // late_run.h
  if (c.lateDrawRuns < 0 || c.lateDrawRuns > 2) c.lateDrawRuns = 0;
  c.lateDrawRunsVerify = (std::max)(0, (std::min)(100000, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"LateDrawRunsVerify", 1024, ini.c_str()))));
  c.lateDrawRunsLogSec = (std::max)(2, (std::min)(600, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"LateDrawRunsLogSec", 10, ini.c_str()))));
  c.stereoTerrain = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"StereoTerrain", 0, ini.c_str())) == 1 ? 1 : 0;  // TIMING ONLY: a wrong right eye (sps_terrain.h)
  c.stereoTerrainArm = GetPrivateProfileIntW(L"D3D", L"StereoTerrainArm", 0, ini.c_str()) == 1;
  c.computeCull = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"ComputeCull", 0, ini.c_str()));  // 1 the observer, 2 the lever while the GPU limits, 3 always (compute_cull_lever.h)
  if (c.computeCull < 0 || c.computeCull > 3) c.computeCull = 0;
  c.computeCullFloor = (std::max)(0, (std::min)(20000, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"ComputeCullFloor", 3000, ini.c_str()))));
  c.computeCullFocus = GetPrivateProfileIntW(L"D3D", L"ComputeCullFocus", 0, ini.c_str()) == 1 ? 1 : 0;
  c.computeCullFocusFloor = (std::max)(0, (std::min)(20000, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"ComputeCullFocusFloor", 2000, ini.c_str()))));
  c.computeCullMB = (std::max)(64, (std::min)(512, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"ComputeCullMB", 156, ini.c_str()))));
  c.computeCullCheck = (std::max)(0, (std::min)(100000, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"ComputeCullCheck", 0, ini.c_str()))));
  c.computeCullLogSec = (std::max)(2, (std::min)(600, static_cast<int>(GetPrivateProfileIntW(L"D3D", L"ComputeCullLogSec", 10, ini.c_str()))));
  {  // Field instruments of the Fable audit (main/diag.inc): measure only.
    auto clampKey = [&](const wchar_t* k, int def, int lo, int hi) {
      return std::max(lo, std::min(hi, static_cast<int>(GetPrivateProfileIntW(L"Diag", k, def, ini.c_str()))));
    };
    c.diagBlackBox = clampKey(L"BlackBox", kBlackBoxDefault, 0, 1);
    c.diagBlackBoxSec = clampKey(L"BlackBoxSec", 10, 2, 600);
    c.diagBlackBoxGpuEvery = clampKey(L"BlackBoxGpuEvery", 16, 0, 1000);
    c.diagTerrainItems = clampKey(L"TerrainItems", 0, 0, 1);
    c.diagTerrainItemsSec = clampKey(L"TerrainItemsSec", 10, 2, 600);
    c.diagTerrainItemsEmptyEvery = clampKey(L"TerrainItemsEmptyEvery", 8, 0, 1000);
    c.diagTerrainItemsScope = clampKey(L"TerrainItemsScope", 0, 0, 1) != 0;
    c.diagVertItems = clampKey(L"VertItems", 0, 0, 1) != 0;
    c.diagVertItemsSec = clampKey(L"VertItemsSec", 10, 2, 600);
    c.diagTerrainPhases = clampKey(L"TerrainPhases", 0, 0, 1);
    c.diagTerrainPhasesSec = clampKey(L"TerrainPhasesSec", 10, 2, 600);
    c.diagFrameMarks = clampKey(L"FrameMarks", 0, 0, 2);
    c.diagShaderCatalog = clampKey(L"ShaderCatalog", 0, 0, 1);
    wchar_t scDir[260] = {};
    GetPrivateProfileStringW(L"Diag", L"ShaderCatalogDir", L"", scDir, 260, ini.c_str());
    c.diagShaderCatalogDir = scDir;
  }
  {  // Frame contract (contract_frame.h, main/contract_tick.inc): passive, measure only.
    auto clampKey = [&](const wchar_t* k, int def, int lo, int hi) {
      return std::max(lo, std::min(hi, static_cast<int>(GetPrivateProfileIntW(L"Contract", k, def, ini.c_str()))));
    };
    c.contractEnable = clampKey(L"Enable", kContractDefault, 0, 1);
    c.contractLogSec = clampKey(L"LogSec", 10, 2, 600);
    c.contractLuaCrossCheck = clampKey(L"LuaCrossCheck", 0, 0, 1);
    c.contractRawModelTime = clampKey(L"RawModelTime", 1, 0, 1);
  }
  c.suitePassTimelineSec = std::max(0, std::min(600, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"PassTimelineSec", 0, ini.c_str()))));
  c.suiteChainCensusSec = std::max(0, std::min(600, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"ChainCensusSec", 0, ini.c_str()))));
  c.suiteGpuBundleTiming = qvini::Mask(L"Suite", L"GpuBundleTiming", 0, 0x1f, ini.c_str());
  c.suiteGpuBundlePairs = std::max(1, std::min(16, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"GpuBundlePairs", 4, ini.c_str()))));
  c.suiteBenchPrefetchTableBits = GetPrivateProfileIntW(L"Suite", L"BenchPrefetchTableBits", 0, ini.c_str()) != 0;
  c.suiteBenchGBufferRecorderCockpit = GetPrivateProfileIntW(L"Suite", L"BenchGBufferRecorderCockpit", 0, ini.c_str()) != 0;
  {
    wchar_t label[96] = {};
    GetPrivateProfileStringW(L"Suite", L"Label", L"", label, 96, ini.c_str());
    char u8[300] = {};
    WideCharToMultiByte(CP_UTF8, 0, label, -1, u8, sizeof(u8), nullptr, nullptr);
    c.suiteLabel = u8;
  }
  c.threadCensus = GetPrivateProfileIntW(L"Threads", L"Census", 0, ini.c_str()) != 0;
  c.threadCensusSec = std::max(10, std::min(3600, static_cast<int>(GetPrivateProfileIntW(L"Threads", L"CensusSec", 60, ini.c_str()))));
  {
    // R44 (docs\research\R44_autonomous_session.md section 1): default 2. With the placement pass made cheap
    // (thread_place.h), CPU-bound airfield: 2 vs 0 fps +1.26 +- 0.39, p95 -0.57 +- 0.12 ms, render -0.29 ms
    // (4/4 triplets; that start had DCS's affinity pass keep our recorder workers off the render core);
    // GPU-bound Germany: no change (fps +0.15 +- 0.15, p95 -0.06 +- 0.20). 0 restores DCS's masks.
    const int wp = static_cast<int>(GetPrivateProfileIntW(L"Threads", L"WorkerPlacement", 2, ini.c_str()));
    c.workerPlacement = wp >= 0 && wp <= 2 ? wp : 2;
  }
  // R52 (docs/research/R52_pacing_latency.md): the placement pass's steady-state re-check (it takes a
  // system-wide thread snapshot); new threads of ours still trigger a pass within 1 s.
  c.placeRecheckSec = std::max(10, std::min(3600, static_cast<int>(GetPrivateProfileIntW(L"Threads", L"PlaceRecheckSec", 60, ini.c_str()))));
  // R90 (docs/research/R90_hitch_hunting.md section 6): the lossless hitch fixes, each with its old path behind a key
  // for the A/B. PlaceRecheckMode: the placement re-check over tracked handles (no system-wide snapshot); PatchMode:
  // code-site writes without the system-wide snapshot, all suspensions batched; Async: DCS threads' log lines queued.
  c.placeRecheckMode = GetPrivateProfileIntW(L"Threads", L"PlaceRecheckMode", 1, ini.c_str()) != 0 ? 1 : 0;
  c.patchMode = GetPrivateProfileIntW(L"General", L"PatchMode", 1, ini.c_str()) != 0 ? 1 : 0;
  c.asyncLog = GetPrivateProfileIntW(L"Log", L"Async", 1, ini.c_str()) != 0;
  c.shadowPlanWaitUs = std::max(0, std::min(20000, static_cast<int>(GetPrivateProfileIntW(L"Model", L"ShadowPlanWaitUs", 300, ini.c_str()))));
  // R52 measurement keys (measure only, all default 0).
  c.frameTimeline = std::max(0, std::min(2, static_cast<int>(GetPrivateProfileIntW(L"Perf", L"FrameTimeline", 0, ini.c_str()))));
  c.timelineSec = std::max(2, std::min(600, static_cast<int>(GetPrivateProfileIntW(L"Perf", L"TimelineSec", 10, ini.c_str()))));
  c.poseProbe = GetPrivateProfileIntW(L"Perf", L"PoseProbe", 0, ini.c_str()) != 0;
  c.eventLog = GetPrivateProfileIntW(L"Perf", L"EventLog", 0, ini.c_str()) != 0;
  c.holdYawDeg = static_cast<int>(GetPrivateProfileIntW(L"Suite", L"HoldYawDeg", -1, ini.c_str()));
  c.holdPitchDeg = ReadDouble(L"Suite", L"HoldPitchDeg", 0.0, ini);
  c.poseRotateDps = ReadDouble(L"Suite", L"PoseRotateDps", 0.0, ini);
  c.holdPose = GetPrivateProfileIntW(L"Suite", L"HoldPose", 0, ini.c_str()) != 0;
  c.poseWallClock = GetPrivateProfileIntW(L"Suite", L"PoseWallClock", 0, ini.c_str()) != 0;  // R99
  c.suiteYawScan = GetPrivateProfileIntW(L"Suite", L"YawScan", 0, ini.c_str()) != 0;
  c.suiteYawProfile = GetPrivateProfileIntW(L"Suite", L"YawProfile", 0, ini.c_str()) != 0;
  c.suiteYawProfileStep = static_cast<int>(GetPrivateProfileIntW(L"Suite", L"YawProfileStep", 30, ini.c_str()));
  c.suiteRotationProfile = GetPrivateProfileIntW(L"Suite", L"RotationProfile", 0, ini.c_str()) != 0;
  c.suiteRotationDegPerSec = static_cast<int>(GetPrivateProfileIntW(L"Suite", L"RotationDegPerSec", 60, ini.c_str()));
  c.suiteRotationSeconds = static_cast<int>(GetPrivateProfileIntW(L"Suite", L"RotationSeconds", 20, ini.c_str()));
  c.suiteFrameStartGap = GetPrivateProfileIntW(L"Suite", L"FrameStartGap", 0, ini.c_str()) != 0;
  c.suiteFrameStartGapSec =
      std::max(0, std::min(120, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"FrameStartGapSec", 10, ini.c_str()))));
  c.suiteRunnableThreads = GetPrivateProfileIntW(L"Suite", L"RunnableThreads", 0, ini.c_str()) != 0;
  c.suiteRunnableThreadsSec =
      std::max(0, std::min(120, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"RunnableThreadsSec", 10, ini.c_str()))));
  c.suiteRunnableThreadsEvery = std::max(
      2, std::min(1024, static_cast<int>(GetPrivateProfileIntW(L"Suite", L"RunnableThreadsEvery", 16, ini.c_str()))));
  {
    const uint32_t v = GetPrivateProfileIntW(L"Model", L"BigPageBytes", 4 << 20, ini.c_str());
    c.bigPageBytes = v < (1u << 20) ? (1u << 20) : v > (64u << 20) ? (64u << 20) : v;
  }
  c.suiteBenchTimerRes = GetPrivateProfileIntW(L"Suite", L"BenchTimerRes", 0, ini.c_str()) != 0;
  c.suiteBenchFilter = GetPrivateProfileIntW(L"Suite", L"BenchFilter", 0, ini.c_str());
  c.d3dFilter = GetPrivateProfileIntW(L"D3D", L"Filter", 0, ini.c_str()) != 0;
  c.fineTimer = GetPrivateProfileIntW(L"Scene", L"FineTimerResolution", 0, ini.c_str()) != 0;
  c.partitionBoost = GetPrivateProfileIntW(L"Scene", L"PartitionBoost", 0, ini.c_str()) != 0;
  c.suiteBenchCull = GetPrivateProfileIntW(L"Suite", L"BenchCull", 0, ini.c_str()) != 0;
  c.suiteBenchThreads = GetPrivateProfileIntW(L"Suite", L"BenchThreads", 0, ini.c_str()) != 0;
  c.suiteBenchTimer = GetPrivateProfileIntW(L"Suite", L"BenchTimer", 0, ini.c_str()) != 0;
  c.d3dMeter = GetPrivateProfileIntW(L"D3D", L"Meter", 0, ini.c_str()) != 0;
  c.shaderTimeCache = GetPrivateProfileIntW(L"Timing", L"ShaderTimeCache", 1, ini.c_str()) != 0;
  c.shaderTimeCacheUs = GetPrivateProfileIntW(L"Timing", L"CacheUs", c.shaderTimeCacheUs, ini.c_str());
  c.profileSeconds = GetPrivateProfileIntW(L"Profile", L"Seconds", c.profileSeconds, ini.c_str());
  c.profileThreads = GetPrivateProfileIntW(L"Profile", L"Threads", c.profileThreads, ini.c_str());
  c.profilePeriodMs = GetPrivateProfileIntW(L"Profile", L"PeriodMs", c.profilePeriodMs, ini.c_str());
  c.profilePayload = GetPrivateProfileIntW(L"Profile", L"Payload", 0, ini.c_str()) != 0;
  {
    auto clampInt = [&](const wchar_t* sec, const wchar_t* key, int def, int lo, int hi) {
      const int v = static_cast<int>(GetPrivateProfileIntW(sec, key, def, ini.c_str()));
      return v < lo ? lo : v > hi ? hi : v;
    };
    c.recorderDetail = GetPrivateProfileIntW(L"Log", L"RecorderDetail", 0, ini.c_str()) != 0;
    c.logCensus = GetPrivateProfileIntW(L"Log", L"Census", 0, ini.c_str()) != 0;  // blind-spot audit B3; default 0 (overhead audit 2026-12-08)
    c.costTiming = GetPrivateProfileIntW(L"Log", L"CostTiming", 0, ini.c_str()) != 0;  // overhead audit 2026-12-08: cost_timing.h
    c.maskReplayCensus = GetPrivateProfileIntW(L"Log", L"MaskReplayCensus", 0, ini.c_str()) != 0;  // audit 2026-12-14 O1 (dlss_masks.h)
    c.perfIntervalSec = clampInt(L"Log", L"PerfIntervalSec", 10, 0, 3600);
    c.vramIntervalSec = clampInt(L"Log", L"VramIntervalSec", 60, 0, 3600);
    c.reloadFrameTimes = GetPrivateProfileIntW(L"Log", L"ReloadFrameTimes", 0, ini.c_str()) != 0;  // R142
    c.frameBudget = clampInt(L"Log", L"FrameBudget", kFrameBudgetDefault, 0, 1);  // audit 2026-12-14 T2 + T3 (diag_kit.h fbud)
    c.frameBudgetMaxUs = clampInt(L"Log", L"FrameBudgetMaxUs", 20, 0, 1000);
    c.govEnabled = GetPrivateProfileIntW(L"Governor", L"Enabled", 1, ini.c_str()) != 0;
    c.govGpuBusyPct = clampInt(L"Governor", L"GpuBusyPct", 92, 1, 100);
    c.govRenderIdlePct = clampInt(L"Governor", L"RenderIdlePct", 85, 1, 100);
    c.govCpuBusyPct = clampInt(L"Governor", L"CpuBusyPct", 92, 1, 100);
    c.govGpuFreePct = clampInt(L"Governor", L"GpuFreePct", 80, 1, 100);
    c.govGpuFullPct = clampInt(L"Governor", L"GpuFullPct", 98, 1, 101);
    c.govWindowSec = clampInt(L"Governor", L"WindowSec", 8, 1, 60);
    c.govNeedSec = clampInt(L"Governor", L"NeedSec", 6, 1, 60);
    c.govDwellSec = clampInt(L"Governor", L"MinDwellSec", 10, 1, 3600);
    c.govMinGainPct = (std::max)(0.0, (std::min)(50.0, ReadDouble(L"Governor", L"MinGainPct", 2.0, ini)));
    c.govTrialSec = clampInt(L"Governor", L"TrialSec", 20, 5, 60);
    c.govRecheckSec = clampInt(L"Governor", L"RecheckSec", 10, 0, 60);
    c.govRevertBackoffSec = clampInt(L"Governor", L"RevertBackoffSec", 300, 10, 3600);
    c.govCadenceGpuPct = clampInt(L"Governor", L"CadenceGpuPct", 90, 0, 200);
    c.govCadenceFreePct = clampInt(L"Governor", L"CadenceFreePct", 80, 0, 200);
    c.govCadenceRenderPct = clampInt(L"Governor", L"CadenceRenderPct", 85, 0, 200);
    c.govCadenceReachPct = clampInt(L"Governor", L"CadenceReachPct", 105, 0, 400);
    // N4 (trees_by_limit.h): live (perf_mon.h reads it every second)
    c.treesByLimit = clampInt(L"D3D", L"TreesByLimit", 0, 0, 3);
    c.treesByLimitGpuMs = (std::max)(0.0, (std::min)(20.0, ReadDouble(L"D3D", L"TreesByLimitGpuMs", 2.0, ini)));
    c.treesByLimitRtMs = (std::max)(0.0, (std::min)(20.0, ReadDouble(L"D3D", L"TreesByLimitRtMs", 1.0, ini)));
    c.treesByLimitMarginMs = (std::max)(0.0, (std::min)(20.0, ReadDouble(L"D3D", L"TreesByLimitMarginMs", 1.0, ini)));
    c.treesByLimitSec = clampInt(L"D3D", L"TreesByLimitSec", 10, 1, 600);
    c.treesByLimitDwellSec = clampInt(L"D3D", L"TreesByLimitDwellSec", 60, 5, 3600);
    c.treesByLimitRenderPct = clampInt(L"D3D", L"TreesByLimitRenderPct", 85, 10, 200);
    c.treesByLimitPinnedGpuMs = (std::max)(0.0, (std::min)(20.0, ReadDouble(L"D3D", L"TreesByLimitPinnedGpuMs", 1.0, ini)));
    c.treesByLimitPinnedRtMs = (std::max)(0.0, (std::min)(20.0, ReadDouble(L"D3D", L"TreesByLimitPinnedRtMs", 0.5, ini)));
    c.treesByLimitPinnedMarginMs = (std::max)(0.0, (std::min)(20.0, ReadDouble(L"D3D", L"TreesByLimitPinnedMarginMs", 0.5, ini)));
    c.billboardPrefilterCache = clampInt(L"D3D", L"BillboardPrefilterCache", 0, 0, 1);  // R2 (vb_spread.h)
    c.billboardFastReject = clampInt(L"D3D", L"BillboardFastReject", 1, 0, 1);  // audit 2026-12-14 O2 (vb_spread.h)
    c.payloadLean = clampInt(L"D3D", L"PayloadLean", 0, 0, 256 + kPlSet3);  // small payload savings, one set (config.inc kPl*)
    c.terrainTilesWatch = clampInt(L"D3D", L"TerrainTilesWatch", 0, 0, 1);
    c.hookLean = clampInt(L"D3D", L"HookLean", 0, 0, 256 + kHlAll);  // the hooks' locks, one set (config.inc kHl*)
    // VB pinned at creation (vb_pin.h); read raw so a value out of 0..2 is logged as refused there
    c.billboardPinAtCreation = static_cast<int>(GetPrivateProfileIntW(L"D3D", L"BillboardPinAtCreation", 0, ini.c_str()));
    c.cockpitIpdLearnSparse = clampInt(L"D3D", L"CockpitIpdLearnSparse", 0, 0, 1) != 0;  // extended IPD dormancy
  }
  c.fixationDepth = GetPrivateProfileIntW(L"Perception", L"FixationDepth", 0, ini.c_str()) != 0;
  c.altitudeExport = GetPrivateProfileIntW(L"Perception", L"AltitudeExport", 0, ini.c_str()) != 0;
  c.depthGrid = GetPrivateProfileIntW(L"Perception", L"DepthGrid", 0, ini.c_str()) != 0;
  c.sceneCutReset = GetPrivateProfileIntW(L"Perception", L"SceneCutReset", 1, ini.c_str()) != 0;
  c.fixationDepthVerify = GetPrivateProfileIntW(L"Perception", L"FixationDepthVerify", 0, ini.c_str());
  c.fixationDepthDump = GetPrivateProfileIntW(L"Perception", L"FixationDepthDump", 0, ini.c_str()) != 0;
  c.farDepthExport = GetPrivateProfileIntW(L"Perception", L"FarDepthExport", 0, ini.c_str()) != 0;
  // 0.7.1: one copy per view by default (about 140 MB less VRAM). Quad Views reads the copy at xrEndFrame on DCS's own
  // immediate context, before the next frame's copy is recorded there; 2 keeps a second ring as a reserve.
  c.farDepthSlots = GetPrivateProfileIntW(L"Perception", L"FarDepthExportSlots", 1, ini.c_str()) == 2 ? 2 : 1;
  c.farDepthLogProj = static_cast<int>(GetPrivateProfileIntW(L"Perception", L"FarDepthLogProj", 0, ini.c_str()));
  c.farDepthLogProj = (std::max)(0, (std::min)(1000, c.farDepthLogProj));
  c.farDepthPreOverlay = GetPrivateProfileIntW(L"Perception", L"FarDepthPreOverlay", 1, ini.c_str()) != 0;
  {
    wchar_t m[32] = {};
    GetPrivateProfileStringW(L"Perception", L"FarDepthCoverageMode", L"hdr", m, 32, ini.c_str());
    bool invalid = false;
    c.farDepthCoverageMode = ParseFarCoverageMode(m, &invalid);
    if (invalid && !g_farCovInvalidLogged) {
      g_farCovInvalidLogged = true;
      g_farCovInvalidLogs++;
      Log("config: [Perception] FarDepthCoverageMode=%ls is invalid (hdr or overlay); hdr used", m);
    }
  }
  c.farDepthPostOverlay = GetPrivateProfileIntW(L"Perception", L"FarDepthPostOverlay", 1, ini.c_str()) != 0;
  c.farDepthOverlayMask = GetPrivateProfileIntW(L"Perception", L"FarDepthOverlayMask", 0, ini.c_str()) != 0;
  c.devTrimAfterFlySec = (std::max)(0, (std::min)(3600, static_cast<int>(GetPrivateProfileIntW(L"Dev", L"TrimAfterFlySec", 0, ini.c_str()))));
  // GitHub #73 live check: these DcsQvCull_OffParts bits read as turned off in the panel; nothing is switched off.
  c.devOffPartsTest = static_cast<uint32_t>(GetPrivateProfileIntW(L"Dev", L"OffPartsTest", 0, ini.c_str())) &
                      ((1u << qvstatus::kOffPartCount) - 1);
  c.farDepthMaskPostInPlace = GetPrivateProfileIntW(L"Perception", L"FarDepthMaskPostInPlace", 1, ini.c_str()) != 0;
  c.farDepthOverlayTrace =
      (std::max)(0, (std::min)(600, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"FarDepthOverlayTrace", 0,
                                                                           ini.c_str()))));
  c.cockpitMaskExport = GetPrivateProfileIntW(L"Perception", L"CockpitMaskExport", 0, ini.c_str()) != 0;  // R65
  c.cockpitMaskDivisor =
      (std::max)(0, (std::min)(8, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitMaskDivisor", 0, ini.c_str()))));
  c.cockpitMaskViews = static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitMaskViews", 3, ini.c_str())) & 15;
  if (!c.cockpitMaskViews) c.cockpitMaskViews = 3;
  c.cockpitMaskNearM = (std::max)(0.0, (std::min)(20.0, ReadDouble(L"Perception", L"CockpitMaskNearM", 1.0, ini)));
  c.cockpitMaskDilate =
      (std::max)(0, (std::min)(4, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitMaskDilate", 0, ini.c_str()))));
  c.cockpitMaskDump =
      (std::max)(0, (std::min)(300, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitMaskDump", 0, ini.c_str()))));
  c.cockpitMaskLog =
      (std::max)(0, (std::min)(1000, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitMaskLog", 0, ini.c_str()))));
  c.cockpitDepthExport = GetPrivateProfileIntW(L"Perception", L"CockpitDepthExport", 0, ini.c_str()) != 0;  // R69
  c.cockpitDepthDump =
      (std::max)(0, (std::min)(300, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitDepthDump", 0, ini.c_str()))));
  c.cockpitMotionExport = GetPrivateProfileIntW(L"Perception", L"CockpitMotionExport", 0, ini.c_str()) != 0;  // R70
  c.cockpitMotionClass = GetPrivateProfileIntW(L"Perception", L"CockpitMotionClass", 1, ini.c_str()) != 0;
  c.cockpitMotionDump =
      (std::max)(0, (std::min)(300, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitMotionDump", 0, ini.c_str()))));
  // Motion contract revision 4 (docs/FOCUS_MOTION.md): the focus views' MVs and the per-pixel depth plane.
  c.cockpitMotionFocus = GetPrivateProfileIntW(L"Perception", L"CockpitMotionFocus", 0, ini.c_str()) != 0;
  c.cockpitMotionDepth = GetPrivateProfileIntW(L"Perception", L"CockpitMotionDepth", 0, ini.c_str()) != 0;
  {  // [Dev] CockpitMotionFocusAssumeJitterFree (default 0) from the settings' ini, else from the deployed one (as R97's)
    int aj = static_cast<int>(GetPrivateProfileIntW(L"Dev", L"CockpitMotionFocusAssumeJitterFree", -1, ini.c_str()));
    if (aj < 0 && ini != deployedIni)
      aj = static_cast<int>(GetPrivateProfileIntW(L"Dev", L"CockpitMotionFocusAssumeJitterFree", -1, deployedIni.c_str()));
    c.cockpitMotionFocusAssumeJitterFree = aj > 0;
  }
  c.cockpitFgDump =  // R71
      (std::max)(0, (std::min)(300, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitFgDump", 0, ini.c_str()))));
  c.symbologyExport = GetPrivateProfileIntW(L"Perception", L"SymbologyExport", 0, ini.c_str()) != 0;  // R95
  c.symbologyAlpha = GetPrivateProfileIntW(L"Perception", L"SymbologyAlpha", 1, ini.c_str()) != 0;
  c.symbologyHelmetOnly = GetPrivateProfileIntW(L"Perception", L"SymbologyHelmetOnly", 0, ini.c_str()) != 0;  // #64
  {  // R97: [Dev] SymbologyPublishAlways (default 0) from the settings' ini, else from the deployed one
    int pa = static_cast<int>(GetPrivateProfileIntW(L"Dev", L"SymbologyPublishAlways", -1, ini.c_str()));
    if (pa < 0 && ini != deployedIni)
      pa = static_cast<int>(GetPrivateProfileIntW(L"Dev", L"SymbologyPublishAlways", -1, deployedIni.c_str()));
    c.symbologyPublishAlways = pa > 0;
  }
  c.cockpitTrueIpd = static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpd", 0, ini.c_str()));
  if (c.cockpitTrueIpd < 0 || c.cockpitTrueIpd > 2) c.cockpitTrueIpd = 0;
  c.cockpitTrueIpdLighting = GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpdLighting", 1, ini.c_str()) != 0;
  c.cockpitTrueIpdForward = GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpdForward", 1, ini.c_str()) != 0;
  c.cockpitTrueIpdHelmet = GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpdHelmet", 1, ini.c_str()) != 0;
  c.cockpitTrueIpdOwnship =
      std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpdOwnship", 0, ini.c_str())), 0, 2);
  c.cockpitTrueIpdOwnshipOneRead =  // small exact lever R3 (the app writes 1 with the ownship)
      GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpdOwnshipOneRead", 0, ini.c_str()) != 0;
  c.cockpitIpdDormant = GetPrivateProfileIntW(L"Perception", L"CockpitIpdDormant", 1, ini.c_str()) != 0;  // R128
  c.cockpitTrueIpdOverlays = GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpdOverlays", 1, ini.c_str()) != 0;
  c.cockpitTrueIpdOverlayMvp = GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpdOverlayMvp", 1, ini.c_str()) != 0;
  c.cockpitTrueIpdLog =
      (std::max)(0, (std::min)(600, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpdLog", 0,
                                                                           ini.c_str()))));
  c.cockpitTrueIpdPrevLog = (std::max)(
      0, (std::min)(150, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpdPrevLog", 0, ini.c_str()))));
  c.cockpitTrueIpdFrameDump = (std::max)(
      0, (std::min)(600, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpdFrameDump", 0, ini.c_str()))));
  c.cockpitTrueIpdMvpDump = (std::max)(
      0, (std::min)(2000, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpdMvpDump", 0, ini.c_str()))));
  {
    wchar_t dv[32] = {};
    GetPrivateProfileStringW(L"Perception", L"CockpitTrueIpdFrameDumpViews", L"23", dv, 32, ini.c_str());
    int mask = 0;
    for (const wchar_t* q = dv; *q; ++q) {
      if (*q >= L'0' && *q <= L'3') mask |= 1 << (*q - L'0');
      if (*q == L'm' || *q == L'M') mask |= 1 << 4;
    }
    c.cockpitTrueIpdFrameDumpViews = mask ? mask : 0x0C;
  }
  c.cockpitTrueIpdOverlayRestore =
      GetPrivateProfileIntW(L"Perception", L"CockpitTrueIpdOverlayRestore", 0, ini.c_str()) != 0;
  {
    wchar_t op[32] = {};
    GetPrivateProfileStringW(L"Perception", L"CockpitTrueIpdOverlayPath", L"cpu", op, 32, ini.c_str());
    if (_wcsicmp(op, L"d3d11") == 0) {
      c.cockpitTrueIpdOverlayPath = 1;
    } else {
      c.cockpitTrueIpdOverlayPath = 0;
      if (_wcsicmp(op, L"cpu") != 0) Log("config: [Perception] CockpitTrueIpdOverlayPath=%ls is invalid; cpu", op);
    }
  }
  c.cockpitTrueIpdTestShiftMm =
      (std::max)(-40.0, (std::min)(40.0, ReadDouble(L"Perception", L"CockpitTrueIpdTestShiftMm", 0.0, ini)));
  {
    wchar_t hk[64] = {};
    GetPrivateProfileStringW(L"Perception", L"CockpitTrueIpdToggle", L"0:0", hk, 64, ini.c_str());  // R107: off
    if (!ParseHotkey(hk, c.cockpitTrueIpdToggleVk, c.cockpitTrueIpdToggleMods))
      Log("config: [Perception] CockpitTrueIpdToggle=%ls is invalid; key disabled", hk);
  }
  {
    wchar_t g[64] = {};
    GetPrivateProfileStringW(L"Perception", L"FixationDepthTestGaze", L"", g, 64, ini.c_str());
    c.fixationTestGaze = g;
  }
  if (c.statsIntervalSec < 1) c.statsIntervalSec = 1;
  {
    // [General] PerceptionOnly: latched by the initial read (the hooks it
    // leaves out are never installed; nothing installed is taken out later).
    const bool po = initialUnreadable || GetPrivateProfileIntW(L"General", L"PerceptionOnly", 0, ini.c_str()) != 0;
    static bool poChangeLogged = false;
    if (initial) {
      g_perceptionOnly = po;
      poChangeLogged = false;
      if (initialUnreadable)
        Log("config: %ls could not be read at the start: no engine optimization in this DCS session; the other settings "
            "as soon as it can be read", ini.c_str());
      if (po)
        Log("config: perception only ([General] PerceptionOnly=1): fixation depth, far depth export, the DLSS parts, the lamps and the sun's glare and the cockpit "
            "ipd options only; no engine optimization, recorder, benchmark, suite, governor action or engine key; "
            "status word 0");
    } else if (po != g_perceptionOnly.load() && !poChangeLogged) {
      poChangeLogged = true;
      Log("config: [General] PerceptionOnly=%d takes effect at the next DCS start (now %d)", po ? 1 : 0,
          g_perceptionOnly.load() ? 1 : 0);
    }
    if (g_perceptionOnly.load()) c = PerceptionOnlyConfig(c);
  }
  {  // R42 colour modes (color_pass.h): [Color] Mode / ModeKey / Timing, [ColorFix], [ColorEnhanced]
    const int m = static_cast<int>(GetPrivateProfileIntW(L"Color", L"Mode", 0, ini.c_str()));
    g_colorCfg.mode = m >= 0 && m <= 2 ? m : 0;
    g_colorCfg.timing = GetPrivateProfileIntW(L"Color", L"Timing", 0, ini.c_str()) != 0 ? 1 : 0;
    // R47 (dev A/B, default 3): bit 0 normalize the context table at the tone-map arm, bit 1 its state-call toggle
    // points and the normal-not-ours repair.
    cpass::g_armRepair = static_cast<int>(GetPrivateProfileIntW(L"Color", L"ArmRepair", 3, ini.c_str())) & 3;
    // f7 vram-engine-2 (VRAM): the glare / night-vision textures at half the allocation (a periphery up to 1280 px; a
    // wider one switches to the full one by itself). Read with the colour shaders' first compile: from the next DCS start.
    {
      const int half = GetPrivateProfileIntW(L"Color", L"GlareHalfAlloc", 0, ini.c_str()) != 0 ? 1 : 0;
      if (half != cpass::g_glareHalfKey.exchange(half) && (half || !initial))
        Log("config: [Color] GlareHalfAlloc=%d (glare textures at %s allocation; applies when the colour shaders are "
            "first made: at DCS start)", half, half ? "half the" : "the full");
    }
    g_starSize = GetPrivateProfileIntW(L"Color", L"StarSize", 0, ini.c_str()) == 1;  // star_size.h, live
    g_colorCfg.fix = cgrade::ReadModeIni(ini.c_str(), 1);
    g_colorCfg.enh = cgrade::ReadModeIni(ini.c_str(), 2);
    wchar_t hk[64] = {};
    GetPrivateProfileStringW(L"Color", L"ModeKey", L"0:0", hk, 64, ini.c_str());  // default off; 120:6 = Alt+Shift+F9
    if (!ParseHotkey(hk, g_colorKeyVk, g_colorKeyMods)) Log("config: [Color] ModeKey=%ls is invalid; key disabled", hk);
    static int lastIniMode = -1;
    if (g_colorCfg.mode != lastIniMode) g_colorKeyMode = -1;  // a new ini value wins over the key's choice
    lastIniMode = g_colorCfg.mode;
  }
  {  // R51 VrFx (vrfx.h, color_pass.h): [VrFx] GazeDof / GVision, default off; any change applies within a second
    const vrfx::Params p = vrfx::ReadIni(ini.c_str());
    static vrfx::Params last;
    static bool first = true;
    if (first || !vrfx::Same(p, last)) {
      while (vrfx::g_paramLock.test_and_set(std::memory_order_acquire)) YieldProcessor();
      vrfx::g_params = p;
      vrfx::g_paramLock.clear(std::memory_order_release);
      vrfx::g_paramVer++;
      if (!first || p.dof || p.gv)
        Log("config: [VrFx] GazeDof=%d (strength %.2f, max %.1f arcmin, saccade release %d, settle %.0f ms, fade-in "
            "%.0f ms, tolerance %.2f D, fovea guard %.1f deg, pupil %s%.1f mm) GVision=%d (strength %.2f, use gaze %d, "
            "red-out %d, tolerance %.1f G, mode %d)",
            p.dof, p.dofStrength, p.dofMaxArcmin, p.dofSaccadeRelease, p.dofSettleMs, p.dofFadeInMs, p.dofToleranceD,
            p.dofGuardDeg, p.dofPupilMm > 0 ? "fixed " : "from the scene; ", p.dofPupilMm, p.gv, p.gvStrength,
            p.gvUseGaze, p.gvRedout, p.gvTolerance, p.gvMode);
      last = p;
      first = false;
    }
    vrfx::g_wantDof = p.dof != 0;
    vrfx::g_wantGv = p.gv != 0;
  }
  {  // R41 live probes (dev, measure only; color_grade.h): a new non-zero value starts a probe session
    static int lastTone = 0, lastSwap = 0, lastGeo = 0;
    const int tone = static_cast<int>(GetPrivateProfileIntW(L"Color", L"ToneProbe", 0, ini.c_str()));
    const int swap = static_cast<int>(GetPrivateProfileIntW(L"Color", L"SwapProbe", 0, ini.c_str()));
    const int geo = GetPrivateProfileIntW(L"Suite", L"GeoOnlyProbe", 0, ini.c_str()) != 0 ? 1 : 0;
    cgrade::g_toneProbeViews = static_cast<int>(GetPrivateProfileIntW(L"Color", L"ToneProbeViews", 15, ini.c_str())) & 15;
    cgrade::g_toneProbeHdr = GetPrivateProfileIntW(L"Color", L"ToneProbeHdr", 0, ini.c_str()) != 0 ? 1 : 0;
    if (tone != lastTone && tone > 0) cgrade::g_toneProbeReq = tone;
    if (swap != lastSwap && swap > 0) cgrade::g_swapProbeReq = swap;
    if (geo != lastGeo) Log("probe: [Suite] GeoOnlyProbe=%d (focus main G-buffer into an off-target viewport; lossy, test only)", geo);
    cgrade::g_geoOnlyProbe = geo;
    lastTone = tone;
    lastSwap = swap;
    lastGeo = geo;
    // fg-ghosting: [Perception] SymbologyTraceEffects (dev, measure only; fixation_depth.h EffectsTraceBoundary).
    symtrcfg::g_fx = (std::max)(0, (std::min)(400, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"SymbologyTraceEffects", 0, ini.c_str()))));
    // R94: [Perception] SymbologyTrace (dev, measure only; sym_trace_cfg.h): a new value > 0 starts a session.
    const int st = static_cast<int>(GetPrivateProfileIntW(L"Perception", L"SymbologyTrace", 0, ini.c_str()));
    symtrcfg::Configure(st, static_cast<int>(GetPrivateProfileIntW(L"Perception", L"SymbologyTraceViews", 15, ini.c_str())),
                        static_cast<int>(GetPrivateProfileIntW(L"Perception", L"SymbologyTraceSegments", 0, ini.c_str())),
                        static_cast<int>(GetPrivateProfileIntW(L"Perception", L"SymbologyTraceTone", 1, ini.c_str())),
                        g_devDir.empty() ? g_dir : g_devDir);
  }
  g_cfg = c;
  ApplyR90Config();
  if (reloadChanged && c.reloadFrameTimes) ArmReloadFrameTimes(reloadWhen, g_lastIniChanges);  // R142
  if (g_perceptionOnly.load()) {
    PerceptionOnlyFlags();
    return;
  }
  // Q7 (2026-12-14, 2026-12-16): the VB pin's NVAPI bind and CreateBuffer hook now, ~1.3 s before the Apply chain below
  // ends (DCS started with a mission is loading it already, its billboard VBs come ~20 s later; vb_pin.h AtStart)
  if (initial) VbPinAtStart();
  // R142: only an engine key's new value turns the kill switch back ON (before: any new mtime did, so DCS Control's
  // Live write of a colour key re-enabled the optimizations the pilot had switched off in flight).
  // The collect hook missing (worker.inc: g_collectMissing): latched off for the session, no key turns it back on.
  if (!initial && engineKeyChanged && g_collectMissing.load()) {
    Log("hotkey: engine optimizations stay OFF (latched off for this session: the collect hook is not installed)");
  } else if (!initial && engineKeyChanged && g_engineOff.exchange(false)) {
    OnEngineSwitch();
    std::string keys;
    for (const inidiff::Change& ch : g_lastIniChanges)
      if (ch.engine && keys.size() < 400) keys += (keys.empty() ? "" : ", ") + inidiff::Item(ch);
    Log("hotkey: engine optimizations back ON (ini engine key changed: %s)", keys.c_str());
  } else if (!initial && reloadChanged && g_engineOff.load()) {
    Log("hotkey: engine optimizations stay OFF (the ini reload changed no engine key)");
  }
  ApplyLoadedConfig(c);
}

// The Apply chain of an ini (re)load outside PerceptionOnly: every engine flag and Apply* from the configuration and
// the kill switch.
void ApplyLoadedConfig(const Config& c) {
  ApplyDiagnostics(c.diagnostics);  // R144: a live 0 -> 1 installs the measurement hooks (not an engine key)
  g_enabled = c.enabled;
  g_debugHole = c.debugHole;
  g_partitionBoost = c.partitionBoost && !g_engineOff.load();
  g_allocSlabBytes = static_cast<uint32_t>(c.slabBytes);
  g_allocSlabsOn = c.allocSlabs && !g_engineOff.load();
  ApplyAllocSlabs();  // R144: install on a live enable
  g_texDedupeOn = c.texDedupe && !g_engineOff.load();
  ApplyTextureHook();
  g_triPlainOn = c.triPlain && !g_engineOff.load();
  ApplyTriCounter();
  g_cbSkipOn = c.cbSkip && !g_engineOff.load();
  ApplyCbSkip();
  g_costWeightsOn = c.costWeights && !g_engineOff.load();
  ApplyCostWeights();  // R142: install on a live enable
  g_cbUploadSkipOn = c.cbUploadSkip && !g_engineOff.load();
  ApplyCbUpload();
  g_pacerLowPowerOn = c.pacerLowPower && !g_engineOff.load();
  ApplyPacer();
  g_taskClockOn = c.taskClock && !g_engineOff.load();
  ApplyTimerConfig();
  ApplyTaskClock();
  g_frameHeapOn = c.frameHeapSlabs && !g_engineOff.load();
  if (g_frameHeapOn.load()) ApplyFrameHeap();
  g_shadowTexSkipOn = c.shadowTexSkip && !g_engineOff.load();
  ApplyShadowTexSkip();
  ApplyBigPages(c.bigPages && !g_engineOff.load());
  ApplyParUpload(c.parUpload && !g_engineOff.load());
  ApplyDirectUpload(c.directUpload && !g_engineOff.load());
  ApplySplitFilter(c.splitFilter && !g_engineOff.load());
  ApplyShadowInst();
  ApplyShadowBatch();
  ApplyGBufferBatch();
  ApplyShadowRecorder();
  ApplyGBufferRecorder();
  ApplyPassFlush();
  ApplySrvTailTrim(c.srvTailTrim && !g_engineOff.load());
  ApplyFxApplySkip(g_engineOff.load() ? 0 : c.fxApplySkip, c.fxApplySkipVerify, c.fxApplySkipVerifyEvery);
  ApplyWaterSkip(g_engineOff.load());  // W1 (hot reload; nothing installed while the key stays 0)
  ApplyWaterMerge(g_engineOff.load());  // F9 (live; nothing installed while the keys stay 0)
  ApplyPrefetch();
  ApplyHoldYaw(c.holdYawDeg);
  ApplyPoseTest(c.holdPitchDeg, c.poseRotateDps, c.holdPose, c.poseWallClock);
  SetTimerResolution(c.fineTimer);
  g_d3dMode = c.d3dFilter ? 1 : 0;
  g_shadowTight = c.shadowTight;
  g_shadowDebugInvert = c.shadowDebugInvert;
  Log("config: enabled=%d debugHole=%d keepFraction=%.3f safetyNdc=%.3f saccadeDeg=%.2f "
      "saccadeHold=%d focusRatio=%.2f apexTol=%.3f collectThreadsMax=%d",
      c.enabled, c.debugHole, c.keepFraction, c.safetyNdc, c.saccadeDeg, c.saccadeHoldFrames,
      c.focusRatio, c.apexTolerance, c.collectThreadsMax);
}

// R142 [Log] ReloadFrameTimes=1 (default 0, measure only): for each reload that changed a key, the frame intervals
// of perfgov's ring (gov.h, about 45 s at 90 fps) from 12 s before to 2 s after the reload: one "reload frametimes:"
// line (baseline 12..2 s before, the 2 s before, the 2 s after: p50 / p99 / max) and a CSV next to the log
// (reload_frametimes_<date>_<time>.csv: frame offset, ms from the reload at the frame's end, interval ms). Written
// by the worker 2.5 s after the reload; at most 4 pending, a fifth reload within that time is not captured.
struct ReloadFtPending {
  bool used = false;
  uint64_t frame = 0;   // perfgov::g_frames at the reload
  ULONGLONG tick = 0;   // GetTickCount64 at the reload
  std::string when, keys;
  SYSTEMTIME st{};
};
ReloadFtPending g_reloadFt[4];
std::atomic<uint64_t> g_reloadFtWritten{0};  // lines written (tests)

void ArmReloadFrameTimes(const std::string& when, const std::vector<inidiff::Change>& changes) {
  for (ReloadFtPending& p : g_reloadFt) {
    if (p.used) continue;
    p.used = true;
    p.frame = perfgov::g_frames.load(std::memory_order_acquire);
    p.tick = GetTickCount64();
    p.when = when;
    p.keys.clear();
    for (const inidiff::Change& ch : changes) {
      if (p.keys.size() > 200) {
        p.keys += ", ...";
        break;
      }
      p.keys += (p.keys.empty() ? "" : ", ") + inidiff::Utf8(ch.sec) + "." + inidiff::Utf8(ch.key);
    }
    GetLocalTime(&p.st);
    return;
  }
  Log("reload frametimes: at %s not captured (4 captures pending)", when.c_str());
}

// Worker, every loop (50 ms): writes the captures whose 2 s after the reload are over. force: now (tests).
void TickReloadFrameTimes(bool force = false) {
  const ULONGLONG now = GetTickCount64();
  for (ReloadFtPending& p : g_reloadFt) {
    if (!p.used || (!force && now - p.tick < 2500)) continue;
    p.used = false;
    const uint64_t to = perfgov::g_frames.load(std::memory_order_acquire);
    const uint64_t keep = perfgov::kRing - 64;
    uint64_t from = p.frame > keep ? p.frame - keep : 0;
    if (to - from > keep) from = to - keep;  // the reload's own frame is always kept (2.5 s < the ring's span)
    const uint64_t split = p.frame < from ? from : p.frame;
    std::vector<float> before, after;
    for (uint64_t k = from; k < to; ++k) (k < split ? before : after).push_back(perfgov::g_ring[k % perfgov::kRing]);
    const reloadft::Result r = reloadft::Compute(before, after);
    g_reloadFtWritten.fetch_add(1);
    if (!r.base.n && !r.pre.n && !r.post.n) {
      Log("reload frametimes: at %s no frames (menu, loading or paused); keys %s", p.when.c_str(), p.keys.c_str());
      continue;
    }
    // The CSV: frames from 12 s before to 2 s after, the time of each frame's end relative to the reload.
    std::wstring name;
    {
      wchar_t n[96];
      swprintf_s(n, L"reload_frametimes_%04d%02d%02d_%02d%02d%02d_%03d.csv", p.st.wYear, p.st.wMonth, p.st.wDay,
                 p.st.wHour, p.st.wMinute, p.st.wSecond, p.st.wMilliseconds);
      name = (g_devDir.empty() ? g_dir : g_devDir) + n;
    }
    FILE* f = nullptr;
    bool wrote = false;
    if (_wfopen_s(&f, name.c_str(), L"wb") == 0 && f) {
      wrote = true;
      fprintf(f, "frame,t_ms,ft_ms\r\n");
      double t = 0;
      std::vector<std::pair<double, float>> rows;
      for (size_t i = before.size(); i-- > 0;) {
        if (t > 12000) break;
        rows.push_back({-t, before[i]});
        if (before[i] > 0) t += before[i];
      }
      for (size_t i = rows.size(); i-- > 0;)
        fprintf(f, "%d,%.3f,%.3f\r\n", -static_cast<int>(i) - 1, rows[i].first, rows[i].second);
      t = 0;
      for (size_t i = 0; i < after.size() && t < 2000; ++i) {
        if (after[i] > 0) t += after[i];
        fprintf(f, "%d,%.3f,%.3f\r\n", static_cast<int>(i), t, after[i]);
      }
      fclose(f);
    }
    Log("reload frametimes: at %s baseline p50/p99/max=%.2f/%.2f/%.2f ms (%d frames, 12..2 s before), before "
        "p99/max=%.2f/%.2f ms (%d), after p50/p99/max=%.2f/%.2f/%.2f ms (%d frames, 2 s); keys %s; csv %ls",
        p.when.c_str(), r.base.p50, r.base.p99, r.base.max, r.base.n, r.pre.p99, r.pre.max, r.pre.n, r.post.p50,
        r.post.p99, r.post.max, r.post.n, p.keys.c_str(), wrote ? name.c_str() : L"(not written)");
  }
}
