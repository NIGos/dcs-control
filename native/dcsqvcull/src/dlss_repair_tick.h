// The worker's side of the DLSS edge repair and injection (dlss_repair.h): the [DLSS] keys' decision (which parts run),
// the passes' states and tunings, the masks' switches (dlss_masks.h), the always-on parts and summary lines and the
// [DLSS] Instrument counters. Included once by dlss_views.h inside namespace dlssv, after namespace life (it uses
// life::drep, the CreateFeature / evaluate hooks' install and Log).
#pragma once

// [DLSS] EdgeRepair, the injection's keys and their tunings (main/config.inc), for one Tick argument: the values of
// dkeys::kKeys (dlss_keys.h), clamped when they were set. Two passes, each on its own: the repair after DLSS
// (EdgeRepair) and the injection before it (EdgeRepairLightMotion: lights and afterburner flames; EdgeRepairParticles;
// EdgeRepairGlass). Particles and Glass need the injection (Inject > 0) and the masks (EdgeRepairLightMask): both on
// by default (the app writes neither).
using RepairConfig = ::dkeys::Values;
// The injection's parts from the keys (no faults, no kill switch): the lights' motion, and the alpha effects and the
// glass (they need the masks).
inline bool RepairLightsWanted(const RepairConfig& rc) {
  return rc.On(::dkeys::kEdgeRepairLightMotion) && rc[::dkeys::kEdgeRepairInject] > 0;
}
inline bool RepairMasksWanted(const RepairConfig& rc) {
  return rc[::dkeys::kEdgeRepairInject] > 0 && rc.On(::dkeys::kEdgeRepairLightMask) &&
         (rc[::dkeys::kEdgeRepairParticles] > 0 || rc[::dkeys::kEdgeRepairGlass] > 0);
}
// Tick's decision, pure (the tests check it without a GPU): from the keys, the kill switch, the shaders (blobs) and the
// two fault latches. A repair fault (repairDead) leaves the injection; an injection fault (injDead) leaves the repair.
struct RepairDecision {
  bool repairOn = false, lightsOn = false, injOn = false;  // from the keys and the kill switch (no faults)
  bool repairNow = false, injNow = false;                  // what runs: the shaders made and no fault latched
  bool masksWanted = false;  // the masks are drawn (while DCS evaluates DLSS): the repair or the injection runs with them
  bool masksCfg = false;     // the masks are configured (without the faults, without the kill switch): fixation depth
                             // installs for it
  // The parts apart: the emitter coverage (dmask::g_emOn) is drawn for the repair (its light clamp's
  // emitter-age gate) or the lights' injection; the alpha-effect and glass masks (dmask::g_fxOn) only for the injection.
  bool emWanted = false, fxWanted = false;
  int parts = 0;  // the parts that run (life::drep::part bits)
};
inline RepairDecision DecideRepair(const RepairConfig& rc, bool killed, bool blobs, bool repairDead, bool injDead) {
  namespace P = life::drep::part;
  RepairDecision d;
  const bool masks = rc.On(::dkeys::kEdgeRepairLightMask);
  d.repairOn = rc.On(::dkeys::kEdgeRepair) && !killed;
  d.lightsOn = RepairLightsWanted(rc);
  d.injOn = (d.lightsOn || RepairMasksWanted(rc)) && !killed;
  d.repairNow = d.repairOn && blobs && !repairDead;
  d.injNow = d.injOn && blobs && !injDead;
  d.emWanted = masks && (d.repairNow || (d.injNow && d.lightsOn));
  d.fxWanted = masks && d.injNow;
  d.masksWanted = d.emWanted || d.fxWanted;
  // From the keys alone, without the kill switch: toggle_dlss.flag must not reinstall fixation depth (Depth boost, Far
  // depth and the exports restarted on every press). The masks stop drawing through emWanted / fxWanted (they need
  // repairNow / injNow, which the kill switch clears).
  d.masksCfg = masks && (rc.On(::dkeys::kEdgeRepair) || d.lightsOn || RepairMasksWanted(rc));
  d.parts = (d.repairNow ? P::kEdgeTrails : 0) | (d.injNow && d.lightsOn ? P::kLightMotion : 0) |
            (d.injNow && masks && rc[::dkeys::kEdgeRepairParticles] > 0 ? P::kWingVapour : 0) |
            (d.injNow && masks && rc[::dkeys::kEdgeRepairGlass] > 0 ? P::kCockpitGlass : 0);
  return d;
}
// [DLSS] Instrument, with the 30 s counters: one line of the parts' cost since the last one.
// GPU per evaluation (timestamps): the injection (Before), the age pass (depth copy folded in), the output copy (only
// where the blend cannot read in place) and the blend. CPU on the render thread (QPC) per transparent pass kind: the
// passes armed, the draws classified and replayed, and their microseconds per pass.
inline void LogRepairCost(int64_t qpf) {
  namespace dr = life::drep;
  double us[dr::kSegCount];
  unsigned long long n[dr::kSegCount];
  for (int s = 0; s < dr::kSegCount; ++s) {
    const uint64_t u = dr::g_segUs[s].exchange(0), c = dr::g_segN[s].exchange(0);
    us[s] = c ? static_cast<double>(u) / static_cast<double>(c) : 0.0;
    n[s] = c;
  }
  char rp[3][160];
  for (int k = 0; k < ::dmask::kRpCount; ++k) {
    ::dmask::ReplayCost& r = ::dmask::g_rc[k];
    const uint64_t passes = r.passes.exchange(0), seen = r.seen.exchange(0), seenT = r.seenTicks.exchange(0),
                   rep = r.replays.exchange(0), repT = r.replayTicks.exchange(0);
    const double perPass = passes && qpf ? 1e6 / static_cast<double>(qpf) / static_cast<double>(passes) : 0.0;
    snprintf(rp[k], sizeof(rp[k]), "%s %llu passes, %llu draws classified %.1f us, %llu replayed %.1f us per pass",
             ::dmask::kRpNames[k], static_cast<unsigned long long>(passes), static_cast<unsigned long long>(seen),
             static_cast<double>(seenT) * perPass, static_cast<unsigned long long>(rep), static_cast<double>(repT) * perPass);
  }
  Log("dlss repair cost: GPU us per evaluation: injection %.1f (%llu timed), age %.1f (%llu), output copy %.1f (%llu), blend "
      "%.1f (%llu); blends in place %llu, over a copy %llu; render-thread CPU: %s; %s; %s",
      us[dr::kSegInject], n[dr::kSegInject], us[dr::kSegAge], n[dr::kSegAge], us[dr::kSegCopy], n[dr::kSegCopy],
      us[dr::kSegBlend], n[dr::kSegBlend], static_cast<unsigned long long>(dr::g_inPlaceN.exchange(0)),
      static_cast<unsigned long long>(dr::g_copyN.exchange(0)), rp[0], rp[1], rp[2]);
}
// Diagnostics: one always-on line per mission change and at the payload stop, once a part ran this session: each
// part's state (on: it worked since the last line; idle: running, nothing to do, e.g. no DLSS evaluation; off), the
// counts since the last line as key=value tokens (the app's Last flight reads them by key: LastFlight.ParseDlssRepair)
// and the latched faults. applied / skipped: repair blends and evaluations it could not read; injected: evaluations
// with DLSS's vectors replaced; masks: evaluations with / without this frame's emitter mask; inplace / copy: blends
// over DLSS's output in place or over a copy; toned / tonemissed: DLSS 5 evaluations rebuilt in its tones / left
// alone; attached / unknown / world: alpha-effect draws by class; freed: idle slots the worker freed; lightinj:
// injections run with the lights on; vapourdraws / vapourdepth: the alpha-effect mask's transmittance and depth
// replays; glassdraws: the glass mask's replays; faults: caught exceptions (lastfault=0x... with them), then the
// '; ... off: ...' texts. Each part's on / idle comes from its own work (SummaryWorkOf), not from the total injections.
inline std::atomic<int> g_partsNow{0};
inline std::atomic<bool> g_partsEver{false};
// The parts' work since the last line (pure: dlss_parts_test.h), from the per-part deltas.
struct SummaryWork {
  bool edge = false, lights = false, vapour = false, glass = false;
};
inline SummaryWork SummaryWorkOf(uint64_t applied, uint64_t lightInj, uint64_t pmDraws, uint64_t pmDepth, uint64_t gmDraws) {
  SummaryWork w;
  w.edge = applied != 0, w.lights = lightInj != 0, w.vapour = pmDraws != 0 || pmDepth != 0, w.glass = gmDraws != 0;
  return w;
}
inline const char* SummaryState(int parts, int bit, bool work) { return !(parts & bit) ? "off" : work ? "on" : "idle"; }
inline void LogRepairSummary(const char* why) {
  namespace dr = life::drep;
  namespace P = life::drep::part;
  if (!g_partsEver.load()) return;
  enum { kApplied, kSkipped, kInjected, kMatched, kUnmatched, kInPlace, kCopy, kToned, kMissed, kAtt, kUnk, kWorld, kFreed, kFaults,
         kLightInj, kPmDraws, kPmDepth, kGmDraws, kN };
  const uint64_t now[kN] = {dr::g_applied.load(), dr::g_skipped.load(), dr::g_injected.load(), dr::g_lmMatched.load(),
                            dr::g_lmUnmatched.load(), dr::g_inPlaceAll.load(), dr::g_copyAll.load(), dr::g_toned.load(),
                            dr::g_toneMissed.load(), ::dmask::g_pmClass[::dmask::kFxAttached].load(),
                            ::dmask::g_pmClass[::dmask::kFxUnknown].load(), ::dmask::g_pmClass[::dmask::kFxWorld].load(),
                            dr::g_idleFreed.load(), dr::g_faultN.load(), dr::g_injLights.load(), ::dmask::g_pmDraws.load(),
                            ::dmask::g_pmDepthDraws.load(), ::dmask::g_gmDraws.load()};
  static uint64_t last[kN] = {};
  unsigned long long d[kN];
  for (int i = 0; i < kN; ++i) d[i] = static_cast<unsigned long long>(now[i] - last[i]), last[i] = now[i];
  const SummaryWork w = SummaryWorkOf(d[kApplied], d[kLightInj], d[kPmDraws], d[kPmDepth], d[kGmDraws]);
  const int parts = g_partsNow.load();
  char faults[320] = {};
  if (d[kFaults]) snprintf(faults, sizeof(faults), " lastfault=0x%08X", static_cast<unsigned>(dr::g_faultCode.load()));
  if (dr::g_dead.load()) strncat_s(faults, "; repair off: ", _TRUNCATE), strncat_s(faults, dr::g_why, _TRUNCATE);
  if (dr::g_injDead.load()) strncat_s(faults, "; injection off: ", _TRUNCATE), strncat_s(faults, dr::g_injWhy.load(), _TRUNCATE);
  Log("dlss repair: summary (%s): %s %s, %s %s, %s %s, %s %s; applied=%llu skipped=%llu injected=%llu masks=%llu/%llu "
      "inplace=%llu copy=%llu toned=%llu tonemissed=%llu attached=%llu unknown=%llu world=%llu freed=%llu lightinj=%llu "
      "vapourdraws=%llu vapourdepth=%llu glassdraws=%llu faults=%llu%s",
      why, P::Name(P::kEdgeTrails), SummaryState(parts, P::kEdgeTrails, w.edge), P::Name(P::kLightMotion),
      SummaryState(parts, P::kLightMotion, w.lights), P::Name(P::kWingVapour), SummaryState(parts, P::kWingVapour, w.vapour),
      P::Name(P::kCockpitGlass), SummaryState(parts, P::kCockpitGlass, w.glass), d[kApplied], d[kSkipped], d[kInjected],
      d[kMatched], d[kUnmatched], d[kInPlace], d[kCopy], d[kToned], d[kMissed], d[kAtt], d[kUnk], d[kWorld], d[kFreed],
      d[kLightInj], d[kPmDraws], d[kPmDepth], d[kGmDraws], d[kFaults], faults);
}
// [DLSS] Instrument: the repair's and the injection's counters and cost, one line each every 30 s (worker).
inline void LogRepairCounters(bool instrument) {
  static int64_t lastLog = 0;
  LARGE_INTEGER q, f;
  QueryPerformanceCounter(&q);
  QueryPerformanceFrequency(&f);
  if (instrument && q.QuadPart - lastLog > f.QuadPart * 30) {
    lastLog = q.QuadPart;
    const uint64_t us = life::drep::g_gpuUs.exchange(0), nT = life::drep::g_gpuN.exchange(0);
    Log("dlss repair: applied %llu, skipped %llu, injected %llu (emitter mask %llu, without %llu; %llu emitter draws in %llu frames, %llu alpha-effect draws (seen: %llu attached, %llu unknown, %llu world not replayed), %llu glass draws); GPU %.1f us per evaluation (%llu timed)",
        static_cast<unsigned long long>(life::drep::g_applied.load()), static_cast<unsigned long long>(life::drep::g_skipped.load()),
        static_cast<unsigned long long>(life::drep::g_injected.load()), static_cast<unsigned long long>(life::drep::g_lmMatched.load()),
        static_cast<unsigned long long>(life::drep::g_lmUnmatched.load()), static_cast<unsigned long long>(::dmask::g_lmDraws.load()),
        static_cast<unsigned long long>(::dmask::g_lmFrames.load()), static_cast<unsigned long long>(::dmask::g_pmDraws.load()),
        static_cast<unsigned long long>(::dmask::g_pmClass[::dmask::kFxAttached].load()),
        static_cast<unsigned long long>(::dmask::g_pmClass[::dmask::kFxUnknown].load()),
        static_cast<unsigned long long>(::dmask::g_pmClass[::dmask::kFxWorld].load()),
        static_cast<unsigned long long>(::dmask::g_gmDraws.load()), nT ? static_cast<double>(us) / static_cast<double>(nT) : 0.0,
        static_cast<unsigned long long>(nT));
    LogRepairCost(f.QuadPart);
  }
}
// Research ([DLSS] PartsCost, dlss_parts_cost.h): one "dlss parts cost:" line every PartsCostLogSec seconds, and at
// each PartsCostBlock change (the window before it closes, marked 'partial'; a line never mixes two blocks). Everything
// per frame, frames = the evaluations of the most evaluated feature handle in the window (fdframes: fixation depth's
// frames that reached a transparent pass, a cross-check). GPU in microseconds per frame = mean of the timed runs x
// runs per frame (a run not timed: its ring slot was still in flight). The parts' counters (summary keys) per frame
// too, so the parser can tell an idle part (nothing to do in this scene) from a part switched off.
inline void LogPartsCost(int parts) {
#if DCSQV_DEV_RESEARCH
  namespace dr = life::drep;
  static int64_t winStart = 0;
  static int lastBlock = INT32_MIN, lastMode = 0;
  static bool notedOn = false;
  const int mode = ::dpc::g_mode.load(std::memory_order_relaxed);
  const int block = ::dpc::g_block.load(std::memory_order_relaxed);
  LARGE_INTEGER q, f;
  QueryPerformanceCounter(&q);
  QueryPerformanceFrequency(&f);
  // The parts' counters (cumulative): deltas over the window.
  enum { kApplied, kInjected, kLightInj, kToned, kLm, kPm, kPmDepth, kGm, kAtt, kUnk, kWorld, kN };
  const uint64_t now[kN] = {dr::g_applied.load(), dr::g_injected.load(), dr::g_injLights.load(), dr::g_toned.load(),
                            ::dmask::g_lmDraws.load(), ::dmask::g_pmDraws.load(), ::dmask::g_pmDepthDraws.load(),
                            ::dmask::g_gmDraws.load(), ::dmask::g_pmClass[::dmask::kFxAttached].load(),
                            ::dmask::g_pmClass[::dmask::kFxUnknown].load(), ::dmask::g_pmClass[::dmask::kFxWorld].load()};
  static uint64_t last[kN] = {};
  auto drain = [](std::atomic<uint64_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
  if (!mode) {
    if (lastMode) Log("dlss parts cost: off");
    lastMode = 0, notedOn = false, winStart = 0;
    return;
  }
  if (!notedOn) {
    notedOn = true;
    Log("dlss parts cost: on (mode %d: %s%s%s), a line every %d s and at each block change (research build, measure only)", mode,
        (mode & ::dpc::kBitPasses) ? "passes " : "", (mode & ::dpc::kBitReplays) ? "replays " : "",
        (mode & ::dpc::kBitSpans) ? "spans" : "", ::dpc::g_logSec.load());
  }
  const bool blockChanged = block != lastBlock;
  if (!winStart || mode != lastMode) {  // a new window: everything up to now dropped
    winStart = q.QuadPart, lastBlock = block, lastMode = mode;
    for (int i = 0; i < kN; ++i) last[i] = now[i];
    ::dpc::Acc& a = ::dpc::g_acc;
    for (int s = 0; s < 4; ++s) drain(a.segRuns[s]), drain(a.segTimed[s]), drain(a.segNs[s]);
    drain(a.beforeTicks), drain(a.beforeN), drain(a.afterTicks), drain(a.afterN), drain(a.evals);
    for (auto& e : a.slotEvals) drain(e);
    for (int k = 0; k < ::dpc::kRkN; ++k) drain(a.rpRuns[k]), drain(a.rpTimed[k]), drain(a.rpNs[k]), drain(a.rpTicks[k]);
    drain(a.classifyN), drain(a.classifyTicks);
    for (int s = 0; s < 3; ++s) drain(a.spanRuns[s]), drain(a.spanTimed[s]), drain(a.spanNs[s]);
    drain(a.fdFrames), drain(a.dropped), drain(a.disjoint), drain(a.capped);
    return;
  }
  const double secs = static_cast<double>(q.QuadPart - winStart) / static_cast<double>(f.QuadPart);
  if (!blockChanged && secs < ::dpc::g_logSec.load()) return;
  ::dpc::Acc& a = ::dpc::g_acc;
  uint64_t frames = 0;
  for (auto& e : a.slotEvals) frames = (std::max)(frames, drain(e));
  const uint64_t evals = drain(a.evals), fdFrames = drain(a.fdFrames);
  const double fr = frames ? static_cast<double>(frames) : 0.0;
  const double usPerTick = 1e6 / static_cast<double>(f.QuadPart);
  auto perFrame = [fr](uint64_t runs, uint64_t timed, uint64_t ns) {  // us per frame (-1: runs but nothing timed)
    if (!fr || !runs) return 0.0;
    if (!timed) return -1.0;
    return static_cast<double>(ns) / static_cast<double>(timed) * static_cast<double>(runs) / fr / 1000.0;
  };
  char seg[4][64];
  double segSum = 0.0;
  for (int s = 0; s < 4; ++s) {
    const uint64_t r = drain(a.segRuns[s]), t = drain(a.segTimed[s]), ns = drain(a.segNs[s]);
    const double v = perFrame(r, t, ns);
    if (v > 0) segSum += v;
    snprintf(seg[s], sizeof(seg[s]), "%.2f (%llu/%llu)", v, static_cast<unsigned long long>(t), static_cast<unsigned long long>(r));
  }
  char rp[::dpc::kRkN][96];
  double rpSum = 0.0, rpCpu = 0.0;
  for (int k = 0; k < ::dpc::kRkN; ++k) {
    const uint64_t r = drain(a.rpRuns[k]), t = drain(a.rpTimed[k]), ns = drain(a.rpNs[k]), tk = drain(a.rpTicks[k]);
    const double v = perFrame(r, t, ns), cpu = fr ? static_cast<double>(tk) * usPerTick / fr : 0.0;
    if (v > 0) rpSum += v;
    rpCpu += cpu;
    snprintf(rp[k], sizeof(rp[k]), "%s=%.2f (%llu/%llu, %.1f/f, cpu %.2f)", ::dpc::kRkNames[k], v, static_cast<unsigned long long>(t),
             static_cast<unsigned long long>(r), fr ? static_cast<double>(r) / fr : 0.0, cpu);
  }
  char sp[3][64];
  for (int s = 0; s < 3; ++s) {
    const uint64_t r = drain(a.spanRuns[s]), t = drain(a.spanTimed[s]), ns = drain(a.spanNs[s]);
    snprintf(sp[s], sizeof(sp[s]), "%s=%.2f (%llu/%llu)", ::dpc::kSpanNames[s], perFrame(r, t, ns), static_cast<unsigned long long>(t),
             static_cast<unsigned long long>(r));
  }
  const double cpuBefore = fr ? static_cast<double>(drain(a.beforeTicks)) * usPerTick / fr : 0.0;
  const double cpuAfter = fr ? static_cast<double>(drain(a.afterTicks)) * usPerTick / fr : 0.0;
  const uint64_t nBefore = drain(a.beforeN), nAfter = drain(a.afterN);
  const uint64_t clsN = drain(a.classifyN);
  const double cpuCls = fr ? static_cast<double>(drain(a.classifyTicks)) * usPerTick / fr : 0.0;
  const uint64_t dropped = drain(a.dropped), disjoint = drain(a.disjoint), capped = drain(a.capped);
  double c[kN];
  for (int i = 0; i < kN; ++i) c[i] = fr ? static_cast<double>(now[i] - last[i]) / fr : 0.0, last[i] = now[i];
  Log("dlss parts cost: %.1f s block=%d%s mode=%d parts=0x%x | frames=%llu evals=%llu fdframes=%llu | gpu us/f: ours=%.2f "
      "inject=%s age=%s copy=%s toneblend=%s | replay gpu us/f: %.2f %s %s %s %s | span gpu us/f: %s %s %s | cpu us/f: "
      "before=%.2f (%llu) after=%.2f (%llu) classify=%.2f (%llu) replay=%.2f | per frame: applied=%.2f injected=%.2f "
      "lightinj=%.2f toned=%.2f emitterdraws=%.2f vapourdraws=%.2f vapourdepth=%.2f glassdraws=%.2f attached=%.2f "
      "unknown=%.2f world=%.2f | groups dropped=%llu disjoint=%llu capped=%llu",
      secs, lastBlock, blockChanged ? " partial" : "", mode, parts, static_cast<unsigned long long>(frames),
      static_cast<unsigned long long>(evals), static_cast<unsigned long long>(fdFrames), segSum + rpSum, seg[0], seg[1], seg[2],
      seg[3], rpSum, rp[0], rp[1], rp[2], rp[3], sp[0], sp[1], sp[2], cpuBefore, static_cast<unsigned long long>(nBefore),
      cpuAfter, static_cast<unsigned long long>(nAfter), cpuCls, static_cast<unsigned long long>(clsN), rpCpu, c[kApplied],
      c[kInjected], c[kLightInj], c[kToned], c[kLm], c[kPm], c[kPmDepth], c[kGm], c[kAtt], c[kUnk], c[kWorld],
      static_cast<unsigned long long>(dropped), static_cast<unsigned long long>(disjoint), static_cast<unsigned long long>(capped));
  winStart = q.QuadPart, lastBlock = block;
#else
  (void)parts;
  static bool told = false;
  if (::dpc::g_mode.load(std::memory_order_relaxed) && !told) {
    told = true;
    Log("dlss parts cost: [DLSS] PartsCost ignored: not in this build (research build only)");
  }
#endif
}
// The 'parts running' line: each part on / off and the repair's main tunings (the counters are the summary's).
inline void LogPartsRunning(int parts, const RepairConfig& rc) {
  namespace P = life::drep::part;
  auto on = [parts](int bit) { return (parts & bit) ? "on" : "off"; };
  Log("dlss repair: parts running: %s %s, %s %s, %s %s, %s %s (mode %d, frames %d, strength %d%%, depth ratio %d%%)",
      P::Name(P::kEdgeTrails), on(P::kEdgeTrails), P::Name(P::kLightMotion), on(P::kLightMotion), P::Name(P::kWingVapour),
      on(P::kWingVapour), P::Name(P::kCockpitGlass), on(P::kCockpitGlass), rc[::dkeys::kEdgeRepair],
      rc[::dkeys::kEdgeRepairFrames], rc[::dkeys::kEdgeRepairStrength], rc[::dkeys::kEdgeRepairDepthRatio]);
}
// Worker tick, the edge repair and the injection (dlss_repair.h): the passes' tunings and states, their masks, the
// fault latches' lines, the idle release, the parts line, and the CreateFeature / evaluate hooks while either runs.
inline void TickRepair(const RepairConfig& rc, bool killed, bool instrument) {
  LogPartsCost(g_partsNow.load());  // research ([DLSS] PartsCost): the window of the parts as they ran until now
  // [DLSS] EdgeRepair and the injection (dlss_repair.h): the CreateFeature and evaluate hooks, for either.
  const RepairDecision want = DecideRepair(rc, killed, false, false, false);  // the keys' part (no faults)
  const bool repairOn = want.repairOn, lightsOn = want.lightsOn, injOn = want.injOn;
  life::drep::g_tuning.Store(rc);  // one snapshot (dlss_repair.h TuningBox)
  ::dmask::g_pmThr.store(rc[::dkeys::kEdgeRepairParticles], std::memory_order_relaxed);  // [DLSS] EdgeRepairParticles
  ::dmask::g_glThr.store(rc[::dkeys::kEdgeRepairGlass], std::memory_order_relaxed);      // [DLSS] EdgeRepairGlass
  ::dmask::g_lightOn.store(lightsOn, std::memory_order_relaxed);                         // [DLSS] EdgeRepairLightMotion
  if ((repairOn || injOn) && !life::drep::g_blobs.load() && !life::drep::g_dead.load() && !life::drep::g_injDead.load() &&
      !life::drep::Compile()) {
    life::drep::StopAll(life::drep::g_why[0] ? life::drep::g_why : "shader compile failed");  // both passes use them
  }
  static bool injDeadLogged = false;
  if (life::drep::g_injDead.load() && !injDeadLogged) {
    injDeadLogged = true;
    Log("dlss repair: injection off for this session: %s", life::drep::g_injWhy.load());
  }
  const RepairDecision d =
      DecideRepair(rc, killed, life::drep::g_blobs.load(), life::drep::g_dead.load(), life::drep::g_injDead.load());
  const bool repairNow = d.repairNow, injNow = d.injNow;
  // The masks are drawn only while the repair or the injection runs (DecideRepair: the emitter coverage for either, the
  // alpha-effect and glass masks for the injection alone), and only while DCS evaluates DLSS (the app writes the keys
  // also when DCS does not upscale with DLSS: nothing would read them). Until the first evaluation the injection uses
  // its brightness fallback for the lights. g_masksCfg stays without the evaluation and the faults, so fixation depth
  // is not reinstalled when DLSS starts or stops.
  const bool masksWanted = d.masksWanted;
  bool evalRecent = false;
  {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    const int64_t last = life::drep::g_lastEvalQpc.load(std::memory_order_relaxed);
    evalRecent = last != 0 && life::drep::NowQpc() - last < 2 * f.QuadPart;
  }
  {
    static int lastIdle = -1;  // -1: masks not wanted
    const int idle = masksWanted ? (evalRecent ? 0 : 1) : -1;
    if (idle != lastIdle) {
      if (idle == 1) Log("dlss repair: masks idle (no DLSS evaluation)");
      else if (idle == 0 && lastIdle == 1) Log("dlss repair: masks drawn again (DLSS evaluating)");
      lastIdle = idle;
    }
  }
  ::dmask::g_emOn.store(d.emWanted, std::memory_order_relaxed);  // (before g_masksOn: the masks' users read both)
  ::dmask::g_fxOn.store(d.fxWanted, std::memory_order_relaxed);
  ::dmask::g_masksOn.store(masksWanted && evalRecent, std::memory_order_relaxed);
  ::dmask::g_masksCfg.store(d.masksCfg, std::memory_order_relaxed);  // without the faults
  // A latched injection fault with the masks configured and nothing else drawing them: fixation depth stays installed
  // (no reinstall churn), but the mask textures go: released on the render thread at the next pass boundary
  // (fixation_depth.h OnBoundaryBody). EnsureMaskTarget recreates them if the masks come back. With the repair still
  // running the emitter mask stays (its clamp gate); the alpha-effect and glass masks go with g_fxOn.
  if (::dmask::g_masksCfg.load(std::memory_order_relaxed) && life::drep::g_injDead.load() && !masksWanted) {
    static bool released = false;
    if (!released) {
      released = true;
      ::dmask::g_masksReleaseReq.store(true, std::memory_order_release);
    }
  }
  g_diagLogs.store(instrument, std::memory_order_relaxed);
  life::drep::g_instr.store(instrument, std::memory_order_relaxed);  // the passes' GPU timestamps
  ::dmask::g_instr.store(instrument, std::memory_order_relaxed);     // the mask replays' CPU timers
  // A pass turned off: the next evaluation releases what it alone used (EvalHook, ReleaseUnused). The new states
  // first, then the request (SetPassStates).
  life::drep::SetPassStates(repairNow, injNow);
  g_partsNow.store(d.parts);
  if (d.parts) g_partsEver.store(true);
  if (life::drep::g_summaryReq.exchange(false)) LogRepairSummary("mission change");
  if (repairNow) life::drep::OpenCheekyStatus();  // DLSS 5's signal (until Cheeky's block is found)
  life::drep::IdleTick(life::g_inFlight);          // idle slots and a pending release, also without evaluations
  {  // One line whenever the set of DLSS parts that run changes (none while every part stays off).
    static int lastParts = 0;
    if (d.parts != lastParts) {
      lastParts = d.parts;
      LogPartsRunning(d.parts, rc);
    }
  }
  if (repairNow || injNow) {
    LogRepairCounters(instrument);  // every 30 s, [DLSS] Instrument only
    if (g_createState.load() == 0) TryInstallCreate();
    if (g_createState.load() == 1) life::Install();
  }
}
