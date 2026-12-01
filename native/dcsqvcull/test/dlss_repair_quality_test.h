// The DLSS edge repair's quality fixes (review 2026-12-01: C1, C5, C7) on a CPU reference of src\dlss_repair.h's age
// pass and blend weight (no GPU). The reference mirrors kAgeShader / kBlendShader line by line: a change to one of them
// changes the other. Scenes: a still camera with Halton jitter and thin occluders (a 0.3-px wire, a 2-px aircraft): no
// repaired texel; a moving strut: the strip it leaves and nothing else; a cut; a pan off the view's edge; the bilinear
// weight; the emitter age the light clamp is gated by. Plus: the four repair shaders compile (cs_5_0).
#pragma once

namespace drqtest {

namespace drep = dlssv::life::drep;

struct V2 {
  float x = 0.f, y = 0.f;
};
// One frame of a view at render resolution: depth (reversed Z: bigger = nearer), DCS's motion (current -> previous,
// render px, jitter-free), the emitter mask and the colour's luminance (the emitters' lit test).
struct Frame {
  int w = 0, h = 0;
  std::vector<float> z;
  std::vector<V2> mv;
  std::vector<float> light, luma;
  Frame(int w_, int h_) : w(w_), h(h_), z(w_ * h_, 0.01f), mv(w_ * h_), light(w_ * h_, 0.f), luma(w_ * h_, 0.1f) {}
};
constexpr float kRatio = 1.5f;  // [DLSS] EdgeRepairDepthRatio 150
inline bool Front(float z, float zref) { return drep::FrontRaw(z, zref, kRatio); }
inline uint32_t CutLimit(int w, int h) { return static_cast<uint32_t>(w) * static_cast<uint32_t>(h) * 3u / 10u; }

// kAgeShader on the CPU. prevAge: the previous frame's packed ages (low byte age, high byte emitter age).
struct AgeOut {
  std::vector<uint16_t> age;
  uint32_t cut = 0;
};
inline AgeOut AgeRef(const Frame& cur, const std::vector<float>& prevZ, const std::vector<uint16_t>& prevAge, uint32_t prevCut,
                     bool ageValid, bool haveLight, bool coveredNoHistory = true) {
  static const int kRadii[12] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64};
  static const int dirs[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}};
  const int w = cur.w, h = cur.h;
  auto in = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h; };
  AgeOut o;
  o.age.assign(w * h, 0);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const int i = y * w + x;
      const float zc = cur.z[i];
      const V2 mv = cur.mv[i];
      const int qx = static_cast<int>(std::floor(x + 0.5f + mv.x)), qy = static_cast<int>(std::floor(y + 0.5f + mv.y));
      const bool inPrev = in(qx, qy);
      bool uncovered = inPrev && Front(prevZ[qy * w + qx], zc);
      if (uncovered) {
        uncovered = false;
        bool decided = false;
        int rPrev = 0;
        for (int ri = 0; ri < 12 && !decided; ++ri) {
          const int r = kRadii[ri];
          for (int k = 0; k < 8; ++k) {
            const int sx = x + dirs[k][0] * r, sy = y + dirs[k][1] * r;
            if (!in(sx, sy) || !Front(cur.z[sy * w + sx], zc)) continue;
            const V2 m2 = cur.mv[sy * w + sx];
            const V2 rel = {mv.x - m2.x, mv.y - m2.y};
            const float par = std::sqrt(rel.x * rel.x + rel.y * rel.y), dl = k >= 4 ? 1.41421356f : 1.f;
            if (static_cast<float>(rPrev) * dl > par + 2.f) continue;
            if (par >= 0.5f && dirs[k][0] * rel.x + dirs[k][1] * rel.y < 0.75f * dl * par) continue;
            decided = true;
            if (par >= 0.5f) uncovered = true;
          }
          rPrev = r;
        }
      }
      uint32_t prev = 0xFFFFu;
      // A texel nearer than what stood at its previous position (newly covered) takes no history.
      if (ageValid && inPrev && prevCut <= CutLimit(w, h) && !(coveredNoHistory && Front(zc, prevZ[qy * w + qx]))) prev = prevAge[qy * w + qx];
      const uint32_t a = uncovered ? 0u : std::min((prev & 255u) + 1u, 255u);
      // C2: only a lit mask texel (brighter than 1.5x the ring of radius 3: LitEmitter) starts an emitter age.
      bool lit = haveLight && cur.light[i] > 0.5f;
      if (lit) {
        float ring = 0.f;
        for (int k = 0; k < 8; ++k) ring += cur.luma[std::clamp(y + dirs[k][1] * 3, 0, h - 1) * w + std::clamp(x + dirs[k][0] * 3, 0, w - 1)];
        lit = cur.luma[i] > 1.5f * ring * 0.125f + 1e-4f;
      }
      const uint32_t e = lit ? 0u : std::min((prev >> 8) + 1u, 255u);
      o.age[i] = static_cast<uint16_t>(a | (e << 8));
      if (uncovered) ++o.cut;
    }
  return o;
}
// The age pass before the review (nearest occluder within 4 px decides, edge clamp): the thin-occluder check must fail
// on it, so the scene really exercises C1.
inline std::vector<uint8_t> AgeOld(const Frame& cur, const std::vector<float>& prevZ, const std::vector<uint8_t>& prevAge, bool ageValid) {
  static const int dirs[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}};
  const int w = cur.w, h = cur.h;
  auto cl = [](int v, int n) { return std::clamp(v, 0, n - 1); };
  std::vector<uint8_t> out(w * h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const int i = y * w + x;
      const float zc = cur.z[i];
      const V2 mv = cur.mv[i];
      const int qx = cl(static_cast<int>(std::floor(x + 0.5f + mv.x)), w), qy = cl(static_cast<int>(std::floor(y + 0.5f + mv.y)), h);
      bool uncovered = Front(prevZ[qy * w + qx], zc);
      if (uncovered) {
        float best = 1e9f;
        V2 mvc = mv;
        for (int r = 1; r <= 4; r *= 2)
          for (int k = 0; k < 8; ++k) {
            const int sx = cl(x + dirs[k][0] * r, w), sy = cl(y + dirs[k][1] * r, h);
            if (Front(cur.z[sy * w + sx], zc) && static_cast<float>(r) < best) best = static_cast<float>(r), mvc = cur.mv[sy * w + sx];
          }
        if (best < 1e8f && std::hypot(mv.x - mvc.x, mv.y - mvc.y) < 0.5f) uncovered = false;
      }
      uint32_t a = 255u;
      if (ageValid) a = prevAge[qy * w + qx];
      out[i] = static_cast<uint8_t>(uncovered ? 0u : std::min(a + 1u, 255u));
    }
  return out;
}

