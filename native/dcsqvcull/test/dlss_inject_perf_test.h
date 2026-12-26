// The DLSS injection pass (drep::kInjectShader, before DLSS): its GPU cost, and an exactness harness for changes to it.
// kInjectRefShader below is the shader as it was on 2026-12-05, kept verbatim: a later change meant to leave the output
// alone is compared with it byte for byte (WARP and GPU); a change meant to change it updates the copy.
// Measured on 2026-12-05 (artifacts\efficiency-audit-2026-12-05\C_GPU.md): reading the glass edge test (9 loads a
// texel) from a 12x12 group-memory copy was exact but 1-5 us slower; the pass's cost with the glass mask is the
// neighbour search the glass edges start, not the loads (37 us without the mask, ~183 us with this scene's dense edges).
//  - Run() (QV_DLSS_INJECT_PERF=1): WARP, several view sizes (not multiples of 8: partial groups, a view smaller than a
//    group), offsets into larger textures (gColorBase / gDepthBase / gMvBase), the flag combinations the module hands
//    the pass (InjectFlags), several glass thresholds and reaches: shipped = reference, bit for bit.
//  - Perf() (after Run, the program returns after it): the GPU, the four Quad Views views at the flown render sizes
//    (2x 624x616, 2x 1132x1120), shipped and reference alternating (order swapped every frame), timestamps per variant,
//    and the same byte comparison. Never with DCS running (a GPU bench).
#pragma once

namespace dlssinjperf {

namespace drep = dlssv::life::drep;
using dlssrig::Rel;
using dlssperf::Tex;
using dlssperf::Gpu;
using dlssperf::CsSrc;

inline const char kInjectRefShader[] = DREP_CBUF DREP_DEPTH_FRONT R"(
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

// The scene (render resolution): far terrain moving with the head, a nearer aircraft with its own motion, cockpit
// struts and a panel (nearest), world and aircraft lights in the emitter mask (with their own depth), vapour patches
// in the alpha-effect mask (attached, unknown kind, with and without depth), and the canopy glass (transmittance 0.6-1
// in cells of 3 px, frames of 0.55, clear outside): every branch of the pass is taken somewhere.
struct SceneCb {
  int32_t size[2];
  float t;
  uint32_t seed;
  int32_t base[2];  // where the view starts inside the textures
  float pad[2];
};
static_assert(sizeof(SceneCb) % 16 == 0, "SceneCb");
inline const char kInjSceneCs[] = R"(
cbuffer S : register(b0) { int2 gSize; float gT; uint gSeed; int2 gBase; float2 gPad; };
RWTexture2D<float4> oColor : register(u0);
RWTexture2D<float> oDepth : register(u1);
RWTexture2D<float2> oMv : register(u2);
RWTexture2D<float2> oLight : register(u3);
RWTexture2D<float4> oPart : register(u4);
RWTexture2D<float> oGlass : register(u5);
float Hash(float2 p) { return frac(sin(dot(p + float(gSeed) * 0.731, float2(127.1, 311.7))) * 43758.5453); }
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  const int2 q = int2(id.xy) - gBase;  // view texel (outside the view: border junk, never read unclamped)
  const float2 s = float2(q) + 0.5;
  const float2 w = float2(s.x + gT * 3.0, s.y);
  float3 c = float3(0.05, 0.045, 0.06) * (1.0 + 0.4 * sin(w.x * 0.031) * cos(w.y * 0.047)) + 0.015 * Hash(floor(w / 3.0));
  float z = 0.0004 + 0.0002 * Hash(floor(w / 16.0));
  float2 mv = float2(3.0, 0.0);
  float2 light = 0.0;
  float4 part = float4(1.0, 1.0, 0.0, 0.0);
  float glass = 1.0;
  // World lights.
  const float2 cell = floor(w / 7.0);
  if (Hash(cell + 17.0) < 0.02 && all(abs(w - (cell * 7.0 + 3.0)) < 1.0)) { c = float3(6.0, 5.0, 3.0); light = float2(1.0, z); }
  // An aircraft (nearer, its own motion) with lights on it and vapour beside it.
  const float2 ac = float2(gSize.x * 0.45 + gT * 2.0, gSize.y * 0.4);
  const float2 d = (s - ac) / float2(gSize.x * 0.12, gSize.y * 0.03);
  if (dot(d, d) < 1.0) {
    z = 0.003; mv = float2(5.0, 1.0); c = float3(0.2, 0.2, 0.22);
    if (Hash(floor(s / 5.0) + 3.0) < 0.08) { c = float3(0.3, 4.0, 0.3); light = float2(1.0, 0.0028); }
  }
  const float2 dv = (s - ac - float2(gSize.x * 0.1, 0.0)) / float2(gSize.x * 0.08, gSize.y * 0.05);
  if (dot(dv, dv) < 1.0) {
    const float h = Hash(floor(s / 6.0));
    if (h < 0.4) part = float4(0.4, 1.0, 0.0028 * 32768.0, 0.0);       // attached, with its depth
    else if (h < 0.6) part = float4(0.6, 1.0, 0.0, 0.0);               // attached, no depth
    else if (h < 0.8) part = float4(1.0, 0.5, 0.0026 * 32768.0, 0.0);  // unknown kind, with depth
    else part = float4(1.0, 0.5, 0.0, 0.0);                            // unknown kind alone
  }
  // The cockpit: struts and the panel (nearest), the canopy glass over the upper part.
  const bool strut = fmod(abs(s.x + gT), 97.0) < 9.0 || abs(s.x - s.y * 0.6 - 40.0) < 5.0 || s.y > gSize.y * 0.8;
  if (strut) {
    z = 0.35 + 0.05 * Hash(floor(s / 32.0)); mv = float2(1.0, 0.0); c = float3(0.03, 0.03, 0.032); light = 0.0; part = float4(1, 1, 0, 0);
    if (s.y > gSize.y * 0.8 && Hash(floor(s / 10.0) + 5.0) < 0.06) { c = float3(0.4, 2.0, 0.4); light = float2(1.0, 0.36); }
  }
  if (gPad.x > 0.5) {  // Candidates(): one pane with a smooth tint, steps every gPad.x texels, as a canopy has
    if (s.y < gSize.y * 0.6 && !strut) glass = 0.85 - 0.05 * fmod(floor(s.x / gPad.x) + floor(s.y / gPad.x), 2.0);
  } else if (s.y < gSize.y * 0.6) {
    glass = 0.6 + 0.4 * floor(Hash(floor(s / 3.0) + 9.0) * 8.0) / 8.0;  // steps of 5 %: edges for thresholds up to 5
    if (abs(s.x - gSize.x * 0.5) < 3.0) glass = 0.55;                   // a canopy bow frame line
    if (s.y < 4.0) glass = 0.97;                                         // near the top edge: a faint tint (OnGlass < 0.98)
  }
  oColor[id.xy] = float4(c, 1.0);
  oDepth[id.xy] = z;
  oMv[id.xy] = mv;
  oLight[id.xy] = light;
  oPart[id.xy] = part;
  oGlass[id.xy] = glass;
}
)";

