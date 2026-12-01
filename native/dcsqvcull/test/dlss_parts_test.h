// The DLSS parts on their own (src\dlss_views.h DecideRepair, src\dlss_repair.h AfterMaskExpected / AfterFlags /
// InjectFlags / SetPassStates): the repair after DLSS ([DLSS] EdgeRepair), the injection before it
// (EdgeRepairLightMotion, EdgeRepairParticles, EdgeRepairGlass) and their fault latches decide independently. No GPU:
// the decision Tick uses, the passes' flags and the worker's state / release-request order. (The injection shader's
// neighbour pick runs through drep::Before in dlss_shader_bench_test.h.)
#pragma once

namespace dlsspartstest {

using dlssv::DecideRepair;
using dlssv::RepairConfig;
using dlssv::RepairDecision;
namespace drep = dlssv::life::drep;

RepairConfig Cfg(int mode, int lightMotion, int particles = 0, int glass = 0) {
  RepairConfig rc;
  rc.mode = mode, rc.lightMotion = lightMotion, rc.particles = particles, rc.glass = glass;
  return rc;
}
// The shaders made, no kill switch, the given latches.
RepairDecision Decide(const RepairConfig& rc, bool repairDead = false, bool injDead = false) {
  return DecideRepair(rc, false, true, repairDead, injDead);
}

void Decisions() {
  {
    const RepairDecision d = Decide(Cfg(0, 0, 25));
    Check(d.injOn && d.injNow && !d.repairOn && !d.repairNow && !d.lightsOn && d.lmCfg && d.lmWanted && d.parts == 4 &&
              !d.emWanted && d.fxWanted,
          "DLSS parts: EdgeRepair=0 LightMotion=0 Particles=25 -> injection on, repair off, lights off, masks wanted "
          "(no emitter coverage)");
  }
  {
    const RepairDecision d = Decide(Cfg(0, 0, 0, 10));
    Check(d.injOn && d.injNow && !d.repairOn && !d.repairNow && !d.lightsOn && d.lmCfg && d.lmWanted && d.parts == 8 &&
              !d.emWanted && d.fxWanted,
          "DLSS parts: EdgeRepair=0 LightMotion=0 Glass=10 -> injection on, repair off, lights off, masks wanted");
  }
  {  // A3: the repair alone draws the emitter coverage (its clamp gate), no alpha-effect / glass masks.
    const RepairDecision d = Decide(Cfg(1, 0));
    Check(d.repairOn && d.repairNow && !d.injOn && !d.injNow && !d.lightsOn && d.lmCfg && d.lmWanted && d.emWanted &&
              !d.fxWanted && d.parts == 1,
          "DLSS parts: EdgeRepair=1 LightMotion=0 Particles=0 Glass=0 -> repair on, injection off, emitter coverage drawn "
          "for the clamp gate");
    const RepairDecision l = Decide(Cfg(0, 1));
    Check(l.emWanted && l.lmWanted && !l.repairNow,
          "DLSS parts: EdgeRepair=0 LightMotion=1 -> emitter coverage for the lights (no repair)");
  }
  {
    const RepairDecision d = Decide(Cfg(0, 1));
    Check(d.injNow && d.lightsOn && !d.repairOn && !d.repairNow && d.parts == 2,
          "DLSS parts: EdgeRepair=0 LightMotion=1 -> injection with the lights, repair off");
  }
  {
    const RepairDecision on = Decide(Cfg(1, -1)), off = Decide(Cfg(0, -1));
    Check(on.lightsOn && on.injNow && on.repairNow && on.parts == 3,
          "DLSS parts: LightMotion=-1 follows EdgeRepair=1 (lights injected, repair on)");
    Check(!off.lightsOn && !off.injOn && !off.repairOn && off.parts == 0 && !off.lmCfg,
          "DLSS parts: LightMotion=-1 follows EdgeRepair=0 (nothing runs)");
    const RepairDecision offPart = Decide(Cfg(0, -1, 25));
    Check(!offPart.lightsOn && offPart.injNow && offPart.parts == 4,
          "DLSS parts: LightMotion=-1 with EdgeRepair=0 and Particles=25 -> injection without the lights");
  }
  {
    const RepairDecision d = Decide(Cfg(1, 0, 25), true, false);
    Check(d.repairOn && !d.repairNow && d.injNow && d.lmWanted && d.lmCfg && d.parts == 4,
          "DLSS parts: repair fault latched (g_dead) with Particles=25 -> injection and masks still on, repair off");
    const RepairDecision z = Decide(Cfg(0, 0, 25), true, false);
    Check(z.injNow && !z.repairNow && z.parts == 4, "DLSS parts: repair fault with EdgeRepair=0 -> injection unaffected");
  }
  {
    const RepairDecision d = Decide(Cfg(1, 1, 25, 10), false, true);
    Check(d.injOn && !d.injNow && d.repairNow && d.lmWanted && d.emWanted && !d.fxWanted && d.lmCfg && d.parts == 1,
          "DLSS parts: injection fault (g_injDead) -> injection and its alpha-effect / glass masks off, repair and its emitter "
          "coverage unaffected");
    const RepairDecision o = Decide(Cfg(0, 1, 25, 10), false, true);
    Check(!o.lmWanted && !o.emWanted && !o.fxWanted && o.lmCfg && o.parts == 0,
          "DLSS parts: injection fault without the repair -> no mask drawn (masks still configured)");
  }
  {
    const RepairDecision d = DecideRepair(Cfg(1, 1, 25, 10), true, true, false, false);
    Check(!d.repairOn && !d.injOn && !d.repairNow && !d.injNow && !d.lmWanted && d.parts == 0,
          "DLSS parts: the kill switch turns every part off");
    const RepairDecision n = DecideRepair(Cfg(1, 1, 25), false, false, false, false);
    Check(n.repairOn && n.injOn && !n.repairNow && !n.injNow && n.lmCfg && !n.lmWanted && n.parts == 0,
          "DLSS parts: without the shaders nothing runs (the keys' part stays: Tick compiles for it)");
    RepairConfig noInj = Cfg(1, 1, 25, 10);
    noInj.inject = 0;
    const RepairDecision i = Decide(noInj);
    Check(i.repairNow && !i.lightsOn && !i.injOn && i.lmCfg && i.emWanted && !i.fxWanted && i.parts == 1,
          "DLSS parts: EdgeRepairInject=0 -> no injection (lights, particles, glass), the repair alone (emitter coverage)");
    RepairConfig noMask = Cfg(0, 0, 25, 10);
    noMask.lightMask = false;
    const RepairDecision m = Decide(noMask);
    Check(!m.injOn && !m.lmCfg && m.parts == 0,
          "DLSS parts: EdgeRepairLightMask=0 -> particles and glass need the masks: no injection");
    RepairConfig noMaskLights = Cfg(0, 1, 25);
    noMaskLights.lightMask = false;
    const RepairDecision ml = Decide(noMaskLights);
    Check(ml.injNow && ml.lightsOn && !ml.lmCfg && !ml.lmWanted && ml.parts == 2,
          "DLSS parts: LightMask=0 with LightMotion=1 -> lights by the brightness test, no masks, no particle / glass part");
  }
}

// A1 (review 2026-12-01): the engine kill switch never changes g_lmCfg (fixation depth installs for it: a change
// reinstalls Depth boost, Far depth and the exports); the masks stop drawing through lmWanted / injNow instead.
void KillSwitchKeepsLmCfg() {
  const RepairConfig cases[] = {Cfg(1, 1, 25, 10), Cfg(1, -1), Cfg(0, 0, 25), Cfg(0, 0, 0, 10), Cfg(1, 0), Cfg(0, -1)};
  bool same = true, stops = true;
  for (const RepairConfig& rc : cases) {
    const RepairDecision on = DecideRepair(rc, false, true, false, false), off = DecideRepair(rc, true, true, false, false);
    same = same && on.lmCfg == off.lmCfg;
    stops = stops && !off.lmWanted && !off.emWanted && !off.fxWanted && !off.injNow && !off.repairNow && off.parts == 0;
  }
  Check(same, "DLSS parts A1: toggling the engine kill switch leaves lmCfg unchanged (no fixation depth reinstall)");
  Check(stops, "DLSS parts A1: with the kill switch the masks are not drawn (lmWanted off) and no part runs");
  Check(DecideRepair(Cfg(1, 1, 25, 10), true, true, false, false).lmCfg && DecideRepair(Cfg(1, 0), true, true, false, false).lmCfg &&
            !DecideRepair(Cfg(0, -1), true, true, false, false).lmCfg,
        "DLSS parts A1: lmCfg follows the keys only (masks configured with the repair, the lights or effects; none with every part off)");
}

// After (A3 / B2, 2026-12-01): flag 32 (the emitter ages, the light clamp's gate) whenever the emitter coverage is
// drawn, from "mask expected" and not from a mask found; flag 512 (Repair() leaves the lit emitters to DLSS) only while
// the lights' motion is injected.
void AfterFlag32() {
  namespace F = drep::flag;
  auto flagsFor = [](const RepairDecision& d, bool injDead, bool evaluating = true) {
    // As Tick stores them: g_emOn = emWanted, g_lmOn = lmWanted while DLSS evaluates, g_lightOn = lightsOn, g_injOn = injNow.
    const bool expected = drep::AfterMaskExpected(d.lmWanted && evaluating, d.emWanted);
    return drep::AfterFlags(true, 1, expected, drep::AfterEmittersInjected(d.lightsOn, d.injNow, injDead), false);
  };
  const uint32_t both = flagsFor(Decide(Cfg(1, 1)), false);
  Check((both & F::kEmitterAges) && (both & F::kLeaveLitEmitters), "DLSS After: flags 32 and 512 while the repair and the light injection run");
  const uint32_t alone = flagsFor(Decide(Cfg(1, 0)), false);
  Check((alone & F::kEmitterAges) && !(alone & F::kLeaveLitEmitters),
        "DLSS After: lights off with the repair on -> the clamp stays gated (32), the emitters are repaired (no 512)");
  const uint32_t part = flagsFor(Decide(Cfg(1, 0, 25)), false);
  Check((part & F::kEmitterAges) && !(part & F::kLeaveLitEmitters), "DLSS After: the injection without the lights (Particles=25) -> 32 without 512");
  const uint32_t dead = flagsFor(Decide(Cfg(1, 1), false, true), true);
  Check((dead & F::kEmitterAges) && !(dead & F::kLeaveLitEmitters), "DLSS After: after an injection fault the clamp stays gated, the emitters are repaired");
  RepairConfig noMask = Cfg(1, 1);
  noMask.lightMask = false;
  Check(!(flagsFor(Decide(noMask), false) & (F::kEmitterAges | F::kLeaveLitEmitters)), "DLSS After: EdgeRepairLightMask=0 -> no emitter mask: ungated clamp");
  Check(!(flagsFor(Decide(Cfg(1, 1)), false, false) & F::kEmitterAges), "DLSS After: no DLSS evaluation yet (masks idle) -> no flag 32");
  // B2: the flags do not depend on a mask being found this frame (After binds none: the age pass reads 0, no emitter).
  Check(drep::AfterFlags(true, 1, drep::AfterMaskExpected(true, true), false, false) == (F::kAgeValid | F::kEmitterAges),
        "DLSS After: a frame whose mask was missed keeps flag 32 (gated by the emitter ages, not ungated)");
  bool table = true;
  for (int m = 0; m < 8; ++m) {
    const bool lightOn = m & 1, injOn = m & 2, injDead = m & 4;
    table = table && drep::AfterEmittersInjected(lightOn, injOn, injDead) == (lightOn && injOn && !injDead);
    table = table && drep::AfterMaskExpected(m & 1, m & 2) == ((m & 3) == 3);
    table = table && !(drep::AfterFlags(true, 1, false, lightOn, false) & F::kLeaveLitEmitters);  // 512 never without the mask
  }
  Check(table, "DLSS After: 512 only with the lights on, the injection on, no injection fault and the mask expected");
  Check(drep::AfterFlags(true, 1, false, false, false) == F::kAgeValid &&
            drep::AfterFlags(false, 2, false, false, false) == F::kPaint &&
            drep::AfterFlags(false, 3, false, false, true) == (F::kClip | F::kDepthNotInverted) &&
            drep::AfterFlags(true, 1, true, true, true) ==
                (F::kAgeValid | F::kEmitterAges | F::kLeaveLitEmitters | F::kDepthNotInverted),
        "DLSS After: the other flags as before (1 age valid, 2 paint, 4 clip, 8 depth not inverted)");
}

// The [DLSS] key table (dlss_keys.h) is the one source of the defaults: Config, RepairConfig and the passes' tuning
// start from it, and the loader's clamps are its ranges.
void KeyTableCheck() {
  namespace K = ::dkeys;
  const Config c{};
  const RepairConfig rc{};
  const drep::Tuning t{};
  const int cfg[K::kCount] = {c.dlssEdgeRepair, c.dlssEdgeRepairFrames, c.dlssEdgeRepairStrength, c.dlssEdgeRepairDepthRatio,
                              c.dlssEdgeRepairFlatFrames, c.dlssEdgeRepairLights, c.dlssEdgeRepairLightMask ? 1 : 0,
                              c.dlssEdgeRepairInjectReach, c.dlssEdgeRepairInject, c.dlssEdgeRepairLightMotion,
                              c.dlssEdgeRepairParticles, c.dlssEdgeRepairGlass};
  const int rcv[K::kCount] = {rc.mode, rc.frames, rc.strength, rc.depthRatio, rc.flatFrames, rc.lights, rc.lightMask ? 1 : 0,
                              rc.reach, rc.inject, rc.lightMotion, rc.particles, rc.glass};
  bool same = true;
  for (int k = 0; k < K::kCount; ++k) same = same && cfg[k] == K::kKeys[k].def && rcv[k] == K::kKeys[k].def;
  same = same && t.mode == rc.mode && t.frames == rc.frames && t.strength == rc.strength && t.zRatio == rc.depthRatio &&
         t.lightRatio == rc.lights && t.flatFrames == rc.flatFrames && t.injRatio == rc.inject && t.injReach == rc.reach;
  Check(same, "DLSS keys: Config, RepairConfig and the passes' tuning all start from dkeys::kKeys' defaults");
  // The published defaults (the app's ini and the docs): unchanged by the table.
  Check(K::Def(K::kEdgeRepair) == 0 && K::Def(K::kEdgeRepairFrames) == 6 && K::Def(K::kEdgeRepairStrength) == 100 &&
            K::Def(K::kEdgeRepairDepthRatio) == 150 && K::Def(K::kEdgeRepairFlatFrames) == 24 && K::Def(K::kEdgeRepairLights) == 200 &&
            K::Def(K::kEdgeRepairLightMask) == 1 && K::Def(K::kEdgeRepairInjectReach) == 64 && K::Def(K::kEdgeRepairInject) == 300 &&
            K::Def(K::kEdgeRepairLightMotion) == -1 && K::Def(K::kEdgeRepairParticles) == 0 && K::Def(K::kEdgeRepairGlass) == 0,
        "DLSS keys: the defaults as published (EdgeRepair 0, Frames 6, Strength 100, DepthRatio 150, FlatFrames 24, Lights 200, "
        "LightMask 1, InjectReach 64, Inject 300, LightMotion -1, Particles 0, Glass 0)");
  Check(K::Clamp(K::kEdgeRepair, 7) == 3 && K::Clamp(K::kEdgeRepairFrames, 0) == 1 && K::Clamp(K::kEdgeRepairDepthRatio, 100) == 105 &&
            K::Clamp(K::kEdgeRepairLights, 5000) == 1000 && K::Clamp(K::kEdgeRepairLightMask, 2) == 1 &&
            K::Clamp(K::kEdgeRepairLightMask, 0) == 0 && K::Clamp(K::kEdgeRepairLightMotion, 5) == 1 &&
            K::Clamp(K::kEdgeRepairInjectReach, 1) == 8 && K::Clamp(K::kEdgeRepairInject, -1) == 0,
        "DLSS keys: the loader's clamps (ranges, the injection's 0 = off, the light mask as a switch)");
  // The snapshot round-trips every field.
  drep::Tuning a;
  a.mode = 3, a.frames = 7, a.strength = 55, a.zRatio = 222, a.lightRatio = 333, a.flatFrames = 44, a.injRatio = 555, a.injReach = 66;
  const drep::Tuning saved = drep::g_tuning.Load();
  drep::g_tuning.Store(a);
  const drep::Tuning b = drep::g_tuning.Load();
  drep::g_tuning.Store(saved);
  Check(b.mode == 3 && b.frames == 7 && b.strength == 55 && b.zRatio == 222 && b.lightRatio == 333 && b.flatFrames == 44 &&
            b.injRatio == 555 && b.injReach == 66,
        "DLSS keys: the tuning snapshot stores and loads every field together");
}

void InjectFlagsCheck() {
  // D1 (review 2026-12-01 PM): only the combinations Before can make (the alpha-effect and glass masks come with the
  // emitter mask: FindViewMasks), and no flag 16 (dead: it was set whenever 32 was not).
  namespace F = drep::flag;
  Check(drep::InjectFlags(false, true, false, true, false) == (F::kInjExactMask | F::kInjNoLights | F::kInjAlphaFx),
        "DLSS Before: particles only (lights off) -> the emitter mask 32, no lights 256, alpha effects 64");
  Check(drep::InjectFlags(false, true, false, false, true) == (F::kInjExactMask | F::kInjNoLights | F::kInjGlass),
        "DLSS Before: glass only with the emitter mask -> 32, no lights 256, glass 128");
  Check(drep::InjectFlags(true, true, true, true, true) ==
            (F::kDepthNotInverted | F::kInjExactMask | F::kInjAlphaFx | F::kInjGlass),
        "DLSS Before: lights with every mask -> 8, 32, 64, 128 and no 256");
  Check(drep::InjectFlags(false, false, true, false, false) == 0u &&
            drep::InjectFlags(true, false, true, false, false) == F::kDepthNotInverted,
        "DLSS Before: lights without a mask -> the brightness fallback, no mask flag (8 only for depth not inverted)");
  // Every flag InjectFlags sets is one of the injection's (or the shared depth flag).
  const uint32_t injBits = F::kDepthNotInverted | F::kInjExactMask | F::kInjAlphaFx | F::kInjGlass | F::kInjNoLights;
  bool onlyInj = true;
  for (int m = 0; m < 32; ++m) onlyInj = onlyInj && !(drep::InjectFlags(m & 1, m & 2, m & 4, m & 8, m & 16) & ~injBits);
  Check(onlyInj, "DLSS Before D1: InjectFlags sets only the injection's named flags (no stray bit such as the old 16)");
  // D2: EdgeRepairInject: 0 off, else the brightness fallback's ratio clamped to 110..2000 (config loader and Before).
  Check(drep::InjectKey(0) == 0 && drep::InjectKey(-5) == 0 && drep::InjectKey(1) == 110 && drep::InjectKey(50) == 110 &&
            drep::InjectKey(300) == 300 && drep::InjectKey(2000) == 2000 && drep::InjectKey(5000) == 2000,
        "DLSS Before D2: EdgeRepairInject -> {0} or 110..2000 (default 300 unchanged)");
}

// B1 (review 2026-12-01 PM): the alpha-effect mask is for replay kinds 2 and 3 only; the glass (4) never makes, keeps or
// draws into it.
void ReplayKindCheck() {
  Check(::dmask::IsAlphaEffectKind(::dmask::kRkPremult) && ::dmask::IsAlphaEffectKind(::dmask::kRkAlpha),
        "DLSS masks B1: premultiplied and plain alpha effects (kinds 2, 3) use the alpha-effect mask");
  Check(!::dmask::IsAlphaEffectKind(::dmask::kRkNone) && !::dmask::IsAlphaEffectKind(::dmask::kRkEmitter) &&
            !::dmask::IsAlphaEffectKind(::dmask::kRkGlass) && !::dmask::IsAlphaEffectKind(::dmask::kBkOver) &&
            !::dmask::IsAlphaEffectKind(-1),
        "DLSS masks B1: the cockpit glass (kind 4), emitters (1), 'over' (5) and none never use the alpha-effect mask");
}

// B6 (review 2026-12-01 PM): the summary's part states from each part's own work.
void SummaryWorkCheck() {
  using dlssv::SummaryState;
  using dlssv::SummaryWorkOf;
  const dlssv::SummaryWork glassOnly = SummaryWorkOf(0, 0, 0, 0, 12);  // injections ran for the glass alone
  Check(!glassOnly.edge && !glassOnly.lights && !glassOnly.vapour && glassOnly.glass,
        "DLSS summary B6: glass replays alone -> only the glass worked (not the lights nor the vapour)");
  const dlssv::SummaryWork lights = SummaryWorkOf(5, 7, 0, 0, 0);
  Check(lights.edge && lights.lights && !lights.vapour && !lights.glass, "DLSS summary B6: light injections -> light motion only");
  Check(SummaryWorkOf(0, 0, 0, 3, 0).vapour && SummaryWorkOf(0, 0, 4, 0, 0).vapour,
        "DLSS summary B6: vapour by its transmittance or its depth replays");
  Check(strcmp(SummaryState(0, 4, true), "off") == 0 && strcmp(SummaryState(4, 4, false), "idle") == 0 &&
            strcmp(SummaryState(4 | 8, 4, true), "on") == 0,
        "DLSS summary B6: off without the part, idle on without work, on with work");
}

// The worker stores the new states before the release request, so the render thread (clears the request, then reads
// the states) never sees the request with the old ones.
struct Seen {
  int calls = 0;
  bool on = false, injOn = false, pending = false;
};
Seen g_seen;
void OnBeforeRelease() {
  ++g_seen.calls;
  g_seen.on = drep::g_on.load(), g_seen.injOn = drep::g_injOn.load(), g_seen.pending = drep::g_releasePending.load();
}

void ReleaseOrder() {
  const bool on0 = drep::g_on.load(), inj0 = drep::g_injOn.load(), pend0 = drep::g_releasePending.load();
  drep::g_testBeforeRelease = &OnBeforeRelease;
  drep::g_on = true, drep::g_injOn = true, drep::g_releasePending = false;
  g_seen = Seen{};
  bool r = drep::SetPassStates(false, true);  // the repair turns off
  Check(r && drep::g_releasePending.load() && g_seen.calls == 1 && !g_seen.on && g_seen.injOn && !g_seen.pending &&
            !drep::g_on.load() && drep::g_injOn.load(),
        "DLSS release: repair off -> request set, the new states already stored when it is published");
  drep::g_releasePending = false;  // the render thread took it
  g_seen = Seen{};
  r = drep::SetPassStates(false, true);
  Check(!r && !drep::g_releasePending.load() && g_seen.calls == 0, "DLSS release: no change -> no request");
  r = drep::SetPassStates(true, true);
  Check(!r && !drep::g_releasePending.load() && g_seen.calls == 0 && drep::g_on.load(),
        "DLSS release: a pass turning on -> no request");
  r = drep::SetPassStates(true, false);  // the injection turns off (an injection fault, the keys)
  Check(r && drep::g_releasePending.load() && g_seen.calls == 1 && g_seen.on && !g_seen.injOn && !g_seen.pending,
        "DLSS release: injection off -> request set after the states (repair still on)");
  drep::g_releasePending = false;
  g_seen = Seen{};
  drep::g_on = true, drep::g_injOn = true;
  r = drep::SetPassStates(false, false);
  Check(r && drep::g_releasePending.load() && g_seen.calls == 1 && !g_seen.on && !g_seen.injOn,
        "DLSS release: both off -> one request, both states stored first");
  // Through the decision: an injection fault latched while both ran turns the injection off and asks for the release.
  drep::g_on = true, drep::g_injOn = true, drep::g_releasePending = false;
  g_seen = Seen{};
  const RepairDecision d = Decide(Cfg(1, 1, 25), false, true);
  r = drep::SetPassStates(d.repairNow, d.injNow);
  Check(r && drep::g_releasePending.load() && g_seen.on && !g_seen.injOn,
        "DLSS release: injection fault through the decision -> injection off, repair kept, request after the states");
  drep::g_testBeforeRelease = nullptr;
  drep::g_on = on0, drep::g_injOn = inj0, drep::g_releasePending = pend0;
}

// C2 (2026-12-01): alpha-effect draws classified by their pipeline shape (dmask::ClassifyAlphaDraw), shapes from DCS
// 2.9.32's ParticleSystem2 / model sources.
void AlphaClassCheck() {
  using namespace ::dmask;
  // t0Stride: the VS t0 structured buffer's StructureByteStride (0: none); t0s alone: a structured t0 of another stride.
  auto sig = [](int kind, bool gs, bool hs, bool il, int topo, uint32_t stride, bool t0s = false, uint32_t t0Stride = 0) {
    AlphaDrawSig s;
    s.kind = kind, s.gs = gs, s.hs = hs, s.inputLayout = il, s.topology = topo, s.stride0 = stride;
    s.vsT0Structured = t0s || t0Stride != 0, s.vsT0Stride = t0Stride ? t0Stride : (t0s ? 128u : 0u);
    return s;
  };
  Check(ClassifyAlphaDraw(sig(3, true, true, true, kTopoPatch2, 36)) == kFxAttached,
        "DLSS alpha class: LERX vortex (alpha, HS 2-patch, GS, 36-byte vertex) -> attached");
  Check(ClassifyAlphaDraw(sig(3, true, true, true, kTopoPatch2, 32)) == kFxWorld &&
            ClassifyAlphaDraw(sig(3, true, true, true, kTopoPatch2, 64)) == kFxWorld &&
            ClassifyAlphaDraw(sig(3, true, true, true, kTopoPatch2, 60)) == kFxWorld,
        "DLSS alpha class: smoke.fx (32), smokeTrail (64), v55Smoke (60) 2-patch effects -> world");
  Check(ClassifyAlphaDraw(sig(3, true, false, true, kTopoPointList, 36)) == kFxWorld,
        "DLSS alpha class: turbulent exhaust trail (36 bytes but no HS) -> world");
  Check(ClassifyAlphaDraw(sig(3, true, true, true, 33, 36)) == kFxWorld,
        "DLSS alpha class: 36-byte vertex with a 1-control-point patch (gun / CBU smoke shape) -> world");
  Check(ClassifyAlphaDraw(sig(2, true, false, false, kTopoPointList, 0, false, 64)) == kFxAttached &&
            ClassifyAlphaDraw(sig(2, true, false, true, kTopoPointList, 0, false, 64)) == kFxAttached,
        "DLSS alpha class: overwing vapour (premultiplied, GS, no HS, points, no vertex buffer, VS t0 stride 64) -> attached");
  // C1 (review 2026-12-01): the same cluster shape with another sbParticles struct (VS t0 StructureByteStride, from
  // Bazar\shaders\ParticleSystem2: clusterCommon.hlsl ClusterParticleStruct 136 = 16+16+12+4+16+36+36, ffx.fx
  // ClusterStruct 84 = 16+16+12+4+36, overwingVapor.fx / steamCatapult.fx 64 = 16+16+12+4+16).
  struct Shape {
    const char* name;
    uint32_t t0Stride;
    int want;
  };
  const Shape shapes[] = {
      {"overwingVapor.fx (PARTICLES_IN_CLUSTER 1, ClusterStruct)", 64, kFxAttached},
      {"steamCatapult.fx (no matrices: the same 64 bytes)", 64, kFxAttached},
      {"GPUExplosion.fx (PARTICLES_IN_CLUSTER=1)", 136, kFxWorld},
      {"groundPuff.fx (PARTICLES_IN_CLUSTER=1)", 136, kFxWorld},
      {"cloud.fx (PARTICLES_IN_CLUSTER=1)", 136, kFxWorld},
      {"ffx.fx (PARTICLES_IN_CLUSTER=1, ClusterStruct)", 84, kFxWorld},
      {"a cluster's techClusterLOD pass (no HS, ClusterParticleStruct)", 136, kFxWorld},
      {"no structured buffer at VS t0", 0, kFxWorld},
  };
  for (const Shape& sh : shapes) {
    const AlphaDrawSig s = sig(2, true, false, false, kTopoPointList, 0, false, sh.t0Stride);
    Check(ClassifyAlphaDraw(s) == sh.want,
          (std::string("DLSS alpha class C1: premultiplied GS points, ") + sh.name + " -> " +
           (sh.want == kFxAttached ? "attached" : "world"))
              .c_str());
  }
  Check(ClassifyAlphaDraw(sig(2, true, false, true, kTopoPointList, 48)) == kFxWorld,
        "DLSS alpha class: wingtip contrail (premultiplied, GS, 48-byte vertex) -> world");
  Check(ClassifyAlphaDraw(sig(2, true, true, false, 33, 0)) == kFxWorld,
        "DLSS alpha class: cluster puffs with an HS (clouds, ground puffs) -> world");
  Check(ClassifyAlphaDraw(sig(3, true, false, true, kTopoPointList, 76)) == kFxWorld,
        "DLSS alpha class: speed smoke / exhaust / dust (GS, vertex buffer) -> world");
  Check(ClassifyAlphaDraw(sig(3, false, false, true, 4, 32, true)) == kFxAttached &&
            ClassifyAlphaDraw(sig(2, false, false, true, 4, 32, true)) == kFxAttached,
        "DLSS alpha class: model material (no GS / HS, sbPositions at VS t0) -> attached (vapour cards)");
  Check(ClassifyAlphaDraw(sig(3, false, false, true, 4, 32, false)) == kFxUnknown &&
            ClassifyAlphaDraw(sig(3, false, true, true, kTopoPatch2, 36, true)) == kFxUnknown,
        "DLSS alpha class: no GS and no model buffer, or an HS without GS -> unknown (short reach)");
}

// C7 / C8 (review 2026-12-01): the blend-kind mapping (dmask::BlendKindOf, from DCS 2.9.32's blend states), the
// missile-flame shape and the compose filter.
void BlendKindCheck() {
  using namespace ::dmask;
  auto bl = [](int src, int dst, int srcA, int dstA, int op = D3D11_BLEND_OP_ADD, bool en = true) {
    RtBlend b;
    b.enable = en, b.src = src, b.dst = dst, b.op = op, b.srcA = srcA, b.dstA = dstA;
    return b;
  };
  const int ONE = D3D11_BLEND_ONE, ZERO = D3D11_BLEND_ZERO, SA = D3D11_BLEND_SRC_ALPHA, ISA = D3D11_BLEND_INV_SRC_ALPHA,
            S1C = D3D11_BLEND_SRC1_COLOR;
  struct Row {
    const char* name;
    RtBlend b;
    int want;
  };
  const Row rows[] = {
      {"additiveAlphaBlend (SRC_ALPHA / ONE: lights, afterburner)", bl(SA, ONE, ZERO, ONE), kBkEmitter},
      {"glass lenses (ONE / SRC1_COLOR, alpha ZERO / INV_SRC_ALPHA)", bl(ONE, S1C, ZERO, ISA), kBkEmitter},
      {"shipTrail wake (SRC1_COLOR with alpha ONE / ZERO)", bl(ONE, S1C, ONE, ZERO), kBkNone},
      {"premultAlphaBlendState (ONE / SRC_ALPHA)", bl(ONE, SA, ZERO, SA), kBkPremult},
      {"enableAlphaBlend (SRC_ALPHA / INV_SRC_ALPHA)", bl(SA, ISA, ZERO, ISA), kBkAlpha},
      {"missileFlame / cbuExplosion enableAlphaBlend2 (ONE / INV_SRC_ALPHA, alpha SRC_ALPHA / INV)", bl(ONE, ISA, SA, ISA), kBkOver},
      {"smokeTrail / flareTrail / speedSmoke (ONE / INV_SRC_ALPHA, alpha ZERO / INV)", bl(ONE, ISA, ZERO, ISA), kBkNone},
      {"premultiplied with op MAX", bl(ONE, SA, ZERO, SA, D3D11_BLEND_OP_MAX), kBkNone},
      {"blend off", bl(ONE, ONE, ONE, ONE, D3D11_BLEND_OP_ADD, false), kBkNone},
  };
  for (const Row& r : rows)
    Check(BlendKindOf(r.b) == r.want, (std::string("DLSS blend kind: ") + r.name + " -> " + std::to_string(r.want)).c_str());
  auto sig = [](bool gs, bool hs, bool il, int topo, uint32_t stride) {
    AlphaDrawSig s;
    s.kind = kBkOver, s.gs = gs, s.hs = hs, s.inputLayout = il, s.topology = topo, s.stride0 = stride;
    return s;
  };
  Check(IsMissileFlame(sig(true, true, false, kTopoPatch1, 0)) && IsMissileFlame(sig(true, true, true, kTopoPatch1, 0)),
        "DLSS blend kind C8: missileFlame.fx (SV_VertexId only, HS 1-control-point patches, GS) -> an emitter");
  Check(!IsMissileFlame(sig(true, true, true, kTopoPatch1, 32)),
        "DLSS blend kind C8: cbuExplosion.fx puff / sparks (32-byte vertex buffer) -> not a flame");
  Check(!IsMissileFlame(sig(true, false, true, kTopoPointList, 32)) && !IsMissileFlame(sig(true, false, false, kTopoPointList, 0)),
        "DLSS blend kind C8: cbuExplosion.fx glow (no HS) -> not a flame");
  // C7: the compose filter.
  auto shape = [](bool gs, bool hs, int topo) {
    AlphaDrawSig s;
    s.gs = gs, s.hs = hs, s.topology = topo;
    return s;
  };
  Check(IsComposeDraw(true, 3, shape(false, false, kTopoTriList)) && IsComposeDraw(true, 4, shape(false, false, kTopoTriStrip)),
        "DLSS compose filter C7: a Draw of 3 / 4 vertices on triangles without GS / HS -> compose (left out)");
  Check(!IsComposeDraw(true, 4, shape(false, true, kTopoPatch2)) && !IsComposeDraw(true, 2, shape(true, true, kTopoPatch2)),
        "DLSS compose filter C7: a small LERX patch draw (HS, 2-control-point patches) -> replayed");
  Check(!IsComposeDraw(true, 3, shape(true, false, kTopoPointList)) && !IsComposeDraw(true, 4, shape(true, false, kTopoPointList)),
        "DLSS compose filter C7: a vapour draw of a few points (GS) -> replayed");
  Check(!IsComposeDraw(false, 4, shape(false, false, kTopoTriList)) && !IsComposeDraw(true, 6, shape(false, false, kTopoTriList)),
        "DLSS compose filter C7: an indexed draw, or 6 vertices -> not a compose");
}

// C6 (review 2026-12-01): the injection reach scales with the view's render width (reference 1176 px).
void ReachCheck() {
  auto lo = [](uint32_t r) { return static_cast<int>(r & 0xFFFFu); };
  auto hi = [](uint32_t r) { return static_cast<int>(r >> 16); };
  const uint32_t focus = drep::InjectReach(64, 1176), periph = drep::InjectReach(64, 604), big = drep::InjectReach(256, 4000);
  printf("  DLSS reach: focus 1176 px %d / %d, periphery 604 px %d / %d, 4000 px at 256 %d / %d\n", lo(focus), hi(focus),
         lo(periph), hi(periph), lo(big), hi(big));
  Check(lo(focus) == 64 && hi(focus) == 8, "DLSS reach C6: at the reference width (1176 px) the key's 64 and the short 8 hold");
  Check(lo(periph) == 33 && hi(periph) == 4, "DLSS reach C6: the periphery (604 px) reaches 33 / 4 render px (the same width-scaled angle)");
  Check(lo(big) == 871 && hi(big) == 27, "DLSS reach C6: a 4000 px view scales up (x 3.4)");
  Check(lo(drep::InjectReach(8, 100)) == 2 && hi(drep::InjectReach(8, 100)) == 2,
        "DLSS reach C6: a tiny view clamps to a quarter, at least 2 px");
  Check(lo(drep::InjectReach(1000, 1176)) == 256 && lo(drep::InjectReach(1, 1176)) == 8 && hi(drep::InjectReach(64, 0)) == 8,
        "DLSS reach C6: the key stays clamped to 8..256; an unknown width (0) is the reference");
}

// FindViewMasks's freshness: this frame's mask only (frame id), 100 ms as the stopped-counter guard.
void MaskFreshCheck() {
  const int64_t f = 10000000;
  Check(::dmask::MaskFresh(7, 7, 1000, 1000 + f / 100, f), "DLSS masks: cleared this frame, 10 ms ago -> used");
  Check(!::dmask::MaskFresh(6, 7, 1000, 1000 + f / 100, f), "DLSS masks: last frame's mask (10 ms old) -> not used");
  Check(!::dmask::MaskFresh(7, 7, 1000, 1000 + f / 5, f), "DLSS masks: this frame's id but 200 ms old (counter stopped) -> not used");
  Check(!::dmask::MaskFresh(7, 7, 0, 1000, f) && !::dmask::MaskFresh(~0ull, 0, 1000, 1000, f),
        "DLSS masks: never cleared -> not used");
  // B4: which view's mask (dmask::PickViewMasks).
  int srvA = 0, colA = 0, colB = 0;
  auto mk = [&](const void* color, uint32_t vx, int64_t qpc, uint64_t frame = 7) {
    ::dmask::ViewMasks m;
    m.color = color, m.srv = &srvA, m.qpc = qpc, m.frame = frame, m.w = 2000, m.h = 1000, m.vx = vx, m.vy = 0;
    return m;
  };
  const int64_t now = 1000 + f / 100;
  {
    const ::dmask::ViewMasks l[4] = {mk(&colA, 0, 1000), mk(&colA, 0, 1500), mk(&colA, 1000, 1200), mk(&colB, 0, 1900)};
    Check(::dmask::PickViewMasks(l, 4, &colA, 0, 0, 1000, 1000, 7, now, f) == 1,
          "DLSS masks B4: two views at the same origin of one target -> the mask cleared last");
    const ::dmask::ViewMasks r[2] = {mk(&colA, 0, 1500), mk(&colA, 0, 1000)};
    Check(::dmask::PickViewMasks(r, 2, &colA, 0, 0, 1000, 1000, 7, now, f) == 0,
          "DLSS masks B4: the tie is decided by the clear time, not the slot order");
    Check(::dmask::PickViewMasks(l, 4, &colA, 1000, 0, 1000, 1000, 7, now, f) == 2,
          "DLSS masks: two views side by side in one target -> the nearest viewport origin");
    Check(::dmask::PickViewMasks(l, 4, &colB, 0, 0, 1000, 1000, 7, now, f) == 3 &&
              ::dmask::PickViewMasks(l, 4, &colB, 0, 0, 1000, 1000, 8, now, f) == -1 &&
              ::dmask::PickViewMasks(l, 4, &colB, 1500, 0, 1000, 1000, 7, now, f) == -1,
          "DLSS masks: by the colour target; another frame's mask or one too small for the subrect -> none");
  }
}

void Run() {
  printf("-- DLSS parts: repair / injection independence (pure decisions) --\n");
  Decisions();
  KillSwitchKeepsLmCfg();
  AfterFlag32();
  InjectFlagsCheck();
  KeyTableCheck();
  ReplayKindCheck();
  SummaryWorkCheck();
  ReleaseOrder();
  AlphaClassCheck();
  BlendKindCheck();
  ReachCheck();
  MaskFreshCheck();
}

}  // namespace dlsspartstest