// kBlendShader's age weight at a continuous render position p (render px), jitter j: bilinear between the four render
// texels of the jittered footprint (nearest = false), or the age at the nearest unjittered texel as before (true).
inline float AgeWeightRef(uint32_t a, bool flat, uint32_t frames, uint32_t flatFrames) {
  if (flat && flatFrames > frames) return std::clamp((static_cast<float>(flatFrames) - static_cast<float>(a)) / 4.f, 0.f, 1.f);
  return a < frames ? 1.f - static_cast<float>(a) / static_cast<float>(frames) : 0.f;
}
inline float BlendWeightRef(const std::vector<uint16_t>& age, int w, int h, V2 p, V2 j, uint32_t frames, bool nearest) {
  auto at = [&](int x, int y) { return static_cast<uint32_t>(age[std::clamp(y, 0, h - 1) * w + std::clamp(x, 0, w - 1)] & 255u); };
  if (nearest) return AgeWeightRef(at(static_cast<int>(p.x), static_cast<int>(p.y)), false, frames, 0);
  const float sx = p.x - j.x - 0.5f, sy = p.y - j.y - 0.5f;
  const int bx = static_cast<int>(std::floor(sx)), by = static_cast<int>(std::floor(sy));
  const float fx = sx - bx, fy = sy - by;
  auto W = [&](int x, int y) { return AgeWeightRef(at(x, y), false, frames, 0); };
  const float top = W(bx, by) + (W(bx + 1, by) - W(bx, by)) * fx;
  const float bot = W(bx, by + 1) + (W(bx + 1, by + 1) - W(bx, by + 1)) * fx;
  return top + (bot - top) * fy;
}

