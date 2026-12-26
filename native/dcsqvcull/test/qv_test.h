// The unit every part of the suite is made of (part_<name>.cpp): the payload's whole source, src/main.cpp, and the harness
// (checks, shards, the GPU guard). CMakeLists.txt compiles it once, into the parts' precompiled header.
//
// Each part is a program of its own with its own copy of the module: the parts share no state, and a change to a test
// header recompiles only the parts that include it. For the header to work, everything in it must have internal linkage
// (an object that uses a precompiled header defines the header's functions and data again): DCSQV_TEST_UNIT puts the module
// into an unnamed namespace and takes the exports away (src/main.cpp, src/main/exports.inc). So
//  - what must stay global (the SDK, the C++ library, the contract headers) is included here first;
//  - a name the module gives extern "C" needs an answer here, or the parts do not link (LNK2005).
#pragma once
#define DCSQV_TEST_UNIT

#include <windows.h>
#include <share.h>
#include <winternl.h>
#include <d3dkmthk.h>
#include <wincrypt.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <intrin.h>
#include <immintrin.h>
#include <emmintrin.h>
#include <d3d11_4.h>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <TraceLoggingProvider.h>
#include <winmeta.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cassert>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <locale.h>
#include <malloc.h>
#include <stdint.h>
#include <string.h>

