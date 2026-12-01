// The DLSS repair and injection shaders run (src\dlss_repair.h: the depth copy, the age pass, the blend, the injection),
// on a WARP device with synthetic frames. The passes are driven through drep::After / drep::Before themselves, with a
// fake NGX parameter block (the same constant buffer, flags, bindings and history rules as in DCS), so a change of the
// shaders or of their CPU side shows here. Small textures (render 64x64, output 96x96), a few frames per scene.
//   1. Static camera, Halton jitter, no motion, a box (a strut) whose edges flicker with the jitter: nothing uncovered,
//      no output pixel repaired.
//   2. A box moving over a still background with exact motion vectors: age 0 exactly where the box stood in the previous
//      frame and no longer does (CPU reference), a strip of the motion's width behind it; repaired output pixels only
//      behind the box, within the repair window; nothing on its edges parallel to the motion (the vertical jitter alone).
//      No output pixel with the box in its footprint is repaired (a defect found on 6e8aac7, fixed in b5aa1f8).
//   3. A 0.3-px line under jitter, static camera: no pixel aged 0, none repaired.
//   4. The injection: an emitter-mask pixel beside a nearer object takes its motion; with the lights off (flag 256) it
//      keeps DCS's; particles only (lights off, the alpha-effect mask) inject on the particle pixels only; a particle
//      away from any object keeps its own; every other texel keeps DCS's vector. An emitter whose own depth (the mask's
//      .y) lies far behind the nearer object keeps DCS's vector; masks of another frame (frame id) are not used. The
//      masks are made as fixation_depth.h makes them (fixdepth::EnsureMaskTarget: R16G16_FLOAT, R11G11B10_FLOAT). C5: an
//      effect of an unknown kind takes the nearer object at its own depth (the mask's .z), and without a depth keeps DCS's.
//   4b. B1 (review 2026-12-01 PM): the mask replays themselves (fixation_depth.h): the cockpit glass drawn over a vapour
//      texel changes neither the vapour's depth nor its transmittance in the alpha-effect mask; the glass alone (effects
//      off) makes no alpha-effect mask.
//   5. The light clamp's emitter gate with the repair alone: an emitter age starts on a lit light only, not on glazing in
//      the mask (C2); the clamp acts at the light only, also in a frame whose mask was missed (B2), everywhere without it.
// QV_DLSS_BENCH_ONLY=1: only these.
#pragma once
#include <map>

