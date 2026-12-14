// The masks of DCS's draws the DLSS repair and injection read ([DLSS] EdgeRepairLightMask, EdgeRepairParticles,
// EdgeRepairGlass): fixation_depth.h draws them per HMD view, dlss_repair.h finds a view's masks by DLSS's Color input.
// Three masks per view: the emitters' (lights, flares, flames), the attached alpha effects' (wing vapour, LERX vortices)
// and the cockpit glass's. [DLSS] EdgeRepairLightMask gates all three (0: none is drawn, the injection's lights fall
// back to the brightness test and the alpha-effect and glass parts do not run).
#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace dmask {

// Depths the DLSS repair and injection keep as half floats (the repair's depth copies, the alpha-effect mask's effect
// depth) hold reversed Z times 2^15: far depths (z ~ 1e-9 .. 1e-6) then stay normal halfs and z <= 1 stays below
// 65504. One value, as C++ and as HLSL text (every shader that encodes or decodes such a depth uses DEPTH_SCALE).
#define DMASK_DEPTH_SCALE "32768.0"
constexpr float kDepthScale = 32768.0f;

// [DLSS] EdgeRepairLightMask (fixation_depth.h writes it, dlss_repair.h reads it): per HMD view the exact mask of this
// frame's emitter draws (DCS's draws in its transparent passes with an additive blend: lights, flares, flames), at the
// size of the colour target they draw into; the DLSS hook finds a view's mask by that target (DLSS's Color input).
struct ViewMasks {
  const void* color = nullptr;  // DCS's colour target the emitters drew into (identity only)
  void* srv = nullptr;          // ID3D11ShaderResourceView* of the mask (R16G16_FLOAT: .x 1 where an emitter drew, .y
                                // the nearest emitter's own depth there, SV_Position.z as DCS's depth stores it; 0 0 =
                                // none), held by fixation_depth.h
  void* psrv = nullptr;         // [DLSS] EdgeRepairParticles: the view's transmittance through DCS's alpha effects
                                // (R11G11B10_FLOAT, kPartMaskFormat: .x effects attached to an aircraft, .y effects of
                                // an unknown kind, 1 = nothing drawn: ClassifyAlphaDraw; .z the nearest replayed effect's
                                // own depth, SV_Position.z x 2^15 as kFxDepthPsSrc writes it, 0 = none), held by
                                // fixation_depth.h; null when the key is 0
  void* gsrv = nullptr;         // [DLSS] EdgeRepairGlass: the view's transmittance through the cockpit's glass (R8, 1 =
                                // no glass), held by fixation_depth.h; null when the key is 0
  int64_t qpc = 0;              // cleared at (0 = never)
  uint64_t frame = ~0ull;       // fixation depth's frame number it was cleared in (g_frame then)
  uint32_t w = 0, h = 0;
  uint32_t vx = 0, vy = 0;      // the view's viewport origin in that target (two views may share one target)
};
// Fixation depth's frame number (render thread, published at each frame end): a mask is this frame's when it was
// cleared in the frame DLSS evaluates in. Both the masks' writer and the DLSS hook run on DCS's render thread.
inline std::atomic<uint64_t> g_frame{0};
// A mask the DLSS hook may use: cleared in the current frame (frame id), and, as a guard for a frame counter that
// stopped (fixation depth not seeing frame ends), less than 100 ms ago.
inline bool MaskFresh(uint64_t maskFrame, uint64_t curFrame, int64_t maskQpc, int64_t nowQpc, int64_t freq) {
  return maskFrame == curFrame && maskQpc != 0 && nowQpc - maskQpc >= 0 && nowQpc - maskQpc < freq / 10;
}
// The mask of the view DLSS evaluates (dlss_repair.h FindViewMasks): this frame's masks drawn into DLSS's Color input,
// large enough for its subrect, the nearest viewport origin. Two views sharing one target at the same
// origin (the second overwrites the first's colour there, so DCS evaluates the first before the second draws): the mask
// cleared last, the view whose colour the target holds now. -1: none.
inline int PickViewMasks(const ViewMasks* lms, int n, const void* color, uint32_t bx, uint32_t by, uint32_t w, uint32_t hh,
                         uint64_t curFrame, int64_t nowQpc, int64_t freq) {
  int best = -1;
  int64_t bestD = INT64_MAX;
  for (int i = 0; i < n; ++i) {
    const ViewMasks& lm = lms[i];
    if (!lm.srv || lm.color != color || !MaskFresh(lm.frame, curFrame, lm.qpc, nowQpc, freq) || lm.w < bx + w || lm.h < by + hh)
      continue;
    const int64_t dx = static_cast<int64_t>(bx) - lm.vx, dy = static_cast<int64_t>(by) - lm.vy;
    const int64_t d = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
    if (d < bestD || (d == bestD && lm.qpc > lms[best].qpc)) bestD = d, best = i;
  }
  return best;
}