// The SDK's macro makes the provider's handle extern "C"; here it is this file's own.
#undef TRACELOGGING_DEFINE_PROVIDER
#define TRACELOGGING_DEFINE_PROVIDER(handle, name, id)                 \
  TRACELOGGING_DEFINE_PROVIDER_STORAGE(handle##Storage, name, id);     \
  static TraceLoggingHProvider const handle = &handle##Storage

#include "../src/dcsvr_depth_export.h"  // it forward-declares ID3D11Texture2D: global scope

static int g_gbrecPlant = 0;  // gb_rec_test.h StaleRedo, OneCheck
#define GBREC_FAULT(k) (g_gbrecPlant == (k))
#include "../src/main.cpp"

// The module's connections made by an initialiser: `const bool g_xWired = (a::g_hook = &b, true);`. The compiler leaves out
// the initialiser of an internal variable of a precompiled header that nothing in the program's own file uses, and the
// connection with it. qvmain::Run uses them all, so every part has them. A new one belongs here: wiring.cmake (ctest
// DcsQvCullTests_wiring) names one that is missing.
namespace {
bool Wired() {
  return g_resolveWired && g_ngbSlotOriginal && g_benchHoldPrewarmSet && asubg::g_upCaptureNamed && asubg::g_upCaptureOverNamed &&
         asubg::g_csUavHookNamed && eiguard::g_blockNamed && eiguard::g_forWaterNamed && fixdepth::g_inD3d11Registered &&
         fixdepth::g_cpDrawOrigWired;
}
}  // namespace

#include "gpu_lock.h"  // one test process on the real GPU at a time (global scope)
#include "audio_fake_core.h"  // binaural audio: the stand-in core's controls (global scope: defined in audio_fake_core.cpp)

namespace {

double ED_FakeTime() {
  LARGE_INTEGER c, f;
  QueryPerformanceCounter(&c);
  QueryPerformanceFrequency(&f);
  return double(c.QuadPart) / double(f.QuadPart);
}

int g_fail = 0;
// R60: the names of the failed checks, repeated on stderr when the process exits (whichever return of main), so a
// truncated stdout log still says which check failed.
std::vector<std::string> g_failed;
void PrintFailedChecks() {
  fflush(stdout);
  if (g_failed.empty()) return;
  fprintf(stderr, "FAILED CHECKS (%zu):\n", g_failed.size());
  for (const std::string& s : g_failed) fprintf(stderr, "  FAIL %s\n", s.c_str());
  fflush(stderr);
}
// R107 (R106 F08): every SKIP goes through QvSkip, so the summary lists them (a SKIP is neither a pass nor a
// failure, and a vacuous one used to be visible only by reading the whole log).
std::vector<std::string> g_skipped;
void QvSkip(const char* fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  printf("SKIP %s", buf);
  std::string s(buf);
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
  g_skipped.push_back(s);
}

#include "qv_shard.h"  // QV_SHARD / --shard: the suite split over processes (QvGroup)
// The real GPU belongs to the groups marked for it (QvGpuGroup, QvTimingGroup): they run one process at a time. Every
// hardware device this executable creates (tests and payload code alike) passes here: refused, as a failure that names
// the group, in a shard that runs beside others; in any other run it first takes the machine's GPU lock.
namespace gpuguard {
using CreateFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
                                  ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
CreateFn g_next = nullptr;
std::string g_told;
std::mutex g_mu;
HRESULT WINAPI Create(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE sw, UINT fl, const D3D_FEATURE_LEVEL* lv, UINT n,
                      UINT sdk, ID3D11Device** dev, D3D_FEATURE_LEVEL* got, ID3D11DeviceContext** ctx) {
  if (t == D3D_DRIVER_TYPE_HARDWARE || t == D3D_DRIVER_TYPE_UNKNOWN) {
    std::lock_guard<std::mutex> lock(g_mu);
    const char* group = qvshard::g_cur ? qvshard::g_cur : "(no group)";
    const bool cpuShard = qvshard::g_n > 0;
    const bool ok = !cpuShard && gpulock::Take();
    if (cpuShard && g_told != group)
      printf("FAIL shard: group '%s' opens a hardware device in a shard that runs beside others (mark it QvGpuGroup)\n", group), ++g_fail;
    else if (!cpuShard && !ok)
      printf("FAIL gpu lock: another process kept the GPU for 15 minutes (group '%s')\n", group), ++g_fail;
    else if (ok && qvshard::g_times && g_told != group)
      printf("     (group %s: hardware device)\n", group);
    g_told = group;
    if (!ok) return DXGI_ERROR_UNSUPPORTED;
  }
  return g_next(a, t, sw, fl, lv, n, sdk, dev, got, ctx);
}
// The last Release of a device a sources group created: the GPU lock goes back with it, when the process runs those
// groups alone (any other run keeps the lock until it ends).
void Done(ID3D11Device* dev) {
  if (dev && dev->Release() == 0 && qvshard::g_sourcesOnly) gpulock::Release();
}
// devices: false for a part without any device (its program does not even import the function).
void Start(bool devices) {
  void** slot = timercache::FindImport(GetModuleHandleW(nullptr), "d3d11.dll", "D3D11CreateDevice");
  if (!devices != !slot) printf("FAIL gpu guard: D3D11CreateDevice is %s\n", slot ? "imported, and the part says it creates no device" : "not imported"), ++g_fail;
  if (!slot) return;
  g_next = reinterpret_cast<CreateFn>(*slot);
  DWORD old = 0;
  VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old);
  *slot = reinterpret_cast<void*>(&Create);
  VirtualProtect(slot, sizeof(void*), old, &old);
}
}  // namespace gpuguard

// The last lines of every run: the skipped checks, then "N failure(s), M skipped".
void PrintSummary() {
  if (!g_skipped.empty()) {
    printf("SKIPPED (%zu):\n", g_skipped.size());
    for (const std::string& s : g_skipped) printf("  SKIP %s\n", s.c_str());
  }
  // A part of the suite (QV_*_ONLY and the like, by hand) never reads as the whole: no "N of M groups ran" line.
  if (!qvshard::g_total && !qvshard::g_subset.empty()) printf("PARTIAL RUN (%s): not the suite\n", qvshard::g_subset.c_str());
  printf("%d failure(s), %zu skipped\n", g_fail, g_skipped.size());
}
void Check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) {
    ++g_fail;
    if (g_failed.empty()) atexit(&PrintFailedChecks);
    g_failed.push_back(what);
  }
}
// Before a test's last device Release: d3d11 destroys a resource (and drops the device reference it holds) only once the
// GPU is done with it and the context has processed the queued destroys, which the driver may do on its own thread.
// A "device released to 0" check made right after ClearState raced that (it failed on some runs only). This drains it:
// ClearState + Flush, then waits (bounded) for an event query, so every release the test made has taken effect.
// A real leak is untouched: its reference stays after the drain.
void SettleGpu(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
  if (!dev || !ctx) return;
  ctx->ClearState();
  ctx->Flush();
  D3D11_QUERY_DESC qd = {D3D11_QUERY_EVENT, 0};
  ID3D11Query* q = nullptr;
  if (SUCCEEDED(dev->CreateQuery(&qd, &q)) && q) {
    ctx->End(q);
    ctx->Flush();
    BOOL done = FALSE;
    for (int i = 0; i < 30000 && ctx->GetData(q, &done, sizeof(done), 0) != S_OK; ++i) Sleep(1);
    q->Release();
  }
  ctx->Flush();
  Sleep(20);   // the driver's own release thread
  ctx->Flush();
}

