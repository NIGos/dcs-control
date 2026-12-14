// [DLSS] EdgeRepair (fg-ghosting 2026-11-30, default 0): the world just uncovered by the cockpit, repaired after DCS's
// DLSS from the current frame.
//
// Why. When the head turns, a canopy strut moves against the terrain behind it (parallax about the neck: 1-2 render
// pixels a frame more than the world). DCS's motion vectors are right there (checked 2026-11-30: the cockpit edge's
// MV matches the stencil edge's real shift within the jitter), but the world the strut uncovers has no history: DLSS
// fills it from the strut's history and, at dusk or at night where strut and terrain look alike, its colour check
// keeps that for several frames: a trail of 3-5 copies of the edge. DLSS's own "trust the current frame" mask
// (DLSS.Input.Bias.Current.Color.Mask) is ignored by this DLSS (measured with presets E, M and F).
//
// What. Per HMD view, at render resolution, an age per pixel: 0 where the world was under the cockpit in the previous
// frame (the previous cockpit mask at the pixel's previous position, by DCS's MV), else the age at the previous
// position + 1 (carried with the world's motion). After DLSS, every output pixel whose age is below EdgeRepairFrames
// takes, weighted by 1 - age / frames, the current frame's colour: a Catmull-Rom sample of DLSS's own input at the
// unjittered position, from world texels only (the nearer object's texels get no weight, so the strut's colour cannot leak
// in). Elsewhere the output is not touched. Still head: nothing is uncovered, nothing changes.
//
// Inputs: DLSS's Depth input of the evaluation (an occluder is any texel nearer by EdgeRepairDepthRatio: a canopy
// strut, the aircraft in the external view; every view, no frame generation needed), the NGX parameters (Color,
// MotionVectors, Output, Depth, subrects, jitter) and the sizes of the feature (remembered at its creation). Render
// thread only (inside DCS's EvaluateFeature call). Any failure: that evaluation is left as DLSS made it; a creation
// failure turns the repair off for the session (logged once).
// Before() runs ahead of NGX (the injection: DLSS gets a copy of DCS's motion vectors, RestoreParams() puts DCS's back);
// After() repairs DLSS's output once NGX returned. The two run apart: the repair with EdgeRepair, the
// injection with any of EdgeRepairLightMotion (lights and flames; 0 / 1, default 0), EdgeRepairParticles and
// EdgeRepairGlass; a fault of one leaves the other running.
// Modes: EdgeRepair=1 replaces DLSS's output with the Catmull-Rom sample (flown 2026-11-30: removes the trail in the
// cockpit at dusk and behind the aircraft in a night F2 orbit; slight render-resolution steps on some edges); 3 clips
// it into the colour box (mean +- sigma) of the current frame's world texels around the pixel (TAA's variance clipping:
// keeps DLSS's antialiasing, but misses a trail whose colour lies inside a dark background's box); 2 paints the repaired
// pixels magenta (diagnosis). The app writes 1; 2 and 3 are set by hand in a developer ini.
#pragma once

namespace drep {

// DLSS's creation flag NVSDK_NGX_DLSS_Feature_Flags_DepthInverted (DCS sets it: reversed Z). Not a shader flag: the
// shaders get the opposite, flag::kDepthNotInverted (DepthNotInverted below).
constexpr uint32_t kNgxCreateDepthInverted = 8u;
struct Sizes {
  const void* h = nullptr;
  uint32_t inW = 0, inH = 0, outW = 0, outH = 0;
  uint32_t createFlags = 0;  // DLSS's creation flags (NVSDK_NGX_DLSS_Feature_Flags_*: kNgxCreateDepthInverted)
  int cls = 0;               // the view's class at its creation (dlssv::Class: 0 unknown, 1 periphery, 2 focus)
};
// Whether the view's depth must be turned into reversed Z (created without kNgxCreateDepthInverted). Unknown sizes: no.
inline bool DepthNotInverted(const Sizes* sz) { return sz && !(sz->createFlags & kNgxCreateDepthInverted); }
inline Sizes g_sizes[32];
inline std::atomic<int> g_sizeNext{0};
inline void RememberSizes(const void* h, uint32_t inW, uint32_t inH, uint32_t outW, uint32_t outH, uint32_t createFlags,
                          int cls = 0) {
  if (!h || !outW || !outH) return;
  for (Sizes& s : g_sizes)
    if (s.h == h) {
      s.inW = inW, s.inH = inH, s.outW = outW, s.outH = outH, s.createFlags = createFlags, s.cls = cls;
      return;
    }
  Sizes& s = g_sizes[g_sizeNext.fetch_add(1) & 31];
  s.inW = inW, s.inH = inH, s.outW = outW, s.outH = outH, s.createFlags = createFlags, s.cls = cls;
  s.h = h;
}
inline const Sizes* FindSizes(const void* h) {
  for (const Sizes& s : g_sizes)
    if (s.h == h) return &s;
  return nullptr;
}

// The passes' shader flags (Params::flags, the shaders' gFlags) and the constants the shaders and the CPU side share:
// one list each, from which both the C++ constants (drep::flag::k*, drep::k*) and the HLSL #defines are made, so a
// bit cannot mean one thing in a shader and another in AfterFlags / InjectFlags or a test.
#define DREP_STR2(x) #x
#define DREP_STR(x) DREP_STR2(x)
// X(C++ name, HLSL name, value). After = the age, tone and blend passes (After()); Before = the injection (Before()).
// Each flag has a bit of its own (only kDepthNotInverted is both passes'): a bit never means one thing to one pass and
// another to the other (static_assert below).
#define DREP_FLAG_LIST(X)                                                                                         \
  X(kAgeValid, F_AGE_VALID, 1)                   /* After: the previous ages hold the last frame's (history) */   \
  X(kPaint, F_PAINT, 2)                          /* After: [DLSS] EdgeRepair=2, repaired pixels painted */         \
  X(kClip, F_CLIP, 4)                            /* After: [DLSS] EdgeRepair=3, clip into the colour box */        \
  X(kDepthNotInverted, F_DEPTH_NOT_INVERTED, 8)  /* both: DCS's depth is not reversed Z (read as 1 - z) */         \
  X(kEmitterAges, F_EMITTER_AGES, 32)            /* After: emitter ages run, they gate the light clamp */          \
  X(kLeaveLitEmitters, F_LEAVE_LIT_EMITTERS, 512) /* After: Repair() leaves the emitters' lit texels to DLSS */    \
  X(kInjExactMask, F_INJ_EXACT_MASK, 1024)       /* Before: the view's exact emitter mask (else the fallback) */  \
  X(kInjAlphaFx, F_INJ_ALPHA_FX, 64)             /* Before: the alpha-effect mask */                               \
  X(kInjGlass, F_INJ_GLASS, 128)                 /* Before: the cockpit-glass mask */                              \
  X(kInjNoLights, F_INJ_NO_LIGHTS, 256)          /* Before: no light is an emitter ([DLSS] EdgeRepairLightMotion off) */
#define DREP_FLAG_CONST(cpp, hlsl, v) constexpr uint32_t cpp = v##u;
#define DREP_FLAG_DEFINE(cpp, hlsl, v) "#define " #hlsl " " #v "u\n"
namespace flag {
DREP_FLAG_LIST(DREP_FLAG_CONST)
constexpr uint32_t kAfterOwn = kAgeValid | kPaint | kClip | kEmitterAges | kLeaveLitEmitters;
constexpr uint32_t kBeforeOwn = kInjExactMask | kInjAlphaFx | kInjGlass | kInjNoLights;
static_assert((kAfterOwn & kBeforeOwn) == 0 && ((kAfterOwn | kBeforeOwn) & kDepthNotInverted) == 0, "drep flags: own bits per pass");
}
// The parts of the DLSS improvements, as the worker decides them (dlss_repair_tick.h DecideRepair: RepairDecision::parts)
// and as the 'parts running' and summary lines name them (the app reads those names).
namespace part {
enum : int { kEdgeTrails = 1, kLightMotion = 2, kWingVapour = 4, kCockpitGlass = 8 };
inline const char* Name(int bit) {
  return bit == kEdgeTrails ? "edge trails" : bit == kLightMotion ? "light motion" : bit == kWingVapour ? "wing vapour" : "cockpit glass";
}
}  // namespace part
#define DREP_FLAGS DREP_FLAG_LIST(DREP_FLAG_DEFINE)
// The age pass marks each 8x8 tile of the view (a group is a tile) with kTileAge when a texel's age is below
// max(gFlatFrames, gFrames) (Repair() gives up on footprints whose youngest age is not) and kTileEmitter when a
// texel's emitter age is below kEmitterWindow (the light clamp acts only where an emitter was lit within that many
// frames). The bits are a superset: the blend skips work only where its footprint's tiles have them clear.
#define DREP_CONST_LIST(X)                \
  X(kTileAge, TILE_AGE, 1)                \
  X(kTileEmitter, TILE_EMITTER, 2)        \
  X(kEmitterWindow, EMITTER_WINDOW, 32)  \
  X(kCutTenths, CUT_TENTHS, 3)
DREP_CONST_LIST(DREP_FLAG_CONST)
#define DREP_CONSTS DREP_CONST_LIST(DREP_FLAG_DEFINE)
// The depth copies' scale (dmask::kDepthScale, 2^15) and the lit-emitter ratio (kLitRatio), as HLSL text.
#define DREP_SCALES "#define DEPTH_SCALE " DMASK_DEPTH_SCALE "\n#define LIT_RATIO " DREP_STR(DREP_LIT_RATIO) "\n"
// A lit emitter-mask texel is brighter than kLitRatio times the mean of its ring (radius 3, 8 directions): the test of
// the age pass (emitter ages), the blend (Repair() leaves lit emitters) and the injection (an exact-mask emitter).
#define DREP_LIT_RATIO 1.5
constexpr float kLitRatio = static_cast<float>(DREP_LIT_RATIO);

// The constant buffer of every repair shader (drep::Params, 112 bytes; reach / partThr / glassThr: [DLSS]
// EdgeRepairInjectReach, EdgeRepairParticles, EdgeRepairGlass).
#define DREP_CBUF                                                                                              \
  "cbuffer P : register(b0) {\n"                                                                              \
  "  int2 gSize; int2 gMvBase; float2 gMvScale; uint gFlags; uint gFrames;\n"                                 \
  "  float2 gRatio; float2 gJitter; int2 gColorBase; int2 gOutBase; int2 gOutSize; float gStrength; uint gFlatFrames;\n" \
  "  int2 gDepthBase; float gZRatio; float gLightRatio;\n"                                                    \
  "  float gInjRatio; uint gReach; uint gPartThr; uint gGlassThr;\n"                                          \
  "};\n" DREP_FLAGS DREP_CONSTS DREP_SCALES
// Depth source: the view's depth copies (dz) hold the reversed Z (bigger = nearer) times 2^15 (dmask::kDepthScale), in
// R16_FLOAT (half the bytes of R32). A texel is in front of the reference when it is nearer by the ratio (an
// object, a strut, the aircraft in F2): z > zref * gZRatio + 1e-7, the same test on the scaled values (a power of two
// scales every term exactly). Why scaled: plain R16F reversed Z puts far terrain in the half's denormals (z ~ 1e-6:
// steps of 6 %); times 2^15 everything from 2e-9 up is a normal half (z <= 1 stays below 65504), each value within
// 2^-11 (0.05 %) of the R32 one, so the test can differ from R32 only where z lies within ~0.1 % of
// zref * gZRatio + 1e-7 (gZRatio >= 1.05); checked in dlss_cost_test.h. Depths below 1e-7 are never in front.
#define DREP_DEPTH_FRONT                                                            \
  "#define FRONT_SCALED(z, zref) ((z) > (zref) * gZRatio + 1e-7 * DEPTH_SCALE)\n"   \
  "#define FRONT_RAW(z, zref) ((z) > (zref) * gZRatio + 1e-7)\n"
// The same two tests on the CPU (the tests' references): FrontRaw on DCS's reversed Z, FrontScaled on stored depths.
inline bool FrontRaw(float z, float zref, float ratio) { return z > zref * ratio + 1e-7f; }
inline bool FrontScaled(float zs, float zrefs, float ratio) { return zs > zrefs * ratio + 1e-7f * ::dmask::kDepthScale; }
// DCS's depth (DLSS's Depth input, its subrect) as stored in dz: reversed Z (flag 8: not inverted, so 1 - z), times
// 2^15, rounded to half (so the age pass compares exactly what the next frame and the blend read back).
#define DREP_DEPTH_STORE                                                                                       \
  "float DepthStored(float z) { return f16tof32(f32tof16(((gFlags & F_DEPTH_NOT_INVERTED) ? 1.0 - z : z) * DEPTH_SCALE)); }\n"
// What the age pass and the blend share: the packed age texel (low byte: the age; high byte, F_EMITTER_AGES: the emitter age,
// frames since this world texel was under a lit emitter-mask texel, carried with the world's motion like the age), the
// camera-cut limit (a view with more than CUT_TENTHS / 10 = kCutTenths / 10 of its texels uncovered at once was cut, not uncovered: DCS does
// not always set Reset on an F-key cut) and the emitter window (the light clamp acts only where an emitter was lit
// within this many frames: there DLSS's history holds the trail of a light that writes no motion).
#define DREP_SHARED                                                                                           \
  "#define AGE_OF(v) ((v) & 255u)\n"                                                                          \
  "#define EMITTER_AGE_OF(v) ((v) >> 8)\n"                                                                    \
  "#define CUT_LIMIT ((uint)gSize.x * (uint)gSize.y * CUT_TENTHS / 10u)\n"
// The output pixel's input position, one definition for the tone pass, the blend and Repair(): output pixel o is the
// render position p = (o + 0.5) * gRatio (continuous, unjittered); the jittered input's texel-centre space is
// p - gJitter - 0.5 (its depth and the ages share it). The tests' CPU references use dlssrig::RenderPos / InputPos.
#define DREP_INPUT_POS                                                     \
  "float2 RenderPos(uint2 o) { return (float2(o) + 0.5) * gRatio; }\n" \
  "float2 InputPos(float2 p) { return p - gJitter - 0.5; }\n"           \
  DREP_GROUP_OF_DEF
// The tone pass's and the blend's 8x8 output tile (gid) and pixel (id). DREP_TILE_LIST (the shipped build): the groups
// are dispatched indirectly, one per entry of gList (kListShader: x | y << 16), only for the tiles where the pass can
// do anything; otherwise (the tests' reference) one group per tile of the whole output. A group does the same work
// for its tile either way, so the output is the same bit for bit (DispatchAfter, dlss_repair_perf_test.h).
// The indirect grid is 2D: D3D11 allows at most 65535 groups a dimension, and a 4K monitor's output has 129600 tiles.
// Entry = group.y * kListRow + group.x (ListArgs); a group past the list's count (gListN[DREP_LIST_SLOT]: the last
// row's spare groups) takes the tile 0xFFFF,0xFFFF, whose pixels are all outside the output: it writes nothing.
#define DREP_GROUP_OF_DEF                                                                                         \
  "#ifdef DREP_TILE_LIST\n"                                                                                       \
  "#define DREP_GROUP_OF(g, t) const uint gIdx_ = (g).y * 65535u + (g).x; "                                      \
  "const uint gEntry_ = gIdx_ < gListN[DREP_LIST_SLOT] ? gList[gIdx_] : 0xFFFFFFFFu; "                            \
  "const uint3 gid = uint3(gEntry_ & 0xFFFFu, gEntry_ >> 16, 0u); "                                               \
  "const uint3 id = uint3(gid.xy * 8u + (t).xy, 0u);\n"                                                          \
  "#else\n"                                                                                                       \
  "#define DREP_GROUP_OF(g, t) const uint3 gid = (g); const uint3 id = uint3(gid.xy * 8u + (t).xy, 0u);\n"       \
  "#endif\n"
// The lit-emitter test (DREP_LIT_RATIO): needs gColor, gColorBase and gSize declared before it.
#define DREP_LIT                                                                                                  \
  "static const int2 kDir8[8] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1)};\n" \
  "float LumaAt(int2 s) {\n"                                                                                     \
  "  return dot(gColor.Load(int3(gColorBase + clamp(s, int2(0, 0), gSize - 1), 0)).rgb, float3(0.2126, 0.7152, 0.0722));\n" \
  "}\n"                                                                                                          \
  "float RingSum(int2 p) { float r = 0.0; [unroll] for (int k = 0; k < 8; ++k) r += LumaAt(p + kDir8[k] * 3); return r; }\n" \
  "bool IsLit(float l, float ringSum) { return l > LIT_RATIO * ringSum * 0.125 + 1e-4; }\n"                     \
  "bool LitAt(int2 p) { const float ring = RingSum(p); return IsLit(LumaAt(p), ring); }\n"
// Pass 1 (render resolution, one thread a texel of the view): the age.
// A texel counts as uncovered only when a nearer object is beside it now, close enough to have
// left it since the last frame (within its motion against this texel + 2 px): a wire, a mast or a distant aircraft that
// drops out of the jittered depth in some phases (nothing nearer beside it now) or moves with the world (a still head, a
// pure turn) uncovers nothing. A previous position outside the view (the screen edge, Quad Views' focus border) has
// no history (no age, nothing uncovered); the count of uncovered texels (u1) tells the blend and the next frame a cut.
// The pass also writes this frame's depth copy (u2; it reads DCS's depth, t0) and the 8x8 tile marks (u3).
inline const char kAgeShader[] = DREP_CBUF DREP_DEPTH_FRONT DREP_DEPTH_STORE DREP_SHARED R"(
Texture2D<float> gDepth : register(t0);     // DCS's depth (DLSS's Depth input, at gDepthBase)
Texture2D<float> gPrevMask : register(t1);  // the previous frame's dz
Texture2D<uint> gAgePrev : register(t2);
Texture2D<float2> gMv : register(t3);
Texture2D<float> gLight : register(t4);     // F_EMITTER_AGES: this frame's emitter mask, at the colour's origin
Buffer<uint> gCutPrev : register(t5);       // the previous frame's count of uncovered texels
Texture2D<float4> gColor : register(t6);    // DCS's colour (DLSS's Color input, at gColorBase): the emitters' lit test
RWTexture2D<uint> gAge : register(u0);
RWBuffer<uint> gCut : register(u1);         // this frame's count (cleared before the pass)
RWTexture2D<float> gDz : register(u2);      // this frame's dz
RWTexture2D<uint> gTiles : register(u3);    // the tiles' bits (one texel a group)
)" DREP_LIT R"(
groupshared uint gsN, gsT;
bool In(int2 s) { return all(s >= int2(0, 0)) && all(s < gSize); }
float ZNow(int2 s) { return DepthStored(gDepth.Load(int3(gDepthBase + clamp(s, int2(0, 0), gSize - 1), 0))); }
// A lit emitter-mask texel, the test Repair() uses (brighter than 1.5x the ring of radius 3 around it).
// The mask covers every additive / dual-source draw whole, external glazing too: only its lit texels start an emitter
// age, so a canopy does not gate the light clamp on for EMITTER_WINDOW frames.
bool LitEmitter(int2 p) {
  if (!(gFlags & F_EMITTER_AGES) || gLight.Load(int3(gColorBase + p, 0)) <= 0.5) return false;
  return LitAt(p);
}
// The probe radii (render px): dense near the texel, where a thin occluder's reach is checked to the pixel; sparse out
// to 64 px, where a big occluder (the aircraft in F2) leaves a wide strip.
static const int kRadii[12] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64};
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 gid : SV_GroupID, uint gi : SV_GroupIndex) {
  if (gi == 0) gsN = 0, gsT = 0;
  GroupMemoryBarrierWithGroupSync();
  if (id.x < (uint)gSize.x && id.y < (uint)gSize.y) {
    int2 p = int2(id.xy);
    const float zc = ZNow(p);
    gDz[p] = zc;
    float2 mv = gMv.Load(int3(gMvBase + p, 0)) * gMvScale;
    float2 q = float2(p) + 0.5 + mv;
    int2 qi = int2(floor(q));
    const bool inPrev = In(qi);  // else: outside the previous view, no history
    // Something nearer stood where this was (exact: slopes).
    const float zq = inPrev ? gPrevMask.Load(int3(qi, 0)) : 0.0;
    bool uncovered = inPrev && FRONT_SCALED(zq, zc);
    if (uncovered) {
      // The nearer object that left it must be beside it now: the nearest ring of probes holding a nearer texel within
      // its reach (its motion against this texel + 2 px, measured from the previous probe: the edge lies between) decides;
      // uncovered only where that object moves against the world (parallax). Nothing within reach: not uncovered.
      uncovered = false;
      bool decided = false;
      int rPrev = 0;
      [loop] for (int ri = 0; ri < 12 && !decided; ++ri) {
        const int r = kRadii[ri];
        [unroll] for (int k = 0; k < 8; ++k) {
          const int2 s = p + kDir8[k] * r;
          if (!In(s) || !FRONT_SCALED(ZNow(s), zc)) continue;
          const float2 rel = mv - gMv.Load(int3(gMvBase + s, 0)) * gMvScale;  // its motion away from this texel
          const float par = length(rel), dl = k >= 4 ? 1.41421356 : 1.0;
          if (float(rPrev) * dl > par + 2.0) continue;  // too far to have left this texel
          // A moving object counts only if it moved off this texel toward the probe (within ~40 degrees): the jitter's
          // flicker on an edge along its motion (a strut's top moving sideways) uncovers nothing.
          if (par >= 0.5 && dot(float2(kDir8[k]), rel) < 0.75 * dl * par) continue;
          decided = true;
          if (par >= 0.5) uncovered = true;
        }
        rPrev = r;
      }
    }
    // History: the previous frame's ages (flag 1), unless that frame was a cut (its ages start over as old) or this texel
    // is nearer than what stood at its previous position (newly covered: an object over the world's history, e.g. a box's
    // trailing edge whose MV lands on last frame's uncovered strip under the jitter; it must never be young, else the
    // blend takes it as the world and overwrites the object's edge).
    uint prev = 0xFFFFu;
    if ((gFlags & F_AGE_VALID) && inPrev && gCutPrev[0] <= CUT_LIMIT && !FRONT_SCALED(zc, zq)) prev = gAgePrev.Load(int3(qi, 0));
    const uint a = uncovered ? 0u : min(AGE_OF(prev) + 1u, 255u);
    const uint e = LitEmitter(p) ? 0u : min(EMITTER_AGE_OF(prev) + 1u, 255u);
    gAge[p] = a | (e << 8);
    if (uncovered) InterlockedAdd(gsN, 1u);
    const uint t = (a < max(gFlatFrames, gFrames) ? TILE_AGE : 0u) | (e < EMITTER_WINDOW ? TILE_EMITTER : 0u);
    if (t) InterlockedOr(gsT, t);
  }
  GroupMemoryBarrierWithGroupSync();
  if (gi == 0 && gsN) InterlockedAdd(gCut[0], gsN);
  if (gi == 0) gTiles[int2(gid.xy)] = gsT;
}
)";

