// The DLSS edge repair's quality on a CPU reference of src\dlss_repair.h's age
// pass and blend weight (no GPU). The reference mirrors kAgeShader / kBlendShader line by line: a change to one of them
// changes the other. Scenes: a still camera with Halton jitter and thin occluders (a 0.3-px wire, a 2-px aircraft): no
// repaired texel; a moving strut: the strip it leaves and nothing else; a cut; a pan off the view's edge; the bilinear
// weight; the emitter age the light clamp is gated by. Plus: the four repair shaders compile (cs_5_0), and on WARP
// the real age shader (drep::g_ageBlob) runs on every AgeRef frame of these scenes and must give the reference's ages
// and uncovered count texel for texel (on the depths as the shader stores them: AgeRef's stored mode), so the
// reference cannot drift from the shader.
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
constexpr float kRatio = ::dkeys::Def(::dkeys::kEdgeRepairDepthRatio) / 100.f;  // the shipped EdgeRepairDepthRatio
inline bool Front(float z, float zref) { return drep::FrontRaw(z, zref, kRatio); }
inline uint32_t CutLimit(int w, int h) { return drep::CutLimit(static_cast<uint32_t>(w), static_cast<uint32_t>(h)); }

// kAgeShader on the CPU. prevAge: the previous frame's packed ages (low byte age, high byte emitter age).
struct AgeOut {
  std::vector<uint16_t> age;
  uint32_t cut = 0;
};
// stored: the depths as the shader keeps and compares them (reversed Z x kDepthScale rounded to half, FrontScaled);
// else DCS's float depths (FrontRaw). The two give the same ages on these scenes.
inline AgeOut AgeRefImpl(const Frame& cur, const std::vector<float>& prevZ, const std::vector<uint16_t>& prevAge, uint32_t prevCut,
                         bool ageValid, bool haveLight, bool coveredNoHistory, bool stored) {
  auto zOf = [stored](float z) { return stored ? dlssrig::HalfRound(z * ::dmask::kDepthScale) : z; };
  auto front = [stored](float z, float zref) { return stored ? drep::FrontScaled(z, zref, kRatio) : Front(z, zref); };
  static const int kRadii[12] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64};
  static const int dirs[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}};
  const int w = cur.w, h = cur.h;
  auto in = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h; };
  AgeOut o;
  o.age.assign(w * h, 0);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const int i = y * w + x;
      const float zc = zOf(cur.z[i]);
      const V2 mv = cur.mv[i];
      const int qx = static_cast<int>(std::floor(x + 0.5f + mv.x)), qy = static_cast<int>(std::floor(y + 0.5f + mv.y));
      const bool inPrev = in(qx, qy);
      const float zq = inPrev ? zOf(prevZ[qy * w + qx]) : 0.f;
      bool uncovered = inPrev && front(zq, zc);
      if (uncovered) {
        uncovered = false;
        bool decided = false;
        int rPrev = 0;
        for (int ri = 0; ri < 12 && !decided; ++ri) {
          const int r = kRadii[ri];
          for (int k = 0; k < 8; ++k) {
            const int sx = x + dirs[k][0] * r, sy = y + dirs[k][1] * r;
            if (!in(sx, sy) || !front(zOf(cur.z[sy * w + sx]), zc)) continue;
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
      if (ageValid && inPrev && prevCut <= CutLimit(w, h) && !(coveredNoHistory && front(zc, zq))) prev = prevAge[qy * w + qx];
      const uint32_t a = uncovered ? 0u : std::min((prev & 255u) + 1u, 255u);
      // Only a lit mask texel (brighter than 1.5x the ring of radius 3: LitEmitter) starts an emitter age.
      bool lit = haveLight && cur.light[i] > 0.5f;
      if (lit) {
        float ring = 0.f;
        for (int k = 0; k < 8; ++k) ring += cur.luma[std::clamp(y + dirs[k][1] * 3, 0, h - 1) * w + std::clamp(x + dirs[k][0] * 3, 0, w - 1)];
        lit = cur.luma[i] > drep::kLitRatio * ring * 0.125f + 1e-4f;
      }
      const uint32_t e = lit ? 0u : std::min((prev >> 8) + 1u, 255u);
      o.age[i] = static_cast<uint16_t>(a | (e << 8));
      if (uncovered) ++o.cut;
    }
  return o;
}

// ---- the real age shader on WARP against AgeRef ---------------------------------------------------------------------
struct GpuAge {
  bool on = false;
  ID3D11ComputeShader* cs = nullptr;
  ID3D11Buffer* cb = nullptr;
  int frames = 0, texels = 0, ageDiff = 0, cutDiff = 0, rawDiff = 0;
};
inline GpuAge g_gpu;
inline ID3D11Buffer* CountBuffer(uint32_t v, bool uav, ID3D11ShaderResourceView** srv, ID3D11UnorderedAccessView** u) {
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = 4, bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_SHADER_RESOURCE | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
  D3D11_SUBRESOURCE_DATA sd{&v, 4, 0};
  ID3D11Buffer* b = nullptr;
  if (FAILED(dlssrig::g_rig.dev->CreateBuffer(&bd, &sd, &b))) return nullptr;
  D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
  sv.Format = DXGI_FORMAT_R32_UINT, sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, sv.Buffer.NumElements = 1;
  D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};
  uv.Format = DXGI_FORMAT_R32_UINT, uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER, uv.Buffer.NumElements = 1;
  if (srv) dlssrig::g_rig.dev->CreateShaderResourceView(b, &sv, srv);
  if (u) dlssrig::g_rig.dev->CreateUnorderedAccessView(b, &uv, u);
  return b;
}
// drep's age pass with AgeRef's inputs (render size cur.w x cur.h, every base 0): the packed ages and the count.
inline bool GpuAgeRun(const Frame& cur, const std::vector<float>& prevZ, const std::vector<uint16_t>& prevAge, uint32_t prevCut,
                      bool ageValid, bool haveLight, AgeOut* out) {
  using namespace dlssrig;
  const int w = cur.w, h = cur.h, n = w * h;
  std::vector<float> mv(n * 2), col(n * 4);
  std::vector<uint16_t> pz(n);
  for (int i = 0; i < n; ++i) {
    mv[2 * i] = cur.mv[i].x, mv[2 * i + 1] = cur.mv[i].y;
    col[4 * i] = col[4 * i + 1] = col[4 * i + 2] = cur.luma[i], col[4 * i + 3] = 1.f;
    pz[i] = ToHalf(prevZ[i] * ::dmask::kDepthScale);
  }
  ID3D11ShaderResourceView* s[7] = {SrvOf(DXGI_FORMAT_R32_FLOAT, w, h, cur.z.data(), w * 4), SrvOf(DXGI_FORMAT_R16_FLOAT, w, h, pz.data(), w * 2),
                                     SrvOf(DXGI_FORMAT_R16_UINT, w, h, prevAge.data(), w * 2), SrvOf(DXGI_FORMAT_R32G32_FLOAT, w, h, mv.data(), w * 8),
                                     SrvOf(DXGI_FORMAT_R32_FLOAT, w, h, cur.light.data(), w * 4), nullptr,
                                     SrvOf(DXGI_FORMAT_R32G32B32A32_FLOAT, w, h, col.data(), w * 16)};
  ID3D11Buffer* cutPrev = CountBuffer(prevCut, false, &s[5], nullptr);
  ID3D11UnorderedAccessView* u[4] = {};
  ID3D11Buffer* cut = CountBuffer(0, true, nullptr, &u[1]);
  ID3D11Texture2D* age = MakeTex(DXGI_FORMAT_R16_UINT, w, h, D3D11_BIND_UNORDERED_ACCESS, nullptr, 0);
  ID3D11Texture2D* dz = MakeTex(DXGI_FORMAT_R16_FLOAT, w, h, D3D11_BIND_UNORDERED_ACCESS, nullptr, 0);
  ID3D11Texture2D* tiles = MakeTex(DXGI_FORMAT_R8_UINT, drep::TileCount(w), drep::TileCount(h), D3D11_BIND_UNORDERED_ACCESS, nullptr, 0);
  bool ok = cutPrev && cut && age && dz && tiles;
  for (auto* v : s) ok = ok && v;
  if (ok) {
    g_rig.dev->CreateUnorderedAccessView(age, nullptr, &u[0]);
    g_rig.dev->CreateUnorderedAccessView(dz, nullptr, &u[2]);
    g_rig.dev->CreateUnorderedAccessView(tiles, nullptr, &u[3]);
    drep::Params p{};
    p.size[0] = w, p.size[1] = h, p.mvScale[0] = p.mvScale[1] = 1.f;
    p.flags = (ageValid ? drep::flag::kAgeValid : 0u) | (haveLight ? drep::flag::kEmitterAges : 0u);
    p.frames = ::dkeys::Def(::dkeys::kEdgeRepairFrames), p.flatFrames = ::dkeys::Def(::dkeys::kEdgeRepairFlatFrames), p.zRatio = kRatio;
    g_rig.c->UpdateSubresource(g_gpu.cb, 0, nullptr, &p, 0, 0);
    g_rig.c->CSSetShader(g_gpu.cs, nullptr, 0);
    g_rig.c->CSSetConstantBuffers(0, 1, &g_gpu.cb);
    g_rig.c->CSSetShaderResources(0, 7, s);
    g_rig.c->CSSetUnorderedAccessViews(0, 4, u, nullptr);
    g_rig.c->Dispatch(drep::TileCount(w), drep::TileCount(h), 1);
    ID3D11ShaderResourceView* ns[7] = {};
    ID3D11UnorderedAccessView* nu[4] = {};
    g_rig.c->CSSetShaderResources(0, 7, ns);
    g_rig.c->CSSetUnorderedAccessViews(0, 4, nu, nullptr);
    out->age = ReadTex<uint16_t>(age, w, h, 1);
    D3D11_BUFFER_DESC bd{};
    cut->GetDesc(&bd);
    bd.Usage = D3D11_USAGE_STAGING, bd.BindFlags = 0, bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Buffer* st = nullptr;
    out->cut = ~0u;
    if (SUCCEEDED(g_rig.dev->CreateBuffer(&bd, nullptr, &st))) {
      g_rig.c->CopyResource(st, cut);
      D3D11_MAPPED_SUBRESOURCE m{};
      if (SUCCEEDED(g_rig.c->Map(st, 0, D3D11_MAP_READ, 0, &m))) out->cut = *static_cast<const uint32_t*>(m.pData), g_rig.c->Unmap(st, 0);
      Rel(st);
    }
    ok = static_cast<int>(out->age.size()) == n;
  }
  for (auto*& v : s) Rel(v);
  for (auto*& v : u) Rel(v);
  Rel(cutPrev), Rel(cut), Rel(age), Rel(dz), Rel(tiles);
  return ok;
}
// The CPU reference of the age pass. With WARP (g_gpu.on) every call also runs the shader on the same inputs and
// counts any texel (or count) where it differs from the stored-depth reference.
inline AgeOut AgeRef(const Frame& cur, const std::vector<float>& prevZ, const std::vector<uint16_t>& prevAge, uint32_t prevCut,
                     bool ageValid, bool haveLight) {
  AgeOut raw = AgeRefImpl(cur, prevZ, prevAge, prevCut, ageValid, haveLight, true, false);
  if (g_gpu.on) {
    const AgeOut ref = AgeRefImpl(cur, prevZ, prevAge, prevCut, ageValid, haveLight, true, true);
    AgeOut gpu;
    if (GpuAgeRun(cur, prevZ, prevAge, prevCut, ageValid, haveLight, &gpu)) {
      ++g_gpu.frames;
      g_gpu.cutDiff += gpu.cut != ref.cut;
      for (size_t i = 0; i < ref.age.size(); ++i) {
        ++g_gpu.texels;
        g_gpu.ageDiff += gpu.age[i] != ref.age[i];
        g_gpu.rawDiff += raw.age[i] != ref.age[i];
      }
    } else {
      ++g_gpu.cutDiff;  // a run that could not be made counts as a difference
    }
  }
  return raw;
}
// Control for the scenes below: a naive age pass (the nearest nearer texel within 4 px decides, previous positions
// clamped to the view, newly covered texels keep their history). The wire and off-view scenes must make it fail, so they really
// exercise the rule the shipped pass adds.
inline std::vector<uint8_t> AgeNaive(const Frame& cur, const std::vector<float>& prevZ, const std::vector<uint8_t>& prevAge, bool ageValid) {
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
      const uint32_t a = ageValid ? prevAge[qy * w + qx] : 255u;
      out[i] = static_cast<uint8_t>(uncovered ? 0u : std::min(a + 1u, 255u));
    }
  return out;
}

