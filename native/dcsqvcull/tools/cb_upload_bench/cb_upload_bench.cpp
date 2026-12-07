// A6 toy bench (fable audit 2026-12-07): DCS's per-item FX constant-buffer
// uploads, UpdateSubresource on DEFAULT buffers (what Effects11 does at Apply,
// dx11backend 0x68628) against Map(WRITE_DISCARD) + memcpy + Unmap on DYNAMIC
// buffers, on the real GPU.
//
// Shape of DCS's work [L fx_apply_count.h, GROUND C7, R26 §11]: ~8,000
// UpdateSubresource per frame on the render thread, each followed by the
// item's draw, on a handful of effect cbuffers that are rewritten for every
// item (so every upload renames a buffer the previous draw still uses).
// Sizes: TerrainContext 2,176 B, material 304 B, plus small per-item blocks.
//
// Arms, interleaved A B B A per repetition:
//   us   UpdateSubresource(default CB, whole buffer), then Draw
//   map  Map(WRITE_DISCARD) dynamic CB, memcpy, Unmap, then Draw
//   ring (info only) one dynamic buffer, NO_OVERWRITE sub-allocation and
//        *SetConstantBuffers1 offsets: a different lever, not the A6 one
// Per arm and size: calling-thread CPU ns per upload (QueryThreadCycleTime
// around the loop, converted with a measured TSC rate), process CPU ns per
// upload (cycles of the other threads, i.e. the driver's, plus this thread's
// timed loops: catches work moved to the driver thread), wall ns per upload, GPU ms per frame (timestamp queries).
// Exactness check: every arm draws the same items into a 64x64 target whose
// pixel i holds a hash of item i's last-written bytes read in the PS; the
// targets must match byte for byte across arms.
//
// Kill rule (A6): GO only if `map` saves >= 30 % calling-thread CPU per upload
// against `us` at the DCS sizes (304 and 2176 B), with process CPU not worse.
//
// Build: build.ps1 (MSVC via vswhere, BelowNormal). Run: run.ps1 (refuses
// while DCS.exe runs or the GPU is busy; takes artifacts\.lane\quiet.lock).
#define NOMINMAX
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <intrin.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

template <class T>
static void SafeRel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

static const char* kHlsl = R"(
cbuffer Item : register(b0) { uint4 d[256]; };   // up to 4 KB; only the declared size is bound
cbuffer Info : register(b1) { uint4 info; };      // x = item index, y = dword count of the item cb
struct VSOut { float4 pos : SV_Position; nointerpolation uint4 v : V; };
VSOut VS(uint id : SV_VertexID) {
  VSOut o;
  uint i = info.x;
  float x = ((i % 64) + 0.5) / 32.0 - 1.0;
  float y = 1.0 - ((i / 64) % 64 + 0.5) / 32.0;
  o.pos = float4(x + (id == 1 ? 0.02 : 0.0), y + (id == 2 ? -0.02 : 0.0), 0.5, 1.0);
  o.v = d[0];
  return o;
}
uint4 PS(VSOut i) : SV_Target {
  uint n = info.y / 4;
  uint h = 2166136261u;
  [loop] for (uint k = 0; k < n; ++k) { uint4 q = d[k]; h = (h ^ q.x) * 16777619u; h = (h ^ q.y) * 16777619u; h = (h ^ q.z) * 16777619u; h = (h ^ q.w) * 16777619u; }
  return uint4(h, i.v.x, n, 1);
}
)";

struct Gpu {
  ID3D11Device* dev = nullptr;
  ID3D11Device1* dev1 = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11DeviceContext1* ctx1 = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11Texture2D* rt = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11Texture2D* staging = nullptr;
  ID3D11Buffer* info = nullptr;  // dynamic, 16 B
  std::wstring adapter;
};

static bool Check(HRESULT hr, const char* what) {
  if (FAILED(hr)) {
    std::fprintf(stderr, "FAILED %s: 0x%08lx\n", what, static_cast<unsigned long>(hr));
    return false;
  }
  return true;
}