struct View {
  int w = 0, h = 0, bx = 0, by = 0;  // the view and its offset inside the textures (tw = w + 2 bx, th = h + 2 by)
  Tex color, depth, mv, light, part, glass, edge, out[4];  // edge, out[2..3]: Candidates() only
  float pane = 0.f;  // the scene's glass: 0 dense 3 px cells, else the step of a smooth pane
  bool Make(ID3D11Device* dev, int w_, int h_, int bx_, int by_) {
    w = w_, h = h_, bx = bx_, by = by_;
    const int tw = w + 2 * bx, th = h + 2 * by;
    return color.Make(dev, DXGI_FORMAT_R16G16B16A16_FLOAT, tw, th) && depth.Make(dev, DXGI_FORMAT_R32_FLOAT, tw, th) &&
           mv.Make(dev, DXGI_FORMAT_R16G16_FLOAT, tw, th) && light.Make(dev, DXGI_FORMAT_R16G16_FLOAT, tw, th) &&
           part.Make(dev, DXGI_FORMAT_R11G11B10_FLOAT, tw, th) && glass.Make(dev, DXGI_FORMAT_R8_UNORM, tw, th) &&
           out[0].Make(dev, DXGI_FORMAT_R16G16_FLOAT, w, h) && out[1].Make(dev, DXGI_FORMAT_R16G16_FLOAT, w, h);
  }
  void Free() {
    color.Free(), depth.Free(), mv.Free(), light.Free(), part.Free(), glass.Free(), edge.Free();
    for (Tex& o : out) o.Free();
  }
};