// DLSS 5. With Cheeky's DLSS 5 (DLSS-NR) the Output DCS hands NGX holds, once the evaluation
// returns, the neural-rendered image: its colours and local contrast differ from DLSS's input. The repair keeps running
// there (off, the trails come back), but the raw input blended into it would be a strip of untoned colour, and a light
// clamp against the raw input's brightness would darken what DLSS 5 brightened. So, with DLSS 5 (Dlss5Output: Cheeky's
// status block says NR is on, for this view), the repair rebuilds in DLSS 5's tones:
//  1. the tone pass (kToneShader, before the blend, one group per 8x8 output tile) pairs every output pixel that the
//     repair leaves alone (its render texel's age at or past the repair window: not uncovered, so DLSS 5's value there
//     is DLSS 5's rendering of the same world) with the current frame's input at its unjittered position (bilinear),
//     in log2 space per channel (a multiplicative, perceptual space: an exposure or gain is an offset, a gamma or
//     contrast curve a slope). Pixels whose input footprint holds an edge (its four texels' lumas apart by more than
//     TONE_EDGE: the bilinear sample mixes two surfaces DLSS 5 keeps sharp) are left out. It fits log2 luma out = a +
//     b * log2 luma in over the tile, keeps the pixels within TONE_GATE (half a stop) of that fit (antialiasing, a
//     strut's trail, specular, DLSS 5's own detail), and stores the inliers' per-channel least-squares sums (n, sum x,
//     sum y, sum x^2, sum x*y). Only tiles a blend group reads are fitted (kListShader's tone list: within 3 tiles of
//     a group that can change a pixel); the others keep old, unread sums;
//  2. the blend (DREP_TONE) adds the sums of the 3x3 tiles around its tile and of the 7x7 (24 and 56 output px) and
//     fits per channel log2 out = a + b * log2 in for each, the slope shrunk toward 1 when the inputs span little
//     (TONE_SHRINK: a tile of one colour fixes a gain, not a curve; b clamped to 0.25..4). A value goes through the
//     3x3 fit when it lies within that window's inputs (mean +- 2 sigma + TONE_REACH, log2), else the 7x7's: never
//     extrapolated (beside a wide strip the 3x3 window may hold only the occluder, whose colour says nothing about the
//     world's; the WARP test's mean error stays under 1 %). The repaired pixel's current-frame sample (and clip mode's
//     colour box) goes through it, and the light clamp's reference (the brightest input texel around) too: the clamp
//     never darkens what DLSS 5 brightened. No transfer covers the value: the pixel is left as DLSS 5 made it (no
//     repair, no clamp).
// Without DLSS 5 nothing of this runs: the plain blend is compiled from the same source without DREP_TONE (the tone
// code is preprocessed away, its bytecode holds none of it) and no tone pass is dispatched.
#define DREP_TONE_DEFS                                                                                          \
  "#define DREP_TONE_TILE struct ToneTile { float n; float3 sx; float3 sy; float3 sxx; float3 sxy; };\n"        \
  "#define TONE_MIN 8.0\n"                                                                                     \
  "#define TONE_GATE 0.5\n"                                                                                    \
  "#define TONE_SHRINK 0.01\n"                                                                                 \
  "#define TONE_EDGE 1.25\n"                                                                                   \
  "#define TONE_REACH 0.35\n"                                                                                  \
  "#define TONE_SLOPE(vx, cxy) clamp(1.0 + ((cxy) - (vx)) / ((vx) + TONE_SHRINK), 0.25, 4.0)\n"
constexpr uint32_t kToneTileBytes = 52;  // DREP_TONE_TILE (13 floats)
inline const char kToneShader[] = DREP_CBUF DREP_SHARED DREP_TONE_DEFS DREP_INPUT_POS R"(
#ifdef DREP_INPLACE
RWTexture2D<float4> gOut : register(u0);  // DLSS 5's output, read only (typed UAV load)
#else
Texture2D<float4> gOld : register(t0);    // the copy of DLSS 5's output (origin 0)
#endif
Texture2D<float4> gColor : register(t1);
Texture2D<uint> gAge : register(t2);      // this frame's ages
DREP_TONE_TILE
RWStructuredBuffer<ToneTile> gToneOut : register(u1);
#ifdef DREP_TILE_LIST
RWStructuredBuffer<uint> gList : register(u2);  // the tiles a blend group reads (kListShader, DREP_LIST_TONE)
Buffer<uint> gListN : register(t3);             // the lists' counts (ListCounts; the tone list's is [1])
#define DREP_LIST_SLOT 1u
#endif
groupshared float gsR[64 * 13];
float3 ColorAt(int2 t) { return gColor.Load(int3(gColorBase + clamp(t, int2(0, 0), gSize - 1), 0)).rgb; }
float LumaT(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
// The group's sum of k floats per thread (gsR[gi * 13 + j]): the tree's steps 32, 16 and 8 in group memory (every
// thread passes every barrier), leaving 8 partial sums in gsR[0..7]; Sum8 adds them as the steps 4, 2 and 1 of the same
// tree would (efficiency round 2026-12-05: 3 barriers fewer a reduction; the same additions in the same order).
void Reduce(uint gi, uint k) {
  [unroll] for (uint s = 32u; s > 4u; s >>= 1u) {
    if (gi < s)
      for (uint j = 0u; j < k; ++j) gsR[gi * 13u + j] += gsR[(gi + s) * 13u + j];
    GroupMemoryBarrierWithGroupSync();
  }
}
float Sum8(uint j) {
  const float b0 = gsR[j] + gsR[52u + j], b1 = gsR[13u + j] + gsR[65u + j];
  const float b2 = gsR[26u + j] + gsR[78u + j], b3 = gsR[39u + j] + gsR[91u + j];
  const float c0 = b0 + b2, c1 = b1 + b3;
  const float d = c0 + c1;
  return d;
}
[numthreads(8, 8, 1)]
void main(uint3 gidRaw : SV_GroupID, uint3 gt : SV_GroupThreadID, uint gi : SV_GroupIndex) {
  DREP_GROUP_OF(gidRaw, gt)
  bool valid = false;
  float3 x = 0.0, y = 0.0;
  float xl = 0.0, yl = 0.0;
  if (id.x < (uint)gOutSize.x && id.y < (uint)gOutSize.y) {
#ifdef DREP_INPLACE
    const float3 o = gOut[gOutBase + int2(id.xy)].rgb;
#else
    const float3 o = gOld.Load(int3(id.xy, 0)).rgb;
#endif
    const float2 s = InputPos(RenderPos(id.xy));  // the input's texel-centre space (as the blend)
    const int2 b = int2(floor(s));
    const float2 f = s - float2(b);
    const float3 c00 = ColorAt(b), c10 = ColorAt(b + int2(1, 0)), c01 = ColorAt(b + int2(0, 1)), c11 = ColorAt(b + int2(1, 1));
    const float3 c = lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);
    const int2 c0 = clamp(int2(floor(s + 0.5)), int2(0, 0), gSize - 1);
    const uint a = AGE_OF(gAge.Load(int3(c0, 0)));
    const float li = LumaT(c), lo = LumaT(o);
    // An edge in the input's footprint (its texels' lumas apart by more than TONE_EDGE): the bilinear sample mixes two
    // surfaces DLSS 5 keeps apart; not a pair of the same colour.
    const float4 l4 = float4(LumaT(c00), LumaT(c10), LumaT(c01), LumaT(c11));
    const float lmin = min(min(l4.x, l4.y), min(l4.z, l4.w)), lmax = max(max(l4.x, l4.y), max(l4.z, l4.w));
    valid = a >= max(gFlatFrames, gFrames) && li > 1e-5 && lo > 1e-5 && lmax <= TONE_EDGE * lmin + 1e-5 && all(c >= 0.0) &&
            all(o >= 0.0) && all(c < 65504.0) && all(o < 65504.0);
    if (valid) {
      x = log2(max(c, 1e-5)), y = log2(max(o, 1e-5));
      xl = log2(li), yl = log2(lo);
    }
  }
  const uint B = gi * 13u;
  // Pass 1: the luma fit over every valid pixel of the tile.
  gsR[B + 0u] = valid ? 1.0 : 0.0, gsR[B + 1u] = xl, gsR[B + 2u] = yl, gsR[B + 3u] = xl * xl, gsR[B + 4u] = xl * yl;
  GroupMemoryBarrierWithGroupSync();
  Reduce(gi, 5u);
  const float n1 = Sum8(0u), s1 = Sum8(1u), s2 = Sum8(2u), s3 = Sum8(3u), s4 = Sum8(4u);  // (every thread)
  float a1 = 0.0, b1 = 1.0;
  if (n1 >= 1.0) {
    const float mx = s1 / n1, my = s2 / n1;
    b1 = TONE_SLOPE(max(s3 / n1 - mx * mx, 0.0), s4 / n1 - mx * my);
    a1 = my - b1 * mx;
  }
  GroupMemoryBarrierWithGroupSync();  // every thread read the sums before they are overwritten
  // Pass 2: the inliers' per-channel sums.
  const bool inl = valid && abs(yl - (a1 + b1 * xl)) <= TONE_GATE;
  const float w = inl ? 1.0 : 0.0;
  gsR[B + 0u] = w;
  [unroll] for (uint k = 0u; k < 3u; ++k) {
    gsR[B + 1u + k] = w * x[k], gsR[B + 4u + k] = w * y[k], gsR[B + 7u + k] = w * x[k] * x[k], gsR[B + 10u + k] = w * x[k] * y[k];
  }
  GroupMemoryBarrierWithGroupSync();
  Reduce(gi, 13u);
  const int2 nt = (gOutSize + 7) / 8;
  if (gi == 0u && all(int2(gid.xy) < nt)) {  // (a spare group of the indirect grid has no tile)
    ToneTile t;
    t.n = Sum8(0u);
    t.sx = float3(Sum8(1u), Sum8(2u), Sum8(3u)), t.sy = float3(Sum8(4u), Sum8(5u), Sum8(6u));
    t.sxx = float3(Sum8(7u), Sum8(8u), Sum8(9u)), t.sxy = float3(Sum8(10u), Sum8(11u), Sum8(12u));
    gToneOut[int(gid.y) * nt.x + int(gid.x)] = t;
  }
}
)";

// Pass 2 (output resolution, one thread an output pixel of the view): the blend.
// Every lookup of the render texels (the ages, the ring, the emitter mask) is made at the
// output pixel's jittered input position, as the Catmull-Rom sample; the weight is the ages' weights interpolated
// bilinearly between the render texels (no render-resolution steps at the window's ends). A cut (the age pass's
// count) repairs nothing; the light clamp acts only where an emitter was lit lately (F_EMITTER_AGES: the emitter age).
// DREP_INPLACE reads DLSS's output in place (a typed UAV load: the device loads its format,
// InPlaceBlendOk) instead of from a copy (each thread reads only its own pixel before it writes it); the tiles (t6)
// skip Repair() and the light clamp where their bits are clear; the clamp's 4x4 lumas come from group memory.
inline const char kBlendShader[] = DREP_CBUF DREP_DEPTH_FRONT DREP_SHARED DREP_TONE_DEFS DREP_INPUT_POS R"(
#ifndef DREP_INPLACE
Texture2D<float4> gOld : register(t0);   // the copy of DLSS's output (origin 0)
#endif
Texture2D<float4> gColor : register(t1);
Texture2D<uint> gAge : register(t2);
Texture2D<float> gMask : register(t3);  // this frame's dz (FRONT_SCALED only)
Texture2D<float> gLight : register(t4);  // flag 512: the exact emitter mask (emitters are left to DLSS and its injected motion)
Buffer<uint> gCut : register(t5);        // the age pass's count of uncovered texels (this frame)
Texture2D<uint> gTiles : register(t6);   // the age pass's tile bits (TILE_AGE, TILE_EMITTER)
)" DREP_LIT R"(
RWTexture2D<float4> gOut : register(u0);
#ifdef DREP_TONE
// The tone pass's per-tile sums (DREP_TONE_TILE, t7); the group's colour transfers (ToneFit), shared by
// its 64 pixels: [0] from the 3x3 tiles around its tile (24x24 output px), [1] from the 7x7 (56x56).
DREP_TONE_TILE
StructuredBuffer<ToneTile> gTone : register(t7);
groupshared float gsTt[49 * 13];  // the 7x7 tiles' sums (row-major from -3,-3; zeros outside the view)
groupshared float3 gsTa[2], gsTb[2], gsTm[2], gsTr[2];  // per window: a, b, the inputs' mean and reach (log2)
groupshared uint gsTok[2], gsToneNeed;
// Thread gi < 49 loads one of the 7x7 tiles around the group's.
void ToneLoad(uint gi, int2 t) {
  if (gi >= 49u) return;
  const int2 nt = (gOutSize + 7) / 8, q = t + int2(int(gi % 7u) - 3, int(gi / 7u) - 3);
  ToneTile s = (ToneTile)0;
  if (all(q >= 0) && all(q < nt)) s = gTone[q.y * nt.x + q.x];
  const uint o = gi * 13u;
  gsTt[o] = s.n;
  [unroll] for (uint k = 0u; k < 3u; ++k)
    gsTt[o + 1u + k] = s.sx[k], gsTt[o + 4u + k] = s.sy[k], gsTt[o + 7u + k] = s.sxx[k], gsTt[o + 10u + k] = s.sxy[k];
}
// Thread 0: both windows' fits (per channel log2 out = a + b * log2 in) and the input range each one covers (its mean
// +- 2 sigma + TONE_REACH): a transfer is used only inside it, never extrapolated (an occluder's colour beside the strip
// says nothing about the world's).
void ToneFit() {
  [unroll] for (uint w = 0u; w < 2u; ++w) {
    float n = 0.0;
    float3 sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    for (uint i = 0u; i < 49u; ++i) {
      if (w == 0u && (abs(int(i % 7u) - 3) > 1 || abs(int(i / 7u) - 3) > 1)) continue;
      const uint o = i * 13u;
      n += gsTt[o];
      sx += float3(gsTt[o + 1u], gsTt[o + 2u], gsTt[o + 3u]), sy += float3(gsTt[o + 4u], gsTt[o + 5u], gsTt[o + 6u]);
      sxx += float3(gsTt[o + 7u], gsTt[o + 8u], gsTt[o + 9u]), sxy += float3(gsTt[o + 10u], gsTt[o + 11u], gsTt[o + 12u]);
    }
    gsTok[w] = n >= TONE_MIN ? 1u : 0u;
    const float m = max(n, 1.0);
    const float3 mx = sx / m, my = sy / m, vx = max(sxx / m - mx * mx, 0.0);
    const float3 b = TONE_SLOPE(vx, sxy / m - mx * my);
    gsTa[w] = my - b * mx, gsTb[w] = b, gsTm[w] = mx, gsTr[w] = 2.0 * sqrt(vx) + TONE_REACH;
  }
}
// The transfer of a colour (per channel: the 3x3 fit where it covers the value, else the 7x7's); ok false when neither
// does (no transfer known: the caller leaves DLSS 5's pixel alone). Below 1e-5 linear to 0.
float3 Tone(float3 c, out bool ok) {
  ok = true;
  float3 r = 0.0;
  [unroll] for (uint k = 0u; k < 3u; ++k) {
    const float x = log2(max(c[k], 1e-5));
    uint w = 2u;
    if (gsTok[1] != 0u && abs(x - gsTm[1][k]) <= gsTr[1][k]) w = 1u;
    if (gsTok[0] != 0u && abs(x - gsTm[0][k]) <= gsTr[0][k]) w = 0u;
    if (w == 2u) ok = false;
    else r[k] = exp2(gsTa[w][k] + gsTb[w][k] * x) * saturate(c[k] * 1e5);
  }
  return r;
}
#endif
float CR(float x) {  // Catmull-Rom weight
  x = abs(x);
  return x < 1.0 ? (1.5 * x - 2.5) * x * x + 1.0 : (x < 2.0 ? ((-0.5 * x + 2.5) * x - 4.0) * x + 2.0 : 0.0);
}
// The weight of one render texel's age: flat backgrounds (sea, cloud, haze: DLSS never drops the copies there, they come
// back once the window ends) full weight up to gFlatFrames with a 4-frame fade at its end; else the short window, fading.
float AgeWeight(uint a, bool flat) {
  if (flat && gFlatFrames > gFrames) return saturate((float(gFlatFrames) - float(a)) / 4.0);
  return a < gFrames ? 1.0 - float(a) / float(gFrames) : 0.0;
}
// The edge repair of one output pixel: false where it does not act.
bool Repair(float2 p, float4 old, bool cut, out float3 res) {
  res = old.rgb;
  const float2 s = InputPos(p);
  const int2 b = int2(floor(s));
  const float2 f = s - float2(b);
  // The ages of the bilinear footprint; the youngest texel is the world the pixel shows (the depth reference).
  int2 t4[4] = {b, b + int2(1, 0), b + int2(0, 1), b + int2(1, 1)};
  uint a4[4];
  uint amin = 255u;
  const int2 c0 = clamp(int2(floor(s + 0.5)), int2(0, 0), gSize - 1);  // the nearest render texel
  int2 young = c0;  // on a tie
  [unroll] for (int k = 0; k < 4; ++k) {
    t4[k] = clamp(t4[k], int2(0, 0), gSize - 1);
    a4[k] = AGE_OF(gAge.Load(int3(t4[k], 0)));
    if (a4[k] < amin) { amin = a4[k]; young = t4[k]; }
  }
  if (amin >= max(gFlatFrames, gFrames) || cut) return false;
  // An emitter (plume, light): left to DLSS and its injected motion (flag 512: only while the lights' motion is
  // injected). The mask covers the whole sprite of an additive draw, so only its lit texels count (brighter than the ring
  // around them, as the injection decides).
  if ((gFlags & F_LEAVE_LIT_EMITTERS) && gLight.Load(int3(gColorBase + c0, 0)) > 0.5) {
    if (LitAt(c0)) return false;
  }
  const float zref = gMask.Load(int3(young, 0));
#define FG(t) FRONT_SCALED(gMask.Load(int3(t, 0)), zref)
  // The ring within a render pixel of a nearer object is left to DLSS: there its output blends strut and world on purpose
  // (antialiasing); the trail lies beyond it.
  // Feather: a render pixel further out the repair acts at half weight (softer steps where it meets DLSS's edge).
  float feather = 1.0;
  [unroll] for (int ey = -2; ey <= 2; ++ey)
    [unroll] for (int ex = -2; ex <= 2; ++ex)
      if (FG(clamp(b + int2(ex, ey), int2(0, 0), gSize - 1))) {
        if (abs(ex) <= 1 && abs(ey) <= 1) return false;
        feather = 0.5;
      }
  float w = gStrength * feather;  // its age curve below, once flatness is known
  float3 cur = 0.0;
  {
    float3 acc = 0.0;
    float wsum = 0.0;
    [unroll] for (int j = -1; j <= 2; ++j)
      [unroll] for (int i = -1; i <= 2; ++i) {
        int2 t = clamp(b + int2(i, j), int2(0, 0), gSize - 1);
        float k = CR(float(i) - f.x) * CR(float(j) - f.y);
        if (FG(t)) continue;  // world texels only (an excluded texel's Inf / NaN never reaches acc)
        acc += k * gColor.Load(int3(gColorBase + t, 0)).rgb;
        wsum += k;
      }
    if (wsum < 0.05) return false;  // no world texel near: leave DLSS's
    cur = max(acc / wsum, 0.0);
#ifdef DREP_TONE
    bool toneOk;
    cur = Tone(cur, toneOk);  // the current frame as DLSS 5 would show it
    if (!toneOk) return false;  // no transfer known for this colour here: left as DLSS 5 made it
#endif
    {  // flat: the 4x4 world texels within 6 % of their mean luminance
      float l1 = 0.0, l2 = 0.0, ln = 0.0;
      [unroll] for (int fj = -1; fj <= 2; ++fj)
        [unroll] for (int fi = -1; fi <= 2; ++fi) {
          int2 t = clamp(b + int2(fi, fj), int2(0, 0), gSize - 1);
          if (FG(t)) continue;
          float l = dot(gColor.Load(int3(gColorBase + t, 0)).rgb, float3(0.2126, 0.7152, 0.0722));
          l1 += l; l2 += l * l; ln += 1.0;
        }
      bool flat = false;
      if (ln >= 4.0) {
        l1 /= ln;
        flat = sqrt(max(l2 / ln - l1 * l1, 0.0)) <= 0.06 * l1 + 1e-5;
      }
      // The ages' weights, bilinear between the render texels (all four are world: the ring above).
      const float wa = lerp(lerp(AgeWeight(a4[0], flat), AgeWeight(a4[1], flat), f.x),
                            lerp(AgeWeight(a4[2], flat), AgeWeight(a4[3], flat), f.x), f.y);
      if (wa <= 0.0) return false;
      w *= wa;
    }
    if (gFlags & F_CLIP) {
      // Clip mode: DLSS's output kept where it agrees with the current frame's world around the pixel (its
      // antialiasing stays), clipped into that world's colour box (mean +- sigma of the 3x3 world texels, as TAA's
      // variance clipping) where it carries another colour (the strut's history). Around the nearest texel c0.
      float3 m1 = 0.0, m2 = 0.0;
      float n = 0.0;
      [unroll] for (int y = -1; y <= 1; ++y)
        [unroll] for (int x = -1; x <= 1; ++x) {
          int2 t = clamp(c0 + int2(x, y), int2(0, 0), gSize - 1);
          if (FG(t)) continue;
          float3 v = gColor.Load(int3(gColorBase + t, 0)).rgb;
          m1 += v; m2 += v * v; n += 1.0;
        }
      if (n < 2.0) return false;
      m1 /= n;
      float3 sig = sqrt(max(m2 / n - m1 * m1, 0.0));
      float3 hi = m1 + sig;
#ifdef DREP_TONE
      bool hiOk, m1Ok;
      hi = Tone(hi, hiOk), m1 = Tone(m1, m1Ok);  // the box in DLSS 5's tones (old is DLSS 5's)
      if (!hiOk || !m1Ok) return false;
#endif
      float3 d = old.rgb - m1;
      float3 ext = max(hi - m1, 1e-5);
      float3 rr = abs(d) / ext;
      float k = max(rr.x, max(rr.y, rr.z));
      cur = k > 1.0 ? m1 + d / k : old.rgb;  // clip toward the mean (AABB clip)
    }
  }
  if (gFlags & F_PAINT) cur = float3(1.0, 0.0, 1.0);  // paint (diagnosis): magenta where mode 1 acts, at its weight
  res = lerp(old.rgb, cur, w);
  return true;
}

float Luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
// The light clamp's input lumas, loaded once per group when one of its pixels needs the clamp (16 colour loads a pixel
// became about 2): the render texels under the group's 4x4 windows (base - 1 .. base + 2) with one to spare on each
// side. A window outside it (float rounding; a ratio above about 1.3) reads the colour directly: the same values.
groupshared float gsL[16 * 16];
groupshared uint gsNeed;
int2 ClampBase(uint2 i) { return int2(floor(InputPos(RenderPos(i)))); }
#ifdef DREP_TILE_LIST
RWStructuredBuffer<uint> gList : register(u1);  // the tiles where a pixel can change (kListShader)
Buffer<uint> gListN : register(t8);             // the lists' counts (ListCounts; the blend list's is [0])
#define DREP_LIST_SLOT 0u
#endif
[numthreads(8, 8, 1)]
void main(uint3 gidRaw : SV_GroupID, uint3 gt : SV_GroupThreadID, uint gi : SV_GroupIndex) {
  DREP_GROUP_OF(gidRaw, gt)
  if (gi == 0) gsNeed = 0;
#ifdef DREP_TONE
  if (gi == 0) gsToneNeed = 0;
#endif
  GroupMemoryBarrierWithGroupSync();
  const bool inside = id.x < (uint)gOutSize.x && id.y < (uint)gOutSize.y;
  const float2 p = RenderPos(id.xy);  // render pixels, continuous
  const float2 s = InputPos(p);
  const int2 b = int2(floor(s));
  // The tile bits of the footprint's 2x2 texels (the ages Repair() reads, the emitter ages the clamp's gate reads).
  uint bits = 0u;
  if (inside)
    [unroll] for (int k = 0; k < 4; ++k) bits |= gTiles.Load(int3(clamp(b + int2(k & 1, k >> 1), int2(0, 0), gSize - 1) >> 3, 0));
  const bool clampMay = inside && gLightRatio > 0.0 && (!(gFlags & F_EMITTER_AGES) || (bits & TILE_EMITTER));
  if (clampMay) gsNeed = 1u;
#ifdef DREP_TONE
  if (inside && ((bits & TILE_AGE) || clampMay)) gsToneNeed = 1u;
#endif
  GroupMemoryBarrierWithGroupSync();
  int2 lb = int2(0, 0), le = int2(0, 0);  // the group's luma rectangle: origin, size (0: none)
  if (gsNeed) {
    const int2 b0 = ClampBase(gid.xy * 8u), b1 = ClampBase(gid.xy * 8u + 7u);
    lb = b0 - 2;
    le = b1 - b0 + 6;  // to b1 + 3
    if (le.x > 16 || le.y > 16) le = int2(0, 0);
    const uint lw = uint(le.x);
    for (uint k = gi; k < lw * uint(le.y); k += 64u) {
      const int2 t = lb + int2(uint2(k % lw, k / lw));
      gsL[k] = Luma(gColor.Load(int3(gColorBase + clamp(t, int2(0, 0), gSize - 1), 0)).rgb);
    }
  }
  GroupMemoryBarrierWithGroupSync();
#ifdef DREP_TONE
  if (gsToneNeed) ToneLoad(gi, int2(gid.xy));
  GroupMemoryBarrierWithGroupSync();
  if (gi == 0) {
    gsTok[0] = gsTok[1] = 0u;
    if (gsToneNeed) ToneFit();
  }
  GroupMemoryBarrierWithGroupSync();
#endif
  if (!inside || (!(bits & TILE_AGE) && !clampMay)) return;  // nothing can change this pixel
#ifdef DREP_INPLACE
  float4 old = gOut[gOutBase + int2(id.xy)];
#else
  float4 old = gOld.Load(int3(id.xy, 0));
#endif
  bool changed = false;
  // Light trails ([DLSS] EdgeRepairLights): a light that writes no motion of its own (formation lights, afterburner,
  // tracers) has its history moved with the background, and its past positions stay as dots. An output pixel brighter
  // than gLightRatio times the brightest input texel around its unjittered position (4x4, this frame) has no light
  // behind it now: it is brought down to that. The light where it is now is in this frame's input and stays.
  // With the emitter mask (F_EMITTER_AGES) only where an emitter was lit within EMITTER_WINDOW frames (the youngest emitter age
  // of the 2x2 texels around the position): elsewhere DLSS's own stabilisation (sun glints, specular) is kept.
  bool lightNear = true;
  if ((gFlags & F_EMITTER_AGES) && clampMay) {  // (no emitter in the footprint's tiles: not near, clampMay is false)
    uint e = 255u;
    [unroll] for (int k = 0; k < 4; ++k)
      e = min(e, EMITTER_AGE_OF(gAge.Load(int3(clamp(b + int2(k & 1, k >> 1), int2(0, 0), gSize - 1), 0))));
    lightNear = e < EMITTER_WINDOW;
  }
  if (clampMay && lightNear) {
    float lo = Luma(old.rgb);
    if (lo > 1e-4) {
      float m = 0.0;
      const int2 o = b - 1 - lb;  // the window's origin in the group's rectangle
      if (all(o >= 0) && all(o + 4 <= le)) {
        [unroll] for (int j = 0; j < 4; ++j)
          [unroll] for (int i = 0; i < 4; ++i)
            m = max(m, gsL[(o.y + j) * le.x + o.x + i]);
      } else {
        [unroll] for (int j = -1; j <= 2; ++j)
          [unroll] for (int i = -1; i <= 2; ++i)
            m = max(m, Luma(gColor.Load(int3(gColorBase + clamp(b + int2(i, j), int2(0, 0), gSize - 1), 0)).rgb));
      }
#ifdef DREP_TONE
      // The reference in DLSS 5's tones (never darken what DLSS 5 brightened); no transfer known: no clamp.
      bool mOk;
      const float3 mt = Tone(float3(m, m, m), mOk);
      m = mOk ? Luma(mt) : 1e30;
#endif
      float cap = m * gLightRatio + 1e-4;
      if (lo > cap) {
        old.rgb *= cap / lo;
        changed = true;
        if (gFlags & F_PAINT) old.rgb = float3(0.0, 1.0, 0.0);  // painted (diagnosis): green
      }
    }
  }
  float3 res;
  if ((bits & TILE_AGE) && Repair(p, old, gCut[0] > CUT_LIMIT, res)) {
    old.rgb = res;
    changed = true;
  }
  if (changed) gOut[gOutBase + int2(id.xy)] = old;
}
)";