static bool InitGpu(Gpu& g) {
  IDXGIFactory1* f = nullptr;
  if (!Check(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f)), "CreateDXGIFactory1"))
    return false;
  IDXGIAdapter1* pick = nullptr;
  for (UINT i = 0;; ++i) {
    IDXGIAdapter1* a = nullptr;
    if (f->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
    DXGI_ADAPTER_DESC1 d{};
    a->GetDesc1(&d);
    if (d.VendorId == 0x10DE && !pick) {
      pick = a;
      g.adapter = d.Description;
    } else {
      a->Release();
    }
  }
  f->Release();
  if (!pick) {
    std::fprintf(stderr, "no NVIDIA adapter\n");
    return false;
  }
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  HRESULT hr = D3D11CreateDevice(pick, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &g.dev,
                                 nullptr, &g.ctx);
  pick->Release();
  if (!Check(hr, "D3D11CreateDevice")) return false;
  g.dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&g.dev1));
  g.ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g.ctx1));

  ID3DBlob *bvs = nullptr, *bps = nullptr, *err = nullptr;
  if (FAILED(D3DCompile(kHlsl, std::strlen(kHlsl), "cb", nullptr, nullptr, "VS", "vs_5_0", 0, 0, &bvs, &err)) ||
      FAILED(D3DCompile(kHlsl, std::strlen(kHlsl), "cb", nullptr, nullptr, "PS", "ps_5_0", 0, 0, &bps, &err))) {
    std::fprintf(stderr, "compile: %s\n", err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
    return false;
  }
  g.dev->CreateVertexShader(bvs->GetBufferPointer(), bvs->GetBufferSize(), nullptr, &g.vs);
  g.dev->CreatePixelShader(bps->GetBufferPointer(), bps->GetBufferSize(), nullptr, &g.ps);
  bvs->Release();
  bps->Release();

  D3D11_TEXTURE2D_DESC td{};
  td.Width = td.Height = 64;
  td.MipLevels = td.ArraySize = 1;
  td.Format = DXGI_FORMAT_R32G32B32A32_UINT;
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_DEFAULT;
  td.BindFlags = D3D11_BIND_RENDER_TARGET;
  if (!Check(g.dev->CreateTexture2D(&td, nullptr, &g.rt), "rt")) return false;
  g.dev->CreateRenderTargetView(g.rt, nullptr, &g.rtv);
  td.Usage = D3D11_USAGE_STAGING;
  td.BindFlags = 0;
  td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  g.dev->CreateTexture2D(&td, nullptr, &g.staging);

  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = 16;
  bd.Usage = D3D11_USAGE_DYNAMIC;
  bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  if (!Check(g.dev->CreateBuffer(&bd, nullptr, &g.info), "info")) return false;
  return true;
}

enum Arm { kUs, kMap, kRing, kArms };
static const char* kArmNames[kArms] = {"us", "map", "ring"};

struct Bufs {
  std::vector<ID3D11Buffer*> cb;  // K buffers, default (us) or dynamic (map)
  ID3D11Buffer* ring = nullptr;   // ring arm
  UINT ringSize = 0;
};

static bool MakeBufs(Gpu& g, Arm arm, UINT size, int k, Bufs& b) {
  D3D11_BUFFER_DESC bd{};
  bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  if (arm == kRing) {
    b.ringSize = 4u << 20;  // 4 MB, wraps with DISCARD
    bd.ByteWidth = b.ringSize;
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return Check(g.dev->CreateBuffer(&bd, nullptr, &b.ring), "ring");
  }
  bd.ByteWidth = size;
  bd.Usage = arm == kUs ? D3D11_USAGE_DEFAULT : D3D11_USAGE_DYNAMIC;
  bd.CPUAccessFlags = arm == kUs ? 0 : D3D11_CPU_ACCESS_WRITE;
  b.cb.resize(k, nullptr);
  for (int i = 0; i < k; ++i)
    if (!Check(g.dev->CreateBuffer(&bd, nullptr, &b.cb[i]), "cb")) return false;
  return true;
}

