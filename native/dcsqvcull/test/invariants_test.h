// Offline invariants of the engine module against DCS Control's own ini (the parts table: src/main/parts.inc):
//   1. registration: every Config field is a row of kEngineParts (src/main/parts.inc) or classified here as not a part;
//   2. all off = stock: the app's "every Engine option off" ini (test/app_ini/engine_all_off.ini, written by
//      DcsVr.Tests) configures no part, and after LoadConfig and the worker's TickEngineParts none is requested;
//   3. kill switch = stock: every part configured (the app's all-on ini plus the module-only keys), the kill switch on:
//      SetEngineOff(true) and TickEngineParts leave no part requested; the worker-loop parts pass it to their ticks;
//   4. round trip: every key in both app inis is read back by the module with the value written;
//   5. defaults: the module default of every user-facing key (no ini) is the value in kKeys (a change is deliberate).
// No DCS module is loaded: installs fail offline, so `requested` is set to "on" by hand first where its off path is a
// plain assignment (the kill switch must clear it); the rest read the module's real state.
#pragma once
#include <filesystem>
#include <regex>

namespace invtest {

std::wstring ExeDir() {
  wchar_t p[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, p, MAX_PATH);
  std::wstring d(p);
  return d.substr(0, d.find_last_of(L"\\/") + 1);
}
std::wstring EnvDir(const wchar_t* name, const std::wstring& fallback) {
  wchar_t env[MAX_PATH] = {};
  const DWORD n = GetEnvironmentVariableW(name, env, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return fallback;
  std::wstring d(env);
  if (d.back() != L'\\' && d.back() != L'/') d += L'\\';
  return d;
}
// The module's sources (CMake copies them to <build>\src) and the app's inis (<build>\app_ini).
std::wstring SrcDir() { return EnvDir(L"DCSQV_SRC_DIR", ExeDir() + L"..\\src\\"); }
std::wstring IniDir() { return EnvDir(L"DCSQV_APP_INI_DIR", ExeDir() + L"..\\app_ini\\"); }
std::string ReadText(const std::wstring& path) {
  std::string s;
  FILE* f = nullptr;
  if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return s;
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
  fclose(f);
  return s;
}
// A source of the module (its path below src) with its parts put in where it includes them: #include "<name>/<part>.inc",
// the folder named after the file (fixation_depth.h, src\fixation_depth).
std::string ReadSource(const std::string& name) {
  auto wide = [](const std::string& x) { return std::wstring(x.begin(), x.end()); };
  std::string s = ReadText(SrcDir() + wide(name));
  const std::string stem = name.substr(0, name.find_last_of('.'));
  const std::string inc = "#include \"" + stem + "/";
  for (size_t at = 0; (at = s.find(inc, at)) != std::string::npos;) {
    const size_t from = at + inc.size(), quote = s.find('"', from), end = s.find('\n', from);
    if (quote == std::string::npos || end == std::string::npos) break;
    const std::string part = ReadText(SrcDir() + wide(stem + "\\" + s.substr(from, quote - from)));
    s.replace(at, end - at, part);
    at += part.size();
  }
  return s;
}
std::set<std::string> Words(const char* list) {
  std::set<std::string> s;
  std::string w;
  for (const char* p = list;; ++p) {
    if (*p && *p != ' ') {
      w += *p;
      continue;
    }
    if (!w.empty()) s.insert(w);
    w.clear();
    if (!*p) break;
  }
  return s;
}

// ---- 1. registration -------------------------------------------------------------------------------------------
// The Config fields that are not engine parts, by kind. A new field must go into kEngineParts or one of these.
struct NotParts {
  const char* why;
  const char* fields;
};
const NotParts kNotParts[] = {
    {"tuning of a part: acts only while that part is on",
     "keepFraction safetyNdc nativeKeepFraction saccadeDeg saccadeHoldFrames focusRatio apexTolerance debugHole "
     "shadowMarginFrac shadowMarginMin shadowFloorY slabBytes pacerTimeoutUs "
     "cascadeCacheMask cascadeCacheMaxAge cascadeCacheMarginPct cascadeCacheVerify cascadeCacheNear "
     "threeViewsStripNdc threeViewsIsolate threeViewsKeyVk threeViewsKeyMods splitFilterOps shadowRecorderScope "
     "shadowRecorderWaitUs shadowRecorderPriority shadowRecorderSplit shadowRecorderHelpers shadowRecorderInstancing "
     "shadowRecorderNest smallGpuBundle recordersEmulatedLists focusTwinInstancer suiteFocusTwinTapBaseline "
     "suiteFocusTwinEarlyStop suiteFocusTwinShadow suiteFocusTwinAuditEvery suiteFocusTwinTrust suiteFocusTwinIsland "
     "suiteFocusTwinChunk suiteFocusTwinPredTol suiteFocusTwinPatches suiteFocusTwinVerify gbufferRecorderScope "
     "gbufferRecorderWaitUs gbufferRecorderIsland gbufferRecorderMaxSegments gbufferRecorderHelpers "
     "gbufferRecorderCockpit gbufferRecorderByOrdinal fxApplySkipVerify fxApplySkipVerifyEvery fxApplySkipLogSec "
     "waterProbe prefetchWindowMs prefetchTableBits prefetchSpinCap placeRecheckSec placeRecheckMode shadowPlanWaitUs "
     "bigPageBytes billboardVbSpreadPasses billboardPackShippedOnly billboardSmallMeshes asubGpuGridVerifySec passInfoCache waterMergeLogSec"},
    {"N4 trees by limit (trees_by_limit.h): steps the distant-tree spread's key only, nothing of its own; off by default",
     "treesByLimit treesByLimitGpuMs treesByLimitRtMs treesByLimitMarginMs treesByLimitSec treesByLimitDwellSec "
     "treesByLimitRenderPct treesByLimitPinnedGpuMs treesByLimitPinnedRtMs "
     "treesByLimitPinnedMarginMs"},
    {"f7 d3d11 submission thread (d3d11_submit_wire.h): its own latched kill path (the engine kill switch, the key at 0, "
     "a foreign table or dispatch entry, payload stop) in the submit worker's tick; prototype, off by default",
     "submitThread submitThreadLogSec submitThreadPause mtLockBench"},
    {"R2 prefilter size cache and the 2026-12-14 O2 fast reject (vb_spread.h): the prefilter's own table and where its "
     "rejects go, exact (one-way); off by default",
     "billboardPrefilterCache billboardFastReject"},
    {"terrain item list read ahead (terrain_slots.h): prefetch instructions in DCS's own item loop, exact; the worker passes 0 "
     "under the kill switch; off by default",
     "terrainPrefetch terrainPrefetchAhead"},
    {"small payload savings as one set (config.inc kPl*): how our own hooks count, check and signal, exact; off by default",
     "payloadLean"},
    {"the hooks' locks as one set (config.inc kHl*): how our own hooks count, exact; off by default",
     "hookLean"},
    {"terrain tiles watch (clip_watch.h): counts the writes into DCS's ground texture arrays, every call forwarded unchanged; the worker "
     "passes it off under the kill switch; off by default",
     "terrainTilesWatch"},
    {"extended IPD dormancy (cockpit_ipd.h LearnFrameH0): the learner's sampling rate only; off by default",
     "cockpitIpdLearnSparse"},
    {"cull of the distant trees (tree_cull.h): 1 only counts; 2 and 3 drop trees that cannot be seen, exact; the kill switch stops it "
     "(diag.inc TreeTick); off by default",
     "treeCull"},
    {"cull of the periphery terrain (compute_cull_lever.h): 1 only counts; 2 and 3 drop triangles that touch no sample, exact; the kill "
     "switch stops it (diag.inc CullTick); off by default",
     "computeCull computeCullFloor computeCullFocus computeCullFocusFloor computeCullMB"},
    {"leaving out the terrain items a proof shows empty (empty_item_lever.h): exact, checked and read back; the worker passes it off "
     "under the kill switch, a benchmark and PerceptionOnly (worker.inc lk.on); off by default",
     "emptyItemSkip emptyItemSkipFlight emptyItemSkipAhead emptyItemSkipView emptyItemSkipVert emptyItemSkipLean emptyItemSkipCascade emptyItemSkipMove emptyItemSkipLogSec"},
    {"cube overlap (cube_overlap.h): the same dispatches without waits nothing needs, or one dispatch checked bit for bit on this GPU, exact, off for the session when runs break or the check differs; the "
     "worker passes 0 under the kill switch, SetEngineOff clears it at once; off by default",
     "cubeOverlap"},
    {"late draw runs (late_run.h): state calls of the transparent passes that repeat the last draw's left out, exact, checked and "
     "off for the session at a difference; the worker passes it off under the kill switch, SetEngineOff clears it at once; off by default",
     "lateDrawRuns lateDrawRunsVerify lateDrawRunsLogSec"},
    {"governor: steps the recorders' settings only, nothing of its own",
     "govEnabled govGpuBusyPct govRenderIdlePct govCpuBusyPct govGpuFreePct govGpuFullPct govWindowSec govNeedSec "
     "govDwellSec govMinGainPct govTrialSec govRecheckSec govRevertBackoffSec govCadenceGpuPct govCadenceFreePct "
     "govCadenceRenderPct govCadenceReachPct"},
    {"measurement, test or log only: acts while a suite, benchmark, probe or dump runs (dev ini), or only logs",
     "cubeOverlapLogSec statsIntervalSec dumpViews benchBlocks benchBlockSec benchSettleSec benchAutoStartSec benchThreadsB "
     "profileSeconds profileThreads profilePeriodMs profilePayload suiteProfile suiteSelfTest suiteBenchPartition suiteBenchIsolation "
     "suiteBenchTimerRes diagnostics suiteBenchShadow suiteBenchAllocSlabs suiteBenchTexDedupe suiteBenchEngine "
     "motionSeconds suiteQuick suiteBenchTriPlain suiteBenchCbSkip suiteBenchMicro suiteBenchCostWeights suiteTerrain "
     "suiteBenchCbUpload suiteBenchPacer motionSweep motionProfile motionTaxi suiteBenchShadowTex suiteBenchTexTable "
     "suiteBenchBigPages suiteBenchParUpload suiteDirectUploadVerify suiteBenchDirectUpload motionCounters "
     "suiteShadowInstCompile suiteGBufferInstCompile suiteGBufferTexCount suiteFxApplyCount suiteCbShareCount terrainPrefetchSpanSec suitePerEyePassCensus "
     "suiteDirectUploadCount suiteSrvSpanCount suiteJoinTailCount suiteShadowRecCount suiteGBufferRecCount "
     "suiteForwardRecCount suiteForwardSplit suiteGpuPassTiming suiteGpuPassStats suiteGpuPassTimingMode suiteGapAttrib suiteGapAttribCalEvery "
     "suiteGapAttribDump gapDev suitePeriphLodTiming "
     "suitePeriphLodImage suiteBenchPeripheralLod dlssInstrument dlssReplayLegacy dlssReplayVerify dlssReplayLean suiteCascadeCacheTiming suiteChainFastTiming "
     "suiteChainFastVerify suiteChainDeriveCensus suiteChainDeriveCensusMB suiteThreeViewsTiming suiteEarlyShaderCensus "
     "suitePeriphCensus suiteShaderFastTiming suiteShaderFastVerify suiteVramCount suiteVramCountSec "
     "suiteVramCountCreates suiteSplitFilterVerify suiteBenchSplitFilter suiteShadowInstVerify suiteBenchShadowInst "
     "suiteBenchShadowPlanAsync suiteShadowRecVerify suiteShadowRecVerifySec suiteBenchShadowRecorder "
     "suiteGBufferInstVerify suiteBenchGBufferInst suiteGBufferRecVerify suiteGBufferRecVerifySec "
     "suiteGBufferRecVerifyLive suiteGBufferRecVerifyNoLatch suiteGBufferRecVerifyDump suiteGBufferRecVerifyDumpAll "
     "suiteGBufferRecVerifyStride suiteBenchGBufferRecorder suiteBenchPassFlush suiteBenchPassFlushMask "
     "suiteSrvTailTrimVerify suiteSrvTailTrimVerifySec suiteBenchSrvTailTrim suiteBenchFxApplySkip "
     "suiteWaterSkipTiming suiteWaterSkipTimingFrames suiteBenchPrefetch benchPassMs frameAb frameAbLever frameAbMask "
     "frameAbFrames frameAbGuard frameAbPassMs frameAbLogSec diagBlackBox diagBlackBoxSec diagBlackBoxGpuEvery "
     "diagVertItems diagVertItemsSec "
     "diagTerrainItems diagTerrainItemsSec diagTerrainItemsEmptyEvery diagTerrainItemsScope diagTerrainPhases diagTerrainPhasesSec "
     "diagFrameMarks contractEnable contractLogSec contractLuaCrossCheck contractRawModelTime diagShaderCatalog diagShaderCatalogDir suitePassTimelineSec "
     "suiteChainCensusSec suiteGpuBundleTiming suiteGpuBundlePairs suiteBenchPrefetchTableBits "
     "suiteBenchGBufferRecorderCockpit suiteLabel threadCensus threadCensusSec frameTimeline timelineSec poseProbe "
     "eventLog holdYawDeg holdPitchDeg holdPose poseWallClock poseRotateDps suiteYawScan suiteYawProfile "
     "suiteYawProfileStep suiteRotationProfile suiteRotationDegPerSec suiteRotationSeconds suiteFrameStartGap "
     "suiteFrameStartGapSec suiteRunnableThreads suiteRunnableThreadsSec suiteRunnableThreadsEvery suiteBenchFrameHeap "
     "billboardVbSpreadTiming billboardVbSpreadTimePasses billboardVbSpreadLogSec billboardVbSpreadBlock asubGpuGridTiming asubGpuGridLogSec "
     "asubGpuGridBlock smallExactOff rtLeanOff smallRt2Timing smallExactLogSec smallExactBlock smallExact2Off suitePassInfoCacheVerify "
     "suiteCheckBoundCacheVerify rtmLightDiag rtmEmptyIndirect rtmEmptyEvery rtmEmptyOracle rtmEmptyOracleEvery rtmEmptyOracleDump rtmEmptyItemsCount rtmEmptyItemsCountDir rtmEmptyItemsSkip rtmEmptyItemsSkipList rtmEmptyItemSkipSplit rtmEmptyItemSkipVertSplit rtmEmptyItemSkipLeanSplit rtmEmptyItemSkipCascadeSplit rtmTerrainRt "
     "rtmLogSec rtmBlock ownCensusOn ownCensusLogSec ownCensusBlock "
      "tcenOn tcenSec tcenEvery tcenBlock trecObserve trecReplay trecVerify trecVerifySec trecAlternate trecLogSec trecBlock tholdOn tholdWithSkip tholdSample tholdLogSec tholdBlock "
     "suiteBenchFilter suiteBenchCull suiteBenchThreads suiteBenchTimer d3dMeter recorderDetail logCensus costTiming maskReplayCensus perfIntervalSec "
     "reloadFrameTimes vramIntervalSec devTrimAfterFlySec devOffPartsTest shadowDebugInvert waterFrustumLog logicWait "
     "frameBudget frameBudgetMaxUs treeCullLogSec treeCullCheck computeCullLogSec stereoTerrain stereoTerrainArm computeCullCheck"},
    {"perception / visual feature (Depth boost, far depth, Framegen exports, night tone): not an engine "
     "optimization, outside the kill switch by design",
     "fixationDepth altitudeExport sceneCutReset depthGrid fixationDepthVerify fixationDepthDump fixationTestGaze farDepthExport "
     "farDepthSlots farDepthLogProj farDepthPreOverlay farDepthCoverageMode farDepthPostOverlay farDepthOverlayMask farDepthMaskPostInPlace farDepthOverlayTrace "
     "cockpitMaskExport cockpitMaskDivisor cockpitMaskViews cockpitMaskNearM cockpitMaskDilate cockpitMaskDump "
     "cockpitMaskLog cockpitDepthExport cockpitDepthDump cockpitMotionExport cockpitMotionClass cockpitMotionDump "
     "cockpitMotionFocus cockpitMotionDepth cockpitMotionFocusAssumeJitterFree "
     "cockpitFgDump symbologyExport symbologyAlpha symbologyPublishAlways symbologyHelmetOnly cockpitTrueIpd cockpitTrueIpdLighting "
     "cockpitTrueIpdForward cockpitTrueIpdHelmet cockpitTrueIpdOwnship cockpitTrueIpdOwnshipOneRead cockpitIpdDormant "
     "cockpitTrueIpdOverlays "
     "cockpitTrueIpdOverlayMvp cockpitTrueIpdLog cockpitTrueIpdPrevLog cockpitTrueIpdFrameDump cockpitTrueIpdMvpDump "
     "cockpitTrueIpdFrameDumpViews cockpitTrueIpdOverlayRestore cockpitTrueIpdOverlayPath cockpitTrueIpdTestShiftMm "
     "cockpitTrueIpdToggleVk cockpitTrueIpdToggleMods nightTone nightFloor nightToe nightEv nightGate colorCheckBoundCache lampLight sunGlare"},
    {"DLSS part (fixes for DCS's own DLSS: per-view presets, edge repair, light / effect / glass motion, auto exposure, "
     "idle-set release): not an engine optimization since 0.7.4, ticked in PerceptionOnly too and outside the kill "
     "switch, with its own kill input (worker.inc TickDlssParts, toggle_dlss.flag)",
     "dlssPeripheryPreset dlssFocusPreset dlssIgnoreDriverPreset dlssReleaseIdleSets dlssReleaseAfterEvals "
     "dlssForceAutoExposure dlss"},
    {"infrastructure: the mode latch, the keys, lossless patch / log / safety paths",
     "perceptionOnly toggleVk toggleMods developerKeys proxyGuard patchMode asyncLog"},
};

// Config's field names, from config.inc's struct.
std::vector<std::string> ConfigFields(const std::string& src) {
  std::vector<std::string> out;
  const size_t a = src.find("struct Config {"), e = a == std::string::npos ? a : src.find("\n};", a);
  if (e == std::string::npos) return out;
  const std::regex decl(R"(^\s*(bool|int|double|uint32_t|std::wstring|std::string|dkeys::Values)\s+([^;]+);)");
  size_t pos = a;
  while (pos < e) {
    size_t nl = src.find('\n', pos);
    if (nl == std::string::npos || nl > e) nl = e;
    std::string line = src.substr(pos, nl - pos);
    pos = nl + 1;
    const size_t cm = line.find("//");
    if (cm != std::string::npos) line.resize(cm);
    std::smatch m;
    if (!std::regex_search(line, m, decl)) continue;
    std::string names = m[2].str();
    size_t s = 0;
    while (s <= names.size()) {
      size_t c = names.find(',', s);
      if (c == std::string::npos) c = names.size();
      std::string d = names.substr(s, c - s);
      d = d.substr(0, d.find('='));
      const size_t b = d.find_first_not_of(" \t"), z = d.find_last_not_of(" \t\r");
      if (b != std::string::npos) out.push_back(d.substr(b, z - b + 1));
      s = c + 1;
    }
  }
  return out;
}

void Registration() {
  const std::string cfg = ReadText(SrcDir() + L"main\\config.inc"), parts = ReadText(SrcDir() + L"main\\parts.inc");
  const std::vector<std::string> fields = ConfigFields(cfg);
  std::set<std::string> inParts;
  {
    const size_t a = parts.find("kEngineParts[] = {"), e = a == std::string::npos ? a : parts.find("\n};", a);
    const std::string table = e == std::string::npos ? std::string() : parts.substr(a, e - a);
    const std::regex use(R"(\bc\.(\w+))");
    for (std::sregex_iterator it(table.begin(), table.end(), use), end; it != end; ++it) inParts.insert((*it)[1].str());
  }
  std::map<std::string, int> classified;
  for (const NotParts& n : kNotParts)
    for (const std::string& f : Words(n.fields)) ++classified[f];
  int unclassified = 0, both = 0, twice = 0, unknown = 0;
  const std::set<std::string> fieldSet(fields.begin(), fields.end());
  for (const std::string& f : fields) {
    const bool p = inParts.count(f) != 0, c = classified.count(f) != 0;
    if (!p && !c) {
      ++unclassified;
      printf("     Config.%s is neither an engine part (src/main/parts.inc) nor classified (invariants_test.h kNotParts)\n",
             f.c_str());
    }
    if (p && c) {
      ++both;
      printf("     Config.%s is an engine part and also classified as not one\n", f.c_str());
    }
  }
  for (const auto& kv : classified) {
    if (kv.second > 1) ++twice, printf("     Config.%s is classified twice\n", kv.first.c_str());
    if (!fieldSet.count(kv.first)) ++unknown, printf("     kNotParts names %s, which Config does not have\n", kv.first.c_str());
  }
  for (const std::string& f : inParts)
    if (!fieldSet.count(f)) ++unknown, printf("     parts.inc reads c.%s, which Config does not have\n", f.c_str());
  printf("     Config fields: %zu (%zu read by %d engine parts, %zu classified as not parts)\n", fields.size(),
         inParts.size(), kEnginePartCount, classified.size());
  Check(fields.size() > 250 && inParts.size() > 30 && unclassified == 0 && both == 0 && twice == 0 && unknown == 0,
        "invariants: every Config field is an engine part (parts.inc kEngineParts) or classified as not one, once");
  // The parts that may stay on under the kill switch: exactly the pre-kill-switch research experiments (a new part
  // cannot join them silently).
  std::set<std::string> none;
  for (const EnginePart& p : kEngineParts)
    if (p.gate == kGateNone) none.insert(p.name);
  Check(none == std::set<std::string>{"peripheral exclusion", "collect threads max", "tight shadow casters",
                                      "D3D state filter (old)", "fine timer resolution"},
        "invariants: only the five research experiments ([Cull] Enabled, CollectThreadsMax, TightCasters, [D3D] "
        "Filter, FineTimerResolution) are outside the kill switch");
}

// ---- helpers for the config passes -----------------------------------------------------------------------------
struct Saved {
  Config cfg = g_cfg;
  std::wstring dir = g_dir;
  bool engineOff = g_engineOff.load(), po = g_perceptionOnly.load(), startDone = g_startInstallsDone.load();
  bool enabled = g_enabled.load(), hole = g_debugHole.load(), tight = g_shadowTight.load(), beeps = g_beeps.load();
  bool wantDof = vrfx::g_wantDof.load(), wantGv = vrfx::g_wantGv.load();
  int d3d = g_d3dMode.load(), colorKeyVk = g_colorKeyVk, colorKeyMods = g_colorKeyMods;
  cpass::Cfg color = g_colorCfg;
  ~Saved() {
    g_cfg = cfg;
    g_dir = dir;
    g_engineOff = engineOff;
    g_perceptionOnly = po;
    g_startInstallsDone = startDone;
    g_enabled = enabled;
    g_debugHole = hole;
    g_shadowTight = tight;
    g_beeps = beeps;
    vrfx::g_wantDof = wantDof;
    vrfx::g_wantGv = wantGv;
    g_d3dMode = d3d;
    g_colorKeyVk = colorKeyVk;
    g_colorKeyMods = colorKeyMods;
    g_colorCfg = color;
    SetTimerResolution(false);
  }
};

std::wstring IniPath() { return g_dir + L"DcsQvCull.ini"; }
void WriteIni(const std::string& text) {
  FILE* f = nullptr;
  _wfopen_s(&f, IniPath().c_str(), L"wb");
  if (!f) return;
  fwrite(text.data(), 1, text.size(), f);
  fclose(f);
}
void SetKey(const wchar_t* sec, const wchar_t* key, const wchar_t* v) {
  WritePrivateProfileStringW(sec, key, v, IniPath().c_str());
}
// LoadConfig(true) on the current file. engineOff: the kill switch is on before it (nothing installs).
void Load(bool engineOff) {
  g_engineOff = engineOff;
  g_startInstallsDone = false;  // ApplyDiagnostics / live installs: nothing offline
  LoadConfig(true);
}

std::string Configured(const Config& c, bool skipExempt) {
  std::string s;
  for (const EnginePart& p : kEngineParts) {
    if (skipExempt && !strcmp(p.name, "worker placement")) continue;
    if (p.configured(c)) s += (s.empty() ? "" : ", ") + std::string(p.name);
  }
  return s;
}

// ---- 2. all off = stock ----------------------------------------------------------------------------------------
void AllOff(const std::string& offIni) {
  WriteIni(offIni);
  Load(false);
  // [Threads] WorkerPlacement (default 2) is not on the Engine page and the app writes it only in developer mode: it
  // moves only DCS Control's own threads (thread_place.h: DCS's threads are never touched), so it is exempt here.
  const std::string cfg = Configured(g_cfg, true);
  if (!cfg.empty()) printf("     all off still configures: %s\n", cfg.c_str());
  TickEngineParts();
  const std::string req = EnginePartsRequested();
  if (!req.empty()) printf("     all off still requests: %s\n", req.c_str());
  const uint64_t w = ComputeStatus();
  Check(!g_perceptionOnly.load() && cfg.empty() && req.empty() && qvstatus::ConfiguredCount(w) == 0 &&
            qvstatus::ActiveCount(w) == 0,
        "invariants: DCS Control's every-Engine-option-off ini (app_ini/engine_all_off.ini) configures and requests no "
        "engine part (GitHub #28), and the status word counts 0 configured / 0 active");
  Check(g_cfg.workerPlacement == 2, "invariants: all off keeps [Threads] WorkerPlacement 2 (it moves DCS Control's own threads only)");
}

// bugfix-07: the engine A/B (bench mode 11) switches the kill switch per block while the bench holds the features'
// configuration. Early shaders' held mask was zeroed by the first OFF block's tick and every later ON block ran
// without them. Run on the all-off ini (nothing else installs offline) with [D3D] EarlyShaders=3 only.
void EarlyShadersUnderBench() {
  const bool off0 = g_engineOff.load();
  const uint32_t es0 = g_cfg.earlyShaders;
  g_cfg.earlyShaders = 3;
  g_engineOff = false;
  TickEngineParts();  // no bench: the configured mask is taken
  const uint32_t before = eshd::g_mask.load();
  g_benchRunningFlag = true;
  g_engineOff = true;  // an OFF block
  TickEngineParts();
  const uint32_t offBlock = eshd::g_mask.load();
  g_engineOff = false;  // the next ON block
  TickEngineParts();
  const uint32_t onBlock = eshd::g_mask.load();
  g_benchRunningFlag = false;
  g_cfg.earlyShaders = es0;
  g_engineOff = off0;
  TickEngineParts();
  printf("     early shaders mask: before %u, OFF block %u, ON block %u\n", before, offBlock, onBlock);
  Check(before == 3 && offBlock == 0 && onBlock == 3,
        "invariants: early shaders under the engine A/B: 0 in the OFF blocks, the configured mask again in the ON blocks");
  // The kill switch takes them out at once (not at the worker's next tick).
  eshd::g_mask = 3;
  g_cfg.earlyShaders = 3;
  SetEngineOff(true);
  const uint32_t killed = eshd::g_mask.load();
  SetEngineOff(false);
  g_cfg.earlyShaders = es0;
  g_engineOff = off0;
  eshd::g_mask = 0;
  Check(killed == 0, "invariants: the kill switch zeroes the early shaders mask in SetEngineOff");
  {
    // Small exact levers' A/B: [D3D] SmallExactOff holds EarlyShaders (both bits) and the ownship one-read off whatever
    // their keys say, and gives them back when it returns to 0; the window line's pure part reports per frame.
    const bool sx0 = g_cfg.smallExactOff, or0 = g_cfg.cockpitTrueIpdOwnshipOneRead;
    const bool cfgOr0 = fixdepth::ckipd::g_cfgOwnOneRead.load();
    g_cfg.earlyShaders = 3;
    g_cfg.cockpitTrueIpdOwnshipOneRead = true;
    g_engineOff = false;
    auto apply = [](bool off) {
      g_cfg.smallExactOff = off;
      TickEngineParts();
      fixdepth::ckipd::SetOwnOneRead(g_cfg.cockpitTrueIpdOwnshipOneRead && !g_cfg.smallExactOff);  // as ConfigurePerception
      return std::make_pair(eshd::g_mask.load(), fixdepth::ckipd::g_cfgOwnOneRead.load());
    };
    const auto on1 = apply(false), offB = apply(true), on2 = apply(false);
    const std::string pt = ReadText(SrcDir() + L"main\\perception_tick.inc");
    const bool wired = pt.find("SetOwnOneRead(g_cfg.cockpitTrueIpdOwnshipOneRead && !g_cfg.smallExactOff)") != std::string::npos;
    smallx::Counters a, b;
    b.frames = 100, b.ssaoVariant = 400, b.heatSkipped = 200, b.ownCalls = 100, b.ownOne = 5000, b.ownTicks = 10000;
    const std::string line = smallx::Line(10.0, 102, false, 3, true, false, smallx::Delta(a, b), 10.0);
    const bool text = line.find("block=102 master=on (EarlyShaders=0x3, ownship one-read on)") != std::string::npos &&
                      line.find("variant/f=4.000") != std::string::npos &&
                      line.find("hot air skipped/f=2.000") != std::string::npos &&
                      line.find("one-read=5000 two-read=0 scan_us/scan=10.00 scan_us/f=10.00") != std::string::npos;
    g_cfg.smallExactOff = sx0;
    g_cfg.cockpitTrueIpdOwnshipOneRead = or0;
    g_cfg.earlyShaders = es0;
    g_engineOff = off0;
    TickEngineParts();
    fixdepth::ckipd::SetOwnOneRead(cfgOr0);
    eshd::g_mask = 0;
    printf("     small exact master: on %u/%d, OFF %u/%d, on again %u/%d\n", on1.first, on1.second, offB.first,
           offB.second, on2.first, on2.second);
    if (!text) printf("     line: %s\n", line.c_str());
    Check(on1.first == 3 && on1.second && offB.first == 0 && !offB.second && on2.first == 3 && on2.second && wired && text,
          "invariants: [D3D] SmallExactOff holds the small exact levers off (EarlyShaders 0, ownship one-read off) and "
          "gives them back at 0; the A/B line reports each lever per frame");
  }
  {
    // Small render-thread round (config.inc kSr*): the new [D3D] RtLeanOff bits sit above the first round's (1..16), the
    // key keeps every bit (config_load.inc masks with kRtLeanOffMask), ConfigurePerception hands them to SetSmallRtOff,
    // and each bit set holds exactly its lever off (SmallRt), 0 = all on (what ships).
    const uint32_t first = 1u | 2u | 4u | 8u | 16u;
    const uint32_t bits[] = {kSrMaskSave, kSrTexPrefetch, kSrPassRec, kSrPassIs};
    uint32_t all = 0;
    bool distinct = true;
    for (uint32_t b : bits) {
      distinct = distinct && b && !(b & (b - 1)) && !(b & first) && !(b & all);
      all |= b;
    }
    const std::string cl = ReadText(SrcDir() + L"main\\config_load.inc");
    const std::string pt = ReadText(SrcDir() + L"main\\perception_tick.inc");
    const bool loadMask = cl.find("L\"RtLeanOff\", kRtLeanOffDefault, ini.c_str()) & kRtLeanOffMask") != std::string::npos;
    // (frame-block A/B: the stores live in ApplyRtLeanOffBits, which the worker's second calls with the key unless a
    // [Bench] FrameAb run owns the lever)
    const bool wired = pt.find("SetSmallRtOff(bits)") != std::string::npos &&
                       pt.find("ApplyRtLeanOffBits(g_cfg.rtLeanOff)") != std::string::npos;
    const uint32_t smallOff0 = g_smallRtOff.load();
    bool each = true;
    for (uint32_t b : bits) {
      SetSmallRtOff(b);
      for (uint32_t o : bits) each = each && SmallRt(o) == (o != b);
    }
    SetSmallRtOff(first);  // the first round's bits are not this round's
    for (uint32_t o : bits) each = each && SmallRt(o);
    SetSmallRtOff(0);
    for (uint32_t o : bits) each = each && SmallRt(o);
    g_smallRtOff = smallOff0;
    // (small RT 2's bits 512..4096: test/small_rt2_test.h KeyTests)
    Check(distinct && all == kSrAll && (kSrAll | kSr2All | kSr3All | kSr4All | kSr5All | first) == kRtLeanOffMask && loadMask && wired && each,
          "invariants: [D3D] RtLeanOff's small render-thread bits (32 mask save, 64 texture-check prefetch, 128 pass "
          "record cache, 256 pass name compare) are distinct from the first round's, kept by the key's load, wired to "
          "SetSmallRtOff, and each holds only its own lever off");
  }
  {
    // Mask replay round (config.inc kSr3MaskReplay, MASK_REPLAY.md): bit 8192 above every earlier round's, kept by the
    // key's mask and by SetSmallRtOff, holding only its own lever off (SmallRt), off by default (0 ships: the default
    // 512 leaves it clear); the replay's reuse also off with [DLSS] ReplayLegacy (fixdepth::MaskReuse). [DLSS]
    // ReplayVerify read, handed to the replays and its line written by the worker.
    const uint32_t earlier = 1u | 2u | 4u | 8u | 16u | kSrAll | kSr2All;
    const uint32_t b = kSr3MaskReplay;
    const bool distinct = b && !(b & (b - 1)) && !(b & earlier) && kSr3All == b && (earlier | b | kSr4All | kSr5All) == kRtLeanOffMask;
    const uint32_t off0 = g_smallRtOff.load();
    const bool legacy0 = ::dmask::g_replayLegacy.load();
    bool each = true;
    SetSmallRtOff(b);
    each = each && !SmallRt(b) && !fixdepth::MaskReuse();
    for (uint32_t o : std::initializer_list<uint32_t>{kSrMaskSave, kSrTexPrefetch, kSrPassRec, kSrPassIs, kSr2ClRelease,
                                                     kSr2ObsLane, kSr2VbCount, kSr2TexFlags})
      each = each && SmallRt(o);
    SetSmallRtOff(earlier);
    each = each && SmallRt(b) && fixdepth::MaskReuse();
    ::dmask::g_replayLegacy = true;
    each = each && !fixdepth::MaskReuse();
    ::dmask::g_replayLegacy = legacy0;
    SetSmallRtOff(kRtLeanOffDefault);
    each = each && SmallRt(b) && (kRtLeanOffDefault & b) == 0;
    g_smallRtOff = off0;
    const std::string cl = ReadText(SrcDir() + L"main\\config_load.inc");
    const std::string wk = ReadText(SrcDir() + L"main\\worker.inc");
    const std::string cf = ReadText(SrcDir() + L"main\\config.inc");
    const bool wired = cl.find("c.dlssReplayVerify = GetPrivateProfileIntW(L\"DLSS\", L\"ReplayVerify\", 0, ini.c_str()) != 0;") !=
                           std::string::npos &&
                       wk.find("::dmask::g_replayVerify.store(on, std::memory_order_relaxed);") != std::string::npos &&
                       wk.find("::dmask::ReplayVerifyLine(") != std::string::npos &&
                       cf.find("p.dlssReplayVerify = c.dlssReplayVerify;") != std::string::npos &&
                       cl.find("c.dlssReplayLean = GetPrivateProfileIntW(L\"DLSS\", L\"ReplayLean\", 1, ini.c_str()) != 0;") !=
                           std::string::npos &&
                       wk.find("::dmask::g_replayLean.store(g_cfg.dlssReplayLean, std::memory_order_relaxed);") !=
                           std::string::npos &&
                       cf.find("p.dlssReplayLean = c.dlssReplayLean;") != std::string::npos;
    Check(distinct && each && wired,
          "invariants: [D3D] RtLeanOff bit 8192 (mask replay reuse) is distinct from the earlier rounds, kept by the key's "
          "mask, holds only its own lever off (also held off by [DLSS] ReplayLegacy), ships on; [DLSS] ReplayVerify is "
          "read, reaches the replays and its line is written by the worker; [DLSS] ReplayLean (default 1) reaches them too");
  }
  {
    // Small exact 2: [D3D] SmallExact2Off holds PassInfoCache and CheckBoundCache off and the collect census on, and
    // gives them back at 0 (the worker's Apply2 and ApplyR90Config); the "small exact2:" line's pure part.
    const Config saved = g_cfg;
    const bool census0 = g_censusOn.load();
    g_cfg.passInfoCache = true, g_cfg.colorCheckBoundCache = true, g_cfg.logCensus = false;
    auto apply = [](bool off) {
      g_cfg.smallExact2Off = off;
      smallx::Apply2(g_cfg.passInfoCache, 0, g_cfg.colorCheckBoundCache, 0, g_cfg.smallExact2Off);
      ApplyR90Config();
      return std::make_tuple(eshd::g_recOn.load(), cpass::g_cbOn.load(), g_censusOn.load());
    };
    const auto on1 = apply(false), offB = apply(true), on2 = apply(false);
    const std::string wk = ReadText(SrcDir() + L"main\\worker.inc");
    const bool wired = wk.find("smallx::Apply2(g_cfg.passInfoCache, g_cfg.suitePassInfoCacheVerify, g_cfg.colorCheckBoundCache,") !=
                       std::string::npos;
    smallx::Counters2 a, b;
    b.frames = 100, b.rtCycles = 500000, b.recLookups = 3000, b.recMemo = 2500, b.recNew = 7, b.cbHits = 400;
    const std::string line = smallx::Line2(10.0, 102, false, true, true, false, false, smallx::Delta2(a, b), 1000.0);
    const bool text = line.find("small exact2: 10.0 s block=102 master=on (PassInfoCache on, CheckBoundCache on, census off)") !=
                          std::string::npos &&
                      line.find("rt_us/f=5.0") != std::string::npos && line.find("lookups/f=30.00 memo/f=25.00 new=7") != std::string::npos &&
                      line.find("hits=400 misses=0") != std::string::npos && line.find("census records=0") != std::string::npos;
    g_cfg = saved;
    smallx::Apply2(false, 0, false, 0, false);
    g_censusOn = census0;
    if (!text) printf("     line: %s\n", line.c_str());
    Check(std::get<0>(on1) && std::get<1>(on1) && !std::get<2>(on1) && !std::get<0>(offB) && !std::get<1>(offB) &&
              std::get<2>(offB) && std::get<0>(on2) && std::get<1>(on2) && !std::get<2>(on2) && wired && text,
          "invariants: [D3D] SmallExact2Off holds PassInfoCache and CheckBoundCache off and the census on, and gives them "
          "back at 0; the small exact2 line reports the render thread per frame and each lever's counters");
  }
  // A mission event reaches the parts that keep per-scene state (exports.inc's text: OnMissionEvent is not run
  // offline, it touches every feature).
  const std::string ex = ReadText(SrcDir() + L"main\\exports.inc");
  const size_t a = ex.find("void OnMissionEvent("), e = a == std::string::npos ? a : ex.find("\n}", a);
  const std::string body = e == std::string::npos ? std::string() : ex.substr(a, e - a);
  Check(body.find("perfmon::g_missionEvents.fetch_add") != std::string::npos &&
            body.find("w1::g_rearms.fetch_add") != std::string::npos &&
            body.find("eshd::NoteMissionEvent()") != std::string::npos,
        "invariants: a mission event reverts the governor's unproven step, re-arms W1's start guard and drops early "
        "shaders' pass caches");
}

// ---- 3. kill switch = stock ------------------------------------------------------------------------------------
// The module-only parts the app never switches on (written on top of the all-on ini), and the second pass:
// G-buffer batching excludes both recorders, so it gets a pass of its own.
struct KeyVal {
  const wchar_t *sec, *key, *val;
};
const KeyVal kModuleOnlyOn[] = {
    {L"Model", L"ParallelUpload", L"1"},  {L"Model", L"DirectUpload", L"1"},     {L"Model", L"SrvTailTrim", L"1"},
    {L"Model", L"PassFlush", L"0xff"},    {L"Model", L"PeripheralLodScale", L"50"}, {L"Model", L"FocusTwin", L"1"},
    {L"Effects", L"SkipSameConstantUpload", L"1"}, {L"General", L"LowPowerPacer", L"1"}, {L"D3D", L"FxApplySkip", L"2"},
    {L"Views", L"LampLight", L"1"}, {L"Views", L"FarGroundShade", L"1"}, {L"Views", L"SunGlare", L"1"},  // view_fix.h (default 0)
    {L"Views", L"ThreeViews", L"1"},       {L"Cull", L"Enabled", L"1"},
    {L"Scene", L"CollectThreadsMax", L"8"}, {L"Scene", L"FineTimerResolution", L"1"}, {L"Shadow", L"TightCasters", L"1"},
    {L"D3D", L"Filter", L"1"},            {L"General", L"Diagnostics", L"0"},
    {L"D3D", L"BillboardPinAtCreation", L"1"}, {L"Water", L"MergeWaterSample", L"1"},  // F9 (module only, default 0)
    {L"RtMeasure", L"EmptySkip", L"1"}, {L"Dev", L"EmptySkipResearch", L"1"}, {L"RtMeasure", L"EmptySkip2", L"1"},  // audit I3
};
// "On" by hand where the off path is a plain assignment, so the kill switch must clear it (offline nothing installs).
void PresetRequested() {
  g_allocSlabsOn = g_frameHeapOn = g_triPlainOn = g_taskClockOn = g_texDedupeOn = g_cbSkipOn = g_cbUploadSkipOn = true;
  g_costWeightsOn = g_partitionBoost = g_pacerLowPowerOn = g_shadowTexSkipOn = true;
  timercache::g_on = true;
  shadowbatch::g_on = gbbatch::g_on = shrec::g_on = gbrec::g_on = parupload::g_on = directupload::g_on = true;
  chainfast::g_mask = 7;
  sfast::g_mask = 3;
  eshd::g_mask = 3;
  vfix::g_keys = ~0u;
  vbsp::g_stride = 256;
  vbsp::g_packK = 16;
  vbpin::g_want = true;
  asubg::g_on = true;
  plod::g_pct = 50;
  plod::g_swapOn = true;
  w1::g_mode = 3;
  wmerge::g_mode = 1;  // F9 (offline the hook never installs: the kill switch's Apply must still clear the mode)
  fxskip::g_mode = 2;
  ftwin::g_active = true;
  eskiplive::g_on = eskiplive::g_hookLive = eskiplive::g_v2 = true;  // audit I3 (SetEngineOff leaves g_v2UninstallReq set: cleared after)
}

void KillSwitch(const std::string& onIni) {
  std::set<std::string> configured;
  for (int pass = 0; pass < 2; ++pass) {
    WriteIni(onIni);
    for (const KeyVal& k : kModuleOnlyOn) SetKey(k.sec, k.key, k.val);
    if (pass == 1) SetKey(L"Model", L"GBufferBatching", L"1");
    Load(true);  // the kill switch is on before the read: nothing installs offline
    for (const EnginePart& p : kEngineParts)
      if (p.configured(g_cfg)) configured.insert(p.name);
    // The timer cache's switch acts only once hooked (ApplyTimerConfig returns before it without g_orig): a stand-in
    // original for this pass, so its off path runs (nothing is patched; the stand-in is never called).
    const timercache::GetTimeFn timerOrig0 = timercache::g_orig;
    timercache::g_orig = [] { return 0.0; };
    PresetRequested();
    SetEngineOff(true);
    TickEngineParts();
    std::string left;
    for (const EnginePart& p : kEngineParts)
      if (p.gate == kGateApplied && p.requested && p.requested()) left += (left.empty() ? "" : ", ") + std::string(p.name);
    timercache::g_orig = timerOrig0;
    if (!left.empty()) printf("     pass %d: still requested under the kill switch: %s\n", pass, left.c_str());
    Check((vfix::g_keys.load() & (vfix::kLamps | vfix::kShade | vfix::kGlare)) == (vfix::kLamps | vfix::kGlare),
          "invariants: the kill switch leaves [Views] LampLight and SunGlare on, FarGroundShade goes");
    vfix::g_keys = 0;
    Check(left.empty(), pass == 0 ? "invariants: every part on (app all-on ini + module-only keys), kill switch on: "
                                    "SetEngineOff(true) + TickEngineParts leave no engine part requested"
                                  : "invariants: the same with [Model] GBufferBatching=1 (its own pass: it excludes "
                                    "both recorders)");
  }
  std::string never;
  for (const EnginePart& p : kEngineParts)
    if (!configured.count(p.name)) never += (never.empty() ? "" : ", ") + std::string(p.name);
  if (!never.empty()) printf("     never configured by the kill switch passes: %s\n", never.c_str());
  Check(never.empty(),
        "invariants: the kill switch passes configure every engine part (a new part needs its key in kModuleOnlyOn)");
  // The worker-loop parts: the kill switch reaches their ticks (worker.inc's text).
  const std::string w = ReadText(SrcDir() + L"main\\worker.inc");
  struct Needle {
    const char* part;
    const char* text;
  };
  const Needle needles[] = {
      {"worker placement", "g_engineOff.load() ? 0 : g_cfg.workerPlacement"},
      {"three views", "g_cfg.threeViewsKeyMods, g_engineOff.load() || g_faulted.load()"},
  };
  int bad = 0;
  for (const EnginePart& p : kEngineParts) {
    if (p.gate != kGateWorkerLoop) continue;
    const Needle* n = nullptr;
    for (const Needle& x : needles)
      if (!strcmp(x.part, p.name)) n = &x;
    if (!n || w.find(n->text) == std::string::npos) {
      ++bad;
      printf("     %s: %s\n", p.name, n ? "the worker no longer passes the kill switch as before" : "no source check");
    }
  }
  Check(w.size() > 10000 && bad == 0, "invariants: the worker passes the kill switch to the worker placement and three views ticks");
  // Audit 2026-12-08 I3: EmptySkip / EmptySkip2 (kGateApplied: SetEngineOff takes them down at once) are also held off
  // by the worker while the kill switch or a benchmark is on, and PerceptionOnly ticks them with every key off.
  {
    const size_t a = w.find("k.engineOff = g_engineOff.load() || g_benchRunningFlag.load();");
    const size_t b = a == std::string::npos ? a : w.find("rtm::Tick(k);", a);
    const bool poOff = w.find("if (!po) {\r\n          k.lightDiag") != std::string::npos ||
                       w.find("if (!po) {\n          k.lightDiag") != std::string::npos;
    Check(a != std::string::npos && b != std::string::npos && b - a < 200 && poOff,
          "invariants: the worker ticks [RtMeasure] in both modes, the skip keys held off by the kill switch or a benchmark");
    const size_t on = w.find("sk.on = !po && !g_engineOff.load() && !g_benchRunningFlag.load() && g_cfg.rtmEmptyItemsSkip;"), ask = w.find("eiskip::Ask(sk.on || k.lever, k.lever);"),
                 tick = w.find("eiskip::Tick(sk, g_tscHz);");
    const size_t lon = w.find("lk.on = !po && !g_engineOff.load() && !g_benchRunningFlag.load() && g_cfg.emptyItemSkip;");
    Check(on < ask && lon < ask && ask < b && b < tick && tick != std::string::npos,
          "invariants: EmptyItemsSkip and the lever EmptyItemSkip off with PerceptionOnly, the kill switch or a benchmark, asked for before [RtMeasure] ticks");
    eskiplive::g_v2UninstallReq = false;
  }
  // The DLSS parts are not engine parts (0.7.4): TickEngineParts no longer ticks them; the worker's loop calls
  // TickDlssParts in both modes (not under `if (!po)`), before TickFixationDepth (which installs for their masks), and
  // TickDlssParts hands dlssv::Tick its own kill input, never the engine kill switch.
  {
    // (Function ends: the first "\n}" after the head; the checkout may have CRLF line ends.)
    const size_t te = w.find("void TickEngineParts() {"), teEnd = te == std::string::npos ? te : w.find("\n}", te);
    const std::string engineTick = teEnd == std::string::npos ? std::string() : w.substr(te, teEnd - te);
    const size_t td = w.find("void TickDlssParts() {"), tdEnd = td == std::string::npos ? td : w.find("\n}", td);
    const std::string dlssTick = tdEnd == std::string::npos ? std::string() : w.substr(td, tdEnd - td);
    const size_t loop = w.find("DWORD WINAPI WorkerThread(void*) {");
    const size_t call = loop == std::string::npos ? loop : w.find("TickDlssParts();", loop);
    const size_t fix = loop == std::string::npos ? loop : w.find("TickFixationDepth();", loop);
    const size_t lineStart = call == std::string::npos ? call : w.rfind('\n', call);
    const std::string callLine = call == std::string::npos ? std::string() : w.substr(lineStart + 1, call - lineStart - 1);
    const bool ok = !engineTick.empty() && engineTick.find("dlssv::Tick") == std::string::npos && !dlssTick.empty() &&
                    dlssTick.find("dlssv::Tick(") != std::string::npos && dlssTick.find("g_dlssOff.load()") != std::string::npos &&
                    dlssTick.find("g_engineOff") == std::string::npos && dlssTick.find("g_collectMissing") == std::string::npos &&
                    call != std::string::npos && fix != std::string::npos && call < fix &&
                    callLine.find_first_not_of(' ') == std::string::npos;
    Check(ok, "invariants: the DLSS parts are ticked outside TickEngineParts, in both modes, before TickFixationDepth, with "
              "their own kill input (g_dlssOff), never g_engineOff or the collect-hook latch");
  }
  // [Views] LampLight and SunGlare: ticked in both modes, before the engine parts, with only the far ground's shade under the kill switch.
  {
    const size_t v = w.find("void TickViewFixes() {"), vEnd = v == std::string::npos ? v : w.find("\n}", v);
    const std::string tick = vEnd == std::string::npos ? std::string() : w.substr(v, vEnd - v);
    const size_t te = w.find("void TickEngineParts() {"), teEnd = te == std::string::npos ? te : w.find("\n}", te);
    const std::string engineTick = teEnd == std::string::npos ? std::string("vfix::Tick") : w.substr(te, teEnd - te);
    const size_t loop = w.find("DWORD WINAPI WorkerThread(void*) {");
    const size_t call = loop == std::string::npos ? loop : w.find("TickViewFixes();", loop), parts = loop == std::string::npos ? loop : w.find("if (!po) TickEngineParts();", loop);
    const std::string line = call == std::string::npos ? std::string("x") : w.substr(w.rfind('\n', call) + 1, call - w.rfind('\n', call) - 1);
    Check(tick.find("po || g_engineOff.load() ? static_cast<uint32_t>(vfix::kShade) : 0u") != std::string::npos && tick.find("if (po && ") != std::string::npos &&
              engineTick.find("vfix::Tick") == std::string::npos && call < parts && parts != std::string::npos && line.find_first_not_of(' ') == std::string::npos,
          "invariants: the lamps and the sun's glare are ticked in both modes before TickEngineParts; the kill switch and PerceptionOnly take only the far ground's shade");
  }
  // Perception only (Engine Optimizations off): the applied config has no engine part at all.
  WriteIni(onIni);
  Load(true);
  const std::string po = Configured(PerceptionOnlyConfig(g_cfg), false);
  if (!po.empty()) printf("     PerceptionOnlyConfig keeps: %s\n", po.c_str());
  Check(po.empty(), "invariants: PerceptionOnlyConfig of the all-on ini configures no engine part");
}

// ---- 4. / 5. keys: round trip and defaults ---------------------------------------------------------------------
constexpr int kNum = 0, kHotkey = 1, kPrefetch = 2, kPreset = 3;
struct KeyRow {
  const wchar_t *sec, *key;
  int kind;
  const wchar_t* def;  // the module default (no key); nullptr: not pinned here (always written with its feature)
  double (*get)(const wchar_t* ini);
};
#define IV(expr) [](const wchar_t* ini) -> double { return (void)ini, static_cast<double>(expr); }
#define IVF(m) [](const wchar_t* ini) -> double { return static_cast<double>(cgrade::ReadModeIni(ini, 1).m); }
#define IVE(m) [](const wchar_t* ini) -> double { return static_cast<double>(cgrade::ReadModeIni(ini, 2).m); }
#define IVX(m) [](const wchar_t* ini) -> double { return static_cast<double>(vrfx::ReadIni(ini).m); }
#define IVA(expr) [](const wchar_t* ini) -> double { const audcfg::Read r = audcfg::ReadIni(ini); return static_cast<double>(expr); }
const KeyRow kKeys[] = {
    {L"General", L"PerceptionOnly", kNum, L"0", IV(g_perceptionOnly.load())},
    {L"General", L"Diagnostics", kNum, L"0", IV(g_cfg.diagnostics)},
    {L"General", L"Beeps", kNum, L"1", IV(g_beeps.load())},
    {L"Timing", L"ShaderTimeCache", kNum, L"1", IV(g_cfg.shaderTimeCache)},
    {L"Timing", L"TaskQueueClock", kNum, L"0", IV(g_cfg.taskClock)},
    {L"Timing", L"CacheUs", kNum, L"1000", IV(g_cfg.shaderTimeCacheUs)},
    {L"Hotkeys", L"Toggle", kHotkey, L"122:6", IV(g_cfg.toggleVk * 8 + g_cfg.toggleMods)},
    {L"Scene", L"PartitionBoost", kNum, L"0", IV(g_cfg.partitionBoost)},
    {L"Scene", L"CostWeights", kNum, L"0", IV(g_cfg.costWeights)},
    {L"D3D", L"SplitFilter", kNum, L"1", IV(g_cfg.splitFilter)},
    {L"D3D", L"ChainFast", kNum, L"7", IV(g_cfg.chainFast)},
    {L"D3D", L"ShaderFast", kNum, L"3", IV(g_cfg.shaderFast)},
    {L"D3D", L"EarlyShaders", kNum, L"0", IV(g_cfg.earlyShaders)},
    {L"Views", L"LampLight", kNum, L"0", IV(g_cfg.lampLight ? 1 : 0)},
    {L"Views", L"SunGlare", kNum, L"0", IV(g_cfg.sunGlare ? 1 : 0)},
    {L"Views", L"FarGroundShade", kNum, L"0", IV(g_cfg.farGroundShade ? 1 : 0)},
    {L"D3D", L"SmallExactOff", kNum, L"0", IV(g_cfg.smallExactOff)},  // the small exact levers' A/B master (dev ini only)
    {L"D3D", L"RtLeanOff", kNum, L"512", IV(g_cfg.rtLeanOff)},  // default 512: bit 512 (off-thread list release) off; the render-thread efficiency levers' A/B kill bits (dev ini only)
    {L"D3D", L"PassInfoCache", kNum, L"0", IV(g_cfg.passInfoCache)},  // small exact 2; the app writes 1
    {L"D3D", L"SmallExact2Off", kNum, L"0", IV(g_cfg.smallExact2Off)},  // small exact 2's A/B master (dev ini only)
    {L"D3D", L"BillboardVbSpread", kNum, L"0", IV(g_cfg.billboardVbSpread)},  // the app writes 256 (on) or 0
    {L"D3D", L"BillboardPack", kNum, L"0", IV(g_cfg.billboardPack)},  // the app writes 272 (K16 + flat shadows) or 0
    {L"D3D", L"BillboardSmallMeshes", kNum, L"0", IV(g_cfg.billboardSmallMeshes)},  // no app key until flown
    {L"D3D", L"BillboardPrefilterCache", kNum, L"0", IV(g_cfg.billboardPrefilterCache)},  // the app writes 1 (on) or 0
    {L"D3D", L"BillboardFastReject", kNum, L"1", IV(g_cfg.billboardFastReject)},  // no app key (audit 2026-12-14 O2)
    {L"D3D", L"BillboardPinAtCreation", kNum, L"0", IV(g_cfg.billboardPinAtCreation)},  // the app writes 1 with Packed distant trees
    {L"D3D", L"TreesByLimit", kNum, L"0", IV(g_cfg.treesByLimit)},  // the app writes 3 with Packed distant trees
    {L"D3D", L"TreeCull", kNum, L"0", IV(g_cfg.treeCull)},  // the app writes 2 with Cull hidden distant trees (on Packed distant trees)
    {L"D3D", L"EmptyItemSkip", kNum, L"0", IV(g_cfg.emptyItemSkip)},  // the app writes 1 with Leave out empty terrain items (with StreamDedupe and the fast paths)
    {L"D3D", L"EmptyItemSkipView", kNum, L"0", IV(g_cfg.emptyItemSkipView)},  // the app writes 1 with Leave out empty terrain items
    {L"D3D", L"EmptyItemSkipFlight", kNum, L"0", IV(g_cfg.emptyItemSkipFlight)},  // the app writes 1 with Leave out empty terrain items
    {L"D3D", L"ComputeCull", kNum, L"0", IV(g_cfg.computeCull)},  // the app writes 2 with Leave out tiny terrain triangles
    {L"D3D", L"CubeOverlap", kNum, L"0", IV(g_cfg.cubeOverlap)},  // the app writes 1 with Faster terrain and shader paths
    {L"D3D", L"TerrainPrefetch", kNum, L"0", IV(g_cfg.terrainPrefetch)},  // no app key (terrain item list read ahead)
    {L"D3D", L"PayloadLean", kNum, L"0", IV(g_cfg.payloadLean)},  // small payload savings, one set; the app writes 3 with Multi-threaded G-buffer
    {L"ChainFast", L"AsubGpuGrid", kNum, L"0", IV(g_cfg.asubGpuGrid)},  // the app writes 1 (on) or 0
    {L"Shadows", L"CascadeCache", kNum, L"0", IV(g_cfg.cascadeCache)},
    {L"Shadows", L"CascadeCacheNear", kNum, L"0", IV(g_cfg.cascadeCacheNear)},  // no app key (not exact, for measuring)
    {L"Model", L"AllocSlabs", kNum, L"0", IV(g_cfg.allocSlabs)},
    {L"Model", L"PlainTriangleCounter", kNum, L"0", IV(g_cfg.triPlain)},
    {L"Model", L"FrameHeapSlabs", kNum, L"0", IV(g_cfg.frameHeapSlabs)},
    {L"Model", L"BigModelPages", kNum, L"1", IV(g_cfg.bigPages)},
    {L"Model", L"ShadowInstancing", kNum, L"1", IV(g_cfg.shadowInst)},
    {L"Model", L"ShadowBatching", kNum, L"1", IV(g_cfg.shadowBatch)},
    {L"Model", L"ShadowPlanAsync", kNum, L"1", IV(g_cfg.shadowPlanAsync)},
    {L"Model", L"ShadowTextureSkip", kNum, L"1", IV(g_cfg.shadowTexSkip)},
    {L"Model", L"ShadowRecorder", kNum, L"0", IV(g_cfg.shadowRecorder)},
    {L"Model", L"ShadowRecorderHelpers", kNum, L"3", IV(g_cfg.shadowRecorderHelpers)},
    {L"Model", L"SrvTailTrim", kNum, L"0", IV(g_cfg.srvTailTrim)},
    {L"Model", L"GBufferRecorder", kNum, L"0", IV(g_cfg.gbufferRecorder)},
    {L"Model", L"RecordersEmulatedLists", kNum, L"0", IV(g_cfg.recordersEmulatedLists)},
    {L"Model", L"ShaderCachePrewarm", kNum, L"1", IV(qvcachedir::ReadPrewarm(ini))},
    {L"Model", L"ShaderCompileWorkers", kNum, L"0", IV(qvcachedir::ReadWorkers(ini))},
    {L"Texture", L"StreamDedupe", kNum, L"0", IV(g_cfg.texDedupe)},
    {L"Effects", L"SkipSameConstantBuffer", kNum, L"0", IV(g_cfg.cbSkip)},
    {L"Water", L"SkipHiddenWater", kNum, L"0", IV(g_cfg.waterSkip)},
    {L"Water", L"MergeWaterSample", kNum, L"0", IV(g_cfg.waterMerge)},  // F9 (module only)
    {L"Water", L"FrustumLogEvery", kNum, L"0", IV(g_cfg.waterFrustumLog)},  // F9 instrument (measure only)
    {L"Log", L"FrameBudget", kNum, L"0", IV(g_cfg.frameBudget)},  // audit 2026-12-14 T2 + T3: kFrameBudgetDefault until its cost is measured
    {L"Log", L"FrameBudgetMaxUs", kNum, L"20", IV(g_cfg.frameBudgetMaxUs)},  // its self-cost guard (the ship-on limit)
    {L"Log", L"LogicWait", kNum, L"0", IV(g_cfg.logicWait ? 1 : 0)},  // F9 logic wait read (measure only)
    {L"Prefetch", L"Mode", kPrefetch, L"off", IV(g_cfg.prefetchMode)},
    {L"Threads", L"WorkerPlacement", kNum, L"2", IV(g_cfg.workerPlacement)},
    {L"Governor", L"Enabled", kNum, L"1", IV(g_cfg.govEnabled)},
    {L"DLSS", L"PeripheryPreset", kPreset, L"0", IV(dlssv::ParsePreset(g_cfg.dlssPeripheryPreset.c_str()))},
    {L"DLSS", L"FocusPreset", kPreset, L"0", IV(dlssv::ParsePreset(g_cfg.dlssFocusPreset.c_str()))},
    {L"DLSS", L"IgnoreDriverPreset", kNum, L"0", IV(g_cfg.dlssIgnoreDriverPreset)},
    {L"DLSS", L"ReleaseIdleSets", kNum, L"0", IV(g_cfg.dlssReleaseIdleSets)},
    {L"DLSS", L"ForceAutoExposure", kNum, L"0", IV(g_cfg.dlssForceAutoExposure ? 1 : 0)},
    {L"DLSS", L"ReplayLean", kNum, L"1", IV(g_cfg.dlssReplayLean)},  // no app key
    {L"DLSS", L"EdgeRepair", kNum, L"0", IV(g_cfg.dlss[dkeys::kEdgeRepair])},
    {L"DLSS", L"EdgeRepairParticles", kNum, L"0", IV(g_cfg.dlss[dkeys::kEdgeRepairParticles])},
    // Not written by the app: its light, Particles and Glass switches need the injection (and the last two its exact mask), on by default.
    {L"DLSS", L"EdgeRepairInject", kNum, L"300", IV(g_cfg.dlss[dkeys::kEdgeRepairInject])},
    {L"DLSS", L"EdgeRepairLightMask", kNum, L"1", IV(g_cfg.dlss[dkeys::kEdgeRepairLightMask])},
    {L"DLSS", L"EdgeRepairGlass", kNum, L"0", IV(g_cfg.dlss[dkeys::kEdgeRepairGlass])},
    // Written 0 or 1 by the app with DLSS improvements on; absent: off.
    {L"DLSS", L"EdgeRepairLightMotion", kNum, L"0", IV(g_cfg.dlss[dkeys::kEdgeRepairLightMotion])},
    {L"DLSS", L"EdgeRepairLowLight", kNum, L"0", IV(g_cfg.dlss[dkeys::kEdgeRepairLowLight])},
    {L"Log", L"ReloadFrameTimes", kNum, L"0", IV(g_cfg.reloadFrameTimes)},
    {L"Log", L"Census", kNum, L"0", IV(g_cfg.logCensus)},  // small exact 2: the app writes 0 (1 with Diagnostics); the module default 0 too since the overhead audit 2026-12-08
    {L"Log", L"MaskReplayCensus", kNum, L"0", IV(g_cfg.maskReplayCensus)},  // audit 2026-12-14 O1: the mask replays' state census, measure only
    {L"Log", L"CostTiming", kNum, L"0", IV(g_cfg.costTiming)},  // overhead audit 2026-12-08: the render thread's cost timers and counters, measure only
    {L"Log", L"StatsIntervalSec", kNum, L"10", IV(g_cfg.statsIntervalSec)},  // was 2
    {L"Log", L"DumpViews", kNum, L"0", IV(g_cfg.dumpViews)},  // was 1
    // Frame contract (contract_frame.h): off by default since the audit 2026-12-08 (I4); not written by the app.
    {L"Contract", L"Enable", kNum, L"0", IV(g_cfg.contractEnable)},  // audit 2026-12-08 I4
    {L"Perception", L"FixationDepth", kNum, L"0", IV(g_cfg.fixationDepth)},
    {L"Perception", L"AltitudeExport", kNum, L"0", IV(g_cfg.altitudeExport)},  // Depth boost's low-altitude gate
    {L"Perception", L"FarDepthExport", kNum, L"0", IV(g_cfg.farDepthExport)},
    {L"Perception", L"CockpitMaskExport", kNum, L"0", IV(g_cfg.cockpitMaskExport)},
    {L"Perception", L"CockpitDepthExport", kNum, L"0", IV(g_cfg.cockpitDepthExport)},
    {L"Perception", L"CockpitMotionExport", kNum, L"0", IV(g_cfg.cockpitMotionExport)},
    {L"Perception", L"CockpitMotionFocus", kNum, L"0", IV(g_cfg.cockpitMotionFocus)},  // motion contract revision 4
    {L"Dev", L"CockpitMotionFocusAssumeJitterFree", kNum, L"0", IV(g_cfg.cockpitMotionFocusAssumeJitterFree)},  // the proven flag, with FrameGenFocusMotion
    {L"Perception", L"CockpitMotionDepth", kNum, L"0", IV(g_cfg.cockpitMotionDepth)},
    {L"Perception", L"SymbologyExport", kNum, L"0", IV(g_cfg.symbologyExport)},
    {L"Perception", L"CockpitTrueIpd", kNum, L"0", IV(g_cfg.cockpitTrueIpd)},
    {L"Perception", L"CockpitTrueIpdOwnship", kNum, L"0", IV(g_cfg.cockpitTrueIpdOwnship)},
    {L"Perception", L"CockpitTrueIpdOwnshipOneRead", kNum, L"0", IV(g_cfg.cockpitTrueIpdOwnshipOneRead)},  // small exact R3; the app writes 1 with the ownship
    {L"Color", L"Mode", kNum, L"0", IV(g_colorCfg.mode)},
    {L"Color", L"CheckBoundCache", kNum, L"0", IV(g_cfg.colorCheckBoundCache)},  // small exact 2; the app writes 1
    {L"Color", L"PanelGamut", kNum, L"0", IVF(panelGamut)},
    {L"Color", L"ModeKey", kHotkey, L"0:0", IV(g_colorKeyVk * 8 + g_colorKeyMods)},
    {L"Color", L"StarSize", kNum, L"0", IV(g_starSize)},
    {L"ColorFix", L"ExposureEV", kNum, nullptr, IVF(exposureEv)},
    {L"ColorFix", L"NightEV", kNum, nullptr, IVF(nightEv)},
    {L"ColorFix", L"Saturation", kNum, nullptr, IVF(saturation)},
    {L"ColorFix", L"Warmth", kNum, nullptr, IVF(warmth)},
    {L"ColorFix", L"AdaptBright", kNum, nullptr, IVF(adaptBright)},
    {L"ColorFix", L"AdaptDark", kNum, nullptr, IVF(adaptDark)},
    {L"ColorEnhanced", L"ExposureEV", kNum, nullptr, IVE(exposureEv)},
    {L"ColorEnhanced", L"NightEV", kNum, nullptr, IVE(nightEv)},
    {L"ColorEnhanced", L"Saturation", kNum, nullptr, IVE(saturation)},
    {L"ColorEnhanced", L"Warmth", kNum, nullptr, IVE(warmth)},
    {L"ColorEnhanced", L"AdaptBright", kNum, nullptr, IVE(adaptBright)},
    {L"ColorEnhanced", L"AdaptDark", kNum, nullptr, IVE(adaptDark)},
    {L"ColorEnhanced", L"NightVision", kNum, nullptr, IVE(nightVision)},
    {L"ColorEnhanced", L"NightVisionStrength", kNum, nullptr, IVE(nvStrength)},
    {L"ColorEnhanced", L"NightVisionBlue", kNum, nullptr, IVE(nvBlue)},
    {L"ColorEnhanced", L"NightVisionBlur", kNum, nullptr, IVE(nvBlur)},
    {L"ColorEnhanced", L"NightVisionScotopic", kNum, nullptr, IVE(nvScotopic)},
    {L"ColorEnhanced", L"NightVisionPhotopic", kNum, nullptr, IVE(nvPhotopic)},
    {L"ColorEnhanced", L"Glare", kNum, nullptr, IVE(glare)},
    {L"ColorEnhanced", L"GlareStrength", kNum, nullptr, IVE(glareStrength)},
    {L"ColorEnhanced", L"GlareThresholdEV", kNum, nullptr, IVE(glareThresholdEv)},
    {L"ColorEnhanced", L"GlareRadius", kNum, nullptr, IVE(glareRadiusDeg)},
    {L"ColorEnhanced", L"GlareStreak", kNum, nullptr, IVE(glareStreak)},
    {L"VrFx", L"GazeDof", kNum, L"0", IVX(dof)},
    {L"VrFx", L"GazeDofStrength", kNum, nullptr, IVX(dofStrength)},
    {L"VrFx", L"GazeDofMaxArcmin", kNum, nullptr, IVX(dofMaxArcmin)},
    {L"VrFx", L"GazeDofSaccadeRelease", kNum, nullptr, IVX(dofSaccadeRelease)},
    {L"VrFx", L"GazeDofSettleMs", kNum, nullptr, IVX(dofSettleMs)},
    {L"VrFx", L"GazeDofFadeInMs", kNum, nullptr, IVX(dofFadeInMs)},
    {L"VrFx", L"GazeDofToleranceD", kNum, nullptr, IVX(dofToleranceD)},
    {L"VrFx", L"GazeDofFoveaGuardDeg", kNum, nullptr, IVX(dofGuardDeg)},
    {L"VrFx", L"GazeDofPupilMm", kNum, nullptr, IVX(dofPupilMm)},
    {L"VrFx", L"GVision", kNum, L"0", IVX(gv)},
    {L"VrFx", L"GVisionStrength", kNum, nullptr, IVX(gvStrength)},
    {L"VrFx", L"GVisionUseGaze", kNum, nullptr, IVX(gvUseGaze)},
    {L"VrFx", L"GVisionRedout", kNum, nullptr, IVX(gvRedout)},
    {L"VrFx", L"GVisionTolerance", kNum, nullptr, IVX(gvTolerance)},
    {L"VrFx", L"GVisionMode", kNum, nullptr, IVX(gvMode)},
    // Binaural audio (native/binaural/include/binaural_config.h; read by the audio module's own reader).
    {L"Audio", L"Binaural", kNum, L"0", IVA(r.cfg.binaural)},
    {L"Audio", L"HeadCircumferenceCm", kNum, L"57", IVA(r.cfg.headCircumferenceCm)},
    {L"Audio", L"LateHeadTracking", kNum, L"1", IVA(r.cfg.lateHeadTracking)},
    {L"Audio", L"NearField", kNum, L"1", IVA(r.cfg.nearField)},
    {L"Audio", L"MaxObjects", kNum, L"48", IVA(r.cfg.maxObjects)},
    {L"Audio", L"LevelTrimDb", kNum, L"0", IVA(r.cfg.levelTrimDb)},
    {L"Audio", L"CpuBudgetPercent", kNum, L"25", IVA(r.cfg.cpuBudgetPercent)},
    {L"Audio", L"LogVoices", kNum, L"0", IVA(r.cfg.logVoices)},
    {L"Audio", L"CockpitSpace", kNum, L"1", IVA(r.space.level)},  // docs/COCKPIT_SPACE.md 7
    {L"Audio", L"CockpitSpaceCanopy", kNum, L"1", IVA(r.space.canopy)},
    {L"Hotkeys", L"AudioToggle", kHotkey, nullptr, IVA(r.toggleVk * 8 + r.toggleMods)},
};
#undef IV
#undef IVF
#undef IVE
#undef IVX
#undef IVA
// Keys the app writes that kKeys does not read back here, with the reason.
const struct {
  const wchar_t *sec, *key, *why;
} kKeysNotRead[] = {
    {L"Dev", L"PayloadPath", L"developer path, empty unless developer mode; read whole by the loader (r62_dev_ini_test)"},
    {L"Dev", L"IniPath", L"developer path, empty unless developer mode; read whole by qvdev::ReadDevPath (r62_dev_ini_test)"},
    {L"Model", L"ShaderCacheDir", L"a folder; resolved by qvcachedir (shader_cache_dir_test)"},
    {L"Audio", L"Hrtf", L"a set name (text); read and validated by audcfg::ReadIni (audio_test Config)"},
    {L"Audio", L"ExcludeContexts", L"a list of context ids (text); parsed by binaural_config::ParseExcludeContexts"},
    {L"Audio", L"CockpitSpaceFamily", L"auto or a family key (text); read by audcfg::ReadIni (audio_space_test Families)"},
};

double Expected(int kind, const std::wstring& v, bool* ok) {
  *ok = true;
  if (kind == kHotkey) {
    int vk = 0, mods = 0;
    *ok = ParseHotkey(v.c_str(), vk, mods);
    return vk * 8 + mods;
  }
  if (kind == kPrefetch) return _wcsicmp(v.c_str(), L"skip") == 0 ? 2 : _wcsicmp(v.c_str(), L"observe") == 0 ? 1 : 0;
  if (kind == kPreset) return dlssv::ParsePreset(v.c_str());
  wchar_t* end = nullptr;
  const double d = (v.size() > 2 && v[0] == L'0' && (v[1] == L'x' || v[1] == L'X'))
                       ? static_cast<double>(wcstoul(v.c_str(), &end, 16))
                       : wcstod(v.c_str(), &end);
  *ok = end && end != v.c_str();
  return d;
}
bool Same(double a, double b) { return std::fabs(a - b) <= 1e-4 * (std::max)(1.0, std::fabs(b)); }

// The [section] key=value lines of an ini text.
struct Line {
  std::wstring sec, key, val;
};
std::vector<Line> Lines(const std::string& text) {
  std::vector<Line> out;
  std::wstring sec;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    if (nl == std::string::npos) nl = text.size();
    std::string l = text.substr(pos, nl - pos);
    pos = nl + 1;
    while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
    if (l.empty() || l[0] == ';' || l[0] == '#') continue;
    if (l[0] == '[' && l.back() == ']') {
      sec = std::wstring(l.begin() + 1, l.end() - 1);
      continue;
    }
    const size_t eq = l.find('=');
    if (eq == std::string::npos || eq == 0) continue;
    out.push_back({sec, std::wstring(l.begin(), l.begin() + eq), std::wstring(l.begin() + eq + 1, l.end())});
  }
  return out;
}

void RoundTrip(const char* name, const std::string& text) {
  WriteIni(text);
  Load(true);
  const std::wstring ini = IniPath();
  int checked = 0, bad = 0, unknown = 0;
  for (const Line& l : Lines(text)) {
    const KeyRow* row = nullptr;
    for (const KeyRow& r : kKeys)
      if (!_wcsicmp(r.sec, l.sec.c_str()) && !_wcsicmp(r.key, l.key.c_str())) row = &r;
    if (!row) {
      bool listed = false;
      for (const auto& n : kKeysNotRead) listed = listed || (!_wcsicmp(n.sec, l.sec.c_str()) && !_wcsicmp(n.key, l.key.c_str()));
      if (!listed) ++unknown, printf("     %s: [%ls] %ls has no read-back row (invariants_test.h kKeys)\n", name, l.sec.c_str(), l.key.c_str());
      continue;
    }
    bool ok = false;
    const double want = Expected(row->kind, l.val, &ok), got = row->get(ini.c_str());
    ++checked;
    if (!ok || !Same(got, want)) {
      ++bad;
      printf("     %s: [%ls] %ls=%ls read back as %g (want %g)\n", name, l.sec.c_str(), l.key.c_str(), l.val.c_str(), got,
             want);
    }
  }
  printf("     %s: %d keys read back\n", name, checked);
  char what[200];
  snprintf(what, sizeof(what), "invariants: every key of app_ini/%s is read by the module with the value the app wrote", name);
  Check(checked > 20 && bad == 0 && unknown == 0, what);
}

void Defaults() {
  WriteIni("; no keys\n");
  Load(true);
  const std::wstring ini = IniPath();
  int pinned = 0, bad = 0;
  for (const KeyRow& r : kKeys) {
    if (!r.def) continue;
    bool ok = false;
    const double want = Expected(r.kind, r.def, &ok), got = r.get(ini.c_str());
    ++pinned;
    if (!ok || !Same(got, want)) {
      ++bad;
      printf("     default [%ls] %ls is %g, the table says %ls\n", r.sec, r.key, got, r.def);
    }
  }
  printf("     module defaults pinned: %d keys\n", pinned);
  Check(pinned > 40 && bad == 0,
        "invariants: the module's default of every user-facing key (no ini) is the value in kKeys (change both on purpose)");
}

// ---- 6. system DLLs ---------------------------------------------------------------------------------------------
// Inside DCS a bare LoadLibraryW(L"x.dll") searches DCS's own folder first: a stray x.dll there would be loaded into
// the game. Every system DLL the module loads by name goes through LoadLibraryExW(..., LOAD_LIBRARY_SEARCH_SYSTEM32)
// (or a full path). Returns the offending "file: call" lines; exposed for the self-check below.
std::vector<std::string> BareSystemLoads(const std::string& text, const std::string& file) {
  static const std::regex bare(R"(LoadLibrary[AW]?\s*\(\s*L?"[^"\\/]+"\s*\))");
  static const std::regex exZero(R"(LoadLibraryEx[AW]\s*\(\s*L?"[^"\\/]+"\s*,\s*[A-Za-z_]+\s*,\s*0\s*\))");
  std::vector<std::string> out;
  for (const std::regex* re : {&bare, &exZero})
    for (std::sregex_iterator it(text.begin(), text.end(), *re), end; it != end; ++it) out.push_back(file + ": " + it->str());
  return out;
}
void SystemDllLoads() {
  // Self-check of the pattern: the old forms are caught, the fixed ones are not.
  const bool self = BareSystemLoads(R"(LoadLibraryW(L"nvml.dll");)", "t").size() == 1 &&
                    BareSystemLoads(R"(LoadLibraryExW(L"version.dll", nullptr, 0))", "t").size() == 1 &&
                    BareSystemLoads(R"(LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))", "t").empty() &&
                    BareSystemLoads(R"(LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str()))", "t").empty();
  std::vector<std::string> bad;
  int files = 0;
  std::error_code ec;
  for (auto it = std::filesystem::recursive_directory_iterator(SrcDir(), ec);
       !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
    const auto ext = it->path().extension().wstring();
    if (!it->is_regular_file() || (ext != L".h" && ext != L".inc" && ext != L".cpp" && ext != L".c")) continue;
    ++files;
    for (auto& b : BareSystemLoads(ReadText(it->path().wstring()), it->path().filename().string())) bad.push_back(b);
  }
  for (auto& b : bad) printf("     bare system DLL load: %s\n", b.c_str());
  printf("     system DLL loads: %d source files scanned\n", files);
  Check(self && files > 50 && bad.empty(),
        "invariants: every system DLL the module loads by name is searched in System32 only (no DCS-folder hijack)");
}

void Run() {
  {
    Config off;
    off.shaderTimeCache = off.taskClock = off.texDedupe = off.suiteBenchTimer = false;
    Config shader = off, task = off, textures = off, bench = off;
    shader.shaderTimeCache = true;
    shader.shaderTimeCacheUs = 1000;
    task.taskClock = true;
    textures.texDedupe = true;
    bench.suiteBenchTimer = true;
    Check(!NeedsTimerCache(off, false, false) && NeedsTimerCache(shader, false, false) &&
              NeedsTimerCache(task, false, false) && NeedsTimerCache(textures, false, false) &&
              NeedsTimerCache(bench, false, false) && !NeedsTimerCache(shader, true, false) &&
              !NeedsTimerCache(shader, false, true),
          "timer cache startup: all clock consumers off keeps DCS's clock untouched; actual consumers can enable it");
  }
  {
    // #47 (f2a0cde): the timer cache is installed only when a consumer needs it, at the start installs or later from
    // a live change (deferred live install), and before the task clock that reads it (call order in LoadConfig and
    // SetEngineOff). Review test gap.
    static int installs = 0;
    const auto install0 = g_timerInstall;
    const timercache::GetTimeFn orig0 = timercache::g_orig;
    const bool started0 = g_startInstallsDone.load(), engineOff0 = g_engineOff.load(), perception0 = g_perceptionOnly.load();
    const Config cfg0 = g_cfg;
    g_timerInstall = [](int) { ++installs; timercache::g_orig = [] { return 1.0; }; return true; };
    timercache::g_orig = nullptr;
    g_engineOff = false;
    g_perceptionOnly = false;
    g_cfg.shaderTimeCache = g_cfg.taskClock = g_cfg.texDedupe = g_cfg.suiteBenchTimer = false;
    g_startInstallsDone = false;
    ApplyTimerConfig(true);  // the start installs, no consumer: nothing
    const bool noConsumer = installs == 0 && !timercache::g_orig;
    g_startInstallsDone = true;
    ApplyTimerConfig();  // a live reload, still no consumer
    const bool stillNone = installs == 0;
    g_cfg.taskClock = true;
    g_startInstallsDone = false;
    ApplyTimerConfig();  // a consumer before the start installs ran: they install it, not a config read
    const bool notBeforeStart = installs == 0;
    g_startInstallsDone = true;
    ApplyTimerConfig();  // the deferred live install: a consumer switched on after the start
    const bool liveInstall = installs == 1 && timercache::g_orig;
    ApplyTimerConfig();
    const bool once = installs == 1;
    g_timerInstall = install0;
    timercache::g_orig = orig0;
    g_startInstallsDone = started0;
    g_engineOff = engineOff0;
    g_perceptionOnly = perception0;
    g_cfg = cfg0;
    auto before = [](const std::string& text, const char* fn, const char* first, const char* second) {
      const size_t f = text.find(fn);
      if (f == std::string::npos) return false;
      const size_t end = text.find("\n}", f);  // the first line that closes a block at column 0
      const size_t a = text.find(first, f), b = text.find(second, f);
      return a != std::string::npos && b != std::string::npos && a < b && b < end;
    };
    const std::string load = ReadText(SrcDir() + L"main\\config_load.inc"),
                      engine = ReadText(SrcDir() + L"main\\engine.inc"), worker = ReadText(SrcDir() + L"main\\worker.inc");
    const bool order = before(load, "void ApplyLoadedConfig(const Config& c) {", "ApplyTimerConfig();", "ApplyTaskClock();") &&
                       before(engine, "void SetEngineOff(bool off) {", "ApplyTimerConfig();", "ApplyTaskClock();") &&
                       before(worker, "DWORD WINAPI WorkerThread(void*) {", "ApplyTimerConfig(true);", "ApplyTaskClock();");
    printf("     (#47: no consumer %d still none %d not before start %d live install %d once %d order %d)\n", noConsumer,
           stillNone, notBeforeStart, liveInstall, once, order);
    Check(noConsumer && stillNone && notBeforeStart && liveInstall && once,
          "timer cache (#47): not installed without a consumer; a consumer switched on after the start installs it "
          "once (the deferred live install), never from a config read before the start installs");
    Check(order, "timer cache (#47): ApplyTimerConfig runs before ApplyTaskClock in LoadConfig's apply, SetEngineOff and the "
                 "worker's start installs");
  }
  {
    // Review L6: an install whose slot patch fails stops its updater, then clears g_orig.
    const timercache::GetTimeFn orig0 = timercache::g_orig;
    timercache::g_orig = [] { return 2.0; };
    HANDLE t = CreateThread(nullptr, 0, timercache::Updater, nullptr, 0, nullptr);
    const uint64_t r0 = timercache::g_refreshes.load();
    for (int i = 0; i < 200 && timercache::g_refreshes.load() == r0; ++i) Sleep(5);
    const bool ran = timercache::g_refreshes.load() > r0;
    const bool ended = timercache::AbandonInstall(t);
    const uint64_t r1 = timercache::g_refreshes.load();
    Sleep(30);
    const bool stopped = timercache::g_refreshes.load() == r1 && !timercache::g_orig && !timercache::g_stopUpdater.load();
    timercache::g_orig = orig0;
    Check(ran && ended && stopped, "timer cache: an install that cannot patch the slot stops its updater and clears "
                                   "the original, so a later install starts clean (review L6)");
  }
  {
    // Review L8 / L9: the early shaders' two bits reported apart (an SSAO failure beside a running hot-air skip is
    // "partial"); a part switched off (key 0 or the kill switch) writes "disabled" (no warning on the Engine page).
    using eshd::StatusText;
    const std::string proven = "our build is not the proven code";
    const bool es = StatusText(0, 1, 0, 0, "") == "disabled" && StatusText(2, 0, 0, 0, "") == "on" &&
                    StatusText(3, 1, 1, 0, "") == "on" && StatusText(3, 1, 0, 0, "").empty() &&
                    StatusText(1, -1, 0, 0, proven).rfind("off (unknown build", 0) == 0 &&
                    StatusText(3, -1, 0, 0, proven).rfind("partial (hot-air idle skip on; SSAO water skip off (unknown build", 0) == 0 &&
                    StatusText(3, 1, 0, 4, "").rfind("partial (", 0) == 0 &&
                    StatusText(1, 1, 0, 4, "").rfind("off (unknown build", 0) == 0;
    chainfast::Apply(0);
    sfast::Apply(0);
    const bool disabled = chainfast::g_status.last == "disabled" && sfast::g_status.last == "disabled";
    Check(es && disabled, "part status: early shaders report the SSAO and hot-air bits apart (partial); chain fast and "
                          "shader fast write \"disabled\" when switched off (review L8, L9)");
  }
  const std::string off = ReadText(IniDir() + L"engine_all_off.ini"), on = ReadText(IniDir() + L"engine_all_on.ini");
  Registration();
  SystemDllLoads();
  if (off.size() < 200 || on.size() < 200) {
    Check(false, "invariants: the app's inis (app_ini/engine_all_off.ini, engine_all_on.ini) were found");
    return;
  }
  if (g_benchRunningFlag.load()) {
    Check(false, "invariants: no benchmark runs");
    return;
  }
  Saved saved;
  wchar_t tmp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, tmp);
  g_dir = std::wstring(tmp) + L"qv_invariants_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
  CreateDirectoryW(g_dir.c_str(), nullptr);
  AllOff(off);
  EarlyShadersUnderBench();
  KillSwitch(on);
  RoundTrip("engine_all_off.ini", off);
  RoundTrip("engine_all_on.ini", on);
  Defaults();
  WriteIni(treestest::kKeysIni);  // N4 (trees_by_limit_test.h): the [D3D] TreesByLimit* keys
  Load(true);
  treestest::CheckKeys(g_cfg);
  WriteIni(ipdsparsetest::kKeysIni);  // R2 BillboardPrefilterCache, extended IPD dormancy CockpitIpdLearnSparse
  Load(true);
  ipdsparsetest::CheckKeys(g_cfg);
  // REVIEW-3 §4: [RtMeasure] EmptySkip=1 alone does not turn it on; with [Dev] EmptySkipResearch=1 too it does.
  WriteIni("[RtMeasure]\r\nEmptySkip=1\r\n");
  Load(true);
  Check(!g_cfg.rtmEmptySkip, "EmptySkip=1 without [Dev] EmptySkipResearch: off");
  WriteIni("[Dev]\r\nEmptySkipResearch=1\r\n");
  Load(true);
  Check(!g_cfg.rtmEmptySkip, "[Dev] EmptySkipResearch=1 without EmptySkip: off");
  WriteIni("[RtMeasure]\r\nEmptySkip=1\r\n[Dev]\r\nEmptySkipResearch=1\r\n");
  Load(true);
  Check(g_cfg.rtmEmptySkip, "EmptySkip=1 with [Dev] EmptySkipResearch=1: on (research only)");
  WriteIni("; no keys\n");
  Load(true);
  Check(!g_cfg.rtmEmptySkip, "EmptySkip: off by default");
  Check(!g_cfg.rtmEmptySkip2, "EmptySkip2: off by default");
  WriteIni("[RtMeasure]\r\nEmptySkip2=1\r\n");
  Load(true);
  Check(g_cfg.rtmEmptySkip2 && !g_cfg.rtmEmptySkip, "EmptySkip2=1: v2 on (its own key), v1 stays off");
  WriteIni("[D3D]\r\nBillboardVbSpreadTiming=16\r\n");  // bit 4: the prefilter size cache off (vb_spread.h)
  Load(true);
  Check(g_cfg.billboardVbSpreadTiming == 16, "[D3D] BillboardVbSpreadTiming bit 4 (size cache A/B) is read");
  DeleteFileW(IniPath().c_str());
  RemoveDirectoryW(g_dir.c_str());
}

}  // namespace invtest
