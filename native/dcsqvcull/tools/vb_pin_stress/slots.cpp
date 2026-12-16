// Question (2026-12-16): do free places of one size class, left by buffers released on the render thread, take the
// 720-byte buffers other threads create later? If so DCS's tree buffers could be steered to fast addresses without a
// query on its loader threads. Every query here runs on the thread that owns the immediate context. A few hundred small
// buffers per case, a new device per case, no DCS. Build line: calls.cpp.
#include <windows.h>
#include <d3d11.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>

#include "../../src/nvapi_va_min.h"

static nvva::GetHandleFn gh;
static nvva::GetVaFn gv;
static double Us() {
  LARGE_INTEGER q, f;
  QueryPerformanceCounter(&q), QueryPerformanceFrequency(&f);
  return double(q.QuadPart) * 1e6 / double(f.QuadPart);
}
struct World {
  ID3D11Device* d = nullptr;
  ID3D11DeviceContext* c = nullptr;
  ID3D11Query* q = nullptr;
  std::vector<uint8_t> bytes = std::vector<uint8_t>(65536, 7);
  World() {
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c);
    const D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
    d->CreateQuery(&qd, &q);
  }
  ~World() { q->Release(), c->Release(), d->Release(); }
  ID3D11Buffer* Make(UINT size, D3D11_USAGE u = D3D11_USAGE_IMMUTABLE, UINT bind = D3D11_BIND_VERTEX_BUFFER) {
    const D3D11_BUFFER_DESC bd{size, u, bind, u == D3D11_USAGE_DYNAMIC ? UINT(D3D11_CPU_ACCESS_WRITE) : 0u, 0, 0};
    const D3D11_SUBRESOURCE_DATA sd{bytes.data(), 0, 0};
    ID3D11Buffer* b = nullptr;
    d->CreateBuffer(&bd, &sd, &b);
    return b;
  }
  uint64_t Va(ID3D11Buffer* b) {
    nvva::Handle h = nullptr;
    uint64_t v = 0;
    return gh(d, b, &h) == 0 && gv(d, h, &v) == 0 ? v : 0;
  }
  void Idle() {  // everything so far done by the GPU
    c->End(q), c->Flush();
    while (c->GetData(q, nullptr, 0, 0) == S_FALSE) Sleep(0);
  }
  void Frames(int n) {
    for (int i = 0; i < n; ++i) Idle(), Sleep(2);
  }
};
static bool Fast(uint64_t va) { return va && (va >> 10) != ((va + 719) >> 10); }
static void Release(std::vector<ID3D11Buffer*>& v) {
  for (auto* b : v)
    if (b) b->Release();
  v.clear();
}

struct Case {
  const char* name;
  int prep;         // buffers prepared (0: control)
  int frames;       // frames between the release of the fast ones and DCS's creates
  int threads, perThread;
  int noise;        // other buffers each thread makes per billboard buffer
  UINT noiseSize;   // 0: random 16..4096
  bool releaseOnWorker;
};

