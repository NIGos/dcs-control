// Tests for src/ctx_lock_wait.h ([D3D] CtxLockWait, b.1 step 1) and src/biased_lock.h (b.1 step 2, not wired).
//   CtxLockTests            correctness (ctest): WARP, and the hardware device when there is one for the scenes
//   CtxLockTests --bench [workNs] [objects] [rounds] [hz]
//                           the b.1 bench gate (reopen PLAN 3.4, the third mode of the old ring2 bench): render-thread
//                           cost of a DCS-shaped stream, direct with d3d11's protection on, direct with it off, and the
//                           biased lock (protection off) with another thread entering at <hz> (default 90 and 270);
//                           a CPU timing bench: quiet machine only, not part of ctest
// Correctness cases:
//   probe      the import hooks find d3d11's context lock through ID3D11Multithread::Enter (owned by the caller until
//              Leave), elect the thread that calls the context as the render thread, count one acquisition per
//              protected call, time sampled pairs, give a second thread's holds (Enter, 2 ms, Leave) to that thread
//              with its module, sum the render thread's waits within the holds' bounds, see no wait without it, write
//              the lines the read-out parses, and put every import slot back on Uninstall
//   biased     the biased lock's exclusion under a stress (owner 4M enters, two other threads), nested on both sides,
//              no torn read, debug counter 0
//   scene      a copy / clear / update scene on the render thread with another thread working on its own textures:
//              the render thread's result byte-identical with d3d11's protection, without it, and with the biased
//              lock; the other thread's result right in every mode
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11_4.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <regex>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>
#include "../src/ctx_lock_wait.h"
#include "../src/biased_lock.h"
#pragma comment(lib, "d3d11.lib")

namespace {
int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

double NowNs() { static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }(); LARGE_INTEGER c; QueryPerformanceCounter(&c); return c.QuadPart * 1e9 / f.QuadPart; }
double TscHz() {
  LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a); const uint64_t t0 = __rdtsc();
  Sleep(100);
  QueryPerformanceCounter(&b);
  return (__rdtsc() - t0) / (static_cast<double>(b.QuadPart - a.QuadPart) / f.QuadPart);
}
void SpinNs(double ns) { const double e = NowNs() + ns; while (NowNs() < e) _mm_pause(); }

bool MakeDevice(D3D_DRIVER_TYPE type, ID3D11Device** d, ID3D11DeviceContext** c) {
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_1;
  return SUCCEEDED(D3D11CreateDevice(nullptr, type, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, d, nullptr, c));
}
void SetProtected(ID3D11DeviceContext* c, BOOL on) {
  ID3D11Multithread* m = nullptr;
  c->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&m));
  if (m) { m->SetMultithreadProtected(on); m->Release(); }
}

std::vector<std::string> g_lines;
void Collect(const char* line) { g_lines.emplace_back(line); std::printf("  | %s\n", line); }