inline float Halton(int i, int b) {
  float f = 1.f, r = 0.f;
  for (++i; i > 0; i /= b) f /= static_cast<float>(b), r += f * static_cast<float>(i % b);
  return r;
}
inline V2 Jitter(int t) { return {Halton(t % 16, 2) - 0.5f, Halton(t % 16, 3) - 0.5f}; }

constexpr int W = 96, H = 64;
constexpr uint32_t kFrames = 6;  // [DLSS] EdgeRepairFrames default
// Runs a still-camera scene of nFrames through both age passes; returns the young texels (age < kFrames) summed over
// the frames after the first (new, old).
template <class Cover>
std::pair<int, int> StillYoung(Cover cover, int nFrames = 48) {
  std::vector<float> prevZ;
  std::vector<uint16_t> age;
  std::vector<uint8_t> ageOld;
  uint32_t cut = 0;
  int yNew = 0, yOld = 0;
  for (int t = 0; t < nFrames; ++t) {
    const V2 j = Jitter(t);
    Frame f(W, H);
    for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x)
        if (cover(x + 0.5f + j.x, y + 0.5f + j.y)) f.z[y * W + x] = 0.1f;  // texel i samples the scene at i + 0.5 + J
    if (t > 0) {
      AgeOut o = AgeRef(f, prevZ, age, cut, t > 1, false);
      std::vector<uint8_t> ao = AgeOld(f, prevZ, ageOld, t > 1);
      for (int i = 0; i < W * H; ++i) yNew += (o.age[i] & 255u) < kFrames, yOld += ao[i] < kFrames && t > kFrames;
      age = std::move(o.age), cut = o.cut, ageOld = std::move(ao);
    } else {
      age.assign(W * H, 0xFFFF), ageOld.assign(W * H, 255);
    }
    prevZ = f.z;
  }
  return {yNew, yOld};
}

inline void StillCamera() {
  // A 0.3-px wire, horizontal and slanted.
  auto wireH = [](float x, float y) { return std::fabs(y - 20.37f) < 0.15f; };
  auto wireD = [](float x, float y) { return std::fabs((y - 10.f) - 0.37f * (x - 5.f)) / std::sqrt(1.f + 0.37f * 0.37f) < 0.15f; };
  // A distant aircraft: a 2-px disc and a 1.2 x 0.6 px speck.
  auto disc = [](float x, float y) { return (x - 40.3f) * (x - 40.3f) + (y - 30.6f) * (y - 30.6f) < 1.f; };
  auto speck = [](float x, float y) { return std::fabs(x - 60.2f) < 0.6f && std::fabs(y - 44.7f) < 0.3f; };
  // A thick strut (its edge flickers by a texel with the jitter).
  auto strut = [](float x, float y) { return x > 30.4f && x < 42.4f; };
  const auto a = StillYoung(wireH), b = StillYoung(wireD), c = StillYoung(disc), d = StillYoung(speck), e = StillYoung(strut);
  char m[200];
  snprintf(m, sizeof m, "DLSS repair C1: still camera + Halton jitter, 0.3-px wire -> 0 repaired texels (horizontal %d, slanted %d)", a.first, b.first);
  Check(a.first == 0 && b.first == 0, m);
  snprintf(m, sizeof m, "DLSS repair C1: the pre-review age pass did repair the wire (horizontal %d, slanted %d young texels: the scene exercises C1)",
           a.second, b.second);
  Check(a.second > 0 || b.second > 0, m);
  snprintf(m, sizeof m, "DLSS repair C1: still camera, 2-px aircraft and sub-pixel speck -> 0 repaired texels (%d, %d)", c.first, d.first);
  Check(c.first == 0 && d.first == 0, m);
  snprintf(m, sizeof m, "DLSS repair C1: still camera, thick strut with a flickering edge -> 0 repaired texels (%d)", e.first);
  Check(e.first == 0, m);
}