// The tile lists (output resolution, one thread an 8x8 output tile, a group 8x8 tiles): which groups of the blend and
// of the tone pass can do anything, for their indirect dispatches (DREP_TILE_LIST). Most of the output is left alone in
// most frames (nothing uncovered, no emitter lit lately), and a group per tile of the four Quad Views outputs (about
// 150 000) cost about 80 us a pass even where each did nothing.
//  - The blend list: a tile whose pixels' footprints (the 2x2 render texels at their input positions, whose tiles'
//    bits the blend reads) can hold TILE_AGE, or TILE_EMITTER while the light clamp is on. A superset of the blend's
//    own test: every render tile under the tile's output pixels, one render texel wider on each side (RenderPos and
//    InputPos are monotonic). A group left out would have returned before writing (no pixel with TILE_AGE or
//    clampMay). Where the clamp acts without the emitter gate (no F_EMITTER_AGES) every tile can change: the caller
//    then dispatches every tile (ViewState::listAll) and this pass does not run.
//  - DREP_LIST_TONE, the tone list too: a tile within 3 tiles of a blend-list tile (a blend group loads the 7x7 tone
//    tiles around its own, and only when it has such a pixel). A tile left out keeps old sums no group reads.
// The group decides the blend-list test for its 8x8 tiles and a 3-tile halo (14x14) into group memory, then each
// thread appends its tile to the lists.
inline const char kListShader[] = DREP_CBUF DREP_INPUT_POS R"(
Texture2D<uint> gTiles : register(t0);              // the age pass's tile bits
AppendStructuredBuffer<uint> gBlendList : register(u0);
#ifdef DREP_LIST_TONE
AppendStructuredBuffer<uint> gToneList : register(u1);
#endif
groupshared uint gsNeed[14 * 14];
bool Need(int2 t, int2 nt) {
  if (any(t < 0) || any(t >= nt)) return false;
  const uint m = TILE_AGE | (gLightRatio > 0.0 ? TILE_EMITTER : 0u);
  const int2 o0 = t * 8, o1 = min(o0 + 7, gOutSize - 1);
  const int2 r0 = clamp(int2(floor(InputPos(RenderPos(uint2(o0))))) - 1, int2(0, 0), gSize - 1) >> 3;
  const int2 r1 = clamp(int2(floor(InputPos(RenderPos(uint2(o1))))) + 2, int2(0, 0), gSize - 1) >> 3;
  uint bits = 0u;
  for (int y = r0.y; y <= r1.y; ++y)
    for (int x = r0.x; x <= r1.x; ++x) bits |= gTiles.Load(int3(x, y, 0));
  return (bits & m) != 0u;
}
[numthreads(8, 8, 1)]
void main(uint3 gid : SV_GroupID, uint3 gt : SV_GroupThreadID, uint gi : SV_GroupIndex) {
  const int2 nt = (gOutSize + 7) / 8, base = int2(gid.xy) * 8 - 3;
  for (uint k = gi; k < 14u * 14u; k += 64u) gsNeed[k] = Need(base + int2(int(k % 14u), int(k / 14u)), nt) ? 1u : 0u;
  GroupMemoryBarrierWithGroupSync();
  const int2 t = int2(gid.xy * 8u + gt.xy);
  if (any(t >= nt)) return;
  const uint e = uint(t.x) | (uint(t.y) << 16);
  if (gsNeed[(gt.y + 3u) * 14u + gt.x + 3u]) gBlendList.Append(e);
#ifdef DREP_LIST_TONE
  uint used = 0u;
  [unroll] for (uint y = 0u; y < 7u; ++y)
    [unroll] for (uint x = 0u; x < 7u; ++x) used |= gsNeed[(gt.y + y) * 14u + gt.x + x];
  if (used) gToneList.Append(e);
#endif
}
)";
// The indirect arguments of the two lists from their counts (ListArgs on the GPU), for an output of more than kListRow
// tiles (below that the counts are copied into the arguments as they are: X = count, Y = 1).
inline const char kListArgsShader[] = R"(
Buffer<uint> gN : register(t0);      // the lists' counts (blend, tone)
RWBuffer<uint> gArgs : register(u0);  // two Dispatch argument triples (blend, tone)
[numthreads(2, 1, 1)]
void main(uint3 t : SV_GroupThreadID) {
  const uint n = gN[t.x];
  gArgs[t.x * 3u] = min(n, 65535u);
  gArgs[t.x * 3u + 1u] = (n + 65534u) / 65535u;
  gArgs[t.x * 3u + 2u] = 1u;
}
)";

// The scene meter ([DLSS] EdgeRepairLowLight, fix/day-gate 2026-12-04): one sample of DCS's colour (DLSS's Color input,
// scene-referred, before exposure) at the centre of each 8x8 render tile, its luminance's log2 clamped to
// [METER_LO, METER_HI] and summed as fixed point ((log2 - METER_LO) * METER_FIX) with the count (u0: [0] sum, [1]
// samples; cleared before the pass). The CPU reads it back two evaluations later (no wait) and makes the scene level the
// gate below compares (MeterLevel). A NaN / Inf / negative sample is skipped. One thread per tile, one atomic per group.
#define DREP_METER_LO -16
#define DREP_METER_HI 8
#define DREP_METER_FIX 64
inline const char kMeterShader[] = DREP_CBUF "#define METER_LO " DREP_STR(DREP_METER_LO) ".0\n#define METER_HI " DREP_STR(
    DREP_METER_HI) ".0\n#define METER_FIX " DREP_STR(DREP_METER_FIX) ".0\n" R"(
Texture2D<float4> gColor : register(t0);
RWBuffer<uint> gMeter : register(u0);
groupshared uint gsS, gsN;
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
  if (gi == 0) gsS = 0, gsN = 0;
  GroupMemoryBarrierWithGroupSync();
  const int2 t = int2(id.xy) * 8 + 4;
  if (all(t < gSize)) {
    const float l = dot(gColor.Load(int3(gColorBase + t, 0)).rgb, float3(0.2126, 0.7152, 0.0722));
    if (l == l && l >= 0.0 && l < 1e30) {
      const float v = clamp(log2(max(l, 1e-30)), METER_LO, METER_HI);
      InterlockedAdd(gsS, (uint)((v - METER_LO) * METER_FIX + 0.5));
      InterlockedAdd(gsN, 1u);
    }
  }
  GroupMemoryBarrierWithGroupSync();
  if (gi == 0 && gsN) {
    InterlockedAdd(gMeter[0], gsS);
    InterlockedAdd(gMeter[1], gsN);
  }
}
)";

// Injection (before DLSS, [DLSS] EdgeRepairInject, 0 = off): emitters that write no motion and no depth of their own
// (formation, navigation and strobe lights, afterburner flames), DCS's alpha effects and the cockpit glass's edges take
// the motion of the object they sit on. Which texels are emitters:
//  - F_INJ_EXACT_MASK, the exact emitter mask of the view: a mask texel lit above its ring (radius 3: brighter than
//    kLitRatio = 1.5 times the ring's mean, the same lit test as the age pass's LitEmitter and Repair());
//  - without it (no mask for the view this frame): the brightness fallback, a texel brighter than gInjRatio times the
//    ring's mean ([DLSS] EdgeRepairInject / 100, default 3) with at most 2 ring samples half as bright (a point or a
//    strip, not an area such as the sky behind a frame);
//  - flag 64 / 128: the alpha-effect and glass masks (they come with the emitter mask: FindViewMasks).
// An emitter texel takes the motion vector of a nearer texel (by gZRatio, or at its own depth: below) within the short
// reach in any direction, or further along the mask (the long reach, gReach): DLSS then carries the light's history with
// the aircraft instead of leaving it on the background. Everything else: DCS's vector.
// Output: the view's own copy of the MV texture (origin 0), handed to DLSS for this evaluation.
// Flag 256 ([DLSS] EdgeRepairLightMotion off): no light is an emitter (neither the emitter mask nor the brightness test);
// only the alpha effects (flag 64) and the cockpit glass's edges (flag 128) take their object's motion.
// Which neighbour:
//  - an emitter of the exact mask carries its own depth (the replay's SV_Position.z, the nearest emitter of the pixel):
//    among the nearer texels the one whose depth is closest to it is taken, and only within a factor 4 of it (a plume's
//    tip 30 m away against its aircraft 50 m away is 1.7x; a canopy strut at 1 m in front of an aircraft 200 m away is
//    200x: a distant light no longer takes the cockpit's motion);
//  - alpha effects come classified by draw (dmask::ClassifyAlphaDraw): attached ones (overwing vapour, LERX vortices,
//    model vapour cards) reach up to gReach along the mask, unknown kinds 8 render px, world-anchored ones (smoke,
//    exhaust, contrails) are not in the mask and keep DCS's camera-only motion;
//  - a glass edge takes only a texel not seen through the glass (the frame, the panel: cockpit), never the world behind
//    the canopy (a hill crest, a formation aircraft). The near plane is not known here, and the stencil does not tell:
//    the glass stamps COCKPIT (0x28) over the world it covers.
// The emitter's own depth and the reach:
//  - alpha effects carry their own depth too (the alpha-effect mask's .z, kFxDepthPsSrc: the nearest replayed effect
//    of the pixel) and take the same depth pick as the lights. An effect of an unknown kind is only ever given a texel
//    within the tight window below (never the cockpit's: a frame at 1 m beside smoke at 100 m is |log2| 6.6 away), and
//    without its depth it keeps DCS's vector;
//  - with the emitter's or effect's depth known, a neighbour within |log2(zs / ze)| <= 0.5 (a factor 1.41) is taken
//    when it is only slightly nearer than the background behind the emitter (1.05: taxi and landing lights, a hovering
//    helicopter, low formation, where the ground behind is within the 1.5x of EdgeRepairDepthRatio); the 1.5x rule
//    with the factor-4 window stays, and without a depth only the 1.5x rule;
//  - the reach (EdgeRepairInjectReach, and the short 8 px) scales with the view's render width (InjectReach): gReach
//    holds the long reach in its low 16 bits and the short one in its high 16 bits.
inline const char kInjectShader[] = DREP_CBUF DREP_DEPTH_FRONT R"(
Texture2D<float4> gColor : register(t0);
Texture2D<float> gDepth : register(t1);
Texture2D<float2> gMv : register(t2);
Texture2D<float2> gLight : register(t3);  // F_INJ_EXACT_MASK: the exact emitter mask (.x coverage, .y the emitter's own depth), at the colour's origin
Texture2D<float3> gPart : register(t4);   // flag 64: transmittance (1 = none) through DCS's alpha effects, .x attached, .y unknown
                                          // kind; .z the nearest effect's own depth x 2^15 (0 = none, or a 2-channel mask)
RWTexture2D<float2> gOut : register(u0);
)" DREP_LIT R"(
// A replayed alpha effect at least gPartThr percent opaque (wing vapour, LERX vortex): no motion of its own in DCS's vectors.
float3 PartT(int2 s) { return gPart.Load(int3(gColorBase + clamp(s, int2(0, 0), gSize - 1), 0)); }
bool Part(int2 s) { return (gFlags & F_INJ_ALPHA_FX) && 1.0 - PartT(s).x >= gPartThr * 0.01; }   // attached to an aircraft
bool PartU(int2 s) { return (gFlags & F_INJ_ALPHA_FX) && 1.0 - PartT(s).y >= gPartThr * 0.01; }  // of an unknown kind
float2 LM(int2 s) { return gLight.Load(int3(gColorBase + clamp(s, int2(0, 0), gSize - 1), 0)); }
Texture2D<float> gGlass : register(t5);  // flag 128: transmittance through the cockpit's glass (1 = none), same origin
float G(int2 s) { return gGlass.Load(int3(gColorBase + clamp(s, int2(0, 0), gSize - 1), 0)); }
// An edge of the cockpit glass (its tint steps by gGlassThr percent within 2 render px): it moves with the cockpit.
bool GlassEdge(int2 s) {
  if (!(gFlags & F_INJ_GLASS)) return false;
  const float t = G(s), th = gGlassThr * 0.01;
  const int2 d4[4] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
  [unroll] for (int k = 0; k < 4; ++k)
    [unroll] for (int r = 1; r <= 2; ++r)
      if (abs(G(s + d4[k] * r) - t) >= th) return true;
  return false;
}
bool OnGlass(int2 s) { return (gFlags & F_INJ_GLASS) && G(s) < 0.98; }
bool OnMask(int2 s) { return (!(gFlags & F_INJ_NO_LIGHTS) && LM(s).x >= 0.5) || Part(s) || OnGlass(s); }
float Z(int2 s) {
  float z = gDepth.Load(int3(gDepthBase + clamp(s, int2(0, 0), gSize - 1), 0));
  return (gFlags & F_DEPTH_NOT_INVERTED) ? 1.0 - z : z;
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (id.x >= (uint)gSize.x || id.y >= (uint)gSize.y) return;
  int2 p = int2(id.xy);
  float2 mv = gMv.Load(int3(gMvBase + p, 0));
  const bool lights = !(gFlags & F_INJ_NO_LIGHTS);
  // The masks first: with the exact mask the ring's lumas are read only on its lit texels.
  const float2 lm = (gFlags & F_INJ_EXACT_MASK) ? LM(p) : float2(0.0, 0.0);
  const bool ringNeeded = !(gFlags & F_INJ_EXACT_MASK) || (lights && lm.x > 0.5);
  float ring = 0.0;
  const float lc = ringNeeded ? LumaAt(p) : 0.0;
  uint bright = 0;  // ring samples as bright as half this texel: a light is a point or a strip (at most 2), the sky
  if (ringNeeded) {  // behind a frame or wing vapour is an area (more): those keep DCS's vector
    [unroll] for (int k = 0; k < 8; ++k) {
      const float l = LumaAt(p + kDir8[k] * 3);
      ring += l;
      if (l > 0.5 * lc) ++bright;
    }
  }
  bool lightEm = false, partEm = false, unknownEm = false, glassEm = false;
  float ze = 0.0;  // the emitter's / effect's own depth as reversed Z (0: none known, the first nearer texel is taken)
  if (gFlags & F_INJ_EXACT_MASK) {
    lightEm = ringNeeded && IsLit(lc, ring);
    const float3 pt = (gFlags & F_INJ_ALPHA_FX) ? PartT(p) : float3(1.0, 1.0, 0.0);
    partEm = (gFlags & F_INJ_ALPHA_FX) && 1.0 - pt.x >= gPartThr * 0.01;
    unknownEm = (gFlags & F_INJ_ALPHA_FX) && 1.0 - pt.y >= gPartThr * 0.01;
    glassEm = GlassEdge(p);
    if (lightEm && lm.y > 0.0) ze = (gFlags & F_DEPTH_NOT_INVERTED) ? 1.0 - lm.y : lm.y;
    else if ((partEm || unknownEm) && pt.z > 0.0) ze = (gFlags & F_DEPTH_NOT_INVERTED) ? 1.0 - pt.z * (1.0 / DEPTH_SCALE) : pt.z * (1.0 / DEPTH_SCALE);
  } else {  // the brightness fallback (no emitter mask for this view)
    lightEm = lights && lc > gInjRatio * ring * 0.125 + 1e-4 && bright <= 2u;
  }
  // An effect of an unknown kind alone, without its own depth: DCS's vector (it may be world-anchored, and the
  // nearer texel beside it may be the cockpit).
  const bool unknownOnly = unknownEm && !lightEm && !partEm && !glassEm;
  if ((lightEm || partEm || unknownEm || glassEm) && !(unknownOnly && ze <= 0.0)) {
    const float zc = Z(p);
    // Up to the short reach (8 render px at the reference width) in any direction; with the exact mask, further (up to
    // the long reach) along a direction only while the samples stay on the emitter (an afterburner plume carries its
    // aircraft's motion to its tip; a flare that left the aircraft does not touch it). An unknown kind alone: short.
    const int reachLong = (int)(gReach & 0xFFFFu), reachShort = (int)(gReach >> 16);
    const bool longReach = (gFlags & F_INJ_EXACT_MASK) && (lightEm || partEm || glassEm);
    const int reach = longReach ? reachLong : reachShort;
    const bool glassOnly = glassEm && !lightEm && !partEm && !unknownEm;  // a glass edge: cockpit texels only
    const bool pick = ze > 0.0;  // the candidate closest to the emitter's depth
    bool alive[8] = {true, true, true, true, true, true, true, true};
    bool found = false;
    // |log2(z / ze)| of the best so far, starting at the window: a factor 4 (the 1.5x rule), 1.41 for an unknown kind.
    float best = unknownOnly ? 0.5 : 2.0;
    float2 mvFound = mv;
    [loop] for (int r = 1; r <= reach && !(found && (!pick || best < 0.15)); r *= 2)
      [unroll] for (int k2 = 0; k2 < 8; ++k2) {
        if (!alive[k2] || (found && !pick)) continue;
        int2 s = clamp(p + kDir8[k2] * r, int2(0, 0), gSize - 1);
        const float zs = Z(s);
        const float d = pick ? abs(log2(max(zs, 1e-30) / ze)) : 0.0;
        // In front by EdgeRepairDepthRatio, or at the emitter's own depth and only slightly nearer than the
        // background behind it.
        const bool front = FRONT_RAW(zs, zc);
        const bool atEm = pick && d <= 0.5 && zs > zc * 1.05 + 1e-7;
        if (front || atEm) {
          if (glassOnly && OnGlass(s)) continue;  // the world seen through the glass
          if (pick) {
            if (d <= best) { best = d; mvFound = gMv.Load(int3(gMvBase + s, 0)); found = true; }
          } else {
            mvFound = gMv.Load(int3(gMvBase + s, 0));
            found = true;
          }
        } else if (r >= reachShort && !OnMask(s)) alive[k2] = false;
      }
    mv = mvFound;
  }
  gOut[p] = mv;
}
)";

struct Params {
  int32_t size[2], mvBase[2];
  float mvScale[2];
  uint32_t flags, frames;
  float ratio[2], jitter[2];
  int32_t colorBase[2], outBase[2], outSize[2];
  float strength;
  uint32_t flatFrames;  // [DLSS] EdgeRepairFlatFrames (0: off)
  int32_t depthBase[2];
  float zRatio;
  float lightRatio;  // [DLSS] EdgeRepairLights / 100 (0: off)
  float injRatio;    // [DLSS] EdgeRepairInject / 100: the brightness fallback's ratio (110..2000 %; the exact mask: kLitRatio)
  uint32_t reach;  // [DLSS] EdgeRepairInjectReach scaled by the view (InjectReach: long | short << 16)
  uint32_t partThr, glassThr;  // [DLSS] EdgeRepairParticles, EdgeRepairGlass
};
static_assert(sizeof(Params) == 112, "drep::Params layout");

