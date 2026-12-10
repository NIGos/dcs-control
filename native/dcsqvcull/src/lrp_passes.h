// Left + right periphery in one pass (lever "lrp", artifacts\audit-2026-12-09\lr-periphery\PLAN.md), stream S6: pass
// coverage. Which of DCS's passes draw the left and the right periphery paired, where each pass begins and ends, which
// role a pass plays in a frame (the left periphery's pass draws the pair, the right periphery's same pass receives the
// right eye's slice), the lever's ini keys, and what each pass is worth.
//
// Pass identity (no new hook; S9 feeds it from the existing ones):
//  - the pass name: the render graph's pass object, name at +0x10 (length at +8), read by fixation_depth.h's
//    PassName / PassIs at every BaseRenderingPass::execute boundary (pass_timing.h g_depthBoundary, nested passes too);
//  - the HMD view: fixation_depth.h's s.hmdOrd (0 left periphery, 1 right periphery, 2 / 3 focus; by the CopyToHMDPass
//    ordinal, four HMD views in the last frame). Overlay passes (OverlayHDRPass R89, OverlayLDRPass, GUIPass) are
//    after DLSS and per HMD view: never paired (below);
//  - the collection's shading model for a GBufferPass: gb_rec.h's collection identity (SM_GBUFFER_PBR 0, _DECAL 3,
//    _PBR_COCKPIT 4; DCS 2.9.32 tags every world execution 0 and every cockpit execution 600, the shading model is
//    still read from the collection descriptor). -1 = not known: the pass is drawn stock.
//
// Groups (bit g of [Views] LrPairPasses; draws per frame over all four views, median of 8 census tables 2026-11/12:
// geometry-2026-12-02 inst_census_11/21/41/51, gpu-review gap a_f2/b_towns/c_f1, w1 s1a_ramp):
//   0 kGbWorld    GBufferPass, SM 0 (models + the terrain object: patches, forests, buildings)  ~62 % of all draws
//   1 kGbDecal    GBufferPass, SM 3 (G-buffer decals)                                            (inside the 62 %)
//   2 kGbCockpit  GBufferPass, SM 4 (the cockpit's opaque G-buffer)                              (inside the 62 %)
//   3 kForward    TransparentPass, TransparentDecalPass, SeparateTransparentPass                 ~5 % (2-12 %)
//   4 kCkForward  TransparentCockpitPass                                                          ~0.2 % (0-0.9 %)
//   5 kFlatShadow SimpleFlatShadowPass (per view, R8 + its own depth: S2's binding list)          ~7.6 %
//   6 kWater      RiversPass, WaterSeaPass                                                        ~2.3 %
//   7 kDepthX     DepthPass, HotAirPass, LightMapPass, SSSPass                                    ~0.2 %
//   8 kParticles  draw class, not a pass: ParticleSystem2 draws in the forward passes (GS bound)  4-14 draws/frame
//   9 kGrass      draw class, not a pass: grass2 tessellated draw in GBufferPass (HS/DS bound)   1 draw per view
//  never: CascadeShadowPass* / TerrainShadowPass / ComposedShadowBlurPass (shared by the eyes, not per view), the
//  HeightMap / Atmosphere / Sky / Lights prepasses, WaterWaveMaskPass (one target for all four views: S2
//  kWhySameResource), every screen-space and post pass (lighting, SSAO, SSLR, DLSS, tone map, overlays, HMD copy).
//
// Decisions (with the evidence):
//  - Particles and grass are never paired: their draws bind a geometry shader (ParticleSystem2: every GS created before
//    this module loads, dlss_masks.h 2026-11-18 census 24 of 24 "early": no bytecode to clone) or hull / domain
//    shaders (grass2's tessellation, LERXVortex & co.), which SPS with a VS-only clone cannot take (S8 kSkState); the
//    grass is also culled per view on the GPU (grass2 grassPrepareCullDataTech, once per view inside GBufferPass,
//    shader_fast.h), so a pair would need a union cull. Draw share: under 0.2 % (census: 4 HS draws, 4-14 GS draws).
//  - Deferred-context passes (gb_rec.h's G-buffer recorder; shipped ON, scope 0x10055: every view's SM 0 execution +
//    the cockpit executions, 2026-12-09 lrp flight: 99.8 % of the G-buffer model items come from its lists) are LEFT
//    STOCK, per eye, never executed under SPS and never inside a paired pass:
//      * a recorded list binds DCS's own targets of one eye (its frame buffer is baked in): inside a paired pass it
//        writes past the pair's arrays and the copy-out overwrites it (test: lrp_passes_test "list inside the pair");
//        bracketing it (copy-out, list, copy-in per segment) is exact but costs 2 x (targets + 1) copies per segment
//        per eye (S2: about 3.7 us GPU each; G-buffer 7 targets, up to 12 segments: about 0.6 ms GPU per eye);
//      * replaying the paired execution on the immediate context instead (DCS draws its items again) loses the
//        recorder's own gain: the rt pays DCS's per-item cost (about 0.5 us; recorder +22-24 % FPS over 7.5 k items)
//        for the left periphery's ~2.5 k items, about +1.3 ms, to save the right view's list replay (0.10 ms measured:
//        replay+execute 0.62 -> 0.52 ms/frame with the right view's items culled, 7450 -> 5530 items/frame);
//    so a group whose periphery executions the recorder covers is refused (kWhyRecorded) while the recorder is on.
//  - The terrain stays per eye with DCS's own inputs (rule of 2026-12-10: the terrain visitor edterrainGraphics41
//    +0x6eae0, its range +0x6e050..+0x72f7f, the decoder +0x61050 and the zone check +0x6ef35 are never patched,
//    hooked, timed, cached, skipped or fed different inputs). The terrain is one item of the SM 0 collection
//    (TerrainParser::TerrainObject -> edtg41::TerrainRenderable::render), so no group that draws an SM 0 collection
//    pairs (kWhyTerrain: kGbWorld, kFlatShadow, kWater, kDepthX), and S5 refuses SM 0 in its models. There is no
//    terrain mode: [Views] LrPairTerrain is read only to say it is refused.
//  - Eye order (kWhyEyeOrder, 2026-12-10). DCS runs each view's whole pipeline before the next (R120b 1.1: periphery
//    L, periphery R, focus L, focus R; per view: SkyPass, DSV clears, G-buffer cockpit, main, decal, depth resolve,
//    water, shadows, lighting, TransparentDecalPass, transparents, ...). A pass that draws onto what the same eye's
//    earlier passes of this frame wrote (blends into its G-buffer or lit target, tests against its depth / stencil)
//    cannot draw the right eye's slice while the left pass runs: the right eye's earlier passes have not run yet, and
//    their output of the previous frame is another image. G-buffer decals (after SM 0), water (after SM 0), the depth
//    extras (after the G-buffer), the forward passes (after GBufferLightingPass, on its target and the G-buffer depth)
//    and the cockpit forward pass are such passes. Only a view's first geometry pass (on targets DCS just cleared,
//    which S2's ClearPair can mirror) is free of it: the cockpit G-buffer pass (SM 4).
//  - Right rows (kWhyRightRows, 2026-12-10). A paired draw needs the RIGHT view's per-view constants of this frame
//    (S1's b13 and S7's PS b13 are built from them; the stock draws of refused shaders need them too) while the LEFT
//    pass runs. DCS uploads them inside the right view's own passes (cPerView b7 by ContextBase::updateBuffers with
//    UpdateSubresource, cockpit_ipd.h; the TerrainContext b11 as the first event of the pass; b5 / b10 likewise),
//    after the left pass. No exact earlier source is known: predicting them (head pose, IPD, DLSS jitter) is not byte
//    exact, and the previous frame's are another pose. Until one is found and proven byte-equal to DCS's upload in a
//    live capture (and the plan then verifies it every frame), kRightRowsEarly is false and every group is refused.
//  - A collection paired (S5 g_pairModels bit m: the right view's collection of shading model m nulled) is paired in
//    EVERY group that draws it, or not at all (kCoupling): a group left stock would draw the right eye's share of a
//    nulled collection with nothing.
//
// What the ceiling's -1.44 ms (lrp 20261209-1307, mode 2 vs 0) is made of, render thread, from the two WPR captures
// of that flight (one per state, 21 k samples each, ms/frame = share x running ms/s / fps; +-0.04 ms sampling):
//   edterrainGraphics41 (terrain patches, forests, buildings in G-buffer, flat shadows, water)  -0.75 ms  52 %
//   NGModel (model draws DCS issues itself: forward, decal G-buffer, cockpit forward, residual)  -0.46 ms  32 %
//   SceneAggregator::collectRenderablesAggregated (collect)                                     -0.10 ms   7 %
//   recorder list replay + execute (dcsqvcull status line, same flight)                         -0.10 ms   7 %
// Per group (draw-weighted inside each module line; estimates, GroupInfo::ceilingMs): kGbWorld 0.72 (terrain 0.55 +
// the recorded models' list replay 0.10 + 0.07 of the collect), kFlatShadow 0.16, kWater 0.04, kForward 0.33,
// kGbDecal 0.10, kCkForward 0.03, kDepthX 0.03 (the last four = the NGModel line + 0.03 of the collect); sum 1.41.
// Pairable under the rules above: none. The NGModel groups (about 0.49 ms of the ceiling) all draw onto the eye's own
// earlier passes (kWhyEyeOrder) except the cockpit G-buffer, whose share of the ceiling is about 0 (mode 1 = 102 % of
// mode 2) and which the shipped recorder records; and every group needs the right view's constants early
// (kWhyRightRows).
//
// Roles in a frame (Tracker, render thread): DCS renders periphery L's passes, then periphery R's, then the focus
// views. A pass of an enabled group in view 0 is kPairDraw (the pair is drawn into S2's arrays, slice 0 = L, slice 1
// = R); the k-th pass of the same group in view 1 is kPairDeliver (DCS has cleared the right eye's targets: S2's
// CopyOut of slice 1 goes here, then DCS's own remaining draws of that pass, stock). A view-1 pass whose view-0
// partner was not completed paired is kOrphan: its nulled collections' content is missing for that frame; S9 must
// latch the lever (lrpguard Latch) and count it, never let it pass silently. Everything else is kStock.
//
// Keys (the lever's own; [Views] LrPeriphery stays the step-0 ceiling key, untouched): read by ReadKeys into
// Config::lrPair (config.inc / config_load.inc), live. All off by default.
//   [Views] LrPair=0|1            the pairing on (lrpguard::FrameIn::keyOn)
//   [Views] LrPairPasses=<mask>   groups that draw paired (bits 0-7 above; 8, 9 accepted and refused: kWhyNever)
//   [Views] LrPairModels=<mask>   shading models S5 may pair (lrpcull::g_pairModels; default 0x1, bits 0-31; SM 0
//                                 is never handed to S5: the terrain's collections)
//   [Views] LrPairTerrain=0|1     no mode: read only to log that it is refused (the terrain stays per eye)
//
// Header only, C++17, windows.h only: config.inc includes it. No hook, no device object, no NVAPI call.
#pragma once