// kBlendShader's age weight at a continuous render position p (render px), jitter j: bilinear between the four render
// texels of the jittered footprint.
inline float AgeWeightRef(uint32_t a, bool flat, uint32_t frames, uint32_t flatFrames) {
  if (flat && flatFrames > frames) return std::clamp((static_cast<float>(flatFrames) - static_cast<float>(a)) / 4.f, 0.f, 1.f);
  return a < frames ? 1.f - static_cast<float>(a) / static_cast<float>(frames) : 0.f;
}
inline float BlendWeightRef(const std::vector<uint16_t>& age, int w, int h, V2 p, V2 j, uint32_t frames) {
  auto at = [&](int x, int y) { return static_cast<uint32_t>(age[std::clamp(y, 0, h - 1) * w + std::clamp(x, 0, w - 1)] & 255u); };
  const float sx = dlssrig::InputPos(p.x, j.x), sy = dlssrig::InputPos(p.y, j.y);
  const int bx = static_cast<int>(std::floor(sx)), by = static_cast<int>(std::floor(sy));
  const float fx = sx - bx, fy = sy - by;
  auto W = [&](int x, int y) { return AgeWeightRef(at(x, y), false, frames, 0); };
  const float top = W(bx, by) + (W(bx + 1, by) - W(bx, by)) * fx;
  const float bot = W(bx, by + 1) + (W(bx + 1, by + 1) - W(bx, by + 1)) * fx;
  return top + (bot - top) * fy;
}
// Control for BilinearWeight: the age of the nearest unjittered render texel alone (a render-resolution step).
inline float NearestWeightRef(const std::vector<uint16_t>& age, int w, int h, V2 p, uint32_t frames) {
  const int x = std::clamp(static_cast<int>(p.x), 0, w - 1), y = std::clamp(static_cast<int>(p.y), 0, h - 1);
  return AgeWeightRef(age[y * w + x] & 255u, false, frames, 0);
}

