// The WARP rig every DLSS test shares (dlss_shader_bench_test.h, dlss_repair_quality_test.h, dlss_cost_test.h,
// dlss_lifecycle_test.h, dlss_validate_test.h, and test/dlss_jitter_harness.cpp): the device, textures in and out, an NGX parameter block stand-in, the
// shader compiler, Halton jitter and the half / small-float encodings the masks and depth copies use.
#pragma once
#include <map>

namespace dlssrig {

using dlssv::D3D11Res;
using dlssv::D3D12Res;

template <class T>
void Rel(T*& p) {
  if (p) p->Release(), p = nullptr;
}

// The shared WARP device (OpenWarp / CloseWarp around each test that drives drep::After / Before on it).
struct Rig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
};
inline Rig g_rig;
inline bool OpenWarp() {
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  return SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g_rig.dev, nullptr, &g_rig.c));
}
inline void CloseWarp() { Rel(g_rig.c), Rel(g_rig.dev); }

inline ID3D11Texture2D* MakeTex(DXGI_FORMAT fmt, int w, int h, UINT bind, const void* data, UINT pitch) {
  D3D11_TEXTURE2D_DESC d{};
  d.Width = w, d.Height = h, d.MipLevels = 1, d.ArraySize = 1, d.Format = fmt, d.SampleDesc.Count = 1;
  d.Usage = D3D11_USAGE_DEFAULT, d.BindFlags = bind;
  D3D11_SUBRESOURCE_DATA sd{data, pitch, 0};
  ID3D11Texture2D* t = nullptr;
  if (FAILED(g_rig.dev->CreateTexture2D(&d, data ? &sd : nullptr, &t))) return nullptr;
  return t;
}
// A texture's texels (row-major, tight; w x h x comps of T) through a staging copy.
template <class T>
std::vector<T> ReadTex(ID3D11Resource* res, int w, int h, int comps) {
  ID3D11Texture2D* src = nullptr;
  std::vector<T> out;
  if (FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&src)))) return out;
  D3D11_TEXTURE2D_DESC d{};
  src->GetDesc(&d);
  src->Release();
  d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
  ID3D11Texture2D* st = nullptr;
  if (FAILED(g_rig.dev->CreateTexture2D(&d, nullptr, &st))) return out;
  g_rig.c->CopyResource(st, res);
  D3D11_MAPPED_SUBRESOURCE m{};
  if (SUCCEEDED(g_rig.c->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
    out.resize(static_cast<size_t>(w) * h * comps);
    for (int y = 0; y < h; ++y)
      memcpy(&out[static_cast<size_t>(y) * w * comps], static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch,
             sizeof(T) * w * comps);
    g_rig.c->Unmap(st, 0);
  }
  st->Release();
  return out;
}
inline D3D11Res* AsRes(ID3D11Texture2D* t) { return reinterpret_cast<D3D11Res*>(static_cast<ID3D11Resource*>(t)); }
// A shader resource view of new texels (comps 32-bit floats a texel), or null.
inline ID3D11ShaderResourceView* SrvOf(DXGI_FORMAT fmt, int w, int h, const void* data, UINT pitch) {
  ID3D11Texture2D* t = MakeTex(fmt, w, h, D3D11_BIND_SHADER_RESOURCE, data, pitch);
  ID3D11ShaderResourceView* v = nullptr;
  if (t) g_rig.dev->CreateShaderResourceView(t, nullptr, &v);
  Rel(t);
  return v;
}

// d3dcompiler_47 from System32, as the module loads it (the test binary does not link it).
inline bool Compile(const char* src, size_t n, const char* target, ID3DBlob** code) {
  using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT,
                                     UINT, ID3DBlob**, ID3DBlob**);
  wchar_t sys[MAX_PATH];
  const UINT len = GetSystemDirectoryW(sys, MAX_PATH);
  HMODULE m = len && len < MAX_PATH ? LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str()) : nullptr;
  auto compile = m ? reinterpret_cast<CompileFn>(GetProcAddress(m, "D3DCompile")) : nullptr;
  if (!compile) return false;
  ID3DBlob* err = nullptr;
  const HRESULT hr = compile(src, n, "inj", nullptr, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code, &err);
  if (FAILED(hr) && err) printf("    %.*s\n", static_cast<int>(err->GetBufferSize()), static_cast<const char*>(err->GetBufferPointer()));
  Rel(err);
  return SUCCEEDED(hr);
}

// The shaders' input position (dlss_repair.h DREP_INPUT_POS) on the CPU: output pixel o of an output of size out over a
// render size in sits at render position (o + 0.5) * in / out; the jittered input's texel-centre space is
// p - jitter - 0.5 (jitter: the sample's offset, the negated Jitter.Offset).
inline float RenderPos(int o, float in, float out) { return (static_cast<float>(o) + 0.5f) * in / out; }
inline float InputPos(float p, float jitter) { return p - jitter - 0.5f; }

inline float Halton(int i, int b) {
  float f = 1.f, r = 0.f;
  for (; i > 0; i /= b) f /= static_cast<float>(b), r += f * static_cast<float>(i % b);
  return r;
}

