// Offline harness for the day artifact of the DLSS improvements build (pilot, 2026-12-01: by day a blurred, shimmering
// silhouette lingers up to about a second behind every occluder that uncovers something, worst where the uncovered
// background is dark in a bright frame: a tent hangar's dark inside behind a sunlit object). Real DLSS (DCS's own
// nvngx_dlss.dll through the driver's NGX core), no DCS. RGB scenes in DCS's HDR range by day (sky 3-6, sunlit ground
// 0.6-2, a hangar's dark inside 0.01-0.05), an exact ground truth (16 samples per output pixel), a render / output
// ratio as the user's focus views (1132 -> 1952: 1.72).
//   strut_dark      a sunlit canopy strut moving 1.5 render px a frame against the world, over a hangar's dark inside
//   aircraft_dark   an F2 orbit: a sunlit aircraft still on screen, the world panning 3 render px a frame behind it
//   strut_bright, aircraft_bright   the same over sunlit ground and sky (controls)
// Variants (the module's own code paths around the real NGX evaluation): DLSS with DCS's exposure texture (as before
// ForceAutoExposure), DLSS with auto exposure forced (create flags 0x6b, the build), + the repair (drep::After, as
// shipped: masks expected but none found, so the light clamp stays gated), + the repair with the light clamp ungated,
// + the repair without the flat window, and DLSS 5 simulated (a per-channel tone curve with local contrast applied to
// DLSS's output; the ground truth goes through the same) with and without the toned repair.
// Metrics per world age (frames since the occluder uncovered that world point, tracked with the world's motion) over
// the uncovered pixels (not within 2 output px of the occluder): signed and absolute error in stops (log2, eps 0.01),
// the luminance excess as a fraction of the occluder's, the chroma error, and the temporal flicker of the error
// (frame-to-frame change of the per-channel log error and of the chroma error at the same pixel: the shimmer).
//   dlss_day_harness <_nvngx.dll> <DLSS directory> <out dir> [all|quick]
#include "../src/main.cpp"
#include <d3d11.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <thread>
#include "dlss_rig.h"