// QV_TEST_SPIN=1 (off by default): two below-normal-priority spinner threads
// inside this process, alive only while one timing-sensitive test runs (the
// scope of a TestSpin object). An in-process stand-in for a busy machine;
// never an external load process.
struct TestSpin {
  std::atomic<bool> stop{false};
  std::thread t[2];
  explicit TestSpin(const char* what) {
    const char* e = getenv("QV_TEST_SPIN");
    if (!e || *e != '1') return;
    printf("     (QV_TEST_SPIN: 2 spinner threads during %s)\n", what);
    for (std::thread& x : t)
      x = std::thread([this] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        volatile uint64_t v = 1;
        while (!stop.load(std::memory_order_relaxed)) v = v * 6364136223846793005ull + 1;
      });
  }
  ~TestSpin() {
    stop = true;
    for (std::thread& x : t)
      if (x.joinable()) x.join();
  }
};
// Writes a symmetric-ish frustum into a ClippingVolume-like buffer the way
// DCS stores it: inward unit normals, d such that inside is n.p + d >= 0.
void MakeFrustum(uint8_t* vol, Vec3 eye, Vec3 fwd, Vec3 up, double l, double r, double b, double t,
                 double zn, double zf) {
  memset(vol, 0, kVolSize);
  Vec3 right{fwd.y * up.z - fwd.z * up.y, fwd.z * up.x - fwd.x * up.z, fwd.x * up.y - fwd.y * up.x};
  auto side = [&](Vec3 edgeDir, Vec3 inwardHint) {
    // plane through eye containing edgeDir and the axis perpendicular to inwardHint
    Vec3 axis{edgeDir.y * inwardHint.z - edgeDir.z * inwardHint.y,
              edgeDir.z * inwardHint.x - edgeDir.x * inwardHint.z,
              edgeDir.x * inwardHint.y - edgeDir.y * inwardHint.x};
    Vec3 n{edgeDir.y * axis.z - edgeDir.z * axis.y, edgeDir.z * axis.x - edgeDir.x * axis.z,
           edgeDir.x * axis.y - edgeDir.y * axis.x};
    if (Dot(n, inwardHint) < 0) n = n * -1.0;
    n = n * (1.0 / Len(n));
    return Plane{n, -Dot(n, eye)};
  };
  // edges: angles given as tangents
  Plane planes[6];
  planes[0] = {fwd, -Dot(fwd, eye + fwd * zn)};
  planes[1] = {fwd * -1.0, Dot(fwd, eye + fwd * zf)};
  planes[2] = side(fwd + right * l, right);         // left edge, inside toward +right
  planes[3] = side(fwd + right * r, right * -1.0);  // right edge
  planes[4] = side(fwd + up * b, up);
  planes[5] = side(fwd + up * t, up * -1.0);
  for (int i = 0; i < 6; ++i) WritePlane(vol, i, planes[i]);
  *reinterpret_cast<int32_t*>(vol + kPlaneCount) = 6;
}

bool InsideBlock(const uint8_t* block, Vec3 p, double radius) {
  int n = *reinterpret_cast<const int32_t*>(block + kPlaneCount);
  for (int i = 0; i < n; ++i) {
    const double* d = reinterpret_cast<const double*>(block + i * kPlaneStride);
    if (d[0] * p.x + d[1] * p.y + d[2] * p.z + d[3] <= radius) return false;
  }
  return true;
}