// float -> half -> float, round to nearest even (as a UAV store of R16_FLOAT and f32tof16).
inline float HalfRound(float f) {
  uint32_t x;
  memcpy(&x, &f, 4);
  const uint32_t sign = x & 0x80000000u;
  x &= 0x7fffffffu;
  float a;
  memcpy(&a, &x, 4);
  if (a >= 65520.f) return sign ? -INFINITY : INFINITY;
  int e;
  std::frexp(a, &e);                         // a = m * 2^e, m in [0.5, 1)
  const int ulpExp = std::max(e - 11, -24);  // 11 significant bits; denormals below 2^-14
  const float ulp = std::ldexp(1.f, ulpExp);
  const float r = std::nearbyint(a / ulp) * ulp;  // exact: a / ulp is a power-of-two scaling
  return sign ? -r : r;
}
// The half bits of a float (round to nearest even, denormals kept).
inline uint16_t ToHalf(float f) {
  const float h = HalfRound(f);
  uint32_t x;
  memcpy(&x, &h, 4);
  const uint32_t s = (x >> 16) & 0x8000u, e = (x >> 23) & 0xffu, m = x & 0x7fffffu;
  if (e == 0) return static_cast<uint16_t>(s);
  const int ne = static_cast<int>(e) - 127 + 15;
  if (ne <= 0) return static_cast<uint16_t>(s | ((m | 0x800000u) >> (14 - ne)));
  return static_cast<uint16_t>(s | (ne << 10) | (m >> 13));
}
// A non-negative float as an unsigned small float of `mb` mantissa bits and a 5-bit exponent (bias 15): R11 / G11
// (mb 6), B10 (mb 5). Normal values only (0 below the smallest normal), rounded to nearest.
inline uint32_t SmallFloat(float v, int mb) {
  if (!(v > 0.f)) return 0;
  uint32_t b;
  memcpy(&b, &v, 4);
  int e = static_cast<int>((b >> 23) & 255) - 127 + 15;
  if (e <= 0) return 0;
  uint32_t m = (b & 0x7FFFFFu) + (1u << (22 - mb));  // round
  if (m >> 23) m = 0, ++e;
  m >>= 23 - mb;
  return (static_cast<uint32_t>(e) << mb) | m;
}
inline float SmallFloatValue(uint32_t bits, int mb) {  // an unsigned small float (5-bit exponent, bias 15) of `mb` mantissa bits
  const uint32_t e = bits >> mb, m = bits & ((1u << mb) - 1u);
  if (!e) return std::ldexp(static_cast<float>(m) / static_cast<float>(1u << mb), -14);
  return std::ldexp(1.f + static_cast<float>(m) / static_cast<float>(1u << mb), static_cast<int>(e) - 15);
}

// NVSDK_NGX_Parameter stand-in: the keys drep reads and writes.
struct BenchParam : dlssv::NgxParam {
  std::map<std::string, uint32_t> u;
  std::map<std::string, int> i;
  std::map<std::string, float> f;
  std::map<std::string, D3D11Res*> r;
  void Set(const char*, unsigned long long) override {}
  void Set(const char* n, float v) override { f[n] = v; }
  void Set(const char*, double) override {}
  void Set(const char* n, unsigned int v) override { u[n] = v; }
  void Set(const char* n, int v) override { i[n] = v; }
  void Set(const char* n, D3D11Res* v) override { r[n] = v; }
  void Set(const char*, D3D12Res*) override {}
  void Set(const char*, void*) override {}
  template <class M, class T>
  static int Find(const M& m, const char* n, T* v) {
    auto it = m.find(n);
    if (it == m.end()) return static_cast<int>(0xBAD00005);
    *v = it->second;
    return dlssv::kNgxSuccess;
  }
  int Get(const char*, unsigned long long*) const override { return static_cast<int>(0xBAD00005); }
  int Get(const char* n, float* v) const override { return Find(f, n, v); }
  int Get(const char*, double*) const override { return static_cast<int>(0xBAD00005); }
  int Get(const char* n, unsigned int* v) const override { return Find(u, n, v); }
  int Get(const char* n, int* v) const override { return Find(i, n, v); }
  int Get(const char* n, D3D11Res** v) const override { return Find(r, n, v); }
  int Get(const char*, D3D12Res**) const override { return static_cast<int>(0xBAD00005); }
  int Get(const char*, void**) const override { return static_cast<int>(0xBAD00005); }
  void Reset() override {}
};

}  // namespace dlssrig

// The real-DLSS harnesses' variant hook (dlss_jitter_harness.cpp, dlss_day_harness.cpp): the flat window's variant from
// the environment, so one build sweeps them. DREP_FLATMODE (fm:: bits), DREP_GATEK (sigma), DREP_ACCUMN (frames),
// DREP_FLATFRAMES ([DLSS] EdgeRepairFlatFrames; -1 or unset: the key's default). Returns the flat frames (-1: default).
namespace dlssrig {
inline int ApplyVariantEnv() {
  char b[32];
  size_t n = 0;
  auto get = [&](const char* k) -> const char* { return getenv_s(&n, b, sizeof b, k) == 0 && n > 0 ? b : nullptr; };
  if (const char* v = get("DREP_FLATMODE")) dlssv::life::drep::g_flatMode = static_cast<uint32_t>(strtoul(v, nullptr, 0));
  if (const char* v = get("DREP_GATEK")) dlssv::life::drep::g_gateK = static_cast<float>(atof(v));
  if (const char* v = get("DREP_ACCUMN")) dlssv::life::drep::g_accumN = static_cast<uint32_t>(strtoul(v, nullptr, 0));
  int ff = -1;
  if (const char* v = get("DREP_FLATFRAMES")) ff = atoi(v);
  printf("variant: flat mode %u, gate %.2f sigma, accumulation %u frames, flat frames %d\n", dlssv::life::drep::g_flatMode.load(),
         dlssv::life::drep::g_gateK.load(), dlssv::life::drep::g_accumN.load(), ff);
  return ff;
}
}  // namespace dlssrig