// [DLSS] EdgeRepairParticles: which motion an alpha-blended effect draw should take. DCS writes no
// motion for any of them (camera-only from the G-buffer clear or the object behind). World-anchored smoke, exhaust and
// contrails are right with that; effects attached to an aircraft are not. The per-draw signal is the draw's pipeline
// shape at replay time, not the shader's identity: every ParticleSystem2 geometry shader is created before this module
// loads (the 2026-11-18 census: 24 of 24 TransparentPass GS classes 'early', so no creation hook sees their bytecode),
// and a bound shader object gives no bytecode back. Shapes from DCS 2.9.32's sources (Bazar\shaders, blob table of
// artifacts\gpu-review\fxo-sweep):
//  - LERXVortex.fx: plain alpha, VS + HS (InputPatch<,2>: 2-control-point patches) + DS + GS, vertex POSITION0 float4 +
//    TEXCOORD0 float4 + TEXCOORD1 float = 36 bytes. The other 2-patch alpha effects: smoke.fx 32, smokeTrail.fx 64,
//    v55Smoke.fx 60 bytes (turbulancedExhaustTrail.fx is 36 bytes too, but has no HS).
//  - overwingVapor.fx: premultiplied (ONE / SRC_ALPHA), cluster with PARTICLES_IN_CLUSTER 1 (no HS / DS), a GS, points,
//    VS input SV_VertexId only (structured buffers, no vertex buffer), and its VS t0 (sbParticles) a structured buffer
//    of 64-byte ClusterStruct (float4 posRadius, float4 sizeLifeOpacityRnd, float3 clusterLight, float ang, float4
//    reserved). The other clusters compiled with PARTICLES_IN_CLUSTER=1 (GPUExplosion.fx,
//    groundPuff.fx, cloud.fx: clusterCommon.hlsl's ClusterParticleStruct with both float3x3 matrices, 136 bytes; ffx.fx's
//    ClusterStruct, 84 bytes; the blob table lists their PARTICLES_IN_CLUSTER=1 VS / GS) and every cluster's LOD pass
//    (techClusterLOD: no HS) have that same shape but another t0 stride: world (smoke, explosions, clouds, dust).
//    steamCatapult.fx also has 64 bytes (CLUSTER_NO_LOCAL_MATRIX and CLUSTER_NO_WORLD_MATRIX drop both matrices) and
//    stays inseparable from the vapour by state: carrier steam is taken as attached (its object is the deck or the
//    launching aircraft; the injection's depth pick keeps it to texels at its own depth).
//  - Every other ParticleSystem2 alpha effect has a GS (smoke trails, smoke, exhaust, speed smoke, wingtip contrails,
//    landing / heli dust, gun / CBU smoke, cluster puffs): world-anchored or aged into the world: DCS's motion stays.
//  - Model materials (the F-4E's FX_Wing_Vapour cards, any transparent part of a model): no GS / HS, and their VS reads
//    sbPositions at t0 (a structured buffer; 467 of 467 model VS blobs that bind it): attached to their model.
//  - Anything else: unknown, the injection's short reach (8 render px).
// A miss is conservative: an attached effect taken as world keeps DCS's motion (as without the key).
enum AlphaClass : int { kFxWorld = 0, kFxAttached = 1, kFxUnknown = 2 };
struct AlphaDrawSig {
  int kind = 0;               // 2 premultiplied (ONE / SRC_ALPHA), 3 plain alpha (SRC_ALPHA / INV_SRC_ALPHA)
  bool gs = false, hs = false;  // a geometry / hull shader bound
  bool inputLayout = false;   // an input layout bound
  int topology = 0;           // D3D11_PRIMITIVE_TOPOLOGY (1 point list, 34 2-control-point patch list)
  uint32_t stride0 = 0;       // the vertex buffer stride at IA slot 0 (0: no buffer)
  bool vsT0Structured = false;  // the VS's t0 is a structured buffer (a model's sbPositions, a cluster's sbParticles)
  uint32_t vsT0Stride = 0;    // its StructureByteStride (0: no structured buffer at VS t0)
};
constexpr int kTopoPointList = 1, kTopoTriList = 4, kTopoTriStrip = 5, kTopoPatch1 = 33, kTopoPatch2 = 34;
constexpr uint32_t kLerxStride = 36;
constexpr uint32_t kOverwingT0Stride = 64;  // overwingVapor.fx's ClusterStruct (sbParticles at VS t0)
inline int ClassifyAlphaDraw(const AlphaDrawSig& s) {
  if (s.kind == 3 && s.gs && s.hs && s.topology == kTopoPatch2 && s.stride0 == kLerxStride) return kFxAttached;  // LERX
  if (s.kind == 2 && s.gs && !s.hs && s.topology == kTopoPointList && (!s.inputLayout || s.stride0 == 0) &&
      s.vsT0Stride == kOverwingT0Stride)
    return kFxAttached;  // overwing vapour (and carrier steam: same struct)
  if (s.gs) return kFxWorld;  // the other ParticleSystem2 effects
  if (!s.hs && s.vsT0Structured) return kFxAttached;  // a model's transparent material (vapour cards)
  return kFxUnknown;
}
inline std::atomic<uint64_t> g_pmClass[3] = {};  // alpha-effect draws by AlphaClass (world ones are not replayed)