// ---------------------------------------------------------------------------------------------------------------
// probe
void TestProbe() {
  ID3D11Device* d = nullptr; ID3D11DeviceContext* c = nullptr;
  if (!MakeDevice(D3D_DRIVER_TYPE_WARP, &d, &c)) { CHECK(false, "no WARP device"); return; }
  SetProtected(c, TRUE);
  const double hz = TscHz();
  HMODULE d3d = GetModuleHandleW(L"d3d11.dll");
  void** slotEnter = ctxlock::FindSlot(d3d, "EnterCriticalSection");
  void** slotLeave = ctxlock::FindSlot(d3d, "LeaveCriticalSection");
  CHECK(slotEnter && slotLeave, "d3d11.dll's EnterCriticalSection / LeaveCriticalSection import slots not found");
  void* before[2] = {slotEnter ? *slotEnter : nullptr, slotLeave ? *slotLeave : nullptr};
  const uint64_t t0 = GetTickCount64();
  const char* why = nullptr;
  const bool ok = ctxlock::Install(c, &ctxlock::RawHook, &ctxlock::RawUnhook, t0, &why);
  CHECK(ok, "Install refused: %s", why ? why : "?");
  if (!ok) { c->Release(); d->Release(); return; }
  CHECK(slotEnter && *slotEnter == reinterpret_cast<void*>(&ctxlock::H_Enter), "the Enter slot is not the hook");
  std::printf("probe: context lock %p, protection at install %d\n", static_cast<void*>(ctxlock::g_lock.load()), ctxlock::g_protectedAtInstall);

  // election: this thread calls the context for > kBootMs
  {
    const double end = NowNs() + 1.15e9;
    while (NowNs() < end) for (int i = 0; i < 1000; ++i) c->IASetPrimitiveTopology(i & 1 ? D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST : D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
  }
  uint64_t frames = 0;
  g_lines.clear();
  ctxlock::Tick(t0 + 1150, frames, 1, hz, 0, c, &Collect);
  CHECK(ctxlock::Measuring() && ctxlock::g_rt.load() == GetCurrentThreadId(), "the calling thread was not elected (rt %lu, this %lu)",
        static_cast<unsigned long>(ctxlock::g_rt.load()), static_cast<unsigned long>(GetCurrentThreadId()));

  // one acquisition per protected call; pair samples
  const uint64_t a0 = ctxlock::g_rtAcq.load(), p0 = ctxlock::g_pairN.load();
  const int kCalls = 200000;
  for (int i = 0; i < kCalls; ++i) c->IASetPrimitiveTopology(i & 1 ? D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST : D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
  const double perCall = static_cast<double>(ctxlock::g_rtAcq.load() - a0) / kCalls;
  std::printf("probe: %.3f acquisitions of the context lock per protected call, %llu pair samples\n", perCall,
              static_cast<unsigned long long>(ctxlock::g_pairN.load() - p0));
  CHECK(perCall >= 0.99 && perCall <= 2.01, "acquisitions per protected call %.3f (the probe would not see every call)", perCall);
  CHECK(ctxlock::g_pairN.load() - p0 >= 150, "too few pair samples");
  const uint64_t quietWaits = ctxlock::g_rtWaits[ctxlock::kLock].load();

  // a second thread holds the lock 20 x 2 ms; this thread keeps calling meanwhile
  ID3D11Multithread* mt = nullptr;
  c->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt));
  std::atomic<bool> done{false};
  DWORD otherTid = 0;
  std::thread other([&] {
    otherTid = GetCurrentThreadId();
    for (int k = 0; k < 20; ++k) { mt->Enter(); SpinNs(2e6); mt->Leave(); Sleep(3); }
    done = true;
  });
  const uint64_t w0 = ctxlock::g_rtWaits[ctxlock::kLock].load(), wc0 = ctxlock::g_rtWaitCyc[ctxlock::kLock].load();
  while (!done.load()) { for (int i = 0; i < 100; ++i) c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); frames += 1; }
  other.join();
  mt->Release();
  const uint64_t waits = ctxlock::g_rtWaits[ctxlock::kLock].load() - w0;
  const double waitMs = (ctxlock::g_rtWaitCyc[ctxlock::kLock].load() - wc0) * 1000.0 / hz;
  std::printf("probe: second thread 20 holds x 2 ms: %llu render-thread waits, %.2f ms waited (no-wait run before: %llu waits)\n",
              static_cast<unsigned long long>(waits), waitMs, static_cast<unsigned long long>(quietWaits));
  CHECK(waits >= 18 && waits <= 40, "render-thread waits %llu for 20 holds", static_cast<unsigned long long>(waits));
  CHECK(waitMs >= 15.0 && waitMs <= 45.0, "waited %.2f ms for 20 holds of 2 ms", waitMs);
  CHECK(quietWaits <= 2, "%llu waits with no other thread", static_cast<unsigned long long>(quietWaits));
  ctxlock::TidEnt* e = nullptr;
  for (auto& x : ctxlock::g_ent) if (x.tid.load() == otherTid) e = &x;
  CHECK(e != nullptr, "the second thread has no entry");
  if (e) {
    CHECK(e->holds.load() == 20, "holds %llu (20 expected)", static_cast<unsigned long long>(e->holds.load()));
    const double holdMs = e->holdCyc.load() * 1000.0 / hz;
    CHECK(holdMs >= 39.0 && holdMs <= 60.0, "held %.2f ms (40 expected)", holdMs);
    CHECK(e->rtWaits[ctxlock::kLock].load() >= 18, "waits given to the holder: %llu", static_cast<unsigned long long>(e->rtWaits[0].load()));
    CHECK(e->mod[0].load() == GetModuleHandleW(nullptr), "the holder's first caller module is not this test (%p)", e->mod[0].load());
  }

  // the lines the read-out parses (tools/ctxlock_readout.py SUMMARY_RE / OWNER_RE)
  g_lines.clear();
  ctxlock::Tick(t0 + 1150 + 2000, frames, 1, hz, 0, c, &Collect);
  const std::regex summary(R"(^ctx lock: period [\d.]+ s, \d+ frames, protection (on|off|\?), rt tid \d+; context lock: rt acquisitions [\d.]+/frame, try fails [\d.]+/frame, pair [\d.]+ ns \(p90 [\d.]+, \d+ samples\), rt waits [\d.]+ ms/frame \([\d.]+/frame, max [\d.]+ us, owner gone [\d.]+/frame\); other d3d11 critical sections: rt waits [\d.]+ ms/frame \([\d.]+/frame\); d3d11 srw locks: rt waits [\d.]+ ms/frame \([\d.]+/frame\); foreign holds [\d.]+ ms/frame \([\d.]+/frame\); table full \d+$)");
  const std::regex owner(R"(^ctx lock: owner tid \d+ mods ([^,]+),([^,]+),([^ ]+) start (\S+): context lock rt waits [\d.]+ ms/frame [\d.]+/frame, other locks [\d.]+ ms/frame [\d.]+/frame, holds [\d.]+ ms/frame [\d.]+/frame$)");
  int nSum = 0, nOwner = 0;
  for (const auto& l : g_lines) { nSum += std::regex_match(l, summary); nOwner += std::regex_match(l, owner); }
  CHECK(nSum == 1 && nOwner >= 1, "line format: %d summary, %d owner lines of %zu", nSum, nOwner, g_lines.size());

  ctxlock::Uninstall();
  CHECK(slotEnter && *slotEnter == before[0] && *slotLeave == before[1], "Uninstall did not put the import slots back");
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);   // still works

  // protection off: does d3d11 still take the section per call? (decides what "protection off" lines mean)
  SetProtected(c, FALSE);
  why = nullptr;
  const uint64_t t1 = GetTickCount64();
  if (ctxlock::Install(c, &ctxlock::RawHook, &ctxlock::RawUnhook, t1, &why)) {
    const double end = NowNs() + 1.15e9;
    while (NowNs() < end) for (int i = 0; i < 1000; ++i) c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_lines.clear();
    ctxlock::Tick(t1 + 1150, 0, 1, hz, 0, c, &Collect);
    std::printf("probe: protection off: render thread %s (informative: with protection off d3d11 should not take the section)\n",
                ctxlock::Measuring() ? "ELECTED" : "not elected");
    ctxlock::Uninstall();
  } else {
    std::printf("probe: protection off: Install refused (%s) (informative)\n", why ? why : "?");
  }
  c->Release(); d->Release();
}