// A 16-px strut moving 4 render px a frame right against a still world (parallax): the texels it uncovers (its trailing
// strip) get age 0, nothing else does.
inline void MovingStrut() {
  std::vector<float> prevZ;
  std::vector<uint16_t> age;
  std::vector<uint16_t> ageOld;  // the rule before the fix: newly covered texels keep their history
  uint32_t cut = 0;
  int zeros = 0, stray = 0, frames = 0, strutYoung = 0, strutYoungOld = 0;
  float prevX0 = 0.f;
  for (int t = 0; t < 19; ++t) {
    const V2 j = Jitter(t);
    const float x0 = 6.3f + 4.f * t;  // 4 px a frame, fractional edges: the trailing texel's previous sample can fall in the strip
    Frame f(W, H);
    for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x) {
        const float sx = x + 0.5f + j.x, sy = y + 0.5f + j.y;
        if (sx >= x0 && sx < x0 + 16.f && sy >= 10.3f && sy < 49.6f) {  // top and bottom rows flicker
          f.z[y * W + x] = 0.1f;
          f.mv[y * W + x] = {-4.f, 0.f};  // current -> previous
        }
      }
    if (t > 0) {
      AgeOut o = AgeRef(f, prevZ, age, cut, t > 1, false);
      AgeOut oo = AgeRef(f, prevZ, ageOld, cut, t > 1, false, false);
      for (int i = 0; i < W * H; ++i)  // the strut's own texels (its edge in the blend's footprint) must never be young
        if (f.z[i] > 0.05f) strutYoung += (o.age[i] & 255u) < kFrames, strutYoungOld += (oo.age[i] & 255u) < kFrames;
      ageOld = std::move(oo.age);
      ++frames;
      for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
          if ((o.age[y * W + x] & 255u) == 0) {
            ++zeros;
            // The strip: where the strut stood and no longer stands (a texel of tolerance for the jitter); not the top or bottom row's flicker beside it.
            const bool inStrip = x >= static_cast<int>(prevX0) - 1 && x <= static_cast<int>(x0) + 1 && y >= 10 && y <= 49;
            stray += !inStrip;
          }
      age = std::move(o.age), cut = o.cut;
    } else {
      age.assign(W * H, 0xFFFF);
      ageOld = age;
    }
    prevZ = f.z, prevX0 = x0;
  }
  char m[200];
  snprintf(m, sizeof m, "DLSS repair C1: moving strut (4 px/frame) -> its trailing strip uncovered (%d texels in %d frames, >= 1 row-strip a frame)",
           zeros, frames);
  Check(zeros >= frames * 40, m);
  snprintf(m, sizeof m, "DLSS repair C1: moving strut -> nothing uncovered outside the strip (%d)", stray);
  Check(stray == 0, m);
  snprintf(m, sizeof m, "DLSS repair: moving strut -> its own texels never young (newly covered: no history) (%d; before the fix %d)",
           strutYoung, strutYoungOld);
  Check(strutYoung == 0 && strutYoungOld > 0, m);
}

