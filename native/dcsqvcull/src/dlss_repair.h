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
// After() repairs DLSS's output once NGX returned. The two run apart (2026-12-01): the repair with EdgeRepair, the
// injection with any of EdgeRepairLightMotion (lights and flames; default: as EdgeRepair), EdgeRepairParticles and
// EdgeRepairGlass; a fault of one leaves the other running.
// Modes: EdgeRepair=1 replaces DLSS's output with the Catmull-Rom sample (flown 2026-11-30: removes the trail in the
// cockpit at dusk and behind the aircraft in a night F2 orbit; slight render-resolution steps on some edges); 3 clips
// it into the colour box (mean +- sigma) of the current frame's world texels around the pixel (TAA's variance clipping:
// keeps DLSS's antialiasing, but misses a trail whose colour lies inside a dark background's box); 2 paints the repaired
// pixels magenta (diagnosis). The app writes 1; 2 and 3 are set by hand in a developer ini.
#pragma once

namespace drep {

struct Sizes {
  const void* h = nullptr;
  uint32_t inW = 0, inH = 0, outW = 0, outH = 0;
  uint32_t flags = 0;  // DLSS's creation flags (8: depth inverted)
};
inline Sizes g_sizes[32];
inline std::atomic<int> g_sizeNext{0};
inline void RememberSizes(const void* h, uint32_t inW, uint32_t inH, uint32_t outW, uint32_t outH, uint32_t flags) {
  if (!h || !outW || !outH) return;
  for (Sizes& s : g_sizes)
    if (s.h == h) {
      s.inW = inW, s.inH = inH, s.outW = outW, s.outH = outH, s.flags = flags;
      return;
    }
  Sizes& s = g_sizes[g_sizeNext.fetch_add(1) & 31];
  s.inW = inW, s.inH = inH, s.outW = outW, s.outH = outH, s.flags = flags;
  s.h = h;
}
inline const Sizes* FindSizes(const void* h) {
  for (const Sizes& s : g_sizes)
    if (s.h == h) return &s;
  return nullptr;
}

// The constant buffer of every repair shader (drep::Params, 112 bytes; reach / partThr / glassThr: [DLSS]
// EdgeRepairInjectReach, EdgeRepairParticles, EdgeRepairGlass).
#define DREP_CBUF                                                                                              \
  "cbuffer P : register(b0) {\n"                                                                              \
  "  int2 gSize; int2 gMvBase; float2 gMvScale; uint gFlags; uint gFrames;\n"                                 \
  "  float2 gRatio; float2 gJitter; int2 gColorBase; int2 gOutBase; int2 gOutSize; float gStrength; uint gFlatFrames;\n" \
  "  int2 gDepthBase; float gZRatio; float gLightRatio;\n"                                                    \
  "  float gInjRatio; uint gReach; uint gPartThr; uint gGlassThr;\n"                                          \
  "};\n"
// Depth source: t0 / t1 hold this frame's / the previous frame's depth as reversed Z (bigger = nearer). A texel is in
// front of the reference when it is nearer by the ratio (an object, a strut, the aircraft in F2).
#define DREP_DEPTH_FRONT "#define FRONT(z, zref) ((z) > (zref) * gZRatio + 1e-7)\n"
// What the age pass and the blend share: the packed age texel (low byte: the age; high byte, flag 32: the emitter age,
// frames since this world texel was under a lit emitter-mask texel, carried with the world's motion like the age), the
// camera-cut limit (a view with more than this fraction of its texels uncovered at once was cut, not uncovered: DCS does
// not always set Reset on an F-key cut) and the emitter window (the light clamp acts only where an emitter was lit
// within this many frames: there DLSS's history holds the trail of a light that writes no motion).
#define DREP_SHARED                                                                                           \
  "#define AGE_OF(v) ((v) & 255u)\n"                                                                          \
  "#define EMITTER_AGE_OF(v) ((v) >> 8)\n"                                                                    \
  "#define CUT_LIMIT ((uint)gSize.x * (uint)gSize.y * 3u / 10u)\n"                                             \
  "#define EMITTER_WINDOW 32u\n"
// Pass 1 (render resolution, one thread a texel of the view): the age.
// C1 (review 2026-12-01): a texel counts as uncovered only when a nearer object is beside it now, close enough to have
// left it since the last frame (within its motion against this texel + 2 px): a wire, a mast or a distant aircraft that
// drops out of the jittered depth in some phases (nothing nearer beside it now) or moves with the world (a still head, a
// pure turn) uncovers nothing. C7: a previous position outside the view (the screen edge, Quad Views' focus border) has
// no history (no age, nothing uncovered); the count of uncovered texels (u1) tells the blend and the next frame a cut.
inline const char kAgeShader[] = DREP_CBUF DREP_DEPTH_FRONT DREP_SHARED R"(
Texture2D<float> gMask : register(t0);      // this frame's depth (reversed Z)
Texture2D<float> gPrevMask : register(t1);  // the previous frame's
Texture2D<uint> gAgePrev : register(t2);
Texture2D<float2> gMv : register(t3);
Texture2D<float> gLight : register(t4);     // flag 32: this frame's emitter mask, at the colour's origin
Buffer<uint> gCutPrev : register(t5);       // the previous frame's count of uncovered texels
RWTexture2D<uint> gAge : register(u0);
RWBuffer<uint> gCut : register(u1);         // this frame's count (cleared before the pass)
groupshared uint gsN;
bool In(int2 s) { return all(s >= int2(0, 0)) && all(s < gSize); }
// The probe radii (render px): dense near the texel, where a thin occluder's reach is checked to the pixel; sparse out
// to 64 px, where a big occluder (the aircraft in F2) leaves a wide strip.
static const int kRadii[12] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64};
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
  if (gi == 0) gsN = 0;
  GroupMemoryBarrierWithGroupSync();
  if (id.x < (uint)gSize.x && id.y < (uint)gSize.y) {
    int2 p = int2(id.xy);
    const float zc = gMask.Load(int3(p, 0));
    float2 mv = gMv.Load(int3(gMvBase + p, 0)) * gMvScale;
    float2 q = float2(p) + 0.5 + mv;
    int2 qi = int2(floor(q));
    const bool inPrev = In(qi);  // else: outside the previous view, no history
    // Something nearer stood where this was (exact: slopes).
    bool uncovered = inPrev && FRONT(gPrevMask.Load(int3(qi, 0)), zc);
    if (uncovered) {
      // The nearer object that left it must be beside it now: the nearest ring of probes holding a nearer texel within
      // its reach (its motion against this texel + 2 px, measured from the previous probe: the edge lies between) decides;
      // uncovered only where that object moves against the world (parallax). Nothing within reach: not uncovered.
      uncovered = false;
      const int2 dirs[8] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1)};
      bool decided = false;
      int rPrev = 0;
      [loop] for (int ri = 0; ri < 12 && !decided; ++ri) {
        const int r = kRadii[ri];
        [unroll] for (int k = 0; k < 8; ++k) {
          const int2 s = p + dirs[k] * r;
          if (!In(s) || !FRONT(gMask.Load(int3(s, 0)), zc)) continue;
          const float2 rel = mv - gMv.Load(int3(gMvBase + s, 0)) * gMvScale;  // its motion away from this texel
          const float par = length(rel), dl = k >= 4 ? 1.41421356 : 1.0;
          if (float(rPrev) * dl > par + 2.0) continue;  // too far to have left this texel
          // A moving object counts only if it moved off this texel toward the probe (within ~40 degrees): the jitter's
          // flicker on an edge along its motion (a strut's top moving sideways) uncovers nothing.
          if (par >= 0.5 && dot(float2(dirs[k]), rel) < 0.75 * dl * par) continue;
          decided = true;
          if (par >= 0.5) uncovered = true;
        }
        rPrev = r;
      }
    }
    // History: the previous frame's ages (flag 1), unless that frame was a cut (its ages start over as old).
    uint prev = 0xFFFFu;
    if ((gFlags & 1u) && inPrev && gCutPrev[0] <= CUT_LIMIT) prev = gAgePrev.Load(int3(qi, 0));
    const uint a = uncovered ? 0u : min(AGE_OF(prev) + 1u, 255u);
    const uint e = ((gFlags & 32u) && gLight.Load(int3(gColorBase + p, 0)) > 0.5) ? 0u : min(EMITTER_AGE_OF(prev) + 1u, 255u);
    gAge[p] = a | (e << 8);
    if (uncovered) InterlockedAdd(gsN, 1u);
  }
  GroupMemoryBarrierWithGroupSync();
  if (gi == 0 && gsN) InterlockedAdd(gCut[0], gsN);
}
)";

