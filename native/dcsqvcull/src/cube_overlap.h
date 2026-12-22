// [D3D] CubeOverlap (default 0, live): the filter of DCS's cockpit reflection cube without the waits between its passes.
//
// Every frame with a cockpit DCS fills mips 1-7 of a 256 cube with seven compute dispatches. Each reads mip 0 only and writes
// its own mip, so none needs another's result; D3D11 waits between them all the same, because it is one texture. Two ways out:
//
// NVIDIA: NvAPI's UAV overlap leaves those waits out: from after the first dispatch (which keeps its wait on the draw into mip 0) to after the
// seventh (whoever reads the cube waits as ever). DCS's own shaders, bindings and order. Bench on the RTX 5090, 2026-12-22
// (tools/cockpit_cube_bench): 0.29 -> 0.07 ms GPU, 2000 rounds, every byte the same.
//
// No shader is recognised: each dispatch is judged by what is bound (Look), and that is the whole proof. The written texture
// is read through one-mip views of mip 0 only, the only UAV is u0 on the next mip of that same texture, and nothing else can
// be written by a dispatch. Whatever does not fit ends the overlap before it runs.
// The overlap is never left open: another dispatch, a fifth shader bind behind the last pass, or the stop ends it. d3d11 can
// take the context hooks away in the middle of a run (it rewrites its table when it submits work): they are put back behind
// each of our calls, and the start or end of DCS's next render pass, whose hook is not in that table, ends whatever is open.
// Such runs are counted (lost, broken) and prove nothing wrong; when they are a quarter of the runs: off for the session.
// DCS's environment cube has the same shape and filter, but one pass a frame: its first pass stands alone (step=, flights of
// 2026-12-22). Such a cube is remembered and left to DCS; it is no unfinished run.
//
// Any other GPU: one dispatch of our own that writes all seven mips (cube_merge.h). Bench on the RTX 5090, same day: 0.071 ms against
// 0.068 with NvAPI, so NVIDIA keeps NvAPI. AMD's AGS has the same overlap calls, but only for a device made through AGS, which DCS's
// is not; Intel's needs its extension header, and neither could be tried here. The seven dispatches are held and run as one at the
// seventh, or, when a run stops, as many as came: at the same places that end an overlap. Before the first use, and again every
// kRecheck runs, DCS's shaders and ours are compared bit for bit on this GPU, and then both ways are timed in turns (kTimed runs
// each): any difference, no answer, or no gain leaves DCS's own passes for the session. The log says it in one line ("one dispatch
// on <adapter>: ..."), with both GPU times.
//
// Rides on shader_fast.h's Dispatch hook (g_cubeDispatch, g_cubeOnSet).
// CubeOverlap=1 on; 2 = measure: every second run DCS's way, each timed on the GPU, a line every CubeOverlapLogSec; 3 and 4 = 1 and
// 2 with the one dispatch also on NVIDIA.
#pragma once

#include "cube_merge.h"

