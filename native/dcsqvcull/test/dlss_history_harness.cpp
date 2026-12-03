// Offline harness for [DLSS] HistoryFix (research prototype, 2026-12-01; report:
// artifacts/research/fg-ghosting-2026-12-01-review/HISTORY-FIX-PROTOTYPE.md). Real DLSS on an NVIDIA GPU, no DCS:
// a D3D11 DLSS SR feature created as DCS creates it (flags 0x2b: HDR, low-res MVs, inverted depth, sharpening; MVs in
// render px current -> previous; DCS's own nvngx_dlss.dll through the NGX core of the installed driver) is fed synthetic
// sequences with an exact ground truth (16 samples per output pixel):
//   dusk_strut       a dark canopy strut moving 1.5 render px a frame against a dark sky / terrain (low contrast)
//   dusk_strut_fast  the same at 3 px a frame of parallax
//   day_strut        the first at day contrast
//   dusk_aircraft    an aircraft crossing a flat dusk sky at 6 px a frame, still camera
//   static_lines     still camera, Halton jitter, a 0.3-px wire, a 0.5-px diagonal wire, a 2-px aircraft dot
// Each sequence runs through the module's own code paths around the real NGX evaluation: plain DLSS, DLSS + the
// repair after it (drep::After, the shipping defaults of [DLSS] EdgeRepair=1), DLSS + HistoryFix before it
// (drep::HistoryFix), both; on dusk_strut also NGX's mask inputs fed an ideal "uncovered" mask, a margin sweep and an
// exposure check. Metrics against the ground truth (output resolution): the trail in the just-uncovered strip by age,
// the edge pixels, the ring next to the occluder, the stable world, the occluder itself, flicker, new artefacts.
// Built with the module's tests (CMake target DcsQvCullDlssHistoryHarness), never run by ctest (it needs the GPU):
//   dlss_history_harness <_nvngx.dll> <DLSS directory> <out dir> [all|quick|cost]
#include "../src/main.cpp"
#include <d3d11.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <thread>
#include "dlss_rig.h"

namespace hh {

namespace drep = dlssv::life::drep;
using dlssv::NgxParam;
using dlssv::D3D11Res;

// ---- NGX ------------------------------------------------------------------------------------------------------------
struct PathList { const wchar_t* const* paths; unsigned count; };
struct LoggingInfo { void* callback; int level; bool disable_sinks; };
struct FeatureCommonInfo { PathList paths; void* internal; LoggingInfo logging; };
using InitFn = unsigned (*)(unsigned long long, const wchar_t*, ID3D11Device*, unsigned, const FeatureCommonInfo*);
using AllocFn = unsigned (*)(NgxParam**);
using DestroyFn = unsigned (*)(NgxParam*);
using CreateFn = unsigned (*)(ID3D11DeviceContext*, unsigned, NgxParam*, void**);
using EvalFn = unsigned (*)(ID3D11DeviceContext*, const void*, const NgxParam*, void*);
using ReleaseFn = unsigned (*)(void*);
using ShutdownFn = unsigned (*)(ID3D11Device*);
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
  ShutdownFn shutdown = nullptr;
};
Ngx g_ngx;
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_c = nullptr;
IDXGIAdapter1* g_adapter = nullptr;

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

enum Kind { kStrut = 0, kAircraft = 1, kLines = 2 };
struct Scene {
  const char* name;
  Kind kind;
  float bgLo, bgHi, skyLo, skyHi;  // world (linear HDR)
  float occ, occTex;               // the occluder's colour and texture amplitude
  float vb, vs;                    // background pan and occluder screen speed (render px a frame)
  float x0;                        // the occluder's start (render px)
  float exposure = 1.f;            // DLSS's ExposureTexture value
  float gain = 1.f;                // A1: every world value times this (DCS's real dusk / night magnitudes)
};
constexpr int kW = 768, kH = 512, kOW = 1152, kOH = 768;  // render / output (ratio 1.5, Quality)
constexpr float kR = static_cast<float>(kOW) / kW;
constexpr int kFrames = 48, kWarm = 12, kCropFrame = 30;

struct Smp {
  float v, z, mx, my;
  bool occ;
};
float Terrain(float u, float y, float lo, float hi, float* z) {
  const float yh = kH * 0.42f + 10.f * std::sin(u * 0.011f) + 4.f * std::sin(u * 0.037f + 1.f);
  if (y < yh) {
    *z = 0.f;
    return -1.f;  // sky
  }
  const float dd = std::clamp((y - yh) / (kH - yh), 0.f, 1.f);
  const float detail = Fbm(u * 0.06f, y * 0.09f, 1u, 4);
  const float fine = VNoise(u * 0.5f, y * 0.6f, 7u);
  const float fields = Fbm(u * 0.015f, y * 0.03f, 3u, 2) > 0.5f ? 1.f : 0.f;
  *z = 0.1f / (150.f + 4000.f * (1.f - dd) * (1.f - dd));
  return lo + (hi - lo) * std::clamp(0.55f * detail + 0.25f * fine + 0.2f * fields, 0.f, 1.f);
}
Smp Sample(const Scene& s, float x, float y, int t) {
  Smp r{};
  if (s.kind == kStrut || s.kind == kLines) {
    const float u = x + s.vb * t;
    float z;
    float v = Terrain(u, y, s.bgLo, s.bgHi, &z);
    if (v < 0.f) {
      const float yh = kH * 0.42f + 10.f * std::sin(u * 0.011f) + 4.f * std::sin(u * 0.037f + 1.f);
      v = s.skyHi - (s.skyHi - s.skyLo) * (y / yh) + 0.06f * (s.skyHi - s.skyLo) * (VNoise(u * 0.05f, y * 0.05f, 5u) - 0.5f);
    }
    r = {v, z, s.vb, 0.f, false};
    if (s.kind == kStrut) {
      const float xs = s.x0 - s.vs * t + 0.22f * (y - kH * 0.5f), hw = 8.f;
      const float l = x - xs;
      if (std::fabs(l) < hw) {
        const float shade = 0.85f + 0.15f * std::cos(l / hw * 1.5f);
        r = {s.occ * shade + s.occTex * (VNoise(l * 0.7f, y * 0.15f, 11u) - 0.5f) * 2.f, 0.1f / 0.7f, s.vs, 0.f, true};
      }
    } else {
      const bool wireA = std::fabs(x - 200.37f) < 0.15f;
      const bool wireB = std::fabs((x - 420.f) - 0.6f * (y - kH * 0.5f)) < 0.25f;
      const bool dot = (x - 600.f) * (x - 600.f) + (y - 150.f) * (y - 150.f) < 1.f;
      if (wireA || wireB || dot) r = {s.occ, 0.1f / 40.f, 0.f, 0.f, true};
    }
  } else {  // the aircraft over a flat sky, still camera
    const float v = s.skyLo + (s.skyHi - s.skyLo) * (y / kH) + 0.01f * (s.skyHi - s.skyLo) * (VNoise(x * 0.04f, y * 0.04f, 9u) - 0.5f);
    r = {v, 0.f, 0.f, 0.f, false};
    const float cx = s.x0 + s.vs * t, cy = kH * 0.5f, lx = x - cx, ly = y - cy;
    const bool fus = (lx / 40.f) * (lx / 40.f) + (ly / 6.f) * (ly / 6.f) < 1.f;
    const bool wing = lx > -14.f && lx < 10.f && std::fabs(ly) < 30.f * (1.f - (lx + 14.f) / 24.f);
    const bool tail = lx < -28.f && lx > -40.f && ly < 0.f && ly > -14.f * (1.f - (-28.f - lx) / 12.f) - 4.f;
    if (fus || wing || tail)
      r = {s.occ + s.occTex * (VNoise(lx * 0.3f, ly * 0.3f, 13u) - 0.5f) * 2.f, 0.1f / 300.f, -s.vs, 0.f, true};
  }
  r.v *= s.gain;
  return r;
}
void JitterOf(int t, float* jx, float* jy) {
  const int i = (t % 16) + 1;
  *jx = dlssrig::Halton(i, 2) - 0.5f, *jy = dlssrig::Halton(i, 3) - 0.5f;
}

