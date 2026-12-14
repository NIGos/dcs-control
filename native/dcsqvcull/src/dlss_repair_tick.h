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
  // the same replays by class (audit 2026-12-14 O1): their count and render-thread us per replay (the class's draws
  // issued again, DCS's state saved and put back; vapour = transmittance + depth replay of one effect)
  char rc[::dmask::kRcCount][96];
  for (int k = 0; k < ::dmask::kRcCount; ++k) {
    const uint64_t rep = ::dmask::g_rcClass[k].replays.exchange(0), t = ::dmask::g_rcClass[k].ticks.exchange(0);
    snprintf(rc[k], sizeof(rc[k]), "%s %llu replays %.2f us each", ::dmask::kRcClassNames[k], static_cast<unsigned long long>(rep),
             rep && qpf ? static_cast<double>(t) * 1e6 / static_cast<double>(qpf) / static_cast<double>(rep) : 0.0);
  }
  const uint64_t lazyN = ::dmask::g_lazyDraws.exchange(0), lazyR = ::dmask::g_lazyReads.exchange(0);
  Log("dlss repair cost by replay class: render-thread CPU: %s; %s; %s; classified lazily %llu draws, %.2f state reads each",
      rc[0], rc[1], rc[2], static_cast<unsigned long long>(lazyN),
      lazyN ? static_cast<double>(lazyR) / static_cast<double>(lazyN) : 0.0);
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
         kLightInj, kPmDraws, kPmDepth, kGmDraws, kGateStock, kGateFading, kN };
  const uint64_t now[kN] = {dr::g_applied.load(), dr::g_skipped.load(), dr::g_injected.load(), dr::g_lmMatched.load(),
                            dr::g_lmUnmatched.load(), dr::g_inPlaceAll.load(), dr::g_copyAll.load(), dr::g_toned.load(),
                            dr::g_toneMissed.load(), ::dmask::g_pmClass[::dmask::kFxAttached].load(),
                            ::dmask::g_pmClass[::dmask::kFxUnknown].load(), ::dmask::g_pmClass[::dmask::kFxWorld].load(),
                            dr::g_idleFreed.load(), dr::g_faultN.load(), dr::g_injLights.load(), ::dmask::g_pmDraws.load(),
                            ::dmask::g_pmDepthDraws.load(), ::dmask::g_gmDraws.load(), dr::g_gateStock.load(), dr::g_gateFading.load()};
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
      "vapourdraws=%llu vapourdepth=%llu glassdraws=%llu lowlightstock=%llu lowlightfade=%llu level=%.5f faults=%llu%s",
      why, P::Name(P::kEdgeTrails), SummaryState(parts, P::kEdgeTrails, w.edge), P::Name(P::kLightMotion),
      SummaryState(parts, P::kLightMotion, w.lights), P::Name(P::kWingVapour), SummaryState(parts, P::kWingVapour, w.vapour),
      P::Name(P::kCockpitGlass), SummaryState(parts, P::kCockpitGlass, w.glass), d[kApplied], d[kSkipped], d[kInjected],
      d[kMatched], d[kUnmatched], d[kInPlace], d[kCopy], d[kToned], d[kMissed], d[kAtt], d[kUnk], d[kWorld], d[kFreed],
      d[kLightInj], d[kPmDraws], d[kPmDepth], d[kGmDraws], d[kGateStock], d[kGateFading],
      static_cast<double>(dr::g_gateLevel.load()), d[kFaults], faults);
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
// The 'parts running' line: each part on / off and the repair's main tunings (the counters are the summary's).
inline void LogPartsRunning(int parts, const RepairConfig& rc) {
  namespace P = life::drep::part;
  auto on = [parts](int bit) { return (parts & bit) ? "on" : "off"; };
  Log("dlss repair: parts running: %s %s, %s %s, %s %s, %s %s (mode %d, frames %d, strength %d%%, depth ratio %d%%, %s)",
      P::Name(P::kEdgeTrails), on(P::kEdgeTrails), P::Name(P::kLightMotion), on(P::kLightMotion), P::Name(P::kWingVapour),
      on(P::kWingVapour), P::Name(P::kCockpitGlass), on(P::kCockpitGlass), rc[::dkeys::kEdgeRepair],
      rc[::dkeys::kEdgeRepairFrames], rc[::dkeys::kEdgeRepairStrength], rc[::dkeys::kEdgeRepairDepthRatio],
      rc.On(::dkeys::kEdgeRepairLowLight) ? "low light only" : "always");
}
// The low-light gate's lines ([DLSS] EdgeRepairLowLight, dlss_repair.h gate): one when it opens, closes, goes blind (its
// readback not in time for kBlindHoldSec: the gate held open) or reads again, with the scene level; at most one such
// line every kGateLineSec, the next one saying how many changes it covers, so a gate cycling between states shows in
// the log (REVIEW_R5 #1). The level at most once a minute while the repair runs (also without the gate: the level is
// what a threshold is set from; REVIEW_R4 #7). Once per session: the meter missing (its shader or buffers).
inline void LogLowLightGate(bool repairNow, const RepairConfig& rc) {
  namespace dr = life::drep;
  constexpr int64_t kGateLineSec = 10;
  static int64_t lastLine = 0, lastChangeLine = 0;
  static uint64_t lastChanges = 0;
  static bool noMeterLogged = false;
  if (!repairNow) return;  // the repair off: no line (the off path stays silent, as 0.7.3)
  const int open = dr::g_gateOpen.load(std::memory_order_relaxed);
  const double level = static_cast<double>(dr::g_gateLevel.load(std::memory_order_relaxed));
  const double all = static_cast<double>(dr::g_gateLevelAll.load(std::memory_order_relaxed));
  const double on = rc[::dkeys::kEdgeRepairLowLightLevel] * dr::gate::kLevelUnit;
  const bool lowLight = rc.On(::dkeys::kEdgeRepairLowLight);
  const int noMeter = dr::g_gateNoMeter.load(std::memory_order_relaxed);
  if (lowLight && noMeter && !noMeterLogged) {
    noMeterLogged = true;
    Log("dlss repair: low light gate without its scene meter (%s): the repair runs as without the gate",
        noMeter == 1 ? "the meter shader did not compile or the device refused it" : "its buffers could not be made");
  }
  const bool blind = lowLight && dr::g_gateBlind.load(std::memory_order_relaxed);
  LARGE_INTEGER q, f;
  QueryPerformanceCounter(&q);
  QueryPerformanceFrequency(&f);
  const uint64_t changes = dr::g_gateChanges.load(std::memory_order_relaxed);
  if (lowLight && changes != lastChanges && (blind || open >= 0) &&
      (!lastChangeLine || q.QuadPart - lastChangeLine >= f.QuadPart * kGateLineSec)) {
    char more[64] = "";
    if (changes - lastChanges > 1)
      snprintf(more, sizeof more, "; %llu changes since the last line", static_cast<unsigned long long>(changes - lastChanges));
    if (blind)
      Log("dlss repair: low light gate blind: no scene level for %.0f s (the meter's readback not ready in time): the "
          "gate counts as open, as without the meter, until a reading lands%s",
          dr::gate::kBlindHoldSec, more);
    else
      Log("dlss repair: low light gate %s: scene level %.5f (all views %.5f; opens below %.5f, closes above %.5f%s)",
          open ? "open (the repair fades in)" : "closed (the repair fades out, then DLSS's output is left as it is)", level,
          all, on, on * dr::gate::kOffRatio, more);
    lastChanges = changes;
    lastChangeLine = q.QuadPart;
    lastLine = q.QuadPart;  // the level is in this line: the next level line a minute later
  }
  if (level >= 0.0 && q.QuadPart - lastLine > f.QuadPart * 60) {
    lastLine = q.QuadPart;
    Log("dlss repair: scene level %.5f (all views %.5f), %s, weight %.2f", level, all,
        lowLight ? (blind ? "low light gate blind (held open)"
                    : open == 1 ? "low light gate open" : open == 0 ? "low light gate closed" : "low light gate unknown")
                 : "always",
        static_cast<double>(dr::g_gateW.load(std::memory_order_relaxed)));
  }
}
// Worker tick, the edge repair and the injection (dlss_repair.h): the passes' tunings and states, their masks, the
// fault latches' lines, the idle release, the parts line, and the CreateFeature / evaluate hooks while either runs.
inline void TickRepair(const RepairConfig& rc, bool killed, bool instrument) {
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
  LogLowLightGate(repairNow, rc);
  if (repairNow || injNow) {
    LogRepairCounters(instrument);  // every 30 s, [DLSS] Instrument only
    if (g_createState.load() == 0) TryInstallCreate();
    if (g_createState.load() == 1) life::Install();
  }
}
