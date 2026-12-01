// The masks of DCS's draws the DLSS injection reads ([DLSS] EdgeRepairLightMask, EdgeRepairParticles,
// EdgeRepairGlass; fg-ghosting 2026-11-30): fixation_depth.h draws them per HMD view, dlss_repair.h finds a view's
// masks by DLSS's Color input. (The first version of this registry also carried [DLSS] CockpitBias's band and the
// cockpit mask of EdgeRepairSource=0; both were removed on 2026-12-01: DLSS ignores the bias-current-colour mask, and
// the depth source covers every view without frame generation.)
#pragma once
#include <atomic>
#include <cstdint>
#include <vector>

namespace dmask {

// [DLSS] EdgeRepairLightMask (fixation_depth.h writes it, dlss_repair.h reads it): per HMD view the exact mask of this
// frame's emitter draws (DCS's draws in its transparent passes with an additive blend: lights, flares, flames), at the
// size of the colour target they draw into; the DLSS hook finds a view's mask by that target (DLSS's Color input).
struct LightMask {
  const void* color = nullptr;  // DCS's colour target the emitters drew into (identity only)
  void* srv = nullptr;          // ID3D11ShaderResourceView* of the mask (R16G16_FLOAT: .x 1 where an emitter drew, .y
                                // the nearest emitter's own depth there, SV_Position.z as DCS's depth stores it; 0 0 =
                                // none), held by fixation_depth.h
  void* psrv = nullptr;         // [DLSS] EdgeRepairParticles: the view's transmittance through DCS's alpha effects
                                // (R8G8_UNORM, 1 = nothing drawn; .x effects attached to an aircraft, .y effects of an
                                // unknown kind: ClassifyAlphaDraw), held by fixation_depth.h; null when the key is 0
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
// The mask of the view DLSS evaluates (dlss_repair.h FindLightMask): this frame's masks drawn into DLSS's Color input,
// large enough for its subrect, the nearest viewport origin. B4 (2026-12-01): two views sharing one target at the same
// origin (the second overwrites the first's colour there, so DCS evaluates the first before the second draws): the mask
// cleared last, the view whose colour the target holds now. -1: none.
inline int PickLightMask(const LightMask* lms, int n, const void* color, uint32_t bx, uint32_t by, uint32_t w, uint32_t hh,
                         uint64_t curFrame, int64_t nowQpc, int64_t freq) {
  int best = -1;
  int64_t bestD = INT64_MAX;
  for (int i = 0; i < n; ++i) {
    const LightMask& lm = lms[i];
    if (!lm.srv || lm.color != color || !MaskFresh(lm.frame, curFrame, lm.qpc, nowQpc, freq) || lm.w < bx + w || lm.h < by + hh)
      continue;
    const int64_t dx = static_cast<int64_t>(bx) - lm.vx, dy = static_cast<int64_t>(by) - lm.vy;
    const int64_t d = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
    if (d < bestD || (d == bestD && lm.qpc > lms[best].qpc)) bestD = d, best = i;
  }
  return best;
}

// [DLSS] EdgeRepairParticles: which motion an alpha-blended effect draw should take (C2, 2026-12-01). DCS writes no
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
//    VS input SV_VertexId only (structured buffers, no vertex buffer). steamCatapult.fx has the same shape (carrier
//    steam: taken as attached; its object is the deck or the launching aircraft). Every other cluster has an HS.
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
  bool vsT0Structured = false;  // the VS's t0 is a structured buffer (a model's sbPositions)
};
constexpr int kTopoPointList = 1, kTopoPatch2 = 34;
constexpr uint32_t kLerxStride = 36;
inline int ClassifyAlphaDraw(const AlphaDrawSig& s) {
  if (s.kind == 3 && s.gs && s.hs && s.topology == kTopoPatch2 && s.stride0 == kLerxStride) return kFxAttached;  // LERX
  if (s.kind == 2 && s.gs && !s.hs && s.topology == kTopoPointList && (!s.inputLayout || s.stride0 == 0))
    return kFxAttached;  // overwing vapour
  if (s.gs) return kFxWorld;  // the other ParticleSystem2 effects
  if (!s.hs && s.vsT0Structured) return kFxAttached;  // a model's transparent material (vapour cards)
  return kFxUnknown;
}
inline std::atomic<uint64_t> g_pmClass[3] = {};  // alpha-effect draws by AlphaClass (world ones are not replayed)

// The emitter mask's pixel shader (C4): coverage 1 and the effect's own depth (SV_Position.z, DCS's depth convention:
// reversed Z, bigger = nearer), blended MAX so the nearest emitter of a pixel stays. Compiled by the worker
// (dlss_repair.h Compile, ps_5_0) before the masks can turn on; created by fixation_depth.h at its first replay.
inline const char kLmPsSrc[] =
    "float4 main(float4 pos : SV_Position) : SV_Target { return float4(1.0, pos.z, 0.0, 0.0); }\n";
inline std::vector<uint8_t> g_lmPsBlob;  // written once by the worker before g_lmPsReady
inline std::atomic<bool> g_lmPsReady{false};
inline LightMask g_lm[4];
inline std::atomic<bool> g_lmOn{false};  // the masks are drawn now (the repair or the injection running, the key on)
inline std::atomic<bool> g_lmCfg{false};  // the masks are configured (the same without the faults): fixation depth installs for it
// [DLSS] EdgeRepairLightMotion: lights and afterburner flames take their object's motion (the injection's flag 256 off).
inline std::atomic<bool> g_lightOn{true};
// The emitter mask's two users, apart (A3 / B2, 2026-12-01; dlss_views.h DecideRepair): the emitter draws (kind 1) are
// drawn again whenever the repair (the light clamp's emitter-age gate) or the lights' injection runs; off for both, the
// mask stays clear and only anchors its view's alpha-effect and glass masks. Those two (kinds 2-4) are drawn only while
// the injection runs (g_fxOn); a part turned off has its mask released at a pass boundary (fixation_depth.h, B5).
inline std::atomic<bool> g_emOn{false};
inline std::atomic<bool> g_fxOn{false};
// A latched injection fault with the masks still configured (dlss_views.h Tick): fixation depth stays
// installed, its mask textures are released on the render thread at the next boundary outside a mask pass
// (fixation_depth.h OnBoundaryBody), recreated lazily if the masks come back.
inline std::atomic<bool> g_lmReleaseReq{false};
// The DLSS hook AddRefs a mask's views under the shared lock; fixation_depth.h's LightMaskRelease (config thread) nulls
// and releases them under the exclusive one, so an evaluation never binds a view that was just destroyed.
inline SRWLOCK g_lmLock = SRWLOCK_INIT;
// [DLSS] EdgeRepairParticles (percent opacity, 0 off): alpha-blended effect draws (wing vapour cards, vapour and smoke
// particles, wingtip contrails) are drawn again into a transmittance mask; where they are at least this opaque, the
// injection gives them the motion of the object they touch (DCS writes no motion for them: they took the sky's).
inline std::atomic<int> g_pmThr{0};
inline std::atomic<uint64_t> g_pmDraws{0};
// [DLSS] EdgeRepairGlass (percent, 0 off): the cockpit's glass (canopy, windscreen, HUD combiner: model/glass_material.fx,
// ONE / SRC1_COLOR in TransparentCockpitPass) writes no motion; DLSS moved its tint with the world outside, and the
// tint's edges lagged behind the head (a darker shadow). Where the glass's transmittance steps by at least this much
// within 2 render px, the injection gives the pixel the cockpit's motion.
// Not covered (C3, 2026-12-01): rain drops, ice and fog on the canopy. DCS draws those passes with blending off (they
// write the glass's colour directly, no dual-source transmittance), so no replay records them and their pixels keep
// DCS's motion (the world's) as without the key.
inline std::atomic<int> g_glThr{0};
// The alpha-effect / glass masks are drawn and cleared (B5): the injection runs and the part's key is on.
inline bool PartMasksOn() { return g_fxOn.load(std::memory_order_relaxed) && g_pmThr.load(std::memory_order_relaxed) > 0; }
inline bool GlassMasksOn() { return g_fxOn.load(std::memory_order_relaxed) && g_glThr.load(std::memory_order_relaxed) > 0; }
inline std::atomic<uint64_t> g_gmDraws{0};
inline std::atomic<uint64_t> g_lmDraws{0}, g_lmFrames{0};  // emitter-mask draws and frames (fixation_depth.h), for the 30 s line
// [DLSS] Instrument (dlss_views.h Tick): the masks' CPU cost on the render thread is timed (fixation_depth.h, QPC):
// per pass kind, the passes armed, the draws classified (LightMaskDraw: the blend state read) and the draws replayed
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

}  // namespace dmask