namespace dlssbench {

namespace drep = dlssv::life::drep;
using namespace dlssrig;  // the shared WARP rig (dlss_rig.h)

constexpr int kW = 64, kH = 64, kOW = 96, kOH = 96;  // render and output sizes (the DLSS Quality ratio, 1.5)
constexpr float kBgZ = 0.1f, kObjZ = 0.5f;            // reversed Z (bigger = nearer); 0.5 > 0.1 * 1.5: in front

// The still background: per-texel noise (not flat: the short repair window applies).
float Bg(int x, int y) {
  uint32_t h = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u;
  h ^= h >> 13, h *= 0x5bd1e995u, h ^= h >> 15;
  return 0.3f + 0.4f * static_cast<float>(h & 1023u) / 1023.f;
}

// One synthetic frame at render resolution: colour (RGBA32F), reversed-Z depth (R32F), motion (RG32F, pixels, the
// previous position minus the current one: DCS's convention as dlss_repair.h reads it, scale 1).
struct Frame {
  std::vector<float> col = std::vector<float>(kW * kH * 4), z = std::vector<float>(kW * kH), mv = std::vector<float>(kW * kH * 2);
  float jx = 0.f, jy = 0.f;
  void Px(int x, int y, float c, float zz, float mx, float my) {
    const int k = y * kW + x;
    col[k * 4 + 0] = col[k * 4 + 1] = col[k * 4 + 2] = c, col[k * 4 + 3] = 1.f;
    z[k] = zz, mv[k * 2] = mx, mv[k * 2 + 1] = my;
  }
};
// A rectangle [x0, x1) x [y0, y1) in continuous render pixels, sampled at the jittered texel position x + 0.5 + jx (the
// shader's unjittered position p sits at texel p - jitter - 0.5).
bool Covers(float x0, float y0, float x1, float y1, int x, int y, float jx, float jy) {
  const float sx = x + 0.5f + jx, sy = y + 0.5f + jy;
  return sx >= x0 && sx < x1 && sy >= y0 && sy < y1;
}

// The evaluation's textures and parameter block (one DLSS feature: a handle).
struct Feature {
  const void* h = nullptr;
  ID3D11Texture2D *color = nullptr, *depth = nullptr, *mv = nullptr, *out = nullptr;
  BenchParam p;
  bool Make(const void* handle) {
    h = handle;
    drep::RememberSizes(h, kW, kH, kOW, kOH, drep::kNgxCreateDepthInverted);  // reversed Z, read as is
    color = MakeTex(DXGI_FORMAT_R32G32B32A32_FLOAT, kW, kH, D3D11_BIND_SHADER_RESOURCE, nullptr, 0);
    depth = MakeTex(DXGI_FORMAT_R32_FLOAT, kW, kH, D3D11_BIND_SHADER_RESOURCE, nullptr, 0);
    mv = MakeTex(DXGI_FORMAT_R32G32_FLOAT, kW, kH, D3D11_BIND_SHADER_RESOURCE, nullptr, 0);
    out = MakeTex(DXGI_FORMAT_R32G32B32A32_FLOAT, kOW, kOH, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, nullptr, 0);
    if (!color || !depth || !mv || !out) return false;
    p.u["DLSS.Render.Subrect.Dimensions.Width"] = kW;
    p.u["DLSS.Render.Subrect.Dimensions.Height"] = kH;
    for (const char* k : {"DLSS.Input.Color.Subrect.Base.X", "DLSS.Input.Color.Subrect.Base.Y", "DLSS.Input.MV.Subrect.Base.X",
                          "DLSS.Input.MV.Subrect.Base.Y", "DLSS.Input.Depth.Subrect.Base.X", "DLSS.Input.Depth.Subrect.Base.Y",
                          "DLSS.Output.Subrect.Base.X", "DLSS.Output.Subrect.Base.Y"})
      p.u[k] = 0u;
    p.r["Color"] = AsRes(color), p.r["MotionVectors"] = AsRes(mv), p.r["Depth"] = AsRes(depth), p.r["Output"] = AsRes(out);
    p.i["Reset"] = 0;
    p.f["MV.Scale.X"] = 1.f, p.f["MV.Scale.Y"] = 1.f;
    return true;
  }
  // This frame's inputs, and DLSS's output cleared to black (the blend writes only the pixels it repairs: any
  // non-black output pixel afterwards is a repaired one; the light-trail cap never acts on black).
  float outFill = 0.f;  // DLSS's output before the blend (0: black; the emitter-gate scene fills it bright)
  void Upload(const Frame& fr) {
    g_rig.c->UpdateSubresource(color, 0, nullptr, fr.col.data(), kW * 16, 0);
    g_rig.c->UpdateSubresource(depth, 0, nullptr, fr.z.data(), kW * 4, 0);
    g_rig.c->UpdateSubresource(mv, 0, nullptr, fr.mv.data(), kW * 8, 0);
    std::vector<float> black(kOW * kOH * 4, outFill);
    for (int k = 0; k < kOW * kOH; ++k) black[k * 4 + 3] = 1.f;
    g_rig.c->UpdateSubresource(out, 0, nullptr, black.data(), kOW * 16, 0);
    p.f["Jitter.Offset.X"] = fr.jx, p.f["Jitter.Offset.Y"] = fr.jy;
  }
  void Free() {
    Rel(color), Rel(depth), Rel(mv), Rel(out);
    for (drep::Sizes& s : drep::g_sizes)
      if (s.h == h) s = drep::Sizes{};
  }
  drep::ViewState* Slot() const {
    for (drep::ViewState& v : drep::g_v)
      if (v.handle == h) return &v;
    return nullptr;
  }
};

// One evaluation's repair (drep::After) and what it left: the repaired output pixels (render-space centre of each) and
// the age texture.
struct Result {
  bool applied = false;
  std::vector<std::pair<float, float>> repaired;  // render-pixel position p of each repaired output pixel
  std::vector<uint8_t> age;         // kW x kH: the age part (AGE_OF, the low byte of the R16_UINT texel); empty without a pass
  std::vector<uint8_t> emitterAge;  // the emitter age part (EMITTER_AGE_OF, the high byte)
};
const char* g_gold = nullptr;  // the golden hash RunAfter feeds (null: none)
Result RunAfter(Feature& ft, const Frame& fr) {
  ft.Upload(fr);
  const uint64_t before = drep::g_applied.load();
  drep::After(g_rig.c, ft.h, &ft.p);
  Result r;
  r.applied = drep::g_applied.load() != before;
  const std::vector<float> o = ReadTex<float>(ft.out, kOW, kOH, 4);
  if (g_gold) dlssgold::AddV(g_gold, o);
  for (int y = 0; y < kOH && !o.empty(); ++y)
    for (int x = 0; x < kOW; ++x) {
      const float* px = &o[(static_cast<size_t>(y) * kOW + x) * 4];
      if (px[0] != 0.f || px[1] != 0.f || px[2] != 0.f)
        r.repaired.emplace_back((x + 0.5f) * kW / static_cast<float>(kOW), (y + 0.5f) * kH / static_cast<float>(kOH));
    }
  if (r.applied)
    if (drep::ViewState* v = ft.Slot(); v && v->age[v->cur]) {
      // The packed age texel (DREP_SHARED): low byte the age, high byte the emitter age.
      const std::vector<uint16_t> packed = ReadTex<uint16_t>(v->age[v->cur], kW, kH, 1);
      if (g_gold) dlssgold::AddV(g_gold, packed);
      r.age.resize(packed.size()), r.emitterAge.resize(packed.size());
      for (size_t i = 0; i < packed.size(); ++i)
        r.age[i] = static_cast<uint8_t>(packed[i] & 255u), r.emitterAge[i] = static_cast<uint8_t>(packed[i] >> 8);
    }
  return r;
}

// The global state the bench changes, put back afterwards.
struct SavedGlobals {
  bool on = drep::g_on.load(), injOn = drep::g_injOn.load(), dead = drep::g_dead.load(), injDead = drep::g_injDead.load();
  drep::Tuning tuning = drep::g_tuning.Load();
  bool lmOn = dmask::g_lmOn.load(), lightOn = dmask::g_lightOn.load(), emOn = dmask::g_emOn.load(), fxOn = dmask::g_fxOn.load();
  int pm = dmask::g_pmThr.load(), gl = dmask::g_glThr.load();
  dmask::ViewMasks lm0 = dmask::g_viewMasks[0];
  bool firstLogged = drep::g_firstLogged, badLogged = drep::g_badLogged;
  ~SavedGlobals() {
    drep::ReleaseAll();
    drep::g_on = on, drep::g_injOn = injOn, drep::g_dead = dead, drep::g_injDead = injDead;
    drep::g_tuning.Store(tuning);
    dmask::g_lmOn = lmOn, dmask::g_lightOn = lightOn, dmask::g_pmThr = pm, dmask::g_glThr = gl;
    dmask::g_emOn = emOn, dmask::g_fxOn = fxOn;
    dmask::g_viewMasks[0] = lm0;
    drep::g_firstLogged = firstLogged, drep::g_badLogged = badLogged;
  }
};

// Shipping defaults of the repair pass (mode 1: replace).
void RepairDefaults() {
  drep::g_on = true, drep::g_injOn = false, drep::g_dead = false, drep::g_injDead = false;
  drep::Tuning t;  // the keys' defaults (dlss_keys.h), mode 1
  t.mode = 1;
  drep::g_tuning.Store(t);
  dmask::g_lmOn = false, dmask::g_emOn = false;
}

// A static frame: background, a box [bx0, bx1) x [by0, by1) moving by (vx, 0) a frame (its motion vector -vx), an
// optional vertical line [lx0, lx1), all sampled with the frame's Halton jitter.
Frame Scene(int idx, float bx0, float by0, float bx1, float by1, float vx, float lx0 = -1.f, float lx1 = -1.f) {
  Frame fr;
  fr.jx = Halton(idx + 1, 2) - 0.5f, fr.jy = Halton(idx + 1, 3) - 0.5f;
  for (int y = 0; y < kH; ++y)
    for (int x = 0; x < kW; ++x) {
      if (Covers(bx0, by0, bx1, by1, x, y, fr.jx, fr.jy))
        fr.Px(x, y, 0.15f, kObjZ, -vx, 0.f);
      else if (lx0 >= 0.f && Covers(lx0, -1.f, lx1, kH + 1.f, x, y, fr.jx, fr.jy))
        fr.Px(x, y, 0.05f, kObjZ, 0.f, 0.f);
      else
        fr.Px(x, y, Bg(x, y), kBgZ, 0.f, 0.f);
    }
  return fr;
}
int CountAge0(const std::vector<uint8_t>& age) {
  int n = 0;
  for (uint8_t a : age) n += a == 0;
  return n;
}

// A few frames on a throwaway feature: WARP turns the compute shaders into code at their first dispatch, which could
// open a gap past the repair's 100 ms history test inside a measured run.
void WarmUp() {
  g_gold = nullptr;
  static int handle;
  Feature ft;
  if (!ft.Make(&handle)) return;
  for (int k = 0; k < 3; ++k) RunAfter(ft, Scene(k, 20.f, 20.f, 30.f, 30.f, 2.f));
  ft.Free();
}

void StaticJitter() {
  g_gold = "bench.static";
  static int handle;
  Feature ft;
  if (!ft.Make(&handle)) {
    Check(false, "DLSS bench: static scene textures");
    return;
  }
  constexpr int N = 16;
  int applied = 0, age0 = 0, repaired = 0;
  for (int k = 0; k < N; ++k) {
    // A strut with fractional edges: its edge texels come and go with the jitter.
    const Result r = RunAfter(ft, Scene(k, 20.4f, 18.6f, 40.4f, 44.3f, 0.f));
    applied += r.applied;
    age0 += CountAge0(r.age);
    repaired += static_cast<int>(r.repaired.size());
  }
  printf("  DLSS bench static: %d frames, %d passes, %d age-0 texels, %d repaired output pixels\n", N, applied, age0, repaired);
  Check(applied == N - 1, "DLSS bench: static camera, every frame after the first runs the repair passes (history kept)");
  Check(age0 == 0, "DLSS bench: static camera + Halton jitter + no motion: nothing uncovered (age window empty)");
  Check(repaired == 0, "DLSS bench: static camera + Halton jitter + no motion: no output pixel repaired");
  ft.Free();
}

void MovingBox() {
  g_gold = "bench.movingbox";
  static int handle;
  Feature ft;
  if (!ft.Make(&handle)) {
    Check(false, "DLSS bench: moving box textures");
    return;
  }
  constexpr int N = 9;
  constexpr float v = 4.f, w = 16.f, by0 = 20.25f, by1 = 44.25f;
  const int frames = drep::g_tuning.Load().frames;
  // Interior rows (away from the top and bottom edges, which the vertical jitter moves): the trailing strip. Edge rows:
  // the box's edges parallel to the motion; above / below where it stood in both frames they are uncovered by the jitter
  // alone (nothing is disoccluded there): counted apart.
  auto interior = [&](float y) { return y >= by0 + 1.f && y < by1 - 1.f; };
  auto edgeRow = [&](float y) { return !interior(y) && y >= by0 - 2.f && y < by1 + 2.f; };
  const bool dump = getenv("QV_DLSS_BENCH_DUMP") != nullptr;
  int applied = 0, refMismatch = 0, stripBad = 0, stripRows = 0, outside = 0, repairedTotal = 0, framesWithRepair = 0;
  int edgeAge0 = 0, edgeRepaired = 0, occluderRepaired = 0, edgeMissed = 0;
  float prevX0 = 0.f;
  Frame prev;
  for (int k = 0; k < N; ++k) {
    const float x0 = 6.3f + v * k;
    const Frame fr = Scene(k, x0, by0, x0 + w, by1, v);
    const Result r = RunAfter(ft, fr);
    applied += r.applied;
    if (r.applied && !r.age.empty()) {
      // CPU reference of age 0: the box stood here in the previous frame (behind the background now), not any more
      // (the box's own motion differs from the background's by v >= 0.5: no parallax exemption). Exact in the interior
      // rows; in the edge rows parallel to the motion the age pass may leave out what the jitter alone uncovered (C1:
      // the box beside it moved along that edge, not off the texel), never add a texel the box did not leave.
      for (int y = 0; y < kH; ++y) {
        int rowAge0 = 0;
        for (int x = 0; x < kW; ++x) {
          const int i = y * kW + x;
          const bool ref = prev.z[i] > kObjZ * 0.5f && fr.z[i] < kObjZ * 0.5f;
          const bool got = r.age[i] == 0;
          if (interior(y + 0.5f)) refMismatch += ref != got;
          else if (got && !ref) ++refMismatch;
          else if (ref && !got) ++edgeMissed;
          if (ref != got && dump) printf("    frame %d age-0 %d vs reference %d at %d,%d\n", k, got, ref, x, y);
          if (!got) continue;
          ++rowAge0;
          const bool onStrip = x >= static_cast<int>(prevX0) - 1 && x < static_cast<int>(x0) + 1;  // behind the box
          if (interior(y + 0.5f) && !onStrip) {
            ++stripBad;
            if (dump) printf("    frame %d age 0 off the strip at %d,%d (x0 %.2f prev %.2f)\n", k, x, y, x0, prevX0);
          } else if (!interior(y + 0.5f) && x + 0.5f >= x0 + 1.f && x + 0.5f < x0 + w - v - 1.f) {
            ++edgeAge0;  // above / below where the box stood in both frames: the jitter alone
          }
        }
        if (interior(static_cast<float>(y)) && interior(y + 1.f)) {  // full rows: the strip is the motion's width (+-1)
          ++stripRows;
          if (rowAge0 < v - 1.f || rowAge0 > v + 1.f) {
            ++stripBad;
            if (dump) printf("    frame %d row %d strip width %d\n", k, y, rowAge0);
          }
        }
      }
      // Repaired output: in the interior rows behind the box only, within the window (frames * v; a texel's margin
      // for the jitter); in the edge rows (counted apart) never ahead of the box; nowhere else.
      for (const auto& [px, py] : r.repaired) {
        // The bilinear footprint of the pixel's jittered input position (the texels the blend reads its ages and depth
        // reference from): a box texel in it means the box was the depth reference (with the world as reference, a nearer
        // texel within a render pixel makes the blend give up): the repair acted on the occluder itself.
        const int bx = static_cast<int>(std::floor(px - fr.jx - 0.5f)), by = static_cast<int>(std::floor(py - fr.jy - 0.5f));
        bool anyBox = false;
        for (int k4 = 0; k4 < 4; ++k4) {
          const int tx = std::clamp(bx + (k4 & 1), 0, kW - 1), ty = std::clamp(by + (k4 >> 1), 0, kH - 1);
          anyBox = anyBox || fr.z[ty * kW + tx] > kObjZ * 0.5f;
        }
        if (anyBox) {
          ++occluderRepaired;
          if (dump) printf("    frame %d repair on the box at %.2f,%.2f (box x0 %.2f)\n", k, px, py, x0);
          continue;
        }
        const bool window = px < x0 + 1.f && px >= x0 - v * frames - 2.f;
        bool ok;
        if (interior(py)) {
          ok = window;
        } else if (edgeRow(py)) {
          ok = px >= x0 - v * frames - 2.f && px < x0 + w + 1.f;
          if (px >= x0 + 1.f && px < x0 + w - v - 1.f) {  // where the box stood in both frames: the jitter alone
            ++edgeRepaired;
            if (dump) printf("    frame %d edge repair at %.2f,%.2f (box x0 %.2f)\n", k, px, py, x0);
          }
        } else {
          ok = false;
        }
        outside += !ok;
        if (!ok && dump) printf("    frame %d out-of-window repair at %.2f,%.2f (box x0 %.2f)\n", k, px, py, x0);
      }
      repairedTotal += static_cast<int>(r.repaired.size());
      framesWithRepair += !r.repaired.empty();
    }
    prev = fr;
    prevX0 = x0;
  }
  printf("  DLSS bench moving box (v=%.0f px/frame, %d frames): %d passes, age-0 vs reference mismatches %d, strip "
         "violations %d over %d full rows, repaired output pixels %d (outside the allowed regions %d), frames with a "
         "repair %d; jitter-only edges parallel to the motion: %d age-0 texels, %d repaired output pixels (%d edge texels the "
         "box left not aged 0); repaired output pixels with the box in their footprint: %d\n",
         v, N, applied, refMismatch, stripBad, stripRows, repairedTotal, outside, framesWithRepair, edgeAge0, edgeRepaired,
         edgeMissed, occluderRepaired);
  Check(applied == N - 1, "DLSS bench: moving box, every frame after the first runs the repair passes");
  Check(refMismatch == 0, "DLSS bench: moving box, age 0 exactly where the box stood last frame and no longer stands (edge rows: never more)");
  Check(stripRows > 0 && stripBad == 0, "DLSS bench: moving box, the uncovered strip is behind the box and as wide as the motion (+-1)");
  Check(framesWithRepair == N - 1, "DLSS bench: moving box, the uncovered background is repaired every frame");
  Check(outside == 0, "DLSS bench: moving box, no repaired output pixel ahead of the box or outside its trailing window");
  // Found on 6e8aac7 (252 pixels: the box's texels carried young ages along their own motion and became the blend's
  // depth reference), fixed in b5aa1f8 (a newly covered texel takes no age history): now a check.
  Check(occluderRepaired == 0, "DLSS bench: moving box, no output pixel repaired with the box in its footprint");
  // The edges parallel to the motion flicker with the vertical jitter only: nothing is uncovered there (C1, merged with
  // dlss/repair-quality; before it, 125 output pixels in this scene).
  Check(edgeRepaired == 0 && edgeAge0 == 0, "DLSS bench: moving box, its edges parallel to the motion are not repaired (jitter only)");
  ft.Free();
}

void SubPixelLine() {
  g_gold = "bench.subpixel";
  static int handle;
  Feature ft;
  if (!ft.Make(&handle)) {
    Check(false, "DLSS bench: sub-pixel line textures");
    return;
  }
  constexpr int N = 16;
  int applied = 0, repaired = 0, maxFrame = 0, age0 = 0;
  for (int k = 0; k < N; ++k) {
    // A 0.3-px wide vertical line (a wire, an antenna), static: it is drawn only in the frames whose jitter lands on it.
    const Result r = RunAfter(ft, Scene(k, -10.f, -10.f, -9.f, -9.f, 0.f, 32.35f, 32.65f));
    applied += r.applied;
    age0 += CountAge0(r.age);
    repaired += static_cast<int>(r.repaired.size());
    maxFrame = std::max(maxFrame, static_cast<int>(r.repaired.size()));
  }
  printf("  DLSS bench sub-pixel line (0.3 px, static, %d frames): %d passes, %d age-0 texels, %d repaired output pixels "
         "(max %d in one frame)\n",
         N, applied, age0, repaired, maxFrame);
  Check(applied == N - 1, "DLSS bench: sub-pixel line, every frame after the first runs the repair passes");
  // Before dlss/repair-quality: 1440 output pixels over 16 frames (max 96 in one).
  Check(repaired == 0 && age0 == 0, "DLSS bench: sub-pixel line under jitter, static camera: no output pixel repaired");
  ft.Free();
}

// ---- the injection (drep::Before) ----------------------------------------------------------------------------------
// The scene: an aircraft box [24, 40) x [24, 40) moving (3, -2) over a still background; a bright emitter-mask texel 2 px
// left of it (no depth, no motion of its own); a particle-mask texel 2 px above it; a lone particle texel far from it.
constexpr int kBoxX0 = 24, kBoxX1 = 40, kBoxY0 = 24, kBoxY1 = 40;
constexpr float kBoxMx = 3.f, kBoxMy = -2.f;
constexpr int kEmX = kBoxX0 - 2, kEmY = 30;  // the emitter (a navigation light)
constexpr int kPaX = 30, kPaY = kBoxY0 - 2;  // a wing-vapour texel touching the aircraft
constexpr int kLoneX = 6, kLoneY = 56;       // a flare that left the aircraft
struct InjCase {
  bool lights;  // [DLSS] EdgeRepairLightMotion
  int partThr;  // [DLSS] EdgeRepairParticles (0 off)
};
// The view's masks as fixation_depth.h makes them (fixdepth::EnsureMaskTarget: render target + SRV, cleared): the
// emitter mask R16G16_FLOAT (.x coverage, .y the emitter's own depth, reversed Z as DCS stores it), the alpha-effect
// mask R11G11B10_FLOAT (dmask::kPartMaskFormat: .x attached, .y unknown kind transmittance, 1 = nothing; .z the effect's
// own depth x 2^15, 0 = none). The bench writes their texels.
struct Masks {
  ID3D11Texture2D *lt = nullptr, *pt = nullptr;
  ID3D11RenderTargetView *lrtv = nullptr, *prtv = nullptr;
  ID3D11ShaderResourceView *lsrv = nullptr, *psrv = nullptr;
  bool Make() {
    return fixdepth::EnsureMaskTarget(g_rig.dev, g_rig.c, lt, lrtv, lsrv, kW, kH, 0.f, DXGI_FORMAT_R16G16_FLOAT) &&
           fixdepth::EnsureMaskTarget(g_rig.dev, g_rig.c, pt, prtv, psrv, kW, kH, fixdepth::kPartMaskClear,
                                      static_cast<DXGI_FORMAT>(dmask::kPartMaskFormat));
  }
  void Free() { Rel(lsrv), Rel(lrtv), Rel(lt), Rel(psrv), Rel(prtv), Rel(pt); }
};
uint32_t PartTexel(float attached, float unknown, float ownZ) {
  return SmallFloat(attached, 6) | (SmallFloat(unknown, 6) << 11) | (SmallFloat(ownZ * dmask::kDepthScale, 5) << 22);
}
// The injected motion field (kW x kH x 2), or empty when Before handed DLSS no copy. staleFrame: the masks registered in
// the previous frame of fixation depth (dmask::g_frame moved on): not this evaluation's.
std::vector<float> RunBefore(const InjCase& ic, const Frame& fr, const Masks& mk, bool* handed, bool* restored,
                             bool staleFrame = false) {
  static int handle;
  Feature ft;
  std::vector<float> res;
  *handed = *restored = false;
  if (!ft.Make(&handle)) return res;
  ft.Upload(fr);
  drep::g_on = false, drep::g_injOn = true, drep::g_dead = false, drep::g_injDead = false;
  {
    drep::Tuning t = drep::g_tuning.Load();
    t.injRatio = 300, t.injReach = 64, t.zRatio = 150;
    drep::g_tuning.Store(t);
  }
  dmask::g_lmOn = true, dmask::g_lightOn = ic.lights, dmask::g_pmThr = ic.partThr, dmask::g_glThr = 0;
  // The view's masks as fixation_depth.h registers them: by DLSS's Color input, this frame's (frame id and QPC).
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  dmask::ViewMasks& lm = dmask::g_viewMasks[0];
  lm = dmask::ViewMasks{};
  lm.color = static_cast<const void*>(AsRes(ft.color)), lm.srv = mk.lsrv, lm.psrv = mk.psrv, lm.gsrv = nullptr;
  lm.qpc = q.QuadPart, lm.w = kW, lm.h = kH, lm.vx = lm.vy = 0;
  lm.frame = dmask::g_frame.load() - (staleFrame ? 1u : 0u);
  drep::Saved sv;
  drep::Before(g_rig.c, ft.h, &ft.p, &sv);
  D3D11Res* handedMv = ft.p.r["MotionVectors"];
  *handed = sv.set && handedMv != AsRes(ft.mv);
  if (*handed) res = ReadTex<float>(reinterpret_cast<ID3D11Resource*>(handedMv), kW, kH, 2);
  dlssgold::AddV("bench.inject", res);
  drep::RestoreParams(&ft.p, sv);
  *restored = ft.p.r["MotionVectors"] == AsRes(ft.mv);
  lm = dmask::ViewMasks{};
  drep::ReleaseAll();  // the slot's views of this case's textures go before the textures do
  ft.Free();
  return res;
}

void Injection() {
  Frame fr;
  // The emitter mask (R16G16_FLOAT halves: coverage, the emitter's own depth) and the alpha-effect mask
  // (R11G11B10_FLOAT: attached, unknown kind, the effect's own depth).
  std::vector<uint16_t> lightMask(kW * kH * 2, 0), farLight(kW * kH * 2, 0);
  std::vector<uint32_t> partMask(kW * kH, PartTexel(1.f, 1.f, 0.f)), fxMask(kW * kH, PartTexel(1.f, 1.f, 0.f));
  for (int y = 0; y < kH; ++y)
    for (int x = 0; x < kW; ++x) {
      if (x >= kBoxX0 && x < kBoxX1 && y >= kBoxY0 && y < kBoxY1)
        fr.Px(x, y, 0.2f, kObjZ, kBoxMx, kBoxMy);
      else
        fr.Px(x, y, Bg(x, y), kBgZ, 0.f, 0.f);
    }
  fr.Px(kEmX, kEmY, 8.f, kBgZ, 0.f, 0.f);  // the light: bright, background depth and motion (DCS writes neither)
  const int em = kEmY * kW + kEmX;
  lightMask[em * 2] = Half(1.f), lightMask[em * 2 + 1] = Half(kObjZ);   // a navigation light on the aircraft
  farLight[em * 2] = Half(1.f), farLight[em * 2 + 1] = Half(0.01f);     // a distant light 50x farther than the aircraft
  partMask[kPaY * kW + kPaX] = PartTexel(0.2f, 1.f, 0.f);  // attached (.x), 80 % opaque, no depth of its own
  partMask[kLoneY * kW + kLoneX] = PartTexel(0.2f, 1.f, 0.f);
  // C5: effects of an unknown kind right of the box: one with its own depth at the box's, one without a depth.
  constexpr int kFxX = kBoxX1 + 1, kFxY = 28, kFxNoZY = 34;
  fxMask[kFxY * kW + kFxX] = PartTexel(1.f, 0.2f, kObjZ * 0.98f);
  fxMask[kFxNoZY * kW + kFxX] = PartTexel(1.f, 0.2f, 0.f);
  Masks mk, mkFar, mkFx;
  if (!mk.Make() || !mkFar.Make() || !mkFx.Make()) {
    Check(false, "DLSS bench: injection mask textures (fixdepth::EnsureMaskTarget)");
    mk.Free(), mkFar.Free(), mkFx.Free();
    return;
  }
  g_rig.c->UpdateSubresource(mk.lt, 0, nullptr, lightMask.data(), kW * 4, 0);
  g_rig.c->UpdateSubresource(mk.pt, 0, nullptr, partMask.data(), kW * 4, 0);
  g_rig.c->UpdateSubresource(mkFar.lt, 0, nullptr, farLight.data(), kW * 4, 0);
  g_rig.c->UpdateSubresource(mkFar.pt, 0, nullptr, partMask.data(), kW * 4, 0);
  g_rig.c->UpdateSubresource(mkFx.lt, 0, nullptr, lightMask.data(), kW * 4, 0);
  g_rig.c->UpdateSubresource(mkFx.pt, 0, nullptr, fxMask.data(), kW * 4, 0);
  // The texels whose vector differs from DCS's, and whether each took the box's.
  auto diff = [&](const std::vector<float>& mv, std::vector<std::pair<int, int>>* changed) {
    for (int y = 0; y < kH; ++y)
      for (int x = 0; x < kW; ++x) {
        const int i = y * kW + x;
        if (mv[i * 2] != fr.mv[i * 2] || mv[i * 2 + 1] != fr.mv[i * 2 + 1]) changed->emplace_back(x, y);
      }
  };
  auto isBox = [&](const std::vector<float>& mv, int x, int y) {
    const int i = y * kW + x;
    return mv[i * 2] == kBoxMx && mv[i * 2 + 1] == kBoxMy;
  };
  auto only = [](const std::vector<std::pair<int, int>>& ch, std::initializer_list<std::pair<int, int>> want) {
    if (ch.size() != want.size()) return false;
    for (const auto& w : want)
      if (std::find(ch.begin(), ch.end(), w) == ch.end()) return false;
    return true;
  };
  bool handed = false, restored = false;
  {  // Lights on, particles off: the emitter takes the aircraft's motion, nothing else changes.
    const std::vector<float> mv = RunBefore({true, 0}, fr, mk, &handed, &restored);
    std::vector<std::pair<int, int>> ch;
    if (!mv.empty()) diff(mv, &ch);
    printf("  DLSS bench injection lights only: handed %d, %zu texels changed\n", handed, ch.size());
    Check(handed && restored, "DLSS bench: injection (lights) hands DLSS its copy, RestoreParams puts DCS's vectors back");
    Check(!mv.empty() && isBox(mv, kEmX, kEmY), "DLSS bench: an emitter-mask texel beside a nearer object takes the object's motion");
    Check(only(ch, {{kEmX, kEmY}}), "DLSS bench: injection (lights only): no other texel's vector changes (particles off)");
  }
  {  // C3: the emitter's own depth 50x farther than the nearer object beside it (beyond the factor 4): DCS's vector.
    const std::vector<float> mv = RunBefore({true, 0}, fr, mkFar, &handed, &restored);
    std::vector<std::pair<int, int>> ch;
    if (!mv.empty()) diff(mv, &ch);
    Check(handed && ch.empty(), "DLSS bench: an emitter far behind the nearer object beside it (own depth 50x) keeps DCS's vector");
  }
  {  // Lights off, particles on (flags 256 | 64): only the particle touching the aircraft.
    const std::vector<float> mv = RunBefore({false, 25}, fr, mk, &handed, &restored);
    std::vector<std::pair<int, int>> ch;
    if (!mv.empty()) diff(mv, &ch);
    printf("  DLSS bench injection particles only: handed %d, %zu texels changed\n", handed, ch.size());
    Check(handed && restored, "DLSS bench: injection (particles only) hands DLSS its copy and puts DCS's back");
    Check(!mv.empty() && !isBox(mv, kEmX, kEmY) && mv[(kEmY * kW + kEmX) * 2] == 0.f,
          "DLSS bench: with the lights off (flag 256) the emitter-mask texel keeps DCS's vector");
    Check(!mv.empty() && isBox(mv, kPaX, kPaY), "DLSS bench: particles only, a particle texel touching the aircraft takes its motion");
    Check(only(ch, {{kPaX, kPaY}}),
          "DLSS bench: particles only inject on particle-mask texels only (the lone particle away from objects keeps its own)");
  }
  {  // Lights and particles on: both.
    const std::vector<float> mv = RunBefore({true, 25}, fr, mk, &handed, &restored);
    std::vector<std::pair<int, int>> ch;
    if (!mv.empty()) diff(mv, &ch);
    Check(handed && only(ch, {{kEmX, kEmY}, {kPaX, kPaY}}) && isBox(mv, kEmX, kEmY) && isBox(mv, kPaX, kPaY),
          "DLSS bench: lights and particles on: the emitter and the touching particle, nothing else");
  }
  {  // C5, lights off: an unknown-kind effect with its own depth beside the box takes its motion; one without keeps DCS's.
    const std::vector<float> mv = RunBefore({false, 25}, fr, mkFx, &handed, &restored);
    std::vector<std::pair<int, int>> ch;
    if (!mv.empty()) diff(mv, &ch);
    printf("  DLSS bench injection effect depth: handed %d, %zu texels changed\n", handed, ch.size());
    Check(handed && only(ch, {{kFxX, kFxY}}) && isBox(mv, kFxX, kFxY),
          "DLSS bench C5: an unknown-kind effect with its own depth (R11G11B10 mask .z) takes the box's motion; one without keeps DCS's");
  }
  {  // Lights off, no alpha-effect or glass mask: nothing to inject, DCS's vectors stay (no copy handed).
    RunBefore({false, 0}, fr, mk, &handed, &restored);
    Check(!handed && restored, "DLSS bench: lights off and no particle / glass mask: DLSS keeps DCS's vectors");
  }
  {  // Masks of the previous frame (frame id): not this evaluation's, so no particle mask: DCS's vectors stay.
    RunBefore({false, 25}, fr, mk, &handed, &restored, true);
    Check(!handed && restored, "DLSS bench: masks registered in another frame (frame id) are not used");
  }
  mk.Free(), mkFar.Free(), mkFx.Free();
}

// ---- B1 (review 2026-12-01 PM): the replays themselves (fixation_depth.h LightMaskDraw / LightReplayBegin / End) -------
// DCS's draws issued on WARP as FD_DRAW_BODY issues them (its draw, then the replays): a vapour quad of an unknown kind
// (premultiplied, no GS / HS: the green channel, 80 % opaque) at reversed Z 0.01 in TransparentPass, then the cockpit
// glass (ONE / SRC1_COLOR, transmittance 0.5) at Z 0.9 over part of it in TransparentCockpitPass. The vapour's texel under
// the glass must keep the vapour's own depth and transmittance in the alpha-effect mask (the glass is recorded in its
// own mask only); with the effects off and the glass on, no alpha-effect mask is made at all.
void STDMETHODCALLTYPE BenchOmSet(ID3D11DeviceContext* c, UINT n, ID3D11RenderTargetView* const* r, ID3D11DepthStencilView* d) {
  c->OMSetRenderTargets(n, r, d);
}
void ReplayGlassOverVapour() {
  ID3D11Device* dev = g_rig.dev;
  ID3D11DeviceContext* c = g_rig.c;
  // A quad [x0, x1) x [y0, y1) in render pixels at reversed Z z (VS b0), 6 vertices: not a compose (IsComposeDraw).
  static const char kVs[] =
      "cbuffer R : register(b0) { float4 rect; float4 zz; };\n"
      "float4 main(uint id : SV_VertexID) : SV_Position {\n"
      "  const float2 c[6] = {float2(0,0), float2(1,0), float2(0,1), float2(1,0), float2(1,1), float2(0,1)};\n"
      "  float2 p = lerp(rect.xy, rect.zw, c[id]) / float2(64.0, 64.0);\n"
      "  return float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, zz.x, 1.0); }\n";
  static const char kVapourPs[] = "float4 main(float4 p : SV_Position) : SV_Target { return float4(0.5, 0.5, 0.5, 0.2); }\n";
  static const char kGlassPs[] =
      "struct O { float4 c : SV_Target0; float4 t : SV_Target1; };\n"
      "O main(float4 p : SV_Position) { O o; o.c = float4(0.1, 0.1, 0.1, 0.5); o.t = float4(0.5, 0.5, 0.5, 0.5); return o; }\n";
  ID3DBlob *vsB = nullptr, *vpB = nullptr, *gpB = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader *vapPs = nullptr, *glassPs = nullptr;
  ID3D11Buffer* cb = nullptr;
  ID3D11BlendState *vapBs = nullptr, *glassBs = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  ID3D11Texture2D* rt = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  bool ok = Compile(kVs, sizeof(kVs) - 1, "vs_5_0", &vsB) &&
            Compile(kVapourPs, sizeof(kVapourPs) - 1, "ps_5_0", &vpB) &&
            Compile(kGlassPs, sizeof(kGlassPs) - 1, "ps_5_0", &gpB);
  ok = ok && SUCCEEDED(dev->CreateVertexShader(vsB->GetBufferPointer(), vsB->GetBufferSize(), nullptr, &vs)) &&
       SUCCEEDED(dev->CreatePixelShader(vpB->GetBufferPointer(), vpB->GetBufferSize(), nullptr, &vapPs)) &&
       SUCCEEDED(dev->CreatePixelShader(gpB->GetBufferPointer(), gpB->GetBufferSize(), nullptr, &glassPs));
  if (ok) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 32, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_BLEND_DESC b{};
    D3D11_RENDER_TARGET_BLEND_DESC& t = b.RenderTarget[0];
    t.BlendEnable = TRUE, t.BlendOp = t.BlendOpAlpha = D3D11_BLEND_OP_ADD, t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    t.SrcBlend = D3D11_BLEND_ONE, t.DestBlend = D3D11_BLEND_SRC_ALPHA, t.SrcBlendAlpha = D3D11_BLEND_ZERO,
    t.DestBlendAlpha = D3D11_BLEND_SRC_ALPHA;  // ParticleSystem2's premultiplied blend
    D3D11_BLEND_DESC g = b;
    g.RenderTarget[0].DestBlend = D3D11_BLEND_SRC1_COLOR, g.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE,
    g.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;  // glass_material.fx's enableGlassAlphaBlend
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID, rd.CullMode = D3D11_CULL_NONE, rd.DepthClipEnable = TRUE;
    rt = MakeTex(DXGI_FORMAT_R16G16B16A16_FLOAT, kW, kH, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, nullptr, 0);
    ok = rt && SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &cb)) && SUCCEEDED(dev->CreateBlendState(&b, &vapBs)) &&
         SUCCEEDED(dev->CreateBlendState(&g, &glassBs)) && SUCCEEDED(dev->CreateRasterizerState(&rd, &rs)) &&
         SUCCEEDED(dev->CreateRenderTargetView(rt, nullptr, &rtv));
  }
  Rel(vsB), Rel(vpB), Rel(gpB);
  if (!ok) {
    Check(false, "DLSS bench B1: the replay scene's shaders and states (WARP)");
  } else {
    namespace fd = fixdepth;
    // Fixation depth's render-thread state as a transparent pass of HMD view 0 sets it (restored afterwards).
    ID3D11Device* const dev0 = fd::g_s.dev;
    ID3D11DeviceContext* const ctx0 = fd::g_s.ctx;
    const uint64_t frame0 = fd::g_s.frame;
    const fd::OmFn om0 = fd::g_omOrig;
    const bool fxOn0 = dmask::g_fxOn.load();
    fd::g_s.dev = dev, fd::g_s.ctx = c, fd::g_s.frame = 77;
    fd::g_omOrig = &BenchOmSet;
    fd::g_lmView = 0, fd::g_lmBroken = false, fd::g_lmDecal = false;
    dmask::g_lmOn = true, dmask::g_emOn = false, dmask::g_fxOn = true;
    const D3D11_VIEWPORT vp{0.f, 0.f, static_cast<float>(kW), static_cast<float>(kH), 0.f, 1.f};
    c->RSSetViewports(1, &vp);
    c->RSSetState(rs);
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs, nullptr, 0);
    c->VSSetConstantBuffers(0, 1, &cb);
    c->OMSetRenderTargets(1, &rtv, nullptr);
    // DCS's draw, then the replays exactly as FD_DRAW_BODY issues them.
    auto draw = [&](bool cockpit, ID3D11BlendState* bs, ID3D11PixelShader* ps, float x0, float y0, float x1, float y1, float z) {
      if (fd::g_lmCockpit != cockpit) fd::LightTargetDrop();  // a pass boundary
      fd::g_lmCockpit = cockpit;
      const float r[8] = {x0, y0, x1, y1, z, 0.f, 0.f, 0.f};
      c->UpdateSubresource(cb, 0, nullptr, r, 0, 0);
      c->OMSetBlendState(bs, nullptr, 0xffffffffu);
      c->PSSetShader(ps, nullptr, 0);
      fd::LightMaskDraw(fd::fdexport::kDkDraw, 6);
      c->Draw(6, 0);
      if (fd::g_lmReplay && fd::LightReplayBegin()) {
        c->Draw(6, 0);
        fd::LightReplayEnd();
        if (fd::g_lmDepthNext && fd::LightReplayBegin()) {
          c->Draw(6, 0);
          fd::LightReplayEnd();
        }
      }
      fd::g_lmReplay = false, fd::g_lmDepthNext = false;
    };
    constexpr float kVapZ = 0.01f, kGlassZ = 0.9f;
    constexpr int kInX = 30, kInY = 30, kOutX = 12, kOutY = 30;  // vapour under the glass / vapour outside it
    // 1. Effects and glass on: the vapour [8, 48) x [8, 48), the glass [24, 56) x [24, 56) over part of it.
    dmask::g_pmThr = 25, dmask::g_glThr = 25;
    draw(false, vapBs, vapPs, 8.f, 8.f, 48.f, 48.f, kVapZ);
    const uint64_t gm0 = dmask::g_gmDraws.load();
    draw(true, glassBs, glassPs, 24.f, 24.f, 56.f, 56.f, kGlassZ);
    const bool glassReplayed = dmask::g_gmDraws.load() == gm0 + 1;
    std::vector<uint32_t> pm;
    std::vector<uint8_t> gm;
    if (fd::g_pmTex[0]) pm = ReadTex<uint32_t>(fd::g_pmTex[0], kW, kH, 1);
    if (fd::g_gmTex[0]) gm = ReadTex<uint8_t>(fd::g_gmTex[0], kW, kH, 1);
    dlssgold::AddV("bench.replay", pm), dlssgold::AddV("bench.replay", gm);
    auto texel = [&](int x, int y, float* tx, float* ty, float* z) {
      const uint32_t b = pm[static_cast<size_t>(y) * kW + x];
      *tx = SmallFloatValue(b & 2047u, 6), *ty = SmallFloatValue((b >> 11) & 2047u, 6);
      *z = SmallFloatValue(b >> 22, 5) / dmask::kDepthScale;
    };
    float inX = 0, inY = 0, inZ = 0, outX = 0, outY = 0, outZ = 0;
    if (!pm.empty()) texel(kInX, kInY, &inX, &inY, &inZ), texel(kOutX, kOutY, &outX, &outY, &outZ);
    printf("  DLSS bench B1 replays: vapour under the glass: transmittance %.3f / %.3f, depth %.5f; outside: %.3f / %.3f, depth "
           "%.5f; glass mask there %d / 255, glass replayed %d\n",
           inX, inY, inZ, outX, outY, outZ, gm.empty() ? -1 : gm[kInY * kW + kInX], glassReplayed);
    Check(!pm.empty() && std::fabs(outY - 0.2f) < 0.01f && std::fabs(outZ / kVapZ - 1.f) < 0.03f,
          "DLSS bench B1: the vapour's replays write its transmittance (green 0.2) and its own depth into the alpha-effect mask");
    Check(!pm.empty() && std::fabs(inY - 0.2f) < 0.01f && inX == 1.f && std::fabs(inZ / kVapZ - 1.f) < 0.03f,
          "DLSS bench B1: the cockpit glass over a vapour texel changes neither its depth nor its transmittance in the "
          "alpha-effect mask");
    Check(glassReplayed && !gm.empty() && std::abs(static_cast<int>(gm[kInY * kW + kInX]) - 128) <= 1 &&
              gm[kOutY * kW + kOutX] == 255,
          "DLSS bench B1: the glass is recorded in its own mask (transmittance 0.5 under it, 1 beside it)");
    // 2. Effects off, glass on: the glass alone never makes an alpha-effect mask.
    fd::LightMaskRelease();
    fd::LightTargetDrop();
    dmask::g_pmThr = 0;
    draw(true, glassBs, glassPs, 24.f, 24.f, 56.f, 56.f, kGlassZ);
    const bool noPm = !fd::g_pmTex[0] && !fd::g_pmTex[1] && !fd::g_pmTex[2] && !fd::g_pmTex[3];
    Check(noPm && fd::g_gmTex[0] != nullptr, "DLSS bench B1: glass on, effects off -> the glass mask only, no alpha-effect mask");
    // Everything back: the masks released (under their lock), the replay target dropped, the globals restored.
    c->ClearState();
    fd::LightMaskRelease();
    fd::LightTargetDrop();
    fd::g_lmCockpit = false, fd::g_lmView = -1;
    fd::g_s.dev = dev0, fd::g_s.ctx = ctx0, fd::g_s.frame = frame0;
    fd::g_omOrig = om0;
    dmask::g_fxOn = fxOn0;
    for (dmask::ViewMasks& lm : dmask::g_viewMasks) lm = dmask::ViewMasks{};
  }
  Rel(rtv), Rel(rt), Rel(rs), Rel(glassBs), Rel(vapBs), Rel(cb), Rel(glassPs), Rel(vapPs), Rel(vs);
}