// ---------------------------------------------------------------------------------------------------------------
// biased lock: exclusion stress
void TestBiased() {
  blk::ResetStats();
  blk::g_debug = true;
  blk::SetOwner(GetCurrentThreadId());
  static volatile uint64_t a = 0, b = 0;   // changed together under the lock; a != b seen inside = broken
  std::atomic<uint64_t> torn{0};
  std::atomic<bool> stop{false};
  auto otherWork = [&](int n) {
    for (int k = 0; k < n && !stop.load(); ++k) {
      blk::OtherEnter();
      blk::OtherEnter();   // nested
      if (a != b) torn.fetch_add(1);
      a = a + 1; SpinNs(200); b = b + 1;
      blk::OtherLeave();
      blk::OtherLeave();
      if (k % 16 == 0) Sleep(0);
    }
  };
  std::thread o1(otherWork, 3000), o2(otherWork, 3000);
  for (int i = 0; i < 4000000; ++i) {
    blk::OwnerEnter();
    if ((i & 1023) == 0) { blk::OwnerEnter(); blk::OwnerLeave(); }   // nested
    if (a != b) torn.fetch_add(1);
    a = a + 1; b = b + 1;
    blk::OwnerLeave();
  }
  stop = true;
  o1.join(); o2.join();
  std::printf("biased: owner yields %llu, other enters %llu, torn %llu, violations %llu\n",
              static_cast<unsigned long long>(blk::g_ownerYields.load()), static_cast<unsigned long long>(blk::g_otherEnters.load()),
              static_cast<unsigned long long>(torn.load()), static_cast<unsigned long long>(blk::g_violations.load()));
  CHECK(torn.load() == 0, "exclusion broken: %llu torn reads", static_cast<unsigned long long>(torn.load()));
  CHECK(blk::g_violations.load() == 0, "debug counter %llu", static_cast<unsigned long long>(blk::g_violations.load()));
  CHECK(a == b && blk::g_otherEnters.load() >= 100, "a %llu b %llu, other enters %llu", static_cast<unsigned long long>(a),
        static_cast<unsigned long long>(b), static_cast<unsigned long long>(blk::g_otherEnters.load()));
  CHECK(blk::g_inside.load() == 0 && blk::g_request.load() == 0, "lock not released");
  blk::g_debug = false;
}