namespace dh {

namespace drep = dlssv::life::drep;
using dlssv::NgxParam;
using dlssv::D3D11Res;

struct PathList { const wchar_t* const* paths; unsigned count; };
struct LoggingInfo { void* callback; int level; bool disable_sinks; };
struct FeatureCommonInfo { PathList paths; void* internal; LoggingInfo logging; };
using InitFn = unsigned (*)(unsigned long long, const wchar_t*, ID3D11Device*, unsigned, const FeatureCommonInfo*);
using AllocFn = unsigned (*)(NgxParam**);
using DestroyFn = unsigned (*)(NgxParam*);
using CreateFn = unsigned (*)(ID3D11DeviceContext*, unsigned, NgxParam*, void**);
using EvalFn = unsigned (*)(ID3D11DeviceContext*, const void*, const NgxParam*, void*);
using ReleaseFn = unsigned (*)(void*);
bool Ok(unsigned r) { return (r & 0xFFF00000U) != 0xBAD00000U; }
FILE* g_ngxLog = nullptr;
void NgxLog(const char* m, int, int) {
  if (g_ngxLog && m) fputs(m, g_ngxLog);
}
struct Ngx {
  HMODULE core = nullptr;
  InitFn init = nullptr;
  AllocFn alloc = nullptr;
  DestroyFn destroy = nullptr;
  CreateFn create = nullptr;
  EvalFn eval = nullptr;
  ReleaseFn release = nullptr;
};
Ngx g_ngx;
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_c = nullptr;
D3D11Res* Res(ID3D11Resource* r) { return reinterpret_cast<D3D11Res*>(r); }

float HalfToFloat(uint16_t h) {
  const uint32_t s = (h & 0x8000u) << 16, e = (h >> 10) & 31u, m = h & 1023u;
  uint32_t b;
  if (e == 0) {
    if (m == 0) b = s;
    else {
      float f = std::ldexp(static_cast<float>(m), -24);
      return s ? -f : f;
    }
  } else if (e == 31) b = s | 0x7F800000u | (m << 13);
  else b = s | ((e + 112u) << 23) | (m << 13);
  float f;
  memcpy(&f, &b, 4);
  return f;
}
template <class F>
void ParallelRows(int n, F&& f) {
  const unsigned k = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
  std::vector<std::thread> th;
  std::atomic<int> next{0};
  for (unsigned i = 0; i < k; ++i)
    th.emplace_back([&] {
      for (int r; (r = next.fetch_add(1)) < n;) f(r);
    });
  for (auto& t : th) t.join();
}

// ---- the scenes -----------------------------------------------------------------------------------------------------
uint32_t Hash(int x, int y, uint32_t seed) {
  uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed * 2246822519u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}
float VNoise(float x, float y, uint32_t seed) {
  const float fx0 = std::floor(x), fy0 = std::floor(y);
  const int xi = static_cast<int>(fx0), yi = static_cast<int>(fy0);
  float fx = x - fx0, fy = y - fy0;
  fx = fx * fx * (3.f - 2.f * fx), fy = fy * fy * (3.f - 2.f * fy);
  auto v = [&](int a, int b) { return static_cast<float>(Hash(xi + a, yi + b, seed) >> 8) / 16777216.f; };
  return (v(0, 0) * (1 - fx) + v(1, 0) * fx) * (1 - fy) + (v(0, 1) * (1 - fx) + v(1, 1) * fx) * fy;
}
float Fbm(float x, float y, uint32_t seed, int oct) {
  float a = 0.5f, s = 0.f, n = 0.f;
  for (int o = 0; o < oct; ++o) {
    s += a * VNoise(x, y, seed + o * 17u);
    n += a;
    x *= 2.03f, y *= 2.03f, a *= 0.5f;
  }
  return s / n;
}
struct Rgb {
  float r = 0, g = 0, b = 0;
};
inline float Luma(const Rgb& c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }

enum Kind { kStrut = 0, kAircraft = 1 };
struct Scene {
  const char* name;
  Kind kind;
  bool hangar;      // the hangar's dark inside behind the occluder's path
  float vb, vs;     // the world's pan and the strut's screen speed (render px a frame, leftward)
  float x0;         // the strut's start (render px)
  float texAmp = 1.f;  // the hangar inside's spatial texture amplitude (1: strong; small: a flat dark inside)
  float noise = 0.f;   // per-frame render noise in the input (relative, per channel, the world only)
  float worldScale = 1.f;  // the world's brightness (dusk: 0.012)
  float strutLum = 2.6f;   // the strut's brightness (dusk: darker than the world, or alike)
};
constexpr int kW = 768, kH = 512, kOW = 1324, kOH = 882;  // render / output (ratio 1.72, the focus views')
constexpr float kRx = static_cast<float>(kOW) / kW, kRy = static_cast<float>(kOH) / kH;
constexpr int kFrames = 132, kWarm = 12, kAges = 128;
constexpr int kCrop0 = 60, kCropN = 4;  // the crops: frames 60..63

struct Smp {
  Rgb c;
  float z, mx, my;
  bool occ;
};
// The world at world coordinate u (render px; the world pans: u = x + vb * t), row y.
Rgb World(const Scene& s, float u, float y) {
  const float yh = kH * 0.30f + 6.f * std::sin(u * 0.013f);
  if (y < yh) {
    const float t = std::clamp(y / yh, 0.f, 1.f);
    const float n = 0.08f * (VNoise(u * 0.03f, y * 0.05f, 5u) - 0.5f);
    return {(2.2f + 1.2f * t) * (1 + n), (3.2f + 1.0f * t) * (1 + n), (5.0f + 0.6f * t) * (1 + n)};
  }
  if (s.hangar && u > 120.f && u < 930.f && y > yh - 95.f && y < kH * 0.92f) {
    // A tent hangar: sunlit canvas around a dark opening (its inside: dark, noisy, brownish).
    if (u > 150.f && u < 900.f && y > yh - 55.f) {
      const float d = 1.0f + s.texAmp * (0.8f * (Fbm(u * 0.09f, y * 0.11f, 21u, 4) - 0.5f) + 0.3f * (VNoise(u * 0.7f, y * 0.7f, 23u) - 0.5f));
      const float k = 0.032f * d;
      return {k * 1.15f, k, k * 0.8f};
    }
    const float n = 0.85f + 0.3f * Fbm(u * 0.05f, y * 0.2f, 25u, 3);
    return {2.0f * n, 1.9f * n, 1.6f * n};
  }
  const float detail = Fbm(u * 0.06f, y * 0.09f, 1u, 4);
  const float fine = VNoise(u * 0.5f, y * 0.6f, 7u);
  const float fields = Fbm(u * 0.015f, y * 0.03f, 3u, 2) > 0.5f ? 1.f : 0.f;
  const float v = 0.6f + 1.4f * std::clamp(0.55f * detail + 0.25f * fine + 0.2f * fields, 0.f, 1.f);
  return fields > 0.5f ? Rgb{v * 0.75f, v * 0.85f, v * 0.45f} : Rgb{v * 0.85f, v * 0.7f, v * 0.5f};
}
Smp Sample(const Scene& s, float x, float y, int t) {
  Smp r{};
  r.c = World(s, x + s.vb * t, y);
  r.c.r *= s.worldScale, r.c.g *= s.worldScale, r.c.b *= s.worldScale;
  r.z = 0.1f / 3000.f, r.mx = s.vb, r.my = 0.f, r.occ = false;
  if (s.kind == kStrut) {
    const float xs = s.x0 - s.vs * t + 0.10f * (y - kH * 0.5f), hw = 7.f;
    const float l = x - xs;
    if (std::fabs(l) < hw) {
      const float shade = 0.85f + 0.15f * std::cos(l / hw * 1.5f);
      const float tex = 0.12f * (VNoise(l * 0.7f, y * 0.15f, 11u) - 0.5f);
      const float k = s.strutLum * (shade + tex);
      r.c = {k, k * 1.0f, k * 0.95f};
      r.z = 0.1f / 0.7f, r.mx = s.vs, r.occ = true;
    }
  } else {
    const float cx = kW * 0.5f, cy = kH * 0.58f, lx = (x - cx) / 1.6f, ly = (y - cy) / 1.6f;
    const bool fus = (lx / 40.f) * (lx / 40.f) + (ly / 6.f) * (ly / 6.f) < 1.f;
    const bool wing = lx > -14.f && lx < 10.f && std::fabs(ly) < 30.f * (1.f - (lx + 14.f) / 24.f);
    const bool tail = lx < -28.f && lx > -40.f && ly < 0.f && ly > -14.f * (1.f - (-28.f - lx) / 12.f) - 4.f;
    if (fus || wing || tail) {
      const float k = 2.2f * (0.9f + 0.25f * (VNoise(lx * 0.3f, ly * 0.3f, 13u) - 0.5f));
      r.c = {k * 0.97f, k, k * 1.04f};
      r.z = 0.1f / 30.f, r.mx = 0.f, r.occ = true;
    }
  }
  return r;
}
void JitterOf(int t, float* jx, float* jy) {
  const int i = (t % 16) + 1;
  *jx = dlssrig::Halton(i, 2) - 0.5f, *jy = dlssrig::Halton(i, 3) - 0.5f;
}

// Per output pixel and frame: the world age (frames since the occluder last covered this world point; kAges + 1 never
// or long ago; -1 covered or within 2 px of the occluder) and whether the ground truth is dark there (luma < 0.15).
struct SceneData {
  std::vector<std::vector<uint16_t>> col, mv;
  std::vector<std::vector<float>> z;
  std::vector<std::vector<uint16_t>> gt;  // RGB half, output size
  std::vector<std::vector<int16_t>> age;
  std::vector<std::vector<uint8_t>> dark;
  float occLuma = 2.2f;
};
SceneData Build(const Scene& s) {
  SceneData d;
  d.col.resize(kFrames), d.z.resize(kFrames), d.mv.resize(kFrames), d.gt.resize(kFrames), d.age.resize(kFrames), d.dark.resize(kFrames);
  // The world-anchored age grid (output px units; the pan per frame is vb * kRx output px).
  const int gw = kOW + static_cast<int>(std::ceil(s.vb * kRx * kFrames)) + 4;
  std::vector<int> wage(static_cast<size_t>(gw) * kOH, 100000);
  for (int t = 0; t < kFrames; ++t) {
    float jx, jy;
    JitterOf(t, &jx, &jy);
    d.col[t].resize(static_cast<size_t>(kW) * kH * 4), d.z[t].resize(static_cast<size_t>(kW) * kH), d.mv[t].resize(static_cast<size_t>(kW) * kH * 2);
    ParallelRows(kH, [&](int y) {
      for (int x = 0; x < kW; ++x) {
        Smp m = Sample(s, x + 0.5f + jx, y + 0.5f + jy, t);
        const size_t k = static_cast<size_t>(y) * kW + x;
        if (s.noise > 0.f && !m.occ) {  // per-frame render noise (dither, stochastic effects), per channel; not in the truth
          auto nz = [&](uint32_t c) { return 1.f + s.noise * 2.f * (static_cast<float>(Hash(x, y, 1000u + t * 3u + c) >> 8) / 16777216.f - 0.5f); };
          m.c.r *= nz(0), m.c.g *= nz(1), m.c.b *= nz(2);
        }
        d.col[t][k * 4] =dlssrig::ToHalf(m.c.r), d.col[t][k * 4 + 1] = dlssrig::ToHalf(m.c.g), d.col[t][k * 4 + 2] = dlssrig::ToHalf(m.c.b);
        d.col[t][k * 4 + 3] = dlssrig::ToHalf(1.f);
        d.z[t][k] = m.z;
        d.mv[t][k * 2] = dlssrig::ToHalf(m.mx), d.mv[t][k * 2 + 1] = dlssrig::ToHalf(m.my);
      }
    });
    d.gt[t].resize(static_cast<size_t>(kOW) * kOH * 3);
    std::vector<uint8_t> cov(static_cast<size_t>(kOW) * kOH);
    ParallelRows(kOH, [&](int Y) {
      for (int X = 0; X < kOW; ++X) {
        Rgb acc;
        int c = 0;
        for (int b = 0; b < 4; ++b)
          for (int a = 0; a < 4; ++a) {
            const Smp m = Sample(s, (X + (a + 0.5f) / 4.f) / kRx, (Y + (b + 0.5f) / 4.f) / kRy, t);
            acc.r += m.c.r, acc.g += m.c.g, acc.b += m.c.b, c += m.occ ? 1 : 0;
          }
        const size_t k = static_cast<size_t>(Y) * kOW + X;
        d.gt[t][k * 3] = dlssrig::ToHalf(acc.r / 16.f), d.gt[t][k * 3 + 1] = dlssrig::ToHalf(acc.g / 16.f), d.gt[t][k * 3 + 2] = dlssrig::ToHalf(acc.b / 16.f);
        cov[k] = static_cast<uint8_t>(c);
      }
    });
    d.age[t].assign(static_cast<size_t>(kOW) * kOH, -1);
    d.dark[t].assign(static_cast<size_t>(kOW) * kOH, 0);
    const float shift = s.vb * kRx * t;
    for (int Y = 0; Y < kOH; ++Y)
      for (int X = 0; X < kOW; ++X) {
        const size_t k = static_cast<size_t>(Y) * kOW + X;
        const int iu = static_cast<int>(std::floor(X + shift + 0.5f));
        int& w = wage[static_cast<size_t>(Y) * gw + std::clamp(iu, 0, gw - 1)];
        if (cov[k]) w = -1;
        else w = w < 0 ? 0 : std::min(w + 1, 100000);
        bool nearOcc = false;
        for (int dy = -2; dy <= 2 && !nearOcc; ++dy)
          for (int dx = -2; dx <= 2 && !nearOcc; ++dx) {
            const int xx = X + dx, yy = Y + dy;
            nearOcc = xx >= 0 && yy >= 0 && xx < kOW && yy < kOH && cov[static_cast<size_t>(yy) * kOW + xx];
          }
        d.age[t][k] = nearOcc ? -1 : static_cast<int16_t>(std::min(w, kAges + 1));
        const float l = 0.2126f * HalfToFloat(d.gt[t][k * 3]) + 0.7152f * HalfToFloat(d.gt[t][k * 3 + 1]) + 0.0722f * HalfToFloat(d.gt[t][k * 3 + 2]);
        d.dark[t][k] = l < 0.15f;
      }
  }
  return d;
}

// ---- DLSS 5 stand-in: a per-channel tone curve with local contrast (the same on the output and the ground truth) -----
// out_c = k_c * x_c^g_c * (L / Lblur)^0.3, Lblur a 15x15 box of the luma. The repair's tone pass must learn it locally.
void ToneSim(std::vector<float>& rgb) {
  const size_t n = static_cast<size_t>(kOW) * kOH;
  std::vector<float> L(n), T(n), B(n);
  for (size_t k = 0; k < n; ++k) L[k] = std::max(1e-5f, 0.2126f * rgb[k * 3] + 0.7152f * rgb[k * 3 + 1] + 0.0722f * rgb[k * 3 + 2]);
  const int R = 7;
  ParallelRows(kOH, [&](int y) {
    double s = 0;
    for (int x = -R; x <= R; ++x) s += L[static_cast<size_t>(y) * kOW + std::clamp(x, 0, kOW - 1)];
    for (int x = 0; x < kOW; ++x) {
      T[static_cast<size_t>(y) * kOW + x] = static_cast<float>(s / (2 * R + 1));
      s += L[static_cast<size_t>(y) * kOW + std::min(x + R + 1, kOW - 1)] - L[static_cast<size_t>(y) * kOW + std::max(x - R, 0)];
    }
  });
  ParallelRows(kOW, [&](int x) {
    double s = 0;
    for (int y = -R; y <= R; ++y) s += T[static_cast<size_t>(std::clamp(y, 0, kOH - 1)) * kOW + x];
    for (int y = 0; y < kOH; ++y) {
      B[static_cast<size_t>(y) * kOW + x] = static_cast<float>(s / (2 * R + 1));
      s += T[static_cast<size_t>(std::min(y + R + 1, kOH - 1)) * kOW + x] - T[static_cast<size_t>(std::max(y - R, 0)) * kOW + x];
    }
  });
  const float k3[3] = {0.95f, 0.9f, 0.85f}, g3[3] = {0.88f, 0.92f, 0.82f};
  for (size_t k = 0; k < n; ++k) {
    const float lc = std::pow(L[k] / std::max(B[k], 1e-5f), 0.3f);
    for (int c = 0; c < 3; ++c) rgb[k * 3 + c] = k3[c] * std::pow(std::max(rgb[k * 3 + c], 0.f), g3[c]) * lc;
  }
}

// ---- one run -----------------------------------------------------------------------------------------------------------
struct Variant {
  const char* name;
  bool autoExp = true;
  bool repair = false;
  bool tone = false;         // DLSS 5 stand-in on the output (and the repair in its tones)
  bool clampUngated = false;  // no masks expected: the light clamp acts everywhere (the pre-mask behaviour)
  int flatFrames = -1;        // [DLSS] EdgeRepairFlatFrames (-1: the default)
  int frames = -1;            // [DLSS] EdgeRepairFrames (-1: the default)
  unsigned preset = 13;       // M
  int cls = 2;                // focus
};
struct Bin {
  double sStop = 0, aStop = 0, exc = 0, chroma = 0, flick = 0, flickC = 0;
  long n = 0, nf = 0;
};
struct Metrics {
  Bin dark[kAges + 2], bright[kAges + 2];
  bool failed = false;
  unsigned code = 0;
  std::vector<std::vector<float>> crops;  // the output at kCrop0.. (RGB, output size)
  std::vector<double> rawSig;             // per frame, a signature of DLSS's own output (before the repair)
};
ID3D11Texture2D* Tex(DXGI_FORMAT f, int w, int h, UINT bind) { return dlssrig::MakeTex(f, w, h, bind, nullptr, 0); }
std::vector<float> ReadOut(ID3D11Texture2D* out) {
  const std::vector<uint16_t> o = dlssrig::ReadTex<uint16_t>(out, kOW, kOH, 4);
  std::vector<float> r(static_cast<size_t>(kOW) * kOH * 3);
  for (size_t k = 0; k < static_cast<size_t>(kOW) * kOH && !o.empty(); ++k)
    for (int c = 0; c < 3; ++c) r[k * 3 + c] = HalfToFloat(o[k * 4 + c]);
  return r;
}
void WriteOut(ID3D11Texture2D* out, const std::vector<float>& rgb) {
  std::vector<uint16_t> h(static_cast<size_t>(kOW) * kOH * 4);
  for (size_t k = 0; k < static_cast<size_t>(kOW) * kOH; ++k) {
    for (int c = 0; c < 3; ++c) h[k * 4 + c] = dlssrig::ToHalf(rgb[k * 3 + c]);
    h[k * 4 + 3] = dlssrig::ToHalf(1.f);
  }
  g_c->UpdateSubresource(out, 0, nullptr, h.data(), kOW * 8, 0);
}
drep::CheekyStatusHead g_cheeky{};
void ResetModule() {
  drep::ReleaseAll();
  for (drep::Sizes& s : drep::g_sizes) s = drep::Sizes{};
}
int g_envFlat = -1;  // DREP_FLATFRAMES (dlssrig::ApplyVariantEnv)
bool g_instr = false;  // DAY_INSTR: print the passes' GPU time per run
Metrics Run(const SceneData& d, const Variant& va) {
  Metrics m;
  NgxParam* p = nullptr;
  if (!Ok(g_ngx.alloc(&p)) || !p) {
    m.failed = true;
    return m;
  }
  const unsigned flags = va.autoExp ? 0x6Bu : 0x2Bu;
  p->Set("Width", static_cast<unsigned>(kW)), p->Set("Height", static_cast<unsigned>(kH));
  p->Set("OutWidth", static_cast<unsigned>(kOW)), p->Set("OutHeight", static_cast<unsigned>(kOH));
  p->Set("PerfQualityValue", 1);
  p->Set("DLSS.Feature.Create.Flags", static_cast<int>(flags));
  p->Set("CreationNodeMask", 1u), p->Set("VisibilityNodeMask", 1u);
  p->Set("DLSS.Enable.Output.Subrects", 0);
  for (const char* k : dlssv::kHintKeys) p->Set(k, va.preset);
  void* h = nullptr;
  const unsigned cr = g_ngx.create(g_c, 1, p, &h);
  if (!Ok(cr) || !h) {
    m.failed = true, m.code = cr;
    g_ngx.destroy(p);
    return m;
  }
  ResetModule();
  drep::RememberSizes(h, kW, kH, kOW, kOH, flags, va.cls);
  ID3D11Texture2D* color = Tex(DXGI_FORMAT_R16G16B16A16_FLOAT, kW, kH, D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* depth = Tex(DXGI_FORMAT_R32_FLOAT, kW, kH, D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* mv = Tex(DXGI_FORMAT_R16G16_FLOAT, kW, kH, D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* out = Tex(DXGI_FORMAT_R16G16B16A16_FLOAT, kOW, kOH, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
  const float ev = 1.f;
  D3D11_SUBRESOURCE_DATA ei{&ev, 4, 4};
  D3D11_TEXTURE2D_DESC ed{};
  ed.Width = ed.Height = ed.MipLevels = ed.ArraySize = ed.SampleDesc.Count = 1;
  ed.Format = DXGI_FORMAT_R32_FLOAT, ed.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  ID3D11Texture2D* expo = nullptr;
  g_dev->CreateTexture2D(&ed, &ei, &expo);
  drep::g_on = va.repair, drep::g_injOn = false, drep::g_dead = false, drep::g_injDead = false;
  dmask::g_masksOn = !va.clampUngated, dmask::g_emOn = !va.clampUngated, dmask::g_lightOn = false;
  drep::Tuning tu;
  tu.Set(::dkeys::kEdgeRepair, 1);
  if (g_envFlat >= 0) tu.Set(::dkeys::kEdgeRepairFlatFrames, g_envFlat);
  if (va.flatFrames >= 0) tu.Set(::dkeys::kEdgeRepairFlatFrames, va.flatFrames);
  if (va.frames >= 0) tu.Set(::dkeys::kEdgeRepairFrames, va.frames);
  drep::g_tuning.Store(tu);
  drep::g_testCheeky = va.tone ? &g_cheeky : nullptr;
  drep::g_instr = g_instr && va.repair;
  for (int k = 0; k < drep::kSegCount; ++k) drep::g_segUs[k] = 0, drep::g_segN[k] = 0;
  drep::g_gpuUs = 0, drep::g_gpuN = 0;
  std::vector<float> prevE;  // per pixel: log errors r, g, b, chroma error r, g (5 floats), NaN where not measured
  for (int t = 0; t < kFrames; ++t) {
    g_c->UpdateSubresource(color, 0, nullptr, d.col[t].data(), kW * 8, 0);
    g_c->UpdateSubresource(depth, 0, nullptr, d.z[t].data(), kW * 4, 0);
    g_c->UpdateSubresource(mv, 0, nullptr, d.mv[t].data(), kW * 4, 0);
    float jx, jy;
    JitterOf(t, &jx, &jy);
    p->Set("Color", Res(color)), p->Set("Depth", Res(depth)), p->Set("MotionVectors", Res(mv)), p->Set("Output", Res(out));
    p->Set("ExposureTexture", Res(expo));
    p->Set("DLSS.Pre.Exposure", 1.f), p->Set("DLSS.Exposure.Scale", 1.f), p->Set("Sharpness", 0.f);
    p->Set("MV.Scale.X", 1.f), p->Set("MV.Scale.Y", 1.f);
    p->Set("Jitter.Offset.X", -jx), p->Set("Jitter.Offset.Y", -jy);
    p->Set("Reset", t == 0 ? 1 : 0);
    p->Set("DLSS.Render.Subrect.Dimensions.Width", static_cast<unsigned>(kW));
    p->Set("DLSS.Render.Subrect.Dimensions.Height", static_cast<unsigned>(kH));
    for (const char* k : {"DLSS.Input.Color.Subrect.Base.X", "DLSS.Input.Color.Subrect.Base.Y", "DLSS.Input.MV.Subrect.Base.X",
                          "DLSS.Input.MV.Subrect.Base.Y", "DLSS.Input.Depth.Subrect.Base.X", "DLSS.Input.Depth.Subrect.Base.Y",
                          "DLSS.Output.Subrect.Base.X", "DLSS.Output.Subrect.Base.Y"})
      p->Set(k, 0u);
    const unsigned er = g_ngx.eval(g_c, h, p, nullptr);
    if (!Ok(er)) {
      m.failed = true, m.code = er;
      break;
    }
    std::vector<float> o = ReadOut(out);
    {  // DLSS's own output (before the repair): a signature, to see whether the repair feeds DLSS's history
      double s = 0;
      for (size_t k = 0; k < o.size(); k += 3) s += o[k + 1] * static_cast<double>(1 + (k / 3) % 7);
      m.rawSig.push_back(s);
    }
    if (va.tone) {
      ToneSim(o);
      WriteOut(out, o);
      g_cheeky.magic = drep::kCheekyStatusMagic, g_cheeky.version = 1, g_cheeky.size = 128;
      g_cheeky.flags = drep::kCheekyNrOn | drep::kCheekyAttached, g_cheeky.nrEvalsPerSec = 90;
      g_cheeky.publishMs = GetTickCount64();
    }
    if (va.repair) {
      drep::After(g_c, h, p);
      o = ReadOut(out);
    }
    if (t >= kCrop0 && t < kCrop0 + kCropN) m.crops.push_back(o);
    std::vector<float> g(static_cast<size_t>(kOW) * kOH * 3);
    for (size_t k = 0; k < g.size(); ++k) g[k] = HalfToFloat(d.gt[t][k]);
    if (va.tone) ToneSim(g);
    const size_t n = static_cast<size_t>(kOW) * kOH;
    std::vector<float> E(n * 5, std::nanf(""));
    const float occL = va.tone ? 0.9f * std::pow(d.occLuma, 0.9f) : d.occLuma;
    for (size_t k = 0; k < n; ++k) {
      const int a = d.age[t][k];
      if (a < 0) continue;
      float e[5];
      float so = 0, sg = 0;
      for (int c = 0; c < 3; ++c) {
        const float oc = std::max(o[k * 3 + c], 0.f), gc = g[k * 3 + c];
        e[c] = std::log2((oc + 0.01f) / (gc + 0.01f));
        so += oc, sg += gc;
      }
      const float co[2] = {o[k * 3] / (so + 1e-4f), o[k * 3 + 1] / (so + 1e-4f)}, cg[2] = {g[k * 3] / (sg + 1e-4f), g[k * 3 + 1] / (sg + 1e-4f)};
      e[3] = co[0] - cg[0], e[4] = co[1] - cg[1];
      for (int c = 0; c < 5; ++c) E[k * 5 + c] = e[c];
      if (t < kWarm) continue;
      Bin& b = (d.dark[t][k] ? m.dark : m.bright)[std::min(a, kAges + 1)];
      const float lo = 0.2126f * o[k * 3] + 0.7152f * o[k * 3 + 1] + 0.0722f * o[k * 3 + 2];
      const float lg = 0.2126f * g[k * 3] + 0.7152f * g[k * 3 + 1] + 0.0722f * g[k * 3 + 2];
      const float es = std::log2((lo + 0.01f) / (lg + 0.01f));
      b.sStop += es, b.aStop += std::fabs(es), b.exc += (lo - lg) / occL, b.chroma += std::hypot(e[3], e[4]), ++b.n;
      if (!prevE.empty() && !std::isnan(prevE[k * 5])) {
        b.flick += (std::fabs(e[0] - prevE[k * 5]) + std::fabs(e[1] - prevE[k * 5 + 1]) + std::fabs(e[2] - prevE[k * 5 + 2])) / 3.f;
        b.flickC += std::hypot(e[3] - prevE[k * 5 + 3], e[4] - prevE[k * 5 + 4]);
        ++b.nf;
      }
    }
    prevE.swap(E);
  }
  if (g_instr && va.repair) {  // DAY_INSTR: the passes' GPU time (D3D11 timestamps, the module's own)
    drep::PollTiming(g_c);
    g_c->Flush();
    Sleep(50);
    drep::PollTiming(g_c);
    auto us = [](int k) { const uint64_t n = drep::g_segN[k].load(); return n ? static_cast<double>(drep::g_segUs[k].load()) / n : 0.0; };
    printf("  timing %s: age %.1f us, blend (with tone pass) %.1f us, whole %.1f us (%llu frames)\n", va.name, us(drep::kSegAge), us(drep::kSegBlend),
           drep::g_gpuN.load() ? static_cast<double>(drep::g_gpuUs.load()) / drep::g_gpuN.load() : 0.0, static_cast<unsigned long long>(drep::g_gpuN.load()));
  }
  drep::g_testCheeky = nullptr;
  g_ngx.release(h);
  g_ngx.destroy(p);
  ResetModule();
  dlssrig::Rel(color), dlssrig::Rel(depth), dlssrig::Rel(mv), dlssrig::Rel(out), dlssrig::Rel(expo);
  return m;
}

// ---- PNG (RGB, stored deflate) ----------------------------------------------------------------------------------------
uint32_t Crc(const uint8_t* b, size_t n, uint32_t c = 0xFFFFFFFFu) {
  static uint32_t tab[256];
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t x = i;
      for (int k = 0; k < 8; ++k) x = x & 1 ? 0xEDB88320u ^ (x >> 1) : x >> 1;
      tab[i] = x;
    }
    init = true;
  }
  for (size_t i = 0; i < n; ++i) c = tab[(c ^ b[i]) & 255] ^ (c >> 8);
  return c;
}
void WritePng(const std::string& path, int w, int h, const std::vector<uint8_t>& rgb) {
  std::vector<uint8_t> raw;
  for (int y = 0; y < h; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), rgb.begin() + static_cast<size_t>(y) * w * 3, rgb.begin() + static_cast<size_t>(y + 1) * w * 3);
  }
  std::vector<uint8_t> z = {0x78, 0x01};
  uint32_t a = 1, b = 0;
  for (uint8_t v : raw) a = (a + v) % 65521u, b = (b + a) % 65521u;
  for (size_t off = 0;;) {
    const size_t n = std::min<size_t>(65535, raw.size() - off);
    const bool last = off + n >= raw.size();
    z.push_back(last ? 1 : 0);
    z.push_back(static_cast<uint8_t>(n)), z.push_back(static_cast<uint8_t>(n >> 8));
    z.push_back(static_cast<uint8_t>(~n)), z.push_back(static_cast<uint8_t>((~n) >> 8));
    z.insert(z.end(), raw.begin() + off, raw.begin() + off + n);
    off += n;
    if (last) break;
  }
  const uint32_t ad = (b << 16) | a;
  for (int s = 24; s >= 0; s -= 8) z.push_back(static_cast<uint8_t>(ad >> s));
  FILE* f = nullptr;
  if (fopen_s(&f, path.c_str(), "wb") || !f) return;
  const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  fwrite(sig, 1, 8, f);
  auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
    const uint32_t n = static_cast<uint32_t>(data.size());
    const uint8_t len[4] = {static_cast<uint8_t>(n >> 24), static_cast<uint8_t>(n >> 16), static_cast<uint8_t>(n >> 8), static_cast<uint8_t>(n)};
    fwrite(len, 1, 4, f);
    std::vector<uint8_t> td(type, type + 4);
    td.insert(td.end(), data.begin(), data.end());
    fwrite(td.data(), 1, td.size(), f);
    const uint32_t c = Crc(td.data(), td.size()) ^ 0xFFFFFFFFu;
    const uint8_t cb[4] = {static_cast<uint8_t>(c >> 24), static_cast<uint8_t>(c >> 16), static_cast<uint8_t>(c >> 8), static_cast<uint8_t>(c)};
    fwrite(cb, 1, 4, f);
  };
  std::vector<uint8_t> ihdr = {static_cast<uint8_t>(w >> 24), static_cast<uint8_t>(w >> 16), static_cast<uint8_t>(w >> 8), static_cast<uint8_t>(w),
                               static_cast<uint8_t>(h >> 24), static_cast<uint8_t>(h >> 16), static_cast<uint8_t>(h >> 8), static_cast<uint8_t>(h),
                               8, 2, 0, 0, 0};
  chunk("IHDR", ihdr);
  chunk("IDAT", z);
  chunk("IEND", {});
  fclose(f);
}
// Display: log-luminance mapping over 0.005..8 (dark and bright both visible), colour kept (each channel by the same
// gain as its luma).
uint8_t Disp(float v, float l) {
  const float dl = std::clamp(std::log2(std::max(l, 1e-6f) / 0.005f) / std::log2(8.f / 0.005f), 0.f, 1.f);
  const float c = l > 1e-6f ? v / l * dl : dl;
  return static_cast<uint8_t>(std::clamp(c, 0.f, 1.f) * 255.f + 0.5f);
}
// A strip: rows = variants, columns = the ground truth then the kCropN frames, then |stops error| of the first frame.
void Strip(const std::string& path, const std::vector<std::vector<float>>& gts, const std::vector<const Metrics*>& rows, int cx0, int cy0,
           int cw, int ch) {
  cx0 = std::clamp(cx0, 0, kOW - cw), cy0 = std::clamp(cy0, 0, kOH - ch);
  const int S = 2, gap = 3, cols = kCropN + 2;
  const int W = cols * (cw * S + gap), H = static_cast<int>(rows.size()) * (ch * S + gap);
  std::vector<uint8_t> px(static_cast<size_t>(W) * H * 3, 255);
  auto put = [&](int col, int row, int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    for (int bb = 0; bb < S; ++bb)
      for (int aa = 0; aa < S; ++aa) {
        const size_t q = (static_cast<size_t>(row * (ch * S + gap) + y * S + bb) * W + col * (cw * S + gap) + x * S + aa) * 3;
        px[q] = r, px[q + 1] = g, px[q + 2] = b;
      }
  };
  for (size_t r = 0; r < rows.size(); ++r) {
    const std::vector<float>& gt = gts[r];
    for (int col = 0; col < cols; ++col)
      for (int y = 0; y < ch; ++y)
        for (int x = 0; x < cw; ++x) {
          const size_t k = static_cast<size_t>(cy0 + y) * kOW + cx0 + x;
          const std::vector<float>* im = col == 0 ? &gt : col <= kCropN ? (rows[r]->crops.size() >= static_cast<size_t>(col) ? &rows[r]->crops[col - 1] : nullptr)
                                                                      : (rows[r]->crops.empty() ? nullptr : &rows[r]->crops[0]);
          if (!im || im->empty()) continue;
          if (col <= kCropN) {
            const float l = 0.2126f * (*im)[k * 3] + 0.7152f * (*im)[k * 3 + 1] + 0.0722f * (*im)[k * 3 + 2];
            put(col, static_cast<int>(r), x, y, Disp((*im)[k * 3], l), Disp((*im)[k * 3 + 1], l), Disp((*im)[k * 3 + 2], l));
          } else {
            const float lo = 0.2126f * (*im)[k * 3] + 0.7152f * (*im)[k * 3 + 1] + 0.0722f * (*im)[k * 3 + 2];
            const float lg = 0.2126f * gt[k * 3] + 0.7152f * gt[k * 3 + 1] + 0.0722f * gt[k * 3 + 2];
            const float e = std::log2((lo + 0.01f) / (lg + 0.01f));
            const uint8_t q = static_cast<uint8_t>(255.f * std::clamp(1.f - std::fabs(e) / 2.f, 0.f, 1.f));
            if (e > 0.f) put(col, static_cast<int>(r), x, y, 255, q, q);  // too bright: red
            else put(col, static_cast<int>(r), x, y, q, q, 255);          // too dark: blue
          }
        }
  }
  WritePng(path, W, H, px);
}