// The low-light gate ([DLSS] EdgeRepairLowLight=1, fix/day-gate 2026-12-04). By day DLSS's own history is right where an
// object uncovers the world (bright, distinct colours: its colour check drops the stale history), and the repair's
// replacement (one frame at render resolution) is the worse image: the pilot saw a slight trail behind an aircraft
// taking off in daylight. The trail the repair exists for comes at dusk and at night. So with the gate the repair after
// DLSS (age pass, tone pass, blend, light clamp) runs only while the scene is dark:
//  - the level: the log-average luminance of DCS's colour (the meter pass, one sample per 8x8 render tile; the views'
//    means weighted by their samples, readings older than kMeterStaleSec dropped). Scene-referred, before DCS's
//    exposure: day ~0.07-0.2, dusk ~0.002, night ~0.0004 (A1_EXPOSURE.md). With quad views only the periphery views
//    count (REVIEW_R4 #6): they cover the whole field of view around the head, while the focus views (about 3/4 of the
//    samples) follow the gaze, so a level near the threshold would open and close the gate as the pilot looks from the
//    cockpit to the sky. Without a periphery reading (one view, or the class unknown) every view counts;
//  - open (repair) below EdgeRepairLowLightLevel / 100000 (default 0.01), closed above kOffRatio times that (0.02): the
//    band between keeps the state, so a scene near the threshold does not flicker between the two;
//  - a fade of kFadeSec between the states: the weight multiplies the repair's strength and divides the light clamp's
//    ratio (a weaker clamp), so the change is never a step. The first reading of a mission sets the state at once;
//  - weight 0 (closed): nothing of the repair runs and DLSS's output is left exactly as DLSS made it (the meter alone
//    runs, a few microseconds); the ages start over when it opens again.
//  - the meter blind (REVIEW_R4 #2, REVIEW_R5 #1): its readback is taken two evaluations later without waiting; a PC
//    where it never lands in time would keep the gate closed even at night. After kBlindReads failed reads in a row the
//    gate keeps its last known state while the last reading is less than kBlindHoldSec old (a readback that lands only
//    now and then, on a deep GPU queue, must not open the gate by day between two readings), and counts as open, as
//    without the meter (fading in), only when no reading landed for kBlindHoldSec (or none ever did).
// The injection before DLSS (lights, vapour, glass) is not gated. EdgeRepairLowLight=0 (the module's default): the
// repair always runs, as before; the meter runs to log the level. A live switch between the two modes fades over
// kFadeSec too (REVIEW_R4 #9): Always is the gate held open.
namespace gate {
constexpr double kFadeSec = 2.0;
constexpr double kOffRatio = 2.0;
constexpr double kLevelUnit = 1e-5;  // EdgeRepairLowLightLevel's unit
constexpr double kMeterStaleSec = 1.0;
// Failed or empty meter reads in a row (every view counts, one success resets) before the gate counts the meter as
// blind: ~1 s with quad views at 72 fps, ~4 s with one view at 60 fps.
constexpr uint32_t kBlindReads = 240;
// The age of the last reading below which a run of failed reads keeps the last state instead of going blind.
constexpr double kBlindHoldSec = 30.0;
// The weight's state: w -1 until the first reading (then 0 or 1 at once), open = the target of the fade.
struct State {
  double w = -1.0;
  bool open = false;
};
// One step of the gate: the level (scene log-average luminance), the open threshold, the seconds since the last step.
inline State Step(State s, double level, double on, double dtSec) {
  if (level < on) s.open = true;
  else if (level > on * kOffRatio) s.open = false;
  else if (s.w < 0.0) s.open = level < on * 1.41421356;  // the first reading inside the band: its nearer side
  const double target = s.open ? 1.0 : 0.0;
  if (s.w < 0.0) {
    s.w = target;
  } else {
    const double step = dtSec > 0.0 ? dtSec / kFadeSec : 0.0;
    s.w = s.w < target ? (std::min)(target, s.w + step) : (std::max)(target, s.w - step);
  }
  return s;
}
// The meter's fixed-point sum and count as a mean log2 luminance (false without samples).
inline bool MeterMean(uint32_t sum, uint32_t n, double* meanLog2) {
  if (!n) return false;
  *meanLog2 = static_cast<double>(sum) / static_cast<double>(n) / DREP_METER_FIX + DREP_METER_LO;
  return true;
}
// The views' readings into one scene level (2^ weighted mean log2), false when none is recent.
// focus: a quad views focus view (dlssv::Class 2); its reading counts only without a periphery reading.
struct Reading {
  double meanLog2 = 0.0;
  uint32_t n = 0;
  int64_t qpc = 0;
  bool focus = false;
};
// all (optional): the level over every view, focus included (for the log).
inline bool SceneLevel(const Reading* r, int count, int64_t now, int64_t freq, double* level, double* all = nullptr) {
  double sp = 0.0, wp = 0.0, sa = 0.0, wa = 0.0;
  for (int i = 0; i < count; ++i)
    if (r[i].n && r[i].qpc && static_cast<double>(now - r[i].qpc) <= kMeterStaleSec * static_cast<double>(freq)) {
      sa += r[i].meanLog2 * r[i].n, wa += r[i].n;
      if (!r[i].focus) sp += r[i].meanLog2 * r[i].n, wp += r[i].n;
    }
  if (wa <= 0.0) return false;
  *level = wp > 0.0 ? std::exp2(sp / wp) : std::exp2(sa / wa);
  if (all) *all = std::exp2(sa / wa);
  return true;
}
// The gate's controller (render thread): the state, the last step's time, the meter's failed reads in a row, the time
// of the last reading (0: none yet).
struct Ctl {
  State s;
  int64_t qpc = 0;
  uint32_t miss = 0;
  int64_t lastOk = 0;
  bool blind = false;
};
// One meter read at now (QPC ticks, freq per second): 1 a reading, 0 none due yet (no meter, its first two
// evaluations), -1 failed (still in flight, Map failed, or no valid sample). Blind: kBlindReads failed in a row and no
// reading for kBlindHoldSec (or never one).
inline void Read(Ctl& c, int r, int64_t now, int64_t freq) {
  if (r > 0) {
    c.miss = 0, c.blind = false, c.lastOk = now;
    return;
  }
  if (r < 0 && c.miss < kBlindReads) ++c.miss;
  if (c.miss >= kBlindReads)
    c.blind = !c.lastOk || static_cast<double>(now - c.lastOk) > kBlindHoldSec * static_cast<double>(freq);
}
// The weight for one evaluation: -1 while nothing is known (Low light only: counted as closed by the caller; Always:
// full, as without the gate). Always (lowLight false) or a blind meter: the gate held open, fading in from where it
// was (a live switch from Low light only fades over kFadeSec); Low light only: one Step with the level when there is
// one, else the last state kept (a fade under way goes on to its end).
inline double Weight(Ctl& c, bool lowLight, bool haveLevel, double level, double on, double dtSec) {
  if (!lowLight || c.blind) {
    if (c.s.w < 0.0) {
      // Always from the start: full (a later switch to Low light only fades from there). Blind before any reading:
      // from closed, as the caller counted it, fading in.
      c.s = State{lowLight ? 0.0 : 1.0, true};
    } else {
      c.s.open = true;
      c.s.w = (std::min)(1.0, c.s.w + (dtSec > 0.0 ? dtSec / kFadeSec : 0.0));
    }
    return c.s.w;
  }
  if (haveLevel) {
    c.s = Step(c.s, level, on, dtSec);
  } else if (c.s.w >= 0.0 && dtSec > 0.0) {
    const double target = c.s.open ? 1.0 : 0.0, step = dtSec / kFadeSec;
    c.s.w = c.s.w < target ? (std::min)(target, c.s.w + step) : (std::max)(target, c.s.w - step);
  }
  return c.s.w;
}
// The repair's strength and the light clamp's ratio under weight w (w 1: as they are, bit for bit).
inline void Apply(double w, float* strength, float* lightRatio) {
  if (w >= 1.0) return;
  *strength = static_cast<float>(*strength * w);
  if (*lightRatio > 0.f) *lightRatio = w > 1e-3 ? static_cast<float>(*lightRatio / w) : 1e30f;
}
}  // namespace gate

template <class T>
inline void Rel(T*& p) {
  if (p) p->Release(), p = nullptr;
}

// A view of one of DCS's textures, kept while the texture is the same: the view holds a reference on it, so the
// texture (and its address) cannot change under it. Recreated only when DCS hands another texture.
struct ViewCache {
  ID3D11Resource* res = nullptr;  // identity only (the view holds the reference)
  ID3D11ShaderResourceView* srv = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  D3D11_TEXTURE2D_DESC desc{};
};
inline void FreeCache(ViewCache& c) {
  Rel(c.srv), Rel(c.uav);
  c.res = nullptr;
  c.desc = D3D11_TEXTURE2D_DESC{};
}

// One DLSS feature's state (a slot, by its handle).
struct ViewState {
  ID3D11Texture2D* age[2] = {};
  ID3D11ShaderResourceView* ageSrv[2] = {};
  ID3D11UnorderedAccessView* ageUav[2] = {};
  // This frame's and the previous frame's depth as reversed Z times 2^15 (R16_FLOAT, DREP_DEPTH_FRONT), indexed like age.
  ID3D11Texture2D* dz[2] = {};
  ID3D11ShaderResourceView* dzSrv[2] = {};
  ID3D11UnorderedAccessView* dzUav[2] = {};
  // The age pass's count of uncovered texels (one R32_UINT each, indexed like age): the camera-cut guard.
  ID3D11Buffer* cut[2] = {};
  ID3D11ShaderResourceView* cutSrv[2] = {};
  ID3D11UnorderedAccessView* cutUav[2] = {};
  // The age pass's 8x8 tile marks (R8_UINT, TileCount of the render size).
  ID3D11Texture2D* tiles = nullptr;
  ID3D11ShaderResourceView* tilesSrv = nullptr;
  ID3D11UnorderedAccessView* tilesUav = nullptr;
  uint32_t w = 0, h = 0;
  int cur = 0;
  int64_t lastQpc = 0;   // the last repaired evaluation (history gap test)
  bool havePrev = false;
  bool ageValid = false;  // age[cur] holds the last frame's ages
  // f7 VRAM ([DLSS] EdgeRepairParkAfter): evaluations in a row the low-light gate left closed, and whether the repair's
  // own textures (ages, depth copies, cut counts, tiles, output copy, tone sums, tile lists) are freed for that run
  // (Park; made again by Unpark when the gate opens: the history starts over then anyway).
  uint32_t closedN = 0;
  bool parked = false;
  // Injection: the feature's own MV copy (DCS's MV format), handed to DLSS.
  ID3D11Texture2D* inj = nullptr;
  ID3D11UnorderedAccessView* injUav = nullptr;
  uint32_t injW = 0, injH = 0;
  DXGI_FORMAT injFmt = DXGI_FORMAT_UNKNOWN;
  // The copy of DLSS's output the blend reads (per feature: the focus and periphery outputs differ in size): only where
  // the device cannot load the output's format from a UAV (InPlaceBlendOk; else the blend reads it in place).
  int inPlace = -1;  // the decision for inPlaceFmt (-1: not made yet)
  DXGI_FORMAT inPlaceFmt = DXGI_FORMAT_UNKNOWN;
  ID3D11Texture2D* old = nullptr;
  ID3D11ShaderResourceView* oldSrv = nullptr;
  uint32_t oldW = 0, oldH = 0;
  DXGI_FORMAT oldFmt = DXGI_FORMAT_UNKNOWN;
  // Views of DCS's textures for this feature (Before and After share them).
  ViewCache color, mv, depth, out;
  const void* handle = nullptr;
  uint64_t used = 0;
  int64_t lastUse = 0;  // QPC of its last evaluation: a slot idle for 2 s gives its textures back
  // The tone pass's per-tile sums (DLSS 5 only; kToneTileBytes each, TileCount of the output size).
  ID3D11Buffer* tone = nullptr;
  ID3D11ShaderResourceView* toneSrv = nullptr;
  ID3D11UnorderedAccessView* toneUav = nullptr;
  uint32_t toneN = 0;
  // The tile lists (kListShader; EnsureList, for an output of listN tiles): the blend's [0] and the tone pass's [1]
  // lists, written each frame (append views for the list pass, plain views for the passes reading them), and [2] every
  // tile in order (made once: the frames where every tile can change); their indirect arguments (two Dispatch argument
  // triples, blend then tone: args counted each frame, argsAll the whole output).
  ID3D11Buffer* list[3] = {};
  ID3D11UnorderedAccessView* listApp[2] = {};
  ID3D11UnorderedAccessView* listUav[3] = {};
  ID3D11Buffer *args = nullptr, *argsAll = nullptr;
  // The lists' counts the tone pass and the blend read (gListN: blend, tone): counts written each frame, countsAll
  // the whole output; for more than kListRow tiles, argsCs turns counts into args (argsUav).
  ID3D11Buffer *counts = nullptr, *countsAll = nullptr;
  ID3D11ShaderResourceView *countsSrv = nullptr, *countsAllSrv = nullptr;
  ID3D11UnorderedAccessView* argsUav = nullptr;
  ID3D11ComputeShader* argsCs = nullptr;
  uint32_t listN = 0;
  uint32_t loggedGen = 0;  // the mission generation its 'first view' line was logged in (0: not yet)
  // The scene meter (kMeterShader): its sum and count (2 x R32_UINT) and three staging copies read back two
  // evaluations later without waiting (meterN: evaluations metered since the buffers were made).
  ID3D11Buffer* meter = nullptr;
  ID3D11UnorderedAccessView* meterUav = nullptr;
  ID3D11Buffer* meterStage[3] = {};
  uint64_t meterN = 0;
};

// Config (worker), counters (any thread). g_on: the repair pass (After, [DLSS] EdgeRepair) runs; g_injOn: the injection
// pass (Before: [DLSS] EdgeRepairLightMotion, EdgeRepairParticles, EdgeRepairGlass) runs. Each without the other.
inline std::atomic<bool> g_on{false};
inline std::atomic<bool> g_injOn{false};
// The passes' tunings: the [DLSS] values (dlss_keys.h), each clamped when it was set.
using Tuning = ::dkeys::Values;
// The tunings as one snapshot: the worker stores them together (dlssv::Tick), a load is consistent (no mix of two
// ticks' values within one load; After, Before and EvalHook each load once, and the values only change on an ini
// edit). A sequence lock over atomic fields: one writer (the worker; the tests on their own thread), readers retry
// while a store is in progress (a dozen ints, about once a second). Race-free in the C++ memory model: every field is
// an atomic, the sequence orders.
class TuningBox {
 public:
  static constexpr int kN = ::dkeys::kCount;
  TuningBox() { Store(Tuning{}); }
  void Store(const Tuning& t) {
    int v[kN];
    for (int i = 0; i < kN; ++i) v[i] = t[static_cast<::dkeys::Id>(i)];
    const uint32_t s0 = seq_.load(std::memory_order_relaxed);
    seq_.store(s0 + 1, std::memory_order_relaxed);  // odd: a store in progress
    std::atomic_thread_fence(std::memory_order_release);
    for (int i = 0; i < kN; ++i) f_[i].store(v[i], std::memory_order_relaxed);
    seq_.store(s0 + 2, std::memory_order_release);
  }
  Tuning Load() const {
    int v[kN];
    for (;;) {
      const uint32_t s0 = seq_.load(std::memory_order_acquire);
      if (s0 & 1u) {
        YieldProcessor();
        continue;
      }
      for (int i = 0; i < kN; ++i) v[i] = f_[i].load(std::memory_order_relaxed);
      std::atomic_thread_fence(std::memory_order_acquire);
      if (seq_.load(std::memory_order_relaxed) == s0) break;
    }
    Tuning t;
    for (int i = 0; i < kN; ++i) t.Set(static_cast<::dkeys::Id>(i), v[i]);  // (stored clamped: Set keeps them as they are)
    return t;
  }

 private:
  std::atomic<uint32_t> seq_{0};
  std::atomic<int> f_[kN] = {};
};
inline TuningBox g_tuning;
// The light clamp's ratio when on (EdgeRepairLights > 0): at least 1.1x (the key itself allows 1..109 percent, read
// as 110).
constexpr int kLightRatioOnMin = 110;
// Injections that ran with the lights' motion on (flag 256 off), for the summary's light part.
inline std::atomic<uint64_t> g_injLights{0};
inline std::atomic<uint64_t> g_injected{0};
inline std::atomic<uint64_t> g_lmMatched{0}, g_lmUnmatched{0};  // evaluations with / without this frame's emitter mask
inline std::atomic<uint64_t> g_applied{0}, g_skipped{0};
inline std::atomic<uint64_t> g_inPlaceN{0}, g_copyN{0};  // blends over DLSS's output in place / over its copy
inline std::atomic<bool> g_dead{false};
// A fault in Before(), or the shaders both passes share could not be made: the injection off for the session (the
// worker's tick no longer turns it back on). A fault of the repair pass (g_dead) leaves the injection running.
inline std::atomic<bool> g_injDead{false};
inline std::atomic<const char*> g_injWhy{"a fault in the injection pass"};  // set before g_injDead (logged once)
// QPC of the last DLSS evaluation seen by the evaluate hook (render thread; 0 = none yet): the worker's tick draws the
// masks only while DCS evaluates DLSS (dlss_views.h Tick).
inline std::atomic<int64_t> g_lastEvalQpc{0};
// The clock of the evaluations' and slots' times (g_lastEvalQpc, a slot's lastUse and lastQpc, the worker's idle test):
// QueryPerformanceCounter; tests put a clock of their own in g_testQpc (QPC ticks; null: the QPC).
inline int64_t (*g_testQpc)() = nullptr;
inline int64_t NowQpc() {
  if (g_testQpc) return g_testQpc();
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return q.QuadPart;
}
// The worker turned the repair or the injection off: the next evaluation (render thread) releases what neither uses
// (ReleaseUnused).
inline std::atomic<bool> g_releasePending{false};
// Shaders: compiled by the worker (no device), created on the render thread. g_blendInBlob: the blend reading DLSS's
// output in place (DREP_INPLACE; empty when it does not compile: the copy path then).
inline std::vector<uint8_t> g_ageBlob, g_blendBlob, g_blendInBlob, g_injBlob;
// The tile lists' two stages (kListShader: the blend's, DREP_LIST_TONE the tone pass's).
inline std::vector<uint8_t> g_listBlob, g_listToneBlob;
// The lists' indirect arguments from their counts (kListArgsShader: outputs of more than kListRow tiles).
inline std::vector<uint8_t> g_listArgsBlob;
// The tone pass and the toned blend, each over the copy and in place (optional: without them the repair
// leaves DLSS 5's output alone).
inline std::vector<uint8_t> g_toneBlob, g_toneInBlob, g_blendToneBlob, g_blendToneInBlob;
inline std::vector<uint8_t> g_meterBlob;  // the scene meter (optional: without it the gate stays open)
inline std::atomic<bool> g_blobs{false};
// The low-light gate (render thread: g_gate, g_gateRd, g_gateGen; the worker reads the atomics for its lines).
inline gate::Ctl g_gate;
inline gate::Reading g_gateRd[8];  // by view slot (g_v)
inline uint32_t g_gateGen = 0;
inline std::atomic<float> g_gateLevel{-1.f};   // the last scene level (-1: none yet)
inline std::atomic<float> g_gateLevelAll{-1.f};  // the same over every view, the focus views included
inline std::atomic<int> g_gateBlind{0};        // 1 while the meter's reads keep failing (the gate held open)
inline std::atomic<int> g_gateNoMeter{0};      // Low light only without the meter: 1 shader missing, 2 buffers failed
inline std::atomic<float> g_gateW{-1.f};       // the last weight (-1: unknown)
inline std::atomic<int> g_gateOpen{-1};        // the last state (-1: unknown, 0 closed, 1 open)
inline int g_gateState = -1;                     // render thread: -1 unknown or Always, 0 closed, 1 open, 2 blind
inline std::atomic<uint64_t> g_gateChanges{0};   // Low light only: changes between closed, open and blind (the log)
inline std::atomic<uint64_t> g_parks{0};        // f7: views whose repair textures the closed gate freed (Park)
inline std::atomic<uint64_t> g_unparks{0};      // f7: made again when the gate opened (Unpark)
inline std::atomic<uint64_t> g_unparkFailed{0};  // f7: an Unpark that could not make them (that evaluation left stock)
inline std::atomic<uint64_t> g_gateStock{0};   // evaluations the gate left as DLSS made them
inline std::atomic<uint64_t> g_gateFading{0};  // evaluations repaired at a weight below 1
// Diagnostics: totals for the always-on summary (the Instrument line's in-place / copy counts are
// reset by its 30 s line), DLSS 5 evaluations toned / left out, the mission generation ('first view' again after a
// mission change) and the summary request (dlssv::life::NoteMissionEvent).
inline std::atomic<uint64_t> g_inPlaceAll{0}, g_copyAll{0}, g_toned{0}, g_toneMissed{0};
inline std::atomic<uint32_t> g_missionGen{1};
inline std::atomic<bool> g_summaryReq{false};
inline char g_why[192] = {};  // the first reason it stopped (logged once); written before g_dead is set, read after
inline char g_optWhy[256] = {};  // the first optional shader that did not compile (worker)
// [DLSS] Instrument (worker): the passes' GPU timestamps (Before's injection, each pass of After) are taken only then.
inline std::atomic<bool> g_instr{false};

// Pure (dlss_cost_test.h). The tiles of a render size (8x8, one an age-pass group).
inline uint32_t TileCount(uint32_t n) { return (n + 7u) / 8u; }
// The tile lists' indirect grid (DREP_GROUP_OF, kListArgsShader): rows of kListRow groups (D3D11's limit a dimension).
// A list of n tiles: X = min(n, kListRow), Y = ceil(n / kListRow), so X <= 65535, Y <= 65535 and X * Y >= n (the
// spare groups of the last row write nothing).
constexpr uint32_t kListRow = 65535;
inline void ListArgs(uint32_t n, uint32_t out[3]) {
  out[0] = n < kListRow ? n : kListRow;
  out[1] = (n + kListRow - 1u) / kListRow;
  out[2] = 1;
}
// The camera-cut limit of a w x h view (DREP_SHARED CUT_LIMIT): more uncovered texels than this at once is a cut.
inline uint32_t CutLimit(uint32_t w, uint32_t h) { return w * h * kCutTenths / 10u; }
// The blend reads DLSS's output in place (no copy) when the device loads the output's format from a typed UAV
// (D3D11_FEATURE_D3D11_OPTIONS2 TypedUAVLoadAdditionalFormats, then the format's D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD;
// R32_FLOAT / R32_UINT / R32_SINT load on every D3D11 device) and the in-place shader was made.
inline bool InPlaceBlendOk(DXGI_FORMAT f, bool additionalFormats, UINT support2, bool shaderMade) {
  if (!shaderMade) return false;
  if (f == DXGI_FORMAT_R32_FLOAT || f == DXGI_FORMAT_R32_UINT || f == DXGI_FORMAT_R32_SINT) return true;
  return additionalFormats && (support2 & D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD) != 0;
}
// The bytes the repair keeps per feature (VRAM estimate for the tests): two ages (R16_UINT), two depth copies (R16F),
// the tiles (R8), the two cut counters, and the output copy when the blend cannot read in place.
inline uint64_t RepairBytes(uint32_t w, uint32_t h, uint32_t outW, uint32_t outH, uint32_t outBpp, bool inPlace) {
  const uint64_t px = static_cast<uint64_t>(w) * h;
  return 2 * px * 2 + 2 * px * 2 + static_cast<uint64_t>(TileCount(w)) * TileCount(h) + 2 * 4 +
         (inPlace ? 0 : static_cast<uint64_t>(outW) * outH * outBpp);
}

// The passes' constant-buffer flags, pure (the tests check them without a GPU). After: the
// emitter mask's two roles, apart.
//  32: the emitter ages and the light clamp's gate, whenever the emitter coverage is drawn (maskExpected: the masks on
//      and dmask::g_emOn, i.e. [DLSS] EdgeRepairLightMask with the repair or the lights running). Set from that, not
//      from a mask found: a view whose mask is missing this frame binds none, reads 0 (no emitter), its emitter ages run
//      on and the clamp stays gated (it never turns on everywhere for a frame).
//  512: Repair() leaves the emitters' lit texels to DLSS: only while their motion is injected (emittersInjected).
inline bool AfterMaskExpected(bool lmOn, bool emOn) { return lmOn && emOn; }
inline bool AfterEmittersInjected(bool lightOn, bool injOn, bool injDead) { return lightOn && injOn && !injDead; }
inline uint32_t AfterFlags(bool ageValid, int mode, bool maskExpected, bool emittersInjected, bool depthNotInverted) {
  return (ageValid ? flag::kAgeValid : 0u) | (mode == 2 ? flag::kPaint : 0u) | (mode == 3 ? flag::kClip : 0u) |
         (maskExpected ? flag::kEmitterAges : 0u) | (maskExpected && emittersInjected ? flag::kLeaveLitEmitters : 0u) |
         (depthNotInverted ? flag::kDepthNotInverted : 0u);
}
// Before: kInjExactMask the view's exact emitter mask (else the brightness fallback, whose point test is unconditional),
// kInjNoLights no light is an emitter (the alpha effects and the glass only), kInjAlphaFx the alpha-effect mask,
// kInjGlass the cockpit-glass mask. The last two come only with kInjExactMask (FindViewMasks hands the alpha-effect and
// glass masks off the view's emitter-mask entry).
inline uint32_t InjectFlags(bool depthNotInverted, bool haveLight, bool lights, bool havePart, bool haveGlass) {
  return (depthNotInverted ? flag::kDepthNotInverted : 0u) | (haveLight ? flag::kInjExactMask : 0u) |
         (lights ? 0u : flag::kInjNoLights) | (havePart ? flag::kInjAlphaFx : 0u) | (haveGlass ? flag::kInjGlass : 0u);
}
// The injection's reach in render px, scaled by the view's render width against a reference so
// that views of different render density reach about the same angle: [DLSS] EdgeRepairInjectReach (8..256, default 64)
// and the short reach (8) hold at kReachRefWidth = 1176 px, the focus views' render width with the user's Quad Views
// settings (DCS 2.9: periphery 604, focus 1176: dlss_views.h). The periphery (604) gets about half: 33 and 4 px.
// The width is all the DLSS hook knows of a view: within one Quad Views setup the focus covers a smaller angle than the
// periphery, so its density ratio is larger than its width ratio (the scaling narrows the gap, it does not close it);
// a stereo or 2D view (no foveated split) is taken by its width alone. Scale clamped to [0.25, 4]; long reach
// 2..1024, short 2..long. Packed for the shader: long in the low 16 bits, short in the high 16 bits. key: the key's
// value as Tuning holds it (8..256).
constexpr uint32_t kReachRefWidth = 1176;
inline uint32_t InjectReach(int key, uint32_t renderW) {
  const double s = std::clamp(renderW ? static_cast<double>(renderW) / kReachRefWidth : 1.0, 0.25, 4.0);
  const int longR = std::clamp(static_cast<int>(std::lround(key * s)), 2, 1024);
  const int shortR = std::clamp(static_cast<int>(std::lround(8.0 * s)), 2, longR);
  return static_cast<uint32_t>(longR) | (static_cast<uint32_t>(shortR) << 16);
}
// Worker: the passes' new states, then (a pass turned off) the release request. The render thread clears the request
// and then reads the states, so it must never see the request with the old ones (it would release nothing and the
// request would be lost). Returns whether a pass turned off. g_testBeforeRelease: tests only (sees the states the
// request will be published with).
inline void (*g_testBeforeRelease)() = nullptr;
inline bool SetPassStates(bool repairNow, bool injNow) {
  const bool passOff = (!repairNow && g_on.load()) || (!injNow && g_injOn.load());
  g_on.store(repairNow);
  g_injOn.store(injNow);
  if (passOff) {
    if (g_testBeforeRelease) g_testBeforeRelease();
    g_releasePending.store(true);
  }
  return passOff;
}