// ---- the light clamp's emitter gate (A3 / B2 / C2, 2026-12-01) ------------------------------------------------------
// The repair alone (lights not injected), static camera, DLSS's output bright everywhere (20: above every cap but the
// emitter's). The emitter mask (made as fixation_depth.h makes it) covers a lit navigation light at (kGlX, kGlY) and a
// glazing area at the world's brightness. Frames: 0 seeds; 1 mask found; 2 the mask missed (not registered this frame);
// 3 the emitter coverage not drawn (g_emOn off: no mask expected). The clamp acts only within the light's footprint
// while the mask is expected, also in the missed frame (its emitter age 1); never over the glazing; everywhere when
// ungated.
void EmitterGate() {
  g_gold = "bench.emittergate";
  static int handle;
  Feature ft;
  Masks mk;
  if (!ft.Make(&handle) || !mk.Make()) {
    Check(false, "DLSS bench: emitter gate textures");
    ft.Free(), mk.Free();
    return;
  }
  constexpr int kGlX = 12, kGlY = 12, kGzX0 = 30, kGzX1 = 52, kGzY0 = 30, kGzY1 = 52;
  Frame fr;
  std::vector<uint16_t> mask(kW * kH * 2, 0);
  for (int y = 0; y < kH; ++y)
    for (int x = 0; x < kW; ++x) {
      fr.Px(x, y, Bg(x, y), kBgZ, 0.f, 0.f);
      if (x >= kGzX0 && x < kGzX1 && y >= kGzY0 && y < kGzY1) {  // the canopy: the world behind it, tinted to 0.4
        fr.Px(x, y, 0.4f, kBgZ, 0.f, 0.f);
        mask[(y * kW + x) * 2] = Half(1.f), mask[(y * kW + x) * 2 + 1] = Half(0.9f);
      }
    }
  fr.Px(kGlX, kGlY, 8.f, kBgZ, 0.f, 0.f);
  mask[(kGlY * kW + kGlX) * 2] = Half(1.f), mask[(kGlY * kW + kGlX) * 2 + 1] = Half(kObjZ);
  g_rig.c->UpdateSubresource(mk.lt, 0, nullptr, mask.data(), kW * 4, 0);
  ft.outFill = 20.f;
  drep::g_on = true, drep::g_injOn = false, dmask::g_lightOn = false, dmask::g_lmOn = true;
  // Output pixels below the fill (clamped): near the light (render position within 3 px), over the glazing, elsewhere.
  struct Count {
    int nearLight = 0, glazing = 0, other = 0;
  };
  auto run = [&](bool registered, bool emOn, Result* res) {
    dmask::g_emOn = emOn;
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    dmask::ViewMasks& lm = dmask::g_viewMasks[0];
    lm = dmask::ViewMasks{};
    if (registered) {
      lm.color = static_cast<const void*>(AsRes(ft.color)), lm.srv = mk.lsrv, lm.qpc = q.QuadPart, lm.w = kW, lm.h = kH;
      lm.frame = dmask::g_frame.load();
    }
    *res = RunAfter(ft, fr);
    lm = dmask::ViewMasks{};
    Count c;
    const std::vector<float> o = ReadTex<float>(ft.out, kOW, kOH, 4);
    for (int y = 0; y < kOH && !o.empty(); ++y)
      for (int x = 0; x < kOW; ++x) {
        if (o[(static_cast<size_t>(y) * kOW + x) * 4] >= 20.f) continue;
        const float px = (x + 0.5f) * kW / static_cast<float>(kOW), py = (y + 0.5f) * kH / static_cast<float>(kOH);
        if (std::fabs(px - (kGlX + 0.5f)) <= 3.f && std::fabs(py - (kGlY + 0.5f)) <= 3.f) ++c.nearLight;
        else if (px >= kGzX0 - 2 && px < kGzX1 + 2 && py >= kGzY0 - 2 && py < kGzY1 + 2) ++c.glazing;
        else ++c.other;
      }
    return c;
  };
  Result r0, r1, r2, r3;
  run(true, true, &r0);
  const Count c1 = run(true, true, &r1), c2 = run(false, true, &r2), c3 = run(true, false, &r3);
  const int gl = kGlY * kW + kGlX;
  int glazeAged = 0;
  for (int y = kGzY0; y < kGzY1 && !r1.emitterAge.empty(); ++y)
    for (int x = kGzX0; x < kGzX1; ++x) glazeAged += r1.emitterAge[y * kW + x] < drep::kEmitterWindow;
  printf("  DLSS bench emitter gate: mask found: %d clamped near the light, %d over the glazing, %d elsewhere (glazing texels "
         "with an emitter age %d); mask missed: %d / %d / %d; no mask expected: %d / %d / %d\n",
         c1.nearLight, c1.glazing, c1.other, glazeAged, c2.nearLight, c2.glazing, c2.other, c3.nearLight, c3.glazing, c3.other);
  Check(r1.applied && !r1.emitterAge.empty() && r1.emitterAge[gl] == 0 && glazeAged == 0,
        "DLSS bench C2: the age pass starts an emitter age on the lit light only, not on the glazing in the mask");
  Check(c1.nearLight > 0 && c1.glazing == 0 && c1.other == 0,
        "DLSS bench: with the mask the light clamp acts at the light only (not over the glazing, not elsewhere)");
  Check(r2.applied && !r2.emitterAge.empty() && r2.emitterAge[gl] == 1 && c2.nearLight > 0 && c2.glazing == 0 && c2.other == 0,
        "DLSS bench B2: a frame whose mask was missed keeps the clamp gated (emitter age 1 at the light, nothing elsewhere)");
  Check(r3.applied && c3.other > 0 && c3.glazing > 0,
        "DLSS bench: without the emitter coverage drawn (no mask expected) the clamp is ungated (the scene discriminates)");
  ft.outFill = 0.f;
  drep::ReleaseAll();
  ft.Free(), mk.Free();
  RepairDefaults();
}