// A cut: half the view uncovered at once -> the count passes the limit (the blend repairs nothing), and the next frame
// takes no history from it (no young ages in a still scene after it).
inline void CameraCut() {
  Frame a(W, H), b(W, H);
  std::vector<float> prevZ(W * H);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) {
      const bool odd = ((x + y) & 1) != 0;
      prevZ[y * W + x] = odd ? 0.01f : 0.1f;  // before the cut: a checkerboard
      b.z[y * W + x] = odd ? 0.1f : 0.01f;     // after: the other one, the near texels moving
      if (odd) b.mv[y * W + x] = {5.f, 0.f};
    }
  std::vector<uint16_t> age(W * H, 0xFFFF);
  AgeOut o = AgeRef(b, prevZ, age, 0, true, false);
  char m[200];
  snprintf(m, sizeof m, "DLSS repair C7: cut frame -> uncovered count %u above the limit %u (the blend repairs nothing)", o.cut, CutLimit(W, H));
  Check(o.cut > CutLimit(W, H), m);
  // The frame after: the same scene, still. Without the guard the cut's zeros would age 1, 2, ... (a repair window).
  Frame c = b;
  for (V2& v : c.mv) v = {};
  AgeOut n = AgeRef(c, b.z, o.age, o.cut, true, false);
  int young = 0;
  for (uint16_t v : n.age) young += (v & 255u) < kFrames;
  snprintf(m, sizeof m, "DLSS repair C7: the frame after a cut takes no history from it (%d young texels)", young);
  Check(young == 0, m);
  AgeOut n2 = AgeRef(c, b.z, o.age, CutLimit(W, H), true, false);  // a count at the limit is no cut: history kept
  young = 0;
  for (uint16_t v : n2.age) young += (v & 255u) < kFrames;
  Check(young > 0, "DLSS repair C7: a count at the limit is not a cut (the history carries)");
}

// A pan whose previous positions fall outside the view (the screen edge, Quad Views' focus border): no history there
// (age 255), nothing uncovered by the edge column a clamp would read.
inline void OffViewHistory() {
  std::vector<float> prevZ(W * H, 0.01f);
  for (int y = 0; y < H; ++y) prevZ[y * W + (W - 1)] = 0.1f;  // a near object on the previous frame's last column
  Frame f(W, H);
  for (V2& v : f.mv) v = {3.f, 0.f};  // the world moves 3 px left: the last 3 columns come from outside the view
  for (int y = 0; y < H; ++y)
    for (int x = W - 8; x < W - 4; ++x) f.z[y * W + x] = 0.1f, f.mv[y * W + x] = {0.f, 0.f};  // a near strut beside them now
  std::vector<uint16_t> age(W * H, 2);  // young history everywhere
  AgeOut o = AgeRef(f, prevZ, age, 0, true, false);
  int edgeYoung = 0, inner = 0;
  for (int y = 0; y < H; ++y) {
    for (int x = W - 3; x < W; ++x) edgeYoung += (o.age[y * W + x] & 255u) < 255u;
    inner += (o.age[y * W + 10] & 255u) == 3u;
  }
  char m[200];
  snprintf(m, sizeof m, "DLSS repair C7: previous position outside the view -> no history, nothing uncovered (%d texels not 255)", edgeYoung);
  Check(edgeYoung == 0, m);
  Check(inner == H, "DLSS repair C7: inside the view the history still carries (age 2 -> 3)");
  std::vector<uint8_t> ageOld(W * H, 2);
  std::vector<uint8_t> ao = AgeOld(f, prevZ, ageOld, true);
  int oldZero = 0;
  for (int y = 0; y < H; ++y)
    for (int x = W - 3; x < W; ++x) oldZero += ao[y * W + x] == 0;
  snprintf(m, sizeof m, "DLSS repair C7: the pre-review edge clamp did uncover the edge texels (%d: the scene exercises it)", oldZero);
  Check(oldZero > 0, m);
}

// The weight between render texels: bilinear (no step of a whole age a texel), the nearest lookup had steps of 1/frames.
inline void BilinearWeight() {
  std::vector<uint16_t> age(W * H, 255);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < 8; ++x) age[y * W + 20 + x] = static_cast<uint16_t>(x);  // a fading strip: ages 0..7
  const V2 j = {0.31f, -0.17f};
  float maxStepNew = 0.f, maxStepOld = 0.f, prevNew = -1.f, prevOld = -1.f;
  for (int ox = 44; ox < 54; ++ox) {  // output pixels at 2x the render resolution (ratio 0.5), inside the strip
    const V2 p = {(ox + 0.5f) * 0.5f, 30.25f};
    const float wn = BlendWeightRef(age, W, H, p, j, kFrames, false), wo = BlendWeightRef(age, W, H, p, j, kFrames, true);
    if (prevNew >= 0.f) maxStepNew = std::max(maxStepNew, std::fabs(wn - prevNew)), maxStepOld = std::max(maxStepOld, std::fabs(wo - prevOld));
    prevNew = wn, prevOld = wo;
  }
  char m[200];
  snprintf(m, sizeof m, "DLSS repair C5: bilinear age weight steps at most half an age per output pixel at 2x (%.3f; nearest: %.3f)",
           maxStepNew, maxStepOld);
  Check(maxStepNew <= 0.5f / kFrames + 1e-4f && maxStepOld >= 1.f / kFrames - 1e-4f, m);
}