#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <atomic>

namespace lrpp {

// The right view's per-view constants (b5, b7, b10, b11) of this frame exist before the left periphery's passes run
// (see "Right rows" above). False: no exact early source is known; every group is refused (kWhyRightRows).
constexpr bool kRightRowsEarly = false;

enum Group : int {
  kGbWorld = 0,
  kGbDecal,
  kGbCockpit,
  kForward,
  kCkForward,
  kFlatShadow,
  kWater,
  kDepthX,
  kParticles,
  kGrass,
  kGroupCount
};
constexpr uint32_t kAllGroups = (1u << kGroupCount) - 1;
constexpr uint32_t kPassGroups = (1u << kParticles) - 1;  // bits 0-7: groups that are passes

inline const char* GroupName(int g) {
  static const char* const n[kGroupCount] = {"gbuffer",  "gbuffer decal", "gbuffer cockpit", "forward",
                                             "cockpit forward", "flat shadow", "water", "depth extras",
                                             "particles", "grass"};
  return g >= 0 && g < kGroupCount ? n[g] : "?";
}
inline const char* GroupKey(int g) {  // short, for status lines
  static const char* const n[kGroupCount] = {"gb", "gbd", "gbc", "fwd", "ckf", "flat", "wat", "dx", "ptc", "grs"};
  return g >= 0 && g < kGroupCount ? n[g] : "?";
}

// Why a group or a pass is not paired.
enum Why : int {
  kWhyOk = 0,
  kWhyKeyOff,      // [Views] LrPair=0 or the group's bit not in LrPairPasses
  kWhyNever,       // not a per-eye world pass, or a draw class SPS cannot take (GS / HS / DS)
  kWhyRecorded,    // the G-buffer recorder covers this group's periphery executions (deferred contexts: stock)
  kWhyTerrain,     // draws the SM 0 collection (the terrain object): the terrain stays per eye with DCS's inputs
  kWhyCoupling,    // a collection it draws is not paired in every group that draws it (or the other way round)
  kWhyModels,      // none of its collections' shading models is in LrPairModels
  kWhyIdentity,    // pass of the group with an unknown shading model / HMD view / view count
  kWhyGuard,       // the guard (lrp_guard.h) is not engaged this frame
  kWhyNested,      // a paired pass inside another open paired pass
  kWhyOrder,       // the right view's pass came without a completed left partner (kOrphan)
  kWhyList,        // a command list executed inside an open paired pass
  kWhyFailed,      // S9 ended the left pass's pair with a failure
  kWhyCollect,     // S5 did not pair this frame's collect (refused, or off): the right view keeps its own content
  kWhyEyeOrder,    // draws onto the eye's own earlier passes of this frame: the right eye's have not run yet
  kWhyRightRows,   // the right view's per-view constants are uploaded after the left pass (no exact early source)
  kWhyCount
};
inline const char* WhyText(int w) {
  static const char* const k[kWhyCount] = {"ok",
                                           "key off",
                                           "never paired (not a per-eye world pass, or GS / HS / DS)",
                                           "recorded on deferred contexts (G-buffer recorder)",
                                           "draws the terrain's collection (SM 0): the terrain stays per eye",
                                           "a collection it draws is not paired in every pass that draws it",
                                           "no shading model of it in LrPairModels",
                                           "identity unknown (shading model, view or view count)",
                                           "guard off this frame",
                                           "nested inside another paired pass",
                                           "right view's pass without a completed left partner",
                                           "command list inside the open pair",
                                           "the left pass's pair failed",
                                           "the collect was not paired this frame (S5)",
                                           "draws onto the eye's own earlier passes (the right eye's run after the left pass)",
                                           "the right view's constants are uploaded after the left pass (no early source)"};
  return w >= 0 && w < kWhyCount ? k[w] : "?";
}

// ---------------------------------------------------------------------------------------------------------------------
// Static facts per group
// ---------------------------------------------------------------------------------------------------------------------
struct GroupInfo {
  bool pairable;        // false: never (kWhyNever), whatever the keys
  bool needsTerrain;    // draws the SM 0 collection (the terrain object's): refused, the terrain stays per eye
  bool ownEarlier;      // draws onto the eye's own earlier passes of this frame (kWhyEyeOrder)
  uint32_t models;      // shading models of the collections it draws (bit m = SM m), [V] / [I] below
  // Census and ceiling estimates (see the header comment): draws per frame over 4 views (median of the 8 tables),
  // and the estimated share of the ceiling's -1.44 ms render-thread gain (ms) this group's pairing could reach.
  double drawsPf;
  double ceilingMs;
};
// Shading models: G-buffer 0 / 3 / 4 [V gb_rec.h, SceneRenderer 0x39020]; the forward passes draw the
// transparent collections, SM 9 / 10 (the cockpit's under viewport tag 600: views.inc TvPatch) [I: the world's
// forward collections by analogy; S9's first live census confirms]; flat shadows and water draw the terrain object's
// instancers and the rivers (the SM 0 collection's terrain item) [I: census vs hashes = the G-buffer instancer
// shaders' family, DrawIndexedInstancedIndirect]; the depth extras: SM 0 [I].
constexpr uint32_t kSm0 = 1u << 0, kSm3 = 1u << 3, kSm4 = 1u << 4, kSm9 = 1u << 9, kSm10 = 1u << 10;
inline const GroupInfo& Info(int g) {
  static const GroupInfo k[kGroupCount] = {
      {true, true, false, kSm0, 7600.0 * 0.80, 0.72},  // kGbWorld: terrain 0.55 + recorded models 0.10 + collect 0.07
                                                       // (F1: after the cockpit pass's depth / stencil as well)
      {true, false, true, kSm3, 7600.0 * 0.10, 0.10},  // kGbDecal (share of the NGModel line, draw-weighted): after SM 0
      {true, false, false, kSm4, 7600.0 * 0.10, 0.00}, // kGbCockpit: the view's first geometry pass; mode 1 = 102 % of 2
      {true, false, true, kSm9 | kSm10, 440.0, 0.33},  // kForward (TransparentPass ~185-1770 + TransparentDecalPass ~255)
      {true, false, true, kSm9 | kSm10, 20.0, 0.03},   // kCkForward
      {true, true, false, kSm0, 930.0, 0.16},          // kFlatShadow
      {true, true, true, kSm0, 280.0, 0.04},           // kWater: into the G-buffer after SM 0
      {true, true, true, kSm0, 22.0, 0.03},            // kDepthX: after the G-buffer
      {false, false, true, kSm9 | kSm10, 8.0, 0.00},   // kParticles: GS / HS / DS
      {false, false, false, kSm0, 4.0, 0.00},          // kGrass: HS / DS + per-view GPU cull
  };
  static const GroupInfo none = {false, false, false, 0, 0, 0};
  return g >= 0 && g < kGroupCount ? k[g] : none;
}

// ---------------------------------------------------------------------------------------------------------------------
// Pass identity
// ---------------------------------------------------------------------------------------------------------------------
// The group of a pass by its name and (for GBufferPass) its collection's shading model. Returns -1 when the pass is
// never paired; *why says kWhyNever (not a per-eye world pass) or kWhyIdentity (a GBufferPass of unknown / other model).
inline int Classify(const char* name, int shadingModel, int* why = nullptr) {
  int w = kWhyNever, g = -1;
  if (name && name[0]) {
    if (strcmp(name, "GBufferPass") == 0) {
      g = shadingModel == 0 ? kGbWorld : shadingModel == 3 ? kGbDecal : shadingModel == 4 ? kGbCockpit : -1;
      if (g < 0) w = kWhyIdentity;
    } else if (strcmp(name, "TransparentPass") == 0 || strcmp(name, "TransparentDecalPass") == 0 ||
               strcmp(name, "SeparateTransparentPass") == 0) {
      g = kForward;
    } else if (strcmp(name, "TransparentCockpitPass") == 0) {
      g = kCkForward;
    } else if (strcmp(name, "SimpleFlatShadowPass") == 0) {
      g = kFlatShadow;
    } else if (strcmp(name, "RiversPass") == 0 || strcmp(name, "WaterSeaPass") == 0) {
      g = kWater;
    } else if (strcmp(name, "DepthPass") == 0 || strcmp(name, "HotAirPass") == 0 || strcmp(name, "LightMapPass") == 0 ||
               strcmp(name, "SSSPass") == 0) {
      g = kDepthX;
    }
  }
  if (why) *why = g >= 0 ? kWhyOk : w;
  return g;
}

// The draw classes inside a paired pass that stay stock (S9 per draw; lrpguard kSkState): a bound GS, HS or DS.
inline int DrawClass(bool gs, bool hs, bool ds) { return (hs || ds) ? kGrass : gs ? kParticles : -1; }

// gb_rec.h's scope ([Model] GBufferRecorderScope bits 0-15: non-cockpit G-buffer executions by ordinal; with the
// four Quad Views views each view has two, SM 0 at 2v and SM 3 at 2v + 1 [I: scope 0x55 = 4 SM 0 executions, and the
// 2026-12-09 flight's "8 executions recorded" with the cockpit = 4 + 4; highest ordinal 7]). Groups whose periphery
// executions (views 0 and 1) it records.
inline uint32_t RecordedGroups(bool recorderOn, uint32_t scope, bool cockpit) {
  if (!recorderOn) return 0;
  uint32_t m = 0;
  if (scope & 0x5u) m |= 1u << kGbWorld;   // ordinals 0, 2: views 0, 1 SM 0
  if (scope & 0xau) m |= 1u << kGbDecal;   // ordinals 1, 3
  if (cockpit && (scope & 0x5u)) m |= 1u << kGbCockpit;  // the scoped views' cockpit executions
  return m;
}

// ---------------------------------------------------------------------------------------------------------------------
// Keys
// ---------------------------------------------------------------------------------------------------------------------
struct Keys {
  bool on = false;          // [Views] LrPair
  uint32_t passes = 0;      // [Views] LrPairPasses (bits 0-9)
  uint32_t models = 1;      // [Views] LrPairModels (shading models 0-31; SM 0 never paired)
  bool terrain = false;     // [Views] LrPairTerrain: read only to log its refusal (no terrain mode)
  bool operator==(const Keys& o) const {
    return on == o.on && passes == o.passes && models == o.models && terrain == o.terrain;
  }
  bool operator!=(const Keys& o) const { return !(*this == o); }
};

// "0x..." hex or decimal, masked; empty / invalid -> dflt.
inline uint32_t ParseMask(const wchar_t* s, uint32_t dflt, uint32_t mask) {
  if (!s || !s[0]) return dflt & mask;
  wchar_t* end = nullptr;
  const bool hex = s[0] == L'0' && (s[1] == L'x' || s[1] == L'X');
  const unsigned long long v = wcstoull(hex ? s + 2 : s, &end, hex ? 16 : 10);
  if (!end || end == (hex ? s + 2 : s)) return dflt & mask;
  while (*end == L' ' || *end == L'\t') ++end;
  if (*end) return dflt & mask;
  return static_cast<uint32_t>(v) & mask;
}

inline Keys ReadKeys(const wchar_t* ini) {
  Keys k;
  wchar_t b[40];
  k.on = GetPrivateProfileIntW(L"Views", L"LrPair", 0, ini) != 0;
  GetPrivateProfileStringW(L"Views", L"LrPairPasses", L"", b, 40, ini);
  k.passes = ParseMask(b, 0, kAllGroups);
  GetPrivateProfileStringW(L"Views", L"LrPairModels", L"", b, 40, ini);
  k.models = ParseMask(b, 1, 0xffffffffu);
  k.terrain = GetPrivateProfileIntW(L"Views", L"LrPairTerrain", 0, ini) != 0;
  return k;
}

// ---------------------------------------------------------------------------------------------------------------------
// The plan: which groups pair, and what S5 gets (decided where the keys / recorder state change, and read by S5's
// collect and the Tracker; the frame's plan is fixed at the collect, before any of its passes).
// ---------------------------------------------------------------------------------------------------------------------
struct Env {
  bool recorderOn = false;     // [Model] GBufferRecorder (and not disabled for the session)
  uint32_t recorderScope = 0;  // [Model] GBufferRecorderScope
  bool recorderCockpit = true; // [Model] GBufferRecorderCockpit
};

struct Plan {
  uint32_t groups = 0;        // groups that draw paired (the Tracker's kPairDraw / kPairDeliver)
  uint32_t pairModels = 0;    // S5's g_pairModels: the right view's collections of these models are nulled (never SM 0)
  bool any() const { return groups != 0; }
  int why[kGroupCount] = {};  // per group: kWhyOk when paired
};

// What a group that is refused here costs: nothing (stock). The coupling rule runs to a fixed point: a model is paired
// only if every pairable group that draws it is in the plan, and a group is in the plan only if at least one of its
// models is paired and none of its models is left unpaired while another group pairs it.
inline Plan MakePlan(const Keys& k, const Env& e) {
  Plan p;
  const uint32_t recorded = RecordedGroups(e.recorderOn, e.recorderScope, e.recorderCockpit);
  uint32_t cand = 0;
  for (int g = 0; g < kGroupCount; ++g) {
    const GroupInfo& gi = Info(g);
    int w = kWhyOk;
    if (!k.on || !(k.passes >> g & 1)) w = kWhyKeyOff;
    else if (!gi.pairable) w = kWhyNever;
    else if (gi.needsTerrain) w = kWhyTerrain;
    else if (gi.ownEarlier) w = kWhyEyeOrder;
    else if (recorded >> g & 1) w = kWhyRecorded;
    else if (!kRightRowsEarly) w = kWhyRightRows;
    else if (!(gi.models & k.models)) w = kWhyModels;
    p.why[g] = w;
    if (w == kWhyOk) cand |= 1u << g;
  }
  // Coupling: models drawn by a group outside the candidates cannot be nulled; groups drawing such a model drop out.
  // Draw classes (particles, grass) are drawn inside their host pass, once per eye when it is paired: they take part
  // in no coupling.
  uint32_t models = k.on ? k.models & ~kSm0 : 0;  // SM 0 holds the terrain object: never paired
  for (bool changed = true; changed;) {
    changed = false;
    for (int g = 0; g < kParticles; ++g) {
      const uint32_t gm = Info(g).models;
      if (!(cand >> g & 1) && (gm & models)) {  // a stock group draws these models: they stay unpaired
        models &= ~gm;
        changed = true;
      }
    }
    for (int g = 0; g < kParticles; ++g) {
      if (!(cand >> g & 1)) continue;
      const uint32_t gm = Info(g).models;
      if ((gm & ~models) != 0) {  // one of its models is not paired: it would draw the right eye's share twice / none
        cand &= ~(1u << g);
        p.why[g] = kWhyCoupling;
        changed = true;
      }
    }
  }
  // S5 nulls only models some paired group draws (a model in LrPairModels that no paired pass draws stays DCS's).
  uint32_t drawn = 0;
  for (int g = 0; g < kParticles; ++g)
    if (cand >> g & 1) drawn |= Info(g).models;
  p.groups = cand;
  p.pairModels = models & drawn;
  return p;
}

// Sum of the estimated ceiling shares of a set of groups (status line, S9's read-out of what a flight can reach).
inline double PlanCeilingMs(uint32_t groups) {
  double s = 0;
  for (int g = 0; g < kGroupCount; ++g)
    if (groups >> g & 1) s += Info(g).ceilingMs;
  return s;
}

// ---------------------------------------------------------------------------------------------------------------------
// Per-frame roles (render thread)
// ---------------------------------------------------------------------------------------------------------------------
enum Role : int {
  kStock = 0,     // draw as DCS does
  kPairDraw,      // view 0: draw both eyes (S1 clones + S2 pair views under SPS; refused draws once per eye)
  kPairDeliver,   // view 1: the right eye's slice is copied out here (after DCS's clears), then DCS's own draws
  kOrphan         // view 1 of a paired group whose left partner did not complete: content missing, latch + count
};
inline const char* RoleName(int r) {
  static const char* const n[4] = {"stock", "pair draw", "pair deliver", "orphan"};
  return r >= 0 && r < 4 ? n[r] : "?";
}

struct Decision {
  int role = kStock;
  int group = -1;
  int why = kWhyNever;  // kWhyOk for kPairDraw / kPairDeliver
  int occ = -1;         // occurrence of the group in its view this frame (left k-th pairs with right k-th)
};

constexpr int kMaxOcc = 8;     // occurrences of one group per view per frame (TransparentPass + DecalPass + ...)
constexpr int kMaxDepth = 16;  // pass nesting

struct Counters {
  uint64_t frames = 0, pairDraw[kGroupCount] = {}, delivered[kGroupCount] = {}, stock[kWhyCount] = {},
           orphans = 0, undelivered = 0, lists = 0, failed = 0;
};

class Tracker {
 public:
  // At the frame's start (before its first pass): the frame's plan (the one S5's collect used), whether S5 really
  // paired this frame's collect (lrpcull: the left view's union + the right view's null volumes were set), and the
  // guard's verdict. A frame whose collect was paired is drawn paired or its right-view passes are orphans (their
  // content was never collected): S9 sets lrpcull::g_on from the same verdict. Returns the left pairs of the PREVIOUS
  // frame that were never delivered (the right eye's slice not copied out: S9 latches the lever if non-zero).
  int BeginFrame(const Plan& plan, bool collectPaired, bool engaged, int hmdViews) {
    const int lost = Undelivered();
    c_.undelivered += static_cast<uint64_t>(lost);
    plan_ = plan;
    collectPaired_ = collectPaired && plan.groups != 0;
    engaged_ = engaged && collectPaired_ && hmdViews == 4;
    memset(occ_, 0, sizeof(occ_));
    memset(leftOk_, 0, sizeof(leftOk_));
    memset(delivered_, 0, sizeof(delivered_));
    depth_ = 0;
    open_ = -1;
    ++c_.frames;
    return lost;
  }
  bool Engaged() const { return engaged_; }
  bool CollectPaired() const { return collectPaired_; }
  const Plan& FramePlan() const { return plan_; }