// Which mask a draw of DCS's transparent passes goes into, by its RT0 blend (fixation_depth.h MaskDraw). Values are
// D3D11_BLEND / D3D11_BLEND_OP (static_assert'ed against d3d11.h there); the keys and the pass are applied by the caller.
//   1 an emitter: additive (dest ONE: lights, flares, flames, afterburner) or dest SRC1_COLOR (the glass material's
//     lenses: formation and navigation lights), not the ship wakes (shipTrail.fx: SRC1_COLOR with D3D's default alpha
//     factors ONE / ZERO: foam);
//   2 premultiplied alpha (ONE / SRC_ALPHA, op ADD: clusters, vapour), 3 plain alpha (SRC_ALPHA / INV_SRC_ALPHA, op ADD);
//   5 "over" (ONE / INV_SRC_ALPHA with alpha SRC_ALPHA / INV_SRC_ALPHA, op ADD), in DCS 2.9.32's
//     shader tree only missileFlame.fx and cbuExplosion.fx blend so (enableAlphaBlend2; smokeTrail, flareTrail,
//     speedSmoke and cbuSmoke's needles share the colour factors but have alpha ZERO / INV_SRC_ALPHA: 0). The caller
//     tells the two apart by shape (IsMissileFlame): a missile's flame is an emitter (kind 1), the CBU's puffs stay out.
//   0 anything else.
struct RtBlend {
  bool enable = false;
  int src = 0, dst = 0, op = 0, srcA = 0, dstA = 0;
};
constexpr int kBlZero = 1, kBlOne = 2, kBlSrcAlpha = 5, kBlInvSrcAlpha = 6, kBlSrc1Color = 16, kOpAdd = 1;
constexpr int kBkNone = 0, kBkEmitter = 1, kBkPremult = 2, kBkAlpha = 3, kBkOver = 5;
inline int BlendKindOf(const RtBlend& r) {
  if (!r.enable) return kBkNone;
  const bool wake = r.dst == kBlSrc1Color && r.srcA == kBlOne && r.dstA == kBlZero;
  if (r.dst == kBlOne || (r.dst == kBlSrc1Color && !wake)) return kBkEmitter;
  if (r.op != kOpAdd) return kBkNone;
  if (r.src == kBlOne && r.dst == kBlSrcAlpha) return kBkPremult;
  if (r.src == kBlSrcAlpha && r.dst == kBlInvSrcAlpha) return kBkAlpha;
  if (r.src == kBlOne && r.dst == kBlInvSrcAlpha && r.srcA == kBlSrcAlpha && r.dstA == kBlInvSrcAlpha) return kBkOver;
  return kBkNone;
}
// TransparentCockpitPass's glass (glass_material.fx's enableGlassAlphaBlend: ONE / SRC1_COLOR, alpha dest
// INV_SRC_ALPHA): the only draws of that pass recorded (into the glass mask, kind 4).
inline bool IsGlassBlend(const RtBlend& r) {
  return r.enable && r.src == kBlOne && r.dst == kBlSrc1Color && r.dstA == kBlInvSrcAlpha;
}
// A kind-5 draw shaped as missileFlame.fx: VS input SV_VertexId only (no vertex buffer: !inputLayout or stride 0),
// an HS on 1-control-point patches (InputPatch<VS_OUTPUT, 1>, isoline domain) and a GS. cbuExplosion.fx's HS passes
// read a vertex buffer (VS_INPUT POSITION0 + TEXCOORD0, 32 bytes) and its glow pass has no HS: not a flame.
inline bool IsMissileFlame(const AlphaDrawSig& s) {
  return s.hs && s.gs && s.topology == kTopoPatch1 && (!s.inputLayout || s.stride0 == 0);
}
// A full-screen compose: a non-indexed Draw of at most 4 vertices on a triangle topology with neither GS nor HS
// (DCS's compose quads and triangles). A 2-control-point LERX patch draw or a GS draw of a few vapour points of that
// count is an effect and is replayed.
inline bool IsComposeDraw(bool plainDraw, uint32_t count, const AlphaDrawSig& s) {
  return plainDraw && count <= 4 && !s.gs && !s.hs && (s.topology == kTopoTriList || s.topology == kTopoTriStrip);
}
// [DLSS] ClassifyLazy: the same decisions as the predicates above on a full AlphaDrawSig, with the state read only where
// the decision still depends on it, the deciding reads first (a getter that returns an object costs a reference each way).
// R reads the bound state: Gs(), Hs(), Layout() (bound or not), Topology(), Stride0() (0: no buffer), T0Structured(),
// T0Stride(). Compared with the full form over every combination of the fields by test/dlss_validate_test.h.
constexpr int kFxCompose = -1;  // LazyAlphaClass: a full-screen compose (IsComposeDraw), not an effect
// What the old path decides from a full signature (IsComposeDraw, then ClassifyAlphaDraw).
inline int FullAlphaClass(bool plainDraw, uint32_t count, const AlphaDrawSig& s) {
  return IsComposeDraw(plainDraw, count, s) ? kFxCompose : ClassifyAlphaDraw(s);
}
// FullAlphaClass for a premultiplied (kBkPremult) or plain alpha (kBkAlpha) draw.
template <class R>
int LazyAlphaClass(int blendKind, bool plainDraw, uint32_t count, R& r) {
  if (r.Gs()) {  // an effect with a GS: never a compose; world unless it is one of the two attached shapes
    const int topo = r.Topology();
    if (blendKind == kBkAlpha)  // LERX
      return topo == kTopoPatch2 && r.Hs() && r.Stride0() == kLerxStride ? kFxAttached : kFxWorld;
    if (topo != kTopoPointList || r.Hs()) return kFxWorld;
    // overwing vapour: the t0 stride tells it from the world clusters of the same shape
    return r.T0Stride() == kOverwingT0Stride && (!r.Layout() || r.Stride0() == 0) ? kFxAttached : kFxWorld;
  }
  if (r.Hs()) return kFxUnknown;
  if (plainDraw && count <= 4) {
    const int topo = r.Topology();
    if (topo == kTopoTriList || topo == kTopoTriStrip) return kFxCompose;
  }
  return r.T0Structured() ? kFxAttached : kFxUnknown;
}
// IsMissileFlame for an "over" draw (kBkOver).
template <class R>
bool LazyMissileFlame(R& r) {
  return r.Topology() == kTopoPatch1 && r.Hs() && r.Gs() && (!r.Layout() || r.Stride0() == 0);
}
// The replay kinds of fixation_depth.h (g_mkKind: which mask a draw of a transparent pass is drawn again into). The
// alpha-effect kinds equal their blend kinds (ReplayKindOfAlphaBlend).
enum ReplayKind : int { kRkNone = 0, kRkEmitter = 1, kRkPremult = 2, kRkAlpha = 3, kRkGlass = 4 };
// The alpha-effect mask (transmittance and the effect depth, kFxDepthPsSrc) is made, kept and drawn into for the
// alpha effects alone (kinds 2 and 3). The cockpit glass (kind 4) has its own mask and never touches the alpha
// effects': its depth there would give the effects seen through the canopy the cockpit's motion, and each mask lives
// only while its own part is on.
constexpr bool IsAlphaEffectKind(int kind) { return kind == kRkPremult || kind == kRkAlpha; }
static_assert(kRkPremult == kBkPremult && kRkAlpha == kBkAlpha, "replay kinds 2 / 3 are the blend kinds");
// The replay kind of an alpha-effect draw (blend kind kBkPremult / kBkAlpha) of class cls (ClassifyAlphaDraw): world
// effects are not replayed.
constexpr ReplayKind ReplayKindOfAlphaBlend(int blendKind, int cls) {
  return cls == kFxWorld ? kRkNone : blendKind == kBkPremult ? kRkPremult : kRkAlpha;
}
// The alpha-effect mask's blend state index (fixation_depth.h g_pmBlend): premultiplied 0 / plain alpha 1, + 2 for the
// unknown-kind channel (green).
constexpr int AlphaBlendIndex(int kind, int fxChannel) { return (kind == kRkPremult ? 0 : 1) + 2 * fxChannel; }

