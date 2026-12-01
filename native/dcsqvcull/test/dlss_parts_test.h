// The DLSS parts on their own (src\dlss_views.h DecideRepair, src\dlss_repair.h AfterMaskExpected / AfterFlags /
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
  auto flagsFor = [](const RepairDecision& d, bool injDead, bool evaluating = true) {
    // As Tick stores them: g_emOn = emWanted, g_lmOn = lmWanted while DLSS evaluates, g_lightOn = lightsOn, g_injOn = injNow.
    const bool expected = drep::AfterMaskExpected(d.lmWanted && evaluating, d.emWanted);
    return drep::AfterFlags(true, 1, expected, drep::AfterEmittersInjected(d.lightsOn, d.injNow, injDead), false);
  };
  const uint32_t both = flagsFor(Decide(Cfg(1, 1)), false);
  Check((both & 32u) && (both & 512u), "DLSS After: flags 32 and 512 while the repair and the light injection run");
  const uint32_t alone = flagsFor(Decide(Cfg(1, 0)), false);
  Check((alone & 32u) && !(alone & 512u),
        "DLSS After: lights off with the repair on -> the clamp stays gated (32), the emitters are repaired (no 512)");
  const uint32_t part = flagsFor(Decide(Cfg(1, 0, 25)), false);
  Check((part & 32u) && !(part & 512u), "DLSS After: the injection without the lights (Particles=25) -> 32 without 512");
  const uint32_t dead = flagsFor(Decide(Cfg(1, 1), false, true), true);
  Check((dead & 32u) && !(dead & 512u), "DLSS After: after an injection fault the clamp stays gated, the emitters are repaired");
  RepairConfig noMask = Cfg(1, 1);
  noMask.lightMask = false;
  Check(!(flagsFor(Decide(noMask), false) & (32u | 512u)), "DLSS After: EdgeRepairLightMask=0 -> no emitter mask: ungated clamp");
  Check(!(flagsFor(Decide(Cfg(1, 1)), false, false) & 32u), "DLSS After: no DLSS evaluation yet (masks idle) -> no flag 32");
  // B2: the flags do not depend on a mask being found this frame (After binds none: the age pass reads 0, no emitter).
  Check(drep::AfterFlags(true, 1, drep::AfterMaskExpected(true, true), false, false) == (1u | 32u),
        "DLSS After: a frame whose mask was missed keeps flag 32 (gated by the emitter ages, not ungated)");
  bool table = true;
  for (int m = 0; m < 8; ++m) {
    const bool lightOn = m & 1, injOn = m & 2, injDead = m & 4;
    table = table && drep::AfterEmittersInjected(lightOn, injOn, injDead) == (lightOn && injOn && !injDead);
    table = table && drep::AfterMaskExpected(m & 1, m & 2) == ((m & 3) == 3);
    table = table && !(drep::AfterFlags(true, 1, false, lightOn, false) & 512u);  // 512 never without the mask
  }
  Check(table, "DLSS After: 512 only with the lights on, the injection on, no injection fault and the mask expected");
  Check(drep::AfterFlags(true, 1, false, false, false) == 1u && drep::AfterFlags(false, 2, false, false, false) == 2u &&
            drep::AfterFlags(false, 3, false, false, true) == (4u | 8u) &&
            drep::AfterFlags(true, 1, true, true, true) == (1u | 32u | 512u | 8u),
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

// C2 (2026-12-01): alpha-effect draws classified by their pipeline shape (dmask::ClassifyAlphaDraw), shapes from DCS
// 2.9.32's ParticleSystem2 / model sources.
void AlphaClassCheck() {
  using namespace ::dmask;
  auto sig = [](int kind, bool gs, bool hs, bool il, int topo, uint32_t stride, bool t0s = false) {
    AlphaDrawSig s;
    s.kind = kind, s.gs = gs, s.hs = hs, s.inputLayout = il, s.topology = topo, s.stride0 = stride, s.vsT0Structured = t0s;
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
  Check(ClassifyAlphaDraw(sig(2, true, false, false, kTopoPointList, 0)) == kFxAttached &&
            ClassifyAlphaDraw(sig(2, true, false, true, kTopoPointList, 0)) == kFxAttached,
        "DLSS alpha class: overwing vapour (premultiplied, GS, no HS, points, no vertex buffer) -> attached");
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

// FindLightMask's freshness: this frame's mask only (frame id), 100 ms as the stopped-counter guard.
void MaskFreshCheck() {
  const int64_t f = 10000000;
  Check(::dmask::MaskFresh(7, 7, 1000, 1000 + f / 100, f), "DLSS masks: cleared this frame, 10 ms ago -> used");
  Check(!::dmask::MaskFresh(6, 7, 1000, 1000 + f / 100, f), "DLSS masks: last frame's mask (10 ms old) -> not used");
  Check(!::dmask::MaskFresh(7, 7, 1000, 1000 + f / 5, f), "DLSS masks: this frame's id but 200 ms old (counter stopped) -> not used");
  Check(!::dmask::MaskFresh(7, 7, 0, 1000, f) && !::dmask::MaskFresh(~0ull, 0, 1000, 1000, f),
        "DLSS masks: never cleared -> not used");
  // B4: which view's mask (dmask::PickLightMask).
  int srvA = 0, colA = 0, colB = 0;
  auto mk = [&](const void* color, uint32_t vx, int64_t qpc, uint64_t frame = 7) {
    ::dmask::LightMask m;
    m.color = color, m.srv = &srvA, m.qpc = qpc, m.frame = frame, m.w = 2000, m.h = 1000, m.vx = vx, m.vy = 0;
    return m;
  };
  const int64_t now = 1000 + f / 100;
  {
    const ::dmask::LightMask l[4] = {mk(&colA, 0, 1000), mk(&colA, 0, 1500), mk(&colA, 1000, 1200), mk(&colB, 0, 1900)};
    Check(::dmask::PickLightMask(l, 4, &colA, 0, 0, 1000, 1000, 7, now, f) == 1,
          "DLSS masks B4: two views at the same origin of one target -> the mask cleared last");
    const ::dmask::LightMask r[2] = {mk(&colA, 0, 1500), mk(&colA, 0, 1000)};
    Check(::dmask::PickLightMask(r, 2, &colA, 0, 0, 1000, 1000, 7, now, f) == 0,
          "DLSS masks B4: the tie is decided by the clear time, not the slot order");
    Check(::dmask::PickLightMask(l, 4, &colA, 1000, 0, 1000, 1000, 7, now, f) == 2,
          "DLSS masks: two views side by side in one target -> the nearest viewport origin");
    Check(::dmask::PickLightMask(l, 4, &colB, 0, 0, 1000, 1000, 7, now, f) == 3 &&
              ::dmask::PickLightMask(l, 4, &colB, 0, 0, 1000, 1000, 8, now, f) == -1 &&
              ::dmask::PickLightMask(l, 4, &colB, 1500, 0, 1000, 1000, 7, now, f) == -1,
          "DLSS masks: by the colour target; another frame's mask or one too small for the subrect -> none");
  }
}

// The injection shader on WARP (C2-C4 selection) and the emitter mask's PS: both compile; the pick on synthetic scenes.
namespace injwarp {
constexpr UINT kW = 64, kH = 16;
struct Scene {
  std::vector<float> z, mv, light, part, glass, col;
  Scene() : z(kW * kH, 1e-4f), mv(kW * kH * 2), light(kW * kH * 2, 0.f), part(kW * kH * 2, 1.f), glass(kW * kH, 1.f), col(kW * kH * 4, 0.1f) {
    for (UINT i = 0; i < kW * kH; ++i) mv[2 * i] = 0.5f, mv[2 * i + 1] = 0.f;  // camera-only background motion
  }
  UINT I(UINT x, UINT y) const { return y * kW + x; }
  void Obj(UINT x, UINT y, float zz, float mx, float my) { z[I(x, y)] = zz, mv[2 * I(x, y)] = mx, mv[2 * I(x, y) + 1] = my; }
};
template <class T>
void Rel(T*& p) {
  if (p) p->Release(), p = nullptr;
}
ID3D11ShaderResourceView* Tex(ID3D11Device* d, DXGI_FORMAT fmt, const float* data, UINT comps) {
  D3D11_TEXTURE2D_DESC td{};
  td.Width = kW, td.Height = kH, td.MipLevels = 1, td.ArraySize = 1, td.Format = fmt, td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_DEFAULT, td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA sd{data, kW * comps * 4, 0};
  ID3D11Texture2D* t = nullptr;
  ID3D11ShaderResourceView* v = nullptr;
  if (SUCCEEDED(d->CreateTexture2D(&td, &sd, &t))) d->CreateShaderResourceView(t, nullptr, &v);
  Rel(t);
  return v;
}
struct Rig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11ComputeShader* cs = nullptr;
  ID3D11Buffer* cb = nullptr;
  ID3D11Texture2D *out = nullptr, *rb = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  ~Rig() { Rel(uav), Rel(rb), Rel(out), Rel(cb), Rel(cs), Rel(ctx), Rel(dev); }
};
// d3dcompiler_47 from System32, as the module loads it (the test binary does not link it).
bool Compile(const char* src, size_t n, const char* target, ID3DBlob** code) {
  using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT,
                                     UINT, ID3DBlob**, ID3DBlob**);
  wchar_t sys[MAX_PATH];
  const UINT len = GetSystemDirectoryW(sys, MAX_PATH);
  HMODULE m = len && len < MAX_PATH ? LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str()) : nullptr;
  auto compile = m ? reinterpret_cast<CompileFn>(GetProcAddress(m, "D3DCompile")) : nullptr;
  if (!compile) return false;
  ID3DBlob* err = nullptr;
  const HRESULT hr = compile(src, n, "inj", nullptr, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code, &err);
  if (FAILED(hr) && err) printf("    %.*s\n", static_cast<int>(err->GetBufferSize()), static_cast<const char*>(err->GetBufferPointer()));
  Rel(err);
  return SUCCEEDED(hr);
}
bool Make(Rig& r) {
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &r.dev, nullptr, &r.ctx)))
    return false;
  ID3DBlob* code = nullptr;
  if (!Compile(drep::kInjectShader, sizeof(drep::kInjectShader) - 1, "cs_5_0", &code)) return false;
  const bool ok = SUCCEEDED(r.dev->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &r.cs));
  Rel(code);
  if (!ok) return false;
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = sizeof(drep::Params), bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  D3D11_TEXTURE2D_DESC td{};
  td.Width = kW, td.Height = kH, td.MipLevels = 1, td.ArraySize = 1, td.Format = DXGI_FORMAT_R32G32_FLOAT, td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_DEFAULT, td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  if (FAILED(r.dev->CreateBuffer(&bd, nullptr, &r.cb)) || FAILED(r.dev->CreateTexture2D(&td, nullptr, &r.out)) ||
      FAILED(r.dev->CreateUnorderedAccessView(r.out, nullptr, &r.uav)))
    return false;
  td.Usage = D3D11_USAGE_STAGING, td.BindFlags = 0, td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  return SUCCEEDED(r.dev->CreateTexture2D(&td, nullptr, &r.rb));
}
// The injected motion of the scene (flags as Before sets them with every mask), out[2 * (y * kW + x)].
std::vector<float> Run(Rig& r, const Scene& sc) {
  drep::Params p{};
  p.size[0] = kW, p.size[1] = kH;
  p.flags = drep::InjectFlags(false, true, true, true, true);
  p.zRatio = 1.5f, p.injRatio = 3.f, p.reach = 64, p.partThr = 25, p.glassThr = 10;
  r.ctx->UpdateSubresource(r.cb, 0, nullptr, &p, 0, 0);
  ID3D11ShaderResourceView* s[6] = {Tex(r.dev, DXGI_FORMAT_R32G32B32A32_FLOAT, sc.col.data(), 4),
                                    Tex(r.dev, DXGI_FORMAT_R32_FLOAT, sc.z.data(), 1),
                                    Tex(r.dev, DXGI_FORMAT_R32G32_FLOAT, sc.mv.data(), 2),
                                    Tex(r.dev, DXGI_FORMAT_R32G32_FLOAT, sc.light.data(), 2),
                                    Tex(r.dev, DXGI_FORMAT_R32G32_FLOAT, sc.part.data(), 2),
                                    Tex(r.dev, DXGI_FORMAT_R32_FLOAT, sc.glass.data(), 1)};
  r.ctx->CSSetShader(r.cs, nullptr, 0);
  r.ctx->CSSetConstantBuffers(0, 1, &r.cb);
  r.ctx->CSSetShaderResources(0, 6, s);
  r.ctx->CSSetUnorderedAccessViews(0, 1, &r.uav, nullptr);
  r.ctx->Dispatch((kW + 7) / 8, (kH + 7) / 8, 1);
  ID3D11ShaderResourceView* none[6] = {};
  r.ctx->CSSetShaderResources(0, 6, none);
  for (auto*& v : s) Rel(v);
  r.ctx->CopyResource(r.rb, r.out);
  std::vector<float> o(kW * kH * 2, -999.f);
  D3D11_MAPPED_SUBRESOURCE m{};
  if (SUCCEEDED(r.ctx->Map(r.rb, 0, D3D11_MAP_READ, 0, &m))) {
    for (UINT y = 0; y < kH; ++y) memcpy(&o[y * kW * 2], static_cast<const uint8_t*>(m.pData) + y * m.RowPitch, kW * 8);
    r.ctx->Unmap(r.rb, 0);
  }
  return o;
}
bool Is(const std::vector<float>& o, UINT x, UINT y, float mx, float my) {
  const float* v = &o[2 * (y * kW + x)];
  return std::fabs(v[0] - mx) < 1e-4f && std::fabs(v[1] - my) < 1e-4f;
}
}  // namespace injwarp

