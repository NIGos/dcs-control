// [D3D] PayloadLean (2026-12-14, config.inc kPl*): each part against the code it replaces.
//   1 kPlBusy: the threads inside the context hooks. A parked thread is counted on its lane, on the shared count (more
//     threads than lanes), nested, and when the key changes while it is inside; fixation depth's own uninstall wait does
//     not return while a hook is parked inside. A drain that forgets the lanes is run on the same scene and must miss
//     the thread (the scene can fail). A stress run: hooks that use an object while a drain stops them and takes it.
// QV_PLEAN_ONLY=1: only these. QV_PLEAN_PERF=1: ns per call, old and new.
// QV_PAYLOAD_LEAN=1 (test_main.cpp): the whole suite on the PayloadLean=1 paths.
#pragma once

namespace pleantest {

uint32_t g_rng = 0x7f4a7c15u;
uint32_t Next() {
  g_rng ^= g_rng << 13, g_rng ^= g_rng >> 17, g_rng ^= g_rng << 5;
  return g_rng;
}

// ==== 1: the threads inside the hooks ================================================================================
// Threads parked inside a hook until told to go.
struct Parked {
  std::atomic<int> inside{0};
  std::atomic<bool> go{false};
  std::vector<std::thread> th;
  template <class F>
  void Add(F enter) {  // enter(park): counts itself in, calls park(), leaves
    th.emplace_back([this, enter] {
      enter([this] {
        inside.fetch_add(1);
        while (!go.load()) Sleep(0);
      });
    });
  }
  void WaitInside(int n) {
    while (inside.load() < n) Sleep(0);
  }
  void Release() {
    go = true;
    for (auto& t : th) t.join();
    th.clear();
    inside = 0, go = false;
  }
};

void BusyParkedTests() {
  static qvbusy::InFlight f;
  Parked p;
  // one thread on a lane, one on the shared count, one three deep
  p.Add([&](auto park) { qvbusy::Scope s(f, true); park(); });
  p.WaitInside(1);
  const bool onLane = f.shared.load() == 0 && f.Count() == 1;
  // the drain of the old code (the shared count alone) on the new code's hook: it must miss the thread, or this scene
  // proves nothing
  const bool wrongDrainMisses = f.shared.load() == 0;
  p.Add([&](auto park) { qvbusy::Scope s(f, false); park(); });
  p.WaitInside(2);
  const bool both = f.shared.load() == 1 && f.Count() == 2;
  p.Add([&](auto park) {
    qvbusy::Scope a(f, true);
    qvbusy::Scope b(f, false);  // the key went off between two nested hooks, and on again
    qvbusy::Scope c(f, true);
    park();
  });
  p.WaitInside(3);
  const bool nested = f.Count() == 5;
  p.Release();
  const bool empty = f.Count() == 0 && f.shared.load() == 0;
  // more threads than lanes, all inside at once
  constexpr int kMany = qvbusy::kLanes + 6;
  for (int i = 0; i < kMany; ++i) p.Add([&](auto park) { qvbusy::Scope s(f, true); park(); });
  p.WaitInside(kMany);
  const bool many = f.Count() == kMany && f.shared.load() >= 6;
  p.Release();
  Check(onLane && both && nested && empty && many && f.Count() == 0 && f.shared.load() == 0,
        "payload lean (busy): a thread parked inside a hook is counted on its lane, on the shared count, nested across "
        "a key change and beyond the lanes; the count is 0 when all have left");
  Check(wrongDrainMisses, "payload lean (busy): the same scene fails a drain that reads only the old shared count");
}

// Fixation depth's own count and wait, both arms, the key changed while the hook is inside.
void BusyUninstallTests() {
  namespace fd = ::fixdepth;
  const uint32_t lean0 = g_payloadLean.load();
  const bool ok0 = fd::g_rearmOk.load();
  bool held = true, left = true, flag = true;
  for (int mode = 0; mode < 4; ++mode) {
    SetPayloadLean(mode & 1 ? kPlBusy : 0);
    fd::g_rearmOk = true;
    Parked p;
    p.Add([&](auto park) { fd::HookBusy busy; park(); });
    p.WaitInside(1);
    if (mode & 2) SetPayloadLean(mode & 1 ? 0 : kPlBusy);
    held = held && !fd::StopRearmsAndWait(5);
    flag = flag && !fd::g_rearmOk.load();
    p.Release();
    left = left && fd::StopRearmsAndWait(200);
  }
  fd::g_rearmOk = ok0;
  g_payloadLean = lean0;
  Check(held && left && flag,
        "payload lean (busy): fixation depth's uninstall wait does not pass a thread parked inside a hook and passes "
        "once it left, key off, on and changed meanwhile");
}

// Hooks as ours are built (count in, read the stop flag, use an object) against the drain (stop, wait for 0, take the
// object away). Returns how many uses came after the object was taken.
uint64_t BusyStress(bool lanes, bool flush, int rounds) {
  static qvbusy::InFlight f;
  static std::atomic<bool> ok, alive;
  ok = false, alive = false;
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> late{0};
  std::vector<std::thread> th;
  for (int t = 0; t < 3; ++t)
    th.emplace_back([&] {
      uint64_t bad = 0;
      while (!stop.load(std::memory_order_relaxed)) {
        {
          qvbusy::Scope s(f, lanes);
          if (ok.load(std::memory_order_acquire) && !alive.load(std::memory_order_acquire)) ++bad;
        }
        for (int i = 0; i < 4; ++i) _mm_pause();  // outside a hook most of the time, as DCS: the drain finds its 0
      }
      late.fetch_add(bad);
    });
  for (int r = 0; r < rounds; ++r) {
    alive = true;
    ok = true;
    for (int i = 0; i < 40 + static_cast<int>(Next() % 60); ++i) _mm_pause();
    ok = false;  // D1
    while (f.Count(flush) != 0) _mm_pause();
    alive = false;  // the hooks' object is gone
    for (int i = 0; i < 20; ++i) _mm_pause();
  }
  stop = true;
  for (auto& t : th) t.join();
  return late.load();
}
void BusyStressTests() {
  const uint64_t shared = BusyStress(false, true, 4000), lane = BusyStress(true, true, 20000);
  const uint64_t noFlush = BusyStress(true, false, 20000);  // shown only: what the interrupt in Count() prevents
  printf("  (busy stress: uses after the drain: shared count %llu, lanes %llu, lanes without the interrupt %llu)\n",
         static_cast<unsigned long long>(shared), static_cast<unsigned long long>(lane),
         static_cast<unsigned long long>(noFlush));
  Check(shared == 0 && lane == 0,
        "payload lean (busy): 3 threads entering and leaving against 20000 drains: no use of the object after a drain");
}

// ==== costs ==========================================================================================================
double NsPer(uint64_t ticks, uint64_t n) {
  const double hz = ::fixdepth::ckipd::TscPerSec();
  return n && hz > 0 ? static_cast<double>(ticks) * 1e9 / hz / static_cast<double>(n) : 0;
}
// one(lean): ns per call; the median of 9 interleaved runs of each arm.
template <class F>
void PerfLine(const char* what, F one) {
  std::vector<double> o, n;
  for (int r = 0; r < 9; ++r) o.push_back(one(false)), n.push_back(one(true));
  std::sort(o.begin(), o.end()), std::sort(n.begin(), n.end());
  printf("%-72s old %8.2f ns  new %8.2f ns  (%+.2f ns)\n", what, o[4], n[4], n[4] - o[4]);
}

void PerfBusy() {
  PerfLine("a hook's count in and out (fixation depth HookBusy)", [](bool lean) {
    SetPayloadLean(lean ? kPlBusy : 0);
    constexpr int kN = 5000000;
    const uint64_t t0 = __rdtsc();
    for (int i = 0; i < kN; ++i) ::fixdepth::HookBusy busy;
    return NsPer(__rdtsc() - t0, kN);
  });
}

void Perf() {
  printf("-- payload lean: costs (median of 9 interleaved runs) --\n");
  const uint32_t lean0 = g_payloadLean.load();
  PerfBusy();
  g_payloadLean = lean0;
}

void Run() {
  printf("-- payload lean ([D3D] PayloadLean) --\n");
  // The test threads take lanes from the first on, whatever earlier groups used: no other thread is inside a hook now,
  // and the test threads leave their lanes balanced.
  const int lanes0 = qvbusy::g_laneNext.load();
  for (auto* t : {&BusyUninstallTests, &BusyStressTests, &BusyParkedTests}) {
    qvbusy::g_laneNext = 0;
    t();
  }
  qvbusy::g_laneNext = lanes0;
}

}  // namespace pleantest