static void Run(const Case& k) {
  World w;
  w.Va(w.Make(720));
  std::vector<ID3D11Buffer*> slow, fast;
  std::vector<uint64_t> freed;
  double t = Us();
  for (int i = 0; i < k.prep; ++i) {
    ID3D11Buffer* b = w.Make(720);
    const uint64_t va = w.Va(b);
    (Fast(va) ? fast : slow).push_back(b);
    if (Fast(va)) freed.push_back(va);
  }
  const double prepUs = Us() - t;
  w.Idle();
  const size_t nf = fast.size();
  if (k.releaseOnWorker) std::thread([&] { Release(fast); }).join();
  else Release(fast);
  w.Frames(k.frames);
  std::vector<std::vector<ID3D11Buffer*>> got(k.threads), other(k.threads);
  std::vector<std::thread> th;
  for (int i = 0; i < k.threads; ++i)
    th.emplace_back([&, i] {
      std::mt19937 r(i + 1);
      for (int n = 0; n < k.perThread; ++n) {
        for (int x = 0; x < k.noise; ++x) other[i].push_back(w.Make(k.noiseSize ? k.noiseSize : 16 + r() % 255 * 16));
        got[i].push_back(w.Make(720));
      }
    });
  for (auto& x : th) x.join();
  w.Idle();
  int n = 0, f = 0, reused = 0, firstMiss = -1;
  std::sort(freed.begin(), freed.end());
  for (int j = 0; j < k.perThread; ++j)
    for (auto& g : got) {
      const uint64_t va = w.Va(g[j]);
      const bool re = std::binary_search(freed.begin(), freed.end(), va);
      f += Fast(va), reused += re;
      if (!re && firstMiss < 0) firstMiss = n;
      ++n;
    }
  printf("%-44s prepared %4d (%3zu fast freed, %5.0f us): %3d of %3d on fast addresses, %3d in prepared places, first miss at %d\n", k.name, k.prep, nf,
         prepUs, f, n, reused, firstMiss);
  for (auto& g : got) Release(g);
  for (auto& o : other) Release(o);
  Release(slow);
}

// The other way (2026-12-16): the fast buffers stay held, and each tree create first releases one of them. 230 trees among
// 2,900 others of 513-768 bytes from 16 threads; flushEveryMs 0: the render thread does nothing meanwhile (as in DCS's load).
static void Held(const char* name, int flushEveryMs, int pauseUs) {
  World w;
  std::vector<ID3D11Buffer*> slow, fast, trees(3130), others(3130);
  for (int i = 0; i < 1024; ++i) {
    ID3D11Buffer* b = w.Make(720);
    (Fast(w.Va(b)) ? fast : slow).push_back(b);
  }
  w.Frames(3);
  std::vector<int> order(3130);
  for (int i = 0; i < 3130; ++i) order[i] = i < 230;
  std::mt19937 r(16);
  std::shuffle(order.begin(), order.end(), r);
  std::atomic<int> at{0}, held{0}, running{16};
  std::vector<std::thread> th;
  for (int t = 0; t < 16; ++t)
    th.emplace_back([&] {
      for (int i; (i = at.fetch_add(1)) < 3130;) {
        if (order[i]) {
          const int h = held.fetch_add(1);
          if (h < int(fast.size())) fast[h]->Release(), fast[h] = nullptr;
          trees[i] = w.Make(720);
        } else {
          others[i] = w.Make(516 + i % 64 * 4);
        }
        if (pauseUs) std::this_thread::sleep_for(std::chrono::microseconds(pauseUs));
      }
      --running;
    });
  while (flushEveryMs && running.load()) w.c->Flush(), Sleep(flushEveryMs);
  for (auto& t : th) t.join();
  int n = 0;
  for (auto* b : trees) n += b && Fast(w.Va(b));
  printf("held, one released per tree create, %-40s: %3d of 230 trees on fast addresses\n", name, n);
  Release(trees), Release(others), Release(slow), Release(fast);
}