// ---- the injection's neighbour pick through drep::Before (C2-C6, D1 / D2) ------------------------------------------------
// One row of a view (kIW x kIH scene) as the injection reads it: depth, DCS's motion, colour, the emitter mask (.x
// coverage, .y the emitter's own depth), the alpha-effect mask (.x attached, .y unknown kind transmittance, .z the
// effect's own depth x kDepthScale) and the glass mask. The view's render width is the test's (the reach scales with
// it: InjectReach); beyond the scene every texture repeats its last column, so the shader reads what a clamp to the
// scene's edge reads.
constexpr int kIW = 64, kIH = 16;
struct IScene {
  std::vector<float> z, mv, light, part, glass, col;
  IScene() : z(kIW * kIH, 1e-4f), mv(kIW * kIH * 2), light(kIW * kIH * 2, 0.f), part(kIW * kIH * 4, 1.f), glass(kIW * kIH, 1.f), col(kIW * kIH * 4, 0.1f) {
    for (int i = 0; i < kIW * kIH; ++i) mv[2 * i] = 0.5f, mv[2 * i + 1] = 0.f;  // camera-only background motion
    for (int i = 0; i < kIW * kIH; ++i) part[4 * i + 2] = part[4 * i + 3] = 0.f;
  }
  static int I(int x, int y) { return y * kIW + x; }
  void Obj(int x, int y, float zz, float mx, float my) { z[I(x, y)] = zz, mv[2 * I(x, y)] = mx, mv[2 * I(x, y) + 1] = my; }
  // An alpha effect at (x, y): ch 0 attached, 1 unknown kind; its transmittance and own depth (reversed Z, 0 = none).
  void Fx(int x, int y, int ch, float t, float ownZ) { part[4 * I(x, y) + ch] = t, part[4 * I(x, y) + 2] = ownZ * dmask::kDepthScale; }
};
// A scene texture widened to w columns (the last column repeated).
std::vector<float> Widen(const std::vector<float>& v, int comps, int w) {
  std::vector<float> o(static_cast<size_t>(w) * kIH * comps);
  for (int y = 0; y < kIH; ++y)
    for (int x = 0; x < w; ++x)
      for (int c = 0; c < comps; ++c) o[(static_cast<size_t>(y) * w + x) * comps + c] = v[(y * kIW + std::min(x, kIW - 1)) * comps + c];
  return o;
}
enum InjMasks { kAllMasks, kEmitterMaskOnly, kNoMask };
// The injected motion of the scene's kIW x kIH texels (2 floats each) through drep::Before at render width w; -999 where
// Before handed DLSS no copy.
std::vector<float> InjectThroughBefore(const IScene& sc, int w = static_cast<int>(drep::kReachRefWidth), InjMasks masks = kAllMasks,
                                       int injRatio = 300) {
  static int handle;
  std::vector<float> res(kIW * kIH * 2, -999.f);
  const std::vector<float> col = Widen(sc.col, 4, w), z = Widen(sc.z, 1, w), mv = Widen(sc.mv, 2, w), light = Widen(sc.light, 2, w),
                           part = Widen(sc.part, 4, w), glass = Widen(sc.glass, 1, w);
  ID3D11Texture2D* tc = MakeTex(DXGI_FORMAT_R32G32B32A32_FLOAT, w, kIH, D3D11_BIND_SHADER_RESOURCE, col.data(), w * 16);
  ID3D11Texture2D* tz = MakeTex(DXGI_FORMAT_R32_FLOAT, w, kIH, D3D11_BIND_SHADER_RESOURCE, z.data(), w * 4);
  ID3D11Texture2D* tm = MakeTex(DXGI_FORMAT_R32G32_FLOAT, w, kIH, D3D11_BIND_SHADER_RESOURCE, mv.data(), w * 8);
  ID3D11ShaderResourceView* ls = SrvOf(DXGI_FORMAT_R32G32_FLOAT, w, kIH, light.data(), w * 8);
  ID3D11ShaderResourceView* ps = SrvOf(DXGI_FORMAT_R32G32B32A32_FLOAT, w, kIH, part.data(), w * 16);
  ID3D11ShaderResourceView* gs = SrvOf(DXGI_FORMAT_R32_FLOAT, w, kIH, glass.data(), w * 4);
  if (tc && tz && tm && ls && ps && gs) {
    drep::RememberSizes(&handle, w, kIH, w, kIH, drep::kNgxCreateDepthInverted);
    BenchParam p;
    p.u["DLSS.Render.Subrect.Dimensions.Width"] = w, p.u["DLSS.Render.Subrect.Dimensions.Height"] = kIH;
    for (const char* k : {"DLSS.Input.Color.Subrect.Base.X", "DLSS.Input.Color.Subrect.Base.Y", "DLSS.Input.MV.Subrect.Base.X",
                          "DLSS.Input.MV.Subrect.Base.Y", "DLSS.Input.Depth.Subrect.Base.X", "DLSS.Input.Depth.Subrect.Base.Y"})
      p.u[k] = 0u;
    p.r["Color"] = AsRes(tc), p.r["MotionVectors"] = AsRes(tm), p.r["Depth"] = AsRes(tz);
    drep::g_on = false, drep::g_injOn = true, drep::g_dead = false, drep::g_injDead = false;
    drep::Tuning t = drep::g_tuning.Load();
    t.injRatio = injRatio, t.injReach = 64, t.zRatio = 150;
    drep::g_tuning.Store(t);
    dmask::g_lmOn = true, dmask::g_lightOn = true, dmask::g_pmThr = 25, dmask::g_glThr = 10;
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    dmask::ViewMasks& vm = dmask::g_viewMasks[0];
    vm = dmask::ViewMasks{};
    if (masks != kNoMask) {
      vm.color = static_cast<const void*>(AsRes(tc)), vm.srv = ls;
      if (masks == kAllMasks) vm.psrv = ps, vm.gsrv = gs;
      vm.qpc = q.QuadPart, vm.w = static_cast<uint32_t>(w), vm.h = kIH, vm.frame = dmask::g_frame.load();
    }
    drep::Saved sv;
    drep::Before(g_rig.c, &handle, &p, &sv);
    D3D11Res* handed = p.r["MotionVectors"];
    if (sv.set && handed != AsRes(tm)) {
      const std::vector<float> o = ReadTex<float>(reinterpret_cast<ID3D11Resource*>(handed), w, kIH, 2);
      for (int y = 0; y < kIH && !o.empty(); ++y)
        memcpy(&res[static_cast<size_t>(y) * kIW * 2], &o[static_cast<size_t>(y) * w * 2], sizeof(float) * kIW * 2);
    }
    drep::RestoreParams(&p, sv);
    vm = dmask::ViewMasks{};
    drep::ReleaseAll();
    for (drep::Sizes& s : drep::g_sizes)
      if (s.h == &handle) s = drep::Sizes{};
  }
  Rel(gs), Rel(ps), Rel(ls), Rel(tm), Rel(tz), Rel(tc);
  dlssgold::AddV("parts.injwarp", res);  // (the hash the injection shader's former direct-dispatch test fed)
  return res;
}
bool Is(const std::vector<float>& o, int x, int y, float mx, float my) {
  const float* v = &o[2 * (y * kIW + x)];
  return std::fabs(v[0] - mx) < 1e-4f && std::fabs(v[1] - my) < 1e-4f;
}