// ---- reporting ---------------------------------------------------------------------------------------------------------
FILE* g_out = nullptr;
FILE* g_csv = nullptr;
void Out(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char b[4096];
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  fputs(b, stdout);
  if (g_out) fputs(b, g_out), fflush(g_out);
}
struct Range {
  int a0, a1;
  const char* name;
};
const Range kRanges[] = {{0, 2, "0-2"}, {3, 5, "3-5"}, {6, 11, "6-11"}, {12, 23, "12-23"}, {24, 47, "24-47"}, {48, 95, "48-95"}, {kAges + 1, kAges + 1, "stable"}};
Bin Sum(const Bin* bins, const Range& r) {
  Bin s;
  for (int a = r.a0; a <= r.a1; ++a) {
    s.sStop += bins[a].sStop, s.aStop += bins[a].aStop, s.exc += bins[a].exc, s.chroma += bins[a].chroma, s.n += bins[a].n;
    s.flick += bins[a].flick, s.flickC += bins[a].flickC, s.nf += bins[a].nf;
  }
  return s;
}
void Row(const char* scene, const char* variant, const Metrics& m, bool dark) {
  if (m.failed) {
    Out("| %s | %s | FAILED 0x%08X |\n", scene, variant, m.code);
    return;
  }
  const Bin* bins = dark ? m.dark : m.bright;
  Out("| %s | %s | %s |", scene, dark ? "dark" : "bright", variant);
  for (const Range& r : kRanges) {
    const Bin s = Sum(bins, r);
    if (!s.n) {
      Out(" - |");
      continue;
    }
    Out(" %+.2f / %.2f / %.1f / %.2f / %.3f |", s.sStop / s.n, s.aStop / s.n, 100.0 * s.exc / s.n, 100.0 * s.chroma / s.n, s.nf ? s.flick / s.nf : 0.0);
  }
  Out("\n");
  if (g_csv)
    for (int a = 0; a <= kAges + 1; ++a) {
      const Bin& b = bins[a];
      if (!b.n) continue;
      fprintf(g_csv, "%s,%s,%s,%d,%ld,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f\n", scene, dark ? "dark" : "bright", variant, a, b.n, b.sStop / b.n, b.aStop / b.n,
              100.0 * b.exc / b.n, 100.0 * b.chroma / b.n, b.nf ? b.flick / b.nf : 0.0, b.nf ? 100.0 * b.flickC / b.nf : 0.0);
    }
}
void Header() {
  Out("Cells: mean signed stops / mean |stops| / luma excess %% of the occluder / chroma error %% / flicker (mean |d log2 err| per frame)\n\n");
  Out("| scene | bg | variant |");
  for (const Range& r : kRanges) Out(" age %s |", r.name);
  Out("\n|---|---|---|");
  for (size_t i = 0; i < sizeof(kRanges) / sizeof(kRanges[0]); ++i) Out("---|");
  Out("\n");
}
}  // namespace dh