int main() {
  auto q = reinterpret_cast<nvva::QueryFn>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"nvapi64.dll"), "nvapi_QueryInterface")));
  if (!q || reinterpret_cast<nvva::InitFn>(q(nvva::kId_Initialize))() != 0) return 2;
  gh = reinterpret_cast<nvva::GetHandleFn>(q(nvva::kId_D3D11_GetResourceHandle));
  gv = reinterpret_cast<nvva::GetVaFn>(q(nvva::kId_D3D11_GetResourceGPUVirtualAddress));
  const Case cases[] = {
      {"control, no preparation", 0, 0, 4, 50, 0, 0, false},
      {"at once", 512, 0, 4, 50, 0, 0, false},
      {"after 1 frame", 512, 1, 4, 50, 0, 0, false},
      {"after 10 frames", 512, 10, 4, 50, 0, 0, false},
      {"after 100 frames", 512, 100, 4, 50, 0, 0, false},
      {"10 frames, one thread", 512, 10, 1, 200, 0, 0, false},
      {"10 frames, freed on another thread", 512, 10, 4, 50, 0, 0, true},
      {"10 frames, 1024 prepared", 1024, 10, 4, 50, 0, 0, false},
      {"10 frames, noise random sizes x4", 1024, 10, 4, 50, 4, 0, false},
      {"10 frames, noise 768 B x1", 1024, 10, 4, 50, 1, 768, false},
      {"10 frames, noise 640 B x1", 1024, 10, 4, 50, 1, 640, false},
      {"10 frames, noise 1024 B x1", 1024, 10, 4, 50, 1, 1024, false},
  };
  for (const auto& k : cases) Run(k);
  Held("no flush meanwhile", 0, 0);
  Held("no flush meanwhile, over some seconds", 0, 10000);
  Held("a flush every ms", 1, 0);
  // Which other sizes take the free places (64 made of each kind, 256 free), and what happens when they run out.
  for (UINT size = 480; size <= 592; size += 16) {
    World w;
    w.Va(w.Make(720));
    std::vector<ID3D11Buffer*> slow, fast, x;
    std::vector<uint64_t> freed;
    for (int i = 0; i < 512; ++i) {
      ID3D11Buffer* b = w.Make(720);
      const uint64_t va = w.Va(b);
      (Fast(va) ? fast : slow).push_back(b);
      if (Fast(va)) freed.push_back(va);
    }
    w.Idle();
    Release(fast);
    w.Frames(3);
    std::sort(freed.begin(), freed.end());
    printf("size %4u takes of 64:", size);
    const struct { const char* n; D3D11_USAGE u; UINT bind; } kinds[] = {
        {"immutable VB", D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER}, {"immutable IB", D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER},
        {"default VB", D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER}, {"dynamic VB", D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER},
        {"default CB", D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER}};
    for (const auto& k : kinds) {
      int n = 0;
      for (int i = 0; i < 64; ++i) {
        ID3D11Buffer* b = w.Make(size, k.u, k.bind);
        x.push_back(b);
        n += b && std::binary_search(freed.begin(), freed.end(), w.Va(b));
      }
      printf(" %s %d,", k.n, n);
      w.Idle(), Release(x), w.Frames(3);
    }
    printf("\n");
    Release(slow);
  }
  const Case more[] = {{"more than prepared (256 places, 400 made)", 512, 10, 4, 100, 0, 0, false}, {"small preparation", 128, 10, 4, 50, 0, 0, false}};
  for (const auto& k : more) Run(k);
  // The payload's way: one call on the render thread (create, query, release, one Flush), then nothing from that thread.
  for (int ms : {0, 5, 50, 500}) {
    World w;
    double t0 = Us();
    std::vector<ID3D11Buffer*> slow, fast, all, got;
    for (int i = 0; i < 1024; ++i) all.push_back(w.Make(720));
    const double t1 = Us();
    std::vector<uint64_t> freed;
    for (auto* b : all) {
      const uint64_t va = w.Va(b);
      (Fast(va) ? fast : slow).push_back(b);
      if (Fast(va)) freed.push_back(va);
    }
    const double t2 = Us();
    Release(fast);
    w.c->Flush();
    const double t3 = Us();
    Sleep(ms);
    std::thread([&] { for (int i = 0; i < 300; ++i) got.push_back(w.Make(720)); }).join();
    std::sort(freed.begin(), freed.end());
    int f = 0, re = 0;
    for (auto* b : got) {
      const uint64_t va = w.Va(b);
      f += Fast(va), re += std::binary_search(freed.begin(), freed.end(), va);
    }
    const double t4 = Us();
    for (auto* b : slow) w.Va(b);
    printf("one call, %3d ms later: %3d of 300 fast, %3d in prepared places; 1024 creates %.0f us, first queries %.0f us, release + flush %.0f us, a warm query %.2f us\n",
           ms, f, re, t1 - t0, t2 - t1, t3 - t2, (Us() - t4) / double(slow.size()));
    Release(got), Release(slow);
  }
  return 0;
}