  // A pass begins (any nesting depth). hmdView: fixation_depth's s.hmdOrd (-1 unknown).
  Decision OnPassBegin(const char* name, int shadingModel, int hmdView) {
    Decision d;
    int why = kWhyNever;
    const int g = Classify(name, shadingModel, &why);
    d.group = g;
    if (depth_ < kMaxDepth) stack_[depth_] = -1;
    const int myDepth = depth_++;
    if (g < 0) return Stock(d, why);
    if (!(plan_.groups >> g & 1)) return Stock(d, plan_.why[g] ? plan_.why[g] : kWhyKeyOff);
    if (!collectPaired_) return Stock(d, kWhyCollect);
    if (hmdView != 0 && hmdView != 1) return Stock(d, hmdView < 0 || hmdView > 3 ? kWhyIdentity : kWhyKeyOff);
    const int o = occ_[hmdView][g]++;
    d.occ = o;
    if (hmdView == 0) {
      // Not drawn paired (guard off after the collect, too many occurrences, nested): the right view's partner will be
      // an orphan. Counted there.
      if (!engaged_) return Stock(d, kWhyGuard);
      if (o >= kMaxOcc) return Stock(d, kWhyIdentity);
      if (open_ >= 0) return Stock(d, kWhyNested);
      d.role = kPairDraw;
      d.why = kWhyOk;
      open_ = g * kMaxOcc + o;
      openFailed_ = false;
      if (myDepth < kMaxDepth) stack_[myDepth] = open_;
      ++c_.pairDraw[g];
      return d;
    }
    if (o >= kMaxOcc || !leftOk_[g][o]) {  // the right view's pass of a paired group: its collections were nulled
      d.role = kOrphan;
      d.why = kWhyOrder;
      ++c_.orphans;
      return d;
    }
    d.role = kPairDeliver;
    d.why = kWhyOk;
    delivered_[g][o] = true;
    ++c_.delivered[g];
    return d;
  }