// ---------------------------------------------------------------------------------------------------------------
// scene: byte identity with another thread on the same context
enum SceneMode { kProtected, kUnprotected, kBiased };
const char* const kModeName[] = {"d3d11 protection", "no protection, no other thread", "biased lock"};

struct SceneOut { std::vector<uint8_t> rt; std::vector<uint8_t> other; uint64_t otherIters; };

std::vector<uint8_t> ReadBack(ID3D11Device* d, ID3D11DeviceContext* c, ID3D11Texture2D* t) {
  D3D11_TEXTURE2D_DESC td; t->GetDesc(&td);
  td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
  ID3D11Texture2D* s = nullptr; d->CreateTexture2D(&td, nullptr, &s);
  std::vector<uint8_t> out(td.Width * td.Height * 4);
  if (!s) return out;
  c->CopyResource(s, t);
  D3D11_MAPPED_SUBRESOURCE m{};
  if (SUCCEEDED(c->Map(s, 0, D3D11_MAP_READ, 0, &m))) {
    for (UINT y = 0; y < td.Height; ++y) memcpy(out.data() + y * td.Width * 4, static_cast<uint8_t*>(m.pData) + y * m.RowPitch, td.Width * 4);
    c->Unmap(s, 0);
  }
  s->Release();
  return out;
}
uint32_t Mix(uint32_t x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }
void Pattern(uint32_t seq, std::vector<uint32_t>& px) { for (size_t i = 0; i < px.size(); ++i) px[i] = Mix(static_cast<uint32_t>(i) * 2654435761u ^ seq); }