// ---------------------------------------------------------------------------
// Shadow texture skip (shadow_tex.h): fakes for the slot-5 differential test
// ---------------------------------------------------------------------------
namespace stx {
using namespace shadowtex;

struct Call {
  int kind;  // 1 sb, 2 set texture, 3 submit, 4 vt23, 5 vt18, 6 getDesc, 7 compat, 8 getSRV, 9 getTexture, 10 valid
  uint64_t a, b, c, d;
  bool operator==(const Call& o) const { return kind == o.kind && a == o.a && b == o.b && c == o.c && d == o.d; }
};
std::vector<Call> g_trace;
alignas(16) uint8_t g_texProps[0x20][16];
bool g_validFlag[0x20];
bool g_compatResult = true;
alignas(16) uint8_t g_desc[0x40];

uint64_t U(const void* p) { return reinterpret_cast<uint64_t>(p); }

const void* __fastcall FakeGetTexture(const void* props, uint32_t idx) {
  g_trace.push_back({9, U(props), idx, 0, 0});
  return g_texProps[idx & 0x1f];
}
bool __fastcall FakeValid(const void* t) {
  const size_t idx = (static_cast<const uint8_t*>(t) - &g_texProps[0][0]) / 16;
  g_trace.push_back({10, idx, 0, 0, 0});
  return g_validFlag[idx];
}
uint64_t __fastcall FakeSetSb(void* sh, void* h, void* v) {
  g_trace.push_back({1, U(sh), U(h), U(v), 0});
  return 0;
}
uint64_t __fastcall FakeSetTex(void* sh, int64_t h, void* tex, void* aux, const uint64_t* size) {
  g_trace.push_back({2, U(sh) ^ static_cast<uint64_t>(h), U(tex), U(aux), *size});
  return 0;
}
uint64_t __fastcall FakeSubmit(void* mat, uint64_t tech, uint64_t pass, void* a4) {
  g_trace.push_back({3, U(mat), tech, pass & 0xffffffffull, U(a4)});
  return 0x1234 + tech;
}
uint64_t __fastcall FakeTex23(void* tex, uint64_t size) {
  g_trace.push_back({4, U(tex), size, 0, 0});
  return 0;
}
uint64_t __fastcall FakeTex18(void* tex) {
  g_trace.push_back({5, U(tex), 0, 0, 0});
  return 0;
}
const uint8_t* __fastcall FakeGetDesc(void* tex) {
  g_trace.push_back({6, U(tex), 0, 0, 0});
  return g_desc;
}
bool __fastcall FakeCompat(int32_t type, int32_t fmt) {
  g_trace.push_back({7, static_cast<uint32_t>(type), static_cast<uint32_t>(fmt), 0, 0});
  return g_compatResult;
}
void* __fastcall FakeGetSrv(void* tex, void* aux, const uint64_t* size) {
  g_trace.push_back({8, U(tex), U(aux), *size, 0});
  return nullptr;
}

bool WriteCode(void* where, const void* bytes, size_t n) {
  DWORD old;
  if (!VirtualProtect(where, n, PAGE_EXECUTE_READWRITE, &old)) return false;
  memcpy(where, bytes, n);
  VirtualProtect(where, n, old, &old);
  FlushInstructionCache(GetCurrentProcess(), where, n);
  return true;
}

// One caster: material, properties, render item, texture entries, textures.
struct Scene {
  uint8_t mat[0x300];
  uint8_t props[0x300];
  uint8_t item[0x100];
  uint8_t entries[24 * 16];
  uint8_t* entryBase;
  uint8_t tex[8][0x700];
  uint8_t inner[8][0x20];
  uint8_t back[8][0x50];
};

void* g_shaderVtbl[40];
void* g_texVtbl[30];
void* g_innerVtbl[12];
void* g_otherInnerVtbl[12];
alignas(16) uint8_t g_shader[0x100];
alignas(16) uint8_t g_records[0x50 * 16];
alignas(16) uint8_t g_globals[0x100];
alignas(16) uint8_t g_sbArray[0x20 + 0x30 * 8];

// Texture t of the scene: 4 has a mip set ready to swap, 6 an unknown inner
// class and a non-zero +0x678. Entry 5 has no texture; entries 0, 3, 6, ...
// have aux -1.
void Build(Scene& s, int count, const int64_t* handles, int props8, int transp, int baseIdx) {
  memset(&s, 0, sizeof(s));
  *reinterpret_cast<void**>(s.mat + 0x28) = s.props;
  *reinterpret_cast<void**>(s.mat + 0x30) = g_shader;
  *reinterpret_cast<uint64_t*>(s.mat + 0x68) = 0x6868;
  *reinterpret_cast<uint64_t*>(s.mat + 0x210) = 7;
  *reinterpret_cast<uint64_t*>(s.mat + 0x218) = 8;
  *reinterpret_cast<uint32_t*>(s.mat + 0x2d8 + ngb::TextureFieldShift()) = static_cast<uint32_t>(count);
  for (int i = 0; i < count; ++i) ngb::Tex(s.mat)[i] = handles[i];
  *reinterpret_cast<int32_t*>(s.props + 8) = props8;
  s.props[0x33] = static_cast<uint8_t>(transp);
  *reinterpret_cast<uint32_t*>(s.props + 0x26c) = static_cast<uint32_t>(baseIdx);
  *reinterpret_cast<uint32_t*>(s.item + 0xd0) = 3;
  *reinterpret_cast<uint32_t*>(s.item + 0xd4) = 0xabcd;
  s.entryBase = s.entries;
  *reinterpret_cast<void**>(s.item + 0x18) = &s.entryBase;
  for (int i = 0; i < 16; ++i) {
    uint8_t* e = s.entries + i * 24;
    const int t = i & 7;
    *reinterpret_cast<int64_t*>(e) = (i % 3 == 0) ? -1 : i;  // aux
    *reinterpret_cast<void**>(e + 8) = (i == 5) ? nullptr : s.tex[t];
    *reinterpret_cast<void**>(s.tex[t]) = g_texVtbl;
    *reinterpret_cast<void**>(s.tex[t] + 0x10) = s.inner[t];
    *reinterpret_cast<void**>(s.inner[t]) = (t == 6) ? g_otherInnerVtbl : g_innerVtbl;
    *reinterpret_cast<void**>(s.tex[t] + 0x1a0) = s.back[t];
    *reinterpret_cast<int32_t*>(s.back[t] + 0x40) = (t == 4) ? 5 : 3;
    *reinterpret_cast<void**>(s.back[t] + 0x20) = (t == 4) ? s.back[t] : nullptr;
    if (t == 6) *reinterpret_cast<uint64_t*>(s.tex[t] + 0x678) = 1;
  }
}

}  // namespace stx

// A fixture test lays out its fake ModelMaterialMT for one NGModel build (the texture handles at +0x240 or +0x248,
// ngb::Tex / TextureFieldShift): it pins ngb::g_build to that build for its whole run, so a real-install check that
// ran before it (ngb::Use on the installed NGModel.dll: 2.9.32, 2.9.33, a future 'unknown') never leaks into it.
struct NgBuildPin {
  int saved;
  explicit NgBuildPin(int build = ngb::k2931) : saved(ngb::g_build.load()) { ngb::g_build.store(build); }
  ~NgBuildPin() { ngb::g_build.store(saved); }
  NgBuildPin(const NgBuildPin&) = delete;
  NgBuildPin& operator=(const NgBuildPin&) = delete;
};

// The program's own file name (each part has its own): some checks look their own module up, or find it in a line.
const wchar_t* ExeName() {
  static const std::wstring name = [] {
    wchar_t p[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    return std::wstring(wcsrchr(p, L'\\') + 1);
  }();
  return name.c_str();
}
std::string ExeNameA() {
  std::string s;
  for (const wchar_t* c = ExeName(); *c; ++c) s += static_cast<char>(*c);
  return s;
}

}  // namespace

#include "qv_main.h"