// Pass 2 (output resolution, one thread an output pixel of the view): the blend.
// C5 (review 2026-12-01): every lookup of the render texels (the ages, the ring, the emitter mask) is made at the
// output pixel's jittered input position, as the Catmull-Rom sample; the weight is the ages' weights interpolated
// bilinearly between the render texels (no render-resolution steps at the window's ends). C7: a cut (the age pass's
// count) repairs nothing; the light clamp acts only where an emitter was lit lately (flag 32: the emitter age).
inline const char kBlendShader[] = DREP_CBUF DREP_DEPTH_FRONT DREP_SHARED R"(
Texture2D<float4> gOld : register(t0);
Texture2D<float4> gColor : register(t1);
Texture2D<uint> gAge : register(t2);
Texture2D<float> gMask : register(t3);  // this frame's depth (reversed Z)
Texture2D<float> gLight : register(t4);  // flag 32: the exact emitter mask (emitters are left to DLSS and its injected motion)
Buffer<uint> gCut : register(t5);        // the age pass's count of uncovered texels (this frame)
RWTexture2D<float4> gOut : register(u0);
float CR(float x) {  // Catmull-Rom weight
  x = abs(x);
  return x < 1.0 ? (1.5 * x - 2.5) * x * x + 1.0 : (x < 2.0 ? ((-0.5 * x + 2.5) * x - 4.0) * x + 2.0 : 0.0);
}
float LumaAt(int2 s) {
  return dot(gColor.Load(int3(gColorBase + clamp(s, int2(0, 0), gSize - 1), 0)).rgb, float3(0.2126, 0.7152, 0.0722));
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
  const float2 s = p - gJitter - 0.5;  // texel-centre space of the jittered input (its depth and the ages share it)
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
  // An emitter (plume, light): left to DLSS and its injected motion. The mask covers the whole sprite of an additive
  // draw, so only its lit texels count (brighter than the ring around them, as the injection decides).
  if ((gFlags & 32u) && gLight.Load(int3(gColorBase + c0, 0)) > 0.5) {
    const int2 d8[8] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1)};
    float ring = 0.0;
    [unroll] for (int k = 0; k < 8; ++k) ring += LumaAt(c0 + d8[k] * 3);
    if (LumaAt(c0) > 1.5 * ring * 0.125 + 1e-4) return false;
  }
  const float zref = gMask.Load(int3(young, 0));
#define FG(t) FRONT(gMask.Load(int3(t, 0)), zref)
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
    if (gFlags & 4u) {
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
      float3 d = old.rgb - m1;
      float3 ext = max(hi - m1, 1e-5);
      float3 rr = abs(d) / ext;
      float k = max(rr.x, max(rr.y, rr.z));
      cur = k > 1.0 ? m1 + d / k : old.rgb;  // clip toward the mean (AABB clip)
    }
  }
  if (gFlags & 2u) cur = float3(1.0, 0.0, 1.0);  // paint (diagnosis): magenta where mode 1 acts, at its weight
  res = lerp(old.rgb, cur, w);
  return true;
}

float Luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (id.x >= (uint)gOutSize.x || id.y >= (uint)gOutSize.y) return;
  float2 p = (float2(id.xy) + 0.5) * gRatio;  // render pixels, continuous
  float4 old = gOld.Load(int3(id.xy, 0));
  bool changed = false;
  const float2 s = p - gJitter - 0.5;
  const int2 b = int2(floor(s));
  // Light trails ([DLSS] EdgeRepairLights): a light that writes no motion of its own (formation lights, afterburner,
  // tracers) has its history moved with the background, and its past positions stay as dots. An output pixel brighter
  // than gLightRatio times the brightest input texel around its unjittered position (4x4, this frame) has no light
  // behind it now: it is brought down to that. The light where it is now is in this frame's input and stays.
  // With the emitter mask (flag 32) only where an emitter was lit within EMITTER_WINDOW frames (the youngest emitter age
  // of the 2x2 texels around the position): elsewhere DLSS's own stabilisation (sun glints, specular) is kept.
  bool lightNear = true;
  if (gFlags & 32u) {
    uint e = 255u;
    [unroll] for (int k = 0; k < 4; ++k)
      e = min(e, EMITTER_AGE_OF(gAge.Load(int3(clamp(b + int2(k & 1, k >> 1), int2(0, 0), gSize - 1), 0))));
    lightNear = e < EMITTER_WINDOW;
  }
  if (gLightRatio > 0.0 && lightNear) {
    float lo = Luma(old.rgb);
    if (lo > 1e-4) {
      float m = 0.0;
      [unroll] for (int j = -1; j <= 2; ++j)
        [unroll] for (int i = -1; i <= 2; ++i)
          m = max(m, Luma(gColor.Load(int3(gColorBase + clamp(b + int2(i, j), int2(0, 0), gSize - 1), 0)).rgb));
      float cap = m * gLightRatio + 1e-4;
      if (lo > cap) {
        old.rgb *= cap / lo;
        changed = true;
        if (gFlags & 2u) old.rgb = float3(0.0, 1.0, 0.0);  // painted (diagnosis): green
      }
    }
  }
  float3 res;
  if (Repair(p, old, gCut[0] > CUT_LIMIT, res)) {
    old.rgb = res;
    changed = true;
  }
  if (changed) gOut[gOutBase + int2(id.xy)] = old;
}
)";