// The emitter mask's pixel shader: coverage 1 and the effect's own depth (SV_Position.z, DCS's depth convention:
// reversed Z, bigger = nearer), blended MAX so the nearest emitter of a pixel stays. Compiled by the worker
// (dlss_repair.h Compile, ps_5_0) before the masks can turn on; created by fixation_depth.h at its first replay.
inline const char kLmPsSrc[] =
    "float4 main(float4 pos : SV_Position) : SV_Target { return float4(1.0, pos.z, 0.0, 0.0); }\n";
inline std::vector<uint8_t> g_lmPsBlob;  // written once by the worker before g_masksPsReady
// The alpha effects' own depth. A replayed alpha effect (attached or of an unknown kind) is drawn
// a second time into its view's alpha-effect mask with this shader, blue only, blended MAX (DCS's reversed Z: the
// nearest effect of the pixel stays). Times 2^15 (as the repair's depth copies): the mask's 10-bit float channel keeps
// far effects (z ~ 1e-6) as normal values, within 2^-6 relative (|log2| error < 0.03). 0 = no effect drawn there.
// Compiled by the worker with kLmPsSrc (both before g_masksPsReady; empty when it does not compile: no depth, the
// injection then treats the effects as before).
// Known limit: the shader writes the depth of every texel the effect's geometry covers, its
// transparent quad edges included (DCS's own pixel shader is not run, so nothing clips on the texture's alpha). The depth
// channel thus reaches a little beyond the visible effect; the injection uses it only where the transmittance (DCS's own
// alpha, the first replay) marks the texel as an effect at least EdgeRepairParticles opaque, so the wider depth only
// changes which neighbour such a texel picks, never which texels are injected.
inline const char kFxDepthPsSrc[] =
    "float4 main(float4 pos : SV_Position) : SV_Target { return float4(0.0, 0.0, pos.z * " DMASK_DEPTH_SCALE ", 0.0); }\n";