SceneOut RunScene(D3D_DRIVER_TYPE type, SceneMode mode, uint32_t seed, int otherIters) {
  SceneOut out{};
  ID3D11Device* d = nullptr; ID3D11DeviceContext* c = nullptr;
  if (!MakeDevice(type, &d, &c)) return out;
  SetProtected(c, mode == kProtected ? TRUE : FALSE);
  ID3D11Multithread* mt = nullptr;
  c->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt));
  const UINT W = 64;
  D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = W; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  ID3D11Texture2D *T = nullptr, *R[4] = {}, *F = nullptr, *F2 = nullptr;
  ID3D11RenderTargetView* V[4] = {};
  d->CreateTexture2D(&td, nullptr, &T);
  for (int i = 0; i < 4; ++i) { d->CreateTexture2D(&td, nullptr, &R[i]); d->CreateRenderTargetView(R[i], nullptr, &V[i]); }
  d->CreateTexture2D(&td, nullptr, &F); d->CreateTexture2D(&td, nullptr, &F2);
  blk::ResetStats();
  blk::g_debug = true;
  blk::SetOwner(GetCurrentThreadId());
  // the render thread's calls, wrapped as the private table would wrap them in the biased mode
  auto call = [&](auto&& f) { if (mode == kBiased) { blk::OwnerEnter(); f(); blk::OwnerLeave(); } else f(); };
  std::atomic<bool> go{false};
  std::thread other;
  if (mode != kUnprotected) {
    other = std::thread([&] {
      std::vector<uint32_t> px(W * W);
      while (!go.load()) _mm_pause();
      for (int k = 0; k < otherIters; ++k) {
        Pattern(static_cast<uint32_t>(k), px);
        if (mode == kBiased) blk::OtherEnter(); else mt->Enter();
        c->UpdateSubresource(F, 0, nullptr, px.data(), W * 4, 0);
        c->CopyResource(F2, F);
        if (mode == kBiased) blk::OtherLeave(); else mt->Leave();
        out.otherIters++;
        Sleep(1);
      }
    });
  }
  go = true;
  std::vector<uint32_t> small(8 * 8);
  for (int i = 0; i < 3000; ++i) {
    const uint32_t h = Mix(static_cast<uint32_t>(i) ^ seed);
    const float col[4] = {(h & 255) / 255.f, ((h >> 8) & 255) / 255.f, ((h >> 16) & 255) / 255.f, 1.f};
    call([&] { c->ClearRenderTargetView(V[h & 3], col); });
    D3D11_BOX box{(h >> 4) % (W - 8), (h >> 10) % (W - 8), 0, 0, 0, 1};
    box.right = box.left + 8; box.bottom = box.top + 8;
    call([&] { c->CopySubresourceRegion(T, 0, (h >> 14) % (W - 8), (h >> 20) % (W - 8), 0, R[(h >> 2) & 3], 0, &box); });
    if ((i % 7) == 0) {
      for (size_t k = 0; k < small.size(); ++k) small[k] = Mix(h + static_cast<uint32_t>(k));
      D3D11_BOX ub{(h >> 3) % (W - 8), (h >> 9) % (W - 8), 0, 0, 0, 1};
      ub.right = ub.left + 8; ub.bottom = ub.top + 8;
      call([&] { c->UpdateSubresource(T, 0, &ub, small.data(), 8 * 4, 0); });
    }
  }
  if (other.joinable()) other.join();
  out.rt = ReadBack(d, c, T);
  if (mode != kUnprotected) out.other = ReadBack(d, c, F2);
  if (mode == kBiased) CHECK(blk::g_violations.load() == 0, "scene: biased lock debug counter %llu", static_cast<unsigned long long>(blk::g_violations.load()));
  blk::g_debug = false;
  if (mt) mt->Release();
  T->Release(); F->Release(); F2->Release();
  for (int i = 0; i < 4; ++i) { V[i]->Release(); R[i]->Release(); }
  c->ClearState(); c->Release(); d->Release();
  return out;
}