// Depth source: DLSS's Depth input (its subrect) into the view's own R32_FLOAT, as reversed Z (flag 8: DLSS's depth is
// not inverted, so 1 - z).
inline const char kDepthShader[] = DREP_CBUF R"(
Texture2D<float> gDepth : register(t0);
RWTexture2D<float> gOut : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (id.x >= (uint)gSize.x || id.y >= (uint)gSize.y) return;
  float z = gDepth.Load(int3(gDepthBase + int2(id.xy), 0));
  gOut[int2(id.xy)] = (gFlags & 8u) ? 1.0 - z : z;
}
)";

// Injection (before DLSS, [DLSS] EdgeRepairInject): emitters that write no motion and no depth of their own (formation,
// navigation and strobe lights, afterburner flames) take the motion of the object they sit on. A render texel much
// brighter than the ring around it (radius 3, gInjRatio times its mean) whose depth is not nearer than its surroundings
// gets the motion vector of the nearest texel within 8 render pixels that is nearer by gZRatio (the aircraft): DLSS then
// carries the light's history with the aircraft instead of leaving it on the background. Everything else: DCS's vector.
// Output: the view's own copy of the MV texture (origin 0), handed to DLSS for this evaluation.
// Flag 256 ([DLSS] EdgeRepairLightMotion off): no light is an emitter (neither the emitter mask nor the brightness test);
// only the alpha effects (flag 64) and the cockpit glass's edges (flag 128) take their object's motion.
// Which neighbour (2026-12-01, review C2-C4):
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
inline const char kInjectShader[] = DREP_CBUF R"(
Texture2D<float4> gColor : register(t0);
Texture2D<float> gDepth : register(t1);
Texture2D<float2> gMv : register(t2);
Texture2D<float2> gLight : register(t3);  // flag 32: the exact emitter mask (.x coverage, .y the emitter's own depth), at the colour's origin
Texture2D<float2> gPart : register(t4);   // flag 64: transmittance (1 = none) through DCS's alpha effects, .x attached, .y unknown kind
RWTexture2D<float2> gOut : register(u0);
// An alpha effect at least gPartThr percent opaque (wing vapour, smoke, contrail): no motion of its own in DCS's vectors.
float2 PartT(int2 s) { return gPart.Load(int3(gColorBase + clamp(s, int2(0, 0), gSize - 1), 0)); }
bool Part(int2 s) { return (gFlags & 64u) && 1.0 - PartT(s).x >= gPartThr * 0.01; }   // attached to an aircraft
bool PartU(int2 s) { return (gFlags & 64u) && 1.0 - PartT(s).y >= gPartThr * 0.01; }  // of an unknown kind
float2 LM(int2 s) { return gLight.Load(int3(gColorBase + clamp(s, int2(0, 0), gSize - 1), 0)); }
Texture2D<float> gGlass : register(t5);  // flag 128: transmittance through the cockpit's glass (1 = none), same origin
float G(int2 s) { return gGlass.Load(int3(gColorBase + clamp(s, int2(0, 0), gSize - 1), 0)); }
// An edge of the cockpit glass (its tint steps by gGlassThr percent within 2 render px): it moves with the cockpit.
bool GlassEdge(int2 s) {
  if (!(gFlags & 128u)) return false;
  const float t = G(s), th = gGlassThr * 0.01;
  const int2 d4[4] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1)};
  [unroll] for (int k = 0; k < 4; ++k)
    [unroll] for (int r = 1; r <= 2; ++r)
      if (abs(G(s + d4[k] * r) - t) >= th) return true;
  return false;
}
bool OnGlass(int2 s) { return (gFlags & 128u) && G(s) < 0.98; }
bool OnMask(int2 s) { return (!(gFlags & 256u) && LM(s).x >= 0.5) || Part(s) || OnGlass(s); }
float Z(int2 s) {
  float z = gDepth.Load(int3(gDepthBase + clamp(s, int2(0, 0), gSize - 1), 0));
  return (gFlags & 8u) ? 1.0 - z : z;
}
float L(int2 s) { return dot(gColor.Load(int3(gColorBase + clamp(s, int2(0, 0), gSize - 1), 0)).rgb, float3(0.2126, 0.7152, 0.0722)); }
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  if (id.x >= (uint)gSize.x || id.y >= (uint)gSize.y) return;
  int2 p = int2(id.xy);
  float2 mv = gMv.Load(int3(gMvBase + p, 0));
  const int2 dirs[8] = {int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1), int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1)};
  float ring = 0.0;
  const float lc = L(p);
  uint bright = 0;  // ring samples as bright as half this texel: a light is a point or a strip (at most 2), the sky
  [unroll] for (int k = 0; k < 8; ++k) {  // behind a frame or wing vapour is an area (more): those keep DCS's vector
    const float l = L(p + dirs[k] * 3);
    ring += l;
    if (l > 0.5 * lc) ++bright;
  }
  ring *= 0.125;
  const bool lights = !(gFlags & 256u);
  bool lightEm = false, partEm = false, unknownEm = false, glassEm = false;
  float ze = 0.0;  // the emitter's own depth as reversed Z (0: none known, the first nearer texel is taken)
  if (gFlags & 32u) {
    const float2 lm = LM(p);
    lightEm = lights && lm.x > 0.5 && lc > 1.5 * ring + 1e-4;
    partEm = Part(p);
    unknownEm = PartU(p);
    glassEm = GlassEdge(p);
    if (lightEm && lm.y > 0.0) ze = (gFlags & 8u) ? 1.0 - lm.y : lm.y;
  } else {
    lightEm = lights && lc > gInjRatio * ring + 1e-4 && (!(gFlags & 16u) || bright <= 2u);
  }
  if (lightEm || partEm || unknownEm || glassEm) {
    const float zc = Z(p);
    // Up to 8 render px in any direction; with the exact mask, further (up to gReach) along a direction only while the
    // samples stay on the emitter (an afterburner plume carries its aircraft's motion to its tip; a flare that left
    // the aircraft does not touch it). An alpha effect of an unknown kind alone: 8 render px.
    const bool longReach = (gFlags & 32u) && (lightEm || partEm || glassEm);
    const int reach = longReach ? (int)gReach : min((int)gReach, 8);
    const bool glassOnly = glassEm && !lightEm && !partEm && !unknownEm;  // a glass edge: cockpit texels only
    const bool pick = ze > 0.0;  // the nearer texel closest to the emitter's depth (within a factor 4: log2 <= 2)
    bool alive[8] = {true, true, true, true, true, true, true, true};
    bool found = false;
    float best = 2.0;  // |log2(z / ze)| of the best so far
    float2 mvFound = mv;
    [loop] for (int r = 1; r <= reach && !(found && (!pick || best < 0.15)); r *= 2)
      [unroll] for (int k2 = 0; k2 < 8; ++k2) {
        if (!alive[k2] || (found && !pick)) continue;
        int2 s = clamp(p + dirs[k2] * r, int2(0, 0), gSize - 1);
        const float zs = Z(s);
        if (zs > zc * gZRatio + 1e-7) {
          if (glassOnly && OnGlass(s)) continue;  // the world seen through the glass
          if (pick) {
            const float d = abs(log2(max(zs, 1e-30) / ze));
            if (d <= best) { best = d; mvFound = gMv.Load(int3(gMvBase + s, 0)); found = true; }
          } else {
            mvFound = gMv.Load(int3(gMvBase + s, 0));
            found = true;
          }
        } else if (r >= 8 && !OnMask(s)) alive[k2] = false;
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
  float injRatio;    // [DLSS] EdgeRepairInject / 100 (0: off)
  uint32_t reach, partThr, glassThr;  // [DLSS] EdgeRepairInjectReach, EdgeRepairParticles, EdgeRepairGlass
};
static_assert(sizeof(Params) == 112, "drep::Params layout");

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
  // This frame's and the previous frame's depth as reversed Z (R32_FLOAT), indexed like age.
  ID3D11Texture2D* dz[2] = {};
  ID3D11ShaderResourceView* dzSrv[2] = {};
  ID3D11UnorderedAccessView* dzUav[2] = {};
  // The age pass's count of uncovered texels (one R32_UINT each, indexed like age): the camera-cut guard.
  ID3D11Buffer* cut[2] = {};
  ID3D11ShaderResourceView* cutSrv[2] = {};
  ID3D11UnorderedAccessView* cutUav[2] = {};
  uint32_t w = 0, h = 0;
  int cur = 0;
  int64_t lastQpc = 0;   // the last repaired evaluation (history gap test)
  bool havePrev = false;
  bool ageValid = false;  // age[cur] holds the last frame's ages
  // Injection: the feature's own MV copy (DCS's MV format), handed to DLSS.
  ID3D11Texture2D* inj = nullptr;
  ID3D11UnorderedAccessView* injUav = nullptr;
  uint32_t injW = 0, injH = 0;
  DXGI_FORMAT injFmt = DXGI_FORMAT_UNKNOWN;
  // The copy of DLSS's output the blend reads (per feature: the focus and periphery outputs differ in size).
  ID3D11Texture2D* old = nullptr;
  ID3D11ShaderResourceView* oldSrv = nullptr;
  uint32_t oldW = 0, oldH = 0;
  DXGI_FORMAT oldFmt = DXGI_FORMAT_UNKNOWN;
  // Views of DCS's textures for this feature (Before and After share them).
  ViewCache color, mv, depth, out;
  const void* handle = nullptr;
  uint64_t used = 0;
  int64_t lastUse = 0;  // QPC of its last evaluation: a slot idle for 2 s gives its textures back
};