struct Shaders {
  ID3D11ComputeShader *scene = nullptr, *inj[4] = {}, *edge = nullptr;  // [0] shipped (drep's blob), [1] the reference, [2..] Candidates()
  ID3D11Buffer *cb = nullptr, *scb = nullptr;
  bool Make(ID3D11Device* dev) {
    scene = CsSrc(dev, kInjSceneCs, sizeof(kInjSceneCs) - 1);
    inj[0] = dlssperf::CsOf(dev, drep::g_injBlob);
    inj[1] = CsSrc(dev, kInjectRefShader, sizeof(kInjectRefShader) - 1);
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(drep::Params), bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bool ok = SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &cb));
    bd.ByteWidth = sizeof(SceneCb);
    ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &scb));
    return ok && scene && inj[0] && inj[1];
  }
  void Free() { Rel(scene), Rel(inj[0]), Rel(inj[1]), Rel(inj[2]), Rel(inj[3]), Rel(edge), Rel(cb), Rel(scb); }
};

struct Opt {
  bool notInverted = false, haveLight = true, lights = true, havePart = true, haveGlass = true;
  int reachKey = 64, partThr = 30, glassThr = 5, injRatio = 300;
  float zRatio = 1.5f;
};

inline void Scene(Gpu& g, Shaders& sh, View& v, int t, uint32_t seed) {
  ID3D11DeviceContext* c = g.c;
  SceneCb s{};
  s.size[0] = v.w, s.size[1] = v.h, s.t = static_cast<float>(t), s.seed = seed, s.base[0] = v.bx, s.base[1] = v.by, s.pad[0] = v.pane;
  c->UpdateSubresource(sh.scb, 0, nullptr, &s, 0, 0);
  c->CSSetConstantBuffers(0, 1, &sh.scb);
  ID3D11UnorderedAccessView* u[6] = {v.color.uav, v.depth.uav, v.mv.uav, v.light.uav, v.part.uav, v.glass.uav};
  ID3D11UnorderedAccessView* none[6] = {};
  c->CSSetShader(sh.scene, nullptr, 0);
  c->CSSetUnorderedAccessViews(0, 6, u, nullptr);
  c->Dispatch((v.w + 2 * v.bx + 7) / 8, (v.h + 2 * v.by + 7) / 8, 1);
  c->CSSetUnorderedAccessViews(0, 6, none, nullptr);
}
constexpr int kTile = 2, kOracle = 3, kEdgePass = 4;  // Candidates()
// One injection of view v by variant k (as drep::Before binds it).
inline void Inject(Gpu& g, Shaders& sh, View& v, int k, const Opt& o) {
  ID3D11DeviceContext* c = g.c;
  drep::Params p{};
  p.size[0] = v.w, p.size[1] = v.h;
  p.mvBase[0] = v.bx, p.mvBase[1] = v.by, p.colorBase[0] = v.bx, p.colorBase[1] = v.by, p.depthBase[0] = v.bx, p.depthBase[1] = v.by;
  p.flags = drep::InjectFlags(o.notInverted, o.haveLight, o.lights, o.havePart, o.haveGlass);
  p.zRatio = o.zRatio, p.injRatio = o.injRatio / 100.f;
  p.reach = drep::InjectReach(o.reachKey, static_cast<uint32_t>(v.w));
  p.partThr = o.havePart ? static_cast<uint32_t>(o.partThr) : 0u;
  p.glassThr = o.haveGlass ? static_cast<uint32_t>(o.glassThr) : 0u;
  c->UpdateSubresource(sh.cb, 0, nullptr, &p, 0, 0);
  ID3D11ShaderResourceView* s[7] = {v.color.srv, v.depth.srv, v.mv.srv, o.haveLight ? v.light.srv : nullptr,
                                    (p.flags & drep::flag::kInjAlphaFx) ? v.part.srv : nullptr,
                                    (p.flags & drep::flag::kInjGlass) ? v.glass.srv : nullptr, k == kOracle ? v.edge.srv : nullptr};
  ID3D11ShaderResourceView* none[7] = {};
  ID3D11UnorderedAccessView* noUav = nullptr;
  c->CSSetShader(k == kEdgePass ? sh.edge : sh.inj[k], nullptr, 0);
  c->CSSetConstantBuffers(0, 1, &sh.cb);
  c->CSSetUnorderedAccessViews(0, 1, k == kEdgePass ? &v.edge.uav : &v.out[k].uav, nullptr);
  c->CSSetShaderResources(0, 7, s);
  c->Dispatch((v.w + 7) / 8, (v.h + 7) / 8, 1);
  c->CSSetShaderResources(0, 7, none);
  c->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
}
// The two variants' outputs, byte for byte (differing half values); the shipped one's bytes into h.
inline uint64_t Compare(Gpu& g, View& v, dlssgold::Hash* h, uint64_t* changedFromDcs = nullptr, int variant = 0) {
  ID3D11DeviceContext* saved = dlssrig::g_rig.c;
  ID3D11Device* savedDev = dlssrig::g_rig.dev;
  dlssrig::g_rig.c = g.c, dlssrig::g_rig.dev = g.dev;
  const std::vector<uint16_t> a = dlssrig::ReadTex<uint16_t>(v.out[variant].t, v.w, v.h, 2);
  const std::vector<uint16_t> b = dlssrig::ReadTex<uint16_t>(v.out[1].t, v.w, v.h, 2);
  uint64_t diff = 0;
  if (a.size() != b.size() || a.empty()) diff = 1;
  else
    for (size_t i = 0; i < a.size(); ++i) diff += a[i] != b[i];
  if (h && !a.empty()) h->Add(a.data(), a.size() * 2);
  if (changedFromDcs && !a.empty()) {  // texels whose vector the injection changed (the cases must take the paths)
    const std::vector<uint16_t> m = dlssrig::ReadTex<uint16_t>(v.mv.t, v.w + 2 * v.bx, v.h + 2 * v.by, 2);
    const int tw = v.w + 2 * v.bx;
    for (int y = 0; y < v.h; ++y)
      for (int x = 0; x < v.w; ++x) {
        const size_t i = (static_cast<size_t>(y) * v.w + x) * 2, j = (static_cast<size_t>(y + v.by) * tw + x + v.bx) * 2;
        *changedFromDcs += a[i] != m[j] || a[i + 1] != m[j + 1];
      }
  }
  dlssrig::g_rig.c = saved, dlssrig::g_rig.dev = savedDev;
  return diff;
}