void InjectionPick() {
  {
    ID3DBlob* code = nullptr;
    Check(Compile(::dmask::kLmPsSrc, sizeof(::dmask::kLmPsSrc) - 1, "ps_5_0", &code), "DLSS masks: the emitter mask's PS compiles from HLSL (ps_5_0)");
    Rel(code);
    Check(Compile(::dmask::kFxDepthPsSrc, sizeof(::dmask::kFxDepthPsSrc) - 1, "ps_5_0", &code),
          "DLSS masks C5: the alpha effects' depth PS compiles from HLSL (ps_5_0)");
    Rel(code);
  }
  const int y = 8;
  {  // C4: a light at 100 m-ish (z 0.01); a canopy strut at r 1 (z 0.5), its aircraft at r 4 (z 0.0105).
    IScene sc;
    const int p = 20;
    sc.col[4 * sc.I(p, y)] = sc.col[4 * sc.I(p, y) + 1] = sc.col[4 * sc.I(p, y) + 2] = 10.f;
    sc.light[2 * sc.I(p, y)] = 1.f, sc.light[2 * sc.I(p, y) + 1] = 0.01f;
    sc.Obj(p + 1, y, 0.5f, 9.f, 9.f);
    sc.Obj(p + 4, y, 0.0105f, 3.f, 1.f);
    std::vector<float> o = InjectThroughBefore(sc);
    Check(Is(o, p, y, 3.f, 1.f), "DLSS injection C4: the light takes its aircraft's motion (depth closest), not the nearer strut's");
    Check(Is(o, 40, y, 0.5f, 0.f), "DLSS injection: a background texel keeps DCS's motion");
    sc.light[2 * sc.I(p, y) + 1] = 0.f;  // no emitter depth: the first nearer texel
    o = InjectThroughBefore(sc);
    Check(Is(o, p, y, 9.f, 9.f), "DLSS injection C4: without the emitter's depth the first nearer texel");
    sc.light[2 * sc.I(p, y) + 1] = 0.01f;  // only the strut near: 50x the light's depth, refused
    sc.Obj(p + 4, y, 1e-4f, 0.5f, 0.f);
    o = InjectThroughBefore(sc);
    Check(Is(o, p, y, 0.5f, 0.f), "DLSS injection C4: a nearer texel far from the light's depth (strut, 50x) is not its object");
  }
  {  // C2: vapour over the sky, its aircraft 16 px along the mask.
    IScene sc;
    const int p = 20;
    for (int x = p; x < p + 16; ++x) sc.Fx(x, y, 0, 0.5f, 0.f);  // attached, 50 % opaque, no depth
    sc.Obj(p + 16, y, 0.01f, 3.f, 1.f);
    std::vector<float> o = InjectThroughBefore(sc);
    Check(Is(o, p, y, 3.f, 1.f), "DLSS injection C2: an attached effect reaches its aircraft 16 px along the mask");
    for (int x = p; x < p + 16; ++x) sc.Fx(x, y, 0, 1.f, 0.f), sc.Fx(x, y, 1, 0.5f, 0.0105f);  // unknown kind, own depth
    o = InjectThroughBefore(sc);
    Check(Is(o, p, y, 0.5f, 0.f) && Is(o, p + 8, y, 3.f, 1.f) && Is(o, p + 12, y, 3.f, 1.f),
          "DLSS injection C2: an effect of an unknown kind reaches 8 px only (keeps DCS's motion 16 px away, takes it 8 and 4 px away)");
    // C6: at the periphery's width (604 px) the short reach is 4 px: 8 px away keeps DCS's motion, 4 px away takes it.
    o = InjectThroughBefore(sc, 604);
    Check(Is(o, p + 8, y, 0.5f, 0.f) && Is(o, p + 12, y, 3.f, 1.f),
          "DLSS injection C6: at the periphery's width the unknown kind's reach is 4 px (8 px away stays, 4 px away takes it)");
    for (int x = p; x < p + 16; ++x) sc.Fx(x, y, 1, 0.5f, 0.f);  // C5: unknown kind without its own depth
    o = InjectThroughBefore(sc);
    Check(Is(o, p + 12, y, 0.5f, 0.f) && Is(o, p + 15, y, 0.5f, 0.f),
          "DLSS injection C5: an effect of an unknown kind without its own depth keeps DCS's motion");
    for (int x = p; x < p + 16; ++x) sc.Fx(x, y, 1, 1.f, 0.f);  // a world effect: not in the mask
    o = InjectThroughBefore(sc);
    Check(Is(o, p + 12, y, 0.5f, 0.f), "DLSS injection C2: a world-anchored effect (not replayed) keeps DCS's motion");
  }
  {  // C5: alpha effects carry their own depth: a canopy strut (z 0.5) right beside vapour at z 0.01, its aircraft 8 px on.
    IScene sc;
    const int p = 20;
    sc.Obj(p - 1, y, 0.5f, 9.f, 9.f);
    for (int x = p; x < p + 8; ++x) sc.Fx(x, y, 0, 0.5f, 0.01f);
    sc.Obj(p + 8, y, 0.0101f, 3.f, 1.f);
    std::vector<float> o = InjectThroughBefore(sc);
    Check(Is(o, p, y, 3.f, 1.f), "DLSS injection C5: attached vapour with its depth takes its aircraft's motion, not the strut's beside it");
    for (int x = p; x < p + 8; ++x) sc.Fx(x, y, 0, 0.5f, 0.f);
    o = InjectThroughBefore(sc);
    Check(Is(o, p, y, 9.f, 9.f), "DLSS injection C5: the same vapour without a depth takes the first nearer texel");
    // An effect of an unknown kind (smoke at z 0.01) beside the cockpit frame only (z 0.5, 50x nearer): DCS's motion.
    IScene sk;
    sk.Obj(p + 1, y, 0.5f, 9.f, 9.f);
    sk.Fx(p, y, 1, 0.5f, 0.01f);
    o = InjectThroughBefore(sk);
    Check(Is(o, p, y, 0.5f, 0.f), "DLSS injection C5: smoke of an unknown kind never takes the cockpit frame beside it");
    sk.Obj(p + 1, y, 0.0111f, 3.f, 1.f);  // an aircraft at the smoke's depth instead (x 1.11)
    o = InjectThroughBefore(sk);
    Check(Is(o, p, y, 3.f, 1.f), "DLSS injection C5: an effect of an unknown kind takes an object at its own depth");
  }
  {  // C4: a taxi light near the ground: the ground behind it at z 0.009, the light at 0.01, its aircraft at 0.0101
    // (1.12x nearer than the ground: below EdgeRepairDepthRatio's 1.5x).
    IScene sc;
    for (float& zz : sc.z) zz = 0.009f;
    const int p = 20;
    sc.col[4 * sc.I(p, y)] = sc.col[4 * sc.I(p, y) + 1] = sc.col[4 * sc.I(p, y) + 2] = 10.f;
    sc.light[2 * sc.I(p, y)] = 1.f, sc.light[2 * sc.I(p, y) + 1] = 0.01f;
    sc.Obj(p + 2, y, 0.0101f, 3.f, 1.f);
    sc.Obj(p - 2, y, 0.0092f, 0.7f, 0.f);  // ground slightly nearer (1.02x): not an object
    std::vector<float> o = InjectThroughBefore(sc);
    Check(Is(o, p, y, 3.f, 1.f), "DLSS injection C4: a light near the ground takes its aircraft's motion (log2 window + 1.05x)");
    sc.light[2 * sc.I(p, y) + 1] = 0.f;  // no emitter depth: the 1.5x rule alone
    o = InjectThroughBefore(sc);
    Check(Is(o, p, y, 0.5f, 0.f), "DLSS injection C4: without the light's depth only the 1.5x rule (DCS's motion here)");
    sc.light[2 * sc.I(p, y) + 1] = 0.02f;  // the light 2x nearer than the aircraft: outside the 0.5 window, below 1.5x
    o = InjectThroughBefore(sc);
    Check(Is(o, p, y, 0.5f, 0.f), "DLSS injection C4: a neighbour outside the log2 0.5 window and not 1.5x nearer is refused");
  }
  {  // D1 / D2: the exact mask's lit test is a fixed kLitRatio; EdgeRepairInject tunes the fallback only.
    IScene sc;
    const int p = 20;
    sc.col[4 * sc.I(p, y)] = sc.col[4 * sc.I(p, y) + 1] = sc.col[4 * sc.I(p, y) + 2] = 0.2f;  // 2x its ring (0.1)
    sc.light[2 * sc.I(p, y)] = 1.f, sc.light[2 * sc.I(p, y) + 1] = 0.f;
    sc.Obj(p + 1, y, 0.5f, 3.f, 1.f);
    const int w = static_cast<int>(drep::kReachRefWidth);
    Check(Is(InjectThroughBefore(sc, w, kEmitterMaskOnly, 300), p, y, 3.f, 1.f) &&
              Is(InjectThroughBefore(sc, w, kEmitterMaskOnly, 2000), p, y, 3.f, 1.f),
          "DLSS injection D2: an exact-mask light 2x its ring is an emitter whatever EdgeRepairInject's ratio (3 or 20)");
    Check(Is(InjectThroughBefore(sc, w, kNoMask, 300), p, y, 0.5f, 0.f),
          "DLSS injection D2: the same light by the brightness fallback (ratio 3) is not bright enough: DCS's motion");
    sc.col[4 * sc.I(p, y)] = sc.col[4 * sc.I(p, y) + 1] = sc.col[4 * sc.I(p, y) + 2] = 10.f;  // a point light
    Check(Is(InjectThroughBefore(sc, w, kNoMask, 300), p, y, 3.f, 1.f), "DLSS injection D1: the fallback (no mask) injects a bright point light");
    // Ring samples at 5.5: above half the light (5), the ring's mean still below a third of it (the ratio holds).
    for (int dx : {-3, 3})  // two ring samples that bright: still a strip
      for (int c = 0; c < 3; ++c) sc.col[4 * sc.I(p + dx, y) + c] = 5.5f;
    const bool strip = Is(InjectThroughBefore(sc, w, kNoMask, 300), p, y, 3.f, 1.f);
    for (int c = 0; c < 3; ++c) sc.col[4 * sc.I(p, y - 3) + c] = 5.5f;  // a third: an area (the sky behind a frame)
    const bool area = Is(InjectThroughBefore(sc, w, kNoMask, 300), p, y, 0.5f, 0.f);
    Check(strip && area, "DLSS injection D1: the fallback's point test is unconditional (2 bright ring samples inject, 3 keep DCS's)");
  }
  {  // C3: the canopy frame at x <= 17 (z 0.5, not glass); glass from x 18 on; a formation aircraft through it at x 21.
    IScene sc;
    for (int yy = 0; yy < kIH; ++yy)
      for (int x = 0; x < kIW; ++x) {
        if (x <= 17) sc.Obj(x, yy, 0.5f, 9.f, 9.f);
        else sc.glass[sc.I(x, yy)] = 0.5f;
      }
    sc.Obj(21, y, 0.01f, 3.f, 1.f);
    std::vector<float> o = InjectThroughBefore(sc);
    Check(Is(o, 19, y, 9.f, 9.f), "DLSS injection C3: a glass edge takes the frame's motion, not the aircraft seen through the glass");
    for (int yy = 0; yy < kIH; ++yy)
      for (int x = 0; x <= 17; ++x) sc.Obj(x, yy, 1e-4f, 0.5f, 0.f);  // no frame near: the world through the glass only
    o = InjectThroughBefore(sc);
    Check(Is(o, 19, y, 0.5f, 0.f), "DLSS injection C3: a glass edge with only world behind the glass keeps DCS's motion");
  }
}