// Config (worker), counters (any thread). g_on: the repair pass (After, [DLSS] EdgeRepair) runs; g_injOn: the injection
// pass (Before: [DLSS] EdgeRepairLightMotion, EdgeRepairParticles, EdgeRepairGlass) runs. Each without the other.
inline std::atomic<bool> g_on{false};
inline std::atomic<bool> g_injOn{false};
inline std::atomic<int> g_mode{0}, g_frames{6}, g_strength{100};
inline std::atomic<int> g_zRatio{150};      // [DLSS] EdgeRepairDepthRatio (percent: in front = nearer by this factor)
inline std::atomic<int> g_injRatio{300};    // [DLSS] EdgeRepairInject (percent, 0 off): emitters take their object's motion
inline std::atomic<uint64_t> g_injected{0};
inline std::atomic<int> g_injReach{64};     // [DLSS] EdgeRepairInjectReach: render px along the emitter mask to its object
inline std::atomic<uint64_t> g_lmMatched{0}, g_lmUnmatched{0};  // evaluations with / without this frame's emitter mask
inline std::atomic<int> g_flatFrames{24};   // [DLSS] EdgeRepairFlatFrames (0 off): the long window on flat backgrounds
inline std::atomic<int> g_lightRatio{200};  // [DLSS] EdgeRepairLights (percent; 0 off): light trails, see the blend shader
inline std::atomic<uint64_t> g_applied{0}, g_skipped{0};
inline std::atomic<bool> g_dead{false};
// A fault in Before(), or the shaders both passes share could not be made: the injection off for the session (the
// worker's tick no longer turns it back on). A fault of the repair pass (g_dead) leaves the injection running.
inline std::atomic<bool> g_injDead{false};
inline std::atomic<const char*> g_injWhy{"a fault in the injection pass"};  // set before g_injDead (logged once)
// QPC of the last DLSS evaluation seen by the evaluate hook (render thread; 0 = none yet): the worker's tick draws the
// masks only while DCS evaluates DLSS (dlss_views.h Tick).
inline std::atomic<int64_t> g_lastEvalQpc{0};
// The worker turned the repair or the injection off: the next evaluation (render thread) releases what neither uses
// (ReleaseUnused).
inline std::atomic<bool> g_releasePending{false};
// Shaders: compiled by the worker (no device), created on the render thread.
inline std::vector<uint8_t> g_ageBlob, g_blendBlob, g_depthBlob, g_injBlob;
inline std::atomic<bool> g_blobs{false};
inline char g_why[192] = {};  // the first reason it stopped (logged once); written before g_dead is set, read after