static void FreeBufs(Bufs& b) {
  for (auto*& p : b.cb) SafeRel(p);
  b.cb.clear();
  SafeRel(b.ring);
}

static void SetInfo(Gpu& g, uint32_t item, uint32_t dwords) {
  D3D11_MAPPED_SUBRESOURCE m{};
  if (SUCCEEDED(g.ctx->Map(g.info, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
    uint32_t v[4] = {item, dwords, 0, 0};
    std::memcpy(m.pData, v, 16);
    g.ctx->Unmap(g.info, 0);
  }
}

struct FrameResult {
  double rtNs = 0, procNs = 0, wallNs = 0, gpuMs = 0;
};

static double g_tscPerNs = 0;
static double g_qpcPerNs = 0;


// Item data: per item a deterministic pattern (seed, item) of `size` bytes.
static void FillItem(std::vector<uint8_t>& src, uint32_t seed, uint32_t item) {
  uint32_t x = seed * 2654435761u ^ (item * 40503u + 1u);
  auto* w = reinterpret_cast<uint32_t*>(src.data());
  for (size_t i = 0; i < src.size() / 4; ++i) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    w[i] = x;
  }
}

// One frame: `items` uploads, each followed by its draw. Every arm also maps
// the small info cbuffer per item (same cost in all arms). "upl ns/up" sums an
// rdtsc pair around the upload alone (upload + the two CB binds); "rt ns/up"
// is the calling thread's CPU over the whole loop.
static FrameResult RunFrame(Gpu& g, Arm arm, Bufs& b, UINT size, int k, int items, uint32_t seed,
                            const std::vector<std::vector<uint8_t>>& data, ID3D11Query* tsBegin,
                            ID3D11Query* tsEnd, ID3D11Query* disjoint, bool timeGpu, double* uploadOnlyNs) {
  FrameResult r;
  (void)seed;
  g.ctx->OMSetRenderTargets(1, &g.rtv, nullptr);
  D3D11_VIEWPORT vp{0, 0, 64, 64, 0, 1};
  g.ctx->RSSetViewports(1, &vp);
  g.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  g.ctx->IASetInputLayout(nullptr);
  g.ctx->VSSetShader(g.vs, nullptr, 0);
  g.ctx->PSSetShader(g.ps, nullptr, 0);
  g.ctx->VSSetConstantBuffers(1, 1, &g.info);
  g.ctx->PSSetConstantBuffers(1, 1, &g.info);
  if (timeGpu) {
    g.ctx->Begin(disjoint);
    g.ctx->End(tsBegin);
  }
  LARGE_INTEGER q0, q1;
  QueryPerformanceCounter(&q0);
  ULONG64 c0 = 0, c1 = 0;
  QueryThreadCycleTime(GetCurrentThread(), &c0);
  uint64_t upTicks = 0;
  const UINT dwords = size / 4;
  UINT ringOff = 0;
  for (int i = 0; i < items; ++i) {
    const auto& src = data[i % data.size()];
    const int slot = i % k;
    SetInfo(g, static_cast<uint32_t>(i), dwords);
    const uint64_t t0 = __rdtsc();
    if (arm == kUs) {
      g.ctx->UpdateSubresource(b.cb[slot], 0, nullptr, src.data(), 0, 0);
      g.ctx->VSSetConstantBuffers(0, 1, &b.cb[slot]);
      g.ctx->PSSetConstantBuffers(0, 1, &b.cb[slot]);
    } else if (arm == kMap) {
      D3D11_MAPPED_SUBRESOURCE m{};
      if (SUCCEEDED(g.ctx->Map(b.cb[slot], 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        std::memcpy(m.pData, src.data(), size);
        g.ctx->Unmap(b.cb[slot], 0);
      }
      g.ctx->VSSetConstantBuffers(0, 1, &b.cb[slot]);
      g.ctx->PSSetConstantBuffers(0, 1, &b.cb[slot]);
    } else {
      const UINT aligned = (size + 255) & ~255u;
      D3D11_MAP mode = D3D11_MAP_WRITE_NO_OVERWRITE;
      if (ringOff + aligned > b.ringSize) {
        ringOff = 0;
        mode = D3D11_MAP_WRITE_DISCARD;
      }
      D3D11_MAPPED_SUBRESOURCE m{};
      if (SUCCEEDED(g.ctx->Map(b.ring, 0, mode, 0, &m))) {
        std::memcpy(static_cast<uint8_t*>(m.pData) + ringOff, src.data(), size);
        g.ctx->Unmap(b.ring, 0);
      }
      const UINT first = ringOff / 16, num = aligned / 16;
      g.ctx1->VSSetConstantBuffers1(0, 1, &b.ring, &first, &num);
      g.ctx1->PSSetConstantBuffers1(0, 1, &b.ring, &first, &num);
      ringOff += aligned;
    }
    upTicks += __rdtsc() - t0;
    g.ctx->Draw(3, 0);
  }
  QueryThreadCycleTime(GetCurrentThread(), &c1);
  QueryPerformanceCounter(&q1);
  if (timeGpu) {
    g.ctx->End(tsEnd);
    g.ctx->End(disjoint);
  }
  g.ctx->Flush();
  r.rtNs = static_cast<double>(c1 - c0) / g_tscPerNs;
  r.wallNs = static_cast<double>(q1.QuadPart - q0.QuadPart) / g_qpcPerNs;
  *uploadOnlyNs = static_cast<double>(upTicks) / g_tscPerNs;
  return r;
}

static double GpuMs(Gpu& g, ID3D11Query* tsBegin, ID3D11Query* tsEnd, ID3D11Query* disjoint) {
  D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
  while (g.ctx->GetData(disjoint, &dj, sizeof(dj), 0) == S_FALSE) SwitchToThread();
  UINT64 a = 0, b = 0;
  while (g.ctx->GetData(tsBegin, &a, sizeof(a), 0) == S_FALSE) SwitchToThread();
  while (g.ctx->GetData(tsEnd, &b, sizeof(b), 0) == S_FALSE) SwitchToThread();
  if (dj.Disjoint || dj.Frequency == 0) return -1;
  return static_cast<double>(b - a) * 1000.0 / static_cast<double>(dj.Frequency);
}

static void WaitIdle(Gpu& g) {
  D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
  ID3D11Query* q = nullptr;
  g.dev->CreateQuery(&qd, &q);
  g.ctx->End(q);
  g.ctx->Flush();
  BOOL done = FALSE;
  while (g.ctx->GetData(q, &done, sizeof(done), 0) == S_FALSE) SwitchToThread();
  q->Release();
}

static std::vector<uint8_t> ReadTarget(Gpu& g) {
  g.ctx->CopyResource(g.staging, g.rt);
  D3D11_MAPPED_SUBRESOURCE m{};
  std::vector<uint8_t> out(64 * 64 * 16);
  if (SUCCEEDED(g.ctx->Map(g.staging, 0, D3D11_MAP_READ, 0, &m))) {
    for (int y = 0; y < 64; ++y)
      std::memcpy(out.data() + y * 64 * 16, static_cast<uint8_t*>(m.pData) + y * m.RowPitch, 64 * 16);
    g.ctx->Unmap(g.staging, 0);
  }
  return out;
}

static double Median(std::vector<double> v) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}
static double Pct(std::vector<double> v, double p) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  size_t i = static_cast<size_t>(p * (v.size() - 1));
  return v[i];
}

static void CalibrateTsc() {
  LARGE_INTEGER f, a, b;
  QueryPerformanceFrequency(&f);
  g_qpcPerNs = static_cast<double>(f.QuadPart) / 1e9;
  QueryPerformanceCounter(&a);
  const uint64_t t0 = __rdtsc();
  Sleep(200);
  QueryPerformanceCounter(&b);
  const uint64_t t1 = __rdtsc();
  const double ns = static_cast<double>(b.QuadPart - a.QuadPart) / g_qpcPerNs;
  g_tscPerNs = static_cast<double>(t1 - t0) / ns;
}

int main(int argc, char** argv) {
  int reps = 20, frames = 30, items = 8000, warm = 5;
  std::vector<UINT> sizes = {64, 304, 1024, 2176, 4096};
  std::vector<int> ks = {1, 8};
  bool smoke = false;
  int pin = -1;  // --pin N: the bench thread on logical core N only (CPU-side A/B while other work runs)
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--smoke") smoke = true;
    else if (a == "--pin" && i + 1 < argc) pin = std::atoi(argv[++i]);
    else if (a == "--reps" && i + 1 < argc) reps = std::atoi(argv[++i]);
    else if (a == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
    else if (a == "--items" && i + 1 < argc) items = std::atoi(argv[++i]);
  }
  if (smoke) {
    reps = 2;
    frames = 5;
    warm = 1;
  }
  if (pin >= 0 && pin < 64 && !SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << pin)) {
    std::printf("cb upload bench: SetThreadAffinityMask(core %d) failed\n", pin);
    return 1;
  }
  CalibrateTsc();
  Gpu g;
  if (!InitGpu(g)) return 1;
  std::printf("cb upload bench: adapter %ls, %d items/frame, %d frames x %d reps (A B B A), TSC %.3f GHz, thread %s %d, "
              "priority class 0x%lx\n",
              g.adapter.c_str(), items, frames, reps, g_tscPerNs, pin >= 0 ? "pinned to core" : "not pinned", pin,
              GetPriorityClass(GetCurrentProcess()));
  D3D11_QUERY_DESC qts{D3D11_QUERY_TIMESTAMP, 0}, qdj{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
  ID3D11Query *tsB = nullptr, *tsE = nullptr, *dj = nullptr;
  g.dev->CreateQuery(&qts, &tsB);
  g.dev->CreateQuery(&qts, &tsE);
  g.dev->CreateQuery(&qdj, &dj);

  int exitCode = 0;
  std::printf("%-6s %3s %-5s %10s %10s %10s %10s %9s\n", "size", "K", "arm", "rt ns/up", "upl ns/up", "proc ns/up",
              "wall ns/up", "gpu ms/f");
  for (UINT size : sizes) {
    for (int k : ks) {
      std::vector<std::vector<uint8_t>> data(64, std::vector<uint8_t>(size));
      for (uint32_t d = 0; d < data.size(); ++d) FillItem(data[d], size * 31u + k, d);
      Bufs bufs[kArms];
      bool ok = true;
      for (int a = 0; a < kArms; ++a) ok = ok && MakeBufs(g, static_cast<Arm>(a), size, k, bufs[a]);
      if (!ok) return 1;
      std::vector<double> rt[kArms], up[kArms], proc[kArms], wall[kArms], gpu[kArms];
      std::vector<uint8_t> image[kArms];
      std::vector<double> repUp[kArms];  // per rep: the arm's median upload ns (the paired ratios below)
      FILETIME si0, sk0, su0, si1, sk1, su1;
      GetSystemTimes(&si0, &sk0, &su0);
      const Arm order[2][kArms] = {{kUs, kMap, kRing}, {kRing, kMap, kUs}};
      for (int rep = 0; rep < reps; ++rep) {
        for (int ai = 0; ai < kArms; ++ai) {
          const Arm arm = order[rep & 1][ai];
          const float clear[4] = {0, 0, 0, 0};
          // Other threads' CPU (driver threads) over the block + this thread's CPU inside the timed loops:
          // process cycles minus this thread's cycles, so the GPU-wait spin is not counted.
          ULONG64 pc0 = 0, tc0 = 0;
          QueryProcessCycleTime(GetCurrentProcess(), &pc0);
          QueryThreadCycleTime(GetCurrentThread(), &tc0);
          double loopNs = 0;
          std::vector<double> repBlock;
          for (int f = 0; f < warm + frames; ++f) {
            g.ctx->ClearRenderTargetView(g.rtv, clear);
            double uploadNs = 0;
            FrameResult fr = RunFrame(g, arm, bufs[arm], size, k, items, rep, data, tsB, tsE, dj, true, &uploadNs);
            double gm = GpuMs(g, tsB, tsE, dj);  // waits: one frame in flight, same for every arm
            loopNs += fr.rtNs;
            if (f >= warm) {
              repBlock.push_back(uploadNs / items);
              rt[arm].push_back(fr.rtNs / items);
              up[arm].push_back(uploadNs / items);
              wall[arm].push_back(fr.wallNs / items);
              if (gm >= 0) gpu[arm].push_back(gm);
            }
          }
          WaitIdle(g);
          // Process CPU (all threads, incl. the driver's) over the whole block: GetProcessTimes ticks at 15.6 ms.
          ULONG64 pc1 = 0, tc1 = 0;
          QueryProcessCycleTime(GetCurrentProcess(), &pc1);
          QueryThreadCycleTime(GetCurrentThread(), &tc1);
          const double otherNs = static_cast<double>((pc1 - pc0) - (tc1 - tc0)) / g_tscPerNs;
          proc[arm].push_back((otherNs + loopNs) / (double(warm + frames) * items));
          if (rep == 0) image[arm] = ReadTarget(g);
          repUp[arm].push_back(Median(repBlock));
        }
      }
      for (int a = 0; a < kArms; ++a)
        std::printf("%-6u %3d %-5s %10.1f %10.1f %10.1f %10.1f %9.3f\n", size, k, kArmNames[a], Median(rt[a]),
                    Median(up[a]), Median(proc[a]), Median(wall[a]), Median(gpu[a]));
      const double usUp = Median(up[kUs]), mapUp = Median(up[kMap]);
      const double usRt = Median(rt[kUs]), mapRt = Median(rt[kMap]);
      const double usProc = Median(proc[kUs]), mapProc = Median(proc[kMap]);
      const bool same = image[kUs] == image[kMap] && image[kUs] == image[kRing];
      GetSystemTimes(&si1, &sk1, &su1);
      auto u64 = [](const FILETIME& t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
      const double idle = double(u64(si1) - u64(si0)), all = double(u64(sk1) - u64(sk0) + u64(su1) - u64(su0));
      const double load = all > 0 ? 100.0 * (all - idle) / all : 0.0;  // kernel time includes idle time
      std::vector<double> ratio;
      for (size_t r = 0; r < repUp[kUs].size() && r < repUp[kMap].size(); ++r)
        if (repUp[kUs][r] > 0) ratio.push_back(repUp[kMap][r] / repUp[kUs][r]);
      std::printf("  => size %u K %d: paired ratio map/us per rep median %.3f (p10..p90 %.3f..%.3f, %zu reps), "
                  "system CPU load %.0f %%\n",
                  size, k, Median(ratio), Pct(ratio, 0.1), Pct(ratio, 0.9), ratio.size(), load);
      std::printf("  => size %u K %d: map vs us, upload call %+.1f%% (p10..p90 us %.1f..%.1f, map %.1f..%.1f ns), "
                  "thread loop %+.1f%%, process CPU %+.1f%%; images %s\n",
                  size, k, 100.0 * (mapUp - usUp) / usUp, Pct(up[kUs], 0.1), Pct(up[kUs], 0.9), Pct(up[kMap], 0.1),
                  Pct(up[kMap], 0.9), 100.0 * (mapRt - usRt) / usRt, 100.0 * (mapProc - usProc) / usProc,
                  same ? "identical" : "DIFFER");
      if (!same) exitCode = 10;
      for (auto& b : bufs) FreeBufs(b);
    }
  }
  SafeRel(tsB);
  SafeRel(tsE);
  SafeRel(dj);
  return exitCode;
}