// Region codes per output pixel and frame (from the ground truth's occluder coverage).
enum Region : uint8_t { kStable = 0, kTrail0 = 1 /* .. kTrail0 + 7 */, kRing = 9, kEdge = 10, kInside = 11, kOther = 12 };
struct SceneData {
  std::vector<std::vector<uint16_t>> col;  // RGBA16F, render size
  std::vector<std::vector<float>> z;       // R32F
  std::vector<std::vector<uint16_t>> mv;   // RG16F
  std::vector<std::vector<uint8_t>> mask0;  // the texels uncovered this frame (exact, not dilated)
  std::vector<std::vector<uint8_t>> mask;  // R8: the ideal "uncovered in the last 2 frames" texels (NGX mask variants)
  std::vector<std::vector<float>> gt;      // output size
  std::vector<std::vector<uint8_t>> reg;   // Region
  float contrast = 1.f;                    // |occluder - background| (the metrics' unit)
  float occMean = 0.f;
};
SceneData Build(const Scene& s) {
  SceneData d;
  d.col.resize(kFrames), d.z.resize(kFrames), d.mv.resize(kFrames), d.mask.resize(kFrames), d.mask0.resize(kFrames), d.gt.resize(kFrames), d.reg.resize(kFrames);
  std::vector<std::vector<uint8_t>> cov(kFrames);
  for (int t = 0; t < kFrames; ++t) {
    float jx, jy;
    JitterOf(t, &jx, &jy);
    d.col[t].resize(static_cast<size_t>(kW) * kH * 4), d.z[t].resize(static_cast<size_t>(kW) * kH);
    d.mv[t].resize(static_cast<size_t>(kW) * kH * 2), d.mask[t].assign(static_cast<size_t>(kW) * kH, 0);
    d.mask0[t].assign(static_cast<size_t>(kW) * kH, 0);
    ParallelRows(kH, [&](int y) {
      for (int x = 0; x < kW; ++x) {
        const float px = x + 0.5f + jx, py = y + 0.5f + jy;
        const Smp m = Sample(s, px, py, t);
        const size_t k = static_cast<size_t>(y) * kW + x;
        d.col[t][k * 4] = d.col[t][k * 4 + 1] = d.col[t][k * 4 + 2] = dlssrig::ToHalf(m.v);
        d.col[t][k * 4 + 3] = dlssrig::ToHalf(1.f);
        d.z[t][k] = m.z;
        d.mv[t][k * 2] = dlssrig::ToHalf(m.mx), d.mv[t][k * 2 + 1] = dlssrig::ToHalf(m.my);
        // Ideal mask: the world here now, under the occluder at its previous position 1 or 2 frames ago.
        if (!m.occ && t > 0) {
          bool u = Sample(s, px + m.mx, py + m.my, t - 1).occ;
          if (u) d.mask0[t][k] = 1;
          if (!u && t > 1) u = Sample(s, px + 2.f * m.mx, py + 2.f * m.my, t - 2).occ;
          if (u) d.mask[t][k] = 255;
        }
      }
    });
    {  // dilate the mask by one texel
      std::vector<uint8_t> m2 = d.mask[t];
      for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
          if (d.mask[t][static_cast<size_t>(y) * kW + x]) continue;
          for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
              const int xx = x + dx, yy = y + dy;
              if (xx >= 0 && yy >= 0 && xx < kW && yy < kH && d.mask[t][static_cast<size_t>(yy) * kW + xx]) m2[static_cast<size_t>(y) * kW + x] = 255;
            }
        }
      d.mask[t].swap(m2);
    }
    d.gt[t].resize(static_cast<size_t>(kOW) * kOH), cov[t].resize(static_cast<size_t>(kOW) * kOH);
    ParallelRows(kOH, [&](int Y) {
      for (int X = 0; X < kOW; ++X) {
        float acc = 0.f;
        int c = 0;
        for (int b = 0; b < 4; ++b)
          for (int a = 0; a < 4; ++a) {
            const Smp m = Sample(s, (X + (a + 0.5f) / 4.f) / kR, (Y + (b + 0.5f) / 4.f) / kR, t);
            acc += m.v, c += m.occ ? 1 : 0;
          }
        d.gt[t][static_cast<size_t>(Y) * kOW + X] = acc / 16.f;
        cov[t][static_cast<size_t>(Y) * kOW + X] = static_cast<uint8_t>(c);
      }
    });
  }
  // Regions: frames since the pixel was last (partly) covered, the ring within 2 output px of the occluder.
  std::vector<int> since(static_cast<size_t>(kOW) * kOH, 1000);
  for (int t = 0; t < kFrames; ++t) {
    std::vector<uint8_t> nearOcc(static_cast<size_t>(kOW) * kOH, 0), tmp(static_cast<size_t>(kOW) * kOH, 0);
    for (int Y = 0; Y < kOH; ++Y)
      for (int X = 0; X < kOW; ++X) {
        bool any = false;
        for (int dx = -2; dx <= 2 && !any; ++dx) {
          const int xx = X + dx;
          any = xx >= 0 && xx < kOW && cov[t][static_cast<size_t>(Y) * kOW + xx] > 0;
        }
        tmp[static_cast<size_t>(Y) * kOW + X] = any;
      }
    for (int Y = 0; Y < kOH; ++Y)
      for (int X = 0; X < kOW; ++X) {
        bool any = false;
        for (int dy = -2; dy <= 2 && !any; ++dy) {
          const int yy = Y + dy;
          any = yy >= 0 && yy < kOH && tmp[static_cast<size_t>(yy) * kOW + X];
        }
        nearOcc[static_cast<size_t>(Y) * kOW + X] = any;
      }
    d.reg[t].resize(static_cast<size_t>(kOW) * kOH);
    for (size_t k = 0; k < nearOcc.size(); ++k) {
      const uint8_t c = cov[t][k];
      int& sc = since[k];
      if (c > 0) sc = -1;
      else sc = sc < 0 ? 0 : std::min(sc + 1, 1000);
      Region r;
      if (c == 16) r = kInside;
      else if (c > 0) r = kEdge;
      else if (nearOcc[k]) r = kRing;
      else if (sc <= 7) r = static_cast<Region>(kTrail0 + sc);
      else if (sc >= 16) r = kStable;
      else r = kOther;
      d.reg[t][k] = r;
    }
  }
  const float bgMean = s.kind == kAircraft ? 0.5f * (s.skyLo + s.skyHi) : 0.5f * (s.bgLo + s.bgHi);
  d.occMean = s.occ * (s.kind == kStrut ? 0.93f : 1.f);
  // The metrics' unit: the occluder against the background, at least a quarter of the background's range (a strut
  // that looks like the terrain is measured against the terrain's own contrast).
  const float range = s.kind == kAircraft ? s.skyHi - s.skyLo : s.bgHi - s.bgLo;
  d.contrast = std::max({std::fabs(bgMean - d.occMean), 0.25f * range, 1e-6f}) * s.gain;
  d.occMean *= s.gain;
  return d;
}