inline std::vector<uint8_t> g_fxDepthPsBlob;
// The alpha-effect mask's format: 4 bytes a texel (transmittance in red / green, the effect depth in blue).
// DXGI_FORMAT_R11G11B10_FLOAT, as a number so this header needs no dxgi include.
constexpr int kPartMaskFormat = 26;
inline std::atomic<bool> g_masksPsReady{false};
inline ViewMasks g_viewMasks[4];
inline std::atomic<bool> g_masksOn{false};  // the masks are drawn now (the repair or the injection running, the key on)
inline std::atomic<bool> g_masksCfg{false};  // the masks are configured (the same without the faults): fixation depth installs for it
// [DLSS] EdgeRepairLightMotion: lights and afterburner flames take their object's motion (the injection's flag 256 off).
inline std::atomic<bool> g_lightOn{true};
// The emitter mask's two users, apart (dlss_views.h DecideRepair): the emitter draws (kind 1) are
// drawn again whenever the repair (the light clamp's emitter-age gate) or the lights' injection runs; off for both, the
// mask stays clear and only anchors its view's alpha-effect and glass masks. Those two (kinds 2-4) are drawn only while
// the injection runs (g_fxOn); a part turned off has its mask released at a pass boundary (fixation_depth.h).
inline std::atomic<bool> g_emOn{false};
inline std::atomic<bool> g_fxOn{false};
// A latched injection fault with the masks still configured (dlss_views.h Tick): fixation depth stays
// installed, its mask textures are released on the render thread at the next boundary outside a mask pass
// (fixation_depth.h OnBoundaryBody), recreated lazily if the masks come back.
inline std::atomic<bool> g_masksReleaseReq{false};
// The DLSS hook AddRefs a mask's views under the shared lock; fixation_depth.h's MaskRelease (config thread) nulls
// and releases them under the exclusive one, so an evaluation never binds a view that was just destroyed.
inline SRWLOCK g_masksLock = SRWLOCK_INIT;
// [DLSS] EdgeRepairParticles (percent opacity, 0 off): the alpha-blended effect draws attached to an aircraft (wing
// vapour cards, overwing vapour, LERX vortices) and those of an unknown kind are drawn again into a transmittance mask;
// where they are at least this opaque, the injection gives them the motion of the object they touch (DCS writes no
// motion for them: they take the sky's). World-anchored smoke, exhaust and contrails are not replayed (ClassifyAlphaDraw:
// DCS's camera-only motion is right for them).
inline std::atomic<int> g_pmThr{0};
inline std::atomic<uint64_t> g_pmDraws{0};
inline std::atomic<uint64_t> g_pmDepthDraws{0};  // their depth replays (kFxDepthPsSrc)
// [DLSS] EdgeRepairGlass (percent, 0 off): the cockpit's glass (canopy, windscreen, HUD combiner: model/glass_material.fx,
// ONE / SRC1_COLOR in TransparentCockpitPass) writes no motion; DLSS moved its tint with the world outside, and the
// tint's edges lagged behind the head (a darker shadow). Where the glass's transmittance steps by at least this much
// within 2 render px, the injection gives the pixel the cockpit's motion.
// Not covered: rain drops, ice and fog on the canopy. DCS draws those passes with blending off (they
// write the glass's colour directly, no dual-source transmittance), so no replay records them and their pixels keep
// DCS's motion (the world's) as without the key.
inline std::atomic<int> g_glThr{0};
// The alpha-effect / glass masks are drawn and cleared: the injection runs and the part's key is on.
inline bool PartMasksOn() { return g_fxOn.load(std::memory_order_relaxed) && g_pmThr.load(std::memory_order_relaxed) > 0; }
inline bool GlassMasksOn() { return g_fxOn.load(std::memory_order_relaxed) && g_glThr.load(std::memory_order_relaxed) > 0; }
inline std::atomic<uint64_t> g_gmDraws{0};
inline std::atomic<uint64_t> g_lmDraws{0}, g_lmFrames{0};  // emitter-mask draws and frames (fixation_depth.h), for the 30 s line
// [DLSS] Instrument (dlss_views.h Tick): the masks' CPU cost on the render thread is timed (fixation_depth.h, QPC):
// per pass kind, the passes armed, the draws classified (MaskDraw: the blend state read) and the draws replayed
// (DCS's targets, blend and pixel shader swapped, its draw issued again, the state put back) with their QPC ticks.
// Nothing is timed or counted without the key.
inline std::atomic<bool> g_instr{false};
enum { kRpDecal = 0, kRpTransparent = 1, kRpCockpit = 2, kRpCount = 3 };  // TransparentDecalPass, TransparentPass, TransparentCockpitPass
inline int ReplayPassIndex(bool decal, bool cockpit) { return cockpit ? kRpCockpit : (decal ? kRpDecal : kRpTransparent); }
inline const char* const kRpNames[kRpCount] = {"TransparentDecalPass", "TransparentPass", "TransparentCockpitPass"};
struct ReplayCost {
  std::atomic<uint64_t> passes{0}, seen{0}, seenTicks{0}, replays{0}, replayTicks{0};
};
inline ReplayCost g_rc[kRpCount];
// [DLSS] ReplayLegacy (dev, live reload, default 0; perf-ground 2026-12-03 R1-R2): 1 = the replays as before, for a
// same-session A/B with Instrument and for the tests' old-against-new comparison. 0 (shipped): an alpha effect's
// depth replay reuses the first replay's state swap (one restore, R1); MaskDraw reads the RT0 blend and the VS t0
// buffer's shape from a cache of the immutable objects it already saw (R2). The images and masks are the same either way.
inline std::atomic<bool> g_replayLegacy{false};
inline std::atomic<uint64_t> g_clsHits{0}, g_clsMisses{0};  // R2: cache lookups (the 30 s line with Instrument)
// [DLSS] ReplayVerify (dev, live reload, default 0; MASK_REPLAY.md): with [D3D] RtLeanOff bit 8192 clear (the replays
// reuse what they already read: MaskDraw's blend for MaskReplayBegin, E2; no pixel shader save for the cockpit glass,
// E3), every replay also makes the reads the reuse leaves out and compares: the blend state, factor and sample mask
// read again in MaskReplayBegin; the glass replay's pixel shader and class instances read in Begin and again in
// MaskReplayEnd (left as DCS bound it). A difference is counted and the fresh value is the one put back. One line per
// 10 s while the key is on (main/worker.inc, ReplayVerifyLine). Render thread writes, worker reads.
inline std::atomic<bool> g_replayVerify{false};
inline std::atomic<uint64_t> g_rvBlend{0}, g_rvBlendDiff{0}, g_rvPs{0}, g_rvPsDiff{0};
// [DLSS] ReplayLean (dev, live reload, default 1 since 2026-12-14; only with the 8192 reuse on and ReplayLegacy off): 1 =
// DCS's render targets and DSV, as the previous replay of this pass read and put them back, are reused while nothing can have
// changed them (fixation_depth.h MaskKeep: what proves it, what is assumed). ReplayVerify reads the targets, DSV and UAVs
// again at every reuse. (Tried and left out, measured 0 on the GPU path: the pixel shader read without the 256-slot
// class-instance array, the draw counters without a locked add.)
inline std::atomic<bool> g_replayLean{false};
inline std::atomic<uint64_t> g_rvOm{0}, g_rvOmDiff{0};
// [DLSS] ClassifyLazy (dev, live reload, default 0; off with ReplayLegacy): 1 = a candidate draw's class is read with
// LazyAlphaClass / LazyMissileFlame instead of the whole signature. ReplayVerify also reads the whole signature and compares.
inline std::atomic<bool> g_classifyLazy{false};
inline std::atomic<uint64_t> g_rvCls{0}, g_rvClsDiff{0};
inline std::atomic<uint64_t> g_lazyDraws{0}, g_lazyReads{0};  // with Instrument: draws classified so, their state reads
// [DLSS] ReplayPsReuse (dev, live reload, default 0; only with the 8192 reuse on and ReplayLegacy off): 1 = a replay takes
// DCS's pixel shader from the split filter's setter shadow while that is proven current (fixation_depth.h MaskPsTake),
// else the getter as before. ReplayVerify calls the getter at every reuse and compares.
inline std::atomic<bool> g_replayPsReuse{false};
inline std::atomic<uint64_t> g_rvPsTake{0}, g_rvPsTakeDiff{0};
// The verify line (pure: test/dlss_validate_test.h). sec: the window; the counts are the window's.
struct ReplayVerifyCounts {
  uint64_t blend = 0, blendDiff = 0, ps = 0, psDiff = 0, om = 0, omDiff = 0;
  uint64_t psTake = 0, psTakeDiff = 0, cls = 0, clsDiff = 0;  // ReplayPsReuse, ClassifyLazy
};
inline ReplayVerifyCounts ReplayVerifyNow() {
  return {g_rvBlend.load(), g_rvBlendDiff.load(), g_rvPs.load(),   g_rvPsDiff.load(), g_rvOm.load(), g_rvOmDiff.load(),
          g_rvPsTake.load(), g_rvPsTakeDiff.load(), g_rvCls.load(), g_rvClsDiff.load()};
}
inline ReplayVerifyCounts operator-(const ReplayVerifyCounts& a, const ReplayVerifyCounts& b) {
  return {a.blend - b.blend, a.blendDiff - b.blendDiff, a.ps - b.ps,     a.psDiff - b.psDiff,
          a.om - b.om,       a.omDiff - b.omDiff,       a.psTake - b.psTake, a.psTakeDiff - b.psTakeDiff,
          a.cls - b.cls,     a.clsDiff - b.clsDiff};
}
inline int ReplayVerifyLine(char* out, size_t n, double sec, bool reuseOn, const ReplayVerifyCounts& d) {
  return snprintf(out, n,
                  "dlss masks: replay verify (%.0f s, reuse %s): %llu blends checked, %llu differ; %llu glass pixel "
                  "shaders checked, %llu differ; %llu kept targets checked, %llu differ; differences %llu; in that total: "
                  "%llu reused pixel shaders checked, %llu differ; %llu lazy classes checked, %llu differ",
                  sec, reuseOn ? "on" : "OFF: RtLeanOff 8192 set, nothing reused", static_cast<unsigned long long>(d.blend),
                  static_cast<unsigned long long>(d.blendDiff), static_cast<unsigned long long>(d.ps),
                  static_cast<unsigned long long>(d.psDiff), static_cast<unsigned long long>(d.om),
                  static_cast<unsigned long long>(d.omDiff),
                  static_cast<unsigned long long>(d.blendDiff + d.psDiff + d.omDiff + d.psTakeDiff + d.clsDiff),
                  static_cast<unsigned long long>(d.psTake), static_cast<unsigned long long>(d.psTakeDiff),
                  static_cast<unsigned long long>(d.cls), static_cast<unsigned long long>(d.clsDiff));
}