struct Case {
  const char* name;
  Opt o;
};
inline std::vector<Case> Cases() {
  std::vector<Case> cs;
  Opt all;  // the shipped profile: exact emitter mask, lights, effects, glass
  cs.push_back({"all", all});
  Opt inv = all;
  inv.notInverted = true;
  cs.push_back({"notinverted", inv});
  Opt glassOnly = all;
  glassOnly.lights = false, glassOnly.havePart = false;
  cs.push_back({"glassonly", glassOnly});
  Opt noGlass = all;
  noGlass.haveGlass = false;
  cs.push_back({"noglass", noGlass});
  Opt fallback = all;  // no emitter mask for the view: the brightness fallback (no part / glass without it)
  fallback.haveLight = false, fallback.havePart = false, fallback.haveGlass = false;
  cs.push_back({"fallback", fallback});
  Opt thr1 = all;
  thr1.glassThr = 1, thr1.partThr = 1, thr1.reachKey = 16;
  cs.push_back({"thr1", thr1});
  Opt thr100 = all;
  thr100.glassThr = 100, thr100.partThr = 100, thr100.reachKey = 256;
  cs.push_back({"thr100", thr100});
  Opt nearRatio = all;
  nearRatio.zRatio = 1.05f, nearRatio.glassThr = 3;
  cs.push_back({"ratio105", nearRatio});
  return cs;
}

// In the suite: WARP; every case on views of several sizes and offsets, 3 frames each.
inline void Run() {
  printf("-- DLSS injection: shipped = the 2026-12-05 reference (WARP) --\n");
  if (!dlssrig::OpenWarp()) {
    QvSkip("DLSS injection: no WARP device\n");
    return;
  }
  if (!drep::Compile() || drep::g_injBlob.empty()) {
    Check(false, "DLSS injection: the repair shaders compile");
    dlssrig::CloseWarp();
    return;
  }
  Gpu g{dlssrig::g_rig.dev, dlssrig::g_rig.c};
  Shaders sh;
  if (!sh.Make(g.dev)) {
    Check(false, "DLSS injection: the shipped and the reference shader compile");
    sh.Free();
    dlssrig::CloseWarp();
    return;
  }
  struct Size {
    int w, h, bx, by;
  };
  const Size sizes[] = {{157, 93, 0, 0}, {64, 64, 5, 3}, {203, 150, 2, 7}, {6, 5, 0, 0}, {129, 17, 9, 1}};
  dlssgold::Hash hh;
  for (const Case& k : Cases()) {
    uint64_t diff = 0, frames = 0, changed = 0;
    for (const Size& s : sizes) {
      View v;
      if (!v.Make(g.dev, s.w, s.h, s.bx, s.by)) {
        diff += 1;
        v.Free();
        continue;
      }
      for (int t = 0; t < 3; ++t) {
        Scene(g, sh, v, t * 7, static_cast<uint32_t>(s.w * 31 + t));
        Inject(g, sh, v, 0, k.o);
        Inject(g, sh, v, 1, k.o);
        diff += Compare(g, v, &hh, &changed);
        ++frames;
      }
      v.Free();
    }
    printf("  %-11s %llu views compared, %llu differing half values, %llu vectors injected\n", k.name,
           static_cast<unsigned long long>(frames), static_cast<unsigned long long>(diff), static_cast<unsigned long long>(changed));
    Check(frames == 15 && diff == 0, (std::string("DLSS injection: ") + k.name + ": the shipped pass = the reference, bit for bit").c_str());
    if (strcmp(k.name, "fallback") != 0 && strcmp(k.name, "thr100") != 0)  // (thr100: no edge or effect reaches 100 %)
      Check(changed > 0, (std::string("DLSS injection: ") + k.name + ": the scene makes the pass inject (the comparison means something)").c_str());
  }
  printf("  injection equivalence hash %016llx (%llu bytes)\n", static_cast<unsigned long long>(hh.h), static_cast<unsigned long long>(hh.n));
  sh.Free();
  dlssrig::CloseWarp();
}