// The passes' constant-buffer flags, pure (the tests check them without a GPU). After: this view's emitter mask is looked
// up (and flag 32 set) only while the lights' motion is injected (the repair then leaves those emitters to DLSS).
inline bool AfterWantsLightMask(bool lightOn, bool injOn, bool injDead) { return lightOn && injOn && !injDead; }
inline uint32_t AfterFlags(bool ageValid, int mode, bool haveLight, bool depthNotInverted) {
  return (ageValid ? 1u : 0u) | (mode == 2 ? 2u : 0u) | (mode == 3 ? 4u : 0u) | (haveLight ? 32u : 0u) |  // 1 replace, 3 clip, 2 paint
         (depthNotInverted ? 8u : 0u);  // depth not inverted: the copy turns it into reversed Z
}
// Before: 32 the exact emitter mask (else 16, the compact brightness test), 256 no light is an emitter (the alpha
// effects and the glass only), 64 the alpha-effect mask, 128 the cockpit-glass mask.
inline uint32_t InjectFlags(bool depthNotInverted, bool haveLight, bool lights, bool havePart, bool haveGlass) {
  return (depthNotInverted ? 8u : 0u) | (haveLight ? 32u : 16u) | (lights ? 0u : 256u) | (havePart ? 64u : 0u) |
         (haveGlass ? 128u : 0u);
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
inline ID3D11ComputeShader* g_blendCs = nullptr;
inline ID3D11ComputeShader* g_depthCs = nullptr;
inline ID3D11ComputeShader* g_injCs = nullptr;
inline ID3D11Buffer* g_cb = nullptr;
inline ViewState g_v[8];  // the DLSS features (by handle; four with Quad Views, two in stereo)
inline uint64_t g_useClock = 0;
inline bool g_firstLogged = false;  // the 'first view' line
inline bool g_badLogged = false;    // the 'not usable' line
// GPU time of the repair passes (D3D11 timestamps, a ring of 8, read back without waiting): microseconds summed and the
// count, for the worker's 30 s line.
struct Timing {
  ID3D11Query* dj = nullptr;
  ID3D11Query* t0 = nullptr;
  ID3D11Query* t1 = nullptr;
  bool pending = false;
};
inline Timing g_t[8];
inline int g_tNext = 0;
inline std::atomic<uint64_t> g_gpuUs{0}, g_gpuN{0};
inline void PollTiming(ID3D11DeviceContext* c) {
  for (Timing& t : g_t) {
    if (!t.pending) continue;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    UINT64 a = 0, z = 0;
    if (c->GetData(t.dj, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
    if (c->GetData(t.t0, &a, sizeof(a), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        c->GetData(t.t1, &z, sizeof(z), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
      continue;
    t.pending = false;
    if (!dj.Disjoint && dj.Frequency && z > a) {
      g_gpuUs.fetch_add((z - a) * 1000000ull / dj.Frequency, std::memory_order_relaxed);
      g_gpuN.fetch_add(1, std::memory_order_relaxed);
    }
  }
}
inline Timing* BeginTiming(ID3D11Device* dev, ID3D11DeviceContext* c) {
  PollTiming(c);
  Timing& t = g_t[g_tNext];
  if (t.pending) return nullptr;  // still in flight: this one is not timed
  if (!t.dj) {
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    D3D11_QUERY_DESC qt{D3D11_QUERY_TIMESTAMP, 0};
    if (FAILED(dev->CreateQuery(&qd, &t.dj)) || FAILED(dev->CreateQuery(&qt, &t.t0)) || FAILED(dev->CreateQuery(&qt, &t.t1))) {
      Rel(t.dj), Rel(t.t0), Rel(t.t1);
      return nullptr;
    }
  }
  g_tNext = (g_tNext + 1) & 7;
  c->Begin(t.dj);
  c->End(t.t0);
  return &t;
}
inline void EndTiming(ID3D11DeviceContext* c, Timing* t) {
  if (!t) return;
  c->End(t->t1);
  c->End(t->dj);
  t->pending = true;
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
  auto one = [&](const char* src, size_t len, const char* name, std::vector<uint8_t>& out, const char* target = "cs_5_0") {
    ID3DBlob* code = nullptr;
    ID3DBlob* err = nullptr;
    const HRESULT hr = compile(src, len, name, nullptr, nullptr, "main", target, 1u << 15 /*OPTIMIZATION_LEVEL3*/, 0,
                               &code, &err);
    bool ok = SUCCEEDED(hr) && code;
    if (ok) {
      const uint8_t* b = static_cast<const uint8_t*>(code->GetBufferPointer());
      out.assign(b, b + code->GetBufferSize());
    } else if (!g_why[0]) {
      const std::string why = std::string("shader ") + name + ": " +
                              (err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize()) : "compile failed");
      strncpy_s(g_why, why.c_str(), _TRUNCATE);
    }
    if (code) code->Release();
    if (err) err->Release();
    return ok;
  };
  if (!one(kAgeShader, sizeof(kAgeShader) - 1, "dlss_repair_age", g_ageBlob) ||
      !one(kBlendShader, sizeof(kBlendShader) - 1, "dlss_repair_blend", g_blendBlob) ||
      !one(kDepthShader, sizeof(kDepthShader) - 1, "dlss_repair_depth", g_depthBlob) ||
      !one(kInjectShader, sizeof(kInjectShader) - 1, "dlss_repair_inject", g_injBlob))
    return false;
  // The emitter mask's replay pixel shader (fixation_depth.h creates it at its first replay): before g_blobs, so the
  // masks (which need g_blobs) never run without it.
  if (!::dmask::g_lmPsReady.load()) {
    if (!one(::dmask::kLmPsSrc, sizeof(::dmask::kLmPsSrc) - 1, "dlss_mask_emitter_ps", ::dmask::g_lmPsBlob, "ps_5_0"))
      return false;
    ::dmask::g_lmPsReady.store(true, std::memory_order_release);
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

inline bool EnsureBase(ID3D11Device* dev) {
  if (g_dev == dev && g_ageCs && g_blendCs && g_depthCs && g_injCs && g_cb) return true;
  if (!g_blobs.load()) return false;
  Rel(g_ageCs), Rel(g_blendCs), Rel(g_depthCs), Rel(g_injCs), Rel(g_cb);
  g_dev = dev;
  if (FAILED(dev->CreateComputeShader(g_ageBlob.data(), g_ageBlob.size(), nullptr, &g_ageCs)) ||
      FAILED(dev->CreateComputeShader(g_blendBlob.data(), g_blendBlob.size(), nullptr, &g_blendCs)) ||
      FAILED(dev->CreateComputeShader(g_depthBlob.data(), g_depthBlob.size(), nullptr, &g_depthCs)) ||
      FAILED(dev->CreateComputeShader(g_injBlob.data(), g_injBlob.size(), nullptr, &g_injCs))) {
    StopAll("compute shader creation failed");
    return false;
  }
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

inline void FreeView(ViewState& v) {
  for (int k = 0; k < 2; ++k) Rel(v.ageUav[k]), Rel(v.ageSrv[k]), Rel(v.age[k]);
  for (int k = 0; k < 2; ++k) Rel(v.dzUav[k]), Rel(v.dzSrv[k]), Rel(v.dz[k]);
  for (int k = 0; k < 2; ++k) Rel(v.cutUav[k]), Rel(v.cutSrv[k]), Rel(v.cut[k]);
  Rel(v.injUav), Rel(v.inj);
  Rel(v.oldSrv), Rel(v.old);
  FreeCache(v.color), FreeCache(v.mv), FreeCache(v.depth), FreeCache(v.out);
  v.injW = v.injH = v.oldW = v.oldH = 0;
  v.injFmt = v.oldFmt = DXGI_FORMAT_UNKNOWN;
  v.w = v.h = 0;
  v.havePrev = false;
  v.ageValid = false;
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
  Rel(g_ageCs), Rel(g_blendCs), Rel(g_depthCs), Rel(g_injCs), Rel(g_cb);
  for (Timing& tm : g_t) Rel(tm.dj), Rel(tm.t0), Rel(tm.t1), tm.pending = false;
  g_dev = nullptr;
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
      Rel(v.oldSrv), Rel(v.old);
      FreeCache(v.out);
      v.w = v.h = v.oldW = v.oldH = 0;
      v.oldFmt = DXGI_FORMAT_UNKNOWN;
      v.havePrev = false;
      v.ageValid = false;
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
inline void FreeIdleSlots(int64_t now, int64_t freq) {
  static int64_t lastCheck = 0;
  if (now - lastCheck < freq) return;
  lastCheck = now;
  for (ViewState& v : g_v)
    if (v.handle && v.lastUse && now - v.lastUse > 2 * freq) {
      FreeView(v);
      v.handle = nullptr;
      v.used = 0;
      v.lastUse = 0;
    }
}

// The fresh masks of the view DLSS evaluates (fixation_depth.h): by its colour target; two views sharing one target,
// the nearest viewport origin. AddRef'd under the masks' shared lock (the caller releases them after its dispatch).
inline void FindLightMask(const void* color, uint32_t bx, uint32_t by, uint32_t w, uint32_t hh, ID3D11ShaderResourceView** light,
                          ID3D11ShaderResourceView** part, ID3D11ShaderResourceView** glass) {
  *light = nullptr;
  if (part) *part = nullptr;
  if (glass) *glass = nullptr;
  if (!::dmask::g_lmOn.load(std::memory_order_relaxed)) return;
  LARGE_INTEGER q, f;
  QueryPerformanceCounter(&q);
  QueryPerformanceFrequency(&f);
  AcquireSRWLockShared(&::dmask::g_lmLock);
  const ::dmask::LightMask* best = nullptr;
  int64_t bestD = INT64_MAX;
  const uint64_t frame = ::dmask::g_frame.load(std::memory_order_relaxed);
  for (const ::dmask::LightMask& lm : ::dmask::g_lm) {
    // This frame's mask (by fixation depth's frame number; the 100 ms age only guards a frame counter that stopped).
    if (!lm.srv || lm.color != color || !::dmask::MaskFresh(lm.frame, frame, lm.qpc, q.QuadPart, f.QuadPart) ||
        lm.w < bx + w || lm.h < by + hh)
      continue;
    const int64_t dx = static_cast<int64_t>(bx) - lm.vx, dy = static_cast<int64_t>(by) - lm.vy;
    const int64_t d = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
    if (d < bestD) bestD = d, best = &lm;
  }
  if (!best) {
    ReleaseSRWLockShared(&::dmask::g_lmLock);
    return;
  }
  *light = static_cast<ID3D11ShaderResourceView*>(best->srv);
  (*light)->AddRef();
  if (part && best->psrv && ::dmask::g_pmThr.load(std::memory_order_relaxed) > 0) {
    *part = static_cast<ID3D11ShaderResourceView*>(best->psrv);
    (*part)->AddRef();
  }
  if (glass && best->gsrv && ::dmask::g_glThr.load(std::memory_order_relaxed) > 0) {
    *glass = static_cast<ID3D11ShaderResourceView*>(best->gsrv);
    (*glass)->AddRef();
  }
  ReleaseSRWLockShared(&::dmask::g_lmLock);
}

// The feature's textures: the ages (R16_UINT: the age and the emitter age, DREP_SHARED), the two depth copies, at its
// render size, and the two cut counters.
inline bool EnsureView(ID3D11Device* dev, ViewState& v, uint32_t w, uint32_t h) {
  if (v.w == w && v.h == h && v.age[0] && v.dz[0] && v.cut[0]) return true;
  for (int k = 0; k < 2; ++k) Rel(v.ageUav[k]), Rel(v.ageSrv[k]), Rel(v.age[k]), Rel(v.dzUav[k]), Rel(v.dzSrv[k]), Rel(v.dz[k]);
  for (int k = 0; k < 2; ++k) Rel(v.cutUav[k]), Rel(v.cutSrv[k]), Rel(v.cut[k]);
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
    d.Format = DXGI_FORMAT_R32_FLOAT;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &v.dz[k])) || FAILED(dev->CreateShaderResourceView(v.dz[k], nullptr, &v.dzSrv[k])) ||
        FAILED(dev->CreateUnorderedAccessView(v.dz[k], nullptr, &v.dzUav[k])))
      return false;
  }
  v.w = w, v.h = h;
  return true;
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
  return lru;
}

struct CsState {
  UINT cbFirst = 0, cbNum = 0;  // CS b0's constant range (cbRange: bound with a range)
  bool cbRange = false;
  ID3D11ComputeShader* cs = nullptr;
  ID3D11ClassInstance* inst[256] = {};
  UINT nInst = 256;
  ID3D11Buffer* cb = nullptr;
  ID3D11ShaderResourceView* srv[8] = {};
  ID3D11UnorderedAccessView* uav[2] = {};  // u0, u1 (the age pass binds both)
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
  c->CSGetShaderResources(0, 8, s.srv);
  c->CSGetUnorderedAccessViews(0, 2, s.uav);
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
  c->CSSetShaderResources(0, 8, s.srv);
  UINT keep[2] = {static_cast<UINT>(-1), static_cast<UINT>(-1)};
  c->CSSetUnorderedAccessViews(0, 2, s.uav, keep);
  Rel(s.cs), Rel(s.cb), Rel(s.uav[0]), Rel(s.uav[1]);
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

// After a successful DLSS evaluation (render thread). Plain pointers and COM only (the caller wraps it in SEH).
inline void After(void* ctxv, const void* h, const NgxParam* p) {
  ReleaseHeld();
  if (!g_on.load(std::memory_order_relaxed) || g_dead.load(std::memory_order_relaxed) || !ctxv || !p) return;
  ID3D11DeviceContext* c = static_cast<ID3D11DeviceContext*>(ctxv);
  if (c->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return;
  LARGE_INTEGER now, f;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&f);
  FreeIdleSlots(now.QuadPart, f.QuadPart);
  EvalInputs in;
  D3D11Res* outR = nullptr;
  uint32_t ox = 0, oy = 0;
  p->Get("Output", &outR);
  p->Get("DLSS.Output.Subrect.Base.X", &ox);
  p->Get("DLSS.Output.Subrect.Base.Y", &oy);
  const bool have = ReadInputs(h, p, in);
  uint32_t outW = in.sz ? in.sz->outW : 0, outH = in.sz ? in.sz->outH : 0;
  if (!outW || !outH) {
    p->Get("OutWidth", &outW);
    p->Get("OutHeight", &outH);
  }
  if (!have || !outR || !outW || !outH) {
    g_skipped.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  ID3D11Device*& dev = g_held.dev;
  c->GetDevice(&dev);
  if (!dev) return;
  const int vi = SlotOf(h);
  ViewState& v = g_v[vi];
  v.lastUse = now.QuadPart;
  const uint32_t w = in.w, hh = in.hh;
  bool ok = EnsureBase(dev) && EnsureView(dev, v, w, hh) && ResolveViews(dev, v, in);
  ID3D11UnorderedAccessView* outUav = ok ? CachedUav(dev, v.out, reinterpret_cast<ID3D11Resource*>(outR)) : nullptr;
  const D3D11_TEXTURE2D_DESC& od = v.out.desc;
  ok = ok && outUav && ox + outW <= od.Width && oy + outH <= od.Height;
  if (!ok && !g_badLogged) {
    g_badLogged = true;
    Log("dlss repair: view %d not usable: color fmt %d %ux%u (srv %d), mv fmt %d %ux%u (srv %d), depth fmt %d %ux%u (srv %d), "
        "output fmt %d %ux%u bind 0x%x (uav %d), out %ux%u at %u,%u, render %ux%u at %u,%u",
        vi, v.color.desc.Format, v.color.desc.Width, v.color.desc.Height, in.colorSrv != nullptr, v.mv.desc.Format,
        v.mv.desc.Width, v.mv.desc.Height, in.mvSrv != nullptr, v.depth.desc.Format, v.depth.desc.Width, v.depth.desc.Height,
        in.depthSrv != nullptr, od.Format, od.Width, od.Height, od.BindFlags, outUav != nullptr, outW, outH, ox, oy, w, hh, in.bx, in.by);
  }
  if (ok && (!v.old || v.oldW != outW || v.oldH != outH || v.oldFmt != od.Format)) {
    Rel(v.oldSrv), Rel(v.old);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = outW, d.Height = outH, d.MipLevels = 1, d.ArraySize = 1, d.SampleDesc.Count = 1, d.Usage = D3D11_USAGE_DEFAULT;
    d.Format = od.Format;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &v.old)) || FAILED(dev->CreateShaderResourceView(v.old, nullptr, &v.oldSrv))) {
      Rel(v.oldSrv), Rel(v.old);
      ok = false;
    } else {
      v.oldW = outW, v.oldH = outH, v.oldFmt = od.Format;
    }
  }
  if (ok) {
    int reset = 0;
    p->Get("Reset", &reset);
    const bool histOk = v.havePrev && !reset && now.QuadPart - v.lastQpc < f.QuadPart / 10;
    float jx = 0.f, jy = 0.f, sx = 1.f, sy = 1.f;
    p->Get("Jitter.Offset.X", &jx);
    p->Get("Jitter.Offset.Y", &jy);
    p->Get("MV.Scale.X", &sx);
    p->Get("MV.Scale.Y", &sy);
    // This view's emitter mask, as Before finds it (AddRef'd): only while the lights' motion is injected (flag 32: the
    // repair leaves those emitters to DLSS); without it the lights are repaired like everything else.
    ID3D11ShaderResourceView*& light = g_held.mask[0];
    if (AfterWantsLightMask(::dmask::g_lightOn.load(std::memory_order_relaxed), g_injOn.load(std::memory_order_relaxed),
                            g_injDead.load(std::memory_order_relaxed)))
      FindLightMask(static_cast<const void*>(in.colorR), in.bx, in.by, w, hh, &light, nullptr, nullptr);
    Params prm{};
    prm.size[0] = static_cast<int32_t>(w), prm.size[1] = static_cast<int32_t>(hh);
    prm.mvBase[0] = static_cast<int32_t>(in.mx), prm.mvBase[1] = static_cast<int32_t>(in.my);
    prm.mvScale[0] = sx, prm.mvScale[1] = sy;
    const int mode = g_mode.load(std::memory_order_relaxed);
    prm.flags = AfterFlags(v.ageValid, mode, light != nullptr, in.sz && !(in.sz->flags & 8u));
    prm.depthBase[0] = static_cast<int32_t>(in.dx), prm.depthBase[1] = static_cast<int32_t>(in.dy);
    prm.zRatio = static_cast<float>(std::clamp(g_zRatio.load(std::memory_order_relaxed), 105, 1000)) / 100.f;
    const int lr = g_lightRatio.load(std::memory_order_relaxed);
    prm.lightRatio = lr > 0 ? static_cast<float>(std::clamp(lr, 110, 1000)) / 100.f : 0.f;
    prm.frames = static_cast<uint32_t>(std::clamp(g_frames.load(std::memory_order_relaxed), 1, 60));
    prm.flatFrames = static_cast<uint32_t>(std::clamp(g_flatFrames.load(std::memory_order_relaxed), 0, 120));
    prm.ratio[0] = static_cast<float>(w) / static_cast<float>(outW);
    prm.ratio[1] = static_cast<float>(hh) / static_cast<float>(outH);
    prm.jitter[0] = jx;  // the shader samples the unjittered position at p - gJitter (DLSS's jitter sign, measured 2026-11-30)
    prm.jitter[1] = jy;
    prm.colorBase[0] = static_cast<int32_t>(in.bx), prm.colorBase[1] = static_cast<int32_t>(in.by);
    prm.outBase[0] = static_cast<int32_t>(ox), prm.outBase[1] = static_cast<int32_t>(oy);
    prm.outSize[0] = static_cast<int32_t>(outW), prm.outSize[1] = static_cast<int32_t>(outH);
    prm.strength = static_cast<float>(std::clamp(g_strength.load(std::memory_order_relaxed), 0, 100)) / 100.f;
    if (!g_firstLogged) {
      g_firstLogged = true;
      Log("dlss repair: first view %d: render %ux%u (color at %u,%u fmt %d, mv at %u,%u fmt %d, mv scale %.2f,%.2f), output "
          "%ux%u at %u,%u fmt %d, jitter %.3f,%.3f, frames %u; depth fmt %d at %u,%u, create flags 0x%x",
          vi, w, hh, in.bx, in.by, v.color.desc.Format, in.mx, in.my, v.mv.desc.Format, sx, sy, outW, outH, ox, oy, od.Format,
          jx, jy, prm.frames, v.depth.desc.Format, in.dx, in.dy, in.sz ? in.sz->flags : 0u);
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(c->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
      memcpy(m.pData, &prm, sizeof(prm));
      c->Unmap(g_cb, 0);
      CsState& st = g_held.st;
      Save(c, st);
      g_held.c = c, g_held.saved = true;
      Timing* tm = BeginTiming(dev, c);
      ID3D11ShaderResourceView* none[6] = {};
      ID3D11UnorderedAccessView* noUav = nullptr;
      const int cur = v.cur ^ 1, prv = v.cur;
      c->CSSetConstantBuffers(0, 1, &g_cb);
      // This frame's depth as reversed Z into dz[cur] (dz[prv] holds the previous frame's).
      c->CSSetShader(g_depthCs, nullptr, 0);
      c->CSSetUnorderedAccessViews(0, 1, &v.dzUav[cur], nullptr);
      c->CSSetShaderResources(0, 1, &in.depthSrv);
      c->Dispatch((w + 7) / 8, (hh + 7) / 8, 1);
      c->CSSetShaderResources(0, 1, none);
      c->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
      // Pass 1: the age (needs the previous frame's depth; the first frame only seeds it).
      if (histOk) {
        // u1: this frame's count of uncovered texels (from 0); t5: the previous frame's (a cut there: no history).
        const UINT zero[4] = {};
        c->ClearUnorderedAccessViewUint(v.cutUav[cur], zero);
        ID3D11ShaderResourceView* s1[6] = {v.dzSrv[cur], v.dzSrv[prv], v.ageSrv[prv], in.mvSrv, light, v.cutSrv[prv]};
        ID3D11UnorderedAccessView* u1[2] = {v.ageUav[cur], v.cutUav[cur]};
        ID3D11UnorderedAccessView* noUav2[2] = {};
        c->CSSetShader(g_ageCs, nullptr, 0);
        c->CSSetUnorderedAccessViews(0, 2, u1, nullptr);
        c->CSSetShaderResources(0, 6, s1);
        c->Dispatch((w + 7) / 8, (hh + 7) / 8, 1);
        c->CSSetShaderResources(0, 6, none);
        c->CSSetUnorderedAccessViews(0, 2, noUav2, nullptr);
        // Pass 2: the blend over a copy of DLSS's output (t5: the count, a cut repairs nothing).
        const D3D11_BOX box = {ox, oy, 0, ox + outW, oy + outH, 1};
        c->CopySubresourceRegion(v.old, 0, 0, 0, 0, reinterpret_cast<ID3D11Resource*>(outR), 0, &box);
        ID3D11ShaderResourceView* s2[6] = {v.oldSrv, in.colorSrv, v.ageSrv[cur], v.dzSrv[cur], light, v.cutSrv[cur]};
        c->CSSetShader(g_blendCs, nullptr, 0);
        c->CSSetUnorderedAccessViews(0, 1, &outUav, nullptr);
        c->CSSetShaderResources(0, 6, s2);
        c->Dispatch((outW + 7) / 8, (outH + 7) / 8, 1);
        c->CSSetShaderResources(0, 6, none);
        c->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
        g_applied.fetch_add(1, std::memory_order_relaxed);
      }
      EndTiming(c, tm);
      Restore(c, st);
      g_held.saved = false, g_held.st = CsState{};
      v.cur = cur;  // dz[cur] is this frame's depth (the ages in age[cur] only when the pass ran: ageValid)
      v.ageValid = histOk;  // a gap or a reset: no pass this frame, the ages start over as old (255) next frame
      v.havePrev = true;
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
  const int ratio = g_injRatio.load(std::memory_order_relaxed);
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
  QueryPerformanceCounter(&now);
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
  if (::dmask::g_lmOn.load(std::memory_order_relaxed)) {
    FindLightMask(static_cast<const void*>(in.colorR), in.bx, in.by, w, hh, &lightSrv, &partSrv, &glassSrv);
    (lightSrv ? g_lmMatched : g_lmUnmatched).fetch_add(1, std::memory_order_relaxed);
  }
  // Lights off and no alpha-effect or glass mask for this view this frame: nothing to inject, DCS's vectors stay.
  if (!lights && !partSrv && !glassSrv) {
    ReleaseHeld();
    return;
  }
  bool ok = EnsureBase(dev) && ResolveViews(dev, v, in);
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
    // 32: the exact emitter mask of this view (else the compact brightness test, 16); 256 without the lights. The
    // alpha-effect and glass masks (64, 128) come with their view's emitter mask (FindLightMask: the registry entry they
    // hang off), whether or not the lights' motion is injected.
    prm.flags = InjectFlags(in.sz && !(in.sz->flags & 8u), lightSrv != nullptr, lights, partSrv != nullptr, glassSrv != nullptr);
    prm.zRatio = static_cast<float>(std::clamp(g_zRatio.load(std::memory_order_relaxed), 105, 1000)) / 100.f;
    prm.injRatio = static_cast<float>(std::clamp(ratio, 110, 2000)) / 100.f;
    prm.reach = static_cast<uint32_t>(std::clamp(g_injReach.load(std::memory_order_relaxed), 8, 256));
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
      ID3D11ShaderResourceView* s[6] = {in.colorSrv, in.depthSrv, in.mvSrv, lightSrv, (prm.flags & 64u) ? partSrv : nullptr,
                                        (prm.flags & 128u) ? glassSrv : nullptr};
      ID3D11ShaderResourceView* none[6] = {};
      ID3D11UnorderedAccessView* noUav = nullptr;
      c->CSSetShader(g_injCs, nullptr, 0);
      c->CSSetConstantBuffers(0, 1, &g_cb);
      c->CSSetUnorderedAccessViews(0, 1, &v.injUav, nullptr);
      c->CSSetShaderResources(0, 6, s);
      c->Dispatch((w + 7) / 8, (hh + 7) / 8, 1);
      c->CSSetShaderResources(0, 6, none);
      c->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
      Restore(c, st);
      g_held.saved = false, g_held.st = CsState{};
      sv->set = true, sv->mv = in.mvR, sv->mx = in.mx, sv->my = in.my;
      p->Set("MotionVectors", reinterpret_cast<D3D11Res*>(static_cast<ID3D11Resource*>(v.inj)));
      p->Set("DLSS.Input.MV.Subrect.Base.X", 0u);
      p->Set("DLSS.Input.MV.Subrect.Base.Y", 0u);
      g_injected.fetch_add(1, std::memory_order_relaxed);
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