// Render thread state.
inline ID3D11Device* g_dev = nullptr;
inline ID3D11ComputeShader* g_ageCs = nullptr;
inline ID3D11ComputeShader *g_listCs = nullptr, *g_listToneCs = nullptr;
inline ID3D11ComputeShader* g_blendCs = nullptr;
inline ID3D11ComputeShader* g_blendInCs = nullptr;  // null: no in-place blend on this device (the copy path)
inline int g_typedLoad = -1;  // the device's TypedUAVLoadAdditionalFormats (-1: not asked yet)
inline ID3D11ComputeShader* g_injCs = nullptr;
inline ID3D11ComputeShader* g_meterCs = nullptr;  // the scene meter (null: the gate stays open)
inline ID3D11ComputeShader *g_toneCs = nullptr, *g_toneInCs = nullptr, *g_blendToneCs = nullptr, *g_blendToneInCs = nullptr;
inline ID3D11Buffer* g_cb = nullptr;
inline ViewState g_v[8];  // the DLSS features (by handle; four with Quad Views, two in stereo)
inline uint64_t g_useClock = 0;
inline bool g_firstLogged = false;  // the 'first view' line
inline bool g_badLogged = false;    // the 'not usable' line
// GPU time of the passes ([DLSS] Instrument only; D3D11 timestamps, a ring of 16, read back without waiting): per
// segment microseconds summed and counted, for the worker's 30 s lines. An evaluation's timing starts with a stamp and
// each Mark ends a segment (After: age, copy, blend; Before: injection). g_gpuUs / g_gpuN: After's whole span.
enum Seg { kSegInject = 0, kSegAge, kSegCopy, kSegBlend, kSegCount };
struct Timing {
  ID3D11Query* dj = nullptr;
  ID3D11Query* ts[4] = {};  // the start, then one per Mark
  int seg[3] = {};          // the segment each Mark ends
  int n = 0;                // Marks taken
  bool after = false;       // After's span (g_gpuUs)
  bool pending = false;
};
inline Timing g_t[16];
inline int g_tNext = 0;
inline std::atomic<uint64_t> g_gpuUs{0}, g_gpuN{0};
inline std::atomic<uint64_t> g_segUs[kSegCount] = {}, g_segN[kSegCount] = {};
inline void PollTiming(ID3D11DeviceContext* c) {
  for (Timing& t : g_t) {
    if (!t.pending) continue;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    if (c->GetData(t.dj, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
    UINT64 s[4] = {};
    bool all = true;
    for (int i = 0; i <= t.n && all; ++i) all = c->GetData(t.ts[i], &s[i], sizeof(s[i]), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
    if (!all) continue;
    t.pending = false;
    if (dj.Disjoint || !dj.Frequency) continue;
    for (int i = 0; i < t.n; ++i)
      if (s[i + 1] >= s[i]) {
        g_segUs[t.seg[i]].fetch_add((s[i + 1] - s[i]) * 1000000ull / dj.Frequency, std::memory_order_relaxed);
        g_segN[t.seg[i]].fetch_add(1, std::memory_order_relaxed);
      }
    if (t.after && t.n && s[t.n] > s[0]) {
      g_gpuUs.fetch_add((s[t.n] - s[0]) * 1000000ull / dj.Frequency, std::memory_order_relaxed);
      g_gpuN.fetch_add(1, std::memory_order_relaxed);
    }
  }
}
// Null (nothing timed) without [DLSS] Instrument, while the ring's slot is still in flight, or without queries.
inline Timing* BeginTiming(ID3D11Device* dev, ID3D11DeviceContext* c, bool after) {
  if (!g_instr.load(std::memory_order_relaxed)) return nullptr;
  PollTiming(c);
  Timing& t = g_t[g_tNext];
  if (t.pending) return nullptr;  // still in flight: this one is not timed
  if (!t.dj) {
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    D3D11_QUERY_DESC qt{D3D11_QUERY_TIMESTAMP, 0};
    bool ok = SUCCEEDED(dev->CreateQuery(&qd, &t.dj));
    for (auto*& q : t.ts) ok = ok && SUCCEEDED(dev->CreateQuery(&qt, &q));
    if (!ok) {
      Rel(t.dj);
      for (auto*& q : t.ts) Rel(q);
      return nullptr;
    }
  }
  g_tNext = (g_tNext + 1) & 15;
  t.n = 0, t.after = after;
  c->Begin(t.dj);
  c->End(t.ts[0]);
  return &t;
}
inline void MarkTiming(ID3D11DeviceContext* c, Timing* t, int seg) {
  if (!t || t->n >= 3) return;
  t->seg[t->n] = seg;
  c->End(t->ts[++t->n]);
}
inline void EndTiming(ID3D11DeviceContext* c, Timing* t) {
  if (!t) return;
  c->End(t->dj);
  t->pending = true;
}
inline void FreeTiming() {
  for (Timing& tm : g_t) {
    Rel(tm.dj);
    for (auto*& q : tm.ts) Rel(q);
    tm.pending = false, tm.n = 0;
  }
}

// Worker: compile the four repair shaders and the emitter mask's pixel shader once (d3dcompiler_47 from System32, as cockpit_mask.h).
inline bool Compile() {
  if (g_blobs.load()) return true;
  wchar_t sys[MAX_PATH];
  const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
  if (!n || n >= MAX_PATH) return false;
  HMODULE m = LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str());
  if (!m) return false;
  using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT,
                                     UINT, ID3DBlob**, ID3DBlob**);
  auto compile = reinterpret_cast<CompileFn>(GetProcAddress(m, "D3DCompile"));
  if (!compile) return false;
  auto one = [&](const char* src, size_t len, const char* name, std::vector<uint8_t>& out, const char* target = "cs_5_0",
                 const D3D_SHADER_MACRO* defs = nullptr, bool optional = false) {
    ID3DBlob* code = nullptr;
    ID3DBlob* err = nullptr;
    const HRESULT hr = compile(src, len, name, defs, nullptr, "main", target, 1u << 15 /*OPTIMIZATION_LEVEL3*/, 0,
                               &code, &err);
    bool ok = SUCCEEDED(hr) && code;
    if (ok) {
      const uint8_t* b = static_cast<const uint8_t*>(code->GetBufferPointer());
      out.assign(b, b + code->GetBufferSize());
    } else if (optional) {
      out.clear();
      if (!g_optWhy[0])
        strncpy_s(g_optWhy, (std::string(name) + ": " + (err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize()) : "compile failed")).c_str(),
                  _TRUNCATE);
    } else if (!g_why[0]) {
      const std::string why = std::string("shader ") + name + ": " +
                              (err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize()) : "compile failed");
      strncpy_s(g_why, why.c_str(), _TRUNCATE);
    }
    if (code) code->Release();
    if (err) err->Release();
    return ok;
  };
  // The tone pass and the blend run over the tile lists (DREP_TILE_LIST, kListShader): every variant.
  const D3D_SHADER_MACRO list[] = {{"DREP_TILE_LIST", "1"}, {nullptr, nullptr}};
  const D3D_SHADER_MACRO listTone[] = {{"DREP_LIST_TONE", "1"}, {nullptr, nullptr}};
  if (!one(kAgeShader, sizeof(kAgeShader) - 1, "dlss_repair_age", g_ageBlob) ||
      !one(kBlendShader, sizeof(kBlendShader) - 1, "dlss_repair_blend", g_blendBlob, "cs_5_0", list) ||
      !one(kListShader, sizeof(kListShader) - 1, "dlss_repair_list", g_listBlob) ||
      !one(kListShader, sizeof(kListShader) - 1, "dlss_repair_list_tone", g_listToneBlob, "cs_5_0", listTone) ||
      !one(kListArgsShader, sizeof(kListArgsShader) - 1, "dlss_repair_list_args", g_listArgsBlob) ||
      !one(kInjectShader, sizeof(kInjectShader) - 1, "dlss_repair_inject", g_injBlob))
    return false;
  // The in-place blend (a typed UAV load of DLSS's output): optional, the copy path without it.
  const D3D_SHADER_MACRO inPlace[] = {{"DREP_INPLACE", "1"}, {"DREP_TILE_LIST", "1"}, {nullptr, nullptr}};
  one(kBlendShader, sizeof(kBlendShader) - 1, "dlss_repair_blend_inplace", g_blendInBlob, "cs_5_0", inPlace, true);
  // The tone pass and the toned blend, both read paths; optional.
  const D3D_SHADER_MACRO tone[] = {{"DREP_TONE", "1"}, {"DREP_TILE_LIST", "1"}, {nullptr, nullptr}};
  const D3D_SHADER_MACRO toneIn[] = {{"DREP_TONE", "1"}, {"DREP_INPLACE", "1"}, {"DREP_TILE_LIST", "1"}, {nullptr, nullptr}};
  one(kToneShader, sizeof(kToneShader) - 1, "dlss_repair_tone", g_toneBlob, "cs_5_0", list, true);
  one(kToneShader, sizeof(kToneShader) - 1, "dlss_repair_tone_inplace", g_toneInBlob, "cs_5_0", inPlace, true);
  one(kBlendShader, sizeof(kBlendShader) - 1, "dlss_repair_blend_tone", g_blendToneBlob, "cs_5_0", tone, true);
  one(kBlendShader, sizeof(kBlendShader) - 1, "dlss_repair_blend_tone_inplace", g_blendToneInBlob, "cs_5_0", toneIn, true);
  // The scene meter of the low-light gate: optional (without it the gate stays open: the repair runs as before).
  one(kMeterShader, sizeof(kMeterShader) - 1, "dlss_repair_meter", g_meterBlob, "cs_5_0", nullptr, true);
  if (g_toneBlob.empty() || g_blendToneBlob.empty())
    Log("dlss repair: the DLSS 5 colour transfer shaders did not compile (%s): with DLSS 5 the repair leaves its output alone",
        g_optWhy);
  // The emitter mask's replay pixel shader (fixation_depth.h creates it at its first replay): before g_blobs, so the
  // masks (which need g_blobs) never run without it.
  if (!::dmask::g_masksPsReady.load()) {
    if (!one(::dmask::kLmPsSrc, sizeof(::dmask::kLmPsSrc) - 1, "dlss_mask_emitter_ps", ::dmask::g_lmPsBlob, "ps_5_0"))
      return false;
    // The alpha effects' depth (optional: without it the effects carry no depth and keep the depth-less pick).
    one(::dmask::kFxDepthPsSrc, sizeof(::dmask::kFxDepthPsSrc) - 1, "dlss_mask_fxdepth_ps", ::dmask::g_fxDepthPsBlob,
        "ps_5_0", nullptr, true);
    ::dmask::g_masksPsReady.store(true, std::memory_order_release);
  }
  g_blobs = true;
  return true;
}

inline void Stop(const char* why) {
  if (g_dead.load()) return;
  if (why != g_why) strncpy_s(g_why, why, _TRUNCATE);  // before g_dead: the worker reads it once it sees g_dead
  if (g_dead.exchange(true)) return;
  Log("dlss repair: off for this session: %s", g_why);
}
// What both passes share (the shaders, the constant buffer) failed: the repair and the injection off for the session.
inline void StopAll(const char* why) {
  if (!g_injDead.load()) {
    g_injWhy.store(why);
    g_injDead.store(true);
  }
  Stop(why);
}

// The faults EvalHook catches (diagnostics): counted, the last code kept; the latches' reasons
// carry the code (the worker logs them). CatchFault is the __except filter (it only records).
inline std::atomic<uint64_t> g_faultN{0};
inline std::atomic<uint32_t> g_faultCode{0};
inline int CatchFault(unsigned long code) {
  g_faultN.fetch_add(1, std::memory_order_relaxed);
  g_faultCode.store(static_cast<uint32_t>(code), std::memory_order_relaxed);
  return 1;  // EXCEPTION_EXECUTE_HANDLER
}
inline char g_injFaultWhy[96] = {};
inline void InjFault() {  // render thread, after a fault in Before
  if (g_injDead.load()) return;
  snprintf(g_injFaultWhy, sizeof(g_injFaultWhy), "a fault in the injection pass (exception 0x%08X)",
           static_cast<unsigned>(g_faultCode.load(std::memory_order_relaxed)));
  g_injWhy.store(g_injFaultWhy);
  g_injDead.store(true);
}
inline void RepairFault() {  // render thread, after a fault in After
  char why[96];
  snprintf(why, sizeof(why), "a fault in the repair pass (exception 0x%08X)",
           static_cast<unsigned>(g_faultCode.load(std::memory_order_relaxed)));
  Stop(why);
}

inline bool EnsureBase(ID3D11Device* dev) {
  if (g_dev == dev && g_ageCs && g_blendCs && g_listCs && g_listToneCs && g_injCs && g_cb) return true;
  if (!g_blobs.load()) return false;
  Rel(g_ageCs), Rel(g_blendCs), Rel(g_blendInCs), Rel(g_injCs), Rel(g_cb), Rel(g_listCs), Rel(g_listToneCs);
  Rel(g_toneCs), Rel(g_toneInCs), Rel(g_blendToneCs), Rel(g_blendToneInCs), Rel(g_meterCs);
  g_dev = dev;
  g_typedLoad = -1;
  for (ViewState& v : g_v) v.inPlace = -1;  // decided again on this device
  if (FAILED(dev->CreateComputeShader(g_ageBlob.data(), g_ageBlob.size(), nullptr, &g_ageCs)) ||
      FAILED(dev->CreateComputeShader(g_blendBlob.data(), g_blendBlob.size(), nullptr, &g_blendCs)) ||
      FAILED(dev->CreateComputeShader(g_listBlob.data(), g_listBlob.size(), nullptr, &g_listCs)) ||
      FAILED(dev->CreateComputeShader(g_listToneBlob.data(), g_listToneBlob.size(), nullptr, &g_listToneCs)) ||
      FAILED(dev->CreateComputeShader(g_injBlob.data(), g_injBlob.size(), nullptr, &g_injCs))) {
    StopAll("compute shader creation failed");
    return false;
  }
  // Optional: a device without typed UAV loads of other formats may refuse it (the copy path then).
  if (!g_blendInBlob.empty() &&
      FAILED(dev->CreateComputeShader(g_blendInBlob.data(), g_blendInBlob.size(), nullptr, &g_blendInCs)))
    g_blendInCs = nullptr;
  // DLSS 5, optional: a shader the device refuses leaves its path without the transfer.
  auto opt = [dev](const std::vector<uint8_t>& b, ID3D11ComputeShader** cs) {
    if (!b.empty() && FAILED(dev->CreateComputeShader(b.data(), b.size(), nullptr, cs))) *cs = nullptr;
  };
  opt(g_toneBlob, &g_toneCs), opt(g_toneInBlob, &g_toneInCs), opt(g_blendToneBlob, &g_blendToneCs), opt(g_blendToneInBlob, &g_blendToneInCs);
  opt(g_meterBlob, &g_meterCs);
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = sizeof(Params);
  bd.Usage = D3D11_USAGE_DYNAMIC;
  bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  if (FAILED(dev->CreateBuffer(&bd, nullptr, &g_cb))) {
    StopAll("constant buffer creation failed");
    return false;
  }
  return true;
}

inline void FreeList(ViewState& v) {
  Rel(v.args), Rel(v.argsAll), Rel(v.argsUav), Rel(v.argsCs);
  Rel(v.countsSrv), Rel(v.countsAllSrv), Rel(v.counts), Rel(v.countsAll);
  for (int k = 0; k < 2; ++k) Rel(v.listApp[k]);
  for (int k = 0; k < 3; ++k) Rel(v.listUav[k]), Rel(v.list[k]);
  v.listN = 0;
}
inline void FreeView(ViewState& v) {
  for (int k = 0; k < 2; ++k) Rel(v.ageUav[k]), Rel(v.ageSrv[k]), Rel(v.age[k]);
  for (int k = 0; k < 2; ++k) Rel(v.dzUav[k]), Rel(v.dzSrv[k]), Rel(v.dz[k]);
  for (int k = 0; k < 2; ++k) Rel(v.cutUav[k]), Rel(v.cutSrv[k]), Rel(v.cut[k]);
  Rel(v.tilesUav), Rel(v.tilesSrv), Rel(v.tiles);
  Rel(v.injUav), Rel(v.inj);
  Rel(v.oldSrv), Rel(v.old);
  Rel(v.toneUav), Rel(v.toneSrv), Rel(v.tone);
  v.toneN = 0;
  Rel(v.meterUav), Rel(v.meter);
  for (ID3D11Buffer*& b : v.meterStage) Rel(b);
  v.meterN = 0;
  FreeList(v);
  FreeCache(v.color), FreeCache(v.mv), FreeCache(v.depth), FreeCache(v.out);
  v.injW = v.injH = v.oldW = v.oldH = 0;
  v.injFmt = v.oldFmt = v.inPlaceFmt = DXGI_FORMAT_UNKNOWN;
  v.inPlace = -1;
  v.w = v.h = 0;
  v.havePrev = false;
  v.ageValid = false;
  v.closedN = 0, v.parked = false;
}

// Every D3D object of the repair (render thread, or the payload stop with no evaluation of ours in flight): turned off
// live, it gives its VRAM back; turned on again, EnsureBase / EnsureView / BeginTiming create them anew.
inline void ReleaseAll() {
  for (ViewState& v : g_v) {
    FreeView(v);
    v.handle = nullptr;
    v.used = 0;
    v.lastUse = 0;
  }
  Rel(g_ageCs), Rel(g_blendCs), Rel(g_blendInCs), Rel(g_injCs), Rel(g_cb), Rel(g_listCs), Rel(g_listToneCs);
  Rel(g_toneCs), Rel(g_toneInCs), Rel(g_blendToneCs), Rel(g_blendToneInCs), Rel(g_meterCs);
  FreeTiming();
  g_dev = nullptr;
  g_typedLoad = -1;
}
// The repair or the injection turned off live (render thread): what only that pass uses goes (the repair: the ages, the
// depth copies and the output copy; the injection: the MV copy); with both off, everything (ReleaseAll).
inline void ReleaseUnused(bool repairOn, bool injOn) {
  if (!repairOn && !injOn) {
    ReleaseAll();
    return;
  }
  for (ViewState& v : g_v) {
    if (!repairOn) {
      for (int k = 0; k < 2; ++k) Rel(v.ageUav[k]), Rel(v.ageSrv[k]), Rel(v.age[k]), Rel(v.dzUav[k]), Rel(v.dzSrv[k]), Rel(v.dz[k]);
      for (int k = 0; k < 2; ++k) Rel(v.cutUav[k]), Rel(v.cutSrv[k]), Rel(v.cut[k]);
      Rel(v.tilesUav), Rel(v.tilesSrv), Rel(v.tiles);
      Rel(v.oldSrv), Rel(v.old);
      Rel(v.toneUav), Rel(v.toneSrv), Rel(v.tone);
      v.toneN = 0;
      Rel(v.meterUav), Rel(v.meter);
      for (ID3D11Buffer*& b : v.meterStage) Rel(b);
      v.meterN = 0;
      FreeList(v);
      FreeCache(v.out);
      v.w = v.h = v.oldW = v.oldH = 0;
      v.oldFmt = DXGI_FORMAT_UNKNOWN;
      v.havePrev = false;
      v.ageValid = false;
      v.closedN = 0, v.parked = false;
    }
    if (!injOn) {
      Rel(v.injUav), Rel(v.inj);
      v.injW = v.injH = 0;
      v.injFmt = DXGI_FORMAT_UNKNOWN;
    }
  }
}

// A slot whose feature has not been evaluated for 2 s (a mission change: DCS creates new features and never releases
// the old ones) gives its textures and its views of DCS's textures back (render thread, at most once a second).
inline int FreeIdleNow(int64_t now, int64_t freq) {
  int n = 0;
  for (ViewState& v : g_v)
    if (v.handle && v.lastUse && now - v.lastUse > 2 * freq) {
      FreeView(v);
      v.handle = nullptr;
      v.used = 0;
      v.lastUse = 0;
      ++n;
    }
  return n;
}
inline void FreeIdleSlots(int64_t now, int64_t freq) {
  static int64_t lastCheck = 0;
  if (now - lastCheck < freq) return;
  lastCheck = now;
  FreeIdleNow(now, freq);
}