// ---- DCS's real formats and Quad Views sizes through drep::After, both output read paths -----------------------------
// Colour RGBA16F (DXGI format 10), motion RG16F (34), depth R32G8X24_TYPELESS (19, a depth-stencil texture read through
// an R32_FLOAT_X8X24 view), at the Quad Views render / output sizes 624x616 -> 1076x1060 and 1132x1120 -> 1952x1928,
// with non-zero subrect bases in larger textures. A box moves over noise for three frames; the output after the last
// frame read in place (typed UAV load) and through the copy (g_testForceCopy) must be byte-equal, and repaired.
struct RealCase {
  int w, h, ow, oh;
};
// The repaired output (RGBA16F bits, ow x oh at the output base) after three evaluations; applied: blends run.
std::vector<uint16_t> RealRun(const RealCase& rc, bool copy, int* applied) {
  static int handleA, handleB;
  const void* const handle = copy ? &handleB : &handleA;
  constexpr int bx = 8, by = 4, mx = 2, my = 6, dx = 4, dy = 2, ox = 16, oy = 8;
  const int cw = rc.w + bx + 5, ch = rc.h + by + 3, mw = rc.w + mx + 3, mh = rc.h + my + 1, zw = rc.w + dx + 2, zh = rc.h + dy + 4;
  const int tw = rc.ow + ox + 7, th = rc.oh + oy + 5;
  std::vector<uint16_t> res;
  ID3D11Texture2D* color = MakeTex(DXGI_FORMAT_R16G16B16A16_FLOAT, cw, ch, D3D11_BIND_SHADER_RESOURCE, nullptr, 0);
  ID3D11Texture2D* mv = MakeTex(DXGI_FORMAT_R16G16_FLOAT, mw, mh, D3D11_BIND_SHADER_RESOURCE, nullptr, 0);
  ID3D11Texture2D* depth = MakeTex(DXGI_FORMAT_R32G8X24_TYPELESS, zw, zh, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, nullptr, 0);
  ID3D11Texture2D* depthUp = MakeTex(DXGI_FORMAT_R32G8X24_TYPELESS, zw, zh, 0, nullptr, 0);  // UpdateSubresource, then copied
  ID3D11Texture2D* out = MakeTex(DXGI_FORMAT_R16G16B16A16_FLOAT, tw, th, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, nullptr, 0);
  if (color && mv && depth && depthUp && out) {
    RepairDefaults();  // the repair alone, mode 1, no masks
    drep::RememberSizes(handle, rc.w, rc.h, rc.ow, rc.oh, drep::kNgxCreateDepthInverted, dlssv::kPeriph);
    BenchParam p;
    p.u["DLSS.Render.Subrect.Dimensions.Width"] = rc.w, p.u["DLSS.Render.Subrect.Dimensions.Height"] = rc.h;
    p.u["DLSS.Input.Color.Subrect.Base.X"] = bx, p.u["DLSS.Input.Color.Subrect.Base.Y"] = by;
    p.u["DLSS.Input.MV.Subrect.Base.X"] = mx, p.u["DLSS.Input.MV.Subrect.Base.Y"] = my;
    p.u["DLSS.Input.Depth.Subrect.Base.X"] = dx, p.u["DLSS.Input.Depth.Subrect.Base.Y"] = dy;
    p.u["DLSS.Output.Subrect.Base.X"] = ox, p.u["DLSS.Output.Subrect.Base.Y"] = oy;
    p.r["Color"] = AsRes(color), p.r["MotionVectors"] = AsRes(mv), p.r["Depth"] = AsRes(depth), p.r["Output"] = AsRes(out);
    p.i["Reset"] = 0;
    p.f["MV.Scale.X"] = 1.f, p.f["MV.Scale.Y"] = 1.f;
    drep::g_testForceCopy = copy;
    const int64_t gap0 = drep::g_testHistoryGap;
    drep::g_testHistoryGap = INT64_MAX;  // WARP at these sizes: frames further apart than 100 ms keep their history
    const uint64_t applied0 = drep::g_applied.load();
    const float bw = 0.12f * rc.w, v = 0.01f * rc.w;  // a box 12 % of the view wide moving 1 % of it a frame
    for (int k = 0; k < 3; ++k) {
      const float jx = Halton(k + 1, 2) - 0.5f, jy = Halton(k + 1, 3) - 0.5f;
      const float x0 = 0.3f * rc.w + v * k;
      std::vector<uint16_t> c(static_cast<size_t>(cw) * ch * 4), m(static_cast<size_t>(mw) * mh * 2), o(static_cast<size_t>(tw) * th * 4);
      std::vector<uint32_t> z(static_cast<size_t>(zw) * zh * 2, 0);
      auto box = [&](int x, int y) { return Covers(x0, 0.2f * rc.h, x0 + bw, 0.8f * rc.h, x, y, jx, jy); };
      for (int y = 0; y < rc.h; ++y)
        for (int x = 0; x < rc.w; ++x) {
          const bool b = box(x, y);
          const float l = b ? 0.15f : Bg(x % 64, y % 64);
          uint16_t* cp = &c[(static_cast<size_t>(y + by) * cw + x + bx) * 4];
          cp[0] = cp[1] = cp[2] = ToHalf(l), cp[3] = ToHalf(1.f);
          uint16_t* mp = &m[(static_cast<size_t>(y + my) * mw + x + mx) * 2];
          mp[0] = ToHalf(b ? -v : 0.f), mp[1] = 0;
          const float zz = b ? kObjZ : kBgZ;
          memcpy(&z[(static_cast<size_t>(y + dy) * zw + x + dx) * 2], &zz, 4);
        }
      for (size_t i = 0; i < o.size(); ++i) o[i] = ToHalf(0.2f + 0.6f * static_cast<float>((i * 2654435761u >> 7) & 1023u) / 1023.f);
      g_rig.c->UpdateSubresource(color, 0, nullptr, c.data(), cw * 8, 0);
      g_rig.c->UpdateSubresource(mv, 0, nullptr, m.data(), mw * 4, 0);
      g_rig.c->UpdateSubresource(depthUp, 0, nullptr, z.data(), zw * 8, 0);
      g_rig.c->CopyResource(depth, depthUp);
      g_rig.c->UpdateSubresource(out, 0, nullptr, o.data(), tw * 8, 0);
      p.f["Jitter.Offset.X"] = jx, p.f["Jitter.Offset.Y"] = jy;
      drep::After(g_rig.c, handle, &p);
    }
    *applied = static_cast<int>(drep::g_applied.load() - applied0);
    const std::vector<uint16_t> all = ReadTex<uint16_t>(out, tw, th, 4);
    for (int y = 0; y < rc.oh && !all.empty(); ++y)
      res.insert(res.end(), all.begin() + (static_cast<size_t>(y + oy) * tw + ox) * 4, all.begin() + (static_cast<size_t>(y + oy) * tw + ox + rc.ow) * 4);
    drep::g_testHistoryGap = gap0;
    drep::g_testForceCopy = false;
    drep::ReleaseAll();
    for (drep::Sizes& s : drep::g_sizes)
      if (s.h == handle) s = drep::Sizes{};
  }
  Rel(out), Rel(depthUp), Rel(depth), Rel(mv), Rel(color);
  return res;
}
void RealFormats() {
  const RealCase cases[] = {{624, 616, 1076, 1060}, {1132, 1120, 1952, 1928}};
  for (const RealCase& rc : cases) {
    int appliedIn = 0, appliedCopy = 0;
    const std::vector<uint16_t> a = RealRun(rc, false, &appliedIn), b = RealRun(rc, true, &appliedCopy);
    // The pixels the blend changed: the same scene's output without the repair differs only there; count them against
    // the input noise of the last frame (rebuilt).
    size_t changed = 0;
    for (size_t i = 0; i + 4 <= a.size(); i += 4) {
      const size_t px = i / 4, x = px % rc.ow, y = px / rc.ow, ti = ((y + 8) * (rc.ow + 16 + 7) + x + 16) * 4;
      for (int k = 0; k < 3; ++k) changed += a[i + k] != ToHalf(0.2f + 0.6f * static_cast<float>(((ti + k) * 2654435761u >> 7) & 1023u) / 1023.f) ? 1 : 0;
    }
    const bool same = !a.empty() && a == b;
    printf("  DLSS bench real formats %dx%d -> %dx%d: blends in place %d, over a copy %d; outputs byte-equal %d; %zu channel values "
           "changed\n",
           rc.w, rc.h, rc.ow, rc.oh, appliedIn, appliedCopy, same, changed);
    char m[200];
    snprintf(m, sizeof m, "DLSS bench: RGBA16F / RG16F / R32G8X24 at %dx%d -> %dx%d with subrect bases: both read paths blend (2 + 2)",
             rc.w, rc.h, rc.ow, rc.oh);
    Check(appliedIn == 2 && appliedCopy == 2, m);
    snprintf(m, sizeof m, "DLSS bench: %dx%d -> %dx%d: the output read in place and through the copy are byte-equal, and repaired",
             rc.w, rc.h, rc.ow, rc.oh);
    Check(same && changed > 0, m);
  }
}