int wmain(int argc, wchar_t** argv) {
  using namespace dh;
  using dh::Metrics;
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 4) {
    fprintf(stderr, "Usage: dlss_day_harness <_nvngx.dll> <DLSS directory> <out dir> [all|quick]\n");
    return 2;
  }
  const std::wstring outDir = argv[3];
  const std::wstring mode = argc > 4 ? argv[4] : L"all";
  CreateDirectoryW(outDir.c_str(), nullptr);
  std::string od;
  for (wchar_t c : outDir) od += static_cast<char>(c);
  _wfopen_s(&g_out, (outDir + L"\\results.md").c_str(), L"w");
  _wfopen_s(&g_csv, (outDir + L"\\by_age.csv").c_str(), L"w");
  if (g_csv) fprintf(g_csv, "scene,bg,variant,age,n,signed_stops,abs_stops,luma_excess_pct,chroma_pct,flicker_stops,flicker_chroma_pct\n");
  _wfopen_s(&g_ngxLog, (outDir + L"\\ngx.log").c_str(), L"w");
  _wfopen_s(&g_log, (outDir + L"\\module.log").c_str(), L"w");
  IDXGIFactory6* fac = nullptr;
  if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory6), reinterpret_cast<void**>(&fac)))) return 1;
  IDXGIAdapter1* ad = nullptr;
  for (UINT i = 0; fac->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&ad)) !=
                   DXGI_ERROR_NOT_FOUND;
       ++i) {
    DXGI_ADAPTER_DESC1 d{};
    ad->GetDesc1(&d);
    if (d.VendorId == 0x10DE && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) break;
    dlssrig::Rel(ad);
  }
  if (!ad) {
    fprintf(stderr, "FAIL: no NVIDIA adapter\n");
    return 1;
  }
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  if (FAILED(D3D11CreateDevice(ad, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_c))) return 1;
  dlssrig::g_rig.dev = g_dev, dlssrig::g_rig.c = g_c;
  g_ngx.core = LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (!g_ngx.core) return 1;
  g_ngx.init = reinterpret_cast<InitFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_Init_Ext"));
  g_ngx.alloc = reinterpret_cast<AllocFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_AllocateParameters"));
  g_ngx.destroy = reinterpret_cast<DestroyFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_DestroyParameters"));
  g_ngx.create = reinterpret_cast<CreateFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_CreateFeature"));
  g_ngx.eval = reinterpret_cast<EvalFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_EvaluateFeature"));
  g_ngx.release = reinterpret_cast<ReleaseFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_ReleaseFeature"));
  if (!g_ngx.init || !g_ngx.alloc || !g_ngx.create || !g_ngx.eval) return 1;
  wchar_t temp[MAX_PATH]{};
  GetTempPathW(MAX_PATH, temp);
  const wchar_t* paths[]{argv[2]};
  FeatureCommonInfo info{{paths, 1}, nullptr, {reinterpret_cast<void*>(&NgxLog), 2, false}};
  bool inited = false;
  for (unsigned long long app : {241534723ULL, 231313132ULL})
    if (Ok(g_ngx.init(app, temp, g_dev, 0x13U, &info))) {
      inited = true;
      break;
    }
  if (!inited) {
    fprintf(stderr, "FAIL: NGX init\n");
    return 1;
  }
  if (!drep::Compile()) {
    fprintf(stderr, "FAIL: repair shaders: %s\n", drep::g_why);
    return 1;
  }
  drep::g_testHistoryGap = INT64_MAX;
  g_envFlat = dlssrig::ApplyVariantEnv();
  char envb[256];
  size_t envn = 0;
  const bool fast = getenv_s(&envn, envb, sizeof envb, "DAY_FAST") == 0 && envn > 0;
  g_instr = getenv_s(&envn, envb, sizeof envb, "DAY_INSTR") == 0 && envn > 0;
  std::string sceneFilter;
  if (getenv_s(&envn, envb, sizeof envb, "DAY_SCENES") == 0 && envn > 0) sceneFilter = std::string(",") + envb + ",";
  const Scene scenes[] = {
      {"dusk_strut_rgb", kStrut, false, 3.f, 4.5f, 600.f, 1.f, 0.f, 0.012f, 0.010f},
      {"dusk_alike_rgb", kStrut, false, 3.f, 4.5f, 600.f, 1.f, 0.f, 0.012f, 0.016f},
      {"strut_dark_flatnoise", kStrut, true, 3.f, 4.5f, 600.f, 0.25f, 0.06f},
      {"aircraft_dark_flatnoise", kAircraft, true, 3.f, 0.f, 0.f, 0.25f, 0.06f},
      {"strut_dark_flat", kStrut, true, 3.f, 4.5f, 600.f, 0.25f, 0.f},
      {"strut_dark_texnoise", kStrut, true, 3.f, 4.5f, 600.f, 1.f, 0.06f},
      {"strut_dark", kStrut, true, 3.f, 4.5f, 600.f},
      {"aircraft_dark", kAircraft, true, 3.f, 0.f, 0.f},
      {"strut_bright", kStrut, false, 3.f, 4.5f, 600.f},
      {"aircraft_bright", kAircraft, false, 3.f, 0.f, 0.f},
  };
  const bool quick = mode == L"quick";
  std::vector<Variant> vs;
  {
    Variant v{"dlss exptex (before)"};
    v.autoExp = false;
    vs.push_back(v);
    vs.push_back(Variant{"dlss auto (build)"});
    vs.push_back(Variant{"dlss auto (repeat)"});
    Variant r{"auto+repair (build)"};
    r.repair = true;
    vs.push_back(r);
    Variant re{"exptex+repair"};
    re.repair = true, re.autoExp = false;
    vs.push_back(re);
    Variant rf{"auto+repair flat 0"};
    rf.repair = true, rf.flatFrames = 0;
    vs.push_back(rf);
    Variant t{"dlss5 sim (no repair)"};
    t.tone = true;
    vs.push_back(t);
    Variant tr{"dlss5 sim+toned repair (build)"};
    tr.tone = tr.repair = true;
    vs.push_back(tr);
    Variant pe{"periph E auto"};
    pe.preset = 5, pe.cls = 1;
    vs.push_back(pe);
    Variant per{"periph E auto+repair"};
    per.preset = 5, per.cls = 1, per.repair = true;
    vs.push_back(per);
  }
  if (fast) {  // DAY_FAST: the four runs the sweep compares
    std::vector<Variant> keep;
    for (const Variant& v : vs)
      if (!strcmp(v.name, "dlss auto (build)") || !strcmp(v.name, "auto+repair (build)") || !strcmp(v.name, "dlss5 sim (no repair)") ||
          !strcmp(v.name, "dlss5 sim+toned repair (build)"))
        keep.push_back(v);
    vs.swap(keep);
  }
  Header();
  for (const Scene& sc : scenes) {
    if (quick && strcmp(sc.name, "strut_dark_flatnoise") != 0) continue;
    if (!sceneFilter.empty() && sceneFilter.find(std::string(",") + sc.name + ",") == std::string::npos) continue;
    const auto t0 = GetTickCount64();
    const SceneData d = Build(sc);
    printf("scene %s built in %llu ms\n", sc.name, static_cast<unsigned long long>(GetTickCount64() - t0));
    std::vector<dh::Metrics> ms;
    for (const Variant& v : vs) {
      ms.push_back(Run(d, v));
      Row(sc.name, v.name, ms.back(), sc.hangar || sc.worldScale < 0.1f);
    }
    // Feedback check: DLSS's own output (before the repair) with and without the repair after it.
    auto sigDiff = [&](size_t a, size_t b) {
      double mx = 0;
      for (size_t t = 0; t < ms[a].rawSig.size() && t < ms[b].rawSig.size(); ++t)
        mx = std::max(mx, std::fabs(ms[a].rawSig[t] - ms[b].rawSig[t]) / std::max(1.0, std::fabs(ms[a].rawSig[t])));
      return mx;
    };
    if (!fast) Out("<!-- %s: DLSS's own output (before any repair), max relative signature difference per frame: auto vs auto repeat %.3g "
        "(run-to-run); auto vs auto+repair %.3g; dlss5 sim vs dlss5+repair %.3g -->\n",
        sc.name, sigDiff(1, 2), sigDiff(1, 3), sigDiff(6, 7));
    // Strips around the occluder's trailing side at kCrop0.
    std::vector<std::vector<float>> gts;
    std::vector<const dh::Metrics*> rows;
    std::vector<float> g(static_cast<size_t>(kOW) * kOH * 3);
    for (size_t k = 0; k < g.size(); ++k) g[k] = HalfToFloat(d.gt[kCrop0][k]);
    std::vector<float> gtone = g;
    ToneSim(gtone);
    for (size_t i = 0; i < vs.size(); ++i) {
      rows.push_back(&ms[i]);
      gts.push_back(vs[i].tone ? gtone : g);
    }
    int cx, cy;
    if (sc.kind == kStrut) cx = static_cast<int>((sc.x0 - sc.vs * kCrop0 + 0.10f * (kH * 0.62f - kH * 0.5f)) * kRx) + 60, cy = static_cast<int>(kOH * 0.62f);
    else cx = static_cast<int>((kW * 0.5f - 64.f * 1.0f) * kRx) - 40, cy = static_cast<int>(kOH * 0.58f);
    const int cw = 200, ch = 110;
    Strip(od + "\\strip_" + sc.name + ".png", gts, rows, cx - cw / 2, cy - ch / 2, cw, ch);
  }
  Out("\nRows of each strip PNG, top to bottom:");
  for (const Variant& v : vs) Out(" [%s]", v.name);
  Out("\nColumns: ground truth at frame %d, the output at frames %d..%d, |stops error| at frame %d (red: too bright, blue: too dark, 2 stops full).\n",
      kCrop0, kCrop0, kCrop0 + kCropN - 1, kCrop0);
  Out("\nPASS: harness finished\n");
  if (g_out) fclose(g_out);
  if (g_csv) fclose(g_csv);
  fflush(nullptr);
  _exit(0);
}
