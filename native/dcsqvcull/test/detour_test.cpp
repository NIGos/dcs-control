// Reproduces the 2026-10-08 hot-reload crash and checks the shipped detour page against it.
// Worker threads keep calling through the stub while the main thread rewrites the stub's target pointer with the
// loader's own WriteSlot (loader.cpp: VirtualProtect the pointer's page to PAGE_READWRITE, write, restore).
//   control: the pointer on the stub's own page (the old layout, built here): a worker must fault, or the check below
//            proves nothing;
//   shipped: allocslab::NewDetourPage (src/detour_page.h, the page alloc_slab.h installs): no fault, every worker calls
//            through it while it is rewritten and gets each target's result, the trampoline's included.
#include "../src/loader.cpp"
#include "../src/detour_page.h"

#include <cstring>
#include <memory>
#include <thread>

namespace {
int g_fail = 0;
void Check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) ++g_fail;
}

int __fastcall TargetA(int x) { return x + 1; }
int __fastcall TargetB(int x) { return x + 2; }

constexpr int kWorkers = 6;
struct Worker {
  std::atomic<long long> calls{0}, seen[3]{}, wrong{0};  // seen: x + 1, x + 2, x + 3
};
std::atomic<bool> g_stop{false};
std::atomic<long> g_faults{0};

int SafeCall(int (*fn)(int), int v) {
  __try {
    return fn(v);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_faults++;
    return -1;
  }
}

DWORD ProtectionOf(const void* p) {
  MEMORY_BASIC_INFORMATION m{};
  return VirtualQuery(p, &m, sizeof m) ? m.Protect : 0;
}

// Rewrites `slot` among the targets while the workers call `stub`, until `done(writes)` or 60 s.
template <class Done>
long long Hammer(void* stub, void** slot, void* const (&targets)[3], Worker (&w)[kWorkers], Done done) {
  g_stop = false;
  g_faults = 0;
  auto fn = reinterpret_cast<int (*)(int)>(stub);
  std::vector<std::thread> threads;
  for (int t = 0; t < kWorkers; ++t)
    threads.emplace_back([&, t] {
      while (!g_stop.load(std::memory_order_relaxed)) {
        const int got = SafeCall(fn, 10) - 11;
        if (got >= 0 && got < 3) w[t].seen[got]++;
        else w[t].wrong++;
        w[t].calls++;
      }
    });
  const ULONGLONG end = GetTickCount64() + 60000;
  long long writes = 0;
  bool written = true;
  for (; written && !done(writes) && GetTickCount64() < end; ++writes) written = WriteSlot(slot, targets[writes % 3]);
  g_stop = true;
  for (auto& x : threads) x.join();
  return written ? writes : -1;
}

// DCS's allocate stands in: its 14 first bytes, then x + 3 and the registers back.
uint8_t* FakeTarget(const uint8_t (&prologue)[14]) {
  auto* p = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
  if (!p) return nullptr;
  const uint8_t rest[] = {0x8D, 0x41, 0x03, 0x41, 0x5E, 0x5F, 0x5E, 0xC3};  // lea eax,[rcx+3]; pop r14; pop rdi; pop rsi; ret
  memcpy(p, prologue, 14);
  memcpy(p + 14, rest, sizeof rest);
  FlushInstructionCache(GetCurrentProcess(), p, 4096);
  return p;
}
}  // namespace

int main() {
  // alloc_slab.h's kPrologue: mov [rsp+10h],rbx; mov [rsp+18h],rbp; push rsi; push rdi; push r14.
  const uint8_t prologue[14] = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x56, 0x57, 0x41, 0x56};
  void* const a = reinterpret_cast<void*>(&TargetA);
  void* const b = reinterpret_cast<void*>(&TargetB);
  {
    auto* mem = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    const int32_t rel = 16 - 6;
    mem[0] = 0xFF, mem[1] = 0x25;
    memcpy(mem + 2, &rel, 4);
    void** slot = reinterpret_cast<void**>(mem + 16);
    *slot = a;
    auto w = std::make_unique<Worker[]>(kWorkers);
    const long long writes = Hammer(mem, slot, {a, b, a}, *reinterpret_cast<Worker(*)[kWorkers]>(w.get()), [](long long) { return g_faults.load() > 0; });
    printf("     old layout: %ld fault(s) within %lld writes\n", g_faults.load(), writes);
    Check(writes > 0 && g_faults.load() > 0, "control: the pointer on the stub's own page faults a worker (the 2026-10-08 crash)");
  }
  uint8_t* target = FakeTarget(prologue);
  allocslab::DetourPage* pg = target ? allocslab::NewDetourPage(target, prologue) : nullptr;
  Check(pg != nullptr, "shipped layout: the page is built");
  if (pg) {
    void** slot = allocslab::SlotOf(pg);
    Check(*slot == pg->tramp && reinterpret_cast<int (*)(int)>(static_cast<void*>(pg->stub))(10) == 13,
          "shipped layout: a new page passes through (the trampoline runs the function)");
    auto w = std::make_unique<Worker[]>(kWorkers);
    auto all = [&](long long least) {
      for (int t = 0; t < kWorkers; ++t)
        if (w[t].calls < least || w[t].seen[0] < 100 || w[t].seen[1] < 100 || w[t].seen[2] < 100) return false;
      return true;
    };
    const long long writes = Hammer(pg->stub, slot, {a, b, pg->tramp}, *reinterpret_cast<Worker(*)[kWorkers]>(w.get()),
                                    [&](long long n) { return g_faults.load() > 0 || (n >= 20000 && all(10000)); });
    long long calls = 0, wrong = 0;
    for (int t = 0; t < kWorkers; ++t) calls += w[t].calls, wrong += w[t].wrong;
    printf("     shipped layout: %lld writes, %lld calls by %d workers, %lld wrong, %ld fault(s)\n", writes, calls, kWorkers, wrong, g_faults.load());
    Check(writes >= 20000 && all(10000), "shipped layout: every worker called through the stub while it was rewritten, and reached each target");
    Check(g_faults.load() == 0 && wrong == 0, "shipped layout: never faults, always a target's result");
    Check(ProtectionOf(pg->stub) == PAGE_EXECUTE_READ && ProtectionOf(slot) == PAGE_READWRITE,
          "shipped layout: the code page stays execute-read, the pointer's page read-write");
  }
  printf("%d failure(s)\n", g_fail);
  return g_fail ? 1 : 0;
}