void TestScene(D3D_DRIVER_TYPE type, const char* dev) {
  ID3D11Device* d = nullptr; ID3D11DeviceContext* c = nullptr;
  if (!MakeDevice(type, &d, &c)) { std::printf("scene %s: no device (skipped)\n", dev); return; }
  c->Release(); d->Release();
  for (uint32_t seed : {1u, 12345u}) {
    const int iters = 120;
    SceneOut o[3];
    for (int m = 0; m < 3; ++m) o[m] = RunScene(type, static_cast<SceneMode>(m), seed, iters);
    std::vector<uint32_t> want(64 * 64);
    Pattern(static_cast<uint32_t>(iters - 1), want);
    const auto* w = reinterpret_cast<const uint8_t*>(want.data());
    for (int m = 0; m < 3; ++m) {
      const bool same = !o[m].rt.empty() && o[m].rt == o[kUnprotected].rt;
      std::printf("scene %s seed %u: %s: render thread %s, other thread %llu iterations\n", dev, seed, kModeName[m],
                  same ? "byte-identical" : "DIFFERS", static_cast<unsigned long long>(o[m].otherIters));
      CHECK(same, "scene %s seed %u: %s differs from the unprotected run", dev, seed, kModeName[m]);
      if (m != kUnprotected)
        CHECK(o[m].other.size() == want.size() * 4 && memcmp(o[m].other.data(), w, o[m].other.size()) == 0,
              "scene %s seed %u: %s: the other thread's texture is wrong", dev, seed, kModeName[m]);
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------
// bench (PLAN 3.4): the D3d11SubmitTests --bench stream (per draw 4 SRV sets, an UpdateSubresource of 304 bytes, CB,
// VB, IB, shader, draw: 10 calls) with ~640 ns of other work per draw, 44k draws per frame
uint64_t g_iters = 0; volatile uint64_t g_sink = 0;
void Work() { uint64_t x = g_sink + 1; for (uint64_t i = 0; i < g_iters; ++i) x = x * 6364136223846793005ull + 1442695040888963407ull; g_sink = x; }

int Bench(int workNs, int objs, int rounds, int hzArg) {
  g_iters = 1000000; double t0 = NowNs(); Work(); g_iters = static_cast<uint64_t>(1000000.0 * workNs / (NowNs() - t0));
  // the scenes first: byte identity on the hardware device (the gate's second condition)
  TestScene(D3D_DRIVER_TYPE_HARDWARE, "hardware");
  if (g_fail) { std::printf("bench: the scenes differ: no timing\n"); return 1; }
  ID3D11Device* d = nullptr; ID3D11DeviceContext* c = nullptr;
  if (!MakeDevice(D3D_DRIVER_TYPE_HARDWARE, &d, &c)) { std::printf("bench: no hardware device\n"); return 3; }
  ID3D11Multithread* mt = nullptr;
  c->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&mt));
  std::vector<ID3D11ShaderResourceView*> srv;
  D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 4; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  for (int i = 0; i < objs; ++i) { ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* v = nullptr; d->CreateTexture2D(&td, nullptr, &t); d->CreateShaderResourceView(t, nullptr, &v); t->Release(); srv.push_back(v); }
  D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 4096; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; ID3D11Buffer *vb = nullptr, *ib = nullptr, *cb = nullptr;
  d->CreateBuffer(&bd, nullptr, &vb); bd.BindFlags = D3D11_BIND_INDEX_BUFFER; d->CreateBuffer(&bd, nullptr, &ib);
  bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.ByteWidth = 320; d->CreateBuffer(&bd, nullptr, &cb);
  td.BindFlags = D3D11_BIND_RENDER_TARGET; td.Width = td.Height = 1; ID3D11Texture2D* rt = nullptr; ID3D11RenderTargetView* rtv = nullptr;
  d->CreateTexture2D(&td, nullptr, &rt); d->CreateRenderTargetView(rt, nullptr, &rtv); rt->Release();
  // the other thread's own resources (a presenter-like copy)
  td.Width = td.Height = 256; td.BindFlags = D3D11_BIND_SHADER_RESOURCE; ID3D11Texture2D *oa = nullptr, *ob = nullptr;
  d->CreateTexture2D(&td, nullptr, &oa); d->CreateTexture2D(&td, nullptr, &ob);
  c->OMSetRenderTargets(1, &rtv, nullptr); D3D11_VIEWPORT vp{0, 0, 1, 1, 0, 1}; c->RSSetViewports(1, &vp); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  const int draws = 44000, callsPerDraw = 10;
  uint8_t cbData[304] = {};
  blk::SetOwner(GetCurrentThreadId());
  // M: 0 protected, 1 unprotected, 2 biased
  auto frame = [&](auto modeTag, uint32_t seed) {
    constexpr int M = decltype(modeTag)::value;
    auto E = [&] { if constexpr (M == 2) blk::OwnerEnter(); };
    auto L = [&] { if constexpr (M == 2) blk::OwnerLeave(); };
    const uint32_t n = static_cast<uint32_t>(srv.size()); UINT stride = 16, off = 0;
    const double a = NowNs();
    for (int i = 0; i < draws; ++i) {
      const uint32_t h = Mix(static_cast<uint32_t>(i) ^ seed);
      ID3D11ShaderResourceView* x[2] = {srv[h % n], srv[(h >> 8) % n]}; ID3D11ShaderResourceView* y[2] = {srv[(h >> 16) % n], srv[(h * 31) % n]};
      E(); c->PSSetShaderResources(0, 2, x); L(); E(); c->PSSetShaderResources(4, 2, y); L();
      E(); c->VSSetShaderResources(0, 2, y); L(); E(); c->VSSetShaderResources(2, 2, x); L();
      cbData[0] = static_cast<uint8_t>(i); E(); c->UpdateSubresource(cb, 0, nullptr, cbData, 0, 0); L();
      E(); c->VSSetConstantBuffers(1, 1, &cb); L(); E(); c->IASetVertexBuffers(0, 1, &vb, &stride, &off); L();
      E(); c->IASetIndexBuffer(ib, DXGI_FORMAT_R16_UINT, 0); L();
      E(); c->PSSetShader(nullptr, nullptr, 0); L(); E(); c->DrawIndexed(3, 0, 0); L();
      Work();
    }
    return (NowNs() - a) / 1e6;
  };
  using P = std::integral_constant<int, 0>; using U = std::integral_constant<int, 1>; using B = std::integral_constant<int, 2>;
  SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << 2);
  std::vector<int> hzList = hzArg > 0 ? std::vector<int>{hzArg} : std::vector<int>{90, 270};
  int verdict = 0;
  for (int hz : hzList) {
    // the other thread: at hz, a copy on its own textures, under d3d11's lock (protected arm) or the biased lock
    std::atomic<int> arm{-1};   // -1 idle, 0 protected (ID3D11Multithread), 2 biased
    std::atomic<int> busy{0};   // the other thread is between reading arm and finishing (seq_cst pair with SetArm)
    std::atomic<bool> quit{false};
    // the main thread changes the arm only once the other thread is out of its previous one (protection is never
    // switched under a call of the other thread)
    auto setArm = [&](int v) { arm.store(v); while (busy.load()) _mm_pause(); };
    std::atomic<uint64_t> otherCalls{0};
    std::thread other([&] {
      SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << 4);
      HANDLE tm = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
      while (!quit.load()) {
        LARGE_INTEGER due; due.QuadPart = -static_cast<LONGLONG>(1e7 / hz);
        if (tm) { SetWaitableTimer(tm, &due, 0, nullptr, nullptr, FALSE); WaitForSingleObject(tm, 100); } else Sleep(1000 / hz);
        busy.store(1);
        const int a = arm.load();
        if (a == 0) { mt->Enter(); c->CopyResource(ob, oa); mt->Leave(); otherCalls++; }
        else if (a == 2) { blk::OtherEnter(); c->CopyResource(ob, oa); blk::OtherLeave(); otherCalls++; }
        busy.store(0);
      }
      if (tm) CloseHandle(tm);
    });
    std::vector<double> A, Bu, C;
    SetProtected(c, TRUE); frame(P{}, 1);
    for (int r = 0; r < rounds; ++r) {
      const uint32_t seed = 0x9e3779b9u * (r + 1);
      SetProtected(c, TRUE); setArm(0); const double a = frame(P{}, seed); setArm(-1); c->Flush();
      SetProtected(c, FALSE); const double u = frame(U{}, seed); c->Flush();
      blk::ResetStats(); setArm(2); const double b = frame(B{}, seed); setArm(-1); c->Flush();
      std::printf("hz %d round %d: protected+other %.2f ms, unprotected %.2f ms, biased+other %.2f ms (owner yields %llu, other enters %llu)\n",
                  hz, r + 1, a, u, b, static_cast<unsigned long long>(blk::g_ownerYields.load()),
                  static_cast<unsigned long long>(blk::g_otherEnters.load()));
      A.push_back(a); Bu.push_back(u); C.push_back(b);
    }
    // one debug round: the exclusion counter on the real stream
    blk::ResetStats(); blk::g_debug = true; SetProtected(c, FALSE); setArm(2); frame(B{}, 7); setArm(-1); blk::g_debug = false;
    const uint64_t viol = blk::g_violations.load();
    quit = true; other.join();
    std::sort(A.begin(), A.end()); std::sort(Bu.begin(), Bu.end()); std::sort(C.begin(), C.end());
    const double ma = A[A.size() / 2], mu = Bu[Bu.size() / 2], mc = C[C.size() / 2];
    const double calls = static_cast<double>(draws) * callsPerDraw;
    const double overOff = (mc - mu) * 1e6 / calls, saved = (ma - mc) * 1e6 / calls;
    const bool pass = overOff <= 1.5 && viol == 0;
    std::printf("bench hz %d median: protected %.2f, unprotected %.2f, biased %.2f ms per %.0f calls; biased - unprotected %.2f ns/call "
                "(gate <= 1.5), protected - biased %.2f ns/call; debug counter %llu; other-thread entries %llu: %s\n",
                hz, ma, mu, mc, calls, overOff, saved, static_cast<unsigned long long>(viol),
                static_cast<unsigned long long>(otherCalls.load()), pass ? "PASS" : "FAIL");
    if (!pass) verdict = 1;
  }
  for (auto* v : srv) v->Release(); vb->Release(); ib->Release(); cb->Release(); rtv->Release(); oa->Release(); ob->Release();
  if (mt) mt->Release();
  c->ClearState(); c->Release(); d->Release();
  std::printf("bench gate (scenes byte-identical, biased within 1.5 ns/call of unprotected, debug counter 0): %s\n", verdict ? "FAIL" : "PASS");
  return verdict;
}
}  // namespace

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc > 1 && std::string(argv[1]) == "--bench") {
    const int work = argc > 2 ? atoi(argv[2]) : 640, objs = argc > 3 ? atoi(argv[3]) : 16384, rounds = argc > 4 ? atoi(argv[4]) : 7;
    const int hz = argc > 5 ? atoi(argv[5]) : 0;
    return Bench(work, objs, rounds, hz);
  }
  std::printf("probe\n"); TestProbe();
  std::printf("biased\n"); TestBiased();
  std::printf("scene\n");
  TestScene(D3D_DRIVER_TYPE_WARP, "WARP");
  TestScene(D3D_DRIVER_TYPE_HARDWARE, "hardware");
  if (g_fail) { std::printf("FAIL ctx lock: %d failure(s)\n", g_fail); return 1; }
  std::printf("PASS ctx lock\n");
  return 0;
}