  // A command list is executed (ExecuteCommandList on the immediate context). Inside an open pair it spoils the pair
  // (the list writes DCS's own targets of one eye, past the arrays): the pair is failed. Returns true when it did.
  bool OnCommandList() {
    if (open_ < 0) return false;
    ++c_.lists;
    openFailed_ = true;
    return true;
  }
  // S9: the left pass's pair could not be completed (a binding refused by S2, a latch, a fault): failed.
  void FailOpenPair() {
    if (open_ >= 0) openFailed_ = true;
  }
  bool PairOpen() const { return open_ >= 0; }

  // A pass ends. Returns the role it had (kPairDraw: S9 does its pass-end work: stereo off, keep the slices).
  int OnPassEnd() {
    if (depth_ <= 0) return kStock;
    const int myDepth = --depth_;
    if (myDepth >= kMaxDepth || stack_[myDepth] < 0) return kStock;
    const int id = stack_[myDepth];
    stack_[myDepth] = -1;
    if (id != open_) return kStock;
    const int g = id / kMaxOcc, o = id % kMaxOcc;
    leftOk_[g][o] = !openFailed_;
    if (openFailed_) ++c_.failed;
    open_ = -1;
    return kPairDraw;
  }

  // Left pairs completed this frame that no right pass received yet.
  int Undelivered() const {
    int n = 0;
    for (int g = 0; g < kGroupCount; ++g)
      for (int o = 0; o < kMaxOcc; ++o)
        if (leftOk_[g][o] && !delivered_[g][o]) ++n;
    return n;
  }