// ---- one run: a DLSS feature over a sequence ------------------------------------------------------------------------
struct Variant {
  const char* name;
  bool hist = false, repair = false;
  const char* maskParam = nullptr;  // an NGX mask input fed the ideal mask
  float margin = 2.f;
  float exposure = 0.f;  // 0: the scene's
  // DLSS's Jitter.Offset = the sample's offset from the texel centre times this. -1 is DLSS's convention (measured here:
  // static_lines' error drops 3.5x against +1); the repair (After) reads the same parameter.
  float jitterSign = -1.f;
  bool repairFlip = false;  // the repair reads the jitter with the opposite sign (DLSS evaluated with the right one)
  bool probe = false;       // mechanism probe: the age-0 texels' motion pointed into the sky (row 40)
  float preExposure = 1.f;  // A1: DLSS.Pre.Exposure
  bool autoExp = false;     // A1: NVSDK_NGX_DLSS_Feature_Flags_AutoExposure (0x40) at creation ([DLSS] ForceAutoExposure)
};
struct Metrics {
  double trail[8] = {}, frac[8] = {};
  long trailN[8] = {}, fracN[8] = {};
  double stable = 0, edge = 0, ring = 0, inside = 0, all = 0, flick = 0, flickLine = 0;
  long stableN = 0, edgeN = 0, ringN = 0, insideN = 0, allN = 0, flickN = 0, flickLineN = 0;
  long artefacts = 0;     // non-trail pixels with an error above half the contrast (summed over the measured frames)
  long redirected = 0;    // texels whose motion HistoryFix changed (summed)
  double outSum = 0, gtSum = 0;  // A1: the stable world's mean output against its truth (does a lever rescale the image?)
  int frames = 0;
  bool failed = false;
  unsigned failCode = 0;
  std::vector<float> crop;  // the output at kCropFrame (R)
};
ID3D11Texture2D* Tex(DXGI_FORMAT f, int w, int h, UINT bind, const void* data = nullptr, UINT pitch = 0) {
  return dlssrig::MakeTex(f, w, h, bind, data, pitch);
}
std::vector<float> ReadOut(ID3D11Texture2D* out) {
  const std::vector<uint16_t> o = dlssrig::ReadTex<uint16_t>(out, kOW, kOH, 4);
  std::vector<float> r(static_cast<size_t>(kOW) * kOH);
  for (size_t k = 0; k < r.size() && !o.empty(); ++k) r[k] = HalfToFloat(o[k * 4]);
  return r;
}
void Out(const char* fmt, ...);
void ResetModule() {
  drep::ReleaseAll();
  for (drep::Sizes& s : drep::g_sizes) s = drep::Sizes{};
}
Metrics Run(const Scene& sc, const SceneData& d, const Variant& va, unsigned preset) {
  Metrics m;
  NgxParam* p = nullptr;
  if (!Ok(g_ngx.alloc(&p)) || !p) {
    m.failed = true;
    return m;
  }
  p->Set("Width", static_cast<unsigned>(kW)), p->Set("Height", static_cast<unsigned>(kH));
  p->Set("OutWidth", static_cast<unsigned>(kOW)), p->Set("OutHeight", static_cast<unsigned>(kOH));
  p->Set("PerfQualityValue", 2);  // MaxQuality (1.5)
  p->Set("DLSS.Feature.Create.Flags", va.autoExp ? 0x6B : 0x2B);
  p->Set("CreationNodeMask", 1u), p->Set("VisibilityNodeMask", 1u);
  p->Set("DLSS.Enable.Output.Subrects", 0);
  for (const char* k : dlssv::kHintKeys) p->Set(k, preset);
  void* h = nullptr;
  const unsigned cr = g_ngx.create(g_c, 1, p, &h);
  if (!Ok(cr) || !h) {
    m.failed = true, m.failCode = cr;
    g_ngx.destroy(p);
    return m;
  }
  ResetModule();
  drep::RememberSizes(h, kW, kH, kOW, kOH, 0x2Bu, dlssv::kPeriph);
  static bool dllLogged = false;
  if (!dllLogged) {
    dllLogged = true;
    wchar_t path[MAX_PATH] = L"(not loaded)";
    if (HMODULE dm = GetModuleHandleW(L"nvngx_dlss.dll")) GetModuleFileNameW(dm, path, MAX_PATH);
    Out("DLSS module: %ls\n", path);
  }
  ID3D11Texture2D* color = Tex(DXGI_FORMAT_R16G16B16A16_FLOAT, kW, kH, D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* depth = Tex(DXGI_FORMAT_R32_FLOAT, kW, kH, D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* mv = Tex(DXGI_FORMAT_R16G16_FLOAT, kW, kH, D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* mask = Tex(DXGI_FORMAT_R8_UNORM, kW, kH, D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* out = Tex(DXGI_FORMAT_R16G16B16A16_FLOAT, kOW, kOH, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
  const float ev = va.exposure > 0.f ? va.exposure : sc.exposure;
  D3D11_SUBRESOURCE_DATA ei{&ev, 4, 4};
  D3D11_TEXTURE2D_DESC ed{};
  ed.Width = ed.Height = ed.MipLevels = ed.ArraySize = ed.SampleDesc.Count = 1;
  ed.Format = DXGI_FORMAT_R32_FLOAT, ed.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  ID3D11Texture2D* expo = nullptr;
  g_dev->CreateTexture2D(&ed, &ei, &expo);
  drep::g_on = va.repair, drep::g_injOn = false, drep::g_histOn = va.hist, drep::g_dead = false, drep::g_injDead = false, drep::g_histDead = false;
  drep::Tuning tu;  // the keys' defaults; EdgeRepair=1 (what the app writes)
  tu.mode = 1;
  drep::g_tuning.Store(tu);
  drep::g_histMargin = va.margin;
  std::vector<float> prev;
  for (int t = 0; t < kFrames; ++t) {
    g_c->UpdateSubresource(color, 0, nullptr, d.col[t].data(), kW * 8, 0);
    g_c->UpdateSubresource(depth, 0, nullptr, d.z[t].data(), kW * 4, 0);
    if (va.probe) {
      std::vector<uint16_t> pm = d.mv[t];
      for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x)
          if (d.mask0[t][static_cast<size_t>(y) * kW + x]) {
            pm[(static_cast<size_t>(y) * kW + x) * 2] = dlssrig::ToHalf(0.f);
            pm[(static_cast<size_t>(y) * kW + x) * 2 + 1] = dlssrig::ToHalf(40.f - y);
            if (t >= kWarm) ++m.redirected;
          }
      g_c->UpdateSubresource(mv, 0, nullptr, pm.data(), kW * 4, 0);
    } else {
      g_c->UpdateSubresource(mv, 0, nullptr, d.mv[t].data(), kW * 4, 0);
    }
    if (va.maskParam) g_c->UpdateSubresource(mask, 0, nullptr, d.mask[t].data(), kW, 0);
    float jx, jy;
    JitterOf(t, &jx, &jy);
    p->Set("Color", Res(color)), p->Set("Depth", Res(depth)), p->Set("MotionVectors", Res(mv)), p->Set("Output", Res(out));
    p->Set("ExposureTexture", Res(expo));
    p->Set("DLSS.Pre.Exposure", va.preExposure), p->Set("DLSS.Exposure.Scale", 1.f), p->Set("Sharpness", 0.f);
    p->Set("MV.Scale.X", 1.f), p->Set("MV.Scale.Y", 1.f);
    p->Set("Jitter.Offset.X", va.jitterSign * jx), p->Set("Jitter.Offset.Y", va.jitterSign * jy);
    p->Set("Reset", t == 0 ? 1 : 0);
    p->Set("DLSS.Render.Subrect.Dimensions.Width", static_cast<unsigned>(kW));
    p->Set("DLSS.Render.Subrect.Dimensions.Height", static_cast<unsigned>(kH));
    for (const char* k : {"DLSS.Input.Color.Subrect.Base.X", "DLSS.Input.Color.Subrect.Base.Y", "DLSS.Input.MV.Subrect.Base.X",
                          "DLSS.Input.MV.Subrect.Base.Y", "DLSS.Input.Depth.Subrect.Base.X", "DLSS.Input.Depth.Subrect.Base.Y",
                          "DLSS.Output.Subrect.Base.X", "DLSS.Output.Subrect.Base.Y"})
      p->Set(k, 0u);
    if (va.maskParam) {
      p->Set(va.maskParam, Res(mask));
      std::string b = va.maskParam;
      if (b.size() > 5 && b.compare(b.size() - 5, 5, ".Mask") == 0) {
        b.resize(b.size() - 5);
        p->Set((b + ".Subrect.Base.X").c_str(), 0u), p->Set((b + ".Subrect.Base.Y").c_str(), 0u);
      }
    }
    drep::Saved sv;
    if (va.hist) drep::HistoryFix(g_c, h, p, &sv);
    if (va.hist && t >= kWarm && sv.set) {
      for (drep::ViewState& v : drep::g_v)
        if (v.handle == h && v.hist) {
          const std::vector<uint16_t> hm = dlssrig::ReadTex<uint16_t>(v.hist, kW, kH, 2);
          for (size_t k = 0; k + 1 < hm.size(); k += 2)
            m.redirected += (hm[k] != d.mv[t][k] || hm[k + 1] != d.mv[t][k + 1]) ? 1 : 0;
        }
    }
    const unsigned er = g_ngx.eval(g_c, h, p, nullptr);
    drep::RestoreParams(p, sv);
    if (!Ok(er)) {
      m.failed = true, m.failCode = er;
      break;
    }
    if (va.repairFlip) p->Set("Jitter.Offset.X", -va.jitterSign * jx), p->Set("Jitter.Offset.Y", -va.jitterSign * jy);
    if (va.repair) drep::After(g_c, h, p);
    const std::vector<float> o = ReadOut(out);
    if (t == kCropFrame) m.crop = o;
    if (t >= kWarm) {
      ++m.frames;
      const float C = d.contrast;
      for (size_t k = 0; k < o.size(); ++k) {
        const float g = d.gt[t][k], e = std::fabs(o[k] - g) / C;
        const uint8_t r = d.reg[t][k];
        m.all += e, ++m.allN;
        if (r >= kTrail0 && r < kTrail0 + 8) {
          const int a = r - kTrail0;
          m.trail[a] += e, ++m.trailN[a];
          const float den = d.occMean - g;
          if (std::fabs(den) > 0.25f * C) m.frac[a] += (o[k] - g) / den, ++m.fracN[a];
        } else {
          if (e > 0.5f) ++m.artefacts;
          if (r == kStable) m.stable += e, ++m.stableN, m.outSum += o[k], m.gtSum += g;
          else if (r == kEdge) m.edge += e, ++m.edgeN;
          else if (r == kRing) m.ring += e, ++m.ringN;
          else if (r == kInside) m.inside += e, ++m.insideN;
        }
        if (!prev.empty() && sc.kind == kLines) {
          const float f = std::fabs(o[k] - prev[k]) / C;
          m.flick += f, ++m.flickN;
          if (r == kEdge || r == kRing) m.flickLine += f, ++m.flickLineN;
        }
      }
      prev = o;
    }
  }
  g_ngx.release(h);
  g_ngx.destroy(p);
  ResetModule();
  dlssrig::Rel(color), dlssrig::Rel(depth), dlssrig::Rel(mv), dlssrig::Rel(mask), dlssrig::Rel(out), dlssrig::Rel(expo);
  return m;
}

// ---- PNG (stored deflate) ---------------------------------------------------------------------------------------------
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
void WritePng(const std::string& path, int w, int h, const std::vector<uint8_t>& gray) {
  std::vector<uint8_t> raw;
  for (int y = 0; y < h; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), gray.begin() + static_cast<size_t>(y) * w, gray.begin() + static_cast<size_t>(y + 1) * w);
  }
  std::vector<uint8_t> z = {0x78, 0x01};
  uint32_t a = 1, b = 0;
  for (uint8_t v : raw) a = (a + v) % 65521u, b = (b + a) % 65521u;
  for (size_t off = 0; off < raw.size() || off == 0;) {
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
                               8, 0, 0, 0, 0};
  chunk("IHDR", ihdr);
  chunk("IDAT", z);
  chunk("IEND", {});
  fclose(f);
}
// Panels side by side (crop cw x ch at cx0, cy0, scaled 3x): row 1 the images (contrast-stretched to the ground truth
// crop's range, gamma 2.2), row 2 the absolute errors (x errGain / contrast).
void CropPng(const std::string& path, const std::vector<const std::vector<float>*>& imgs, const std::vector<float>& gt, int cx0, int cy0,
             int cw, int ch, float contrast) {
  cx0 = std::clamp(cx0, 0, kOW - cw), cy0 = std::clamp(cy0, 0, kOH - ch);
  float lo = 1e30f, hi = -1e30f;
  for (int y = 0; y < ch; ++y)
    for (int x = 0; x < cw; ++x) {
      const float v = gt[static_cast<size_t>(cy0 + y) * kOW + cx0 + x];
      lo = std::min(lo, v), hi = std::max(hi, v);
    }
  const int S = 3, gap = 4, n = static_cast<int>(imgs.size()) + 1;
  const int W = n * cw * S + (n - 1) * gap, H = 2 * ch * S + gap;
  std::vector<uint8_t> px(static_cast<size_t>(W) * H, 255);
  for (int i = 0; i < n; ++i) {
    const std::vector<float>& im = i == 0 ? gt : *imgs[i - 1];
    for (int y = 0; y < ch; ++y)
      for (int x = 0; x < cw; ++x) {
        const size_t k = static_cast<size_t>(cy0 + y) * kOW + cx0 + x;
        const float v = std::clamp((im.empty() ? 0.f : im[k] - lo) / std::max(hi - lo, 1e-6f), 0.f, 1.f);
        const float e = std::clamp((im.empty() ? 0.f : std::fabs(im[k] - gt[k])) / contrast * 2.f, 0.f, 1.f);
        const uint8_t g = static_cast<uint8_t>(std::pow(v, 1.f / 2.2f) * 255.f + 0.5f);
        const uint8_t ge = static_cast<uint8_t>(255.f - e * 255.f);
        for (int b = 0; b < S; ++b)
          for (int a = 0; a < S; ++a) {
            px[static_cast<size_t>(y * S + b) * W + i * (cw * S + gap) + x * S + a] = g;
            px[static_cast<size_t>(ch * S + gap + y * S + b) * W + i * (cw * S + gap) + x * S + a] = ge;
          }
      }
  }
  WritePng(path, W, H, px);
}

// ---- reporting -------------------------------------------------------------------------------------------------------
FILE* g_out = nullptr;
void Out(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char b[4096];
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  fputs(b, stdout);
  if (g_out) fputs(b, g_out), fflush(g_out);
}
double Avg(double s, long n) { return n ? s / n : 0.0; }
void Row(const char* scene, const char* preset, const char* variant, const Metrics& m) {
  if (m.failed) {
    Out("| %s | %s | %s | FAILED 0x%08X |\n", scene, preset, variant, m.failCode);
    return;
  }
  double t02 = 0, t37 = 0, e = 0;
  long n02 = 0, n37 = 0;
  for (int a = 0; a < 8; ++a) {
    (a < 3 ? t02 : t37) += m.trail[a], (a < 3 ? n02 : n37) += m.trailN[a];
    e += m.trail[a];
  }
  double f02 = 0;
  long fn02 = 0;
  for (int a = 0; a < 3; ++a) f02 += m.frac[a], fn02 += m.fracN[a];
  Out("| %s | %s | %s | %.2f | %.2f | %.2f | %.1f | %.2f | %.2f | %.2f | %.2f | %.2f | %ld | %.1f |", scene, preset, variant,
      100.0 * Avg(m.trail[0], m.trailN[0]), 100.0 * Avg(t02, n02), 100.0 * Avg(t37, n37), m.frames ? e / m.frames : 0.0,
      100.0 * Avg(f02, fn02), 100.0 * Avg(m.edge, m.edgeN), 100.0 * Avg(m.ring, m.ringN), 100.0 * Avg(m.stable, m.stableN),
      100.0 * Avg(m.inside, m.insideN), m.artefacts, m.frames ? static_cast<double>(m.redirected) / m.frames : 0.0);
  if (m.flickN) Out(" flicker all %.3f %%, lines %.3f %%", 100.0 * Avg(m.flick, m.flickN), 100.0 * Avg(m.flickLine, m.flickLineN));
  Out("\n");
  Out("<!-- %s %s %s ages 0..7 (%% of contrast): %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f; strut fraction: %.3f %.3f %.3f %.3f -->\n", scene, preset,
      variant, 100.0 * Avg(m.trail[0], m.trailN[0]), 100.0 * Avg(m.trail[1], m.trailN[1]), 100.0 * Avg(m.trail[2], m.trailN[2]),
      100.0 * Avg(m.trail[3], m.trailN[3]), 100.0 * Avg(m.trail[4], m.trailN[4]), 100.0 * Avg(m.trail[5], m.trailN[5]),
      100.0 * Avg(m.trail[6], m.trailN[6]), 100.0 * Avg(m.trail[7], m.trailN[7]), Avg(m.frac[0], m.fracN[0]), Avg(m.frac[1], m.fracN[1]),
      Avg(m.frac[2], m.fracN[2]), Avg(m.frac[3], m.fracN[3]));
}
void Header() {
  Out("| scene | preset | variant | trail age0 %% | trail age0-2 %% | trail age3-7 %% | ghost energy (contrast px/frame) | strut "
      "fraction age0-2 %% | edge %% | ring %% | stable %% | occluder %% | artefact px | MV redirected/frame |\n");
  Out("|---|---|---|---|---|---|---|---|---|---|---|---|---|---|\n");
}

// ---- cost (DCS's periphery size) ---------------------------------------------------------------------------------------
void Cost(unsigned preset) {
  constexpr int W = 1204, H = 1188, OW = 2076, OH = 2048;
  NgxParam* p = nullptr;
  if (!Ok(g_ngx.alloc(&p))) return;
  p->Set("Width", static_cast<unsigned>(W)), p->Set("Height", static_cast<unsigned>(H));
  p->Set("OutWidth", static_cast<unsigned>(OW)), p->Set("OutHeight", static_cast<unsigned>(OH));
  p->Set("PerfQualityValue", 1);
  p->Set("DLSS.Feature.Create.Flags", 0x2B);
  p->Set("CreationNodeMask", 1u), p->Set("VisibilityNodeMask", 1u);
  for (const char* k : dlssv::kHintKeys) p->Set(k, preset);
  void* h = nullptr;
  if (!Ok(g_ngx.create(g_c, 1, p, &h)) || !h) {
    Out("cost: CreateFeature failed\n");
    return;
  }
  ResetModule();
  drep::RememberSizes(h, W, H, OW, OH, 0x2Bu, dlssv::kPeriph);
  ID3D11Texture2D* color = Tex(DXGI_FORMAT_R16G16B16A16_FLOAT, W, H, D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* depth = Tex(DXGI_FORMAT_R32_FLOAT, W, H, D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* mv = Tex(DXGI_FORMAT_R16G16_FLOAT, W, H, D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* out = Tex(DXGI_FORMAT_R16G16B16A16_FLOAT, OW, OH, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
  const float one = 1.f;
  D3D11_SUBRESOURCE_DATA ei{&one, 4, 4};
  D3D11_TEXTURE2D_DESC ed{};
  ed.Width = ed.Height = ed.MipLevels = ed.ArraySize = ed.SampleDesc.Count = 1;
  ed.Format = DXGI_FORMAT_R32_FLOAT, ed.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  ID3D11Texture2D* expo = nullptr;
  g_dev->CreateTexture2D(&ed, &ei, &expo);
  Scene sc{"cost", kStrut, 0.018f, 0.034f, 0.03f, 0.045f, 0.014f, 0.003f, 3.f, 4.5f, 900.f};
  std::vector<uint16_t> col(static_cast<size_t>(W) * H * 4), mvd(static_cast<size_t>(W) * H * 2);
  std::vector<float> zd(static_cast<size_t>(W) * H);
  D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, qt{D3D11_QUERY_TIMESTAMP, 0};
  std::vector<double> th, tr, td;
  double cpuHist = 0;
  int cpuN = 0;
  drep::Tuning tu;
  tu.mode = 1;
  drep::g_tuning.Store(tu);
  for (int pass = 0; pass < 2; ++pass) {  // 0: HistoryFix + DLSS + repair; 1: DLSS alone (a check of DLSS's own time)
    drep::g_on = pass == 0, drep::g_histOn = pass == 0;
    for (int t = 0; t < 120; ++t) {
      float jx, jy;
      JitterOf(t, &jx, &jy);
      ParallelRows(H, [&](int y) {
        for (int x = 0; x < W; ++x) {
          const Smp m = Sample(sc, (x + 0.5f + jx) * (static_cast<float>(kW) / W), (y + 0.5f + jy) * (static_cast<float>(kH) / H), t);
          const size_t k = static_cast<size_t>(y) * W + x;
          col[k * 4] = col[k * 4 + 1] = col[k * 4 + 2] = dlssrig::ToHalf(m.v), col[k * 4 + 3] = dlssrig::ToHalf(1.f);
          zd[k] = m.z, mvd[k * 2] = dlssrig::ToHalf(m.mx * W / kW), mvd[k * 2 + 1] = 0;
        }
      });
      g_c->UpdateSubresource(color, 0, nullptr, col.data(), W * 8, 0);
      g_c->UpdateSubresource(depth, 0, nullptr, zd.data(), W * 4, 0);
      g_c->UpdateSubresource(mv, 0, nullptr, mvd.data(), W * 4, 0);
      p->Set("Color", Res(color)), p->Set("Depth", Res(depth)), p->Set("MotionVectors", Res(mv)), p->Set("Output", Res(out));
      p->Set("ExposureTexture", Res(expo)), p->Set("MV.Scale.X", 1.f), p->Set("MV.Scale.Y", 1.f);
      p->Set("Jitter.Offset.X", jx), p->Set("Jitter.Offset.Y", jy), p->Set("Reset", t == 0 ? 1 : 0);
      p->Set("DLSS.Render.Subrect.Dimensions.Width", static_cast<unsigned>(W));
      p->Set("DLSS.Render.Subrect.Dimensions.Height", static_cast<unsigned>(H));
      ID3D11Query *dj = nullptr, *q[4] = {};
      g_dev->CreateQuery(&qd, &dj);
      for (auto*& x : q) g_dev->CreateQuery(&qt, &x);
      g_c->Begin(dj);
      g_c->End(q[0]);
      drep::Saved sv;
      LARGE_INTEGER a, b, f;
      QueryPerformanceCounter(&a);
      if (pass == 0) drep::HistoryFix(g_c, h, p, &sv);
      QueryPerformanceCounter(&b);
      QueryPerformanceFrequency(&f);
      if (pass == 0 && t >= 20) cpuHist += static_cast<double>(b.QuadPart - a.QuadPart) * 1e6 / f.QuadPart, ++cpuN;
      g_c->End(q[1]);
      g_ngx.eval(g_c, h, p, nullptr);
      drep::RestoreParams(p, sv);
      g_c->End(q[2]);
      if (pass == 0) drep::After(g_c, h, p);
      g_c->End(q[3]);
      g_c->End(dj);
      D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dd{};
      while (g_c->GetData(dj, &dd, sizeof(dd), 0) == S_FALSE) Sleep(0);
      UINT64 s[4] = {};
      for (int i = 0; i < 4; ++i)
        while (g_c->GetData(q[i], &s[i], 8, 0) == S_FALSE) Sleep(0);
      if (t >= 20 && !dd.Disjoint) {
        const double us = 1e6 / static_cast<double>(dd.Frequency);
        if (pass == 0) th.push_back((s[1] - s[0]) * us), tr.push_back((s[3] - s[2]) * us);
        td.push_back((s[2] - s[1]) * us);
      }
      dlssrig::Rel(dj);
      for (auto*& x : q) dlssrig::Rel(x);
    }
  }
  auto med = [](std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
  };
  Out("Cost at DCS's periphery size %dx%d -> %dx%d (median of 100 frames): HistoryFix GPU %.1f us (CPU on the render thread "
      "%.1f us mean), DLSS %.1f us, repair (After) GPU %.1f us\n",
      W, H, OW, OH, med(th), cpuN ? cpuHist / cpuN : 0.0, med(td), med(tr));
  g_ngx.release(h);
  g_ngx.destroy(p);
  ResetModule();
  dlssrig::Rel(color), dlssrig::Rel(depth), dlssrig::Rel(mv), dlssrig::Rel(out), dlssrig::Rel(expo);
}

// ---- A1: the exposure domain (artifacts/dlss-architecture-2026-12-03/A1_EXPOSURE.md) ------------------------------
FILE* g_csv = nullptr;
void RowA1(const char* dll, const char* scene, float mid, const char* preset, const char* variant, float ex, float pre, bool ae,
           const Metrics& m) {
  if (m.failed) {
    Out("| %s | %s | %s | %s | FAILED 0x%08X |\n", dll, scene, preset, variant, m.failCode);
    return;
  }
  double t02 = 0, t37 = 0, f02 = 0;
  long n02 = 0, n37 = 0, fn02 = 0;
  for (int a = 0; a < 8; ++a) (a < 3 ? t02 : t37) += m.trail[a], (a < 3 ? n02 : n37) += m.trailN[a];
  for (int a = 0; a < 3; ++a) f02 += m.frac[a], fn02 += m.fracN[a];
  const double exposedMid = ae ? -1.0 : static_cast<double>(mid) * ex / pre;
  const double ratio = m.gtSum > 0 ? m.outSum / m.gtSum : 0.0;
  Out("| %s | %s | %s | %s | %.3g | %.3g | %d | %.4f | %.2f | %.2f | %.2f | %.2f | %.3f | %.2f | %.2f | %.3f | %.3f | %.3f | %ld |\n", dll, scene, preset,
      variant, ex, pre, ae ? 1 : 0, exposedMid, 100.0 * Avg(m.trail[0], m.trailN[0]), 100.0 * Avg(t02, n02), 100.0 * Avg(t37, n37),
      100.0 * Avg(f02, fn02), 100.0 * Avg(m.stable, m.stableN), 100.0 * Avg(m.edge, m.edgeN), 100.0 * Avg(m.ring, m.ringN),
      100.0 * Avg(m.flick, m.flickN), 100.0 * Avg(m.flickLine, m.flickLineN), ratio, m.artefacts);
  if (g_csv) {
    fprintf(g_csv, "%s,%s,%s,%s,%g,%g,%d,%.6f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.5f,%.5f,%.5f,%ld\n", dll, scene, preset, variant, ex, pre,
            ae ? 1 : 0, exposedMid, 100.0 * Avg(m.trail[0], m.trailN[0]), 100.0 * Avg(t02, n02), 100.0 * Avg(t37, n37), 100.0 * Avg(f02, fn02),
            100.0 * Avg(m.stable, m.stableN), 100.0 * Avg(m.edge, m.edgeN), 100.0 * Avg(m.ring, m.ringN), 100.0 * Avg(m.flick, m.flickN),
            100.0 * Avg(m.flickLine, m.flickLineN), ratio, m.artefacts);
    fflush(g_csv);
  }
}
void HeaderA1() {
  Out("| DLL | scene | preset | variant | exposure tex | pre-exposure | AE | exposed mid | trail age0 %% | trail age0-2 %% | trail age3-7 %% | "
      "strut fraction age0-2 %% | stable %% | edge %% | ring %% | flicker all %% | flicker lines %% | out/truth (stable) | artefact px |\n");
  Out("|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|\n");
}
// The DCS calibration (module logs, 2026-11-30 / 12-02 rig flights): DCS hands DLSS its own exposure texture =
// ~0.22 / its adapted luminance: dusk (Iraq F-4E) 18.5 with a periphery log-average luminance ~0.0018; night (Kola F2)
// 28.8 with ~0.0004. The harness scenes are scaled (gain) so their mean sits at those magnitudes.
void RunA1(const char* dll, bool newDll, bool full) {
  struct Cal {
    const char* tag;
    float lum, dcsExposure;
  };
  const Cal cals[] = {{"dusk", 0.0018f, 18.5f}, {"night", 0.0004f, 28.8f}};
  struct Base {
    Scene s;
    float mean;  // the scene's mean world luminance at gain 1
  };
  const Base bases[] = {
      {{"strut", kStrut, 0.018f, 0.034f, 0.030f, 0.045f, 0.014f, 0.003f, 3.f, 4.5f, 600.f}, 0.031f},
      {{"strut_alike", kStrut, 0.018f, 0.034f, 0.030f, 0.045f, 0.023f, 0.004f, 3.f, 4.5f, 600.f}, 0.031f},
      {{"strut_fast", kStrut, 0.018f, 0.034f, 0.030f, 0.045f, 0.014f, 0.003f, 3.f, 6.f, 650.f}, 0.031f},
      {{"aircraft", kAircraft, 0.f, 0.f, 0.025f, 0.040f, 0.012f, 0.003f, 0.f, 6.f, 120.f}, 0.0325f},
      {{"static_lines", kLines, 0.12f, 0.45f, 0.50f, 0.85f, 0.04f, 0.f, 0.f, 0.f, 0.f}, 0.47f},
  };
  std::vector<std::pair<const char*, unsigned>> presets = {{"E", 5}, {"K", 11}};
  if (newDll) presets = {{"E", 5}, {"K", 11}, {"L", 12}, {"M", 13}};
  for (const Cal& cal : cals) {
    for (const Base& b : bases) {
      if (!full && strcmp(cal.tag, "night") == 0 && strcmp(b.s.name, "strut_fast") == 0) continue;
      Scene sc = b.s;
      sc.gain = cal.lum / b.mean;
      char sn[96];
      snprintf(sn, sizeof(sn), "%s_%s", cal.tag, b.s.name);
      sc.name = sn;
      const SceneData d = Build(sc);
      const float mid = cal.lum;                      // the scene's mean luminance as DCS renders it
      const float correct = 0.18f / mid;             // the exposure that maps it to mid-grey
      const float dcs = cal.dcsExposure;
      printf("A1 scene %s (gain %.4f, contrast %.6f)\n", sn, sc.gain, d.contrast);
      for (const auto& pc : presets) {
        struct V {
          const char* name;
          float ex, pre;
          bool ae, repair;
        };
        std::vector<V> vs = {
            {"(a) DCS inputs", dcs, 1.f, false, false},
            {"(b) exposure texture to mid-grey", correct, 1.f, false, false},
            {"(c) pre-exposure to mid-grey", dcs, dcs / correct, false, false},
            {"(d) auto exposure flag", dcs, 1.f, true, false},
        };
        if (pc.second == 5 || pc.second == 13) {
          vs.push_back({"(a) DCS inputs + repair", dcs, 1.f, false, true});
          vs.push_back({"(b) mid-grey + repair", correct, 1.f, false, true});
        }
        // The exposure curve: exposed mean 0.003 .. 1.5 (DCS's own point is (a)).
        if (b.s.kind == kStrut && strcmp(b.s.name, "strut_fast") != 0)
          for (float target : {0.003f, 0.01f, 0.06f, 0.5f, 1.5f}) {
            static char nm[8][48];
            static int ni = 0;
            char* n = nm[ni++ & 7];
            snprintf(n, 48, "sweep exposed mid %.3g", target);
            vs.push_back({n, target / mid, 1.f, false, false});
          }
        for (const V& v : vs) {
          Variant va{v.name};
          va.exposure = v.ex, va.preExposure = v.pre, va.autoExp = v.ae, va.repair = v.repair;
          const Metrics m = Run(sc, d, va, pc.second);
          RowA1(dll, sn, mid, pc.first, v.name, v.ex, v.pre, v.ae, m);
          if (m.failed && &v == &vs.front()) break;  // a preset this DLL does not take
        }
      }
      // NGX masks as a control on the newer DLL (and IsParticleMask, never tried): preset E and M, DCS inputs.
      if (newDll && b.s.kind == kStrut && strcmp(b.s.name, "strut_fast") != 0) {
        for (const auto& pc : std::vector<std::pair<const char*, unsigned>>{{"E", 5}, {"M", 13}})
          for (const char* mp : {"DLSS.Input.Bias.Current.Color.Mask", "DLSS.Input.Reduce.Ghost.Mask", "DLSS.DisocclusionMask",
                                 "GBuffer.DisocclusionMask", "TransparencyMask", "AnimatedTextureMask", "IsParticleMask"}) {
            Variant va{mp};
            va.maskParam = mp, va.exposure = dcs;
            char nm[128];
            snprintf(nm, sizeof(nm), "(a) + ideal mask in %s", mp);
            RowA1(dll, sn, mid, pc.first, nm, dcs, 1.f, false, Run(sc, d, va, pc.second));
          }
      }
    }
  }
  // The harness's own darkest case (where the 10-80x came from): dusk_strut_alike / aircraft at exposure 0.1, gain 1.
  for (const Base& b : {bases[1], bases[3]}) {
    Scene sc = b.s;
    char sn[96];
    snprintf(sn, sizeof(sn), "harness_%s_gain1", b.s.name);
    sc.name = sn;
    const SceneData d = Build(sc);
    for (const auto& pc : presets)
      for (float ex : {0.1f, 1.f, 0.18f / b.mean}) {
        Variant va{"x"};
        va.exposure = ex;
        RowA1(dll, sn, b.mean, pc.first, ex == 0.1f ? "exposure 0.1 (harness dark)" : ex == 1.f ? "exposure 1" : "exposure to mid-grey", ex, 1.f,
              false, Run(sc, d, va, pc.second));
      }
    for (const auto& pc : presets) {
      Variant va{"x"};
      va.exposure = 0.1f, va.autoExp = true;
      RowA1(dll, sn, b.mean, pc.first, "exposure 0.1 + auto exposure flag", 0.1f, 1.f, true, Run(sc, d, va, pc.second));
    }
  }
}

}  // namespace hh

int wmain(int argc, wchar_t** argv) {
  using namespace hh;
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 4) {
    fprintf(stderr, "Usage: dlss_history_harness <_nvngx.dll> <DLSS directory> <out dir> [all|quick|cost]\n");
    return 2;
  }
  const std::wstring outDir = argv[3];
  const std::wstring mode = argc > 4 ? argv[4] : L"all";
  CreateDirectoryW(outDir.c_str(), nullptr);
  auto narrow = [](const std::wstring& w) {
    std::string s;
    for (wchar_t c : w) s += static_cast<char>(c);
    return s;
  };
  const std::string od = narrow(outDir);
  _wfopen_s(&g_out, (outDir + L"\\results.md").c_str(), mode == L"cost" ? L"a" : L"w");
  _wfopen_s(&g_ngxLog, (outDir + L"\\ngx.log").c_str(), L"w");
  _wfopen_s(&g_log, (outDir + L"\\module.log").c_str(), L"w");
  IDXGIFactory6* fac = nullptr;
  if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory6), reinterpret_cast<void**>(&fac)))) return 1;
  for (UINT i = 0; fac->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1),
                                                   reinterpret_cast<void**>(&g_adapter)) != DXGI_ERROR_NOT_FOUND; ++i) {
    DXGI_ADAPTER_DESC1 d{};
    g_adapter->GetDesc1(&d);
    if (d.VendorId == 0x10DE && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
      wprintf(L"Hardware: %s\n", d.Description);
      break;
    }
    dlssrig::Rel(g_adapter);
  }
  if (!g_adapter) {
    fprintf(stderr, "FAIL: no NVIDIA adapter\n");
    return 1;
  }
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  if (FAILED(D3D11CreateDevice(g_adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_dev, nullptr, &g_c))) {
    fprintf(stderr, "FAIL: device\n");
    return 1;
  }
  dlssrig::g_rig.dev = g_dev, dlssrig::g_rig.c = g_c;
  g_ngx.core = LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (!g_ngx.core) {
    fprintf(stderr, "FAIL: NGX core\n");
    return 1;
  }
  g_ngx.init = reinterpret_cast<InitFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_Init_Ext"));
  g_ngx.alloc = reinterpret_cast<AllocFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_AllocateParameters"));
  g_ngx.destroy = reinterpret_cast<DestroyFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_DestroyParameters"));
  g_ngx.create = reinterpret_cast<CreateFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_CreateFeature"));
  g_ngx.eval = reinterpret_cast<EvalFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_EvaluateFeature"));
  g_ngx.release = reinterpret_cast<ReleaseFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_ReleaseFeature"));
  g_ngx.shutdown = reinterpret_cast<ShutdownFn>(GetProcAddress(g_ngx.core, "NVSDK_NGX_D3D11_Shutdown1"));
  if (!g_ngx.init || !g_ngx.alloc || !g_ngx.create || !g_ngx.eval) {
    fprintf(stderr, "FAIL: NGX exports\n");
    return 1;
  }
  wchar_t temp[MAX_PATH]{};
  GetTempPathW(MAX_PATH, temp);
  const wchar_t* paths[]{argv[2]};
  FeatureCommonInfo info{{paths, 1}, nullptr, {reinterpret_cast<void*>(&NgxLog), 2, false}};
  bool inited = false;
  for (unsigned long long app : {241534723ULL, 231313132ULL}) {
    const unsigned r = g_ngx.init(app, temp, g_dev, 0x13U, &info);
    printf("NVSDK_NGX_D3D11_Init app=%llu result=0x%08X\n", app, r);
    if (Ok(r)) {
      inited = true;
      break;
    }
  }
  if (!inited) {
    fprintf(stderr, "FAIL: NGX init\n");
    return 1;
  }
  if (!drep::Compile()) {
    fprintf(stderr, "FAIL: repair shaders: %s\n", drep::g_why);
    return 1;
  }
  if (drep::g_histBlob.empty()) {
    fprintf(stderr, "FAIL: HistoryFix shader: %s\n", drep::g_optWhy);
    return 1;
  }
  drep::g_testHistoryGap = INT64_MAX;
  dmask::g_lmOn = false, dmask::g_emOn = false, dmask::g_lightOn = false;
  if (mode == L"a1" || mode == L"a1new") {
    const std::string tag = argc > 5 ? narrow(argv[5]) : std::string(mode == L"a1new" ? "new" : "dcs");
    _wfopen_s(&g_csv, (outDir + L"\\a1.csv").c_str(), L"w");
    if (g_csv)
      fputs("dll,scene,preset,variant,exposure,pre,ae,exposed_mid,trail0,trail02,trail37,frac02,stable,edge,ring,flick,flick_lines,out_gt,artefacts\n", g_csv);
    HeaderA1();
    RunA1(tag.c_str(), mode == L"a1new", true);
    Out("\nPASS: A1 finished\n");
    if (g_out) fclose(g_out);
    if (g_csv) fclose(g_csv);
    fflush(nullptr);
    _exit(0);
  }
  if (mode == L"cost") {
    Cost(5);
    Cost(11);
    fflush(nullptr);
    _exit(0);
  }
  const Scene scenes[] = {
      {"dusk_strut", kStrut, 0.018f, 0.034f, 0.030f, 0.045f, 0.014f, 0.003f, 3.f, 4.5f, 600.f},
      {"dusk_strut_alike", kStrut, 0.018f, 0.034f, 0.030f, 0.045f, 0.023f, 0.004f, 3.f, 4.5f, 600.f},
      {"dusk_strut_fast", kStrut, 0.018f, 0.034f, 0.030f, 0.045f, 0.014f, 0.003f, 3.f, 6.f, 650.f},
      {"day_strut", kStrut, 0.12f, 0.45f, 0.50f, 0.85f, 0.04f, 0.01f, 3.f, 4.5f, 600.f},
      {"dusk_aircraft", kAircraft, 0.f, 0.f, 0.025f, 0.040f, 0.012f, 0.003f, 0.f, 6.f, 120.f},
      {"static_lines", kLines, 0.12f, 0.45f, 0.50f, 0.85f, 0.04f, 0.f, 0.f, 0.f, 0.f},
  };
  struct PresetCase {
    const char* name;
    unsigned v;
  };
  const PresetCase presets[] = {{"E", 5}, {"K", 11}, {"M", 13}};
  const bool quick = mode == L"quick";
  Header();
  for (const Scene& sc : scenes) {
    if (quick && strcmp(sc.name, "dusk_strut") != 0) continue;
    const auto t0 = GetTickCount64();
    const SceneData d = Build(sc);
    printf("scene %s built in %llu ms (contrast %.4f)\n", sc.name, static_cast<unsigned long long>(GetTickCount64() - t0), d.contrast);
    // One set: plain DLSS, the repair as shipped, the repair reading the jitter with the other sign, HistoryFix, both;
    // the crop of the four main ones at kCropFrame. exposure 0: the scene's.
    auto runSet = [&](const PresetCase& pc, float exposure, const char* tag) -> bool {
      char sn[96];
      snprintf(sn, sizeof(sn), "%s%s", sc.name, tag);
      Variant base{"dlss"}, rep{"dlss+repair"}, flip{"dlss+repair (repair jitter sign flipped)"}, hist{"dlss+historyfix"},
          both{"historyfix+dlss+repair"};
      rep.repair = true, flip.repair = flip.repairFlip = true, hist.hist = true, both.hist = both.repair = true;
      for (Variant* v : {&base, &rep, &flip, &hist, &both}) v->exposure = exposure;
      const hh::Metrics mb = Run(sc, d, base, pc.v);
      Row(sn, pc.name, base.name, mb);
      if (mb.failed) return false;  // a preset this DLSS does not take
      const hh::Metrics mr = Run(sc, d, rep, pc.v);
      Row(sn, pc.name, rep.name, mr);
      Row(sn, pc.name, flip.name, Run(sc, d, flip, pc.v));
      const hh::Metrics mh = Run(sc, d, hist, pc.v);
      Row(sn, pc.name, hist.name, mh);
      const hh::Metrics m2 = Run(sc, d, both, pc.v);
      Row(sn, pc.name, both.name, m2);
      const std::string png = od + "\\crop_" + sn + "_" + pc.name + ".png";
      if (sc.kind != kLines) {
        // The crop around the occluder at kCropFrame (its centre at 62 % of the height).
        const float cx = (sc.kind == kStrut ? sc.x0 - sc.vs * kCropFrame + 0.22f * (kH * 0.62f - kH * 0.5f) : sc.x0 + sc.vs * kCropFrame) * kR;
        const int cw = 160, ch = 96;
        const int cy = sc.kind == kStrut ? static_cast<int>(kOH * 0.62f) : static_cast<int>(kOH * 0.5f);
        CropPng(png, {&mb.crop, &mr.crop, &mh.crop, &m2.crop}, d.gt[kCropFrame], static_cast<int>(cx) - cw / 2, cy - ch / 2, cw, ch,
                d.contrast);
      } else {
        CropPng(png, {&mb.crop, &mr.crop, &mh.crop, &m2.crop}, d.gt[kCropFrame], static_cast<int>(200 * kR) - 40,
                static_cast<int>(kOH * 0.6f), 160, 96, d.contrast);
      }
      return true;
    };
    for (const PresetCase& pc : presets) {
      if (quick && pc.v != 5) continue;
      if (pc.v == 13) {  // M: does this DLSS take it? (plain DLSS only)
        if (strcmp(sc.name, "dusk_strut") == 0) {
          Variant base{"dlss (preset M requested)"};
          Row(sc.name, pc.name, base.name, Run(sc, d, base, pc.v));
        }
        continue;
      }
      if (!runSet(pc, 0.f, "")) continue;
      const bool dusk = strcmp(sc.name, "dusk_strut") == 0, alike = strcmp(sc.name, "dusk_strut_alike") == 0;
      if (dusk || alike || sc.kind == kAircraft) runSet(pc, 0.1f, " (exposure 0.1)");
      if (sc.kind == kLines && pc.v == 5) {
        Variant pos{"dlss (jitter sign +1)"};
        pos.jitterSign = 1.f;
        Row(sc.name, pc.name, pos.name, Run(sc, d, pos, pc.v));
      }
      if (sc.kind == kStrut && !strstr(sc.name, "fast")) {
        // Mechanism probe: the uncovered texels' motion pointed into the sky. A large age-0 error means DLSS reprojects
        // with those texels' own vectors (MV redirection can steer it); none means it does not.
        Variant pr{"probe: age-0 texels' motion into the sky"};
        pr.probe = true;
        Row(sc.name, pc.name, pr.name, Run(sc, d, pr, pc.v));
      }
      if (dusk) {
        for (float mg : {0.f, 1.f, 4.f}) {
          Variant v{"dlss+historyfix"};
          v.hist = true, v.margin = mg;
          char nm[64];
          snprintf(nm, sizeof(nm), "dlss+historyfix margin %.0f", mg);
          Row(sc.name, pc.name, nm, Run(sc, d, v, pc.v));
        }
        for (const char* mp : {"DLSS.Input.Bias.Current.Color.Mask", "DLSS.Input.Reduce.Ghost.Mask", "GBuffer.DisocclusionMask",
                               "TransparencyMask", "AnimatedTextureMask"}) {
          for (float ex : {0.f, 0.1f}) {
            Variant v{mp};
            v.maskParam = mp, v.exposure = ex;
            char nm[128];
            snprintf(nm, sizeof(nm), "dlss + ideal mask in %s%s", mp, ex > 0.f ? ", exposure 0.1" : "");
            Row(sc.name, pc.name, nm, Run(sc, d, v, pc.v));
          }
        }
        for (int k = 0; k < 3; ++k) {
          Variant v{"x"};
          v.exposure = 8.f;
          v.hist = k == 2, v.repair = k == 1;
          Row(sc.name, pc.name, k == 0 ? "dlss, exposure 8" : k == 1 ? "dlss+repair, exposure 8" : "dlss+historyfix, exposure 8",
              Run(sc, d, v, pc.v));
        }
      }
    }
  }
  Out("\nPASS: harness finished\n");
  if (g_out) fclose(g_out);
  fflush(nullptr);
  _exit(0);  // (no NGX shutdown or static teardown: the module's globals assume a DCS process)
}