// [Log] MaskReplayCensus (audit 2026-12-14 O1, measure only; default 0, live): what each mask replay finds of DCS's
// state, to price a replay path that reuses proven state instead of reading and setting it again. Per replay class
// (emitter, vapour = the alpha effects' transmittance replay with its depth replay, glass), counted in
// fixation_depth.h's MaskReplayBegin: begins (each one an OMGetRenderTargets(8) of DCS's targets), aborted (no target
// or a mask not made: released at once), replays (the mask bound), and for every replay against the previous one of
// the same pass (any class; references held, so an address cannot come back as another object): the same 8 RTVs and
// DSV, no OM bind of DCS's through the hooks since the previous replay's End (om quiet), the same blend state, factor
// and sample mask, the same pixel shader (glass with the E3 reuse: not read, counted apart), any UAV bound, and the
// census-only reads: the same rasterizer state, depth-stencil state and stencil ref, viewports. allSame = all of them
// the same and om quiet: the replays a context-state snapshot could have served. Nothing is read or held without the
// key. One line per 10 s while on (main/worker.inc), frames from ptiming::g_execFrame.
// With [DLSS] ReplayLean also: the begins that reused the kept targets (targets kept: that many getters not called;
// "OMGetRenderTargets" is what was still called), and why the others read them: something may have changed them since
// (moved), or a context entry was not under a hook that would tell (unwatched); the rest had nothing kept yet.
// With [DLSS] ReplayPsReuse also: the replays that took DCS's pixel shader from the split filter's shadow (ps reused),
// and those whose shadow was not proven current (ps unproven); the rest read a shader for the first time.
inline std::atomic<bool> g_census{false};
enum ReplayClass : int { kRcEmitter = 0, kRcVapour = 1, kRcGlass = 2, kRcCount = 3 };
inline int ReplayClassOf(int kind) { return kind == kRkGlass ? kRcGlass : IsAlphaEffectKind(kind) ? kRcVapour : kRcEmitter; }
inline const char* const kRcClassNames[kRcCount] = {"emitter", "vapour", "glass"};
enum CensusField : int {
  kCfBegins, kCfAborted, kCfReplays, kCfFirst, kCfTargets, kCfOmQuiet, kCfBlend, kCfPs, kCfPsNotRead, kCfUav, kCfRs,
  kCfDss, kCfVp, kCfAllSame, kCfKept, kCfKeptMoved, kCfKeptUnwatched, kCfPsReused, kCfPsUnproven, kCfCount
};
constexpr size_t kCensusLineMax = 1950;  // (the log takes 2047 characters a line)
inline std::atomic<uint64_t> g_cen[kRcCount][kCfCount] = {};
// The census line (pure: test/dlss_validate_test.h). d: the window's counts; frames: quad frames in the window.
inline int CensusLine(char* out, size_t n, double sec, uint64_t frames, const uint64_t (&d)[kRcCount][kCfCount]) {
  const double f = frames ? static_cast<double>(frames) : 1.0;
  int w = snprintf(out, n, "dlss masks: replay census (%.0f s, %llu frames)", sec, static_cast<unsigned long long>(frames));
  for (int c = 0; c < kRcCount && w >= 0 && static_cast<size_t>(w) < n; ++c) {
    const uint64_t* x = d[c];
    const uint64_t cmp = x[kCfReplays] > x[kCfFirst] ? x[kCfReplays] - x[kCfFirst] : 0;  // replays with a previous one
    auto pct = [&](uint64_t v) { return cmp ? 100.0 * static_cast<double>(v) / static_cast<double>(cmp) : 0.0; };
    w += snprintf(out + w, n - static_cast<size_t>(w),
                  " | %s: OMGetRenderTargets %.1f/f, aborted %.1f/f, replays %.1f/f (first in pass %llu); of the %llu after "
                  "another: same targets %.1f %%, om quiet %.1f %%, same blend %.1f %%, same ps %.1f %% (not read %llu), uav "
                  "bound %llu, same raster %.1f %%, same depth %.1f %%, same viewport %.1f %%, all same %.1f %%; targets kept "
                  "%.1f/f, moved %.1f/f, unwatched %.1f/f; ps reused %.1f/f, unproven %.1f/f",
                  kRcClassNames[c], static_cast<double>(x[kCfBegins] - x[kCfKept]) / f, static_cast<double>(x[kCfAborted]) / f,
                  static_cast<double>(x[kCfReplays]) / f, static_cast<unsigned long long>(x[kCfFirst]),
                  static_cast<unsigned long long>(cmp), pct(x[kCfTargets]), pct(x[kCfOmQuiet]), pct(x[kCfBlend]), pct(x[kCfPs]),
                  static_cast<unsigned long long>(x[kCfPsNotRead]), static_cast<unsigned long long>(x[kCfUav]), pct(x[kCfRs]),
                  pct(x[kCfDss]), pct(x[kCfVp]), pct(x[kCfAllSame]), static_cast<double>(x[kCfKept]) / f,
                  static_cast<double>(x[kCfKeptMoved]) / f, static_cast<double>(x[kCfKeptUnwatched]) / f,
                  static_cast<double>(x[kCfPsReused]) / f, static_cast<double>(x[kCfPsUnproven]) / f);
  }
  return w;
}
// [DLSS] Instrument: the replays' render-thread time per replay class too (fixation_depth.h MaskCostAdd; the pass kinds
// above stay as they were). One line with the 30 s cost line (dlss_repair_tick.h LogRepairCost).
struct ClassCost {
  std::atomic<uint64_t> replays{0}, ticks{0};
};
inline ClassCost g_rcClass[kRcCount];

}  // namespace dmask
