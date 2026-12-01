// The DLSS parts on their own (src\dlss_views.h DecideRepair, src\dlss_repair.h AfterWantsLightMask / AfterFlags /
// InjectFlags / SetPassStates): the repair after DLSS ([DLSS] EdgeRepair), the injection before it
// (EdgeRepairLightMotion, EdgeRepairParticles, EdgeRepairGlass) and their fault latches decide independently. No GPU:
// the decision Tick uses, the passes' flags and the worker's state / release-request order.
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
    Check(d.injOn && d.injNow && !d.repairOn && !d.repairNow && !d.lightsOn && d.lmCfg && d.lmWanted && d.parts == 4,
          "DLSS parts: EdgeRepair=0 LightMotion=0 Particles=25 -> injection on, repair off, lights off, masks wanted");
  }
  {
    const RepairDecision d = Decide(Cfg(0, 0, 0, 10));
    Check(d.injOn && d.injNow && !d.repairOn && !d.repairNow && !d.lightsOn && d.lmCfg && d.lmWanted && d.parts == 8,
          "DLSS parts: EdgeRepair=0 LightMotion=0 Glass=10 -> injection on, repair off, lights off, masks wanted");
  }
  {
    const RepairDecision d = Decide(Cfg(1, 0));
    Check(d.repairOn && d.repairNow && !d.injOn && !d.injNow && !d.lightsOn && !d.lmCfg && !d.lmWanted && d.parts == 1,
          "DLSS parts: EdgeRepair=1 LightMotion=0 Particles=0 Glass=0 -> repair on, injection off, masks not configured");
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
    Check(d.injOn && !d.injNow && d.repairNow && !d.lmWanted && d.lmCfg && d.parts == 1,
          "DLSS parts: injection fault (g_injDead) -> injection and masks drawn off, repair unaffected, masks still configured");
  }
  {
    const RepairDecision d = DecideRepair(Cfg(1, 1, 25, 10), true, true, false, false);
    Check(!d.repairOn && !d.injOn && !d.repairNow && !d.injNow && !d.lmCfg && !d.lmWanted && d.parts == 0,
          "DLSS parts: the kill switch turns every part off");
    const RepairDecision n = DecideRepair(Cfg(1, 1, 25), false, false, false, false);
    Check(n.repairOn && n.injOn && !n.repairNow && !n.injNow && n.lmCfg && !n.lmWanted && n.parts == 0,
          "DLSS parts: without the shaders nothing runs (the keys' part stays: Tick compiles for it)");
    RepairConfig noInj = Cfg(1, 1, 25, 10);
    noInj.inject = 0;
    const RepairDecision i = Decide(noInj);
    Check(i.repairNow && !i.lightsOn && !i.injOn && !i.lmCfg && i.parts == 1,
          "DLSS parts: EdgeRepairInject=0 -> no injection (lights, particles, glass), the repair alone");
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

// After: flag 32 only while the lights' motion is injected (the emitter mask looked up only then).
void AfterFlag32() {
  auto flagsFor = [](const RepairDecision& d, bool injDead) {
    // As Tick stores them: g_lightOn = lightsOn, g_injOn = injNow; the mask is found when looked up.
    const bool light = drep::AfterWantsLightMask(d.lightsOn, d.injNow, injDead);
    return drep::AfterFlags(true, 1, light, false);
  };
  Check((flagsFor(Decide(Cfg(1, 1)), false) & 32u) != 0, "DLSS After: flag 32 while the light injection runs (EdgeRepair=1 LightMotion=1)");
  Check((flagsFor(Decide(Cfg(1, 0)), false) & 32u) == 0, "DLSS After: no flag 32 with the repair alone (LightMotion=0)");
  Check((flagsFor(Decide(Cfg(1, 0, 25)), false) & 32u) == 0,
        "DLSS After: no flag 32 while the injection runs without the lights (Particles=25)");
  Check((flagsFor(Decide(Cfg(1, 1), false, true), true) & 32u) == 0, "DLSS After: no flag 32 after an injection fault");
  bool table = true;
  for (int m = 0; m < 8; ++m) {
    const bool lightOn = m & 1, injOn = m & 2, injDead = m & 4;
    table = table && drep::AfterWantsLightMask(lightOn, injOn, injDead) == (lightOn && injOn && !injDead);
  }
  Check(table, "DLSS After: the emitter mask is looked up only with the lights on, the injection on and no injection fault");
  Check(drep::AfterFlags(true, 1, false, false) == 1u && drep::AfterFlags(false, 2, false, false) == 2u &&
            drep::AfterFlags(false, 3, false, true) == (4u | 8u) && drep::AfterFlags(true, 1, true, true) == (1u | 32u | 8u),
        "DLSS After: the other flags as before (1 age valid, 2 paint, 4 clip, 8 depth not inverted)");
}

void InjectFlagsCheck() {
  Check(drep::InjectFlags(false, false, false, true, false) == (16u | 256u | 64u),
        "DLSS Before: particles only -> brightness fallback 16, no lights 256, alpha effects 64");
  Check(drep::InjectFlags(false, true, false, false, true) == (32u | 256u | 128u),
        "DLSS Before: glass only with the emitter mask -> 32, no lights 256, glass 128");
  Check(drep::InjectFlags(true, true, true, true, true) == (8u | 32u | 64u | 128u),
        "DLSS Before: lights with every mask -> 8, 32, 64, 128 and no 256");
  Check(drep::InjectFlags(false, false, true, false, false) == 16u, "DLSS Before: lights without a mask -> 16 only");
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

void Run() {
  printf("-- DLSS parts: repair / injection independence (pure decisions) --\n");
  Decisions();
  AfterFlag32();
  InjectFlagsCheck();
  ReleaseOrder();
}

}  // namespace dlsspartstest
