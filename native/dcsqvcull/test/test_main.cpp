// Offline checks: frustum decoding, exclusion building, Scene.dll export lookup.
static int g_gbrecPlant = 0;  // gb_rec_test.h StaleRedo, OneCheck
#define GBREC_FAULT(k) (g_gbrecPlant == (k))
#include "../src/main.cpp"
#include "gpu_lock.h"  // one test process on the real GPU at a time (global scope)
#include "audio_fake_core.h"  // binaural audio: the stand-in core's controls (global scope: defined in audio_fake_core.cpp)

#include <bitset>
#include <cassert>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <thread>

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
// f7 [D3D] SubmitThread, the suite's second way (DCSQV_TEST_SUBMIT=1; ctest DcsQvCullTestsSubmit): every device this
// executable creates through d3d11.dll's D3D11CreateDevice gets the submission thread on its immediate context (one at
// a time: a device created while another one still holds it runs direct), the window opened on the creating thread,
// so every test drives its context through the private table, the shadow getters, the deferred releases and the
// payload's own table hooks on top of it. The device is held until only that reference is left, then the private
// table goes (before the device can be destroyed). The summary says how many contexts ran it.
namespace subvar {
using CreateFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
                                  ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
CreateFn g_real = nullptr;
ID3D11Device* g_held = nullptr;
int g_installs = 0, g_refused = 0, g_busy = 0, g_optOut = 0;
// A test that asserts what d3d11's OWN context and device tables look like (R146: "not a proxy": slots in the system d3d11.dll)
// cannot run on a wrapped device by definition: it opts out for its scope and its device is created direct.
int g_noWrap = 0;
struct NoWrap { NoWrap() { ++g_noWrap; } ~NoWrap() { --g_noWrap; } };
std::string g_firstRefusal;
std::recursive_mutex g_mu;
// The harness's own reference on the device is hidden from the test: while a device is held, d3d11's (shared) device
// table's AddRef / Release entries point at functions that subtract it for that device (a test that counts references,
// or checks that its last Release returns 0, sees what it would see without the variant). The table itself is not
// replaced (tests that look at d3d11's own device table find it where it is). The app's last Release (only ours left) takes the
// private table off the context (draining the ring and running the queued releases) before it destroys the device.
// Every AddRef / Release on the producer thread first settles the deferred releases (Drain: the worker replayed
// everything, queued final releases ran): a count taken there is the count once d3d11 has finished with the calls
// the test made, which is when it would have been taken without the ring.
void** g_devTable = nullptr;
using RefFn = ULONG(WINAPI*)(void*);
RefFn g_addRef = nullptr, g_rel = nullptr;   // the table's own AddRef / Release
ULONG WINAPI DevAddRef(void* d);
ULONG WINAPI DevRelease(void* d);
void SetDevSlots(bool ours) {
  DWORD old = 0;
  VirtualProtect(&g_devTable[1], 2 * sizeof(void*), PAGE_READWRITE, &old);
  g_devTable[1] = ours ? reinterpret_cast<void*>(&DevAddRef) : reinterpret_cast<void*>(g_addRef);
  g_devTable[2] = ours ? reinterpret_cast<void*>(&DevRelease) : reinterpret_cast<void*>(g_rel);
  VirtualProtect(&g_devTable[1], 2 * sizeof(void*), old, &old);
}
void Settle() {
  if (d3dsub::Active() && d3dsub::Tid() == d3dsub::g_producer.load()) d3dsub::Drain(d3dsub::wEnd);
}
void Teardown() {   // g_held's last app reference is gone
  ID3D11Device* d = g_held;
  SetDevSlots(false);
  d3dsub::Uninstall();
  g_held = nullptr;
  g_rel(d);   // the harness's own reference: the device is destroyed here
}
ULONG WINAPI DevAddRef(void* d) {
  if (d == g_held) Settle();
  const ULONG c = g_addRef(d);
  return d == g_held && c > 1 ? c - 1 : c;
}
ULONG WINAPI DevRelease(void* d) {
  if (d != g_held) return g_rel(d);
  Settle(); d3dsub::ReleaseSavedStates();   // the states the ring kept for a swap-back are the submit thread's own, not the test's
  std::lock_guard<std::recursive_mutex> lock(g_mu);
  if (d != g_held) return g_rel(d);
  const ULONG c = g_rel(d);   // includes ours
  if (c == 1) { Teardown(); return 0; }
  return c > 1 ? c - 1 : c;
}
void Reap(bool force) {   // g_mu held
  if (!g_held) return;
  Settle(); d3dsub::ReleaseSavedStates();   // the releases the test made are still queued behind the ring: count after they ran
  if (!force) {
    ULONG c = 0;
    for (int i = 0; i < 40; ++i) {   // d3d11 frees a destroyed child (and its device reference) after a Flush, on its own time
      c = g_addRef(g_held);
      g_rel(g_held);
      if (c <= 2) break;
      ID3D11DeviceContext* ic = nullptr;
      g_held->GetImmediateContext(&ic);
      Settle();   // run the queued final releases (they queue the destroys) ...
      if (ic) { ic->Flush(); ic->Release(); }   // ... then the Flush that frees them
      Settle();
      Sleep(1);
    }
    if (c > 2) return;   // the test still holds it
  }
  Teardown();
}
HRESULT WINAPI Create(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE sw, UINT fl, const D3D_FEATURE_LEVEL* lv, UINT n,
                      UINT sdk, ID3D11Device** dev, D3D_FEATURE_LEVEL* got, ID3D11DeviceContext** ctx) {
  std::lock_guard<std::recursive_mutex> lock(g_mu);
  Reap(false);
  const HRESULT hr = g_real(a, t, sw, fl, lv, n, sdk, dev, got, ctx);
  if (FAILED(hr) || !dev || !*dev) return hr;
  if (g_noWrap) { ++g_optOut; return hr; }
  if (d3dsub::Installed()) {
    ++g_busy;
    static void* reported = nullptr;
    if (g_held && g_held != reported) {   // once per held device: which one the tests keep, and how many references they hold
      reported = g_held;
      const ULONG c = g_addRef(g_held);
      g_rel(g_held);
      printf("     (submit variant: a device was created while device %p is still held by the test: %lu reference(s) besides ours; it runs direct)\n",
             static_cast<void*>(g_held), static_cast<unsigned long>(c - 2));
    }
    return hr;
  }  // (a test whose device ran direct: counted, not installed)
  const char* why = nullptr;
  ID3D11DeviceContext* ic = nullptr;
  (*dev)->GetImmediateContext(&ic);
  bool ok = ic && d3dsubw::InstallRelease(*dev, &why);
  if (ok) ok = d3dsub::Install(ic, &why);
  if (ic) ic->Release();
  if (!ok) {
    if (g_firstRefusal.empty()) g_firstRefusal = why ? why : "?";
    ++g_refused;
    return hr;
  }
  g_held = *dev;
  g_devTable = *reinterpret_cast<void***>(g_held);
  g_addRef = reinterpret_cast<RefFn>(g_devTable[1]);
  g_rel = reinterpret_cast<RefFn>(g_devTable[2]);
  g_addRef(g_held);   // the harness's reference (hidden from the test, see above)
  SetDevSlots(true);
  d3dsub::Begin();
  ++g_installs;
  printf("     (submit variant: device %p runs the submission thread (context %d))\n", static_cast<void*>(g_held), g_installs);
  return hr;
}
void Start() {
  if (!getenv("DCSQV_TEST_SUBMIT")) return;
  void** slot = timercache::FindImport(GetModuleHandleW(nullptr), "d3d11.dll", "D3D11CreateDevice");
  if (!slot) { printf("FAIL submit variant: D3D11CreateDevice is not imported\n"); return; }
  g_real = reinterpret_cast<CreateFn>(*slot);
  DWORD old = 0;
  VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old);
  *slot = reinterpret_cast<void*>(&Create);
  VirtualProtect(slot, sizeof(void*), old, &old);
  printf("     (submit variant: [D3D] SubmitThread on every device this suite creates)\n");
}
void Report() {
  if (!g_real) return;
  {
    std::lock_guard<std::recursive_mutex> lock(g_mu);
    Reap(true);
  }
  const d3dsub::Snap s = d3dsub::TakeSnap();
  printf("submit variant: %d contexts ran it (%d created while another held it, %d opted out, %d refused%s%s); recorded %llu, "
         "replayed %llu, getters from the shadow %llu, read-backs %llu, releases deferred %llu, kills %llu\n",
         g_installs, g_busy, g_optOut, g_refused, g_refused ? ": " : "", g_firstRefusal.c_str(),
         static_cast<unsigned long long>(s.recorded), static_cast<unsigned long long>(s.replayed),
         static_cast<unsigned long long>(s.getterHits), static_cast<unsigned long long>(s.resyncs),
         static_cast<unsigned long long>(s.deferred), static_cast<unsigned long long>(s.kills));
  if (g_installs == 0 || s.recorded == 0) {
    printf("FAIL submit variant: no context ran the submission thread\n");
    ++g_fail;
  }
}
}  // namespace subvar

#include "qv_shard.h"  // QV_SHARD / --shard: the suite split over processes (QvGroup)
// The real GPU belongs to the groups marked for it (QvGpuGroup, QvTimingGroup): they run one process at a time. Every
// hardware device this executable creates (tests and payload code alike) passes here: refused, as a failure that names
// the group, in a shard that runs beside others; in any other run it first takes the machine's GPU lock.
namespace gpuguard {
subvar::CreateFn g_next = nullptr;
std::string g_told, g_device;
std::mutex g_mu;
HRESULT WINAPI Create(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE sw, UINT fl, const D3D_FEATURE_LEVEL* lv, UINT n,
                      UINT sdk, ID3D11Device** dev, D3D_FEATURE_LEVEL* got, ID3D11DeviceContext** ctx) {
  // The submit variant puts its thread on this device (outside NoWrap): its group must run in both variants.
  if (!subvar::g_noWrap && qvshard::g_cur) {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_device != qvshard::g_cur) {
      g_device = qvshard::g_cur;
      if (qvshard::IsOnce(qvshard::g_cur))
        printf("FAIL shard: group '%s' creates a D3D11 device but runs in the plain variant only (take it off kOnce, qv_shard.h)\n", qvshard::g_cur), ++g_fail;
      else if (qvshard::g_times)
        printf("     (group %s: a device for the submit variant)\n", qvshard::g_cur);
    }
  }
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
void Start() {  // before subvar::Start, which wraps what it finds in the import
  void** slot = timercache::FindImport(GetModuleHandleW(nullptr), "d3d11.dll", "D3D11CreateDevice");
  if (!slot) { printf("FAIL gpu guard: D3D11CreateDevice is not imported\n"); ++g_fail; return; }
  g_next = reinterpret_cast<subvar::CreateFn>(*slot);
  DWORD old = 0;
  VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old);
  *slot = reinterpret_cast<void*>(&Create);
  VirtualProtect(slot, sizeof(void*), old, &old);
}
}  // namespace gpuguard

// The last lines of every run: the skipped checks, then "N failure(s), M skipped".
void PrintSummary() {
  subvar::Report();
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
    for (int i = 0; i < 2000 && ctx->GetData(q, &done, sizeof(done), 0) != S_OK; ++i) Sleep(1);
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

}  // namespace