// ---- HistoryFix ([DLSS] HistoryFix, research prototype) through drep::HistoryFix -----------------------------------------
// The MV copy it hands DLSS: a still camera with jitter (a box with fractional edges, a 0.3-px line) changes no vector; a
// box moving 4 px a frame changes exactly the texels it uncovered (interior rows: the CPU reference), each pointing at a
// texel the box did not cover in the previous frame, at most its motion + margin + 3 px from where the texel's own
// vector pointed; the parameters are DCS's again after RestoreParams; with the injection's record set it keeps that.
std::vector<float> RunHistory(Feature& ft, const Frame& fr, bool* replaced) {
  ft.Upload(fr);
  drep::Saved sv;
  drep::HistoryFix(g_rig.c, ft.h, &ft.p, &sv);
  std::vector<float> mv;
  *replaced = sv.set && ft.p.r["MotionVectors"] != AsRes(ft.mv);
  if (drep::ViewState* v = ft.Slot(); v && v->hist && sv.set) mv = ReadTex<float>(v->hist, kW, kH, 2);
  drep::RestoreParams(&ft.p, sv);
  return mv;
}
void HistoryFixBench() {
  static int handle;
  Feature ft;
  if (!ft.Make(&handle)) {
    Check(false, "DLSS bench: HistoryFix textures");
    return;
  }
  drep::g_on = false, drep::g_injOn = false, drep::g_histOn = true, drep::g_histDead = false;
  const float margin = drep::g_histMargin;
  const int64_t gap0 = drep::g_testHistoryGap;
  drep::g_testHistoryGap = INT64_MAX;  // WARP compiles at the first dispatch: frames may lie further apart than 100 ms
  int changedStatic = 0, framesStatic = 0;
  for (int k = 0; k < 16; ++k) {
    bool rep = false;
    const Frame fr = k < 8 ? Scene(k, 20.4f, 18.6f, 40.4f, 44.3f, 0.f) : Scene(k, 0.f, 0.f, 0.f, 0.f, 0.f, 30.35f, 30.65f);
    const std::vector<float> mv = RunHistory(ft, fr, &rep);
    framesStatic += rep;
    for (size_t i = 0; i < mv.size(); ++i) changedStatic += mv[i] != fr.mv[i];
    if (k == 7) drep::ReleaseAll();  // the line scene starts without history
  }
  const bool restored = ft.p.r["MotionVectors"] == AsRes(ft.mv);
  constexpr int N = 9;
  constexpr float v = 4.f, w = 16.f, by0 = 20.25f, by1 = 44.25f;
  auto interior = [&](float y) { return y >= by0 + 1.f && y < by1 - 1.f; };
  int mismatch = 0, badTarget = 0, changedTotal = 0;
  Frame prev;
  for (int k = 0; k < N; ++k) {
    const float x0 = 6.3f + v * k;
    const Frame fr = Scene(k, x0, by0, x0 + w, by1, v);
    bool rep = false;
    const std::vector<float> mv = RunHistory(ft, fr, &rep);
    if (k > 0 && !mv.empty()) {
      for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
          const int i = y * kW + x;
          const bool changed = mv[i * 2] != fr.mv[i * 2] || mv[i * 2 + 1] != fr.mv[i * 2 + 1];
          changedTotal += changed;
          const bool ref = prev.z[i] > kObjZ * 0.5f && fr.z[i] < kObjZ * 0.5f;  // uncovered this frame
          if (interior(y + 0.5f) ? changed != ref : (changed && !ref)) ++mismatch;
          if (!changed) continue;
          // Where DLSS now reprojects from: the previous frame's background, beside the box's old footprint.
          const float tx = x + 0.5f + mv[i * 2], ty = y + 0.5f + mv[i * 2 + 1];
          const int qx = static_cast<int>(std::floor(tx)), qy = static_cast<int>(std::floor(ty));
          const float jump = std::hypot(mv[i * 2] - fr.mv[i * 2], mv[i * 2 + 1] - fr.mv[i * 2 + 1]);
          if (qx < 0 || qy < 0 || qx >= kW || qy >= kH || prev.z[qy * kW + qx] > kObjZ * 0.5f || jump > v + margin + 3.f) ++badTarget;
        }
    }
    prev = fr;
  }
  printf("  DLSS bench HistoryFix: still camera %d vectors changed in %d replaced frames; moving box (v=%.0f) %d changed, %d "
         "against the uncovered reference, %d pointing at the box or too far\n",
         changedStatic, framesStatic, v, changedTotal, mismatch, badTarget);
  Check(drep::g_histRuns.load() > 0 && framesStatic == 16, "DLSS bench: HistoryFix hands DLSS its own MV copy every frame");
  Check(changedStatic == 0, "DLSS bench: HistoryFix, still camera + jitter + sub-pixel line: no vector changed");
  Check(restored, "DLSS bench: HistoryFix, DCS's motion vectors back in the parameters after RestoreParams");
  Check(changedTotal > 0 && mismatch == 0, "DLSS bench: HistoryFix, moving box: exactly the uncovered texels redirected (interior rows)");
  Check(badTarget == 0, "DLSS bench: HistoryFix, every redirected vector points at the previous frame's background beside the footprint");
  drep::g_histOn = false;
  drep::g_testHistoryGap = gap0;
  ft.Free();
}