inline V2 Jitter(int t) { return {dlssrig::Halton(t % 16 + 1, 2) - 0.5f, dlssrig::Halton(t % 16 + 1, 3) - 0.5f}; }

constexpr int W = 96, H = 64;
constexpr uint32_t kFrames = ::dkeys::Def(::dkeys::kEdgeRepairFrames);  // the shipped EdgeRepairFrames
// Runs a still-camera scene of nFrames through the age pass and the naive control; returns the young texels
// (age < kFrames) summed over the frames after the first (shipped pass; naive pass once its history has settled).
struct Young {
  int shipped = 0, naive = 0;
};
template <class Cover>
Young StillYoung(Cover cover, int nFrames = 48) {
  std::vector<float> prevZ;
  std::vector<uint16_t> age;
  std::vector<uint8_t> ageNaive;
  uint32_t cut = 0;
  Young y{};
  for (int t = 0; t < nFrames; ++t) {
    const V2 j = Jitter(t);
    Frame f(W, H);
    for (int ty = 0; ty < H; ++ty)
      for (int tx = 0; tx < W; ++tx)
        if (cover(tx + 0.5f + j.x, ty + 0.5f + j.y)) f.z[ty * W + tx] = 0.1f;  // texel i samples the scene at i + 0.5 + J
    if (t > 0) {
      AgeOut o = AgeRef(f, prevZ, age, cut, t > 1, false);
      std::vector<uint8_t> an = AgeNaive(f, prevZ, ageNaive, t > 1);
      for (int i = 0; i < W * H; ++i) y.shipped += (o.age[i] & 255u) < kFrames, y.naive += an[i] < kFrames && t > static_cast<int>(kFrames);
      age = std::move(o.age), cut = o.cut, ageNaive = std::move(an);
    } else {
      age.assign(W * H, 0xFFFF), ageNaive.assign(W * H, 255);
    }
    prevZ = f.z;
  }
  return y;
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
  const Young a = StillYoung(wireH), b = StillYoung(wireD), c = StillYoung(disc), d = StillYoung(speck), e = StillYoung(strut);
  char m[200];
  snprintf(m, sizeof m, "DLSS repair: still camera + Halton jitter, 0.3-px wire -> 0 repaired texels (horizontal %d, slanted %d)", a.shipped,
           b.shipped);
  Check(a.shipped == 0 && b.shipped == 0, m);
  snprintf(m, sizeof m, "DLSS repair: the jittered wire scene makes a nearest-occluder age pass repair it (horizontal %d, slanted %d young texels)",
           a.naive, b.naive);
  Check(a.naive > 0 || b.naive > 0, m);
  snprintf(m, sizeof m, "DLSS repair: still camera, 2-px aircraft and sub-pixel speck -> 0 repaired texels (%d, %d)", c.shipped, d.shipped);
  Check(c.shipped == 0 && d.shipped == 0, m);
  snprintf(m, sizeof m, "DLSS repair: still camera, thick strut with a flickering edge -> 0 repaired texels (%d)", e.shipped);
  Check(e.shipped == 0, m);
}

