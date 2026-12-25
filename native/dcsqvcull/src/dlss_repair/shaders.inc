// The flags and constants shared with the shaders; the age, tone, blend, meter and injection shaders
// Part of dlss_repair.h, included there in its place (inside its namespace); not a header of its own.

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