// With DLSS not evaluating (the main menu, a long load) nothing above ever ran, so idle slots
// and a pending release kept their VRAM. The worker does it then: no evaluation for more than 2 s and none inside NGX
// (g_inFlight 0, read under g_evalLock: EvalHook counts itself in first, then takes the lock around its own use of
// this state, ReleaseUnused / Before and After, so it waits while the worker frees). Release only (free-threaded).
inline SRWLOCK g_evalLock = SRWLOCK_INIT;
struct IdleWork {
  bool release = false;    // the pending release (a pass turned off)
  bool freeSlots = false;  // the slots idle for 2 s
};
// Pure (dlss_lifecycle_test.h): what the worker frees now.
inline IdleWork IdleDecide(int64_t now, int64_t lastEval, int64_t freq, int inFlight, bool releasePending, bool anySlot) {
  IdleWork w;
  if (inFlight != 0 || freq <= 0) return w;
  if (lastEval != 0 && now - lastEval <= 2 * freq) return w;  // DLSS evaluates: the render thread does it
  w.release = releasePending;
  w.freeSlots = anySlot;
  return w;
}
inline bool AnySlotHeld() {
  for (const ViewState& v : g_v)
    if (v.handle) return true;
  return false;
}
inline std::atomic<uint64_t> g_idleFreed{0};  // slots the worker freed (diagnostics)
inline bool IdleFreeSeh(bool release, bool slots, int64_t now, int64_t freq, int* freed) {
  __try {
    if (release) ReleaseUnused(g_on.load(), g_injOn.load());
    if (slots) *freed = FreeIdleNow(now, freq);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
// Worker (about once a second). inFlight: dlssv::life::g_inFlight, read here under the lock.
inline void IdleTick(const std::atomic<int>& inFlight) {
  if (!TryAcquireSRWLockExclusive(&g_evalLock)) return;  // an evaluation holds it: the render thread is at work
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  const int64_t now = NowQpc();
  const IdleWork w = IdleDecide(now, g_lastEvalQpc.load(std::memory_order_relaxed), f.QuadPart,
                                inFlight.load(std::memory_order_seq_cst), g_releasePending.load(), AnySlotHeld());
  int freed = 0;
  bool ok = true;
  if (w.release) g_releasePending.store(false);
  if (w.release || w.freeSlots) ok = IdleFreeSeh(w.release, w.freeSlots, now, f.QuadPart, &freed);
  ReleaseSRWLockExclusive(&g_evalLock);
  if (freed) g_idleFreed.fetch_add(static_cast<uint64_t>(freed), std::memory_order_relaxed);
  if (!ok) Log("dlss repair: a fault while freeing idle DLSS state on the worker (left as it was)");
}

// Tests: the history's longest gap in QPC ticks, and no age limit on the masks (0: 100 ms for both). WARP on a loaded PC
// is slower than that between two frames.
inline int64_t g_testHistoryGap = 0;

// The fresh masks of the view DLSS evaluates (fixation_depth.h): by its colour target; two views sharing one target,
// the nearest viewport origin, on a tie the mask cleared last (dmask::PickViewMasks). AddRef'd under the masks' shared
// lock (the caller releases them after its dispatch).
inline void FindViewMasks(const void* color, uint32_t bx, uint32_t by, uint32_t w, uint32_t hh, ID3D11ShaderResourceView** light,
                          ID3D11ShaderResourceView** part, ID3D11ShaderResourceView** glass) {
  *light = nullptr;
  if (part) *part = nullptr;
  if (glass) *glass = nullptr;
  if (!::dmask::g_masksOn.load(std::memory_order_relaxed)) return;
  LARGE_INTEGER q, f;
  QueryPerformanceCounter(&q);
  QueryPerformanceFrequency(&f);
  const uint64_t cur = ::dmask::g_frame.load(std::memory_order_relaxed);
  const bool wantPart = part && ::dmask::g_pmThr.load(std::memory_order_relaxed) > 0;
  const bool wantGlass = glass && ::dmask::g_glThr.load(std::memory_order_relaxed) > 0;
  // The shared lock is released on every way out, a fault in an AddRef included (the
  // exception goes on to the caller's SEH: Before / After run under it; the views AddRef'd so far are held in its
  // outputs and released by the caller). No C++ object with a destructor lives in this frame (SEH unwinding).
  AcquireSRWLockShared(&::dmask::g_masksLock);
  __try {
    // This frame's mask (by fixation depth's frame number; the 100 ms age only guards a frame counter that stopped).
    const int bi = ::dmask::PickViewMasks(::dmask::g_viewMasks, 4, color, bx, by, w, hh, cur, q.QuadPart,
                                         g_testHistoryGap ? INT64_MAX : f.QuadPart);
    if (bi >= 0) {
      const ::dmask::ViewMasks* best = &::dmask::g_viewMasks[bi];
      // Each output set only once its reference is taken (a fault leaves no unreferenced view for the caller to release).
      ID3D11ShaderResourceView* sv = static_cast<ID3D11ShaderResourceView*>(best->srv);
      sv->AddRef();
      *light = sv;
      if (wantPart && best->psrv) {
        sv = static_cast<ID3D11ShaderResourceView*>(best->psrv);
        sv->AddRef();
        *part = sv;
      }
      if (wantGlass && best->gsrv) {
        sv = static_cast<ID3D11ShaderResourceView*>(best->gsrv);
        sv->AddRef();
        *glass = sv;
      }
    }
  } __finally {
    ReleaseSRWLockShared(&::dmask::g_masksLock);
  }
}

// The feature's textures: the ages (R16_UINT: the age and the emitter age, DREP_SHARED), the two depth copies, at its
// render size, and the two cut counters.
inline bool EnsureView(ID3D11Device* dev, ViewState& v, uint32_t w, uint32_t h) {
  if (v.w == w && v.h == h && v.age[0] && v.dz[0] && v.cut[0] && v.tiles) return true;
  for (int k = 0; k < 2; ++k) Rel(v.ageUav[k]), Rel(v.ageSrv[k]), Rel(v.age[k]), Rel(v.dzUav[k]), Rel(v.dzSrv[k]), Rel(v.dz[k]);
  for (int k = 0; k < 2; ++k) Rel(v.cutUav[k]), Rel(v.cutSrv[k]), Rel(v.cut[k]);
  Rel(v.tilesUav), Rel(v.tilesSrv), Rel(v.tiles);
  v.w = v.h = 0, v.havePrev = false, v.ageValid = false;
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = 4, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
  D3D11_SHADER_RESOURCE_VIEW_DESC bs{};
  bs.Format = DXGI_FORMAT_R32_UINT, bs.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, bs.Buffer.NumElements = 1;
  D3D11_UNORDERED_ACCESS_VIEW_DESC bu{};
  bu.Format = DXGI_FORMAT_R32_UINT, bu.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, bu.Buffer.NumElements = 1;
  for (int k = 0; k < 2; ++k)
    if (FAILED(dev->CreateBuffer(&bd, nullptr, &v.cut[k])) || FAILED(dev->CreateShaderResourceView(v.cut[k], &bs, &v.cutSrv[k])) ||
        FAILED(dev->CreateUnorderedAccessView(v.cut[k], &bu, &v.cutUav[k])))
      return false;
  D3D11_TEXTURE2D_DESC d{};
  d.Width = w, d.Height = h, d.MipLevels = 1, d.ArraySize = 1, d.SampleDesc.Count = 1, d.Usage = D3D11_USAGE_DEFAULT;
  d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
  for (int k = 0; k < 2; ++k) {
    d.Format = DXGI_FORMAT_R16_UINT;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &v.age[k])) || FAILED(dev->CreateShaderResourceView(v.age[k], nullptr, &v.ageSrv[k])) ||
        FAILED(dev->CreateUnorderedAccessView(v.age[k], nullptr, &v.ageUav[k])))
      return false;
    d.Format = DXGI_FORMAT_R16_FLOAT;  // reversed Z times 2^15 (DREP_DEPTH_FRONT)
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &v.dz[k])) || FAILED(dev->CreateShaderResourceView(v.dz[k], nullptr, &v.dzSrv[k])) ||
        FAILED(dev->CreateUnorderedAccessView(v.dz[k], nullptr, &v.dzUav[k])))
      return false;
  }
  d.Width = TileCount(w), d.Height = TileCount(h), d.Format = DXGI_FORMAT_R8_UINT;
  if (FAILED(dev->CreateTexture2D(&d, nullptr, &v.tiles)) || FAILED(dev->CreateShaderResourceView(v.tiles, nullptr, &v.tilesSrv)) ||
      FAILED(dev->CreateUnorderedAccessView(v.tiles, nullptr, &v.tilesUav)))
    return false;
  v.w = w, v.h = h;
  return true;
}
// Whether the blend reads this feature's output in place (render thread; asked once per device and output format).
inline bool g_testForceCopy = false;  // tests: the copy path on a device that reads in place
inline bool InPlaceFor(ID3D11Device* dev, ViewState& v, DXGI_FORMAT f) {
  if (g_testForceCopy) return false;
  if (v.inPlace >= 0 && v.inPlaceFmt == f) return v.inPlace != 0;
  if (g_typedLoad < 0) {
    D3D11_FEATURE_DATA_D3D11_OPTIONS2 o2{};
    g_typedLoad = SUCCEEDED(dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &o2, sizeof(o2))) && o2.TypedUAVLoadAdditionalFormats ? 1 : 0;
  }
  D3D11_FEATURE_DATA_FORMAT_SUPPORT2 fs{f, 0};
  if (FAILED(dev->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &fs, sizeof(fs)))) fs.OutFormatSupport2 = 0;
  v.inPlaceFmt = f;
  v.inPlace = InPlaceBlendOk(f, g_typedLoad == 1, fs.OutFormatSupport2, g_blendInCs != nullptr) ? 1 : 0;
  return v.inPlace != 0;
}

// A parameter's texture description (false: not a single-sample, single-slice 2D texture).
inline bool Tex2DDesc(ID3D11Resource* res, D3D11_TEXTURE2D_DESC* d) {
  ID3D11Texture2D* t = nullptr;
  if (FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) || !t) return false;
  t->GetDesc(d);
  t->Release();
  return d->SampleDesc.Count == 1 && d->ArraySize == 1;
}
// The SRV format of a depth-stencil format's depth channel (UNKNOWN: not one we read).
inline DXGI_FORMAT DepthReadFormat(DXGI_FORMAT f) {
  switch (f) {
    case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT: case DXGI_FORMAT_R32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_D24_UNORM_S8_UINT: case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
      return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
      return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_R16_TYPELESS: case DXGI_FORMAT_D16_UNORM: case DXGI_FORMAT_R16_UNORM: return DXGI_FORMAT_R16_UNORM;
    default: return DXGI_FORMAT_UNKNOWN;
  }
}
// The cached SRV of a parameter's texture (its own format; a depth texture read as its depth channel), or null.
inline ID3D11ShaderResourceView* CachedSrv(ID3D11Device* dev, ViewCache& vc, ID3D11Resource* res, bool depth) {
  if (vc.res == res && vc.srv) return vc.srv;
  FreeCache(vc);
  D3D11_TEXTURE2D_DESC d{};
  if (!Tex2DDesc(res, &d)) return nullptr;
  vc.desc = d;
  if (!(d.BindFlags & D3D11_BIND_SHADER_RESOURCE)) return nullptr;
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
  sd.Texture2D.MipLevels = 1;
  sd.Format = depth ? DepthReadFormat(d.Format) : d.Format;
  if (depth && sd.Format == DXGI_FORMAT_UNKNOWN) return nullptr;
  if (FAILED(dev->CreateShaderResourceView(res, depth ? &sd : nullptr, &vc.srv))) return nullptr;
  vc.res = res;
  return vc.srv;
}
// The cached UAV of DLSS's Output, or null.
inline ID3D11UnorderedAccessView* CachedUav(ID3D11Device* dev, ViewCache& vc, ID3D11Resource* res) {
  if (vc.res == res && vc.uav) return vc.uav;
  FreeCache(vc);
  D3D11_TEXTURE2D_DESC d{};
  if (!Tex2DDesc(res, &d)) return nullptr;
  vc.desc = d;
  if (!(d.BindFlags & D3D11_BIND_UNORDERED_ACCESS)) return nullptr;
  if (FAILED(dev->CreateUnorderedAccessView(res, nullptr, &vc.uav))) return nullptr;
  vc.res = res;
  return vc.uav;
}

// The state slot of a DLSS feature, by its handle; the least recently used one is taken over.
inline int SlotOf(const void* h) {
  int lru = 0;
  for (int i = 0; i < 8; ++i) {
    if (g_v[i].handle == h) {
      g_v[i].used = ++g_useClock;
      return i;
    }
    if (g_v[i].used < g_v[lru].used) lru = i;
  }
  g_v[lru].handle = h;
  g_v[lru].used = ++g_useClock;
  g_v[lru].havePrev = false;
  g_v[lru].ageValid = false;
  g_v[lru].closedN = 0, g_v[lru].parked = false;  // f7: a new feature makes its textures as usual (ResolveAfter)
  g_v[lru].loggedGen = 0;  // a new feature: its own 'first view' line
  return lru;
}

// The tile lists for an output of outW x outH (render thread): the two lists, the list of every tile, the arguments.
inline bool EnsureList(ID3D11Device* dev, ViewState& v, uint32_t outW, uint32_t outH) {
  const uint32_t tw = TileCount(outW), th = TileCount(outH), n = tw * th;
  if (v.args && v.listN == n) return true;
  FreeList(v);
  std::vector<uint32_t> all(n);
  for (uint32_t y = 0; y < th; ++y)
    for (uint32_t x = 0; x < tw; ++x) all[y * tw + x] = x | (y << 16);
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = 4 * n, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, bd.StructureByteStride = 4;
  D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
  ud.Format = DXGI_FORMAT_UNKNOWN, ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, ud.Buffer.NumElements = n;
  const D3D11_SUBRESOURCE_DATA allData{all.data(), 0, 0};
  bool ok = true;
  for (int k = 0; k < 3 && ok; ++k) {
    ok = SUCCEEDED(dev->CreateBuffer(&bd, k == 2 ? &allData : nullptr, &v.list[k])) &&
         SUCCEEDED(dev->CreateUnorderedAccessView(v.list[k], &ud, &v.listUav[k]));
    if (k < 2) {
      D3D11_UNORDERED_ACCESS_VIEW_DESC ua = ud;
      ua.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_APPEND;
      ok = ok && SUCCEEDED(dev->CreateUnorderedAccessView(v.list[k], &ua, &v.listApp[k]));
    }
  }
  UINT whole[6];
  ListArgs(n, whole), ListArgs(n, whole + 3);
  const UINT init[6] = {0, 1, 1, 0, 1, 1};
  const bool big = n > kListRow;  // the counts go through argsCs (BuildTileLists)
  D3D11_BUFFER_DESC ad{};
  ad.ByteWidth = sizeof(init), ad.Usage = D3D11_USAGE_DEFAULT, ad.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
  const D3D11_SUBRESOURCE_DATA sd{init, 0, 0}, sw{whole, 0, 0};
  ok = ok && SUCCEEDED(dev->CreateBuffer(&ad, &sw, &v.argsAll));
  ad.BindFlags = big ? D3D11_BIND_UNORDERED_ACCESS : 0u;
  ok = ok && SUCCEEDED(dev->CreateBuffer(&ad, &sd, &v.args));
  if (ok && big) {
    D3D11_UNORDERED_ACCESS_VIEW_DESC au{};
    au.Format = DXGI_FORMAT_R32_UINT, au.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, au.Buffer.NumElements = 6;
    ok = SUCCEEDED(dev->CreateUnorderedAccessView(v.args, &au, &v.argsUav)) && !g_listArgsBlob.empty() &&
         SUCCEEDED(dev->CreateComputeShader(g_listArgsBlob.data(), g_listArgsBlob.size(), nullptr, &v.argsCs));
  }
  // The counts (blend, tone): written each frame (CopyStructureCount), and the whole output's.
  const UINT countsInit[2] = {0, 0}, countsWhole[2] = {n, n};
  D3D11_BUFFER_DESC cd{};
  cd.ByteWidth = sizeof(countsInit), cd.Usage = D3D11_USAGE_DEFAULT, cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  D3D11_SHADER_RESOURCE_VIEW_DESC cs{};
  cs.Format = DXGI_FORMAT_R32_UINT, cs.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, cs.Buffer.NumElements = 2;
  const D3D11_SUBRESOURCE_DATA ci{countsInit, 0, 0}, cw{countsWhole, 0, 0};
  ok = ok && SUCCEEDED(dev->CreateBuffer(&cd, &ci, &v.counts)) && SUCCEEDED(dev->CreateShaderResourceView(v.counts, &cs, &v.countsSrv));
  cd.Usage = D3D11_USAGE_IMMUTABLE;
  ok = ok && SUCCEEDED(dev->CreateBuffer(&cd, &cw, &v.countsAll)) &&
       SUCCEEDED(dev->CreateShaderResourceView(v.countsAll, &cs, &v.countsAllSrv));
  if (!ok) {
    FreeList(v);
    return false;
  }
  v.listN = n;
  return true;
}

// Where the tone pass and the blend run this frame: their indirect arguments (the blend's at 0 bytes, the tone pass's
// at 12), their lists and the lists' counts (gListN: the tone pass's t3, the blend's t8; countBuf for the tests).
struct TileDispatch {
  ID3D11Buffer* args = nullptr;
  ID3D11UnorderedAccessView* blendList = nullptr;
  ID3D11UnorderedAccessView* toneList = nullptr;
  ID3D11ShaderResourceView* counts = nullptr;
  ID3D11Buffer* countBuf = nullptr;
};
// The light clamp acts on every pixel (on, without the emitter gate): every tile can change.
inline bool EveryTile(const Params& p) { return p.lightRatio > 0.f && !(p.flags & flag::kEmitterAges); }
// The tile lists of an output of outW x outH (kListShader: listCs the blend's, listToneCs with the tone pass's for DLSS
// 5), with the passes' constant buffer bound (b0), counted into v.args. everyTile (EveryTile): no list pass, the list
// of every tile. Leaves t0 and u0..u1 unbound.
inline TileDispatch BuildTileLists(ID3D11DeviceContext* c, ViewState& v, ID3D11ComputeShader* listCs, ID3D11ComputeShader* listToneCs,
                                   ID3D11ShaderResourceView* tilesSrv, uint32_t outW, uint32_t outH, bool everyTile) {
  if (everyTile) return TileDispatch{v.argsAll, v.listUav[2], v.listUav[2], v.countsAllSrv, v.countsAll};
  ID3D11ShaderResourceView* none = nullptr;
  ID3D11UnorderedAccessView* noUav[2] = {};
  const UINT zero2[2] = {0, 0};  // the append views' counts start at 0
  const bool tone = listToneCs != nullptr;
  ID3D11UnorderedAccessView* ul[2] = {v.listApp[0], tone ? v.listApp[1] : nullptr};
  c->CSSetShader(tone ? listToneCs : listCs, nullptr, 0);
  c->CSSetShaderResources(0, 1, &tilesSrv);
  c->CSSetUnorderedAccessViews(0, 2, ul, zero2);
  c->Dispatch(TileCount(TileCount(outW)), TileCount(TileCount(outH)), 1);
  c->CSSetUnorderedAccessViews(0, 2, noUav, nullptr);
  c->CSSetShaderResources(0, 1, &none);
  c->CopyStructureCount(v.counts, 0, v.listApp[0]);
  if (tone) c->CopyStructureCount(v.counts, 4, v.listApp[1]);
  if (v.argsCs) {  // more than kListRow tiles: a 2D grid (ListArgs)
    ID3D11UnorderedAccessView* noArgs = nullptr;
    c->CSSetShader(v.argsCs, nullptr, 0);
    c->CSSetShaderResources(0, 1, &v.countsSrv);
    c->CSSetUnorderedAccessViews(0, 1, &v.argsUav, nullptr);
    c->Dispatch(1, 1, 1);
    c->CSSetUnorderedAccessViews(0, 1, &noArgs, nullptr);
    c->CSSetShaderResources(0, 1, &none);
  } else {  // X = count, Y = 1
    c->CopyStructureCount(v.args, 0, v.listApp[0]);
    if (tone) c->CopyStructureCount(v.args, 12, v.listApp[1]);
  }
  return TileDispatch{v.args, v.listUav[0], v.listUav[1], v.countsSrv, v.counts};
}
// The tone pass's per-tile sums for an output of outW x outH (render thread).
inline bool EnsureTone(ID3D11Device* dev, ViewState& v, uint32_t outW, uint32_t outH) {
  const uint32_t n = TileCount(outW) * TileCount(outH);
  if (v.tone && v.toneN == n) return true;
  Rel(v.toneUav), Rel(v.toneSrv), Rel(v.tone);
  v.toneN = 0;
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = kToneTileBytes * n, bd.Usage = D3D11_USAGE_DEFAULT;
  bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
  bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, bd.StructureByteStride = kToneTileBytes;
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  sd.Format = DXGI_FORMAT_UNKNOWN, sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, sd.Buffer.NumElements = n;
  D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
  ud.Format = DXGI_FORMAT_UNKNOWN, ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, ud.Buffer.NumElements = n;
  if (FAILED(dev->CreateBuffer(&bd, nullptr, &v.tone)) || FAILED(dev->CreateShaderResourceView(v.tone, &sd, &v.toneSrv)) ||
      FAILED(dev->CreateUnorderedAccessView(v.tone, &ud, &v.toneUav))) {
    Rel(v.toneUav), Rel(v.toneSrv), Rel(v.tone);
    return false;
  }
  v.toneN = n;
  return true;
}

// Whether DLSS's Output holds DLSS 5 (Cheeky's DLSS-NR) after this evaluation. The signal is Cheeky's status block
// (patches/cheeky/dcs_status_block.hpp, Local\DcsVrControlStatus-<pid>, published from DCS's Present every 100 ms):
// flags 1 (NR on: the setting and the in-flight DLSS 5 key), 8 (attached to DCS's device), fresh (published within
// 2 s), and DLSS-NR actually evaluating: nr_evaluations_per_second > 0 (NR on but failing or
// not reached, e.g. no NGX feature yet, leaves the output plain). With flag 2 (DCSVR_QUAD_FOCUS: NR on the Quad Views
// focus pair only) a view counts only when it is known to be a focus view: a Cheeky stand-in handle (the deferred focus
// feature) or a feature created at the focus size; a periphery view and a view of no known class keep the plain repair
// (in quad focus a view of no known class is never one of Cheeky's NR views).
struct CheekyStatusHead {  // the first fields of DcsVrStatusV1 (128 bytes, magic 'DVRS', version 1)
  uint32_t magic, version, size, sequence;
  uint64_t publishMs;
  uint32_t pid, flags;
  uint32_t nrState, nrEvalsPerSec;  // DlssNrState; successful DLSS-NR evaluations per second (all views)
};
static_assert(sizeof(CheekyStatusHead) == 40 && offsetof(CheekyStatusHead, flags) == 28 &&
                  offsetof(CheekyStatusHead, nrEvalsPerSec) == 36,
              "Cheeky status block layout (patches/cheeky/dcs_status_block.hpp DcsVrStatusV1)");
constexpr uint32_t kCheekyStatusMagic = 0x53525644u, kCheekyNrOn = 1u, kCheekyQuadFocus = 2u, kCheekyAttached = 8u;
// cls: dlssv::Class (0 unknown, 1 periphery, 2 focus).
inline bool Dlss5Output(bool statusOk, uint32_t flags, uint32_t nrEvalsPerSec, uint64_t ageMs, bool standIn, int cls) {
  if (!statusOk || ageMs > 2000 || !(flags & kCheekyNrOn) || !(flags & kCheekyAttached) || nrEvalsPerSec == 0) return false;
  return !(flags & kCheekyQuadFocus) || standIn || cls == 2 /*dlssv::kFocus*/;
}
// The DLSS 5 state is logged per view class (a Cheeky stand-in counts as focus), once at each
// change of that class's state: with quad focus the periphery (plain) and the focus (toned) alternate every frame, and one
// shared state logged every flip. state: 0 plain, 1 DLSS 5 left alone, 2 toned. True: log this one.
inline int Dlss5LogClass(bool standIn, int cls) { return standIn ? 2 : (cls == 1 || cls == 2 ? cls : 0); }
// The low-light gate's focus views: the class when known (a Cheeky stand-in of the periphery is periphery), a stand-in of
// unknown class counts as focus (final audit B1).
inline bool GateFocusView(bool standIn, int cls) { return cls == 2 || (cls == 0 && standIn); }
inline bool Dlss5LogChange(int (&logged)[3], int logCls, int state) {
  int& l = logged[logCls < 0 || logCls > 2 ? 0 : logCls];
  if (state == l) return false;
  const bool log = l >= 0 || state != 0;  // the first plain state is not news
  l = state;
  return log;
}
inline HANDLE g_cheekyMap = nullptr;
inline std::atomic<const volatile uint8_t*> g_cheekyView{nullptr};
// Worker (each tick until found): Cheeky creates the block when it attaches; opened read-only.
inline void OpenCheekyStatus() {
  if (g_cheekyView.load()) return;
  wchar_t name[64];
  swprintf_s(name, L"Local\\DcsVrControlStatus-%lu", GetCurrentProcessId());
  HANDLE m = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
  if (!m) return;
  void* p = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 128);
  if (!p) {
    CloseHandle(m);
    return;
  }
  g_cheekyMap = m;
  g_cheekyView.store(static_cast<const volatile uint8_t*>(p));
  Log("dlss repair: Cheeky's status block found: with DLSS 5 on, the repair rebuilds in DLSS 5's tones");
}
// Payload stop, with no evaluation in flight (under g_evalLock).
inline void CloseCheekyStatus() {
  const volatile uint8_t* p = g_cheekyView.exchange(nullptr);
  if (p) UnmapViewOfFile(const_cast<uint8_t*>(p));
  if (g_cheekyMap) CloseHandle(g_cheekyMap), g_cheekyMap = nullptr;
}
// Tests: a block of their own in place of Cheeky's (null: none).
inline const CheekyStatusHead* g_testCheeky = nullptr;
// The block's flags, DLSS-NR evaluations per second and age (seqlock: an even sequence unchanged around the copy; the
// first 40 bytes of the 128-byte block).
inline bool ReadCheekyStatus(uint32_t* flags, uint32_t* nrEvalsPerSec, uint64_t* ageMs) {
  CheekyStatusHead h{};
  if (g_testCheeky) {
    h = *g_testCheeky;
  } else {
    const volatile uint8_t* p = g_cheekyView.load(std::memory_order_acquire);
    if (!p) return false;
    bool ok = false;
    for (int i = 0; i < 8 && !ok; ++i) {
      const uint32_t s0 = *reinterpret_cast<const volatile uint32_t*>(p + 12);
      if (s0 & 1u) continue;
      std::atomic_thread_fence(std::memory_order_acquire);
      for (size_t k = 0; k < sizeof(h); ++k) reinterpret_cast<uint8_t*>(&h)[k] = p[k];
      std::atomic_thread_fence(std::memory_order_acquire);
      ok = *reinterpret_cast<const volatile uint32_t*>(p + 12) == s0;
    }
    if (!ok) return false;
  }
  if (h.magic != kCheekyStatusMagic || h.version != 1 || h.size != 128) return false;
  *flags = h.flags;
  *nrEvalsPerSec = h.nrEvalsPerSec;
  const uint64_t now = GetTickCount64();
  *ageMs = now >= h.publishMs ? now - h.publishMs : 0;
  return true;
}
inline int g_dlss5Logged[3] = {-1, -1, -1};  // render thread: the last DLSS 5 state logged per Dlss5LogClass (-1: none yet)