#include "dcs_install.h"  // DCS install lookup (no machine-specific paths)
#include "shadow_inst_test.h"
#include "shadow_tex_test.h"
#include "gb_inst_test.h"
#include "shadow_batch_test.h"
#include "shadow_plan_test.h"
#include "par_upload_test.h"
#include "direct_upload_test.h"
#include "gb_batch_test.h"
#include "split_filter_test.h"
#include "deferred_rec_test.h"
#include "shadow_rec_test.h"
#include "gpu_pass_timing_test.h"
#include "upload_capture.h"
#include "w1_water_test.h"  // W1: [Water] SkipHiddenWater (decision logic, recorded-frame replay, the device path)
#include "water_merge_test.h"  // F9: [Water] MergeWaterSample / FrustumLogEvery, [Log] LogicWait (containment, decisions, guard, lines)
#include "gb_rec_count_test.h"
#include "gb_rec_test.h"
#include "gb_rec_cockpit_test.h"
#include "view_profile_test.h"
#include "frame_start_test.h"
#include "vram_count_test.h"
#include "pass_flush_test.h"
#include "resolve_test.h"  // update-robust wave 0: the resolver's mutation suite, F2 / F3 / F5
#include "resolve_report.h"  // the offline resolve report (QV_RESOLVE_REPORT); the refusal line names every dependency
#include "robust_s1_test.h"  // update-robust S1: NGModel by content
#include "robust_s2_test.h"  // update-robust S2: GPU pass timing, pass flush, view profile pacer, low-power pacer
#include "robust_s45_test.h"  // update-robust wave 1 S4/S5: Scene sort sites, split filter, srv calls by content
#include "dcs2933_test.h"  // DCS 2.9.33.31054: a stamp alone gives nothing; the installed modules resolve by content
#include "robust_s3_test.h"  // update-robust S3: GraphicsCore by content (cascade cache, g-buffer pass, collections)
#include "robust_w1b_test.h"  // update-robust wave 1 remainder: allocator, big pages, task-queue clock, dx levers
#include "robust_w2_test.h"  // update-robust wave 2: cascade pass, triangle counter, partition weights, dx levers
#include "robust_wm_test.h"  // robust/water-merge: F9 water merge + logic wait found by content (Visualizer)
#include "robust_s6_test.h"  // update-robust S6: Scene structure layout, the cockpit overlay camera sites by content
#include "robust_s7_test.h"  // update-robust S7: the last fixed-address developer levers and counters by content
#include "fwd_rec_count_test.h"
#include "fwd_split_test.h"
#if DCSQV_DEV_SRVTRIM
#include "srv_tail_trim_test.h"
#endif
#include "terrain_rig.h"  // what the terrain item tests share: a WARP target with one triangle, DCS's renderer and constant buffer objects
#include "terrain_census_test.h"  // terrain binder census: off = nothing, the analysis, hook bodies on fakes, DCS's setupParams
#include "terrain_rec_test.h"  // terrain shadow recorder observe mode: off, item guard on fakes, comparison, the hook path
#include "terrain_rec_q23_test.h"  // Q23: the two exact trims (SegCheck, InheritedOk in place) and the offline gate bench
#include "terrain_hold_test.h"  // [TerrainHold] On: the census of terrain item copies and its challenge tests
#include "empty_item_skip_test.h"  // [RtMeasure] EmptyItemsSkip: the list, each guard, the check and the read-back
#include "empty_item_vert_test.h"  // ... the third class of terrain items in the same lever
#include "empty_item_late_test.h"  // ... its images read back without a wait, and a new list checked beside the one in use
#include "empty_item_skip_bench_test.h"  // QV_EIF_BENCH
#include "terrain_hold_ride_test.h"  // [TerrainHold] WithSkip: the census beside [D3D] EmptyItemSkip (in QV_EMPTYSKIP_ONLY)
#include "fx_skip_test.h"  // A3: FX pass Apply repeat counter and lean Apply (pure parts; real dx11backend Apply vs lean)
#include "cube_overlap_test.h"  // [D3D] CubeOverlap: the run, every refusal, the overlap never left open
#include "late_run_test.h"  // [D3D] LateDrawRuns: real dx11backend Apply vs the short one, WARP images with planted leaks
#include "status_word_test.h"
#include "prefetch_fix_test.h"
#include "periph_lod_test.h"
#include "robustness_test.h"
#include "long_session_test.h"
#include "gov_test.h"
#include "fixation_depth_test.h"
#include "r94_test.h"  // R94: [Perception] SymbologyTrace, the dev live HUD trace (its helpers are used by far_depth_test / ovl_cpu_test)
#include "scene_cut_test.h"
#include "far_depth_test.h"  // Far depth engine export to Quad Views (layout, fake layer, WARP copy and push)
#include "dxgi_trim_test.h"  // f7 item H: [Dev] TrimAfterFlySec trigger and one real Trim
#include "three_views_test.h"  // 0.7 three views: the fill inside the engine on WARP (colour, depth, motion, state restore)
#include "r84_test.h"  // R84 (R1b): live-object / handle / VRAM probe of the depth-export reinstall (used by the next)
#include "cockpit_mask_test.h"  // R65: cockpit mask export (contract, layout, WARP max filter, xrEndFrame commit, reader fence)
#include "cockpit_ipd_test.h"  // R31 option 3: cockpit at the true eye distance (patch, matcher, WARP pipeline, split)
#include "exit_guard_test.h"  // field report 0.5.5: exit and mission-restart crashes
#include "patch_writers_test.h"  // review 2026-12-22: code writers that suspend each other; the levers after the worker's death
#include "perception_only_test.h"  // [General] PerceptionOnly: perception features only, no engine module
#include "cascade_cache_test.h"  // R33: far shadow cascade cache (math on census matrices, decisions, WARP replica)
#include "chain_fast_test.h"  // R34: shorter culling chains (variants, creation hook, substitution, live check)
#include "chain_derive_test.h"  // audit A2/B4: focus chain = filtered periphery chain census (pure compare logic)
#include "shader_fast_test.h"  // R36: wider grids for single-SM kernels (variants, identification, Dispatch hook, live check)
#include "asub_grid_test.h"  // Faster object culling: addsubobjects live grid (pure parts, WARP exactness, hook path, verify latch)
#include "night_tone_test.h"  // R37: [Night] opt-in night darkening through DCS's tone mapper (pure parts, hook, build checks)
#include "color_grade_test.h"  // [Color] pure parts: the R41 probes (R40 grading removed in R107)
#include "color_mode_test.h"  // R42 [Color] Mode: Fix / Enhanced (pure parts and the pass on WARP)
#include "vrfx_test.h"  // R51 [VrFx] GazeDof / GVision (keys, physiology, state machines, the pass on WARP)
#include "thread_place_test.h"  // R39: [Threads] census and worker placement (mask rule, queries, round trip)
#include "frame_timeline_test.h"  // R52: per-frame timeline, pose probe, event log (keys default 0); placement re-check
#include "r59_stop_passthrough_test.h"  // R59 L1: old payload hooks pass through after Stop
#include "r59_inst_map_test.h"  // R59: shadow_inst maps reuse destroyed shaders' slots
#include "r59_prefault_test.h"  // R59: recycled job does not wait out kPreWaitUs
#include "r59_helmet_cache_test.h"  // R59: helmet material verdicts (reuse, mission reset, no spill)
#include "r59_tls_test.h"  // R59: no 128 KB static TLS table
#include "r59_xr_state_test.h"  // R59: XR session state from the log's new bytes
#include "r59_prefetch_log_test.h"  // R59: prefetch stats log rotated past 1 MB
#include "r62_dev_ini_test.h"  // R62 a1: [Dev] IniPath of 260+ characters
#include "r62_log_numbers_test.h"  // R62: log numbers keep '.' on comma-decimal regions
#include "r62_gbrec_lines_test.h"  // R62: recorder fallback lines vs the app's "turned itself off" scan
#include "r62_vrfx_gap_test.h"  // R62: VrFx state across an all-off gap
#include "r62_night_tone_test.h"  // R62: night tone writes only live modules
#include "r63_scene_check_test.h"  // R63 U2: partition boost only on a verified Scene.dll collect
#include "r63_srvtbl_test.h"  // R63 U5: ownship SceneRenderable vtable by RTTI
#include "r63_tex_tick_test.h"  // R63: the texture dedupe tick stays monotonic
#include "r63_big_pages_test.h"  // R63: big pages undone by a next payload that has them off
#include "r63_lua_hook_test.h"  // R63: the Lua hook loads the module by its exact path (';' in Saved Games)
#include "r63_env_layers_test.h"  // R63: API layers turned off by the environment are marked in the log
#include "r77_test.h"  // R77: uncovered-bugfix round (texture tables, suite kill switch, ...)
#include "r79_test.h"  // R79: one DCSVR_PERCEPTION_SHM_SUFFIX rule for every shared block (R77c N1-N3)
#include "altitude_test.h"  // Depth boost's low-altitude gate: the engine's height export
#include "r83_test.h"  // R83: R82 D1, no false MISSED tone-map swaps at VrFx transitions in Mode 0
#include "r90_test.h"  // R90: lossless hitch fixes (patching, placement, async log, readbacks, Lua, disk, shadow inst)
#include "r93_test.h"  // R93: R92's D1 (async log ring at DCS start) and D2 (FrameTimeline behind the cockpit mask)
#include "r10_xr_chain_test.h"  // r10 (2026-12-10): the d3d11 submission thread's OpenXR wrapper and our OpenXR hooks, one chain in either order
#include "regress07_test.h"  // regress-07 offline fixes: recorder lines without frames, gbuffer inst check names
#include "r95_test.h"       // R95: the symbology emission export (contract, pure parts, ovl_cpu record point)
#include "r95_tone_test.h"  // R95: the tone map's second evaluation on WARP (every colour mode and effect)
#include "r95_pipe_test.h"  // R95: the whole path, the lifecycle (WARP; QV_R95_HW=1: also the GPU)
#include "r95_hw_test.h"    // R95: the GPU cost bench (QV_R95_HW=1) and r95test::Run
#include "r99_test.h"       // R99: the pose hook by displayTime; the symbology replay stage's cost
#include "r101_test.h"      // R101: the learnt HUD field recovers after a bank (aging, recent fallback)
#include "r64_test.h"       // GitHub #64: the helmet's symbology alone (cut windows) for frame generation
#include "r122_test.h"      // R122: the optional per-view DLSS preset (fake NGX / NvAPI)
#if DCSQV_DEV_RESEARCH
#include "focus_twin_test.h"  // R123: the focus twin (census TerrainContexts; WARP pipeline vs stock, byte-exact)
#endif
#include "r126_test.h"       // R126: lossless overhead speed-ups (each against the code it replaced)
#include "overhead_audit_test.h"  // overhead audit 2026-12-08: measure-only costs off by default ([Log] CostTiming)
#include "r130_test.h"       // R130: read-only DLSS feature lifetime instrumentation (fake NGX core)
#include "r132_test.h"       // R132: opt-in release of idle DLSS sets (fake NGX core)
#include "dlss_golden.h"  // golden hashes of the DLSS WARP outputs (refactors keep them)
#include "dlss_rig.h"  // the WARP rig the DLSS tests share
#include "dlss_parts_test.h"  // the DLSS parts on their own: repair / injection decisions, flags, release order (pure)
#include "dlss_shader_bench_test.h"  // the DLSS repair / injection shaders run on WARP through drep::After / Before
#include "dlss_repair_quality_test.h"  // the DLSS repair's quality fixes (C1 thin occluders, C5 weight, C7 cuts / border / emitter age; CPU reference)
#include "dlss_cost_test.h"  // the DLSS repair's cost round: tiles, in-place read, depth precision, shaders on WARP
#include "dlss_lifecycle_test.h"  // the DLSS repair's idle release (B1) and DLSS 5 colour transfer (A2, WARP)
#include "r133_test.h"       // R133: the recorder's motion vectors (exec-time freshness rig, the verify's bracket, dump)
#include "per_eye_pass_test.h"  // per-eye pass stage 0 (exact focus rows, the vertex-shader clone on WARP, the census)
#if DCSQV_DEV_RESEARCH
#include "per_eye_live_test.h"  // per-eye pass stage 2: the live captures' pure parts (per_eye_live.h)
#endif
#if DCSQV_DEV_RESEARCH
#include "vrs_probe_test.h"  // R139: the measure-only VRS probe (keys, schedule, ring map, NvAPI binding, WARP + fake NvAPI)
#endif
#include "shelved_build_test.h"  // the shelved research code behind DCSQV_DEV_RESEARCH / DCSQV_DEV_SRVTRIM (stand-ins)
#include "r111_test.h"      // R111: [Color] PanelGamut (sRGB -> DCI-P3 compensation for a wide-gamut panel)
#include "log_phrases_test.h"  // R107: the log phrases DCS Control parses stay in the source byte-exact
#include "fnv_test.h"  // the shared FNV-1a 64 and its known answers per call site
#include "ini_keys_test.h"  // R107: every key the app writes is still read (live or retired)
#include "shader_cache_dir_test.h"  // [Model] ShaderCacheDir / ShaderCompileWorkers: the cache folder outside the module
#include "r142_test.h"  // R142: the ini reload diff, the engine key set, frame times around a reload
#include "r144_test.h"  // R144: Live mode phase 2 (AllocSlabs / Diagnostics live, settings.cfg followed live)
#include "r146_test.h"  // R146: DCS's D3D11 context behind a device proxy (ReShade): detection, split filter guard
#include "r61_test.h"  // GitHub #61: DLSS masks refused under a D3D wrapper, hook cycle guard, CreateFeature flags under SEH
#include "ctx_guard_test.h"  // research/ctx-table-guard: the split filter's context table guard with SplitFilter off (WARP)
#include "measure_kit_test.h"  // Perf audit 2026-11-10: the measurement kit's pure parts (measure_kit.h, bench.h)
#include "bs_gating_test.h"  // blind-spot audit B3: bench / census hooks gated
#include "periph_census_test.h"  // Perf audit B6: periphery instance census (pure parts, kernels, one WARP run)
#include "star_size_test.h"  // [Color] StarSize: the stars by angle
#include "early_shaders_test.h"  // 0.7 early shaders (SSAO patch and build, identity by output on WARP, swap, census)
#include "view_fix_test.h"  // what the periphery draws differently from the focus (WARP, CPU)
#include "vb_spread_test.h"  // billboard VB spread (identification, copy layout, the WARP draw path through the arm)
#include "vb_pin_test.h"     // billboard VB pinned at creation (pure parts, allocator model, WARP table path)
#include "vb_pin_hw_test.h"  // ... the k1ppin criterion on the GPU (QV_VBPIN_HW=1)
#include "empty_skip_test.h"  // empty terrain buckets: region proof soundness, Inside(), skip gate, live dumps (SKIP when absent)
#include "empty_skip_live_test.h"  // [RtMeasure] EmptySkip glue: hook decision on a fake manager, learning, arming, verify latches, DCS build check
#include "empty_skip2_test.h"  // [RtMeasure] EmptySkip2: caller gate, exact locations, signatures, write watch (WARP), read-back latches, R33
#include "shader_source_test.h"  // DCS's own compiled shaders for the tests: live cache, QV_META2_DIR, the shipped map caches
#include "bb_pack_test.h"  // billboard packing (args, layout, VS patch, cache scan, status; WARP: identification + packed draw = stock, latches)
#include "bb_pack_flat_test.h"  // k16flat: packing in the flat shadow pass with DCS's own flat VS / PS (WARP; QV_BBPK_FLAT_PERF=1: the GPU)
#include "empty_oracle_test.h"  // empty indirect draws (L2 step 1): the proof on DCS's Parse kernels, the read-only live check
#include "empty_item_cascade_test.h"  // [D3D] EmptyItemSkipCascade in the engine (QV_EICASC_ONLY)
#include "empty_item_joint_test.h"  // ... the parts of EmptyItemSkip together (in QV_EMPTYSKIP_ONLY; QV_EIJOINT_ONLY: alone)
#include "rt_measure_test.h"  // rt-audit 2026-12-05 measurement round: [RtMeasure] keys off = stock, the counters on the existing rigs
#include "small_exact2_test.h"  // small exact 2: pass records = stock maps (seeded sequence), tone-map check cache = CheckBound (WARP)
#include "trees_by_limit_test.h"  // N4: distant trees by what limits (pure rule, perf_mon wiring; QV_TREES_ONLY=1: only these)
#include "ipd_learn_sparse_test.h"  // extended IPD dormancy: the learner frame decision ([D3D] CockpitIpdLearnSparse)
#include "invariants_test.h"  // engine parts: all off = stock, kill switch = stock, app ini round trip, defaults
#include "dlss_validate_test.h"  // the DLSS improvements offline: off path = 0.7.3, mask replays through the draw hooks, lifecycle (fake NGX)
#include "rt_lean_test.h"  // render-thread efficiency round: [D3D] RtLeanOff levers = the old code (QV_RT_LEAN_PERF=1: timings)
#include "small_rt2_test.h"  // small RT 2: RtLeanOff 512 / 1024 / 2048 / 4096 = the old code (QV_SRT2_ONLY=1: only these)
#include "hook_lean_test.h"  // [D3D] HookLean: the set against the old code (WARP; in QV_PLEAN_ONLY=1)
#include "payload_lean_test.h"  // [D3D] PayloadLean: each part = the old code, the uninstall's drain sees every thread (QV_PLEAN_ONLY=1; QV_PLEAN_PERF=1: costs)
#include "frame_ab_test.h"  // [Bench] FrameAb: frame-block A/B scheduler, statistics, worker run (QV_FRAMEAB_ONLY=1: only these)
#include "shcat_test.h"  // f7 [Diag] ShaderCatalog: pure parts; QV_SHCAT_ONLY=1 also the creation hooks on WARP
#include "eye_layouts.h"  // the two eyes' views as headset settings make them (frustum, diagtest, contracttest)
#include "diag_test.h"  // [Diag] field instruments: black box, frame marks, terrain items / phases (QV_DIAG_ONLY=1; QV_BBOX_PERF=1 cost)
#include "scope_counters_test.h"  // [Diag] TerrainItemsScope: empty items that fill again, trees, draw order (QV_SCOPE_ONLY=1)
#include "vert_items_test.h"  // [Diag] VertItems: the third class of terrain items (QV_VERT_ONLY=1)
#include "terrain_slots_test.h"  // [D3D] TerrainPrefetch and the one hook on the terrain item slots (QV_TSLOTS_ONLY=1)
#include "terrain_own_test.h"  // [OwnCensus] On: what our own terrain renderer would need, with planted changes (QV_TOWN_ONLY=1)
#include "compute_cull_observe_test.h"  // [D3D] ComputeCull: the observer (QV_CCULL_ONLY=1: only these)
#include "sps_terrain_test.h"  // [D3D] StereoTerrain: the timing-only prototype on WARP (QV_SPST_ONLY=1: only these)
#include "compute_cull_test.h"  // ... the GPU core of its lever (QV_CCULL_ONLY=1)
#include "compute_cull_lever_test.h"  // ... and the lever, through the pass observer (QV_CCULL_ONLY=1)
#include "cb_share_test.h"  // [Suite] CbShareCount: constant uploads repeated in a frame, their price (QV_CBSHARE_ONLY=1)
#include "tree_cull_observe_test.h"  // [D3D] TreeCull: the observer of the distant trees' compute cull (QV_TCULL_ONLY=1: only these)
#include "tree_cull_test.h"  // ... and the lever on it (QV_TCULL_ONLY=1; QV_TCULL_GPU=1: on the GPU)
#include "tree_cull_perf_test.h"  // the price of its checks on the GPU's driver (QV_TCULL_PERF=1, under the exclusive quiet lock)
#include "frame_budget_test.h"  // [Log] FrameBudget: buckets, residual, line, guard (QV_DIAG_ONLY=1; QV_BUDGET_PERF=1 cost)
#include "contract_test.h"  // [Contract] frame contract: views, passes, content time, events, block (QV_CONTRACT_ONLY=1; QV_CONTRACT_PERF=1 cost)
#include "payload_hygiene_test.h"  // payload hygiene: RtLeanOff 16384 / 32768, recorder pool, log writer, audio ini, module scan (QV_PHYG_ONLY=1: only these)
#include "dlss_repair_perf_test.h"  // the DLSS repair's passes: the tone pass's tile skip is exact (WARP); QV_DLSS_REPAIR_PERF=1: GPU cost per pass
#include "dlss_inject_perf_test.h"  // QV_DLSS_INJECT_PERF=1: the DLSS injection = its 2026-12-05 reference (WARP, GPU) and its GPU cost
#include "gap_attrib_test.h"  // GPU map (G1): gap_attrib.h's analysis (calibration, gap = ops + starve + rest, causality)
#include "pass_ident_test.h"  // audit 2026-12-14 T1 / 1.6 A+B: pass identity at execute time, GPU pass timing timestamps mode (WARP)
#include "zero_tiles_test.h"  // GPU map: what large resources really hold (WARP)
#include "clip_watch_test.h"  // E1: the ground arrays and their writes since creation (WARP)
#include "clip_tiles_test.h"  // E1: memory only for written tiles of a ground array (WARP; the lever is not wired)
#include "gap_test.h"  // GPU map (G1): gap_ablate.h / gap_run.h (specs, schedule, blocks, W2, WARP hook path); QV_GAP_W2_PERF=1: the W2 GPU bench
#include "audio_test.h"       // binaural audio module (fake ed_sound image, real ed_sound checks, ownership, null test)
#include "all_levers_test.h"  // after every fixture it uses

// R60: QV_TEST_LOAD=<n> (off by default): n busy threads of normal priority inside this process for the whole run.
// An in-process stand-in for a machine loaded by another program (as DCS loading a mission); never an external load
// process. The threads are detached and end with the process.
void StartTestLoad() {
  const char* e = getenv("QV_TEST_LOAD");
  const int n = e ? atoi(e) : 0;
  if (n <= 0) return;
  printf("     (QV_TEST_LOAD: %d busy threads during the whole run)\n", n);
  for (int i = 0; i < n && i < 256; ++i)
    std::thread([] {
      volatile uint64_t v = 1;
      for (;;) v = v * 6364136223846793005ull + 1;
    }).detach();
}

// R107 (R106 F28): the run's files (bench_*.csv, report_*.txt, profile_*.txt, the test inis) go to
// %TEMP%\qv_test_<pid>\ instead of test\ (509 bench files had piled up there). Paths next to the binary
// (..\src, ..\lua) are taken from the exe's path, not the current directory, so they are unaffected.
// The folder is removed at exit when no check failed (kept for inspection otherwise).
std::wstring g_testOutDir;
void RemoveTree(const std::wstring& dir) {  // a link inside is removed itself, never followed
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      const std::wstring path = dir + L"\\" + fd.cFileName;
      if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
      if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW(path.c_str());
      else if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) RemoveDirectoryW(path.c_str());
      else RemoveTree(path);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  RemoveDirectoryW(dir.c_str());
}
void CleanTestOutDir() {
  if (g_testOutDir.empty() || g_fail) return;
  wchar_t tmp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, tmp);
  SetCurrentDirectoryW(tmp);
  RemoveTree(g_testOutDir);
}
void UseTempOutputDir() {
  wchar_t tmp[MAX_PATH] = {};
  GetTempPathW(MAX_PATH, tmp);
  // A new folder every time. Windows gives a process ID again: on 2026-12-16 a run got the folder of one from the day
  // before, found its resolve_cache entry and failed "a full scan writes the module's entry".
  for (int i = 0; i < 1000; ++i) {
    g_testOutDir = std::wstring(tmp) + L"qv_test_" + std::to_wstring(GetCurrentProcessId()) + (i ? L"_" + std::to_wstring(i) : L"");
    if (CreateDirectoryW(g_testOutDir.c_str(), nullptr) || GetLastError() != ERROR_ALREADY_EXISTS) break;
  }
  if (!SetCurrentDirectoryW(g_testOutDir.c_str())) {
    printf("     (test output: %ls not usable; files go to the current folder)\n", g_testOutDir.c_str());
    g_testOutDir.clear();
    return;
  }
  printf("     (test output folder: %ls)\n", g_testOutDir.c_str());
  atexit(&CleanTestOutDir);
}