namespace cubeov {

constexpr int kMips = 7, kBindsAtMost = 4;
constexpr uint64_t kBrokenLeast = 20;  // fewer unfinished runs than this never end the session
constexpr UINT kGroups[kMips] = {8, 4, 2, 1, 1, 1, 1};

using NvFn = int (*)(IUnknown*);
std::atomic<NvFn> g_begin{nullptr}, g_end{nullptr};  // NvAPI_D3D11_BeginUAVOverlap / EndUAVOverlap
std::atomic<int> g_mode{0};                          // what the worker asks for
std::atomic<bool> g_dead{false};
std::atomic<const char*> g_why{""};
std::atomic<bool> g_relearn{false};
std::atomic<uint64_t> g_runs{0}, g_overlapped{0}, g_broken{0}, g_lost{0}, g_rearmed{0}, g_refused{0}, g_step{0};

enum Way { kUndecided, kNvOverlap, kOneDispatch };
std::atomic<int> g_way{kUndecided};
// The one dispatch on this GPU: checked, then timed against DCS's passes, then used.
constexpr uint64_t kChecksFirst = 8, kChecksLost = 200, kTimedLost = 4000, kRecheck = 1024;
constexpr size_t kTimed = 64;
constexpr float kGainLeast = 0.95f;  // of DCS's time: less gain than this is none
enum Phase { kChecking, kTiming, kInUse };
std::atomic<int> g_phase{kChecking};
std::atomic<uint64_t> g_checks{0}, g_unsound{0}, g_differ{0};
std::atomic<float> g_dcsUs{0}, g_oneUs{0};
std::vector<float> g_timed[2];  // render thread
uint64_t g_tries = 0;           // runs begun in this phase

// Render thread
struct Run {
  int at = 0;                    // passes of this run already through
  const void* tex = nullptr;     // compared only
  ID3D11DeviceContext* c = nullptr;
  DWORD tid = 0;
  bool open = false, over = false, timed = false;
  bool one = false, check = false;  // one dispatch: this run is held / beside this run the check runs
  sfast::DispFn next = nullptr;
  int binds = 0;                 // shader binds since the last pass
} g_run;
const void* g_known[kMips] = {};  // the seven passes' shaders, compared only: the hook is put back at their binds
bool g_learnt = false;
constexpr int kSteps = 4;
const void* g_stepTex[kSteps] = {};  // cubes filtered one pass a frame, compared only; forgotten when no run was seen for a while
int g_stepAt = 0;

struct Clock {
  ID3D11Query* q[2] = {};
  bool busy = false, over = false;
};
constexpr int kClocks = 16;
Clock g_clock[kClocks];
int g_clockAt = -1;
ID3D11Query* g_freqQ = nullptr;
int g_freqState = 0;  // 1 asked, 2 known
double g_tickUs = 0;
std::mutex g_sampleMu;
std::vector<float> g_us[2];  // [overlapped], this window

bool Open() { return g_run.open || (g_run.one && cubemerge::g_held.n); }
// The seventh pass is through (last), or the run stopped: nothing stays open, nothing stays held.
void Close(ID3D11DeviceContext* c, bool last = false) {
  if (g_run.one) cubemerge::Finish(c, g_run.next, !last), g_run.one = false;
  else if (g_run.check) cubemerge::Drop(), g_run.check = false;
  if (!g_run.open) return;
  g_run.open = false;
  if (const NvFn f = g_end.load(std::memory_order_acquire); !f || f(c)) g_dead = true, g_why = "EndUAVOverlap refused";
}
void TooMany() {
  const uint64_t bad = g_broken.load(std::memory_order_relaxed) + g_lost.load(std::memory_order_relaxed);
  if (bad >= kBrokenLeast && bad * 4 > g_overlapped.load(std::memory_order_relaxed) + bad) g_dead = true, g_why = "too many runs did not finish";
}
void Break(ID3D11DeviceContext* c) {
  if (!g_run.at) return;
  const bool open = Open();
  Close(c);
  g_run = Run{};
  if (open) g_broken.fetch_add(1, std::memory_order_relaxed), TooMany();
}
// The start and the end of every render pass of DCS's (pass_timing.h, no hook of d3d11's table).
void OnPass() {
  if (!g_run.at || g_run.tid != GetCurrentThreadId()) return;
  const bool open = Open();
  Close(g_run.c);
  if (g_run.at == 1) {
    g_stepTex[g_stepAt++ % kSteps] = g_run.tex, g_step.fetch_add(1, std::memory_order_relaxed);
    g_run = Run{};
    return;
  }
  g_run = Run{};
  if (open) g_lost.fetch_add(1, std::memory_order_relaxed), TooMany();
}
// Behind each call of ours: the bind and dispatch hooks, if d3d11 took them away while it ran.
void KeepHooks(ID3D11DeviceContext* c) {
  void* const set = chainfast::g_setSlot ? *chainfast::g_setSlot : nullptr;
  const uint64_t n = sfast::g_rearms.load(std::memory_order_relaxed);
  if (set && !d3ds::InPayload(set)) chainfast::RearmSet();
  sfast::Rearm(c);
  if ((chainfast::g_setSlot && *chainfast::g_setSlot != set) || sfast::g_rearms.load(std::memory_order_relaxed) != n) g_rearmed.fetch_add(1, std::memory_order_relaxed);
}

// Is this dispatch the pass that writes mip `mip`, and does it read nothing the others write? The texture, or null.
const void* Look(ID3D11DeviceContext* c, UINT mip) {
  ID3D11ShaderResourceView* s[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = {};
  ID3D11UnorderedAccessView* u[D3D11_PS_CS_UAV_REGISTER_COUNT] = {};
  c->CSGetUnorderedAccessViews(0, D3D11_PS_CS_UAV_REGISTER_COUNT, u);
  ID3D11Resource* t = nullptr;
  bool ok = u[0] != nullptr;
  for (UINT i = 1; i < D3D11_PS_CS_UAV_REGISTER_COUNT; ++i) ok = ok && !u[i];
  if (ok) {
    D3D11_UNORDERED_ACCESS_VIEW_DESC d;
    u[0]->GetDesc(&d);
    ok = d.ViewDimension == D3D11_UAV_DIMENSION_TEXTURE2DARRAY && d.Texture2DArray.MipSlice == mip;
    u[0]->GetResource(&t);
  }
  if (ok) {
    c->CSGetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, s);
    bool reads = false;
    for (ID3D11ShaderResourceView* v : s) {
      if (!v) continue;
      ID3D11Resource* r = nullptr;
      v->GetResource(&r);
      if (r == t) {  // the written texture: through a view of mip 0 alone
        D3D11_SHADER_RESOURCE_VIEW_DESC d;
        v->GetDesc(&d);
        reads = d.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBE && d.TextureCube.MostDetailedMip == 0 && d.TextureCube.MipLevels == 1;
        ok = ok && reads;
      }
      if (r) r->Release();
      v->Release();
    }
    ok = ok && reads;
  }
  for (ID3D11UnorderedAccessView* v : u)
    if (v) v->Release();
  if (t) t->Release();  // bound, so it lives on
  return ok ? t : nullptr;
}

// --- mode 2: two timestamps around a run -------------------------------------------------------------------------------
void ReadClocks(ID3D11DeviceContext* c) {
  if (g_freqState == 1) {
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
    if (c->GetData(g_freqQ, &d, sizeof(d), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && d.Frequency) g_tickUs = 1e6 / static_cast<double>(d.Frequency), g_freqState = 2;
  }
  if (g_freqState != 2) return;
  for (Clock& k : g_clock) {
    if (!k.busy) continue;
    UINT64 t[2];
    if (c->GetData(k.q[1], &t[1], 8, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK || c->GetData(k.q[0], &t[0], 8, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
    k.busy = false;
    const double us = static_cast<double>(t[1] - t[0]) * g_tickUs;
    std::lock_guard<std::mutex> l(g_sampleMu);
    if (t[1] > t[0] && us < 1e5 && g_phase == kTiming) g_timed[k.over].push_back(static_cast<float>(us));
    if (t[1] > t[0] && us < 1e5 && g_us[k.over].size() < 100000) g_us[k.over].push_back(static_cast<float>(us));
  }
}
void StartClock(ID3D11DeviceContext* c) {
  g_clockAt = -1;
  ID3D11Device* d = nullptr;
  if (!g_freqQ || !g_clock[0].q[0]) {
    c->GetDevice(&d);
    if (!d) return;
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP, 0};
    for (Clock& k : g_clock)
      for (auto*& x : k.q)
        if (!x) d->CreateQuery(&q, &x);
    q.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
    if (!g_freqQ && SUCCEEDED(d->CreateQuery(&q, &g_freqQ))) c->Begin(g_freqQ), c->End(g_freqQ), g_freqState = 1;
    d->Release();
  }
  for (int i = 0; i < kClocks; ++i)
    if (!g_clock[i].busy && g_clock[i].q[0] && g_clock[i].q[1]) {
      c->End(g_clock[i].q[0]);
      g_clockAt = i;
      return;
    }
}
void StopClock(ID3D11DeviceContext* c) {
  if (g_clockAt < 0) return;
  Clock& k = g_clock[g_clockAt];
  c->End(k.q[1]);
  k.busy = true, k.over = g_run.over;
  g_clockAt = -1;
}

// --- the one dispatch: what this run is for -----------------------------------------------------------------------------
float Middle(std::vector<float> v) {
  if (v.empty()) return -1;
  std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
  return v[v.size() / 2];
}
void Off(const char* why) { g_why = why, g_dead = true; }
// False: this run is DCS's and nothing is asked.
bool Plan(ID3D11DeviceContext* c, bool measure) {
  cubemerge::Answer a;
  if (cubemerge::Poll(c, a)) {
    if (!a.Sound()) g_unsound.fetch_add(1, std::memory_order_relaxed);
    else if (a.differ) return g_differ = a.differ, Off("the one dispatch gives other bits than DCS's passes on this GPU"), false;
    else g_checks.fetch_add(1, std::memory_order_relaxed);
  }
  ++g_tries;
  if (g_phase == kChecking) {
    if (g_checks.load(std::memory_order_relaxed) >= kChecksFirst) g_phase = kTiming, g_tries = 0;
    else if (g_tries > kChecksLost) return Off("the check of the one dispatch gives no answer"), false;
    else return g_run.check = !cubemerge::g_asked;
  }
  const uint64_t n = g_runs.load(std::memory_order_relaxed);
  if (g_phase == kTiming) {
    ReadClocks(c);
    if (g_timed[0].size() >= kTimed && g_timed[1].size() >= kTimed) {
      const float dcs = Middle(g_timed[0]), one = Middle(g_timed[1]);
      g_dcsUs = dcs, g_oneUs = one;
      if (one > dcs * kGainLeast) return Off("the one dispatch is no faster than DCS's passes on this GPU"), false;
      g_phase = kInUse, g_tries = 1;  // the next check is kRecheck runs away
    } else if (g_tries > kTimedLost) {
      return Off("no GPU times to compare the one dispatch by"), false;
    } else {
      g_run.over = g_run.one = n & 1, g_run.timed = true;
      return true;
    }
  }
  if (g_tries % kRecheck == 0 && !cubemerge::g_asked) return g_run.check = true;
  g_run.over = g_run.one = !measure || (n & 1);
  g_run.timed = measure;
  return true;
}

// --- shader_fast.h's hook --------------------------------------------------------------------------------------------
// True: the dispatch has been run here (as it came).
bool Dispatch(ID3D11DeviceContext* c, ID3D11ComputeShader* cur, UINT x, UINT y, UINT z, sfast::DispFn next) {
  const int mode = g_mode.load(std::memory_order_relaxed), way = g_way.load(std::memory_order_acquire);
  if (!g_run.at && !way) return false;
  if (!g_run.at && (!mode || g_dead.load(std::memory_order_relaxed))) return false;
  const bool cube = z == 6 && x == y;
  if (g_run.at && !(cube && x == kGroups[g_run.at])) Break(c);
  if (!cube || x != kGroups[g_run.at]) return false;
  const void* t = Look(c, static_cast<UINT>(g_run.at) + 1);
  if (!t || (g_run.at && t != g_run.tex)) {
    g_refused.fetch_add(1, std::memory_order_relaxed);
    Break(c);
    return false;
  }
  if (!g_run.at) {
    for (const void* k : g_stepTex)
      if (k == t) return false;
    g_run.tex = t, g_run.c = c, g_run.tid = GetCurrentThreadId();
    const uint64_t n = g_runs.load(std::memory_order_relaxed);
    const bool measure = mode == 2 || mode == 4;
    g_run.next = next;
    if (way == kOneDispatch) {
      if (!Plan(c, measure)) return g_run = Run{}, false;
    } else {
      g_run.over = !measure || (n & 1);
      g_run.timed = measure;
    }
    if (g_run.timed) ReadClocks(c), StartClock(c);
  }
  if ((g_run.one || g_run.check) && !cubemerge::Hold(c)) {
    g_refused.fetch_add(1, std::memory_order_relaxed);
    if (g_run.at) Break(c);
    else g_run = Run{};
    return false;
  }
  if (!g_run.one) next(c, x, y, z);
  if (g_run.check) cubemerge::ShadowPass(c, next, x, static_cast<UINT>(g_tries));
  g_known[g_run.at] = cur;
  g_run.binds = 0;
  if (++g_run.at == 1 && g_run.over && !g_run.one) {
    const NvFn b = g_begin.load(std::memory_order_acquire);
    if (b && g_end.load(std::memory_order_acquire) && !b(c)) g_run.open = true;
    else g_dead = true, g_why = "BeginUAVOverlap refused";
  }
  if (g_run.at < kMips) KeepHooks(c);
  if (g_run.at < kMips) return true;
  g_run.over = g_run.open || g_run.one;
  if (g_run.check) cubemerge::EndCheck(c, next), g_run.check = false;
  Close(c, true);
  if (g_run.timed) StopClock(c);
  g_runs.fetch_add(1, std::memory_order_relaxed);
  if (g_run.over) g_overlapped.fetch_add(1, std::memory_order_relaxed);
  g_learnt = true;
  g_run = Run{};
  return true;
}
// Every compute shader DCS binds. True: put the Dispatch hook back for it.
bool OnSet(ID3D11DeviceContext* c, ID3D11ComputeShader* s) {
  if (g_run.at && ++g_run.binds > kBindsAtMost) Break(c);
  if (!g_mode.load(std::memory_order_relaxed) || g_dead.load(std::memory_order_relaxed)) return g_run.at != 0;
  if (g_relearn.exchange(false, std::memory_order_relaxed)) g_learnt = false, std::fill(std::begin(g_stepTex), std::end(g_stepTex), nullptr);
  if (g_run.at || !g_learnt) return true;
  for (const void* k : g_known)
    if (k == s) return true;
  return false;
}

// --- worker ------------------------------------------------------------------------------------------------------------
const char* LoadNv() {
  if (g_begin.load() && g_end.load()) return nullptr;
  HMODULE m = GetModuleHandleW(L"nvapi64.dll");
  if (!m) m = LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  const auto q = m ? reinterpret_cast<void* (*)(unsigned)>(reinterpret_cast<void*>(GetProcAddress(m, "nvapi_QueryInterface"))) : nullptr;
  if (!q) return "no NVIDIA driver";
  const auto init = reinterpret_cast<int (*)()>(q(0x0150e828));
  void* const b = q(0x65b93ca8);
  void* const e = q(0x2216a357);
  if (!init || init() || !b || !e) return "NvAPI's UAV overlap is not there";
  g_end = reinterpret_cast<NvFn>(e);
  g_begin = reinterpret_cast<NvFn>(b);
  return nullptr;
}
std::string Line(int mode) {
  std::vector<float> a[2];
  {
    std::lock_guard<std::mutex> l(g_sampleMu);
    for (int i = 0; i < 2; ++i) a[i].swap(g_us[i]);
  }
  char b[500];
  snprintf(b, sizeof(b), "cube overlap: v=2 mode=%d way=%s checks=%llu runs=%llu overlapped=%llu broken=%llu lost=%llu rearmed=%llu refused=%llu step=%llu dcs_us=%.1f overlap_us=%.1f dcs_n=%zu overlap_n=%zu%s%s", mode,
           g_way == kOneDispatch ? "one-dispatch" : g_way == kNvOverlap ? "nvapi" : "none", static_cast<unsigned long long>(g_checks.load()), static_cast<unsigned long long>(g_runs.load()), static_cast<unsigned long long>(g_overlapped.load()), static_cast<unsigned long long>(g_broken.load()),
           static_cast<unsigned long long>(g_lost.load()), static_cast<unsigned long long>(g_rearmed.load()), static_cast<unsigned long long>(g_refused.load()), static_cast<unsigned long long>(g_step.load()), Middle(a[0]), Middle(a[1]), a[0].size(), a[1].size(), g_dead.load() ? " OFF for the session: " : "", g_dead.load() ? g_why.load() : "");
  return b;
}
// NVIDIA with NvAPI: its overlap. Any other device, or one = true (CubeOverlap 3, 4): the one dispatch. Null: decided.
std::string g_adapter;  // worker
const char* Decide(ID3D11Device* d, bool one) {
  UINT vendor = 0;
  IDXGIDevice* x = nullptr;
  IDXGIAdapter* a = nullptr;
  DXGI_ADAPTER_DESC e{};
  if (SUCCEEDED(d->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&x))) && SUCCEEDED(x->GetAdapter(&a)) && SUCCEEDED(a->GetDesc(&e))) vendor = e.VendorId;
  if (a) a->Release();
  if (x) x->Release();
  char name[256] = "";
  WideCharToMultiByte(CP_UTF8, 0, e.Description, -1, name, sizeof(name) - 1, nullptr, nullptr);
  g_adapter = name;
  if (!one && vendor == 0x10de && !LoadNv()) return g_way = kNvOverlap, nullptr;
  if (!cubemerge::g_own.merged) {
    if (!chainfast::LoadCompiler()) return "no shader compiler";
    if (const char* no = cubemerge::Prepare(d, chainfast::g_compile)) return no;
    cubemerge::g_set = &chainfast::g_setOrig;
  }
  return g_way = kOneDispatch, nullptr;
}
// The line to ask a tester for: what this GPU said, once.
std::string Verdict() {
  char b[500];
  snprintf(b, sizeof(b), "cube overlap: one dispatch on %s: %llu checks bit for bit, %llu texels differ, %llu checks without an answer; GPU time DCS's seven passes %.1f us, one dispatch %.1f us (%zu runs each): %s", g_adapter.c_str(),
           static_cast<unsigned long long>(g_checks.load()), static_cast<unsigned long long>(g_differ.load()), static_cast<unsigned long long>(g_unsound.load()), g_dcsUs.load(), g_oneUs.load(), g_dcsUs.load() > 0 ? kTimed : 0,
           g_dead.load() ? g_why.load() : "in use");
  return b;
}
// Every second, before sfast::Apply. mode 0 under the kill switch.
void Tick(int mode, int logSec, ULONGLONG now) {
  static int was = 0;
  static ULONGLONG last = 0;
  static uint64_t runs = 0;
  static bool saidDead = false, saidOne = false;
  static int asked = -1;
  static bool hookAsked = false;
  // DCS's next render pass closes a run that stops: nothing starts before that hook is in (GraphicsCore.dll may load later).
  if (mode && !ptiming::g_orig) {
    if (!hookAsked && GetModuleHandleW(L"GraphicsCore.dll")) {
      hookAsked = true;
      ptiming::Install();
      if (!ptiming::g_orig) Log("cube overlap: off: the hook on DCS's render passes is not available on this build");
    }
    if (!ptiming::g_orig) mode = 0;
  }
  if (mode && asked != (mode >= 3) && chainfast::g_ctx && !g_dead.load()) {  // DCS's device is known a tick or two after the hooks are asked for
    asked = mode >= 3;
    ID3D11Device* d = nullptr;
    chainfast::g_ctx->GetDevice(&d);
    if (const char* no = d ? Decide(d, mode >= 3) : "no device") Off(no);
    if (d) d->Release();
    Log("cube overlap: %s: %s", g_adapter.c_str(), g_dead.load() ? g_why.load() : g_way == kNvOverlap ? "NvAPI's UAV overlap" : "one dispatch, checked and timed against DCS's passes first");
  }
  if (mode && !was) {
    sfast::g_cubeLive = true;
    sfast::g_cubeDispatch = &Dispatch;
    sfast::g_cubeOnSet = &OnSet;
    ptiming::g_cubeEnd = &OnPass;
  }
  g_mode = mode;  // the callbacks stay in: a run under way ends itself, and at 0 they let everything pass
  if (mode != was) {
    Log("cube overlap: %s", !mode ? "off" : g_dead.load() ? g_why.load() : mode == 2 || mode == 4 ? "measuring, every second run DCS's way" : "on");
    if (was) Log("%s", Line(was).c_str());
    was = mode, last = now;
  }
  if (!mode) return;
  if (g_way == kOneDispatch && !saidOne && (g_dead.load() || g_phase == kInUse)) saidOne = true, Log("%s", Verdict().c_str());
  if (g_dead.load() && !saidDead) saidDead = true, Log("cube overlap: off for this session: %s", g_why.load());
  if (now - last < static_cast<ULONGLONG>(logSec) * 1000) return;
  last = now;
  if (g_runs.load() == runs) g_relearn = true;  // no cockpit, or other shaders than the ones known
  runs = g_runs.load();
  Log("%s", Line(mode).c_str());
}
void Shutdown() {
  if (!sfast::g_cubeLive.load()) return;
  g_mode = 0;
  Sleep(50);  // a run under way ends itself
  sfast::g_cubeDispatch = nullptr;
  sfast::g_cubeOnSet = nullptr;
  sfast::g_cubeLive = false;
  Sleep(20);
  ptiming::g_cubeEnd = nullptr;
  for (Clock& k : g_clock) {
    for (auto*& x : k.q)
      if (x) x->Release(), x = nullptr;
    k.busy = false;
  }
  if (g_freqQ) g_freqQ->Release(), g_freqQ = nullptr;
  g_freqState = 0;
  g_way = kUndecided;
  cubemerge::Release();
}

}  // namespace cubeov