  const Counters& Count() const { return c_; }

  // "lrp passes: plan gb,fwd (est 0.85 ms); frames N; paired draw/deliver per group ...; stock by reason ...".
  int StatusLine(char* buf, size_t n) const {
    if (!buf || !n) return 0;
    int w = snprintf(buf, n, "lrp passes: plan ");
    auto add = [&](const char* fmt, auto... a) {
      if (w >= 0 && static_cast<size_t>(w) < n) w += snprintf(buf + w, n - static_cast<size_t>(w), fmt, a...);
    };
    bool first = true;
    for (int g = 0; g < kGroupCount; ++g)
      if (plan_.groups >> g & 1) add("%s%s", first ? "" : ",", GroupKey(g)), first = false;
    if (first) add("none");
    add(" (est %.2f ms of the ceiling), models 0x%x; frames %llu", PlanCeilingMs(plan_.groups), plan_.pairModels,
      static_cast<unsigned long long>(c_.frames));
    for (int g = 0; g < kGroupCount; ++g)
      if (c_.pairDraw[g] || c_.delivered[g])
        add("; %s %llu/%llu", GroupKey(g), static_cast<unsigned long long>(c_.pairDraw[g]),
            static_cast<unsigned long long>(c_.delivered[g]));
    add("; orphans %llu, undelivered %llu, lists in a pair %llu, failed %llu", static_cast<unsigned long long>(c_.orphans),
        static_cast<unsigned long long>(c_.undelivered), static_cast<unsigned long long>(c_.lists),
        static_cast<unsigned long long>(c_.failed));
    add("; stock passes:");
    for (int k = 1; k < kWhyCount; ++k)
      if (c_.stock[k]) add(" %s %llu", WhyKey(k), static_cast<unsigned long long>(c_.stock[k]));
    return w;
  }