// A 16-px strut moving 4 render px a frame right against a still world (parallax): the texels it uncovers (its trailing
// strip) get age 0, nothing else does.
inline void MovingStrut() {
  std::vector<float> prevZ;
  std::vector<uint16_t> age;
  std::vector<uint16_t> ageKeep;  // control: newly covered texels keep their history
  uint32_t cut = 0;
  int zeros = 0, stray = 0, frames = 0, strutYoung = 0, strutYoungKeep = 0;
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
      AgeOut ok = AgeRefImpl(f, prevZ, ageKeep, cut, t > 1, false, false, false);
      for (int i = 0; i < W * H; ++i)  // the strut's own texels (its edge in the blend's footprint) must never be young
        if (f.z[i] > 0.05f) strutYoung += (o.age[i] & 255u) < kFrames, strutYoungKeep += (ok.age[i] & 255u) < kFrames;
      ageKeep = std::move(ok.age);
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
      ageKeep = age;
    }
    prevZ = f.z, prevX0 = x0;
  }
  char m[200];
  snprintf(m, sizeof m, "DLSS repair: moving strut (4 px/frame) -> its trailing strip uncovered (%d texels in %d frames, >= 1 row-strip a frame)",
           zeros, frames);
  Check(zeros >= frames * 40, m);
  snprintf(m, sizeof m, "DLSS repair: moving strut -> nothing uncovered outside the strip (%d)", stray);
  Check(stray == 0, m);
  snprintf(m, sizeof m, "DLSS repair: moving strut -> its own texels never young (newly covered: no history) (%d)", strutYoung);
  Check(strutYoung == 0, m);
  snprintf(m, sizeof m, "DLSS repair: the moving strut makes its own texels young when newly covered texels keep their history (%d)",
           strutYoungKeep);
  Check(strutYoungKeep > 0, m);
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
  snprintf(m, sizeof m, "DLSS repair: cut frame -> uncovered count %u above the limit %u (the blend repairs nothing)", o.cut, CutLimit(W, H));
  Check(o.cut > CutLimit(W, H), m);
  // The frame after: the same scene, still. Without the guard the cut's zeros would age 1, 2, ... (a repair window).
  Frame c = b;
  for (V2& v : c.mv) v = {};
  AgeOut n = AgeRef(c, b.z, o.age, o.cut, true, false);
  int young = 0;
  for (uint16_t v : n.age) young += (v & 255u) < kFrames;
  snprintf(m, sizeof m, "DLSS repair: the frame after a cut takes no history from it (%d young texels)", young);
  Check(young == 0, m);
  AgeOut n2 = AgeRef(c, b.z, o.age, CutLimit(W, H), true, false);  // a count at the limit is no cut: history kept
  young = 0;
  for (uint16_t v : n2.age) young += (v & 255u) < kFrames;
  Check(young > 0, "DLSS repair: a count at the limit is not a cut (the history carries)");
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
  snprintf(m, sizeof m, "DLSS repair: previous position outside the view -> no history, nothing uncovered (%d texels not 255)", edgeYoung);
  Check(edgeYoung == 0, m);
  Check(inner == H, "DLSS repair: inside the view the history still carries (age 2 -> 3)");
  std::vector<uint8_t> ageNaive(W * H, 2);
  std::vector<uint8_t> an = AgeNaive(f, prevZ, ageNaive, true);
  int clampZero = 0;
  for (int y = 0; y < H; ++y)
    for (int x = W - 3; x < W; ++x) clampZero += an[y * W + x] == 0;
  snprintf(m, sizeof m, "DLSS repair: the off-view pan makes an edge-clamped age pass uncover the edge texels (%d)", clampZero);
  Check(clampZero > 0, m);
}