// QV_DLSS_INJECT_PERF=1: the GPU at the flown render sizes, shipped against the reference, alternating.
inline void Perf() {
  printf("-- DLSS injection cost on the GPU (4 views: 2x 624x616, 2x 1132x1120; shipped vs reference) --\n");
  Gpu g;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g.dev, nullptr, &g.c))) {
    QvSkip("DLSS injection: no hardware device\n");
    return;
  }
  Shaders sh;
  if (!drep::Compile() || drep::g_injBlob.empty() || !sh.Make(g.dev)) {
    Check(false, "DLSS injection (GPU): the shaders compile");
    sh.Free();
    Rel(g.c), Rel(g.dev);
    return;
  }
  const int frames = getenv("QV_DLSS_INJECT_PERF_FRAMES") ? atoi(getenv("QV_DLSS_INJECT_PERF_FRAMES")) : 600;
  const int sizes[4][2] = {{624, 616}, {624, 616}, {1132, 1120}, {1132, 1120}};
  for (const Case& k : Cases()) {
    if (strcmp(k.name, "all") != 0 && strcmp(k.name, "noglass") != 0 && strcmp(k.name, "glassonly") != 0) continue;
    View v[4];
    bool ok = true;
    for (int i = 0; i < 4; ++i) ok = ok && v[i].Make(g.dev, sizes[i][0], sizes[i][1], 0, 0);
    // Timestamps: per frame, [variant][0] before its 4 views, [variant][1] after (a ring of 4 frames).
    ID3D11Query* dj[4] = {};
    ID3D11Query* ts[4][2][2] = {};
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, qt{D3D11_QUERY_TIMESTAMP, 0};
    for (int r = 0; r < 4 && ok; ++r) {
      ok = SUCCEEDED(g.dev->CreateQuery(&qd, &dj[r]));
      for (auto& a : ts[r])
        for (auto*& q : a) ok = ok && SUCCEEDED(g.dev->CreateQuery(&qt, &q));
    }
    uint64_t diff = 0;
    dlssgold::Hash hh;
    std::vector<double> us[2];
    const int warm = 16;
    for (int t = 0; t < warm + frames && ok; ++t) {
      for (View& vw : v) Scene(g, sh, vw, t, 7u);
      const int r = t & 3;
      g.c->Begin(dj[r]);
      for (int n = 0; n < 2; ++n) {
        const int vi = (t & 1) ? 1 - n : n;
        g.c->End(ts[r][vi][0]);
        for (View& vw : v) Inject(g, sh, vw, vi, k.o);
        g.c->End(ts[r][vi][1]);
      }
      g.c->End(dj[r]);
      if (t < 24)  // the first frames compared byte for byte
        for (View& vw : v) diff += Compare(g, vw, &hh);
      if (t >= warm + 3) {
        const int rr = (t - 3) & 3;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
        while (g.c->GetData(dj[rr], &d, sizeof(d), 0) == S_FALSE) YieldProcessor();
        UINT64 q[2][2] = {};
        for (int a = 0; a < 2; ++a)
          for (int b = 0; b < 2; ++b)
            while (g.c->GetData(ts[rr][a][b], &q[a][b], sizeof(UINT64), 0) == S_FALSE) YieldProcessor();
        if (!d.Disjoint && d.Frequency)
          for (int a = 0; a < 2; ++a) us[a].push_back(static_cast<double>(q[a][1] - q[a][0]) * 1e6 / static_cast<double>(d.Frequency));
      }
    }
    auto stats = [](std::vector<double> x, double* med, double* p10, double* p90, double* mean) {
      if (x.empty()) return;
      std::sort(x.begin(), x.end());
      *med = x[x.size() / 2], *p10 = x[x.size() / 10], *p90 = x[x.size() * 9 / 10];
      double s = 0;
      for (double y : x) s += y;
      *mean = s / x.size();
    };
    double m[2] = {}, a10[2] = {}, a90[2] = {}, mean[2] = {};
    for (int a = 0; a < 2; ++a) stats(us[a], &m[a], &a10[a], &a90[a], &mean[a]);
    printf("  %-9s us/frame (4 views)  shipped: median %6.1f (p10 %6.1f p90 %6.1f mean %6.1f) | reference: median %6.1f (p10 %6.1f p90 "
           "%6.1f mean %6.1f) | saved %5.1f us (%4.1f %%) | %zu frames timed, 24 compared, %llu differing, hash %016llx\n",
           k.name, m[0], a10[0], a90[0], mean[0], m[1], a10[1], a90[1], mean[1], m[1] - m[0], m[1] > 0 ? 100.0 * (m[1] - m[0]) / m[1] : 0.0,
           us[0].size(), static_cast<unsigned long long>(diff), static_cast<unsigned long long>(hh.h));
    Check(ok && diff == 0, (std::string("DLSS injection (GPU): ") + k.name + ": shipped = reference, bit for bit").c_str());
    for (int r = 0; r < 4; ++r) {
      Rel(dj[r]);
      for (auto& a : ts[r])
        for (auto*& q : a) Rel(q);
    }
    for (View& vw : v) vw.Free();
  }
  sh.Free();
  Rel(g.c), Rel(g.dev);
}