struct CsState {
  UINT cbFirst = 0, cbNum = 0;  // CS b0's constant range (cbRange: bound with a range)
  bool cbRange = false;
  ID3D11ComputeShader* cs = nullptr;
  ID3D11ClassInstance* inst[256] = {};
  UINT nInst = 256;
  ID3D11Buffer* cb = nullptr;
  ID3D11ShaderResourceView* srv[9] = {};  // t0..t8 (the blend binds nine)
  ID3D11UnorderedAccessView* uav[4] = {};  // u0..u3 (the age pass binds four)
};
inline void Save(ID3D11DeviceContext* c, CsState& s) {
  c->CSGetShader(&s.cs, s.inst, &s.nInst);
  ID3D11DeviceContext1* c1 = nullptr;  // CS b0 with its constant range (DCS may bind a range with *1)
  if (SUCCEEDED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) && c1) {
    c1->CSGetConstantBuffers1(0, 1, &s.cb, &s.cbFirst, &s.cbNum);
    s.cbRange = s.cb && s.cbNum != 0;
    c1->Release();
  } else {
    c->CSGetConstantBuffers(0, 1, &s.cb);
  }
  c->CSGetShaderResources(0, 9, s.srv);
  c->CSGetUnorderedAccessViews(0, 4, s.uav);
}
inline void Restore(ID3D11DeviceContext* c, CsState& s) {
  c->CSSetShader(s.cs, s.nInst ? s.inst : nullptr, s.nInst);
  ID3D11DeviceContext1* c1 = nullptr;
  if (s.cbRange && SUCCEEDED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) && c1) {
    c1->CSSetConstantBuffers1(0, 1, &s.cb, &s.cbFirst, &s.cbNum);
    c1->Release();
  } else {
    c->CSSetConstantBuffers(0, 1, &s.cb);
  }
  c->CSSetShaderResources(0, 9, s.srv);
  const UINT keep[4] = {static_cast<UINT>(-1), static_cast<UINT>(-1), static_cast<UINT>(-1), static_cast<UINT>(-1)};
  c->CSSetUnorderedAccessViews(0, 4, s.uav, keep);
  Rel(s.cs), Rel(s.cb);
  for (auto*& u : s.uav) Rel(u);
  for (UINT i = 0; i < s.nInst && i < 256; ++i) Rel(s.inst[i]);
  for (auto*& v : s.srv) Rel(v);
}

// What one evaluation of ours holds (render thread): the device, the masks (AddRef'd), and DCS's compute state while
// ours is bound. ReleaseHeld runs at the end of After / Before, and from EvalHook's fault handler, so a fault releases
// what was taken so far and puts DCS's compute state back. (The views of DCS's textures are the slot's cache.)
struct Held {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  ID3D11ShaderResourceView* mask[3] = {};  // the emitter, alpha-effect and cockpit-glass masks
  CsState st;
  bool saved = false;                      // st holds DCS's compute state (ours is bound)
};
inline Held g_held;
inline void ReleaseHeld() {
  Held& hd = g_held;
  if (hd.saved && hd.c) Restore(hd.c, hd.st);
  hd.saved = false;
  hd.st = CsState{};
  for (auto*& s : hd.mask) Rel(s);
  Rel(hd.dev);
  hd.c = nullptr;
}
inline void ReleaseHeldSeh() {
  __try {
    ReleaseHeld();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_held.saved = false;  // given up: what is left is leaked, never used again
  }
}

// The inputs Before and After read alike: the render size of this evaluation (else the creation's), the subrect bases,
// DCS's textures and their views (the slot's cache), and whether every subrect fits its texture.
struct EvalInputs {
  const Sizes* sz = nullptr;
  uint32_t w = 0, hh = 0, bx = 0, by = 0, mx = 0, my = 0, dx = 0, dy = 0;
  D3D11Res *colorR = nullptr, *mvR = nullptr, *depthR = nullptr;
  ID3D11ShaderResourceView *colorSrv = nullptr, *mvSrv = nullptr, *depthSrv = nullptr;
};
inline bool ReadInputs(const void* h, const NgxParam* p, EvalInputs& in) {
  in.sz = FindSizes(h);
  in.w = in.sz ? in.sz->inW : 0, in.hh = in.sz ? in.sz->inH : 0;
  uint32_t rw = 0, rh = 0;
  if (p->Get("DLSS.Render.Subrect.Dimensions.Width", &rw) == 1 && p->Get("DLSS.Render.Subrect.Dimensions.Height", &rh) == 1 && rw && rh)
    in.w = rw, in.hh = rh;
  p->Get("DLSS.Input.Color.Subrect.Base.X", &in.bx);
  p->Get("DLSS.Input.Color.Subrect.Base.Y", &in.by);
  p->Get("DLSS.Input.MV.Subrect.Base.X", &in.mx);
  p->Get("DLSS.Input.MV.Subrect.Base.Y", &in.my);
  p->Get("DLSS.Input.Depth.Subrect.Base.X", &in.dx);
  p->Get("DLSS.Input.Depth.Subrect.Base.Y", &in.dy);
  p->Get("Color", &in.colorR);
  p->Get("MotionVectors", &in.mvR);
  p->Get("Depth", &in.depthR);
  return in.w && in.hh && in.colorR && in.mvR && in.depthR;
}
inline bool ResolveViews(ID3D11Device* dev, ViewState& v, EvalInputs& in) {
  in.colorSrv = CachedSrv(dev, v.color, reinterpret_cast<ID3D11Resource*>(in.colorR), false);
  in.mvSrv = CachedSrv(dev, v.mv, reinterpret_cast<ID3D11Resource*>(in.mvR), false);
  in.depthSrv = CachedSrv(dev, v.depth, reinterpret_cast<ID3D11Resource*>(in.depthR), true);
  const D3D11_TEXTURE2D_DESC &cd = v.color.desc, &md = v.mv.desc, &dd = v.depth.desc;
  return in.colorSrv && in.mvSrv && in.depthSrv && in.bx + in.w <= cd.Width && in.by + in.hh <= cd.Height &&
         in.mx + in.w <= md.Width && in.my + in.hh <= md.Height && in.dx + in.w <= dd.Width && in.dy + in.hh <= dd.Height;
}

// What After resolved for one evaluation (render thread): DCS's inputs and their views, the feature's slot, DLSS's
// output (its UAV, subrect and size), whether the blend reads that output in place, and DLSS 5 in it.
struct AfterPlan {
  EvalInputs in;
  int vi = -1;
  ViewState* v = nullptr;
  D3D11Res* outR = nullptr;
  ID3D11UnorderedAccessView* outUav = nullptr;
  uint32_t ox = 0, oy = 0, outW = 0, outH = 0;
  bool inPlace = false;  // the blend reads DLSS's output in place (InPlaceFor), else from v->old
  bool dlss5 = false;    // DLSS 5 in this view's output (Dlss5Output)
  bool tone = false;     // DLSS 5 rebuilt in its tones (the tone pass and the toned blend are available)
};

// The output copy the blend reads where it cannot read DLSS's output in place: made on first need, at the output's size
// and format; a copy left from another size or format goes. False when it cannot be created (logged once).
inline bool EnsureOutputCopy(ID3D11Device* dev, ViewState& v, uint32_t outW, uint32_t outH, DXGI_FORMAT fmt) {
  if (v.old && v.oldW == outW && v.oldH == outH && v.oldFmt == fmt) return true;
  Rel(v.oldSrv), Rel(v.old);
  D3D11_TEXTURE2D_DESC d{};
  d.Width = outW, d.Height = outH, d.MipLevels = 1, d.ArraySize = 1, d.SampleDesc.Count = 1, d.Usage = D3D11_USAGE_DEFAULT;
  d.Format = fmt;
  d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  if (FAILED(dev->CreateTexture2D(&d, nullptr, &v.old)) || FAILED(dev->CreateShaderResourceView(v.old, nullptr, &v.oldSrv))) {
    Rel(v.oldSrv), Rel(v.old);
    static bool logged = false;
    if (!logged) {
      logged = true;
      Log("dlss repair: the copy of DLSS's output (fmt %d %ux%u) could not be created: those evaluations are left as they are",
          fmt, outW, outH);
    }
    return false;
  }
  v.oldW = outW, v.oldH = outH, v.oldFmt = fmt;
  return true;
}

// DLSS 5 in this view's output (Cheeky's status block, Dlss5Output) and whether the toned path is available (its
// shaders and the slot's tone buffer); without DLSS 5 the slot's tone buffer goes. Each view class's state is logged
// at its changes (Dlss5LogChange).
inline void DecideDlss5(ID3D11Device* dev, const void* h, AfterPlan& pl) {
  ViewState& v = *pl.v;
  uint32_t cf = 0, nrEvals = 0;
  uint64_t age = 0;
  const bool st = ReadCheekyStatus(&cf, &nrEvals, &age);
  const bool standIn = IsCheekyStandIn(h);
  const int cls = pl.in.sz ? pl.in.sz->cls : 0;
  pl.dlss5 = Dlss5Output(st, cf, nrEvals, age, standIn, cls);
  if (pl.dlss5)
    pl.tone = (pl.inPlace ? g_toneInCs && g_blendToneInCs : g_toneCs && g_blendToneCs) && EnsureTone(dev, v, pl.outW, pl.outH);
  else if (v.tone)
    Rel(v.toneUav), Rel(v.toneSrv), Rel(v.tone), v.toneN = 0;  // DLSS 5 off: its VRAM back
  const int state = pl.dlss5 ? (pl.tone ? 2 : 1) : 0;
  const int logCls = Dlss5LogClass(standIn, cls);
  if (Dlss5LogChange(g_dlss5Logged, logCls, state))
    Log("dlss repair: %s views: %s", logCls == 2 ? "focus" : logCls == 1 ? "periphery" : "unknown",
        state == 2 ? "DLSS 5 in the output (Cheeky NR on): repaired pixels and the light clamp in DLSS 5's tones (local colour transfer)"
        : state == 1 ? "DLSS 5 in the output but the colour transfer is not available: its output is left alone"
                     : "DLSS 5 off: the plain repair");
}

// After, step 1 (resolve): DCS's parameters and textures, the slot, the shaders and textures of the repair, DLSS's
// output and how the blend reads it, DLSS 5. False: this evaluation is left as DLSS made it (counted as skipped when
// its parameters are missing; a view that cannot be used is logged once). g_held.dev holds the device once it is had.
inline bool ResolveAfter(ID3D11DeviceContext* c, const void* h, const NgxParam* p, int64_t now, AfterPlan& pl) {
  EvalInputs& in = pl.in;
  p->Get("Output", &pl.outR);
  p->Get("DLSS.Output.Subrect.Base.X", &pl.ox);
  p->Get("DLSS.Output.Subrect.Base.Y", &pl.oy);
  const bool have = ReadInputs(h, p, in);
  pl.outW = in.sz ? in.sz->outW : 0, pl.outH = in.sz ? in.sz->outH : 0;
  if (!pl.outW || !pl.outH) {
    p->Get("OutWidth", &pl.outW);
    p->Get("OutHeight", &pl.outH);
  }
  if (!have || !pl.outR || !pl.outW || !pl.outH) {
    g_skipped.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  ID3D11Device*& dev = g_held.dev;
  c->GetDevice(&dev);
  if (!dev) return false;
  pl.vi = SlotOf(h);
  ViewState& v = g_v[pl.vi];
  pl.v = &v;
  v.lastUse = now;
  const uint32_t w = in.w, hh = in.hh, outW = pl.outW, outH = pl.outH, ox = pl.ox, oy = pl.oy;
  // f7: a parked view (the low-light gate closed for EdgeRepairParkAfter evaluations) makes none of the repair's own
  // textures here; Unpark makes them when the gate opens (After).
  const bool base = EnsureBase(dev), texs = base && (v.parked || EnsureView(dev, v, w, hh));
  bool ok = texs && ResolveViews(dev, v, in);
  pl.outUav = ok ? CachedUav(dev, v.out, reinterpret_cast<ID3D11Resource*>(pl.outR)) : nullptr;
  const D3D11_TEXTURE2D_DESC& od = v.out.desc;
  ok = ok && pl.outUav && ox + outW <= od.Width && oy + outH <= od.Height;
  if (!ok && !g_badLogged) {
    g_badLogged = true;
    Log("dlss repair: view %d not usable: shaders %d, own textures %d (%ux%u); color fmt %d %ux%u (srv %d), mv fmt %d %ux%u "
        "(srv %d), depth fmt %d %ux%u (srv %d), output fmt %d %ux%u bind 0x%x (uav %d), out %ux%u at %u,%u, render %ux%u at %u,%u",
        pl.vi, base, texs, w, hh, v.color.desc.Format, v.color.desc.Width, v.color.desc.Height, in.colorSrv != nullptr,
        v.mv.desc.Format, v.mv.desc.Width, v.mv.desc.Height, in.mvSrv != nullptr, v.depth.desc.Format, v.depth.desc.Width,
        v.depth.desc.Height, in.depthSrv != nullptr, od.Format, od.Width, od.Height, od.BindFlags, pl.outUav != nullptr, outW,
        outH, ox, oy, w, hh, in.bx, in.by);
  }
  // The blend reads DLSS's output in place where the device can (no copy: about 83 MB less with Quad Views), else
  // from the slot's copy; reading in place, a copy left from before goes.
  pl.inPlace = ok && InPlaceFor(dev, v, od.Format);
  if (pl.inPlace && v.old) {
    Rel(v.oldSrv), Rel(v.old);
    v.oldW = v.oldH = 0, v.oldFmt = DXGI_FORMAT_UNKNOWN;
  }
  if (v.parked) return ok;  // f7: the output copy, the lists and DLSS 5's tone sums too (Unpark)
  if (ok && !pl.inPlace) ok = EnsureOutputCopy(dev, v, outW, outH, od.Format);
  ok = ok && EnsureList(dev, v, outW, outH);
  if (ok) DecideDlss5(dev, h, pl);
  return ok;
}

// f7 VRAM ([DLSS] EdgeRepairParkAfter): the bytes of the repair's own textures in this slot (the log lines).
inline double ParkBytes(const ViewState& v) {
  auto buf = [](ID3D11Buffer* b) -> double {
    if (!b) return 0.0;
    D3D11_BUFFER_DESC d{};
    b->GetDesc(&d);
    return d.ByteWidth;
  };
  double n = 0.0;
  if (v.age[0]) n += 2.0 * v.w * v.h * (2 + 2) + static_cast<double>(TileCount(v.w)) * TileCount(v.h) + 8;
  if (v.old) n += static_cast<double>(v.oldW) * v.oldH * 8;  // the copy path (formats up to 8 bytes; in place: none)
  n += buf(v.tone);
  for (ID3D11Buffer* b : v.list) n += buf(b);
  n += buf(v.args) + buf(v.argsAll) + buf(v.counts) + buf(v.countsAll);
  return n;
}
// The low-light gate closed for EdgeRepairParkAfter evaluations in a row (render thread, after this evaluation's
// dispatch, which left DLSS's output alone): the repair's own textures go. Exact: while the gate is closed nothing reads
// them (havePrev and ageValid are already false), and when it opens the first evaluation has no history, so it writes
// this frame's depth, ages and count before anything reads them (only the meter's buffers and the views of DCS's
// textures stay).
inline void Park(ViewState& v, int vi, uint32_t after) {
  const double mb = ParkBytes(v) / 1048576.0;
  for (int k = 0; k < 2; ++k) Rel(v.ageUav[k]), Rel(v.ageSrv[k]), Rel(v.age[k]), Rel(v.dzUav[k]), Rel(v.dzSrv[k]), Rel(v.dz[k]);
  for (int k = 0; k < 2; ++k) Rel(v.cutUav[k]), Rel(v.cutSrv[k]), Rel(v.cut[k]);
  Rel(v.tilesUav), Rel(v.tilesSrv), Rel(v.tiles);
  Rel(v.oldSrv), Rel(v.old);
  Rel(v.toneUav), Rel(v.toneSrv), Rel(v.tone);
  v.toneN = 0;
  FreeList(v);
  v.w = v.h = v.oldW = v.oldH = 0;
  v.oldFmt = DXGI_FORMAT_UNKNOWN;
  v.havePrev = false, v.ageValid = false;
  v.parked = true;
  g_parks.fetch_add(1, std::memory_order_relaxed);
  Log("dlss repair: view %d parked: the low-light gate closed for %u evaluations, its repair textures freed (%.1f MB: ages, "
      "depth copies, tiles, tone sums, tile lists; [DLSS] EdgeRepairParkAfter=%u, 0 keeps them)",
      vi, after, mb, after);
}
// The gate open again on a parked view (render thread, before this evaluation's dispatch): the textures ResolveAfter
// skipped. False: not made (this evaluation is left as DLSS made it; the next one tries again).
inline bool Unpark(ID3D11Device* dev, const void* h, AfterPlan& pl) {
  ViewState& v = *pl.v;
  const D3D11_TEXTURE2D_DESC& od = v.out.desc;
  const bool ok = EnsureView(dev, v, pl.in.w, pl.in.hh) && (pl.inPlace || EnsureOutputCopy(dev, v, pl.outW, pl.outH, od.Format)) &&
                  EnsureList(dev, v, pl.outW, pl.outH);
  if (!ok) {
    if (g_unparkFailed.fetch_add(1, std::memory_order_relaxed) == 0)
      Log("dlss repair: view %d: the gate opened but its repair textures could not be made again: left as DLSS made it, "
          "retried each evaluation", pl.vi);
    return false;
  }
  DecideDlss5(dev, h, pl);
  v.parked = false, v.closedN = 0;
  v.havePrev = false, v.ageValid = false;  // (already: the history starts over)
  g_unparks.fetch_add(1, std::memory_order_relaxed);
  Log("dlss repair: view %d unparked: the low-light gate opened, its repair textures made again (%.1f MB)", pl.vi,
      ParkBytes(v) / 1048576.0);
  return true;
}

// After, step 2 (bind): the passes' constant buffer for this evaluation (the tuning, DCS's subrects, jitter and MV
// scale, the flags).
inline Params AfterParams(const AfterPlan& pl, const Tuning& tu, float jx, float jy, float sx, float sy, bool maskExpected) {
  const EvalInputs& in = pl.in;
  const ViewState& v = *pl.v;
  Params prm{};
  prm.size[0] = static_cast<int32_t>(in.w), prm.size[1] = static_cast<int32_t>(in.hh);
  prm.mvBase[0] = static_cast<int32_t>(in.mx), prm.mvBase[1] = static_cast<int32_t>(in.my);
  prm.mvScale[0] = sx, prm.mvScale[1] = sy;
  namespace K = ::dkeys;
  prm.flags = AfterFlags(v.ageValid, tu[K::kEdgeRepair], maskExpected,
                         AfterEmittersInjected(::dmask::g_lightOn.load(std::memory_order_relaxed), g_injOn.load(std::memory_order_relaxed),
                                               g_injDead.load(std::memory_order_relaxed)),
                         DepthNotInverted(in.sz));
  prm.depthBase[0] = static_cast<int32_t>(in.dx), prm.depthBase[1] = static_cast<int32_t>(in.dy);
  prm.zRatio = static_cast<float>(tu[K::kEdgeRepairDepthRatio]) / 100.f;
  const int lr = tu[K::kEdgeRepairLights];
  prm.lightRatio = lr > 0 ? static_cast<float>(std::max(lr, kLightRatioOnMin)) / 100.f : 0.f;
  prm.frames = static_cast<uint32_t>(tu[K::kEdgeRepairFrames]);
  prm.flatFrames = static_cast<uint32_t>(tu[K::kEdgeRepairFlatFrames]);
  prm.ratio[0] = static_cast<float>(in.w) / static_cast<float>(pl.outW);
  prm.ratio[1] = static_cast<float>(in.hh) / static_cast<float>(pl.outH);
  // gJitter is the sample's offset from the texel centre (the shaders read the unjittered position p at texel p - gJitter
  // - 0.5). DCS's Jitter.Offset is the image's shift (+x right, +y down): the same Halton(2,3) - 0.5 values as its gProj
  // shift (DcsQvCull cockpit_motion jitterCur) and DLSS's own convention (the real-DLSS harness: the opposite sign gives
  // 3.5x the error on a still scene). So a texel samples the scene at its centre minus Jitter.Offset: the negation.
  prm.jitter[0] = -jx;
  prm.jitter[1] = -jy;
  prm.colorBase[0] = static_cast<int32_t>(in.bx), prm.colorBase[1] = static_cast<int32_t>(in.by);
  prm.outBase[0] = static_cast<int32_t>(pl.ox), prm.outBase[1] = static_cast<int32_t>(pl.oy);
  prm.outSize[0] = static_cast<int32_t>(pl.outW), prm.outSize[1] = static_cast<int32_t>(pl.outH);
  prm.strength = static_cast<float>(tu[K::kEdgeRepairStrength]) / 100.f;
  return prm;
}

// The 'first view' line: once per feature handle, and again after a mission change (dlssv::life::NoteMissionEvent).
inline void LogFirstView(const AfterPlan& pl, const void* h, const Params& prm, float jx, float jy, float sx, float sy) {
  ViewState& v = *pl.v;
  const uint32_t gen = g_missionGen.load(std::memory_order_relaxed);
  if (v.loggedGen == gen) return;
  v.loggedGen = gen;
  g_firstLogged = true;
  const EvalInputs& in = pl.in;
  Log("dlss repair: first view %d (handle 0x%llx%s, %s): render %ux%u (color at %u,%u fmt %d, mv at %u,%u fmt %d, mv "
      "scale %.2f,%.2f), output %ux%u at %u,%u fmt %d, Jitter.Offset %.3f,%.3f, frames %u; depth fmt %d at %u,%u, create flags "
      "0x%x; output read %s; DLSS 5 %s",
      pl.vi, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)), IsCheekyStandIn(h) ? ", Cheeky stand-in" : "",
      in.sz && in.sz->cls == 1 ? "periphery" : in.sz && in.sz->cls == 2 ? "focus" : "view class unknown", in.w, in.hh, in.bx,
      in.by, v.color.desc.Format, in.mx, in.my, v.mv.desc.Format, sx, sy, pl.outW, pl.outH, pl.ox, pl.oy, v.out.desc.Format, jx,
      jy, prm.frames, v.depth.desc.Format, in.dx, in.dy, in.sz ? in.sz->createFlags : 0u,
      pl.inPlace ? "in place (typed UAV load)" : "from a copy (the device cannot load its format from a UAV)",
      pl.dlss5 ? (pl.tone ? "on (toned)" : "on (left alone)") : "off");
}