void Run() {
  printf("--- DLSS shader bench (dlss_repair.h on WARP) ---\n");
  const double t0 = ED_FakeTime();
  if (!OpenWarp()) {
    QvSkip("DLSS bench: no WARP device\n");
    return;
  }
  if (!drep::Compile()) {
    Check(false, "DLSS bench: the four repair shaders compile (drep::Compile)");
  } else {
    SavedGlobals saved;
    RepairDefaults();
    {
      const std::vector<uint8_t>* blobs[] = {&drep::g_ageBlob, &drep::g_blendBlob, &drep::g_blendInBlob, &drep::g_injBlob,
                                             &drep::g_toneBlob, &drep::g_toneInBlob, &drep::g_blendToneBlob,
                                             &drep::g_blendToneInBlob, &dmask::g_lmPsBlob, &dmask::g_fxDepthPsBlob};
      const char* names[] = {"age", "blend", "blendIn", "inject", "tone", "toneIn", "blendTone", "blendToneIn", "lmPs", "fxDepthPs"};
      for (int i = 0; i < 10; ++i) dlssgold::AddV(std::string("blob.") + names[i], *blobs[i]);
      dlssgold::Print("blob.");
    }
    WarmUp();
    StaticJitter();
    MovingBox();
    SubPixelLine();
    Injection();
    ReplayGlassOverVapour();
    EmitterGate();
    g_gold = nullptr;
    dlssgold::Print("bench.");
    InjectionPick();
    dlssgold::Print("parts.");
    RealFormats();
    HistoryFixBench();
    Check(!drep::g_dead.load() && !drep::g_injDead.load() && !drep::g_histDead.load(), "DLSS bench: no pass stopped itself during the bench");
  }
  CloseWarp();
  printf("  DLSS bench: %.2f s\n", ED_FakeTime() - t0);
}

}  // namespace dlssbench