// QV_DLSS_INJECT_CAND=1 (dev/srv-glass, 2026-12-14): is there anything to gain from sharing the glass edge test's loads?
//  - tile: the shipped shader with GlassEdge() reading a 12x12 group-memory tile (the group's 8x8 texels and the halo of
//    2), filled through the same clamped G(): a texel's 9 loads become 2.25;
//  - oracle: the shipped shader with GlassEdge() replaced by one load of an edge bit an untimed pass wrote before. No
//    way of sharing the loads can be faster: its saving is the ceiling of the whole idea.
// Both must equal the shipped shader bit for bit on the real GPU (flown sizes, view offsets, partial edge groups).
// Timed at the flown sizes (run 20261214-1957: 2x 624x616, 2x 1132x1120) on the dense glass of Scene() and on smooth
// panes, whose edges are as rare as a canopy's; the order of the variants rotates every frame.
inline bool Swap(std::string& s, const char* from, const char* to) {
  const size_t at = s.find(from);
  if (at == std::string::npos || s.find(from, at + 1) != std::string::npos) return false;
  s.replace(at, strlen(from), to);
  return true;
}
inline bool MakeCandidates(ID3D11Device* dev, Shaders& sh) {
  const std::string src(drep::kInjectShader, sizeof(drep::kInjectShader) - 1);
  std::string tile = src, oracle = src, edge = src;
  bool ok = Swap(tile, "// An edge of the cockpit glass", R"(groupshared float gsG[12 * 12];  // the group's texels and 2 around them, row-major from (-2, -2)
bool TileEdge(int2 t) {
  const int c = (t.y + 2) * 12 + t.x + 2;
  const float v = gsG[c], th = gGlassThr * 0.01;
  const int d4[4] = {1, -1, 12, -12};
  [unroll] for (int k = 0; k < 4; ++k)
    [unroll] for (int r = 1; r <= 2; ++r)
      if (abs(gsG[c + d4[k] * r] - v) >= th) return true;
  return false;
}
// An edge of the cockpit glass)") &&
            Swap(tile, "void main(uint3 id : SV_DispatchThreadID) {", R"(void main(uint3 id : SV_DispatchThreadID, uint3 gid : SV_GroupID, uint3 gt : SV_GroupThreadID, uint gi : SV_GroupIndex) {
  if (gFlags & F_INJ_GLASS) {
    [unroll] for (uint n = 0; n < 3; ++n) {
      const uint i = gi + n * 64u;
      if (i < 144u) gsG[i] = G(int2(gid.xy * 8u) - 2 + int2(i % 12u, i / 12u));
    }
    GroupMemoryBarrierWithGroupSync();
  })") &&
            Swap(tile, "glassEm = GlassEdge(p);", "glassEm = (gFlags & F_INJ_GLASS) && TileEdge(int2(gt.xy));");
  ok = ok && Swap(oracle, "// An edge of the cockpit glass", "Texture2D<float> gEdge : register(t6);\n// An edge of the cockpit glass") &&
       Swap(oracle, "glassEm = GlassEdge(p);", "glassEm = (gFlags & F_INJ_GLASS) && gEdge.Load(int3(p, 0)) > 0.5;");
  const size_t body = edge.find("  int2 p = int2(id.xy);");
  ok = ok && body != std::string::npos && Swap(edge, "RWTexture2D<float2> gOut", "RWTexture2D<float> gOut");
  if (ok) edge = edge.substr(0, body) + "  gOut[id.xy] = GlassEdge(int2(id.xy)) ? 1.0 : 0.0;\n}\n";
  if (!ok) return false;
  sh.inj[kTile] = CsSrc(dev, tile.c_str(), tile.size());
  sh.inj[kOracle] = CsSrc(dev, oracle.c_str(), oracle.size());
  sh.edge = CsSrc(dev, edge.c_str(), edge.size());
  return sh.inj[kTile] && sh.inj[kOracle] && sh.edge;
}
inline bool MakeMore(ID3D11Device* dev, View& v) {
  return v.edge.Make(dev, DXGI_FORMAT_R8_UNORM, v.w, v.h) && v.out[kTile].Make(dev, DXGI_FORMAT_R16G16_FLOAT, v.w, v.h) &&
         v.out[kOracle].Make(dev, DXGI_FORMAT_R16G16_FLOAT, v.w, v.h);
}
inline void Candidates() {
  printf("-- DLSS injection: shared glass loads on the GPU (shipped / tile / oracle) --\n");
  Gpu g;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g.dev, nullptr, &g.c))) {
    QvSkip("DLSS injection candidates: no hardware device\n");
    return;
  }
  Shaders sh;
  if (!drep::Compile() || drep::g_injBlob.empty() || !sh.Make(g.dev) || !MakeCandidates(g.dev, sh)) {
    Check(false, "DLSS injection candidates: the shaders compile");
    sh.Free();
    Rel(g.c), Rel(g.dev);
    return;
  }
  const int ks[3] = {0, kTile, kOracle};
  const char* const names[4] = {"shipped", "reference", "tile", "oracle"};
  // Bit for bit, every case: the flown sizes, offsets into larger textures, partial groups on both edges, tiny views.
  struct Size {
    int w, h, bx, by;
  };
  const Size sizes[] = {{624, 616, 0, 0}, {1132, 1120, 0, 0}, {624, 616, 5, 3}, {1132, 1120, 9, 1}, {1129, 1117, 2, 7}, {157, 93, 1, 6}, {6, 5, 3, 3}};
  for (const Case& cs : Cases()) {
    uint64_t diff[4] = {}, changed = 0;
    bool made = true;
    for (const Size& s : sizes)
      for (const float pane : {0.f, 40.f}) {
        View v;
        const bool ok = v.Make(g.dev, s.w, s.h, s.bx, s.by) && MakeMore(g.dev, v);
        made = made && ok;
        v.pane = pane;
        for (int t = 0; t < 2 && ok; ++t) {
          Scene(g, sh, v, t * 7, static_cast<uint32_t>(s.w * 31 + t));
          Inject(g, sh, v, kEdgePass, cs.o);
          for (int k = 0; k < 4; ++k) Inject(g, sh, v, k, cs.o);
          for (int k : ks) diff[k] += Compare(g, v, nullptr, k == 0 ? &changed : nullptr, k);
        }
        v.Free();
      }
    printf("  %-11s differing half values against the reference: shipped %llu, tile %llu, oracle %llu (%llu vectors injected)\n", cs.name,
           static_cast<unsigned long long>(diff[0]), static_cast<unsigned long long>(diff[kTile]),
           static_cast<unsigned long long>(diff[kOracle]), static_cast<unsigned long long>(changed));
    for (int k : ks)
      Check(made && diff[k] == 0, (std::string("DLSS injection candidates (GPU): ") + cs.name + ", " + names[k] + " = the reference, bit for bit").c_str());
  }
  // The cost.
  const int frames = getenv("QV_DLSS_INJECT_PERF_FRAMES") ? atoi(getenv("QV_DLSS_INJECT_PERF_FRAMES")) : 600;
  const int flown[4][2] = {{624, 616}, {624, 616}, {1132, 1120}, {1132, 1120}};
  for (const Case& cs : Cases()) {
    if (strcmp(cs.name, "all") != 0 && strcmp(cs.name, "glassonly") != 0) continue;
    for (const float pane : {0.f, 16.f, 64.f, 4096.f}) {
      View v[4];
      bool ok = true;
      for (int i = 0; i < 4; ++i) ok = ok && v[i].Make(g.dev, flown[i][0], flown[i][1], 0, 0) && MakeMore(g.dev, v[i]), v[i].pane = pane;
      ID3D11Query* dj = nullptr;
      ID3D11Query* ts[3][2] = {};
      D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, qt{D3D11_QUERY_TIMESTAMP, 0};
      ok = ok && SUCCEEDED(g.dev->CreateQuery(&qd, &dj));
      for (auto& a : ts)
        for (auto*& q : a) ok = ok && SUCCEEDED(g.dev->CreateQuery(&qt, &q));
      std::vector<double> us[3];
      double edgeShare = 0;
      for (int t = 0; t < 16 + frames && ok; ++t) {
        if (t < 16)
          for (View& vw : v) Scene(g, sh, vw, t, 7u), Inject(g, sh, vw, kEdgePass, cs.o);
        g.c->Begin(dj);
        for (int n = 0; n < 3; ++n) {
          const int i = (n + t) % 3;
          g.c->End(ts[i][0]);
          for (View& vw : v) Inject(g, sh, vw, ks[i], cs.o);
          g.c->End(ts[i][1]);
        }
        g.c->End(dj);
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
        const ULONGLONG t0 = GetTickCount64();
        HRESULT hr;
        while ((hr = g.c->GetData(dj, &d, sizeof(d), 0)) == S_FALSE && GetTickCount64() - t0 < 5000) YieldProcessor();
        if (hr != S_OK) ok = false;  // a removed or hung device ends the run
        UINT64 q[3][2] = {};
        for (int a = 0; a < 3; ++a)
          for (int b = 0; b < 2; ++b) ok = ok && g.c->GetData(ts[a][b], &q[a][b], sizeof(UINT64), 0) == S_OK;
        if (ok && t >= 16 && !d.Disjoint && d.Frequency)
          for (int a = 0; a < 3; ++a) us[a].push_back(static_cast<double>(q[a][1] - q[a][0]) * 1e6 / static_cast<double>(d.Frequency));
      }
      if (ok) {  // how many texels of a focus view are edges
        ID3D11DeviceContext* sc = dlssrig::g_rig.c;
        ID3D11Device* sd = dlssrig::g_rig.dev;
        dlssrig::g_rig.c = g.c, dlssrig::g_rig.dev = g.dev;
        const std::vector<uint8_t> e = dlssrig::ReadTex<uint8_t>(v[2].edge.t, v[2].w, v[2].h, 1);
        dlssrig::g_rig.c = sc, dlssrig::g_rig.dev = sd;
        for (uint8_t x : e) edgeShare += x != 0;
        edgeShare = e.empty() ? 0 : 100.0 * edgeShare / e.size();
      }
      Check(ok, "DLSS injection candidates (GPU): the timed frames ran");
      if (ok && !us[0].empty()) {
        double m[3], lo[3], hi[3];
        for (int a = 0; a < 3; ++a) {
          std::sort(us[a].begin(), us[a].end());
          m[a] = us[a][us[a].size() / 2], lo[a] = us[a][us[a].size() / 10], hi[a] = us[a][us[a].size() * 9 / 10];
        }
        printf("  %-9s glass step %4.0f px (%4.1f %% edges): us/frame (4 views) shipped %6.1f [%.1f, %.1f] | tile %6.1f [%.1f, %.1f], saved %+5.1f %% | "
               "oracle %6.1f [%.1f, %.1f], saved %+5.1f %%\n",
               cs.name, pane, edgeShare, m[0], lo[0], hi[0], m[1], lo[1], hi[1], 100.0 * (m[0] - m[1]) / m[0], m[2], lo[2], hi[2],
               100.0 * (m[0] - m[2]) / m[0]);
      }
      Rel(dj);
      for (auto& a : ts)
        for (auto*& q : a) Rel(q);
      for (View& vw : v) vw.Free();
    }
  }
  sh.Free();
  Rel(g.c), Rel(g.dev);
}

}  // namespace dlssinjperf