// The emitter age: 0 where the mask is lit, carried with the world's motion (the trail DLSS keeps), 255 elsewhere.
inline void EmitterAge() {
  std::vector<float> prevZ(W * H, 0.01f);
  std::vector<uint16_t> age(W * H, 0xFFFF);
  uint32_t cut = 0;
  for (int t = 0; t < 5; ++t) {
    Frame f(W, H);
    for (V2& v : f.mv) v = {-1.f, 0.f};  // the world moves 1 px right a frame
    f.light[20 * W + 30 + 3 * t] = 1.f;   // a formation light moving 3 px right a frame (no motion of its own)
    f.luma[20 * W + 30 + 3 * t] = 10.f;   // lit
    AgeOut o = AgeRef(f, prevZ, age, cut, t > 0, true);
    age = std::move(o.age), cut = o.cut, prevZ = f.z;
  }
  // After 5 frames the light's past positions sit at 30 + 3t moved with the world (+ (4 - t)).
  bool trail = true;
  for (int t = 0; t < 5; ++t) trail = trail && (age[20 * W + 30 + 3 * t + (4 - t)] >> 8) == static_cast<unsigned>(4 - t);
  int lit = 0;
  for (uint16_t v : age) lit += (v >> 8) < 255u;
  char m[200];
  snprintf(m, sizeof m, "DLSS repair C7: emitter age carried along the world's motion (trail ages 4..0, %d texels lit lately)", lit);
  Check(trail && lit == 5, m);
  // Without the mask (flag 32 off) nothing is marked: the light clamp then stays ungated (the blend's lightNear).
  Frame f(W, H);
  f.light[0] = 1.f;
  AgeOut o = AgeRef(f, prevZ, std::vector<uint16_t>(W * H, 0xFFFF), 0, false, false);
  Check((o.age[0] >> 8) == 255u, "DLSS repair C7: without the emitter mask no emitter age is set");
  // C2 (2026-12-01): external glazing (a canopy's dual-source draw) covers a whole area of the mask at the world's
  // brightness: no emitter age there; a light inside it (brighter than its ring) still starts one.
  Frame g(W, H);
  for (int y = 10; y < 40; ++y)
    for (int x = 20; x < 70; ++x) g.light[y * W + x] = 1.f, g.luma[y * W + x] = 0.12f + 0.01f * ((x + y) & 3);
  g.luma[25 * W + 45] = 2.f;  // a navigation light seen through the glazing
  AgeOut gz = AgeRef(g, prevZ, std::vector<uint16_t>(W * H, 0xFFFF), 0, false, true);
  int glazed = 0;
  for (int i = 0; i < W * H; ++i) glazed += (gz.age[i] >> 8) == 0u;
  char m2[200];
  snprintf(m2, sizeof m2, "DLSS repair C2: glazing in the emitter mask starts no emitter age, its light does (%d texels at 0)", glazed);
  Check(glazed == 1 && (gz.age[25 * W + 45] >> 8) == 0u, m2);
}

inline void Shaders() {
  const bool ok = drep::Compile();
  char m[300];
  snprintf(m, sizeof m, "DLSS repair: the four repair shaders compile (cs_5_0)%s%s", ok ? "" : ": ", ok ? "" : drep::g_why);
  Check(ok, m);
}

inline void Run() {
  printf("-- DLSS repair quality: thin occluders, bilinear weight, cuts, view border, emitter age (CPU reference) --\n");
  StillCamera();
  MovingStrut();
  CameraCut();
  OffViewHistory();
  BilinearWeight();
  EmitterAge();
  Shaders();
}

}  // namespace drqtest