// The weight between render texels: bilinear, at most half an age's step per output pixel at 2x (a whole age, 1 /
// frames, would be a render-resolution step).
inline void BilinearWeight() {
  std::vector<uint16_t> age(W * H, 255);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < 8; ++x) age[y * W + 20 + x] = static_cast<uint16_t>(x);  // a fading strip: ages 0..7
  const V2 j = {0.31f, -0.17f};
  float maxStep = 0.f, prev = -1.f, maxStepNearest = 0.f, prevNearest = -1.f;
  for (int ox = 44; ox < 54; ++ox) {  // output pixels at 2x the render resolution (ratio 0.5), inside the strip
    const V2 p = {dlssrig::RenderPos(ox, 1.f, 2.f), 30.25f};
    const float wn = BlendWeightRef(age, W, H, p, j, kFrames), wr = NearestWeightRef(age, W, H, p, kFrames);
    if (prev >= 0.f) maxStep = std::max(maxStep, std::fabs(wn - prev)), maxStepNearest = std::max(maxStepNearest, std::fabs(wr - prevNearest));
    prev = wn, prevNearest = wr;
  }
  char m[200];
  snprintf(m, sizeof m, "DLSS repair: bilinear age weight steps at most half an age per output pixel at 2x (%.3f)", maxStep);
  Check(maxStep > 0.f && maxStep <= 0.5f / kFrames + 1e-4f, m);
  snprintf(m, sizeof m, "DLSS repair: the fading strip gives a nearest-texel age weight a whole age's step (%.3f)", maxStepNearest);
  Check(maxStepNearest >= 1.f / kFrames - 1e-4f, m);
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
  snprintf(m, sizeof m, "DLSS repair: emitter age carried along the world's motion (trail ages 4..0, %d texels lit lately)", lit);
  Check(trail && lit == 5, m);
  // Without the mask (flag 32 off) nothing is marked: the light clamp then stays ungated (the blend's lightNear).
  Frame f(W, H);
  f.light[0] = 1.f;
  AgeOut o = AgeRef(f, prevZ, std::vector<uint16_t>(W * H, 0xFFFF), 0, false, false);
  Check((o.age[0] >> 8) == 255u, "DLSS repair: without the emitter mask no emitter age is set");
  // External glazing (a canopy's dual-source draw) covers a whole area of the mask at the world's
  // brightness: no emitter age there; a light inside it (brighter than its ring) still starts one.
  Frame g(W, H);
  for (int y = 10; y < 40; ++y)
    for (int x = 20; x < 70; ++x) g.light[y * W + x] = 1.f, g.luma[y * W + x] = 0.12f + 0.01f * ((x + y) & 3);
  g.luma[25 * W + 45] = 2.f;  // a navigation light seen through the glazing
  AgeOut gz = AgeRef(g, prevZ, std::vector<uint16_t>(W * H, 0xFFFF), 0, false, true);
  int glazed = 0;
  for (int i = 0; i < W * H; ++i) glazed += (gz.age[i] >> 8) == 0u;
  char m2[200];
  snprintf(m2, sizeof m2, "DLSS repair: glazing in the emitter mask starts no emitter age, its light does (%d texels at 0)", glazed);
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
  g_gpu = GpuAge{};
  if (!drep::Compile() || drep::g_ageBlob.empty()) {
    Check(false, "DLSS repair: the age shader compiles (the WARP check of the CPU reference)");
  } else if (!dlssrig::OpenWarp()) {
    QvSkip("DLSS repair: no WARP device (the age shader against AgeRef not compared)\n");
  } else {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(drep::Params), bd.Usage = D3D11_USAGE_DEFAULT, bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    g_gpu.on = SUCCEEDED(dlssrig::g_rig.dev->CreateComputeShader(drep::g_ageBlob.data(), drep::g_ageBlob.size(), nullptr, &g_gpu.cs)) &&
               SUCCEEDED(dlssrig::g_rig.dev->CreateBuffer(&bd, nullptr, &g_gpu.cb));
  }
  StillCamera();
  MovingStrut();
  CameraCut();
  OffViewHistory();
  BilinearWeight();
  EmitterAge();
  Shaders();
  if (g_gpu.on || g_gpu.cs || g_gpu.cb) {
    char m[300];
    snprintf(m, sizeof m, "DLSS repair: the age shader on WARP equals AgeRef texel for texel (%d frames, %d texels: %d ages and %d "
             "counts differ; float vs stored depth reference: %d)", g_gpu.frames, g_gpu.texels, g_gpu.ageDiff, g_gpu.cutDiff, g_gpu.rawDiff);
    Check(g_gpu.on && g_gpu.frames > 50 && g_gpu.ageDiff == 0 && g_gpu.cutDiff == 0, m);
    printf("  %s\n", m);
    dlssrig::Rel(g_gpu.cs), dlssrig::Rel(g_gpu.cb);
    g_gpu.on = false;
    dlssrig::CloseWarp();
  }
}

}  // namespace drqtest