#ifdef QV_TEST_NO_MAIN
int TestMain() {
  int argc = 0;
  char** argv = nullptr;
#else
int main(int argc, char** argv) {
  qvcost::g_testForce = true;
  qvcost::g_on = true;  // the tests of the cost lines, timers and counters run with [Log] CostTiming=1 (their default off is ohtest::Run)
#endif
  if (getenv("QV_UNBUFFERED")) setvbuf(stdout, nullptr, _IONBF, 0);  // R97: the order of lines around a crash
  // QV_RESOLVE_REPORT=1 (or a file path): the offline resolve report of the installed DCS (resolve_report.h); no test.
  if (const char* out = getenv("QV_RESOLVE_REPORT")) {
    resolve::cache::g_disabled = true;
    return rreport::Main(out);  // before the working folder moves: a relative path is the caller's
  }
  g_log = stdout;
  g_mute = true;
  UseTempOutputDir();
  if (const int rc = writerstest::Child(argc, argv); rc >= 0) return rc;  // a process patch_writers_test.h started
  qvshard::Init(argc, argv);  // --shard / QV_SHARD (qv_shard.h), before the first switch that runs a part only
  if (qvshard::g_bad) {  // no valid shard, or a part's switch beside --shard: nothing runs
    printf("%d failure(s), nothing ran\n", g_fail);
    return 1;
  }
  // The clock factor and the ini folder the groups expect ("benchmark" used to leave them for every group after it; now
  // no group may run before or after it). "./", not empty: the profile API looks for a bare name in the Windows folder.
  LARGE_INTEGER qpf;
  QueryPerformanceFrequency(&qpf);
  g_qpcToUs = 1e6 / static_cast<double>(qpf.QuadPart);
  g_dir = L"./";
  g_testGazeReader = 1;  // FixationDepth's cone runs as if the pupil shift layer published a gaze
  if (const char* v = getenv("QV_PAYLOAD_LEAN")) g_cfg.payloadLean = atoi(v), SetPayloadLean(PayloadLeanBits(g_cfg.payloadLean));  // every group on the paths of that [D3D] PayloadLean
  if (const char* v = getenv("QV_HOOK_LEAN")) g_cfg.hookLean = atoi(v), SetHookLean(HookLeanBits(g_cfg.hookLean));  // ... of that [D3D] HookLean
  cpass::g_idAssumeForTests = true;  // update-robust F3: the colour rigs' stand-in DCS shader is not a tone map
  resolve::cache::g_disabled = true;  // update-robust: no resolver cache in the user's folder from the tests
  if (getenv("QV_RESOLVE_ONLY")) {  // only the resolver's mutation suites (wave 0, streams S1-S5) and the safety fixes
    d2933test::Run();
    rstest::Run();
    rs1test::Run();
    rs2test::Run();
    s3test::Run();
    rs45test::Run();
    rw1btest::Run();
    rw2test::Run();
    rwmtest::Run();
    rs6test::Run();
    rs7test::Run();
    rreport::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  r90::NoteRingAtLoad();  // R115 (L2): the async log ring before any test (checked in r90::AsyncLog)
  StartTestLoad();
  gpuguard::Start();  // hardware devices: only outside the shards, one process at a time
  subvar::Start();  // DCSQV_TEST_SUBMIT=1: the suite's [D3D] SubmitThread way
  // QV_R146_ONLY=1: only the R146 proxy tests (after the split filter's, which they build on).
  if (getenv("QV_R146_ONLY")) {
    sftest::Run();
    r146test::Run();
    r61test::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_CTXGUARD_ONLY=1: only the context table guard and the tests it touches (split filter, proxy, chain / shader fast).
  if (getenv("QV_CTXGUARD_ONLY")) {
    sftest::Run();
    r146test::Run();
    ctxguardtest::Run();
    ctxguardtest::ForeignRearmTests();  // F1: no re-arm over another program's hook
    ctxguardtest::ForeignHookerTests();  // #62
    cftest::Run();
    shfasttest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_SF_STRESS=<n>: only the split-filter tests, n times (race hunting).
  if (const char* n = getenv("QV_SF_STRESS")) {
    for (int i = 0, k = atoi(n); i < k; ++i) sftest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_DEFREC_ONLY=1: only the deferred-recording tests (R15 A1 infrastructure).
  // QV_DEFREC_BENCH=<rounds>: only its render-thread timing benchmark (3 runs).
  if (const char* n = getenv("QV_DEFREC_BENCH")) {
    drtest::Bench(atoi(n) > 2 ? atoi(n) : 15);
    return 0;
  }
  if (getenv("QV_DEFREC_ONLY")) {
    drtest::Run();
    drtest::RunEmulated();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_R122_ONLY")) {  // R122: only the per-view DLSS preset tests
    r122test::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_R123_ONLY")) {  // R123: only the focus twin tests
#if DCSQV_DEV_RESEARCH
    r123test::Run();
#endif
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_R128_ONLY")) {  // R128: only the dormant-mode tests (QV_R128_HW=1: also the GPU; QV_R128_BENCH=1: cost)
    cktest::r128t::Run(getenv("QV_R128_HW") != nullptr);
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_R126_ONLY")) {  // R126: only the overhead speed-up tests
    r126test::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_R133_ONLY")) {  // R133: only the recorder motion-vector tests (QV_R95_HW=1: the GPU too)
    r133test::Run();
    if (const char* hw = getenv("QV_R95_HW"); hw && atoi(hw) != 0) r133test::Run(true);
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_PEP_ONLY")) {  // only the per-eye pass tests (QV_PEP_ARCHIVE=<folder>: also the census of that folder)
    peptest::Run();
#if DCSQV_DEV_RESEARCH
    pepltest::Run();
#endif
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_SX2_ONLY")) {  // only the small exact 2 tests
    sx2test::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_EARLY_ONLY")) {  // 0.7: only the early-shader tests (QV_EARLY_OUT=<folder>: the SSAO blobs too)
    estest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_VFIX_ONLY")) {  // only the view fixes' tests
    vfixtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_STAR_ONLY")) {  // only the star size tests (QV_STAR_FX=<file>: another Star.fx than the installed one)
    startest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_TCEN_ONLY")) {  // only the terrain census and terrain recorder tests
    tcentest::Run();
    trectest::Run();
    trecq23::Run();
    tholdtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_ESKIP_ONLY")) {  // only the empty terrain bucket tests
    eskiptest::Run();
    eskiplivetest::Run();
    eskip2test::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_EOR_ONLY")) {  // only the empty-draw proof tests (empty_oracle_test.h)
    eotest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_RTM_ONLY")) {  // only the rt-audit 2026-12-05 measurement round's tests (rt_measure_test.h)
    eotest::Run();
    rtmtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_VBPIN_ONLY")) {  // only the billboard VB pin tests (QV_VBPIN_HW=1: the GPU criterion too)
    vbpintest::Run();
    vbpinhw::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_VBSP_ONLY")) {  // only the billboard VB spread tests
    vbsptest::Run();
    vbpintest::Run();
    bbpktest::Run();
    bbflattest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_GPT_ONLY")) {  // audit 2026-12-14: GPU / CPU pass timing, pass identity, gap analysis, measurement kit
    gpttest::Run();
    gatest::Run();
    mktest::Run();
    pidenttest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_GAP_ONLY") || getenv("QV_GAP_W2_PERF")) {  // GPU map (G1): its tests; perf: the W2 GPU bench (quiet lock, no DCS)
    gatest::Run();
    gaptest::Run();
    if (getenv("QV_GAP_W2_PERF")) gaptest::Perf();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_PC_ONLY")) {  // audit B6: only the periphery census and measurement kit tests
    mktest::Run();
    pctest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_VRS_ONLY")) {  // R139: only the VRS probe tests
#if DCSQV_DEV_RESEARCH
    vrstest::Run();
#endif
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_R130_ONLY")) {  // R130: only the DLSS lifetime instrumentation tests
    r130test::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_DLSS_PARTS_ONLY")) {  // only the DLSS parts decision tests (pure) and the repair's CPU reference
    dlsspartstest::Run();
    drqtest::Run();
    dlsscosttest::Run();
    dlsslifetest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_DLSS_BENCH_ONLY")) {  // only the DLSS shader bench (WARP; QV_DLSS_BENCH_STRICT=1: the sub-pixel line too)
    dlssbench::Run();
    dlsslifetest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_DLSS_REPAIR_PERF")) {  // only the DLSS repair's cost per pass: WARP exactness, then the GPU (never with DCS running)
    dlssperf::Run();
    dlssperf::Perf();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_SHCAT_ONLY")) {  // f7 [Diag] ShaderCatalog: pure parts and the creation hooks on WARP
    shcattest::Run(true);
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_SPST_ONLY")) {  // [D3D] StereoTerrain
    spsttest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_CCULL_ONLY") || getenv("QV_CCULL_PERF")) {  // [D3D] ComputeCull: the observer (QV_CCULL_PERF: its cost, the PC's GPU)
    cculltest::Run();
    if (!getenv("QV_CCULL_PERF")) ccoretest::Run(), clevertest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_DIAG_ONLY") || getenv("QV_BBOX_PERF") || getenv("QV_BUDGET_PERF")) {  // [Diag] field instruments and [Log] FrameBudget (QV_BBOX_PERF / QV_BUDGET_PERF: also their cost)
    diagtest::Run();
    fbtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_TCULL_PERF")) {
    tcullperf::Run();
    return 0;
  }
  if (const char* real = getenv("QV_TCULL_REAL")) {
    tculltest::RunLeverReal(real, getenv("QV_TCULL_REAL_WARP") != nullptr);
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_TCULL_GPU")) {
    tculltest::RunLeverGpu();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_TCULL_ONLY")) {  // [D3D] TreeCull: the observer and the lever
    tculltest::Run();
    tculltest::RunLever();
    tculltest::Small();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_VERT_ONLY")) {  // [Diag] VertItems
    verttest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_ALL080_ONLY")) {  // every lever of a new 0.8 user at once (WARP; QV_ALL080_SEED, QV_ALL080_FRAMES)
    subvar::NoWrap noWrap;
    alltest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_SCOPE_ONLY")) {  // [Diag] TerrainItemsScope
    scopetest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_EIF_BENCH")) {  // [D3D] EmptyItemSkip: what a check costs a frame, on the GPU
    eiskiptest::perf::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_EICASC_ONLY")) {  // [D3D] EmptyItemSkipCascade
    eotest::RunCells(), eiskiptest::Run(true);
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_EIJOINT_ONLY")) {  // the parts of [D3D] EmptyItemSkip together
    eiskiptest::Run(false, true);
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_EMPTYSKIP_ONLY")) {  // [RtMeasure] EmptyItemsSkip
    eiskiptest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_TSLOTS_ONLY")) {  // [D3D] TerrainPrefetch, the terrain item slots' one hook
    tslotstest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_TOWN_ONLY")) {  // [OwnCensus]
    towntest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_CBSHARE_ONLY")) {  // [Suite] CbShareCount
    cbsharetest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_CONTRACT_ONLY") || getenv("QV_CONTRACT_PERF")) {  // [Contract] frame contract (QV_CONTRACT_PERF: its cost)
    contracttest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_FRAMEAB_ONLY")) {  // [Bench] FrameAb: the frame-block A/B
    fabtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_TREES_ONLY")) {  // N4: distant trees by what limits (trees_by_limit.h)
    treestest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_PHYG_ONLY")) {  // payload hygiene (P11 / P16) against the old code
    phygtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_PLEAN_ONLY") || getenv("QV_PLEAN_PERF")) {  // [D3D] PayloadLean against the old code (perf: no DCS running)
    if (getenv("QV_PLEAN_PERF")) pleantest::Perf();
    pleantest::Run();
    hleantest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_SRT2_ONLY") || getenv("QV_SRT2_PERF")) {  // small RT 2 (RtLeanOff 512..4096) against the old code (WARP)
    // CPU ns per call, old and new (no DCS running); first, so this thread still gets an observer lane
    if (getenv("QV_SRT2_PERF")) srt2test::Perf();
    srt2test::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_RT_LEAN_ONLY") || getenv("QV_RT_LEAN_PERF")) {  // render-thread efficiency round (perf: no DCS running)
    rtlean::Run();
    if (getenv("QV_RT_LEAN_PERF")) rtlean::Perf();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_BBPK_FLAT_ONLY") || getenv("QV_BBPK_FLAT_PERF")) {  // k16flat: the packing tests (WARP); perf: then the
    bbpktest::Run();                                                   // GPU byte compare and GPU time (quiet lock, no DCS)
    bbflattest::Run();
    if (getenv("QV_BBPK_FLAT_PERF")) bbflattest::Perf();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_DLSS_INJECT_PERF")) {  // only the DLSS injection: WARP exactness, then the GPU cost (never with DCS running)
    dlssinjperf::Run();
    dlssinjperf::Perf();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_DLSS_INJECT_CAND")) {  // only the shared glass loads candidates on the GPU (never with DCS running)
    dlssinjperf::Candidates();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_DLSS_VALIDATE_ONLY")) {  // only the DLSS validation (off path, replay harness, lifecycle with the fake NGX core)
    dlssval::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_R132_ONLY")) {  // R132: only the DLSS idle-set release tests (with R130's, which share the fakes)
    r130test::Run();
    r132test::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_R111_ONLY")) {  // R111: only the PanelGamut tests (QV_R111_HW=1: the GPU cost judged)
    r111test::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_R95_ONLY")) {  // R95: only the symbology export's tests
    r95test::Run();
    r97test::Run();  // R97
    r99test::Run();  // R99
    r101test::Run();  // R101
    r64test::Run();  // GitHub #64
    if (const char* hw = getenv("QV_R95_HW"); hw && atoi(hw) != 0) cktest::r128t::Run(true);  // R128 (GPU too)
    if (const char* hw = getenv("QV_R95_HW"); hw && atoi(hw) != 0) r133test::Run(true);  // R133 (driver command lists)
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_FTL_ONLY=1: only the frame_timeline.h tests (R52).
  if (getenv("QV_FTL_ONLY")) {
    ftltest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_PLOD_ONLY=1: only the periph_lod.h tests (R26 13).
  if (getenv("QV_PLOD_ONLY")) {
    plodtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_COCKPITIPD_ONLY=1: only the cockpit-at-true-IPD tests (cockpit_ipd.h, R31 option 3).
  if (getenv("QV_COCKPITIPD_ONLY")) {
    cktest::Run();
    r59helmet::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // R69: QV_MASK_ONLY=1: only the cockpit mask / depth companion tests.
  if (getenv("QV_MASK_ONLY")) {
    mask65test::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_FIXDEPTH_ONLY=1: only the fixation depth tests (Depth boost).
  if (getenv("QV_FIXDEPTH_ONLY")) {
    fdtest::Run();
    sctest::Run();
    fartest::Run();
    dttest::Run();
    mask65test::Run();
    cktest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_GOV_ONLY=1: only the R30 tests (perf sampler, detector, governor, status bits, log lines).
  if (getenv("QV_GOV_ONLY")) {
    govtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_SHREC_ONLY=1: only the shadow recorder tests (R17 S1-S3).
  if (getenv("QV_SHREC_ONLY")) {
    srtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_GBREC_ONLY=1: only the G-buffer recorder tests (R18 S1-S3).
  if (getenv("QV_GBREC_ONLY")) {
    grtest::Run();
    gbcktest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_VPROF_ONLY=1: only the synthetic pose and view profile tests.
  if (getenv("QV_VPROF_ONLY")) {
    vptest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_FSTART_ONLY=1: only the frame-start and runnable-threads counter tests (R22 E1, E3).
  if (getenv("QV_FSTART_ONLY")) {
    fsttest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_PFLUSH_ONLY=1: only the pass flush tests.
  if (getenv("QV_PFLUSH_ONLY")) {
    pftest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_FXSKIP_ONLY=1: only the FX Apply repeat / lean Apply tests (A3).
  if (getenv("QV_FXSKIP_ONLY")) {
    fxstest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_CUBE_ONLY=1: only the cube overlap tests ([D3D] CubeOverlap; QV_CUBE_HW=1: with NvAPI on the PC's GPU).
  if (getenv("QV_CUBE_ONLY")) {
    cubetest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_LATERUN_ONLY=1: only the late draw run tests ([D3D] LateDrawRuns).
  if (getenv("QV_LATERUN_ONLY")) {
    lrtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_SRVTRIM_ONLY=1: only the setShaderResources tail trim tests (R15 F2).
  if (getenv("QV_SRVTRIM_ONLY")) {
#if DCSQV_DEV_SRVTRIM
    strtest::Run();
#endif
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_PFFIX_ONLY=1: only the terrain prefetch fix tests (prefetch_fix.h).
  if (getenv("QV_PFFIX_ONLY")) {
    pfxtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_FWDREC_ONLY=1: only the forward recorder S0 counter tests (R21).
  if (getenv("QV_FWDREC_ONLY")) {
    frctest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_FWDSPLIT_ONLY=1: only the forward pass split tests (A5).
  if (getenv("QV_FWDSPLIT_ONLY")) {
    fstest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_EXIT_ONLY=1: only the field-report 0.5.5 tests (DCS exit race, mission restart).
  if (getenv("QV_EXIT_ONLY")) {
    extest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_ROBUST_ONLY=1: only the robustness-round regression tests.
  if (getenv("QV_ROBUST_ONLY")) {
    rbtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_LONGSESS_ONLY=1: only the long-session round's tests (reused meshes, table bounds, weights, pages, GPU share).
  if (getenv("QV_LONGSESS_ONLY")) {
    lstest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_VRAM_ONLY=1: only the GPU pass timing and VRAM census tests.
  // QV_CC_ONLY=1: only the R33 cascade cache tests.
  if (getenv("QV_CC_ONLY")) {
    cctest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_NT_ONLY=1: only the R37 night tone tests.
  if (getenv("QV_NT_ONLY")) {
    nttest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_REGRESS07_ONLY=1: only the regress-07 log-line tests (and R130's DLSS load line).
  if (getenv("QV_REGRESS07_ONLY")) {
    regress07test::Run();
    r130test::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_ASUB_ONLY=1: only the addsubobjects live-grid tests (QV_ASUB_DXBC=<e24f7d0a .dxbc>: DCS's kernel too).
  if (getenv("QV_ASUB_ONLY")) {
    asubtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_SHF_ONLY=1: only the R36 shader fast tests.
  if (getenv("QV_SHF_ONLY")) {
    shfasttest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_CF_ONLY=1: only the R34 chain fast tests.
  if (getenv("QV_CF_ONLY")) {
    cftest::Run();
    cdtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_PO_ONLY=1: only the [General] PerceptionOnly tests.
  if (getenv("QV_PO_ONLY")) {
    potest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_INVARIANTS_ONLY=1: only the engine-part invariants (invariants_test.h).
  if (getenv("QV_INVARIANTS_ONLY")) {
    invtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_WMERGE_ONLY=1: only the F9 water merge tests (water_merge.h).
  if (getenv("QV_WMERGE_ONLY")) {
    wmtest::Run();
    rwmtest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_W1_ONLY=1: only the W1 water skip tests.
  if (getenv("QV_W1_ONLY")) {
    w1test::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  // QV_AUDIO_ONLY=1: only the binaural audio module tests.
  if (getenv("QV_AUDIO_ONLY")) {
    audiotest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  if (getenv("QV_VRAM_ONLY")) {
    gpttest::Run();
    vctest::Run();
    PrintSummary();
    return g_fail ? 1 : 0;
  }
  potest::EarlyFixationTick();  // R107: before any test maps GraphicsCore.dll (perception_only_test.h)
  if (QvGroup("lptest")) lptest::Run();  // R107: app-parsed log phrases
  if (QvGroup("fnvtest")) fnvtest::Run();  // src/fnv.h: known answers for every call site that uses it
  if (QvGroup("iktest")) iktest::Run();  // R107: the app's ini keys, retired keys
  if (QvGroup("audiotest")) audiotest::Run(audiotest::kFunctional);  // binaural audio module
  if (QvGroup("audiotest stress")) audiotest::Run(audiotest::kStress);
  if (QvTimingGroup("audiotest clock")) audiotest::Run(audiotest::kClock);
  // The cache prewarm compiles on the workers whenever they idle: off for the suite (counts of D3DCompile calls
  // would depend on timing); "shadow inst prewarm" turns it on for its own worker.
  shadowinst::g_prewarmOn = false;
  if (QvGroup("scdtest")) scdtest::Run();  // the shader cache's folder, worker count and disk caps
  if (QvGroup("r142test")) r142test::Run();  // R142: ini reload diff and engine key set (the LoadConfig kill-switch checks: "R142 reload")
  alignas(64) static uint8_t periph[0x700], focus[0x700];
  Vec3 eye{1000.0, 50.0, -2000.0}, fwd{0, 0, 1}, up{0, 1, 0};
  // The views and volumes the group "frustum" builds and the groups "shadow caster" and "saccade" read (they run in
  // its process: qvshard::GroupWith).
  alignas(64) static uint8_t vols[4][0x700];
  std::vector<ViewInfo> views;
  if (QvGroup("frustum")) {
  MakeFrustum(periph, eye, fwd, up, -1.2, 1.0, -1.1, 1.0, 0.05, 20000);  // ~50 deg half
  MakeFrustum(focus, eye, fwd, up, -0.30, 0.30, -0.28, 0.30, 0.05, 20000);  // ~17 deg half

  Frustum fp = DecodeFrustum(periph), ff = DecodeFrustum(focus);
  Check(fp.valid && ff.valid, "decode both frusta");
  Check(Len(fp.apex - eye) < 1e-6 && Len(ff.apex - eye) < 1e-6, "apex recovered");
  Check(Dot(ff.forward, fwd) > 0.9999, "forward recovered");
  printf("     periph mean half=%.1f deg, focus mean half=%.1f deg\n", fp.meanHalfAngle * 57.2958,
         ff.meanHalfAngle * 57.2958);

  uint8_t block[kPlaneBlockSize];
  // keep 0.35 of a focus spanning tan -0.30..0.30 -> excluded |tan x| < 0.105.
  BuildExclusionBlock(block, ff, 0.35);
  Vec3 centre = eye + fwd * 100.0;
  Check(InsideBlock(block, centre, 1.0), "centre object excluded");
  Check(InsideBlock(block, eye + Vec3{0.09, 0, 1} * 100.0, 0.1), "object in opaque core excluded");
  Check(!InsideBlock(block, eye + Vec3{0.12, 0, 1} * 100.0, 0.1), "object in blend band kept");
  Check(!InsideBlock(block, eye + Vec3{0.29, 0, 1} * 100.0, 0.1), "object at focus border kept");
  Check(!InsideBlock(block, eye + Vec3{0.5, 0, 1} * 100.0, 0.1), "object outside focus kept");
  // Asymmetric focus (gaze off-centre): the core must follow the focus centre.
  // MakeFrustum's "right" is fwd x up = -x, so this focus spans x in [-0.8, -0.2].
  alignas(64) static uint8_t offc[0x700];
  MakeFrustum(offc, eye, fwd, up, 0.20, 0.80, -0.30, 0.30, 0.05, 20000);
  Frustum fo = DecodeFrustum(offc);
  BuildExclusionBlock(block, fo, 0.35);
  Check(InsideBlock(block, eye + Vec3{-0.50, 0, 1} * 100.0, 0.1), "off-centre core excluded");
  Check(!InsideBlock(block, eye + Vec3{-0.25, 0, 1} * 100.0, 0.1), "off-centre band kept");
  Check(!InsideBlock(block, centre, 0.1), "head-centre kept when gaze is off-centre");

  // Full block (debug hole) equals the focus frustum.
  BuildExclusionBlock(block, ff, 1.0);
  Check(InsideBlock(block, eye + Vec3{0.28, 0, 1} * 100.0, 0.1) &&
            !InsideBlock(block, eye + Vec3{0.32, 0, 1} * 100.0, 0.1),
        "keep=1 matches focus frustum");

  // QVFR log on this machine (may be held open for writing by a running DCS).
  double sm = ReadQvfrSmoothing();
  printf("     qvfr smoothing read: %.2f\n", sm);
  // -1 = no QVFR log with a quad views session yet (a fresh machine before the first VR run): nothing to parse.
  if (sm < 0.0) QvSkip("QVFR smoothing parsed: no Quad-Views-Foveated.log session on this machine\n");
  else Check(sm < 0.5, "QVFR smoothing parsed");
  sm = 0.30;
  g_qvSmoothing = sm;
  Check(std::fabs(EffectiveKeep() - 0.35) < 1e-9, "auto keep = 1 - 2*0.30 - 0.05");

  // Volume copy with exclusion.
  alignas(64) static uint8_t dst[0x700];
  Check(MakeVolumeWithExclusion(dst, periph, block), "volume copy");
  Check(*reinterpret_cast<uint64_t*>(dst + kVolExclSize) == 1 &&
            *reinterpret_cast<uint8_t**>(dst + kVolExclPtr) == dst + kVolExclInline &&
            memcmp(dst, periph, kVolExclPtr) == 0,
        "exclusion list layout");

  // Classification over a fake CollectionInfo array: L periph, R periph, L focus, R focus.
  Vec3 eyeR = eye + Vec3{0.064, 0, 0};
  MakeFrustum(vols[0], eye, fwd, up, -1.2, 1.0, -1.1, 1.0, 0.05, 20000);
  MakeFrustum(vols[1], eyeR, fwd, up, -1.0, 1.2, -1.1, 1.0, 0.05, 20000);
  MakeFrustum(vols[2], eye, fwd, up, -0.3, 0.3, -0.28, 0.3, 0.05, 20000);
  MakeFrustum(vols[3], eyeR, fwd, up, -0.3, 0.3, -0.28, 0.3, 0.05, 20000);
  static uint8_t infos[5 * kCollectionInfoStride];
  memset(infos, 0, sizeof(infos));
  for (int i = 0; i < 4; ++i)
    *reinterpret_cast<uint8_t**>(infos + i * kCollectionInfoStride + kCiClipVolume) = vols[i];
  *reinterpret_cast<uint16_t*>(infos + 4 * kCollectionInfoStride) = 8;  // non-main pass
  *reinterpret_cast<uint8_t**>(infos + 4 * kCollectionInfoStride + kCiClipVolume) = vols[0];
  Patch patches[16];
  int pairs = 0, patched = 0;
  g_enabled = true;
  Prepare(5, infos, patches, 16, &pairs, &patched, views);
  Check(pairs == 2 && patched == 3, "two pairs found, 3 infos patched (incl. shared pass)");
  Check(*reinterpret_cast<uint8_t**>(infos + 4 * kCollectionInfoStride + kCiClipVolume) ==
            *reinterpret_cast<uint8_t**>(infos + kCiClipVolume),
        "pass sharing the peripheral volume keeps sharing the replacement");
  Check(views.size() == 4 && views[0].partner == 2 && views[1].partner == 3, "same-eye pairing");
  uint8_t* v0 = *reinterpret_cast<uint8_t**>(infos + kCiClipVolume);
  Check(v0 != vols[0] && *reinterpret_cast<uint64_t*>(v0 + kVolExclSize) == 1, "periph volume swapped");
  for (int i = 0; i < patched; ++i) *reinterpret_cast<uint8_t**>(patches[i].slot) = patches[i].original;
  Check(*reinterpret_cast<uint8_t**>(infos + kCiClipVolume) == vols[0], "restore");

  // Eyes of different sizes, heights and cants (eye_layouts.h) with small to large focus views, the focus straight ahead
  // and off to a side: each periphery view pairs with its own eye's focus view.
  alignas(64) static uint8_t lay[5][0x700];
  static uint8_t li[5 * kCollectionInfoStride];
  auto collect = [&](int n) {
    memset(li, 0, sizeof(li));
    for (int i = 0; i < n; ++i) *reinterpret_cast<uint8_t**>(li + i * kCollectionInfoStride + kCiClipVolume) = lay[i];
    std::vector<ViewInfo> v;
    const int p = Classify(static_cast<uint32_t>(n), li, v);
    return std::pair<int, std::vector<ViewInfo>>(p, v);
  };
  const double gaze[3][2] = {{0, 0}, {0.35, 0.2}, {-0.45, -0.3}};
  for (const eyelay::Layout& y : eyelay::kLayouts) {
    int bad = 0, n = 0;
    for (const double section : {0.25, 0.35, 0.5, 0.6, 0.7, 0.8, 0.9})
      for (const auto& g : gaze) {
        for (int e = 0; e < 2; ++e) {
          const double a = (e ? -1 : 1) * y.cantDeg * 0.017453292519943295;  // the left eye turned to its left (+x)
          const Vec3 f{std::sin(a), 0, std::cos(a)}, at = eye + Vec3{e ? -0.032 : 0.032, 0, 0};
          // The head's straight ahead in the canted eye's own tangents: opposite the cant.
          const eyelay::Eye p = y.e[e], q = eyelay::Focus(p, section, g[0] + std::tan(a), g[1]);
          MakeFrustum(lay[e], at, f, up, p.l, p.r, p.d, p.u, 0.05, 20000);
          MakeFrustum(lay[2 + e], at, f, up, q.l, q.r, q.d, q.u, 0.05, 20000);
        }
        // A targeting pod's view elsewhere, as wide as a focus view: never one of the four.
        MakeFrustum(lay[4], eye + Vec3{3, -1, 2}, fwd, up, -0.2, 0.2, -0.2, 0.2, 0.05, 20000);
        const auto [p, v] = collect(5);
        ++n;
        if (!(p == 2 && v.size() == 5 && v[0].role == 1 && v[0].partner == 2 && v[1].role == 1 && v[1].partner == 3 &&
              v[2].role == 2 && v[3].role == 2 && v[4].partner == -1 && v[2].partner == -1 && v[3].partner == -1)) {
          if (!bad++) printf("     layout %s, focus %.2f: %d pairs\n", y.name, section, p);
        }
      }
    char t[160];
    snprintf(t, sizeof(t), "each eye's periphery and focus pair up, layout %s (%d of %d)", y.name, n - bad, n);
    Check(!bad, t);
  }
  // No Quad Views: two eyes, a targeting pod and a mirror give no pair, also with one eye much narrower.
  for (const eyelay::Layout& y : eyelay::kLayouts) {
    for (int e = 0; e < 2; ++e)
      MakeFrustum(lay[e], eye + Vec3{e ? -0.032 : 0.032, 0, 0}, fwd, up, y.e[e].l, y.e[e].r, y.e[e].d, y.e[e].u, 0.05, 20000);
    MakeFrustum(lay[2], eye + Vec3{3, -1, 2}, fwd, up, -0.2, 0.2, -0.2, 0.2, 0.05, 20000);
    MakeFrustum(lay[3], eye + Vec3{0.5, 0.4, 0.8}, Vec3{0, 0, -1}, up, -0.3, 0.3, -0.1, 0.1, 0.05, 20000);
    Check(collect(4).first == 0, "two eyes without Quad Views: no pair");
  }
  }

  // Frame heap slabs: a fake TFrameMemoryHeap<1> with the original's bump
  // semantics (aligned size, xadd on +0x18, null past +0x10).
  if (QvGroup("frame heap")) {
    struct FakeHeap {
      uint8_t* base;
      uint64_t pad;
      uint8_t* end;
      std::atomic<uint8_t*> cursor;
    };
    static_assert(offsetof(FakeHeap, end) == 0x10 && offsetof(FakeHeap, cursor) == 0x18, "heap layout");
    static std::vector<uint8_t> mem(64 << 20);
    static FakeHeap heap;
    struct F {
      static void* Get(void* h, size_t size) {
        auto* fh = static_cast<FakeHeap*>(h);
        size_t a = (size + 15) & ~static_cast<size_t>(15);
        uint8_t* p = fh->cursor.fetch_add(a);
        return p + a > fh->end ? nullptr : p;
      }
      static void Reset(void* h) {
        auto* fh = static_cast<FakeHeap*>(h);
        fh->cursor = fh->base;
      }
    };
    heap.base = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(mem.data()) + 15) & ~uintptr_t(15));
    heap.end = heap.base + (48 << 20);
    heap.cursor = heap.base;
    frameheap::g_orig = &F::Get;
    frameheap::g_origReset = &F::Reset;
    bool aligned = true, inside = true, noOverlap = true;
    for (int on = 0; on < 2; ++on) {
      g_frameHeapOn = on == 1;
      for (int frame = 0; frame < 3; ++frame) {
        std::vector<std::vector<std::pair<uint8_t*, size_t>>> recs(8);
        std::vector<std::thread> th;
        for (int t = 0; t < 8; ++t)
          th.emplace_back([&, t] {
            for (int i = 0; i < 20000; ++i) {
              size_t sz = 16 + ((i * 37 + t * 11) % 400);
              auto* p = static_cast<uint8_t*>(frameheap::HookGet(&heap, sz));
              if (p) recs[t].push_back({p, sz});
            }
          });
        for (auto& x : th) x.join();
        std::vector<std::pair<uint8_t*, size_t>> all;
        for (auto& v : recs) all.insert(all.end(), v.begin(), v.end());
        std::sort(all.begin(), all.end());
        for (size_t i = 0; i < all.size(); ++i) {
          if (reinterpret_cast<uintptr_t>(all[i].first) & 15) aligned = false;
          if (all[i].first < heap.base || all[i].first + all[i].second > heap.end) inside = false;
          if (i && all[i - 1].first + all[i - 1].second > all[i].first) noOverlap = false;
        }
        frameheap::HookReset<0>(&heap);
      }
    }
    // Near the end of the heap the original is used directly.
    g_frameHeapOn = true;
    heap.cursor = heap.end - 1000;
    void* last = frameheap::HookGet(&heap, 64);
    Check(last == heap.end - 1000, "frame heap: near the end the original allocator is used");
    // R3: a collect call starts a new slab generation (no slab outlives a culling call).
    {
      heap.cursor = heap.base;
      uint8_t* a = static_cast<uint8_t*>(frameheap::HookGet(&heap, 64));  // a new slab
      uint8_t* b = static_cast<uint8_t*>(frameheap::HookGet(&heap, 64));  // from it
      frameheap::OnCollect();
      uint8_t* c = static_cast<uint8_t*>(frameheap::HookGet(&heap, 64));  // a new slab after the collect
      Check(b == a + 64 && c >= a + frameheap::kSlab,
            "frame heap R3: a collect call starts a new slab generation (the next request takes a new slab)");
    }
    // R3: another module importing a function is found (the test process: some module imports GetCurrentProcess from
    // KERNEL32.dll); none imports edCore's reset_memory here; a module named as known is not reported.
    {
      const HMODULE other = frameheap::OtherImporter(nullptr, 0, "KERNEL32.dll", "GetCurrentProcess");
      const HMODULE none = frameheap::OtherImporter(nullptr, 0, "edCore.dll", "?reset_memory@?$TFrameMemoryHeap@$00@@QEAAXXZ");
      const HMODULE self = GetModuleHandleW(nullptr);
      const HMODULE notSelf = frameheap::OtherImporter(&self, 1, "KERNEL32.dll", "GetCurrentProcess");
      Check(other && !none && notSelf != self,
            "frame heap R3: the import scan finds another importer of a function and skips the known ones");
    }
    // D4: the timer resolution request only on a change; released only if this payload made it.
    {
      const bool wasSet = g_timerResSet;
      SetTimerResolution(false);
      const uint64_t c0 = g_timerResCalls;
      SetTimerResolution(false);  // never set by us: no FALSE call
      const bool noRelease = g_timerResCalls == c0 && !g_timerResSet;
      SetTimerResolution(true);
      const bool set = g_timerResCalls == c0 + 1 && g_timerResSet;
      SetTimerResolution(true);  // a reload with the same value: no call
      const bool same = g_timerResCalls == c0 + 1;
      SetTimerResolution(false);
      const bool released = g_timerResCalls == c0 + 2 && !g_timerResSet;
      SetTimerResolution(wasSet);
      Check(noRelease && set && same && released,
            "D4: NtSetTimerResolution only when the value changes, FALSE only after our own TRUE");
    }
    // D2: the cost-weight scale from the occupied slots equals the whole-table walk (random objects, costs and
    // weights, evictions and a rebuild in between).
    {
      auto clearTable = [] {
        for (partw::Slot& s : partw::g_table) s.obj = nullptr, s.cost = 0, s.orig = 0, s.seen = 0;
        for (auto& w : partw::g_occ) w = 0;
        partw::g_live = 0, partw::g_tombs = 0;
      };
      clearTable();
      const uint32_t age0 = partw::g_evictAge.load();
      uint64_t rng = 0x9E3779B97F4A7C15ull;
      auto next = [&rng] { rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17; return rng; };
      bool same = true;
      int rounds = 0;
      for (int r = 0; r < 40; ++r) {
        for (int i = 0; i < 600; ++i) {
          void* obj = reinterpret_cast<void*>((next() & 0xFFFFFFFFF0ull) | 0x1000);
          if (partw::Slot* s = partw::Find(obj, true)) {
            const uint64_t v = next();
            s->cost = (v & 7) ? static_cast<float>(v % 100000) : 0.f;
            s->orig = (v & 0x30) ? static_cast<float>((v >> 20) % 1000) / 7.f : 0.f;
          }
        }
        partw::g_evictAge = (r % 5 == 4) ? 0u : 1000000u;  // every fifth round: aged slots evicted
        for (int a = 0; a < 64; ++a) partw::Age();
        if (r == 20) partw::Rebuild();
        same = same && partw::ScaleOccupied() == partw::ScaleFullScan();
        ++rounds;
      }
      const bool nonzero = partw::ScaleFullScan() > 0;
      partw::g_evictAge = age0;
      clearTable();
      Check(same && nonzero && rounds == 40 && partw::ScaleOccupied() == 0.f,
            "D2: cost weights' scale from the occupied-slot bitmap equals the whole-table walk (40 random rounds)");
    }
    g_frameHeapOn = false;
    Check(aligned && inside, "frame heap slabs: 16-byte aligned, inside the heap");
    Check(noOverlap, "frame heap slabs: no overlapping allocations, with and without slabs");
    frameheap::g_orig = nullptr;
  }

  // Pose sweep: yaw rotation of returned views keeps unit quaternions and
  // rotates positions about Y; nothing changes when off.
  if (QvTimingGroup("pose sweep")) {
    struct Fake {
      static int32_t Locate(void*, const void*, void*, uint32_t cap, uint32_t* count, uint8_t* views) {
        *count = 2;
        for (uint32_t i = 0; i < cap && i < 2; ++i) {
          float* q = reinterpret_cast<float*>(views + i * 64 + 16);
          q[0] = 0; q[1] = 0; q[2] = 0; q[3] = 1;            // identity orientation
          q[4] = i ? 0.032f : -0.032f; q[5] = 1.2f; q[6] = 0;  // eye positions
        }
        return 0;
      }
    };
    posesweep::g_tramp = &Fake::Locate;
    alignas(16) uint8_t views[2 * 64] = {};
    uint32_t count = 0;
    posesweep::g_on = false;
    posesweep::Hook(nullptr, nullptr, nullptr, 2, &count, views);
    float* q0 = reinterpret_cast<float*>(views + 16);
    Check(q0[3] == 1 && q0[1] == 0 && q0[4] == -0.032f, "pose sweep off: views unchanged");
    // t = 7 s into the recording: slow sweep, yaw = 60*sin(2*pi*2/8) = 60 deg
    LARGE_INTEGER now, f;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&f);
    g_qpcToUs = 1e6 / static_cast<double>(f.QuadPart);
    posesweep::g_sweep = true;  // what Start() sets with g_on
    posesweep::g_on = true;
    // The hook reads the clock itself: yaw > 30 deg holds for ~0.67 s after
    // t = 7 s, so a test thread preempted that long retries with a fresh t0.
    for (int attempt = 0; attempt < 10; ++attempt) {
      QueryPerformanceCounter(&now);
      posesweep::g_t0 = now.QuadPart - static_cast<int64_t>(7.0 * f.QuadPart);
      posesweep::Hook(nullptr, nullptr, nullptr, 2, &count, views);
      if (std::fabs(posesweep::g_yawDeg.load()) > 30.0) break;
    }
    posesweep::g_on = false;
    posesweep::g_sweep = false;
    double yaw = posesweep::g_yawDeg.load() * 3.14159265358979 / 180.0;
    double len = std::sqrt(q0[0] * q0[0] + q0[1] * q0[1] + q0[2] * q0[2] + q0[3] * q0[3]);
    double expectY = std::sin(yaw / 2), expectW = std::cos(yaw / 2);
    double px = -0.032 * std::cos(yaw), pz = 0.032 * std::sin(yaw);
    printf("     pose sweep: yaw %.1f deg, q=(%.3f %.3f %.3f %.3f), left eye at (%.4f %.3f %.4f)\n",
           posesweep::g_yawDeg.load(), q0[0], q0[1], q0[2], q0[3], q0[4], q0[5], q0[6]);
    Check(std::fabs(posesweep::g_yawDeg.load()) > 30.0, "pose sweep applies a yaw in the slow phase");
    Check(std::fabs(len - 1.0) < 1e-5, "pose sweep keeps unit quaternions");
    Check(std::fabs(q0[1] - expectY) < 1e-5 && std::fabs(q0[3] - expectW) < 1e-5, "pose sweep orientation = yaw about Y");
    Check(std::fabs(q0[4] - px) < 1e-5 && std::fabs(q0[6] - pz) < 1e-5 && q0[5] == 1.2f, "pose sweep rotates positions about Y");
    posesweep::g_tramp = nullptr;
  }

  // Pacer MWAITX stub: called with rsi = flags, the way the patched loop does.
  if (QvTimingGroup("pacer mwaitx")) {
  if (pacer::HasMonitorx()) {
    auto* mem = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    // caller: push rsi; mov rsi, rcx; call stub (rel32); pop rsi; ret
    uint8_t* stub = mem + 64;
    uint8_t* c = mem;
    pacer::Emit(c, {0x56, 0x48, 0x89, 0xCE, 0xE8});
    int32_t rel = static_cast<int32_t>(stub - (c + 4));
    memcpy(c, &rel, 4);
    c += 4;
    pacer::Emit(c, {0x5E, 0xC3});
    const double tsc = 4.7e9;
    pacer::EmitMwaitStub(stub, static_cast<uint32_t>(tsc * 0.005));  // 5 ms: long enough to observe
    DWORD old;
    VirtualProtect(mem, 4096, PAGE_EXECUTE_READ, &old);
    auto call = reinterpret_cast<void (*)(volatile uint8_t*)>(mem);
    alignas(64) static volatile uint8_t flags[64];
    auto ms = [](LARGE_INTEGER a, LARGE_INTEGER b) {
      LARGE_INTEGER f;
      QueryPerformanceFrequency(&f);
      return (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart;
    };
    // Wall-clock bounds: a preempted test thread (CPU load) only makes an
    // attempt longer, so each bound must hold in the best of 20 attempts
    // (the first attempt passes on an idle machine).
    LARGE_INTEGER t0, t1;
    double exitNow = 1e9, slept = 0, woke = 1e9;
    bool sleptOk = false;
    for (int attempt = 0; attempt < 20 && exitNow >= 0.5; ++attempt) {
      flags[0] = 0;
      QueryPerformanceCounter(&t0);
      call(flags);
      QueryPerformanceCounter(&t1);
      exitNow = std::min(exitNow, ms(t0, t1));
    }
    for (int attempt = 0; attempt < 20 && !sleptOk; ++attempt) {
      flags[0] = 1;
      flags[12] = 0;
      QueryPerformanceCounter(&t0);
      call(flags);
      QueryPerformanceCounter(&t1);
      slept = ms(t0, t1);
      sleptOk = slept > 0.01 && slept < 50.0;
    }
    for (int attempt = 0; attempt < 20 && woke >= 50.0; ++attempt) {
      flags[0] = 1;
      std::thread waker([] {
        Sleep(1);
        flags[0] = 0;
      });
      QueryPerformanceCounter(&t0);
      call(flags);
      QueryPerformanceCounter(&t1);
      waker.join();
      woke = std::min(woke, ms(t0, t1));
    }
    printf("     pacer stub: exit flag %.3f ms, timeout %.3f ms, woken by write %.3f ms\n", exitNow, slept, woke);
    Check(exitNow < 0.5, "pacer stub returns at once when the exit flag is already set");
    // MWAITX may wake early (interrupts); it must sleep a little and never
    // longer than the timeout.
    Check(sleptOk, "pacer stub sleeps, bounded by the timeout");
    Check(woke < 50.0, "pacer stub returns after a write to the flags");
    Check(flags[12] == 0, "pacer stub leaves the flags untouched");
  } else {
    QvSkip("pacer stub: CPU has no MONITORX\n");
  }
  }

  // Allocator slabs: a fake StructBufferManager with the original semantics
  // (page search 0xc1b0, locked bump 0xbf30, reset slot 7). Many threads
  // allocate; no two allocations may overlap within a generation, every
  // result must match its (page, index) out-parameters, and the reset must
  // invalidate every slab.
  if (QvGroup("allocator slabs")) {
    struct FakeMgr {
      void* vt;
      uint8_t* begin;
      uint8_t* end;
      uint8_t* cap;
      std::mutex m;  // stands in for the ed::mutex at +0x20
    };
    static_assert(offsetof(FakeMgr, m) == 0x20, "mutex offset");
    static FakeMgr mgr;
    static std::vector<uint8_t> pageMem(0x30 * 256);
    mgr.begin = mgr.end = pageMem.data();
    mgr.cap = pageMem.data() + pageMem.size();
    struct Fakes {
      static void Lock(void* mu) { static_cast<std::mutex*>(mu)->lock(); }
      static void Unlock(void* mu) { static_cast<std::mutex*>(mu)->unlock(); }
      static allocslab::Page* Scan(void* m, uint32_t size, uint32_t count) {
        auto* fm = static_cast<FakeMgr*>(m);
        for (uint8_t* p = fm->begin; p < fm->end; p += 0x30) {
          auto* pg = reinterpret_cast<allocslab::Page*>(p);
          if (pg->elemSize == size && pg->capBytes - pg->used >= size * count) return pg;
        }
        uint32_t n = std::max(count, 0xFE00u / size);
        auto* pg = reinterpret_cast<allocslab::Page*>(fm->end);
        *pg = {static_cast<uint32_t>((fm->end - fm->begin) / 0x30), size, n, n * size, 0, 0,
               static_cast<uint8_t*>(malloc(n * size)), nullptr};
        fm->end += 0x30;
        return pg;
      }
      static uint8_t* Alloc(void* m, uint32_t size, uint32_t count, uint32_t* page, uint32_t* index) {
        auto* fm = static_cast<FakeMgr*>(m);
        fm->m.lock();
        allocslab::Page* pg = Scan(m, size, count);
        uint32_t used = pg->used;
        pg->used += size * count;
        *page = pg->idx;
        *index = used / size;
        fm->m.unlock();
        return pg->data + used;
      }
      static void Reset(void* m) {
        auto* fm = static_cast<FakeMgr*>(m);
        for (uint8_t* p = fm->begin; p < fm->end; p += 0x30) {
          auto* pg = reinterpret_cast<allocslab::Page*>(p);
          pg->prevUsed = pg->used;
          pg->used = 0;
        }
      }
    };
    allocslab::g_lock = &Fakes::Lock;
    allocslab::g_unlock = &Fakes::Unlock;
    allocslab::g_scan = [](void* m, uint32_t size, uint32_t count) {  // allocslab::ScanFn: the record's bytes
      return reinterpret_cast<uint8_t*>(Fakes::Scan(m, size, count));
    };
    allocslab::g_tramp = &Fakes::Alloc;
    allocslab::g_origReset = &Fakes::Reset;
    g_allocSlabBytes = 4096;

    struct Rec {
      uint32_t page, off, len;
      uint8_t* ptr;
    };
    bool allMatch = true, noOverlap = true;
    uint64_t totalSlow = 0, totalCalls = 0;
    for (int mode = 0; mode < 2; ++mode) {
      g_allocSlabsOn = mode == 1;
      for (int frame = 0; frame < 3; ++frame) {
        std::vector<std::vector<Rec>> recs(8);
        std::vector<std::thread> th;
        for (int t = 0; t < 8; ++t)
          th.emplace_back([&, t] {
            uint32_t sizes[4] = {0x60, 0x70, 0xA0, 0xB0};
            for (int i = 0; i < 3000; ++i) {
              uint32_t size = sizes[(i * 7 + t) % 4], count = 1 + (i % 5), pg = 0, idx = 0;
              uint8_t* p = allocslab::HookAlloc(&mgr, size, count, &pg, &idx);
              recs[t].push_back({pg, idx * size, size * count, p});
            }
          });
        for (auto& x : th) x.join();
        std::map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> byPage;
        for (auto& v : recs)
          for (const Rec& r : v) {
            auto* pg = reinterpret_cast<allocslab::Page*>(mgr.begin + r.page * 0x30);
            if (r.ptr != pg->data + r.off || r.off + r.len > pg->used) allMatch = false;
            byPage[r.page].push_back({r.off, r.len});
          }
        for (auto& kv : byPage) {
          auto& v = kv.second;
          std::sort(v.begin(), v.end());
          for (size_t i = 1; i < v.size(); ++i)
            if (v[i - 1].first + v[i - 1].second > v[i].first) noOverlap = false;
        }
        allocslab::HookReset(&mgr);  // per-frame reset through the hooked slot
      }
    }
    allocslab::Totals tot = allocslab::Snapshot();
    totalSlow = tot.slow;
    totalCalls = tot.calls;
    printf("     allocator slabs: %llu calls, %llu slow-path reservations with slabs on\n",
           static_cast<unsigned long long>(totalCalls), static_cast<unsigned long long>(totalSlow));
    Check(allMatch, "every allocation matches its page and index, inside the used range");
    Check(noOverlap, "no two allocations overlap within a frame, with and without slabs");
    Check(totalSlow > 0 && totalSlow < totalCalls / 10, "slabs serve most requests without the lock");
    g_allocSlabsOn = false;
    allocslab::g_tramp = nullptr;
  }

  // Shadow caster tightening: no caster whose shadow can reach a view may be
  // removed, and some casters must be removed.
  if (QvGroupWith("shadow caster", "frustum")) {
    g_enabled = false;
    const Vec3 L = Normalize(Vec3{0.3, -0.7, 0.6});
    auto basis = [&](double rot, Vec3& X, Vec3& Y) {
      Vec3 x0 = Normalize(Cross(L, Vec3{0, 1, 0}));
      Vec3 y0 = Cross(x0, L);
      X = x0 * std::cos(rot) + y0 * std::sin(rot);
      Y = Cross(X, L);
    };
    auto makeBox = [&](uint8_t* vol, Vec3 X, Vec3 Y, Vec3 c, double hx, double hy, double back, double front) {
      memset(vol, 0, kVolSize);
      Vec3 ax[3] = {X, Y, L};
      double lo[3] = {Dot(X, c) - hx, Dot(Y, c) - hy, Dot(L, c) - back};
      double hi[3] = {Dot(X, c) + hx, Dot(Y, c) + hy, Dot(L, c) + front};
      for (int a = 0; a < 3; ++a) {
        WritePlane(vol, 2 * a, Plane{ax[a], -lo[a]});
        WritePlane(vol, 2 * a + 1, Plane{ax[a] * -1.0, hi[a]});
      }
      *reinterpret_cast<int32_t*>(vol + kPlaneCount) = 6;
    };
    alignas(64) static uint8_t casc[4][0x700], terr[0x700];
    static uint8_t sinfos[9 * kCollectionInfoStride];
    memset(sinfos, 0, sizeof(sinfos));
    Vec3 X, Y;
    basis(0.0, X, Y);
    const double ext[4] = {30, 120, 900, 5000};
    for (int c = 0; c < 4; ++c) {
      Vec3 mid = eye + fwd * (ext[c] * 0.5);
      makeBox(casc[c], X, Y, mid, ext[c], ext[c], ext[c] * 2, ext[c]);
    }
    Vec3 X2, Y2;
    basis(0.2, X2, Y2);
    makeBox(terr, X2, Y2, eye, 60000, 60000, 60000, 60000);
    for (int i = 0; i < 4; ++i)
      *reinterpret_cast<uint8_t**>(sinfos + i * kCollectionInfoStride + kCiClipVolume) = vols[i];
    for (int c = 0; c < 4; ++c) {
      uint8_t* ci = sinfos + (4 + c) * kCollectionInfoStride;
      *reinterpret_cast<uint16_t*>(ci + kCiShadingModel) = 14;
      *reinterpret_cast<uint8_t**>(ci + kCiClipVolume) = casc[c];
    }
    *reinterpret_cast<uint16_t*>(sinfos + 8 * kCollectionInfoStride + kCiShadingModel) = 15;
    *reinterpret_cast<uint8_t**>(sinfos + 8 * kCollectionInfoStride + kCiClipVolume) = terr;

    Patch sp[32];
    int sn = 0;
    g_shadowDebugInvert = false;
    for (int pass = 0; pass < 3; ++pass) {
    // pass 0: terrain map present (exact light); 1: tracking the cached light;
    // 2: no reference, both non-horizontal axes treated as possible lights.
    if (pass == 1) *reinterpret_cast<uint8_t**>(sinfos + 8 * kCollectionInfoStride + kCiClipVolume) = nullptr;
    if (pass == 2) g_lightValid = false;
    sn = 0;
    PrepareShadows(9, sinfos, sp, 32, &sn);
    Check(sn == 4, "all four cascades get a tightened volume");

    // Receivers as plane lists, for the reference ray test.
    std::vector<std::vector<Plane>> recv(4);
    for (int i = 0; i < 4; ++i) ReadPlanes(vols[i], recv[i]);
    // A receiver samples a cascade only inside its footprint (the box slabs
    // across the light) and nothing visible lies below the floor height.
    auto rayHits = [&](Vec3 p, const std::vector<Plane>& box) {
      for (const auto& recvPlanes : recv) {
        std::vector<Plane> pl = recvPlanes;
        for (const Plane& q : box)
          if (std::fabs(Dot(q.n, L)) < 0.999) pl.push_back(q);
        pl.push_back({Vec3{0, 1, 0}, -g_cfg.shadowFloorY});
        double t0 = 0, t1 = 1e6;
        for (const Plane& q : pl) {
          double a = Dot(q.n, L), b = Dot(q.n, p) + q.d;  // need b + a t >= 0
          if (std::fabs(a) < 1e-12) {
            if (b < 0) t1 = -1;
          } else if (a > 0) {
            t0 = std::max(t0, -b / a);
          } else {
            t1 = std::min(t1, -b / a);
          }
        }
        if (t0 <= t1) return true;
      }
      return false;
    };
    int violations = 0, removed = 0, total = 0, addedMax = 0;
    uint32_t seed = 12345;
    auto rnd = [&]() {
      seed = seed * 1664525u + 1013904223u;
      return (seed >> 8) / double(1 << 24);
    };
    for (int c = 0; c < 4; ++c) {
      uint8_t* tv = *reinterpret_cast<uint8_t**>(sinfos + (4 + c) * kCollectionInfoStride + kCiClipVolume);
      int np = *reinterpret_cast<int32_t*>(tv + kPlaneCount);
      addedMax = std::max(addedMax, np - 6);
      std::vector<Plane> all;
      ReadPlanes(tv, all);
      std::vector<Plane> box;
      ReadPlanes(casc[c], box);
      for (int k = 0; k < 20000; ++k) {
        Vec3 mid = eye + fwd * (ext[c] * 0.5);
        Vec3 p = mid + X * ((rnd() * 2 - 1) * ext[c]) + Y * ((rnd() * 2 - 1) * ext[c]) +
                 L * ((rnd() * 3 - 2) * ext[c]);
        bool inBox = true;
        for (const Plane& q : box)
          if (Dot(q.n, p) + q.d < 0) inBox = false;
        if (!inBox) continue;
        ++total;
        bool kept = true;
        for (const Plane& q : all)
          if (Dot(q.n, p) + q.d < 0) kept = false;
        if (!kept) ++removed;
        if (!kept && rayHits(p, box)) ++violations;
      }
    }
    for (int i = 0; i < sn; ++i) *reinterpret_cast<uint8_t**>(sp[i].slot) = sp[i].original;
    printf("     shadow tightening pass %d: %d of %d box points removed, max %d planes added\n", pass, removed, total,
           addedMax);
    Check(violations == 0, "no removed caster can shadow a view");
    Check(removed > total / 20, "tightening removes a meaningful share of the cascade boxes");
    Check(*reinterpret_cast<uint8_t**>(sinfos + 4 * kCollectionInfoStride + kCiClipVolume) == casc[0],
          "cascade restore");
    }
  }

  // Saccade detection: same views twice = no hold, moved focus = hold.
  if (QvGroupWith("saccade", "frustum")) {
    g_cfg.saccadeDeg = 1.0;
    g_cfg.saccadeHoldFrames = 6;
    Check(!UpdateGazeAndCheckHold(views), "first frame no hold");
    Check(!UpdateGazeAndCheckHold(views), "static gaze no hold");
    std::vector<ViewInfo> moved = views;
    MakeFrustum(vols[2], eye, fwd, up, -0.2, 0.4, -0.28, 0.3, 0.05, 20000);  // ~5.6 deg shift
    moved[2].fr = DecodeFrustum(vols[2]);
    Check(UpdateGazeAndCheckHold(moved), "gaze jump starts hold");
    for (int i = 0; i < 5; ++i) UpdateGazeAndCheckHold(moved);
    Check(!UpdateGazeAndCheckHold(moved), "hold ends after 6 frames");
  }

  // Real Scene.dll: exports and vtable slot.
  if (QvGroup("scene dll")) {
  HMODULE scene = dcsinstall::LoadBinary(L"Scene.dll");
  if (!dcsinstall::Found())
    dcsinstall::Skip("map Scene.dll");
  else
    Check(scene != nullptr, "map Scene.dll");
  if (scene) {
    auto vt = reinterpret_cast<void**>(GetProcAddress(scene, kViewVtable));
    void* fn = reinterpret_cast<void*>(GetProcAddress(scene, kCollectExport));
    Check(vt && fn && vt[kCollectSlot] == fn, "vtable slot 3 == collectSceneObjectsRenderables");
  }
  }
  // Benchmark: synthetic frames, ON is 10% cheaper. Its one check (the state before it comes back) reads no clock:
  // beside the other shards.
  if (QvGroup("benchmark")) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpcToUs = 1e6 / static_cast<double>(f.QuadPart);
    g_dir = L"./";
    g_cfg.benchBlocks = 6;
    g_cfg.benchBlockSec = 2;
    g_cfg.benchSettleSec = 0.2;
    std::atomic<bool> stop{false};
    std::thread frames([&] {
      while (!stop) {
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        double ms = g_enabled.load() ? 9.0 : 10.0;
        do QueryPerformanceCounter(&b);
        while ((b.QuadPart - a.QuadPart) * g_qpcToUs < ms * 1000);
        BenchOnFrame(b.QuadPart, g_enabled.load() ? 900 : 1000, 500, 1000);
      }
    });
    g_enabled = true;
    RunBenchmark(0, true);
    stop = true;
    frames.join();
    Check(g_enabled.load(), "bench restores previous state");
  }
  // Profiler: a busy thread must show up with a multi-frame stack (on a loaded machine it may get no sample: SKIP).
  if (QvTimingGroup("profiler")) {
    std::atomic<bool> stop{false};
    std::thread busy([&] {
      volatile double x = 1.0;
      while (!stop) x = std::sqrt(x + 1.0);
    });
    // Profiles left by earlier runs or other phases (same folder) must not be
    // mistaken for this one: note what exists before, then read only the new
    // file (names carry the second they were written, so the newest new one).
    auto listProfiles = [] {
      std::set<std::wstring> names;
      WIN32_FIND_DATAW fd;
      HANDLE h = FindFirstFileW(L"./profile_*.txt", &fd);
      if (h != INVALID_HANDLE_VALUE) {
        do names.insert(fd.cFileName);
        while (FindNextFileW(h, &fd));
        FindClose(h);
      }
      return names;
    };
    const std::set<std::wstring> before = listProfiles();
    prof::Run(2, 4, 1, "selftest");
    stop = true;
    busy.join();
    std::wstring mine;
    for (const std::wstring& n : listProfiles())
      if (!before.count(n) && n > mine) mine = n;
    const bool found = !mine.empty();
    bool hasExe = false, noSamples = false;
    if (found) {
      FILE* f = nullptr;
      _wfopen_s(&f, (L"./" + mine).c_str(), L"r");
      char line[512];
      int shown = 0;
      while (f && fgets(line, sizeof(line), f)) {
        if (strstr(line, "test_main.exe")) hasExe = true;
        if (shown == 0 && strstr(line, " 0 samples")) noSamples = true;
        if (shown++ < 14) printf("     | %s", line);
      }
      if (f) fclose(f);
      DeleteFileW((L"./" + mine).c_str());
    }
    if (found && noSamples)
      QvSkip("profiler sampled the busy thread: the profiler got no stack samples (machine under load)\n");
    else
      Check(found && hasExe, "profiler sampled the busy thread");
  }
  // Timer cache: the hook only reads the cached value, refreshed by the updater.
  if (QvTimingGroup("timer cache")) {
    // Real-timer calls are counted per thread: the hook path (this thread)
    // must make none, whatever the updater does meanwhile. The updater's
    // progress is waited for with a deadline, never a fixed sleep (a loaded
    // machine can delay it).
    TestSpin spin("timer cache");
    static std::atomic<int> hookThreadCalls{0};
    static DWORD hookTid = 0;
    hookTid = GetCurrentThreadId();
    timercache::g_orig = [] {
      if (GetCurrentThreadId() == hookTid) ++hookThreadCalls;
      return ED_FakeTime();
    };
    timercache::g_periodUs = 1000;
    timercache::g_cached = timercache::g_orig.load()();
    const uint64_t refresh0 = timercache::g_refreshes.load();
    HANDLE t = CreateThread(nullptr, 0, timercache::Updater, nullptr, 0, nullptr);
    auto waitFor = [](auto cond) {
      const ULONGLONG end = GetTickCount64() + 30000;
      while (!cond() && GetTickCount64() < end) Sleep(1);
      return cond();
    };
    waitFor([&] { return timercache::g_refreshes.load() > refresh0; });
    timercache::g_on = true;
    const int before = hookThreadCalls.load();
    double first = timercache::Hook();
    for (int i = 0; i < 100000; ++i) timercache::Hook();
    const int during = hookThreadCalls.load() - before;
    const bool advanced = waitFor([&] { return timercache::Hook() > first; });
    double later = timercache::Hook();
    Check(during == 0, "hook path never calls the real timer (only the ~1 kHz updater does)");
    Check(advanced && later > first, "cached value advances");
    // Lag of the cached value behind the real clock: the updater runs every
    // ~1 ms, so the best of a few samples is far below 0.1 s even under load.
    double lag = 1e9;
    for (int i = 0; i < 50 && lag >= 0.1; ++i) {
      const double cached = timercache::Hook();
      lag = std::min(lag, ED_FakeTime() - cached);
      if (lag >= 0.1) Sleep(2);
    }
    Check(lag >= 0 && lag < 0.1, "cached value tracks real time");
    const bool refreshed = waitFor([&] { return timercache::g_refreshes.load() > refresh0 + 10; });
    const int refresh = static_cast<int>(timercache::g_refreshes.load() - refresh0);
    Check(refreshed && refresh > 10, "updater refreshes at ~1 kHz");
    timercache::g_on = false;
    int b2 = hookThreadCalls.load();
    timercache::Hook();
    Check(hookThreadCalls.load() >= b2 + 1, "disabled cache passes calls through");
    Check(timercache::FindImport(GetModuleHandleW(nullptr), "KERNEL32.dll", "QueryPerformanceCounter") != nullptr,
          "IAT lookup finds an import");

    // [Hotkeys] Toggle parser and the in-flight kill switch.
    {
      int vk = -1, mods = -1;
      Check(ParseHotkey(L"122:6", vk, mods) && vk == 122 && mods == 6, "hotkey 122:6 = Alt+Shift+F11");
      Check(ParseHotkey(L"0:0", vk, mods) && vk == 0 && mods == 0, "hotkey 0:0 = off");
      Check(!ParseHotkey(L"255:1", vk, mods) && vk == 0, "hotkey key 255 rejected");
      Check(!ParseHotkey(L"120:8", vk, mods), "hotkey modifiers 8 rejected");
      Check(!ParseHotkey(L"0:2", vk, mods), "hotkey key 0 with modifiers rejected");
      Check(!ParseHotkey(L"F11", vk, mods) && !ParseHotkey(L"122", vk, mods) && !ParseHotkey(L"122:", vk, mods) &&
                !ParseHotkey(L"122:6x", vk, mods) && !ParseHotkey(L"", vk, mods),
            "hotkey malformed values rejected");

      const Config saved = g_cfg;
      const wchar_t* iniPath = L"./DcsQvCull.ini";
      auto writeIni = [&](const char* extra) {
        FILE* f = nullptr;
        _wfopen_s(&f, iniPath, L"w");
        fprintf(f, "[Timing]\nShaderTimeCache=1\nCacheUs=1000\n[Scene]\nPartitionBoost=1\n[Hotkeys]\nToggle=122:6\n%s", extra);
        fclose(f);
      };
      // [Perception] FarDepthCoverageMode: absent -> hdr (1), "overlay" -> 0,
      // anything else -> hdr, logged once as invalid.
      {
        bool inv = true;
        Check(ParseFarCoverageMode(L"", &inv) == 1 && !inv && ParseFarCoverageMode(L"hdr", &inv) == 1 && !inv &&
                  ParseFarCoverageMode(L"HDR", &inv) == 1 && !inv && ParseFarCoverageMode(L"overlay", &inv) == 0 &&
                  !inv && ParseFarCoverageMode(L"Overlay", &inv) == 0 && !inv &&
                  ParseFarCoverageMode(L"ldr", &inv) == 1 && inv,
              "FarDepthCoverageMode parse: empty/hdr -> hdr, overlay (any case) -> overlay, other -> hdr + invalid");
        writeIni("");
        LoadConfig(true);
        Check(g_cfg.farDepthCoverageMode == 1, "ini: FarDepthCoverageMode absent -> hdr (the default)");
        // R107 (R106 F06): a key missing from the ini behaves as DCS Control ships it (the code default equals the
        // template's value), and a fresh Config agrees with the parse.
        {
          const Config fresh;
          Check(g_cfg.shadowRecorderScope == 0x30f && fresh.shadowRecorderScope == 0x30f,
                "R107 default: [Model] ShadowRecorderScope missing -> 0x30f (shipped)");
          Check(g_cfg.gbufferRecorderScope == 0x10055 && fresh.gbufferRecorderScope == 0x10055,
                "R107 default: [Model] GBufferRecorderScope missing -> 0x10055 (shipped)");
          Check(g_cfg.gbufferRecorderByOrdinal && fresh.gbufferRecorderByOrdinal,
                "R107 default: [Model] GBufferRecorderByOrdinal missing -> 1 (shipped)");
          Check(g_cfg.prefetchWindowMs == 5000 && fresh.prefetchWindowMs == 5000 && pffix::kDefaultWindowMs == 5000,
                "R107 default: [Prefetch] WindowMs missing -> 5000 (shipped; the module's own default too)");
          Check(g_cfg.cockpitTrueIpdLighting && fresh.cockpitTrueIpdLighting,
                "R107 default: [Perception] CockpitTrueIpdLighting missing -> 1 (shipped)");
          Check(g_cfg.cockpitTrueIpdToggleVk == 0 && g_cfg.cockpitTrueIpdToggleMods == 0 &&
                    fresh.cockpitTrueIpdToggleVk == 0 && fresh.cockpitTrueIpdToggleMods == 0,
                "R107 default: [Perception] CockpitTrueIpdToggle missing -> 0:0, no live hotkey (shipped)");
          Check(g_cfg.suiteBenchEngine && fresh.suiteBenchEngine,
                "R107 default: [Suite] BenchEngine missing -> 1 (shipped)");
          Check(g_cfg.suiteQuick && fresh.suiteQuick, "R107 default: [Suite] Quick missing -> 1 (shipped)");
        }
        writeIni("[Perception]\nFarDepthCoverageMode=overlay\n");
        LoadConfig(true);
        Check(g_cfg.farDepthCoverageMode == 0, "ini: FarDepthCoverageMode=overlay -> overlay");
        writeIni("[Perception]\nFarDepthCoverageMode=hdr\n");
        LoadConfig(true);
        Check(g_cfg.farDepthCoverageMode == 1, "ini: FarDepthCoverageMode=hdr -> hdr");
        const int il0 = g_farCovInvalidLogs;
        const bool was = g_farCovInvalidLogged;
        g_farCovInvalidLogged = false;
        writeIni("[Perception]\nFarDepthCoverageMode=bogus\n");
        LoadConfig(true);
        const bool firstRead = g_cfg.farDepthCoverageMode == 1 && g_farCovInvalidLogs == il0 + 1;
        LoadConfig(true);
        Check(firstRead && g_cfg.farDepthCoverageMode == 1 && g_farCovInvalidLogs == il0 + 1,
              "ini: FarDepthCoverageMode=bogus -> hdr, logged once as invalid (not again on the next read)");
        g_farCovInvalidLogged = was || g_farCovInvalidLogged;
      }
      // R49: [D3D] SplitFilter defaults to 1 (the shipped setting; ChainFast / ShaderFast rely on it); 0 still turns it off.
      writeIni("");
      LoadConfig(true);
      const bool sfDefault = g_cfg.splitFilter;
      writeIni("[D3D]\nSplitFilter=0\n");
      LoadConfig(true);
      const bool sfOff = !g_cfg.splitFilter;
      Check(sfDefault && sfOff, "ini: [D3D] SplitFilter absent -> 1 (the shipped default), SplitFilter=0 -> off");
      writeIni("");
      LoadConfig(true);
      Check(g_cfg.toggleVk == 122 && g_cfg.toggleMods == 6 && !g_cfg.developerKeys, "ini hotkey read, developer keys off");
      Check(timercache::g_on.load() && g_partitionBoost.load(), "ini state: cache and boost on");
      ToggleEngine();
      Check(!timercache::g_on.load() && !g_partitionBoost.load() && g_engineOff.load(), "toggle turns both off");
      ToggleEngine();
      Check(timercache::g_on.load() && g_partitionBoost.load() && !g_engineOff.load(), "second toggle restores ini state");
      ToggleEngine();
      g_benchRunningFlag = true;
      Check(!ToggleEngine() && g_engineOff.load(), "toggle refused while a suite runs");
      g_benchRunningFlag = false;
      Sleep(20);
      // R142: a reload resets the kill switch only when an engine key changed value (ini_diff.h). The ini's mtime
      // is moved forward by hand each time (+1 s, never equal to the old time).
      auto bumpIni = [&]() {
        HANDLE h = CreateFileW(iniPath, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                               0, nullptr);
        FILETIME bumped = g_iniTime;
        reinterpret_cast<ULARGE_INTEGER*>(&bumped)->QuadPart += 10000000;
        SetFileTime(h, nullptr, nullptr, &bumped);
        CloseHandle(h);
      };
      {
        // 1. A comment-only rewrite (a new mtime, the same keys): nothing changed, the switch stays OFF.
        const uint64_t r0 = g_iniReloads.load();
        writeIni("; profile applied\n");
        bumpIni();
        LoadConfig(false);
        Check(g_iniReloads.load() == r0 + 1 && g_lastIniChanges.empty() && g_engineOff.load() &&
                  !timercache::g_on.load() && !g_partitionBoost.load(),
              "R142 reload: a new mtime with identical keys (a comment-only rewrite) changes no key and keeps the "
              "kill switch OFF (cache and boost stay off)");
        // 2. The same content again, only the mtime moved: still nothing.
        bumpIni();
        LoadConfig(false);
        Check(g_iniReloads.load() == r0 + 2 && g_lastIniChanges.empty() && g_engineOff.load(),
              "R142 reload: an mtime change with identical content resets nothing");
        // 3. A Live write of visual-only keys (DCS Control's Visual realism / perception pages): stays OFF.
        const char* visual =
            "[Color]\nMode=%d\nPanelGamut=1\n[ColorFix]\nExposureEV=0.5\n[ColorEnhanced]\nGlare=1\nGlareStrength=0.7\n"
            "[Night]\nNightTone=1\n[VrFx]\nGVisionStrength=0.6\n[DLSS]\nFocusPreset=K\n[Perception]\n"
            "CockpitTrueIpdOwnship=2\n[General]\nBeeps=0\n";
        char text[512];
        snprintf(text, sizeof(text), visual, 2);
        writeIni(text);
        bumpIni();
        LoadConfig(false);
        bool allVisual = g_lastIniChanges.size() == 10;
        for (const inidiff::Change& ch : g_lastIniChanges) allVisual = allVisual && !ch.engine && !ch.hadOld && ch.hasNew;
        Check(allVisual && !g_lastIniEngineChange && g_engineOff.load() && !timercache::g_on.load() &&
                  !g_partitionBoost.load() && g_colorCfg.mode == 2,
              "R142 reload: a visual-only change ([Color] [ColorFix] [ColorEnhanced] [Night] [VrFx] [DLSS] [Perception] "
              "[General] Beeps; 10 keys) is applied (colour mode 2) and keeps the kill switch OFF");
        // 4. A value change of a visual key the ini already had: still OFF.
        snprintf(text, sizeof(text), visual, 1);
        writeIni(text);
        bumpIni();
        LoadConfig(false);
        Check(g_lastIniChanges.size() == 1 && g_lastIniChanges[0].hadOld && g_lastIniChanges[0].oldVal == L"2" &&
                  g_lastIniChanges[0].newVal == L"1" && g_engineOff.load() && g_colorCfg.mode == 1,
              "R142 reload: [Color] Mode 2->1 is the only change, applied, and the kill switch stays OFF");
        // 5. An engine key's value changes ([Timing] CacheUs 1000 -> 900): the switch is reset to ON.
        {
          FILE* f = nullptr;
          _wfopen_s(&f, iniPath, L"w");
          fprintf(f, "[Timing]\nShaderTimeCache=1\nCacheUs=900\n[Scene]\nPartitionBoost=1\n[Hotkeys]\nToggle=122:6\n");
          fclose(f);
        }
        bumpIni();
        LoadConfig(false);
        int nEngine = 0;
        for (const inidiff::Change& ch : g_lastIniChanges) nEngine += ch.engine ? 1 : 0;
        const bool engineReset = g_lastIniEngineChange && nEngine == 1 && !g_engineOff.load() &&
                                 timercache::g_on.load() && g_partitionBoost.load();
        writeIni("");
        bumpIni();
        LoadConfig(false);
        Check(engineReset && !g_engineOff.load(),
              "R142 reload: an engine key's value change ([Timing] CacheUs 1000->900) resets the kill switch to ON");
        // 6. Switched OFF again, an engine key added ([Prefetch] Mode=off, absent before) also resets it.
        ToggleEngine();
        const bool offAgain = g_engineOff.load();
        writeIni("[Prefetch]\nMode=off\n");
        bumpIni();
        LoadConfig(false);
        Check(offAgain && g_lastIniEngineChange && !g_engineOff.load() && timercache::g_on.load() &&
                  g_partitionBoost.load(),
              "ini change resets the switch to ON (R142: only when an engine key changed: [Prefetch] Mode added)");
        // 7. D3: a reload while a writer holds the ini (unreadable) keeps the settings in effect (no module defaults
        // for a second) and reads it again at the next tick.
        writeIni("[Prefetch]\nMode=off\n[Color]\nMode=2\n");  // (writeIni's own [Hotkeys] wins over a second one)
        bumpIni();
        LoadConfig(false);
        const bool before = g_colorCfg.mode == 2;
        const uint64_t r7 = g_iniReloads.load();
        HANDLE lk = CreateFileW(iniPath, GENERIC_READ | FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        FILETIME lt = g_iniTime;
        reinterpret_cast<ULARGE_INTEGER*>(&lt)->QuadPart += 10000000;
        if (lk != INVALID_HANDLE_VALUE) SetFileTime(lk, nullptr, nullptr, &lt);
        LoadConfig(false);
        const bool kept = g_colorCfg.mode == 2 && g_iniReloads.load() == r7;
        if (lk != INVALID_HANDLE_VALUE) CloseHandle(lk);
        LoadConfig(false);  // readable again: read at once (the mtime was not taken)
        const bool reread = g_iniReloads.load() == r7 + 1 && g_colorCfg.mode == 2;
        Check(lk != INVALID_HANDLE_VALUE && before && kept && reread,
              "D3: an unreadable ini at a reload keeps the last settings; read again at the next tick");
        // 8. The same at the start: no engine optimization by the keys' defaults.
        const int tries = g_iniStartTries;
        g_iniStartTries = 2;
        lk = CreateFileW(iniPath, GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        LoadConfig(true);
        const bool engineStaysOut = g_perceptionOnly.load() && !g_cfg.shadowInst;
        if (lk != INVALID_HANDLE_VALUE) CloseHandle(lk);
        LoadConfig(true);
        g_iniStartTries = tries;
        Check(lk != INVALID_HANDLE_VALUE && engineStaysOut && !g_perceptionOnly.load() && g_cfg.shadowInst,
              "an ini that cannot be read at the start: the engine's optimizations stay out; read as usual otherwise");
        // 9. During a benchmark nothing of the configuration moves; the change is read when it has ended.
        writeIni("[Prefetch]\nMode=off\n[Model]\nShadowInstancing=0\n");
        bumpIni();
        const uint64_t r9 = g_iniReloads.load();
        g_benchRunningFlag = true;
        LoadConfig(false);
        const bool held = g_cfg.shadowInst && g_iniReloads.load() == r9;
        g_benchRunningFlag = false;
        LoadConfig(false);
        Check(held && !g_cfg.shadowInst && g_iniReloads.load() == r9 + 1,
              "an ini change during a benchmark is read after it, the configuration unchanged until then");
      }
      // Dev mode: [Dev] IniPath replaces the deployed ini, and is watched too.
      {
        FILE* f = nullptr;
        _wfopen_s(&f, L"./dev_test.ini", L"w");
        fprintf(f, "[Hotkeys]\nToggle=120:3\nDeveloperKeys=1\n");
        fclose(f);
        writeIni("[Dev]\nIniPath=.\\dev_test.ini\n");
        HANDLE h2 = CreateFileW(iniPath, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, 0, nullptr);
        FILETIME bumped2 = g_iniTime;
        reinterpret_cast<ULARGE_INTEGER*>(&bumped2)->QuadPart += 20000000;
        SetFileTime(h2, nullptr, nullptr, &bumped2);
        CloseHandle(h2);
        LoadConfig(false);
        Check(g_cfg.toggleVk == 120 && g_cfg.toggleMods == 3 && g_cfg.developerKeys && !g_devDir.empty(),
              "dev mode: settings come from [Dev] IniPath");
        Sleep(20);
        _wfopen_s(&f, L"./dev_test.ini", L"w");
        fprintf(f, "[Hotkeys]\nToggle=121:1\n");
        fclose(f);
        HANDLE h3 = CreateFileW(L"./dev_test.ini", FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_EXISTING, 0, nullptr);
        FILETIME bumped3 = g_devIniTime;
        reinterpret_cast<ULARGE_INTEGER*>(&bumped3)->QuadPart += 10000000;
        SetFileTime(h3, nullptr, nullptr, &bumped3);
        CloseHandle(h3);
        LoadConfig(false);
        Check(g_cfg.toggleVk == 121 && !g_cfg.developerKeys, "dev mode: a change to the dev ini is picked up");
        DeleteFileW(L"./dev_test.ini");
        g_devDir.clear();
      }
      DeleteFileW(iniPath);
      g_cfg = saved;
      g_partitionBoost = false;
    }

    TerminateThread(t, 0);
    CloseHandle(t);
    timercache::g_orig = nullptr;
  }

  // D3D11 meter on a real device: redundancy and hazard invalidation.
  if (QvGpuGroup("d3d11 meter")) {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev,
                      nullptr, &ctx);
    Check(d3ds::LooksLikeContext(ctx, d3ds::ReferenceImpl()), "context recognised by implementation pointer");
    Check(d3ds::InstallFor(ctx), "d3d meter hooks a context vtable");
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = 16;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* tex = nullptr;
    dev->CreateTexture2D(&td, nullptr, &tex);
    ID3D11ShaderResourceView* srv = nullptr;
    dev->CreateShaderResourceView(tex, nullptr, &srv);
    ID3D11RenderTargetView* rtv = nullptr;
    dev->CreateRenderTargetView(tex, nullptr, &rtv);

    // A complete pipeline for the draw below (without shaders it is not valid, also with no vertices; the driver logged a
    // GPU error, nvlddmkm 153, in this block: 2026-12-14).
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    {
      HMODULE dc = LoadLibraryW(L"d3dcompiler_47.dll");
      auto compile = dc ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dc, "D3DCompile")) : nullptr;
      static const char kSrc[] =
          "float4 vs(uint id : SV_VertexID) : SV_Position { return float4((id << 1) & 2, id & 2, 0, 1); }\n"
          "float4 ps() : SV_Target { return 1; }\n";
      ID3DBlob *vb = nullptr, *pb = nullptr;
      if (compile) compile(kSrc, sizeof(kSrc) - 1, "meter", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vb, nullptr);
      if (compile) compile(kSrc, sizeof(kSrc) - 1, "meter", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &pb, nullptr);
      if (vb) dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs), vb->Release();
      if (pb) dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &ps), pb->Release();
    }

    d3ds::Totals a = d3ds::Snapshot();
    ctx->PSSetShaderResources(0, 1, &srv);  // new
    ctx->PSSetShaderResources(0, 1, &srv);  // redundant
    ctx->OMSetRenderTargets(1, &rtv, nullptr);  // runtime unbinds srv (hazard)
    ctx->PSSetShaderResources(0, 1, &srv);  // must NOT count as redundant
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);  // redundant
    ctx->ClearState();
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);  // after ClearState: not redundant
    const D3D11_VIEWPORT vp{0, 0, 16, 16, 0, 1};
    ctx->RSSetViewports(1, &vp);
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->VSSetShader(vs, nullptr, 0);
    ctx->PSSetShader(ps, nullptr, 0);
    if (vs && ps) ctx->Draw(3, 0);  // no shaders: no draw, and "draw counted" fails
    d3ds::Totals b = d3ds::Snapshot();
    Check(b.calls[d3ds::kPSSRV] - a.calls[d3ds::kPSSRV] == 3 &&
              b.redundant[d3ds::kPSSRV] - a.redundant[d3ds::kPSSRV] == 1,
          "SRV: 1 redundant of 3, hazard unbind respected");
    Check(b.calls[d3ds::kTopo] - a.calls[d3ds::kTopo] == 3 &&
              b.redundant[d3ds::kTopo] - a.redundant[d3ds::kTopo] == 1,
          "topology: ClearState respected");
    Check(b.draws - a.draws == 1, "draw counted");
    d3ds::Uninstall();  // stop the refresher before the context goes away
    ctx->Flush();
    if (const HRESULT lost = dev->GetDeviceRemovedReason(); lost != S_OK) printf("     (d3d11 meter: the device was lost, 0x%08lx)\n", lost);
    if (vs) vs->Release();
    if (ps) ps->Release();
    srv->Release();
    rtv->Release();
    tex->Release();
    ctx->Release();
    dev->Release();
  }

  // Shadow texture skip: pure helpers.
  if (QvGroup("shadow tex pure")) {
    using namespace shadowtex;
    Check(NameRefers("Diffuse", "Diffuse") && NameRefers("Arr", "Arr[1]") && NameRefers("s", "s.tex") &&
              !NameRefers("Diffuse", "DiffuseMap") && !NameRefers("Diffuse", "diffuse") &&
              !NameRefers("NormalMap", "Diffuse") && NameRefers(nullptr, "x"),
          "shadow tex: binding names match variables by base name");
    // DXBC parser against the D3D compiler's own reflection.
    HMODULE dc = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = dc ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dc, "D3DCompile")) : nullptr;
    auto reflect = dc ? reinterpret_cast<decltype(&D3DReflect)>(GetProcAddress(dc, "D3DReflect")) : nullptr;
    if (!compile || !reflect) {
      QvSkip("shadow tex: d3dcompiler_47.dll not available\n");
    } else {
      const char* src =
          "Texture2D Diffuse; Texture2D NormalMap; Texture2D Unused; Texture2D Arr[3]; Texture2D DamageMask;\n"
          "SamplerState S; StructuredBuffer<float4> sbPositions; cbuffer C { float4 k; };\n"
          "float4 ps(float4 p : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
          "  clip(Diffuse.Sample(S, uv).a - 0.5); return Arr[1].Sample(S, uv) * k + DamageMask.Sample(S, uv); }\n"
          "float4 ps_none(float4 p : SV_Position) : SV_Target { return 1; }\n"
          "float4 vs(float4 pos : POSITION) : SV_Position {\n"
          "  return sbPositions[(uint)pos.w] + NormalMap.SampleLevel(S, pos.xy, 0); }\n"
          "struct G { float4 p : SV_Position; };\n"
          "[maxvertexcount(3)] void gs(triangle G i[3], inout TriangleStream<G> o) {\n"
          "  for (int j = 0; j < 3; ++j) o.Append(i[j]); }\n";
      struct Case {
        const char* entry;
        const char* target;
      } cases[] = {{"ps", "ps_5_0"}, {"ps", "ps_5_1"}, {"ps_none", "ps_5_0"}, {"vs", "vs_5_0"},
                   {"vs", "vs_5_1"}, {"gs", "gs_4_0"}};
      bool allMatch = true, truncOk = true, sawUnused = false, sawDiffuse = false;
      for (const Case& c : cases) {
        ID3DBlob* code = nullptr;
        ID3DBlob* err = nullptr;
        if (FAILED(compile(src, strlen(src), "t.hlsl", nullptr, nullptr, c.entry, c.target, 0, 0, &code, &err))) {
          printf("     compile %s %s failed: %s\n", c.entry, c.target,
                 err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
          allMatch = false;
          if (err) err->Release();
          continue;
        }
        const char* names[kMaxBindings];
        const auto* bytes = static_cast<const uint8_t*>(code->GetBufferPointer());
        const size_t size = code->GetBufferSize();
        const int n = ParseDxbcBindings(bytes, size, names, kMaxBindings);
        ID3D11ShaderReflection* r = nullptr;
        bool match = n >= 0 && SUCCEEDED(reflect(bytes, size, __uuidof(ID3D11ShaderReflection),
                                                 reinterpret_cast<void**>(&r)));
        if (match) {
          D3D11_SHADER_DESC sd = {};
          r->GetDesc(&sd);
          match = static_cast<UINT>(n) == sd.BoundResources;
          for (UINT i = 0; match && i < sd.BoundResources; ++i) {
            D3D11_SHADER_INPUT_BIND_DESC bd = {};
            r->GetResourceBindingDesc(i, &bd);
            match = strcmp(bd.Name, names[i]) == 0;
          }
          r->Release();
        }
        std::string list;
        for (int i = 0; i < n; ++i) {
          sawUnused |= strcmp(names[i], "Unused") == 0;
          sawDiffuse |= strcmp(names[i], "Diffuse") == 0;
          list += i ? " " : "";
          list += names[i];
        }
        printf("     %s %s: %d bindings [%s]%s\n", c.entry, c.target, n, list.c_str(),
               match ? "" : "  <-- differs from D3DReflect");
        allMatch &= match;
        // A truncated blob is rejected, never read out of bounds.
        std::vector<uint8_t> copy(bytes, bytes + size);
        for (size_t cut = 0; cut < size; cut += 7) {
          std::vector<uint8_t> t(copy.begin(), copy.begin() + cut);
          if (ParseDxbcBindings(t.data(), t.size(), names, kMaxBindings) >= 0) truncOk = false;
        }
        code->Release();
      }
      Check(allMatch, "shadow tex: RDEF parser lists exactly D3DReflect's bound resources (SM4.0/5.0/5.1)");
      Check(truncOk, "shadow tex: truncated DXBC rejected");
      Check(sawDiffuse && !sawUnused, "shadow tex: unused textures are not listed, used ones are");
      uint8_t junk[64] = {'D', 'X', 'B', 'C'};
      const char* names[4];
      Check(ParseDxbcBindings(junk, sizeof(junk), names, 4) < 0 && ParseDxbcBindings(nullptr, 0, names, 4) < 0,
            "shadow tex: malformed DXBC rejected");
    }
    // Records -> read mask.
    MaskEntry e;
    alignas(16) static uint8_t recs[0x50 * 5];
    const char* recNames[5] = {"Diffuse", "NormalMap", "Arr", nullptr, "Specular"};
    for (int i = 0; i < 5; ++i) *reinterpret_cast<const char**>(recs + i * 0x50 + 0x30) = recNames[i];
    e.recBegin = recs;
    e.recCount = 5;
    e.state = 1;
    const char* bound[] = {"S", "Diffuse", "Arr[1]", "sbPositions"};
    MarkRead(e, bound, 4);
    Check(!Skippable(e, 0) && Skippable(e, 1) && !Skippable(e, 2) && !Skippable(e, 3) && Skippable(e, 4) &&
              !Skippable(e, 5) && !Skippable(e, -1) && !Skippable(e, 1ll << 40),
          "shadow tex: mask keeps read, unnamed and out-of-range parameters");
    e.state = -1;
    Check(!Skippable(e, 1), "shadow tex: a 'keep' entry skips nothing");
    // Cache.
    auto* cache = new MaskCache;
    MaskEntry m;
    m.state = 1;
    m.techA = 7;
    m.techB = 8;
    m.effect = &m;
    uint8_t keys[3];
    bool ok = cache->Insert(&keys[0], m) && cache->Insert(&keys[1], m);
    ok = ok && cache->Find(&keys[0], 7, 8, &m, nullptr, nullptr, nullptr) &&
         !cache->Find(&keys[0], 7, 9, &m, nullptr, nullptr, nullptr) &&     // other technique
         !cache->Find(&keys[0], 7, 8, &keys, nullptr, nullptr, nullptr) &&  // other effect (fingerprint)
         !cache->Find(&keys[2], 7, 8, &m, nullptr, nullptr, nullptr);
    cache->Invalidate(&keys[0]);
    ok = ok && !cache->Find(&keys[0], 7, 8, &m, nullptr, nullptr, nullptr) &&
         cache->Find(&keys[1], 7, 8, &m, nullptr, nullptr, nullptr) && cache->Used() == 1;
    ok = ok && cache->Insert(&keys[0], m) && cache->Find(&keys[0], 7, 8, &m, nullptr, nullptr, nullptr);
    Check(ok, "shadow tex: cache finds by shader + fingerprint, destructor invalidation forgets");
    std::vector<uint8_t> many(MaskCache::kSize + 1);
    size_t stored = 0;
    for (size_t i = 2; i < many.size(); ++i) stored += cache->Insert(&many[i], m) != nullptr;
    Check(stored == MaskCache::kSize - 2 && !cache->Insert(&many[0], m), "shadow tex: full cache refuses inserts");
    delete cache;
  }

  // G-buffer batching build checks, before the next block patches NGModel's image.
  if (QvGroup("gbbtest build")) gbbtest::BuildChecks();

  // Shadow texture skip: the C copy of ModelMaterialMT slot 5 against the real
  // machine code of a supported NGModel.dll (loaded without imports; its IAT
  // entries, globals and the submit are redirected to fakes).
  if (QvGroup("shadow tex ngmodel")) {
    using namespace stx;
    HMODULE ngm = dcsinstall::LoadBinary(L"NGModel.dll");
    HMODULE dxm = dcsinstall::LoadBinary(L"dx11backend.dll");
    if (!dcsinstall::Found()) {
      dcsinstall::Skip("shadow tex");
    } else if (!ngm || !dxm) {
      QvSkip("shadow tex: DCS binaries not found\n");
    } else if (const char* why = VerifyBuild(reinterpret_cast<uint8_t*>(ngm), reinterpret_cast<uint8_t*>(dxm))) {
      Check(false, "shadow tex: installed NGModel/dx11backend passes compatibility checks");
      printf("     %s\n", why);
    } else if (ngb::BuildOf(reinterpret_cast<const uint8_t*>(ngm)) == ngb::kUnknown) {
      QvSkip("shadow tex: execution fixture does not cover this layout\n");
    } else {
      auto* ng = reinterpret_cast<uint8_t*>(ngm);
      const Addrs a = shadowtex::g_at;
      uint8_t savedSubmit[12];
      memcpy(savedSubmit, ng + a.submit, sizeof(savedSubmit));
      uint64_t savedGetTexture, savedValid, savedGlobals;
      memcpy(&savedGetTexture, ng + a.iatGetTexture, sizeof(savedGetTexture));
      memcpy(&savedValid, ng + a.iatValid, sizeof(savedValid));
      memcpy(&savedGlobals, ng + a.globals, sizeof(savedGlobals));
      // Redirect what slot 5 reaches outside itself.
      void* redirect = reinterpret_cast<void*>(&FakeGetTexture);
      WriteCode(ng + a.iatGetTexture, &redirect, 8);
      redirect = reinterpret_cast<void*>(&FakeValid);
      WriteCode(ng + a.iatValid, &redirect, 8);
      redirect = g_globals;
      WriteCode(ng + a.globals, &redirect, 8);
      uint8_t jmp[12] = {0x48, 0xb8};
      const uint64_t target = reinterpret_cast<uint64_t>(&FakeSubmit);
      memcpy(jmp + 2, &target, 8);
      jmp[10] = 0xff;
      jmp[11] = 0xe0;  // mov rax, FakeSubmit; jmp rax
      WriteCode(ng + a.submit, jmp, sizeof(jmp));
      *reinterpret_cast<uint8_t**>(g_globals + 0x80) = g_sbArray;
      for (int i = 0; i < 8; ++i) *reinterpret_cast<uint64_t*>(g_sbArray + 0x20 + i * 0x30) = 0x5b00 + i;
      g_shaderVtbl[26] = reinterpret_cast<void*>(&FakeSetTex);
      g_shaderVtbl[27] = reinterpret_cast<void*>(&FakeSetSb);
      *reinterpret_cast<void**>(g_shader) = g_shaderVtbl;
      *reinterpret_cast<void**>(g_shader + 0xc8) = g_records;
      for (int i = 0; i < 16; ++i) *reinterpret_cast<int32_t*>(g_records + i * 0x50 + 0xc) = (i == 9) ? 0x20 : 7;
      g_texVtbl[23] = reinterpret_cast<void*>(&FakeTex23);
      g_texVtbl[18] = reinterpret_cast<void*>(&FakeTex18);
      *reinterpret_cast<int32_t*>(g_desc + 0x20) = 28;
      // The hook's globals, pointing at the loaded image and the fakes.
      shadowtex::g_ng = ng;
      shadowtex::g_submit = reinterpret_cast<SubmitFn>(ng + a.submit);
      shadowtex::g_getDesc = &FakeGetDesc;
      shadowtex::g_compat = &FakeCompat;
      shadowtex::g_getSrv = &FakeGetSrv;
      shadowtex::g_texVtblPtr = g_texVtbl;
      shadowtex::g_innerFile = g_innerVtbl;
      shadowtex::g_innerArray = g_innerVtbl;
      shadowtex::g_innerDummy = g_innerVtbl;
      auto original = reinterpret_cast<Slot5Fn>(ng + a.slot5);

      const int64_t handles[12] = {0, 1, -1, 2, 3, 4, 5, 6, 7, -1, 9, 10};
      struct Variant {
        int count, props8, transp, base;
        bool v15, v18;
      } variants[] = {{12, 0, 0, 0, true, false}, {12, 0, 1, 2, false, true}, {12, 1, 0, 1, false, false},
                      {12, 0, 0, 0, false, false}, {0, 1, 1, 0, true, true},  {7, 2, 1, 3, true, true},
                      {12, 0, 1, 4, true, false}};
      auto* sc = new Scene;
      bool same = true, skipOk = true, noMaskOk = true;
      int skippedTotal = 0, replayed = 0, nullTex = 0;
      for (const Variant& v : variants) {
        for (bool& f : g_validFlag) f = false;
        g_validFlag[0xf] = v.v15;
        g_validFlag[0x12] = v.v18;
        Build(*sc, v.count, handles, v.props8, v.transp, v.base);
        g_trace.clear();
        const uint64_t r1 = original(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), reinterpret_cast<void*>(0xa4));
        const uint32_t cb1 = *reinterpret_cast<uint32_t*>(sc->mat + 0x18c);
        const std::vector<Call> ref = g_trace;
        // Every parameter read: identical calls, result and CB field.
        MaskEntry all;
        all.state = 1;
        all.recCount = 16;
        all.read[0] = ~0ull;
        Counters cnt;
        Build(*sc, v.count, handles, v.props8, v.transp, v.base);
        g_trace.clear();
        const uint64_t r2 = Draw(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), g_shader, all, cnt);
        same &= r1 == r2 && cb1 == *reinterpret_cast<uint32_t*>(sc->mat + 0x18c) && cb1 == 0xabcd && g_trace == ref;
        // No mask (pending / keep): the copy with every set kept, counted as keptNoMask.
        {
          static const MaskEntry keepAll;
          Counters cnt0;
          Build(*sc, v.count, handles, v.props8, v.transp, v.base);
          g_trace.clear();
          const uint64_t r0 = Draw(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), g_shader, keepAll, cnt0, true);
          uint64_t sets = 0;
          for (const Call& c : ref) sets += c.kind == 2;
          noMaskOk &= r0 == r1 && g_trace == ref && cnt0.keptNoMask == sets && cnt0.kept == 0 && cnt0.skipped == 0;
        }
        // Parameters 1, 3, 4, 6, 9 not read: their sets become the streaming
        // request, plus the slot-26 replay (without SetResource) where a
        // mip-set swap is due (texture 4 with aux -1) or the inner class is
        // unknown (texture 6).
        MaskEntry part = all;
        part.read[0] = ~((1ull << 1) | (1ull << 3) | (1ull << 4) | (1ull << 6) | (1ull << 9));
        std::vector<Call> expect;
        for (const Call& c : ref) {
          const int64_t h = static_cast<int64_t>(c.a ^ U(g_shader));
          if (c.kind != 2 || !Skippable(part, h)) {
            expect.push_back(c);
            continue;
          }
          if (!c.b) continue;  // NULL texture: slot 26 does nothing
          expect.push_back({4, c.b, c.d, 0, 0});
          const int t = static_cast<int>((reinterpret_cast<uint8_t*>(c.b) - &sc->tex[0][0]) / 0x700);
          const bool replay = t == 6 || (t == 4 && c.c == ~0ull);
          if (!replay) continue;
          const uint32_t type = h == 9 ? 0x20 : 7;
          expect.push_back({6, c.b, 0, 0, 0});
          expect.push_back({7, type, 28, 0, 0});
          expect.push_back({5, c.b, 0, 0, 0});
          if (t != 6)
            expect.push_back({8, c.b, c.c, c.d, 0});
          else if (type == 0x20)
            expect.push_back({8, c.b, c.c, 0, 0});
        }
        Build(*sc, v.count, handles, v.props8, v.transp, v.base);
        g_trace.clear();
        Counters cnt2;
        const uint64_t r3 = Draw(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), g_shader, part, cnt2);
        skipOk &= r3 == r1 && g_trace == expect;
        skippedTotal += static_cast<int>(cnt2.skipped + cnt2.skippedReplayed + cnt2.nullTex);
        replayed += static_cast<int>(cnt2.skippedReplayed);
        nullTex += static_cast<int>(cnt2.nullTex);
      }
      // Shadow batching's leaders without the [item+0xd4] swap (shadow_batch.h
      // g_psoDirect): DrawPso makes exactly the calls slot 5 makes with
      // [item+0xd4] == the group base, for every routing of slot 5, and leaves
      // [item+0xd4] alone.
      {
        void* fakeSlot = reinterpret_cast<void*>(original);
        void** const slot0 = shadowtex::g_slot;
        const Slot5Fn orig0 = shadowtex::g_orig;
        const int state0 = shadowtex::g_state.load();
        const bool on0 = shadowtex::g_on.load();
        void* const shVt0 = shadowtex::g_shaderVtblPtr;
        MaskCache* const cache0 = shadowtex::g_cache;
        const shadowcount::Fn next0 = shadowcount::g_modelNext.load();
        shadowtex::g_slot = &fakeSlot;
        shadowtex::g_orig = original;
        shadowtex::g_state = 1;
        shadowtex::g_shaderVtblPtr = g_shaderVtbl;
        shadowtex::g_cache = new MaskCache;
        MaskEntry part;
        part.state = 1;
        part.recCount = 16;
        part.read[0] = ~((1ull << 1) | (1ull << 3) | (1ull << 4) | (1ull << 6) | (1ull << 9));
        part.effect = *reinterpret_cast<void**>(g_shader + 0x50);
        part.recBegin = *reinterpret_cast<void**>(g_shader + 0xc8);
        part.recEnd = *reinterpret_cast<void**>(g_shader + 0xd0);
        part.techBegin = *reinterpret_cast<void**>(g_shader + 0xb0);
        part.techA = 7;
        part.techB = 8;
        shadowtex::g_cache->Insert(g_shader, part);
        bool modes = Slot5Mode() == kPsoCopy;
        fakeSlot = reinterpret_cast<void*>(&Hook);
        modes &= Slot5Mode() == kPsoHook;
        fakeSlot = reinterpret_cast<void*>(&shadowcount::HookModel);
        shadowcount::g_modelNext = nullptr;
        modes &= Slot5Mode() == kPsoCopy;
        shadowcount::g_modelNext = &Hook;
        modes &= Slot5Mode() == kPsoHook;
        fakeSlot = reinterpret_cast<void*>(&FakeSubmit);
        modes &= Slot5Mode() == kPsoNone;
        shadowtex::g_state = 0;
        fakeSlot = reinterpret_cast<void*>(&Hook);
        modes &= Slot5Mode() == kPsoNone;
        shadowtex::g_state = 1;
        Check(modes, "shadow tex: Slot5Mode follows what slot 5 holds (DCS's, the hook, the counter's chain, foreign)");
        bool psoOk = true;
        constexpr uint32_t kBase = 0x5150;
        for (const Variant& v : variants) {
          for (bool& fl : g_validFlag) fl = false;
          g_validFlag[0xf] = v.v15;
          g_validFlag[0x12] = v.v18;
          // DCS's slot 5 with the base in [item+0xd4] (the old swap).
          Build(*sc, v.count, handles, v.props8, v.transp, v.base);
          *reinterpret_cast<uint32_t*>(sc->item + 0xd4) = kBase;
          g_trace.clear();
          const uint64_t r1 = original(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), reinterpret_cast<void*>(0xa4));
          const std::vector<Call> ref = g_trace;
          auto same = [&](uint64_t r, const std::vector<Call>& want, uint64_t rw) {
            return r == rw && g_trace == want && *reinterpret_cast<uint32_t*>(sc->mat + 0x18c) == kBase &&
                   *reinterpret_cast<uint32_t*>(sc->item + 0xd4) == 0xabcd;
          };
          // Slot 5 is DCS's (copy mode), or the hook with the skip off.
          shadowtex::g_on = false;
          for (int mode : {kPsoCopy, kPsoHook}) {
            Build(*sc, v.count, handles, v.props8, v.transp, v.base);
            g_trace.clear();
            const uint64_t r = DrawPso(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), kBase, mode);
            psoOk &= same(r, ref, r1);
          }
          // The hook with the skip on: what the hook makes with the base in [item+0xd4].
          shadowtex::g_on = true;
          Build(*sc, v.count, handles, v.props8, v.transp, v.base);
          *reinterpret_cast<uint32_t*>(sc->item + 0xd4) = kBase;
          g_trace.clear();
          const uint64_t r4 = Hook(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), nullptr);
          const std::vector<Call> ref4 = g_trace;
          Build(*sc, v.count, handles, v.props8, v.transp, v.base);
          g_trace.clear();
          const uint64_t r5 = DrawPso(sc->mat, sc->item, reinterpret_cast<void*>(0xa3), kBase, kPsoHook);
          psoOk &= same(r5, ref4, r4);
        }
        delete shadowtex::g_cache;
        shadowtex::g_cache = cache0;
        shadowtex::g_slot = slot0;
        shadowtex::g_orig = orig0;
        shadowtex::g_state = state0;
        shadowtex::g_on = on0;
        shadowtex::g_shaderVtblPtr = shVt0;
        shadowcount::g_modelNext = next0;
        Check(psoOk, "shadow tex: DrawPso = slot 5 with [item+0xd4] == the group base, [item+0xd4] untouched (copy, "
                     "hook with the skip off and on, 7 variants)");
      }
      delete sc;
      WriteCode(ng + a.submit, savedSubmit, sizeof(savedSubmit));
      WriteCode(ng + a.globals, &savedGlobals, sizeof(savedGlobals));
      WriteCode(ng + a.iatValid, &savedValid, sizeof(savedValid));
      WriteCode(ng + a.iatGetTexture, &savedGetTexture, sizeof(savedGetTexture));
      Check(same, "shadow tex: C copy of slot 5 makes exactly the original's calls (7 variants)");
      Check(noMaskOk, "shadow tex: casters without a mask run the copy with every set kept and counted");
      Check(skipOk && skippedTotal > 0 && replayed > 0,
            "shadow tex: skipped sets keep the streaming request; swaps and unknown textures replay slot 26 "
            "without SetResource");
      printf("     %d texture sets skipped across the variants, %d replayed, %d without texture\n", skippedTotal,
             replayed, nullTex);
    }
  }

  // Shadow instancing stage 1 (shadow_inst.h): FX11 parser, compile pipeline,
  // source edits, runtime path, install/unload. Five groups (the longest of the suite): sections 1-2, 3 (the model
  // sources' compiles, then a hardware device that only creates the resulting shaders), the disk cache and its prewarm
  // (no device), 4-7 (hardware devices).
  if (QvGroup("sitest 1")) sitest::Run(1);
  if (QvSourcesGroup("sitest model")) {
    subvar::NoWrap noWrap;  // its device has no use for the submission thread: no context call
    sitest::Run(4);
  }
  if (QvGroup("sitest cache")) sitest::Run(3);
  if (QvGroup("sitest prewarm")) sitest::Run(5);
  if (QvGpuGroup("sitest 2")) sitest::Run(2);
  // Shadow texture skip masks from shadow_inst's (a) compiles.
  if (QvGroup("sttest")) sttest::Run();
  // G-buffer instancing stage 1 (R13): model_vs variants, checks 1-4, gate.
  if (QvSourcesGroup("gbtest sources")) {
    subvar::NoWrap noWrap;  // as "sitest model"
    gbtest::Run(2);
  }
  if (QvGpuGroup("gbtest")) gbtest::Run(1);
  if (QvGroup("sbtest")) sbtest::Run();
  if (QvTimingGroup("sptest")) sptest::Run();
  if (QvGroup("putest")) putest::Run();
  if (QvGroup("dutest")) dutest::Run();
  if (QvGroup("gbbtest")) gbbtest::Run();
  // Split-path redundant-state filter (R15 F5) on a real device through fake dx11backend sites.
  if (QvGpuGroup("sftest")) sftest::Run();
  // R146: the split filter and table writes under a device proxy (ReShade, GitHub dcs-control#8).
  if (QvGpuGroup("r146test")) r146test::Run();
  // GitHub dcs-control#61: the DLSS masks refused under a D3D wrapper, the hook cycle guard, CreateFeature's flags.
  if (QvGpuGroup("r61test")) r61test::Run();
  // The context table guard: ChainFast / ShaderFast / the hot-air watch / fixation depth with SplitFilter off (WARP).
  if (QvGroup("ctxguardtest")) {
    ctxguardtest::Run();
    ctxguardtest::ForeignRearmTests();  // F1: no re-arm over another program's hook
    ctxguardtest::ForeignHookerTests();  // #62: a program that keeps hooking the same slot (WARP)
    ctxguardtest::InPassForeignTests();  // #62: the same over the hooks that go in for a pass
  }
  // Deferred-context recording infrastructure (R15 A1): bit-exact cascade, state restore, pool.
  if (QvGpuGroup("drtest")) {
    drtest::Run();
    drtest::RunEmulated();  // [Model] RecordersEmulatedLists: the CB ring on WARP's emulated command lists
  }
  // Shadow recorder (R17 S1-S3): mesh fields, tables, reflection, probe checks, jobs, device record vs stock.
  if (QvGpuGroup("srtest")) srtest::Run();
  // GPU pass timing: analysis on synthetic ticks, then ring readback and op counts on a real device.
  if (QvTimingGroup("gpttest")) gpttest::Run();
  // W1 water skip: the gate, recorded live frames through it, the predicated block on a device with fake passes.
  if (QvGpuGroup("w1test")) w1test::Run();
  // F9 water sample merge: containment geometry, merge decisions, version guard, logic wait, log lines.
  if (QvGroup("wmtest")) wmtest::Run();
  // G-buffer recorder S0 counters (R18): segments, gates, item walk, guard masks, setup probe and Execute(TRUE).
  if (QvGpuGroup("grctest")) grctest::Run();
  // G-buffer recorder (R18 S1-S3): texture table, keys, jobs, restores, device segments vs stock.
  if (QvGroup("grtex")) grtest::RunTexUpkeep();  // both recorders' texture table upkeep (no device)
  if (QvGpuGroup("grtest")) {
    grtest::Run();
    gbcktest::Run();  // cockpit and execution identity (R24)
  }
  // Synthetic pose (sweep with hold/taxi) and the view profile (bounds, spikes, aggregation, GPU light mode).
  if (QvTimingGroup("vptest")) vptest::Run();
  // Frame-start bubble attribution and runnable threads (R22 E1, E3): classes, segments, snapshots, gate, live probes.
  if (QvTimingGroup("fsttest")) fsttest::Run();
  // DCS 2.9.33: a PE stamp alone gives no layout; the installed NGModel / GraphicsCore / Visualizer resolve by content.
  if (QvGroup("d2933test")) d2933test::Run();
  if (QvGroup("rstest")) rstest::Run();  // update-robust wave 0
  if (QvGroup("rs1test")) rs1test::Run();  // update-robust S1: NGModel by content
  if (QvGroup("rs2test")) rs2test::Run();  // update-robust S2 (Visualizer)
  if (QvGroup("s3test")) s3test::Run();  // update-robust S3: GraphicsCore mutation tests
  if (QvGroup("rs45test")) rs45test::Run();  // update-robust wave 1 S4/S5 (Scene + dx11backend levers by content)
  if (QvGroup("rw1btest")) rw1btest::Run();  // update-robust wave 1 remainder (integration round)
  if (QvGroup("rw2test")) rw2test::Run();  // update-robust wave 2 (the levers left on reloc.h)
  if (QvGroup("rwmtest")) rwmtest::Run();  // robust/water-merge (F9 water merge, logic wait)
  if (QvGroup("rs6test")) rs6test::Run();  // update-robust S6 (scene layout, overlay camera sites)
  if (QvGroup("rs7test")) rs7test::Run();  // update-robust S7 (task timing, join tail, direct upload, FX Apply, forward, terrain, motion)
  if (QvGroup("rreport")) rreport::Run();  // the refusal line names every refusing dependency; the offline resolve report
  // VRAM census: format sizes, pinned-view rules, summary, device create hooks and refcounts.
  if (QvGpuGroup("vctest")) vctest::Run();
  // Pass flush: Flush decisions per mask bit, paired A/B statistics, Flush through the execute hook on a device.
  if (QvGpuGroup("pftest")) pftest::Run();
  // Forward recorder S0 counters (R21): pass kinds, FX pass index, rule flags, segments, gates, item walk.
  if (QvGroup("frctest")) frctest::Run();
  // A5 forward split ([Suite] ForwardSplit): categories, views, window difference, line, fake items.
  if (QvGroup("fstest")) fstest::Run();
  // setShaderResources identical-tail trim (R15 F2): fake caches vs the 0x1ac20 transcription, real device via fake sites.
#if DCSQV_DEV_SRVTRIM
  if (QvGpuGroup("strtest")) strtest::Run();
#endif
  // FX pass Apply repeat counter and lean Apply (A3): refusal reasons, compares, real dx11backend Apply vs lean.
  if (QvGroup("fxstest")) fxstest::Run();
  // Late draw runs: DCS's Apply vs the short one, WARP images.
  if (QvGpuGroup("cubetest")) cubetest::Run();
  if (QvGpuGroup("lrtest")) lrtest::Run();
  // DcsQvCull_Status word (status_word.h): bit layout, feature counting, loader/payload handover.
  if (QvGroup("swtest")) swtest::Run();
  // Terrain prefetch fix: modes, window, spin guard, unload/reload safety, old dxgi2 fix take-over, log line.
  if (QvTimingGroup("pfxtest")) pfxtest::Run();
  if (QvGroup("plodtest")) plodtest::Run();
  // Robustness round (2026-10-11): payload stop ordering, UTF-8 log lines, recorder start race, ...
  if (QvGroup("rbtest")) rbtest::Run();
  if (QvTimingGroup("lstest")) lstest::Run();
  // R30: frame sampler, CPU/GPU-bound detector, governor hysteresis and stages, pause/resume, status bits, log lines.
  if (QvGroup("govtest")) govtest::Run();
  // Field report 0.5.5: DCS exit race (loader freed under the payload), mission restart during a recorder job.
  if (QvGroup("extest")) extest::Run();
  if (QvGroup("writerstest")) writerstest::Run();
  // Depth boost: fixation depth (layout, seq guard, projection, window, summary, WARP pipeline, state restore).
  if (QvGroup("fdtest")) fdtest::Run();
  // Scene-cut reset for the bundled Quad Views (detector sequences, export seam).
  if (QvGroup("sctest")) sctest::Run();
  // Far depth engine export (contract layout, CPU gProj capture, WARP copy/push, gating, ring, release, hot reload).
  if (QvGroup("fartest")) fartest::Run();
  if (QvGpuGroup("dttest")) dttest::Run();  // f7 item H
  // 0.7 three views: the fill inside the engine (WARP).
  if (QvGroup("tvtest")) tvtest::Run();
  // R65 cockpit mask export (contract, layout, WARP max filter vs CPU, sample points, xrEndFrame commit, reader fence).
  if (QvGroup("mask65test")) mask65test::Run();
  // Cockpit at the true eye distance (R31 option 3: patch math, matcher, upload filter, WARP pipeline, stencil split, off path).
  if (QvTimingGroup("cktest clock")) {
    subvar::NoWrap noWrap;  // submit variant: direct, as eotest below (d3d11's own table and its switch are checked)
    cktest::Run(cktest::kClock);
  }
  if (QvGroup("cktest")) {
    subvar::NoWrap noWrap;
    cktest::Run(cktest::kFunctional);
  }
  if (QvGroup("cktest::r128t")) cktest::r128t::Run(false);  // R128: cockpit ipd's dormant mode (exactness against the full work, first boosted frame)
  // [General] PerceptionOnly: no engine module, the perception features, status 0, keys inert, dual camera status.
  if (QvGroup("potest")) potest::Run();
  // R33 far shadow cascade cache: census-matrix math, refresh/reuse decisions, caster lists, WARP replica of the pass.
  if (QvGroup("cctest")) cctest::Run();
  // R34 shorter culling chains: variants vs CPU transcription and stock stand-ins, hook path, live check, shutdown.
  if (QvGpuGroup("cftest")) cftest::Run();
  // Audit A2/B4: the focus-chain census's compare logic (focus list = filtered periphery list).
  if (QvGroup("cdtest")) cdtest::Run();
  // R36 wider grids for single-SM kernels: variants vs stock stand-ins, identification by output, Dispatch hook.
  if (QvGpuGroup("shfasttest")) shfasttest::Run();
  // Faster object culling: addsubobjects live grid (pure parts, WARP exactness, identification, hook path, verify latch).
  if (QvGroup("asubtest")) asubtest::Run();
  // R37 [Night]: opt-in night darkening through DCS's tone mapper (pure parts, hook on a fake module, build checks).
  if (QvGroup("nttest")) nttest::Run();
  // R40 [Color]: opt-in post-tonemap grading, pure parts (all keys default 0 = identity).
  if (QvGroup("cgtest")) cgtest::Run();
  // R42 [Color] Mode (Fix / Enhanced): parameters, CPU reference, the pixel shader swap on WARP (default off).
  if (QvTimingGroup("cmtest clock")) cmtest::Run(cmtest::kClock);
  if (QvGroup("cmtest")) {
    cmtest::Run(cmtest::kFunctional);
    r111test::Run();  // R111: PanelGamut (after the R42 tests: same WARP rig helpers)
  }
  if (QvGroup("r122test")) r122test::Run();  // R122: per-view DLSS preset ([DLSS] keys; fake NGX core and NvAPI, no driver call)
#if DCSQV_DEV_RESEARCH
  if (QvGroup("r123test")) r123test::Run();  // R123: focus twin ([Model] FocusTwin; census TerrainContexts, WARP pipeline byte-exact vs stock)
#endif
  if (QvTimingGroup("r126test")) r126test::Run();  // R126: lossless overhead speed-ups (cost scopes on the TSC, MatchWorld)
  if (QvTimingGroup("ohtest")) ohtest::Run();  // overhead audit 2026-12-08: [Log] CostTiming gates (default off)
  if (QvGroup("r130test")) r130test::Run();  // R130: DLSS feature lifetime instrumentation ([DLSS] Instrument; fake NGX core, read-only)
  if (QvGroup("r132test")) r132test::Run();  // R132: opt-in release of idle DLSS sets ([DLSS] ReleaseIdleSets; fake NGX core)
  if (QvGroup("dlsspartstest")) dlsspartstest::Run();  // the DLSS parts on their own ([DLSS] EdgeRepair vs the injection; pure, no GPU)
  // The repair's 100 ms history and mask ages off for the two WARP groups: on a loaded PC two frames are further apart and a
  // frame lost its repair (2026-12-14: 6 of 7 blends, with builds and an ETW export running). dlssval sets its own.
  dlssv::life::drep::g_testHistoryGap = INT64_MAX;
  if (QvGroup("dlssbench")) dlssbench::Run();  // the DLSS repair / injection shaders on WARP (synthetic frames through drep::After / Before)
  if (QvGroup("drqtest")) drqtest::Run();  // the DLSS repair's quality fixes on a CPU reference of its age pass and weight (+ the shaders compile)
  if (QvGroup("dlsscosttest")) dlsscosttest::Run();   // the DLSS repair's cost round (tiles, in-place read, R16F depth, shaders on WARP)
  if (QvGroup("dlsslifetest")) dlsslifetest::Run();   // the DLSS repair's idle release (B1) and DLSS 5 colour transfer (A2, WARP)
  dlssv::life::drep::g_testHistoryGap = 0;
  if (QvGroup("dlssval")) dlssval::Run();        // the DLSS improvements offline: off path = 0.7.3, mask replays through the draw hooks, lifecycle (fake NGX)
  if (QvGroup("rtlean")) rtlean::Run();         // render-thread efficiency round: each [D3D] RtLeanOff lever equals the old code
  if (QvGroup("srt2test")) srt2test::Run();       // small RT 2: RtLeanOff 512 / 1024 / 2048 / 4096 each equal the old code
  if (QvGroup("pleantest")) pleantest::Run(), hleantest::Run();     // [D3D] PayloadLean: each part equals the old code; no thread inside a hook is missed
  if (QvTimingGroup("phygtest")) phygtest::Run();       // payload hygiene: RtLeanOff 16384 / 32768 and the off-thread levers each equal the old code
  if (QvGroup("treestest")) treestest::Run();      // N4: distant trees by what limits (pure rule on synthetic seconds, perf_mon wiring)
  if (QvGroup("ipdsparsetest")) ipdsparsetest::Run();  // extended IPD dormancy (CockpitIpdLearnSparse) and the R2 / sparse keys' defaults
  if (QvTimingGroup("fabtest")) fabtest::Run();        // [Bench] FrameAb: frame-block A/B (scheduler, statistics, render-thread entry, worker run)
  // [Diag] field instruments (G3 black box, G8b frame marks, B1 terrain items, G6 terrain phases)
  if (QvGroup("diagtest")) {
    subvar::NoWrap noWrap;  // submit variant: direct, as eotest below (d3d11's own table and its switch are checked)
    diagtest::Run();
  }
  if (QvGroup("scopetest")) {
    subvar::NoWrap noWrap;  // as diagtest
    scopetest::Run();  // [Diag] TerrainItemsScope
  }
  if (QvGroup("verttest")) verttest::Run();  // [Diag] VertItems
  if (QvGroup("towntest")) towntest::Run();  // [OwnCensus]: the own terrain renderer census
  if (QvGroup("tslotstest")) tslotstest::Run();  // [D3D] TerrainPrefetch: what it reads, one hook with several readers
  if (QvGroup("cculltest")) {
    subvar::NoWrap noWrap;  // as diagtest: d3d11's own table is checked
    cculltest::Run();       // [D3D] ComputeCull: the compute cull's observer
    ccoretest::Run();       // ... its lever's GPU core
    clevertest::Run();      // ... and the lever as it runs in DCS
  }
  if (QvGroup("spsttest")) {
    subvar::NoWrap noWrap;
    spsttest::Run();        // [D3D] StereoTerrain: timing only
  }
  if (QvGroup("cbsharetest")) cbsharetest::Run();  // [Suite] CbShareCount: repeats in a frame, the upload timer, lines
  if (QvGroup("tculltest")) tculltest::Run();   // [D3D] TreeCull: the distant trees' compute cull, the observer
  if (QvGroup("tculltest lever")) tculltest::RunLever();   // ... the lever
  if (QvGroup("tculltest small")) tculltest::Small();   // ... and its small batches (packed draws of the distant trees)
  if (QvGroup("alltest")) {
    subvar::NoWrap noWrap;  // as cculltest
    alltest::Run();         // every lever of a new 0.8 user at once: random scenes, random events, against DCS's plain drawing
  }
  if (QvGroup("fbtest")) fbtest::Run();         // [Log] FrameBudget: buckets on synthetic TSC, residual, line v=1, guard, wiring
  if (QvGroup("contracttest")) contracttest::Run();   // [Contract] frame contract (views, passes, content time, events, self-checks, block)
  if (QvGroup("dlssperf")) dlssperf::Run();       // the DLSS repair's tone pass skips only tiles no blend reads (shipped vs every tile, WARP, bit for bit)
  if (QvGroup("r133test")) r133test::Run();  // R133: the recorder's motion vectors (exec-time freshness on WARP, the verify's bracket, dump)
#if DCSQV_DEV_RESEARCH
  if (QvGroup("vrstest")) vrstest::Run();   // R139: the measure-only VRS probe ([Suite] VrsProbe; pure parts, WARP with a fake NvAPI)
#endif
  if (QvGroup("peptest")) peptest::Run();   // per-eye pass stage 0: exact focus rows, the vertex-shader clone against stock on WARP, the census
#if DCSQV_DEV_RESEARCH
  if (QvGroup("pepltest")) pepltest::Run();  // per-eye pass stage 2: the live captures' pure parts (views from TerrainContexts, C2 / C4 / C5 / C7 verdicts)
#endif
  if (QvGroup("shelvedtest")) shelvedtest::Run();  // the shelved research code: stand-ins in the shipped build (build_flags.h)
  if (QvGroup("vfxtest")) vfxtest::Run();
  // R39 [Threads]: worker placement off DCS's exclusive render core (all keys default 0), census queries.
  if (QvGroup("tptest")) tptest::Run();
  // R52: per-frame timeline / pose probe / event log (measure only, keys default 0), placement re-check cadence.
  if (QvGroup("ftltest")) ftltest::Run();
  // R59 bug-fix sweep 2.
  if (QvGroup("r59stop")) r59stop::Run();
  if (QvGroup("r59map")) r59map::Run();
  if (QvTimingGroup("r59pre")) r59pre::Run();
  if (QvGroup("r59helmet")) r59helmet::Run();
  if (QvGroup("r59tls")) r59tls::Run();
  if (QvGroup("r59xr")) r59xr::Run();
  if (QvGroup("r59pflog")) r59pflog::Run();
  if (QvGroup("r62dev")) r62dev::Run();  // R62 contract bug-fix sweep (native side)
  if (QvGroup("r62log")) r62log::Run();
  if (QvGroup("r62gbl")) r62gbl::Run();
  if (QvGroup("r62fx")) r62fx::Run();
  if (QvGroup("r62nt")) r62nt::Run();
  if (QvGroup("r63scene")) r63scene::Run();  // R63 joint bug-fix sweep 2 (native side)
  if (QvGroup("r63sr")) r63sr::Run();
  if (QvGroup("r63tick")) r63tick::Run();
  if (QvGroup("r63big")) r63big::Run();
  if (QvGroup("r63lua")) r63lua::Run();
  if (QvGroup("r63env")) r63env::Run();
  if (QvGroup("r77")) r77::Run();  // R77 uncovered-bugfix round (native side)
  if (QvGroup("r79")) r79::Run();  // R79 suffix rule: a suffixed run opens every block under the suffixed names
  if (QvGroup("agltest")) agltest::Run();  // Depth boost's low-altitude gate: [Perception] AltitudeExport
  if (QvGroup("r83")) r83::Run();  // R83 (R82 D1): miss accounting decides "due" from the state the swap goes by
  if (QvTimingGroup("r90")) r90::Run();  // R90: lossless hitch fixes
  if (QvTimingGroup("r93")) r93::Run();  // R93: async log start burst and render-thread no-I/O; FrameTimeline with the cockpit mask export
  if (QvGroup("r10xr")) r10xr::Run();  // r10: submission-thread OpenXR wrapper and our OpenXR hooks in both install orders (flight 20261210-0810 kill)
  if (QvGroup("regress07test")) regress07test::Run();  // regress-07: recorder lines without frames, gbuffer inst selection check names
  if (QvGroup("r94")) r94::Run();  // R94: SymbologyTrace (dev live HUD trace)
  if (QvGroup("r95test")) r95test::Run();  // R95: the symbology emission export (last: it installs and stops the cockpit mask export itself)
  if (QvTimingGroup("r97test clock")) r97test::Run(r97test::kClock);
  if (QvGroup("r97test")) r97test::Run(r97test::kFunctional);  // R97: its fixes after the first live run
  if (QvTimingGroup("r99test")) r99test::Run();  // R99: the pose hook by displayTime; the symbology replay stage's cost
  if (QvGroup("r101test")) r101test::Run();  // R101: the learnt HUD field recovers after a bank
  if (QvGroup("r64test")) r64test::Run();  // GitHub #64: the helmet's symbology alone for frame generation (cut windows)
  if (QvGroup("r144test")) r144test::Run();  // R144: after the allocator test (it reads the global allocate counters)
  if (QvGroup("mktest")) mktest::Run();  // the measurement kit's pure parts (perf audit 2026-11-10)
  if (QvGroup("bsgate")) bsgate::Run();  // blind-spot audit B3: bench / census gating
  if (QvGroup("pctest")) pctest::Run();  // audit B6 periphery instance census
  if (QvGroup("gatest")) gatest::Run();  // GPU map (G1): between-pass gap attribution analysis
  if (QvGpuGroup("pidenttest")) pidenttest::Run();  // audit 2026-12-14: pass identities, reports after the pass objects are freed or reused, timestamps mode
  if (QvGroup("zerotiles")) zerotilestest::Run();  // GPU map: tiles never used, Far depth's second copy (WARP)
  if (QvGroup("clipwatch")) clipwatchtest::Run();  // E1: the watch from creation on, against the tile scan (WARP)
  if (QvGroup("cliptiles")) cliptilestest::Run();  // E1: tiled ground array against a plain one, byte for byte (WARP)
  if (QvGroup("gaptest")) gaptest::Run();  // GPU map (G1): draw classes, ablation schedule, block rows, W2 (WARP)
  // 0.7 early shaders: SSAO patch, identity by output, swap, census parts
  if (QvGroup("estest")) {
    subvar::NoWrap noWrap;  // submit variant: direct, as eotest below (d3d11's own table and its switch are checked)
    estest::Run();
  }
  if (QvGroup("startest")) {  // [Color] StarSize: the stars by angle (WARP, the draw through the arm)
    subvar::NoWrap noWrap;
    startest::Run();
  }
  if (QvGroup("vbsptest")) vbsptest::Run();  // billboard VB spread (pure parts, the WARP draw path through the arm)
  if (QvGroup("vbpintest")) {
    subvar::NoWrap noWrap;  // VbPin works only on d3d11's own context (pdev::CheckContextSeh): with the submission thread it does nothing
    vbpintest::Run();  // billboard VB pinned at creation (pure parts, allocator model, WARP table path)
  }
  if (QvGroup("vbpinhw")) vbpinhw::Run();    // ... the GPU criterion (QV_VBPIN_HW=1; else one line)
  if (QvGroup("eskiptest")) eskiptest::Run();  // empty terrain buckets: region proof and skip gate
  if (QvGroup("eskiplivetest")) eskiplivetest::Run();  // [RtMeasure] EmptySkip glue (fake manager, learning, arming, verify latches, DCS build check)
  // [RtMeasure] EmptySkip2 (REVIEW-3 §4: one check group per weakness; WARP watch and read-back)
  if (QvTimingGroup("eskip2test")) {
    subvar::NoWrap noWrap;  // submit variant: direct, as eotest below (d3d11's own table and its switch are checked)
    eskip2test::Run();
  }
  if (QvGroup("sx2test")) sx2test::Run();  // small exact 2: pass records and the tone-map check cache against the paths they replace
  if (QvGroup("bbpktest")) bbpktest::Run();  // billboard packing (pure parts and the patch, packed draw = stock on WARP, the safety latches, rescan)
  if (QvGroup("bbflattest")) bbflattest::Run();  // k16flat: packing in the flat shadow pass with DCS's own flat VS / PS (this PC's cache; else SKIP)
  if (QvGroup("eotest")) {
    // In the submit variant its device runs direct, as it did in the unsplit suite (another test still held a device):
    // d3d11's table switch, which the toggle checks need, does not happen in the private table.
    subvar::NoWrap noWrap;
    eotest::Run();
  }  // empty indirect draws, L2 step 1 (the proof on DCS's Parse kernels on WARP, the read-only live path)
  if (QvGroup("vfixtest")) {
    subvar::NoWrap noWrap;  // submit variant: direct, as estest
    vfixtest::Run();
  }
  if (QvGroup("shcattest")) shcattest::Run(false);  // f7 [Diag] ShaderCatalog pure parts (the hook path: QV_SHCAT_ONLY=1)
  if (QvGroup("rtmtest")) rtmtest::Run();  // rt-audit 2026-12-05 measurement round ([RtMeasure]: off = stock; counts on WARP, the fake parse, DCS's own walk)
  if (QvGroup("tcentest")) tcentest::Run();  // [TerrainCensus]: the terrain binder census
  if (QvGroup("trectest")) trectest::Run();  // [TerrainRec]: the archived terrain shadow recorder
  if (QvGroup("trecq23")) trecq23::Run();  // ... its two trims (Q23)
  if (QvGroup("tholdtest")) tholdtest::Run();  // [TerrainHold] On: the census of terrain item copies
  if (QvGroup("eiskiptest")) eiskiptest::Run();  // [RtMeasure] EmptyItemsSkip
  if (QvGroup("invtest")) invtest::Run();  // engine parts: all off and the kill switch = stock, the app's ini read back, defaults (last: it reloads the config)

  // Suite: configuration check + short profile, report file written (after the invariants' config reload: in its process).
  if (QvGroupWith("suite", "invtest")) {
    g_cfg.suiteProfile = true;
    g_cfg.profileSeconds = 2;
    g_cfg.suiteBenchCull = false;
    g_cfg.suiteBenchThreads = false;
    SuiteThread(nullptr);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(L"./report_*.txt", &fd);
    bool hasConfig = false, hasProfile = false;
    if (h != INVALID_HANDLE_VALUE) {
      FILE* f = nullptr;
      _wfopen_s(&f, (std::wstring(L"./") + fd.cFileName).c_str(), L"r");
      char line[512];
      while (f && fgets(line, sizeof(line), f)) {
        if (strstr(line, "-- configuration --")) hasConfig = true;
        if (strstr(line, "profile: done")) hasProfile = true;
      }
      if (f) fclose(f);
      FindClose(h);
      DeleteFileW((std::wstring(L"./") + fd.cFileName).c_str());
    }
    WIN32_FIND_DATAW pd;
    HANDLE hp = FindFirstFileW(L"./profile_*.txt", &pd);
    if (hp != INVALID_HANDLE_VALUE) {
      DeleteFileW((std::wstring(L"./") + pd.cFileName).c_str());
      FindClose(hp);
    }
    Check(hasConfig && hasProfile, "suite writes report with configuration and profile");
  }
  qvshard::Report();
  PrintSummary();
  return g_fail;
}