 private:
  static const char* WhyKey(int w) {
    static const char* const k[kWhyCount] = {"ok",     "key",   "never",  "recorded", "terrain", "coupling", "models",
                                             "ident",  "guard", "nested", "order",    "list",    "failed",
                                             "collect", "eyeorder", "rightrows"};
    return w >= 0 && w < kWhyCount ? k[w] : "?";
  }
  Decision& Stock(Decision& d, int why) {
    d.role = kStock;
    d.why = why;
    if (why > 0 && why < kWhyCount) ++c_.stock[why];
    return d;
  }
  Plan plan_;
  bool engaged_ = false, collectPaired_ = false;
  int occ_[2][kGroupCount] = {};
  bool leftOk_[kGroupCount][kMaxOcc] = {}, delivered_[kGroupCount][kMaxOcc] = {};
  int stack_[kMaxDepth] = {};
  int depth_ = 0;
  int open_ = -1;
  bool openFailed_ = false;
  Counters c_;
};

// One line per key change (config thread): what the keys ask and what the plan makes of them, every refusal named.
inline int PlanLine(const Keys& k, const Plan& p, char* buf, size_t n) {
  if (!buf || !n) return 0;
  int w = snprintf(buf, n, "lrp passes: LrPair=%d LrPairPasses=0x%x LrPairModels=0x%x LrPairTerrain=%d ->", k.on ? 1 : 0,
                   k.passes, k.models, k.terrain ? 1 : 0);
  auto add = [&](const char* fmt, auto... a) {
    if (w >= 0 && static_cast<size_t>(w) < n) w += snprintf(buf + w, n - static_cast<size_t>(w), fmt, a...);
  };
  if (!k.on) {
    add(" off");
    return w;
  }
  for (int g = 0; g < kGroupCount; ++g) {
    if (!(k.passes >> g & 1)) continue;
    add(" %s %s;", GroupKey(g), p.why[g] == kWhyOk ? "paired" : WhyText(p.why[g]));
  }
  if (k.terrain) add(" LrPairTerrain refused (no terrain mode: the terrain stays per eye with DCS's inputs);");
  add(" paired groups %s; S5 models 0x%x, est %.2f ms of the ceiling", p.groups ? "some" : "none", p.pairModels,
      PlanCeilingMs(p.groups));
  return w;
}

}  // namespace lrpp