void InjectWarp() {
  using namespace injwarp;
  {
    ID3DBlob* code = nullptr;
    Check(Compile(::dmask::kLmPsSrc, sizeof(::dmask::kLmPsSrc) - 1, "ps_5_0", &code),
          "DLSS masks: the emitter mask's PS compiles from HLSL (ps_5_0)");
    Rel(code);
  }
  Rig r;
  if (!Make(r)) {
    Check(false, "DLSS injection: the injection shader compiles (cs_5_0) and runs on WARP");
    return;
  }
  const UINT y = 8;
  {  // C4: a light at 100 m-ish (z 0.01); a canopy strut at r 1 (z 0.5), its aircraft at r 4 (z 0.0105).
    Scene sc;
    const UINT p = 20;
    sc.col[4 * sc.I(p, y)] = sc.col[4 * sc.I(p, y) + 1] = sc.col[4 * sc.I(p, y) + 2] = 10.f;
    sc.light[2 * sc.I(p, y)] = 1.f, sc.light[2 * sc.I(p, y) + 1] = 0.01f;
    sc.Obj(p + 1, y, 0.5f, 9.f, 9.f);
    sc.Obj(p + 4, y, 0.0105f, 3.f, 1.f);
    std::vector<float> o = Run(r, sc);
    Check(Is(o, p, y, 3.f, 1.f), "DLSS injection C4: the light takes its aircraft's motion (depth closest), not the nearer strut's");
    Check(Is(o, 40, y, 0.5f, 0.f), "DLSS injection: a background texel keeps DCS's motion");
    sc.light[2 * sc.I(p, y) + 1] = 0.f;  // no emitter depth: the first nearer texel, as before
    o = Run(r, sc);
    Check(Is(o, p, y, 9.f, 9.f), "DLSS injection C4: without the emitter's depth the first nearer texel (as before)");
    sc.light[2 * sc.I(p, y) + 1] = 0.01f;  // only the strut near: 50x the light's depth, refused
    sc.Obj(p + 4, y, 1e-4f, 0.5f, 0.f);
    o = Run(r, sc);
    Check(Is(o, p, y, 0.5f, 0.f), "DLSS injection C4: a nearer texel far from the light's depth (strut, 50x) is not its object");
  }
  {  // C2: vapour over the sky, its aircraft 16 px along the mask.
    Scene sc;
    const UINT p = 20;
    for (UINT x = p; x < p + 16; ++x) sc.part[2 * sc.I(x, y)] = 0.5f;  // attached, 50 % opaque
    sc.Obj(p + 16, y, 0.01f, 3.f, 1.f);
    std::vector<float> o = Run(r, sc);
    Check(Is(o, p, y, 3.f, 1.f), "DLSS injection C2: an attached effect reaches its aircraft 16 px along the mask");
    for (UINT x = p; x < p + 16; ++x) sc.part[2 * sc.I(x, y)] = 1.f, sc.part[2 * sc.I(x, y) + 1] = 0.5f;  // unknown kind
    o = Run(r, sc);
    Check(Is(o, p, y, 0.5f, 0.f) && Is(o, p + 12, y, 3.f, 1.f),
          "DLSS injection C2: an effect of an unknown kind reaches 8 px only (keeps DCS's motion 16 px away, takes it 4 px away)");
    for (UINT x = p; x < p + 16; ++x) sc.part[2 * sc.I(x, y) + 1] = 1.f;  // a world effect: not in the mask
    o = Run(r, sc);
    Check(Is(o, p + 12, y, 0.5f, 0.f), "DLSS injection C2: a world-anchored effect (not replayed) keeps DCS's motion");
  }
  {  // C3: the canopy frame at x <= 17 (z 0.5, not glass); glass from x 18 on; a formation aircraft through it at x 21.
    Scene sc;
    for (UINT yy = 0; yy < kH; ++yy)
      for (UINT x = 0; x < kW; ++x) {
        if (x <= 17) sc.Obj(x, yy, 0.5f, 9.f, 9.f);
        else sc.glass[sc.I(x, yy)] = 0.5f;
      }
    sc.Obj(21, y, 0.01f, 3.f, 1.f);
    std::vector<float> o = Run(r, sc);
    Check(Is(o, 19, y, 9.f, 9.f), "DLSS injection C3: a glass edge takes the frame's motion, not the aircraft seen through the glass");
    for (UINT yy = 0; yy < kH; ++yy)
      for (UINT x = 0; x <= 17; ++x) sc.Obj(x, yy, 1e-4f, 0.5f, 0.f);  // no frame near: the world through the glass only
    o = Run(r, sc);
    Check(Is(o, 19, y, 0.5f, 0.f), "DLSS injection C3: a glass edge with only world behind the glass keeps DCS's motion");
  }
}

void Run() {
  printf("-- DLSS parts: repair / injection independence (pure decisions) --\n");
  Decisions();
  KillSwitchKeepsLmCfg();
  AfterFlag32();
  InjectFlagsCheck();
  ReleaseOrder();
  AlphaClassCheck();
  MaskFreshCheck();
  InjectWarp();
}

}  // namespace dlsspartstest