// The scene meter's buffers of a view (the low-light gate): made on first need, kept with the view.
inline bool EnsureMeter(ID3D11Device* dev, ViewState& v) {
  if (v.meter && v.meterUav && v.meterStage[0] && v.meterStage[1] && v.meterStage[2]) return true;
  Rel(v.meterUav), Rel(v.meter);
  for (ID3D11Buffer*& b : v.meterStage) Rel(b);
  v.meterN = 0;
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = 8, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  D3D11_UNORDERED_ACCESS_VIEW_DESC bu{};
  bu.Format = DXGI_FORMAT_R32_UINT, bu.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, bu.Buffer.NumElements = 2;
  if (FAILED(dev->CreateBuffer(&bd, nullptr, &v.meter)) || FAILED(dev->CreateUnorderedAccessView(v.meter, &bu, &v.meterUav)))
    return false;
  D3D11_BUFFER_DESC sd{};
  sd.ByteWidth = 8, sd.Usage = D3D11_USAGE_STAGING, sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  for (ID3D11Buffer*& b : v.meterStage)
    if (FAILED(dev->CreateBuffer(&sd, nullptr, &b))) return false;
  return true;
}
// The view's meter reading from two evaluations ago (no wait: a copy still in flight is skipped), into g_gateRd.
// 1: a reading; 0: none due yet; -1: failed (gate::Read).
inline int ReadMeter(ID3D11DeviceContext* c, ViewState& v, int vi, bool focus, int64_t now) {
  if (!v.meter || v.meterN < 2) return 0;
  ID3D11Buffer* st = v.meterStage[(v.meterN + 1) % 3];  // copied at evaluation meterN - 2
  D3D11_MAPPED_SUBRESOURCE m{};
  if (FAILED(c->Map(st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)) || !m.pData) return -1;
  const uint32_t* u = static_cast<const uint32_t*>(m.pData);
  const uint32_t sum = u[0], n = u[1];
  c->Unmap(st, 0);
  double mean = 0.0;
  if (!gate::MeterMean(sum, n, &mean)) return -1;
  g_gateRd[vi] = gate::Reading{mean, n, now, focus};
  return 1;
}
// The gate's weight for this evaluation (render thread): the meter read (rd, ReadMeter's result), the readings into the
// scene level, one step of the gate. -1 while nothing is known (gate::Weight).
inline double GateWeight(const Tuning& tu, int rd, int64_t now, int64_t freq) {
  const uint32_t gen = g_missionGen.load(std::memory_order_relaxed);
  if (gen != g_gateGen) {  // a new mission: its first reading sets the state at once
    g_gateGen = gen;
    g_gate = gate::Ctl{};
    for (gate::Reading& r : g_gateRd) r = gate::Reading{};
  }
  const bool lowLight = tu[::dkeys::kEdgeRepairLowLight] != 0;
  if (lowLight) gate::Read(g_gate, rd, now, freq);
  else g_gate.miss = 0, g_gate.blind = false;  // Always: the meter's reads do not matter
  double level = 0.0, all = 0.0;
  const bool have = gate::SceneLevel(g_gateRd, 8, now, freq, &level, &all);
  if (have) {
    g_gateLevel.store(static_cast<float>(level), std::memory_order_relaxed);
    g_gateLevelAll.store(static_cast<float>(all), std::memory_order_relaxed);
  }
  const double dt = g_gate.qpc ? static_cast<double>(now - g_gate.qpc) / static_cast<double>(freq) : 0.0;
  g_gate.qpc = now;
  const double w = gate::Weight(g_gate, lowLight, have, level, tu[::dkeys::kEdgeRepairLowLightLevel] * gate::kLevelUnit,
                                (std::min)(dt, 0.25));
  g_gateBlind.store(g_gate.blind ? 1 : 0, std::memory_order_relaxed);
  g_gateW.store(lowLight ? static_cast<float>(w) : -1.f, std::memory_order_relaxed);
  g_gateOpen.store(lowLight && !g_gate.blind && g_gate.s.w >= 0.0 ? (g_gate.s.open ? 1 : 0) : -1, std::memory_order_relaxed);
  // Every change is counted here, on the render thread: the worker's log samples the state and would miss a quick
  // blind / reading / blind cycle (REVIEW_R5 #1).
  const int state = !lowLight ? -1 : g_gate.blind ? 2 : g_gate.s.w >= 0.0 ? (g_gate.s.open ? 1 : 0) : -1;
  if (state != g_gateState) {
    if (state >= 0) g_gateChanges.fetch_add(1, std::memory_order_relaxed);
    g_gateState = state;
  }
  return w;
}

// After, step 3 (dispatch), with the constant buffer mapped: the age pass, then (with history) the output copy, the
// tone pass and the blend. DCS's compute state is saved before and put back after (g_held while ours is bound).
// light: the view's emitter mask (null: none found; the age pass then reads 0, no emitter).
// repair false (the low-light gate closed): the scene meter alone, DLSS's output untouched.
inline void DispatchAfter(ID3D11DeviceContext* c, ID3D11Device* dev, const AfterPlan& pl, ID3D11ShaderResourceView* light,
                          bool histOk, bool everyTile, bool repair = true, bool meter = false) {
  ViewState& v = *pl.v;
  const EvalInputs& in = pl.in;
  const bool inPlace = pl.inPlace, tone = pl.tone;
  ID3D11UnorderedAccessView* outUav = pl.outUav;
  CsState& st = g_held.st;
  Save(c, st);
  g_held.c = c, g_held.saved = true;
  Timing* tm = BeginTiming(dev, c, true);
  ID3D11ShaderResourceView* none[9] = {};
  ID3D11UnorderedAccessView* noUav[4] = {};
  const int cur = v.cur ^ 1, prv = v.cur;
  c->CSSetConstantBuffers(0, 1, &g_cb);
  if (meter) {  // the scene meter (the low-light gate): its sum and count, copied for the read two evaluations later
    const UINT zero[4] = {};
    c->ClearUnorderedAccessViewUint(v.meterUav, zero);
    c->CSSetShader(g_meterCs, nullptr, 0);
    c->CSSetUnorderedAccessViews(0, 1, &v.meterUav, nullptr);
    c->CSSetShaderResources(0, 1, &in.colorSrv);
    c->Dispatch(TileCount(TileCount(in.w)), TileCount(TileCount(in.hh)), 1);
    c->CSSetShaderResources(0, 1, none);
    c->CSSetUnorderedAccessViews(0, 1, noUav, nullptr);
    c->CopyResource(v.meterStage[v.meterN % 3], v.meter);
    ++v.meterN;
  }
  if (repair) {
    // Pass 1: this frame's depth into dz[cur] (dz[prv] holds the previous frame's), the ages, the count of uncovered
    // texels (u1, from 0; t5: the previous frame's, a cut there: no history) and the tiles. Without history (the first
    // frame, a gap, a reset) only the depth counts: the ages and the count are not read next frame (ageValid false).
    {
      const UINT zero[4] = {};
      c->ClearUnorderedAccessViewUint(v.cutUav[cur], zero);
      ID3D11ShaderResourceView* s1[7] = {in.depthSrv, v.dzSrv[prv], v.ageSrv[prv], in.mvSrv, light, v.cutSrv[prv], in.colorSrv};
      ID3D11UnorderedAccessView* u1[4] = {v.ageUav[cur], v.cutUav[cur], v.dzUav[cur], v.tilesUav};
      c->CSSetShader(g_ageCs, nullptr, 0);
      c->CSSetUnorderedAccessViews(0, 4, u1, nullptr);
      c->CSSetShaderResources(0, 7, s1);
      c->Dispatch(TileCount(in.w), TileCount(in.hh), 1);
      c->CSSetShaderResources(0, 7, none);
      c->CSSetUnorderedAccessViews(0, 4, noUav, nullptr);
      MarkTiming(c, tm, kSegAge);
    }
    if (histOk && pl.dlss5 && !tone) {
      g_toneMissed.fetch_add(1, std::memory_order_relaxed);  // DLSS 5 without the transfer: its output left alone
    } else if (histOk) {
      // Pass 2: the blend, over DLSS's output in place or over its copy (t5: the count, a cut repairs nothing; t6: the tiles).
      if (!inPlace) {
        const D3D11_BOX box = {pl.ox, pl.oy, 0, pl.ox + pl.outW, pl.oy + pl.outH, 1};
        c->CopySubresourceRegion(v.old, 0, 0, 0, 0, reinterpret_cast<ID3D11Resource*>(pl.outR), 0, &box);
        MarkTiming(c, tm, kSegCopy);
      }
      const TileDispatch td = BuildTileLists(c, v, g_listCs, tone ? g_listToneCs : nullptr, v.tilesSrv, pl.outW, pl.outH, everyTile);
      if (tone) {
        // The tone pass (DLSS 5's output against the current frame, per 8x8 output tile of its list), read by the toned
        // blend (t7).
        ID3D11ShaderResourceView* st3[4] = {inPlace ? nullptr : v.oldSrv, in.colorSrv, v.ageSrv[cur], td.counts};
        ID3D11UnorderedAccessView* ut3[3] = {inPlace ? outUav : nullptr, v.toneUav, td.toneList};
        c->CSSetShader(inPlace ? g_toneInCs : g_toneCs, nullptr, 0);
        c->CSSetUnorderedAccessViews(0, 3, ut3, nullptr);
        c->CSSetShaderResources(0, 4, st3);
        c->DispatchIndirect(td.args, 12);
        c->CSSetShaderResources(0, 4, none);
        c->CSSetUnorderedAccessViews(0, 3, noUav, nullptr);
      }
      ID3D11ShaderResourceView* s2[9] = {inPlace ? nullptr : v.oldSrv, in.colorSrv, v.ageSrv[cur], v.dzSrv[cur], light, v.cutSrv[cur],
                                         v.tilesSrv, tone ? v.toneSrv : nullptr, td.counts};
      ID3D11UnorderedAccessView* ub[2] = {outUav, td.blendList};
      c->CSSetShader(tone ? (inPlace ? g_blendToneInCs : g_blendToneCs) : (inPlace ? g_blendInCs : g_blendCs), nullptr, 0);
      c->CSSetUnorderedAccessViews(0, 2, ub, nullptr);
      c->CSSetShaderResources(0, 9, s2);
      c->DispatchIndirect(td.args, 0);
      c->CSSetShaderResources(0, 9, none);
      c->CSSetUnorderedAccessViews(0, 2, noUav, nullptr);
      MarkTiming(c, tm, kSegBlend);
      g_applied.fetch_add(1, std::memory_order_relaxed);
      (inPlace ? g_inPlaceN : g_copyN).fetch_add(1, std::memory_order_relaxed);
      (inPlace ? g_inPlaceAll : g_copyAll).fetch_add(1, std::memory_order_relaxed);
      if (tone) g_toned.fetch_add(1, std::memory_order_relaxed);
    }
  }  // repair
  EndTiming(c, tm);
  Restore(c, st);
  g_held.saved = false, g_held.st = CsState{};
}

// After a successful DLSS evaluation (render thread): resolve, bind, dispatch. Plain pointers and COM only (the caller
// wraps it in SEH); what it holds is released at its end (ReleaseHeld), or by the caller's fault handler.
inline void After(void* ctxv, const void* h, const NgxParam* p) {
  ReleaseHeld();
  if (!g_on.load(std::memory_order_relaxed) || g_dead.load(std::memory_order_relaxed) || !ctxv || !p) return;
  ID3D11DeviceContext* c = static_cast<ID3D11DeviceContext*>(ctxv);
  if (c->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return;
  LARGE_INTEGER now, f;
  now.QuadPart = NowQpc();
  QueryPerformanceFrequency(&f);
  FreeIdleSlots(now.QuadPart, f.QuadPart);
  AfterPlan pl;
  const bool ok = ResolveAfter(c, h, p, now.QuadPart, pl);
  if (!g_held.dev) return;  // (no device: nothing held)
  if (ok) {
    ViewState& v = *pl.v;
    const Tuning tu = g_tuning.Load();
    int reset = 0;
    p->Get("Reset", &reset);
    // History: the previous evaluation of this feature less than 100 ms ago, no reset.
    const int64_t gap = g_testHistoryGap ? g_testHistoryGap : f.QuadPart / 10;
    const bool histOk = v.havePrev && !reset && now.QuadPart - v.lastQpc < gap;
    float jx = 0.f, jy = 0.f, sx = 1.f, sy = 1.f;
    p->Get("Jitter.Offset.X", &jx);
    p->Get("Jitter.Offset.Y", &jy);
    p->Get("MV.Scale.X", &sx);
    p->Get("MV.Scale.Y", &sy);
    // The view's emitter mask, as Before finds it (AddRef'd), whenever the emitter coverage is drawn (kEmitterAges:
    // the emitter ages gate the light clamp; a missing mask reads 0). kLeaveLitEmitters only while the lights' motion
    // is injected (the repair then leaves those emitters to DLSS); otherwise the lights are repaired like the rest.
    ID3D11ShaderResourceView*& light = g_held.mask[0];
    const bool maskExpected = AfterMaskExpected(::dmask::g_masksOn.load(std::memory_order_relaxed),
                                                ::dmask::g_emOn.load(std::memory_order_relaxed));
    if (maskExpected)
      FindViewMasks(static_cast<const void*>(pl.in.colorR), pl.in.bx, pl.in.by, pl.in.w, pl.in.hh, &light, nullptr, nullptr);
    Params prm = AfterParams(pl, tu, jx, jy, sx, sy, maskExpected);
    LogFirstView(pl, h, prm, jx, jy, sx, sy);
    // The low-light gate ([DLSS] EdgeRepairLowLight): this view's meter reading, the scene level, the weight. Closed
    // (0): only the meter runs and DLSS's output stays as DLSS made it.
    // Without the meter (its shader or buffers not made) the gate cannot see the scene: the repair runs as without it
    // (logged once by the worker). With it, until the first reading (two evaluations) the gate counts as closed: a day
    // mission is stock from its first frame; a readback that never lands in time opens it (gate::kBlindReads).
    const bool meter = g_meterCs && EnsureMeter(g_held.dev, v);
    if (tu[::dkeys::kEdgeRepairLowLight] && !meter) g_gateNoMeter.store(g_meterCs ? 2 : 1, std::memory_order_relaxed);
    // The view's class when it is known (final audit B1: every Cheeky stand-in counted as focus, so the periphery-only
    // scene level was never used); a stand-in of unknown class still counts as focus.
    const bool focusView = GateFocusView(IsCheekyStandIn(h), pl.in.sz ? pl.in.sz->cls : 0);
    const int rd = meter ? ReadMeter(c, v, pl.vi, focusView, now.QuadPart) : 0;
    double gw = GateWeight(tu, rd, now.QuadPart, f.QuadPart);
    if (tu[::dkeys::kEdgeRepairLowLight] && meter && gw < 0.0) gw = 0.0;
    bool repair = !(gw >= 0.0 && gw <= 0.0);
    if (repair && v.parked && !Unpark(g_held.dev, h, pl)) repair = false;  // f7: the gate opened on a parked view
    if (gw >= 0.0) gate::Apply(gw, &prm.strength, &prm.lightRatio);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(c->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
      memcpy(m.pData, &prm, sizeof(prm));
      c->Unmap(g_cb, 0);
      DispatchAfter(c, g_held.dev, pl, light, histOk, EveryTile(prm), repair, meter);
      if (repair) {
        v.cur ^= 1;            // dz[cur] is this frame's depth (the ages in age[cur] only when the blend ran: ageValid)
        v.ageValid = histOk;   // a gap or a reset: the ages start over as old (255) next frame
        v.havePrev = true;
        v.closedN = 0;
        if (gw >= 0.0 && gw < 1.0) g_gateFading.fetch_add(1, std::memory_order_relaxed);
      } else {
        v.ageValid = false, v.havePrev = false;  // the ages start over when the gate opens again
        g_gateStock.fetch_add(1, std::memory_order_relaxed);
        // f7 VRAM: the gate closed this long: the repair's own textures go until it opens (exact: see Park).
        const uint32_t parkAfter = static_cast<uint32_t>(tu[::dkeys::kEdgeRepairParkAfter]);
        if (!v.parked && parkAfter && ++v.closedN >= parkAfter) Park(v, pl.vi, parkAfter);
      }
      v.lastQpc = now.QuadPart;
    }
  }
  ReleaseHeld();
}

// Injection, before DLSS's evaluation (render thread, under SEH): the view's MV copy with the emitters' motion, handed
// to DLSS in place of DCS's for this call. RestoreParams() puts DCS's parameters back right after NGX returns (DCS reuses
// its parameter block).
struct Saved {
  bool set = false;
  D3D11Res* mv = nullptr;
  uint32_t mx = 0, my = 0;
};
inline void Before(void* ctxv, const void* h, NgxParam* p, Saved* sv) {
  sv->set = false;
  const Tuning tu = g_tuning.Load();
  const int ratio = tu[::dkeys::kEdgeRepairInject];  // 0 off, else 110..2000
  // The injection runs without the repair ([DLSS] EdgeRepair): its own switch (g_injOn) and its own fault (g_injDead).
  if (!g_injOn.load(std::memory_order_relaxed) || g_injDead.load(std::memory_order_relaxed) || ratio <= 0 || !ctxv || !p) return;
  ID3D11DeviceContext* c = static_cast<ID3D11DeviceContext*>(ctxv);
  if (c->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return;
  EvalInputs in;
  if (!ReadInputs(h, p, in)) return;
  ReleaseHeld();
  ID3D11Device*& dev = g_held.dev;
  c->GetDevice(&dev);
  if (!dev) return;
  LARGE_INTEGER now, freq;
  now.QuadPart = NowQpc();
  QueryPerformanceFrequency(&freq);
  FreeIdleSlots(now.QuadPart, freq.QuadPart);  // (After does it too; with the repair off, only here)
  ViewState& v = g_v[SlotOf(h)];
  v.lastUse = now.QuadPart;
  // [DLSS] EdgeRepairLightMotion: lights and afterburner flames (the emitter mask, else the brightness test).
  const bool lights = ::dmask::g_lightOn.load(std::memory_order_relaxed);
  const uint32_t w = in.w, hh = in.hh;
  // [DLSS] EdgeRepairLightMask: the view's emitter, alpha-effect and cockpit-glass masks (fresh: this frame's; AddRef'd).
  ID3D11ShaderResourceView*& lightSrv = g_held.mask[0];
  ID3D11ShaderResourceView*& partSrv = g_held.mask[1];
  ID3D11ShaderResourceView*& glassSrv = g_held.mask[2];
  if (::dmask::g_masksOn.load(std::memory_order_relaxed)) {
    FindViewMasks(static_cast<const void*>(in.colorR), in.bx, in.by, w, hh, &lightSrv, &partSrv, &glassSrv);
    (lightSrv ? g_lmMatched : g_lmUnmatched).fetch_add(1, std::memory_order_relaxed);
  }
  // Lights off and no alpha-effect or glass mask for this view this frame: nothing to inject, DCS's vectors stay.
  if (!lights && !partSrv && !glassSrv) {
    ReleaseHeld();
    return;
  }
  const bool base = EnsureBase(dev);
  bool ok = base && ResolveViews(dev, v, in);
  static bool viewsLogged = false, copyLogged = false;  // (render thread; once each per session)
  if (!ok && !viewsLogged) {
    viewsLogged = true;
    Log("dlss repair: injection: DCS's textures cannot be read for this view (shaders %d; color fmt %d %ux%u srv %d, mv fmt "
        "%d %ux%u srv %d, depth fmt %d %ux%u srv %d, render %ux%u): DCS's vectors kept",
        base, v.color.desc.Format, v.color.desc.Width, v.color.desc.Height, in.colorSrv != nullptr, v.mv.desc.Format,
        v.mv.desc.Width, v.mv.desc.Height, in.mvSrv != nullptr, v.depth.desc.Format, v.depth.desc.Width, v.depth.desc.Height,
        in.depthSrv != nullptr, w, hh);
  }
  const DXGI_FORMAT mvFmt = v.mv.desc.Format;
  if (ok && (!v.inj || v.injW != w || v.injH != hh || v.injFmt != mvFmt)) {
    Rel(v.injUav), Rel(v.inj);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w, d.Height = hh, d.MipLevels = 1, d.ArraySize = 1, d.SampleDesc.Count = 1, d.Usage = D3D11_USAGE_DEFAULT;
    d.Format = mvFmt;
    d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &v.inj)) || FAILED(dev->CreateUnorderedAccessView(v.inj, nullptr, &v.injUav))) {
      Rel(v.injUav), Rel(v.inj);
      ok = false;
      if (!copyLogged) {
        copyLogged = true;
        Log("dlss repair: injection: its motion-vector copy (fmt %d %ux%u) could not be created: DCS's vectors kept", mvFmt, w, hh);
      }
    } else {
      v.injW = w, v.injH = hh, v.injFmt = mvFmt;
    }
  }
  if (ok) {
    Params prm{};
    prm.size[0] = static_cast<int32_t>(w), prm.size[1] = static_cast<int32_t>(hh);
    prm.mvBase[0] = static_cast<int32_t>(in.mx), prm.mvBase[1] = static_cast<int32_t>(in.my);
    prm.colorBase[0] = static_cast<int32_t>(in.bx), prm.colorBase[1] = static_cast<int32_t>(in.by);
    prm.depthBase[0] = static_cast<int32_t>(in.dx), prm.depthBase[1] = static_cast<int32_t>(in.dy);
    // kInjExactMask: the exact emitter mask of this view (else the brightness fallback); kInjNoLights without the
    // lights. The alpha-effect and glass masks (kInjAlphaFx, kInjGlass) come with their view's emitter mask
    // (FindViewMasks: the registry entry they hang off), whether or not the lights' motion is injected.
    prm.flags = InjectFlags(DepthNotInverted(in.sz), lightSrv != nullptr, lights, partSrv != nullptr, glassSrv != nullptr);
    prm.zRatio = static_cast<float>(tu[::dkeys::kEdgeRepairDepthRatio]) / 100.f;
    prm.injRatio = static_cast<float>(ratio) / 100.f;  // ratio > 0 here: 110..2000
    prm.reach = InjectReach(tu[::dkeys::kEdgeRepairInjectReach], w);
    if (partSrv) {  // the opacity (percent) from which an alpha effect takes its object's motion
      prm.partThr = static_cast<uint32_t>(std::clamp(::dmask::g_pmThr.load(std::memory_order_relaxed), 1, 100));
    }
    if (glassSrv) {  // the glass edge step (percent)
      prm.glassThr = static_cast<uint32_t>(std::clamp(::dmask::g_glThr.load(std::memory_order_relaxed), 1, 100));
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(c->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
      memcpy(m.pData, &prm, sizeof(prm));
      c->Unmap(g_cb, 0);
      CsState& st = g_held.st;
      Save(c, st);
      g_held.c = c, g_held.saved = true;
      ID3D11ShaderResourceView* s[6] = {in.colorSrv, in.depthSrv, in.mvSrv, lightSrv, (prm.flags & flag::kInjAlphaFx) ? partSrv : nullptr,
                                        (prm.flags & flag::kInjGlass) ? glassSrv : nullptr};
      ID3D11ShaderResourceView* none[6] = {};
      ID3D11UnorderedAccessView* noUav = nullptr;
      Timing* tm = BeginTiming(dev, c, false);
      c->CSSetShader(g_injCs, nullptr, 0);
      c->CSSetConstantBuffers(0, 1, &g_cb);
      c->CSSetUnorderedAccessViews(0, 1, &v.injUav, nullptr);
      c->CSSetShaderResources(0, 6, s);
      c->Dispatch((w + 7) / 8, (hh + 7) / 8, 1);
      c->CSSetShaderResources(0, 6, none);
      c->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
      MarkTiming(c, tm, kSegInject);
      EndTiming(c, tm);
      Restore(c, st);
      g_held.saved = false, g_held.st = CsState{};
      sv->set = true, sv->mv = in.mvR, sv->mx = in.mx, sv->my = in.my;
      p->Set("MotionVectors", reinterpret_cast<D3D11Res*>(static_cast<ID3D11Resource*>(v.inj)));
      p->Set("DLSS.Input.MV.Subrect.Base.X", 0u);
      p->Set("DLSS.Input.MV.Subrect.Base.Y", 0u);
      g_injected.fetch_add(1, std::memory_order_relaxed);
      if (lights) g_injLights.fetch_add(1, std::memory_order_relaxed);
    }
  }
  ReleaseHeld();
}
inline void RestoreParams(NgxParam* p, const Saved& sv) {
  if (!sv.set || !p) return;
  p->Set("MotionVectors", sv.mv);
  p->Set("DLSS.Input.MV.Subrect.Base.X", sv.mx);
  p->Set("DLSS.Input.MV.Subrect.Base.Y", sv.my);
}

}  // namespace drep
