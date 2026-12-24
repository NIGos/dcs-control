// [D3D] PayloadLean (2026-12-14, config.inc kPl*): each part against the code it replaces.
//   1 kPlBusy: the threads inside the context hooks. A parked thread is counted on its lane, on the shared count (more
//     threads than lanes), nested, and when the key changes while it is inside; fixation depth's own uninstall wait does
//     not return while a hook is parked inside. A drain that forgets the lanes is run on the same scene and must miss
//     the thread (the scene can fail). A stress run: hooks that use an object while a drain stops them and takes it.
//   2 kPlPrefetch: the segment's material check gives the same answers with the prefetch off and on.
//   4 kPlObserver: the G-buffer observer still queues the shaders of passes 1 and 2 and counts every selection while the
//     suite measures; outside that it does not read an item of another pass.
//   8 kPlEvents: an event whose reset was skipped is unset (random sequences against the event itself, a SetEvent still
//     under way at the reset); no wake-up lost over many armed, started and timed jobs while the key changes; the
//     helpers' events are set for queued helpers; the pool's Wait never returns early on a done event left set.
//  32 kPlGuard: the empty items guard's hooks (an upload of DCS's parked in one): its uninstall does not pass the thread.
//     What the watch does with a thread inside while it takes a buffer: empty_item_skip_test.h ChainBesideHook.
// QV_PLEAN_ONLY=1: only these. QV_PLEAN_PERF=1: ns per call, old and new.
// QV_PAYLOAD_LEAN=n (test_main.cpp): the whole suite on the PayloadLean=n paths.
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
  const bool stop0 = fd::g_fault.Stopped();
  bool held = true, left = true, flag = true;
  for (int mode = 0; mode < 4; ++mode) {
    SetPayloadLean(mode & 1 ? kPlBusy : 0);
    fd::g_fault.SetStop(false);
    Parked p;
    p.Add([&](auto park) { fd::HookBusy busy; park(); });
    p.WaitInside(1);
    if (mode & 2) SetPayloadLean(mode & 1 ? 0 : kPlBusy);
    held = held && !fd::StopRearmsAndWait(5);
    flag = flag && fd::g_fault.Stopped();
    p.Release();
    left = left && fd::StopRearmsAndWait(200);
  }
  fd::g_fault.SetStop(stop0);
  g_payloadLean = lean0;
  Check(held && left && flag,
        "payload lean (busy): fixation depth's uninstall wait does not pass a thread parked inside a hook and passes "
        "once it left, key off, on and changed meanwhile");
}

// The cockpit's eye distance: its stop waits for both counts, the uploads' (a lane or the shared count) and the other paths'.
void BusyCockpitTests() {
  namespace ck = ::fixdepth::ckipd;
  const uint32_t lean0 = g_payloadLean.load();
  const uint32_t hooks0 = g_hookLean.load();
  SetHookLean(0);  // PayloadLean alone decides, as in 0.8: the app writes no HookLean
  SetPayloadLean(kPlBusy);
  const uint64_t lane0 = ck::g_upBusy.Entered();
  ck::OnUploadSeh(nullptr, 0, nullptr, nullptr, false);
  const bool onLane = ck::g_upBusy.Entered() == lane0 + 1;
  SetPayloadLean(0);
  ck::OnUploadSeh(nullptr, 0, nullptr, nullptr, false);
  Check(onLane && ck::g_upBusy.Entered() == lane0 + 1, "payload lean (busy): the eye distance's uploads count on a lane with PayloadLean alone, HookLean off");
  const bool clear0 = ck::NoneInside();
  bool held = true, left = true;
  for (int mode = 0; mode < 4; ++mode) {
    SetPayloadLean(mode & 1 ? kPlBusy : 0);
    Parked p;
    p.Add([&](auto park) { qvbusy::Scope s(ck::g_upBusy, PayloadLean(kPlBusy)); park(); });
    p.WaitInside(1);
    if (mode & 2) SetPayloadLean(mode & 1 ? 0 : kPlBusy);
    held = held && !ck::NoneInside();
    p.Release();
    left = left && ck::NoneInside();
  }
  g_payloadLean = lean0;
  g_hookLean = hooks0;
  ck::g_busy.fetch_add(1);
  const bool other = !ck::NoneInside();
  ck::g_busy.fetch_sub(1);
  Check(clear0 && held && left && other && ck::NoneInside(),
        "payload lean (busy): the cockpit eye distance's stop does not pass a thread inside an upload, key off, on and "
        "changed meanwhile, nor one inside its other paths");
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

// ==== 2: the material check prefetch ==============================================================================================
// A job with kMats materials and one segment over all of them.
struct MatRig {
  static constexpr uint32_t kMats = 600;
  gbrec::Env env;
  gbrec::Job* j = gbrec::NewJob();
  std::vector<uint8_t> mats;
  static constexpr size_t kMatBytes = 0x400;
  uint8_t* Mat(uint32_t i) { return mats.data() + i * kMatBytes; }
  MatRig() {
    if (!j) return;
    mats.resize(kMats * kMatBytes);
    for (auto& b : mats) b = static_cast<uint8_t>(Next());
    j->env = &env;
    for (uint32_t i = 0; i < kMats; ++i) {
      gbrec::MatRec& m = j->mats[i];
      m = gbrec::MatRec{};
      m.mat = Mat((i * 7u) % kMats);  // not in memory order
      m.guard[0] = (uint64_t{Next()} << 32 | Next()) & (uint64_t{Next()} << 32 | Next());
      m.guard[1] = Next() & 0xfff;    // kCbLen: 76 dwords
      if (i % 5 == 0) m.guard[0] = m.guard[1] = 0;
      memcpy(m.cb, m.mat + gbrec::kCbOff, gbrec::kCbLen);
      j->segMats[i] = i;
    }
  }
  ~MatRig() { gbrec::FreeJob(j); }
};
void MatPrefetchTests() {
  MatRig r;
  if (!r.j) {
    Check(false, "payload lean (prefetch): the material rig's job");
    return;
  }
  int cases = 0, same = 0, guards = 0;
  for (int n = 0; n < 400; ++n) {
    gbrec::Seg s{};
    s.matFirst = Next() % MatRig::kMats;
    s.matEnd = (std::min)(s.matFirst + Next() % 40, MatRig::kMats);
    uint8_t* at = nullptr;
    if (n % 3 == 0 && s.matEnd > s.matFirst) {  // one constant changed, guarded or not
      at = r.j->mats[s.matFirst + Next() % (s.matEnd - s.matFirst)].mat + gbrec::kCbOff + Next() % gbrec::kCbLen;
      *at ^= 0x55;
    }
    int why[2];
    for (int arm = 0; arm < 2; ++arm) {
      SetPayloadLean(arm ? kPlPrefetch : 0);
      why[arm] = gbrec::CheckSegmentRaw(*r.j, s);
    }
    if (at) *at ^= 0x55;
    ++cases, same += why[0] == why[1], guards += why[0] == gbrec::kSGuard;
  }
  printf("  (material checks: %d of %d equal, %d with a changed guard)\n", same, cases, guards);
  Check(same == cases && guards > 0 && guards < cases,
        "payload lean (prefetch): the segment's material check gives the same answers off and on");
}

// ==== 4: the G-buffer observer =======================================================================================
namespace si = ::shadowinst;
struct ObserverRig {  // the observer collecting, on fake items (small_rt2_test.h)
  void* const mv0 = si::g_modelVtbl;
  void* const sv0 = si::g_shaderVtbl;
  const bool selOk0 = si::g_selOk, dst0 = si::g_deviceSingleThreaded, cgb0 = si::g_collectGb.load(),
             stop0 = si::g_stop.load(), tc0 = si::g_texCountOn.load();
  const uint32_t lean0 = g_payloadLean.load();
  uint8_t shaderVt[64] = {};
  ObserverRig() {
    si::g_modelVtbl = srt2test::g_fakeModelVtbl, si::g_shaderVtbl = shaderVt;
    si::g_selOk = true, si::g_deviceSingleThreaded = false, si::g_stop = false, si::g_texCountOn = false;
    si::g_collectGb = true;
  }
  ~ObserverRig() {
    si::g_modelVtbl = mv0, si::g_shaderVtbl = sv0;
    si::g_selOk = selOk0, si::g_deviceSingleThreaded = dst0, si::g_stop = stop0, si::g_texCountOn = tc0;
    si::g_collectGb = cgb0, si::g_selCounting = false;
    si::SelReset();
    g_payloadLean = lean0;
  }
};
bool ObserveFaults(uint8_t* r) {
  __try {
    si::GbObserver(r, nullptr);
    return false;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    // the scope's leave did not run
    if (si::ObsLane* l = SmallRt(kSr2ObsLane) ? si::ObsLaneOfThread() : nullptr)
      si::LaneAdd<uint64_t>(l->exit, 1);
    else
      si::g_inObserver.fetch_sub(1);
    return true;
  }
}
void ObserverLeanTests() {
  ObserverRig rig;
  // While the suite measures: the same counts as the old code, over all passes but 1 and 2 (these queue compiles).
  srt2test::SelRef got[2];
  for (int arm = 0; arm < 2; ++arm) {
    SetPayloadLean(arm ? kPlObserver : 0);
    si::SelReset();
    si::g_selCounting = true;
    uint32_t seed = 0x51ed270bu;
    srt2test::FakeItem f;
    f.Init(srt2test::g_fakeModelVtbl);
    for (int k = 0; k < 20000; ++k) {
      seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
      const uint32_t p = (seed >> 16) % 18;
      f.Set(p == 1 || p == 2 ? 3 : p, seed);
      si::GbObserver(f.r, nullptr);
    }
    got[arm] = srt2test::Counted();
  }
  uint64_t total = got[0].other;
  for (uint64_t c : got[0].cell) total += c;
  // Not measuring: nothing counted, and the item of another pass is not touched (its pointer is not readable).
  si::g_selCounting = false;
  si::SelReset();
  srt2test::FakeItem f;
  f.Init(srt2test::g_fakeModelVtbl);
  f.Set(8, 0x55);
  SetPayloadLean(kPlObserver);
  si::GbObserver(f.r, nullptr);
  const bool notCounted = si::SelCount(8, 0, 0) + si::SelOtherCount() == 0 && srt2test::Counted().cell == srt2test::SelRef().cell;
  *reinterpret_cast<uintptr_t*>(f.r + 0x10) = 0x10;
  const bool leftEarly = !ObserveFaults(f.r);
  SetPayloadLean(0);
  const bool sceneFails = ObserveFaults(f.r);  // the old code reads it: the check above can fail
  Check(got[0].cell == got[1].cell && got[0].other == got[1].other && total == 20000 && notCounted && leftEarly &&
            sceneFails && si::ObsLanesInFlight() == 0 && si::g_inObserver.load() == 0,
        "payload lean (observer): the suite's selection counts are the old ones while it measures; outside, an item of "
        "another pass is neither counted nor read");
  // Passes 1 and 2 still collect a new shader once, other passes never (the snapshot of these fakes is refused).
  const uint32_t seen0 = si::g_seenGb.load(), rej0 = si::g_rejectedGb.load();
  size_t log0;
  {
    std::lock_guard<std::mutex> lock(si::g_mutex);
    log0 = si::g_rejectLog.size();
  }
  bool collected = true;
  alignas(16) static uint8_t sh[2][3][0x200];
  memset(sh, 0, sizeof(sh));
  for (int arm = 0; arm < 2; ++arm) {
    SetPayloadLean(arm ? kPlObserver : 0);
    for (uint32_t pass = 1; pass <= 3; ++pass) {
      uint8_t* s = sh[arm][pass - 1];
      *reinterpret_cast<void**>(s) = rig.shaderVt;
      srt2test::FakeItem it;
      it.Init(srt2test::g_fakeModelVtbl);
      it.Set(pass, 0);
      *reinterpret_cast<uint8_t**>(it.mat + 0x30) = s;
      const uint32_t before = si::g_seenGb.load();
      si::GbObserver(it.r, nullptr);
      si::GbObserver(it.r, nullptr);
      collected = collected && si::g_seenGb.load() - before == (pass <= 2 ? 1u : 0u);
    }
  }
  {
    std::lock_guard<std::mutex> lock(si::g_mutex);
    if (si::g_rejectLog.size() > log0) si::g_rejectLog.resize(log0);
    for (auto& set : si::g_seenSetGb)
      for (auto& arm : sh)
        for (auto& s : arm)
          if (set.load() == s) set.store(si::TexTomb());
  }
  collected = collected && si::g_rejectedGb.load() - rej0 == 4;
  si::g_seenGb = seen0, si::g_rejectedGb = rej0;
  Check(collected, "payload lean (observer): passes 1 and 2 collect a new shader once, pass 3 none, key off and on");
}

// ==== 8: the recorders' events =======================================================================================
bool IsSet(HANDLE h) { return WaitForSingleObject(h, 0) == WAIT_OBJECT_0; }  // auto-reset: takes it

void EventMarkTests() {
  // Random sets, takes and arms; the key changes at random. After an arm the event must be unset, reset or skipped.
  HANDLE h = CreateEventW(nullptr, FALSE, FALSE, nullptr), man = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  defrec::EventMark m, mm;
  int arms = 0, skips = 0, bad = 0;
  for (int k = 0; k < 60000; ++k) {
    SetPayloadLean(Next() % 8 ? kPlEvents : 0);
    switch (Next() % 4) {
      case 0: defrec::Signal(h, m); break;
      case 1: defrec::WaitMarked(h, m, 0); break;
      case 2: if (Next() % 4 == 0) defrec::Signal(man, mm); break;
      default:
        ++arms;
        skips += !defrec::ResetAtArm(h, m);
        skips += !defrec::ResetAtArm(man, mm);
        bad += IsSet(h) + IsSet(man);
    }
  }
  // A SetEvent still under way while the next job is armed (a start that raced the worker's time-out): it lands later,
  // that job's worker takes it, and the next start stays set. The arm after must reset.
  SetPayloadLean(0);
  defrec::ResetAtArm(h, m);
  SetPayloadLean(kPlEvents);
  m.begun.fetch_add(1);  // Signal, stopped before its SetEvent
  const bool reset1 = defrec::ResetAtArm(h, m);
  SetEvent(h);
  m.ended.fetch_add(1);
  const bool took = defrec::WaitMarked(h, m, 0) == WAIT_OBJECT_0;
  defrec::Signal(h, m);
  const bool reset2 = defrec::ResetAtArm(h, m);
  const bool unset = !IsSet(h);
  const bool quiet = !defrec::ResetAtArm(h, m);  // and nothing happened since: skipped
  printf("  (event marks: %d arms, %d resets skipped, %d left set)\n", arms, skips, bad);
  Check(bad == 0 && skips > 0 && skips < 2 * arms && reset1 && took && reset2 && unset && quiet,
        "payload lean (events): after an arm the event is unset whether its reset was made or skipped, also with a "
        "SetEvent under way at the arm before");
  CloseHandle(h);
  CloseHandle(man);
}

// Arm / start / job as the recorders do it, the waiter sometimes giving up first; a lost wake-up shows as a job that
// neither ran nor was given up, or as a wait that ran to its bound.
void EventHandshakeTests() {
  HANDLE start = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  defrec::EventMark mark;
  enum { kIdle, kArmed, kRun, kAbort };
  std::atomic<int> state{kIdle}, arm{0}, done{0};
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> ran{0}, gaveUp{0}, lost{0};
  std::thread worker([&] {
    for (int seen = 0; !stop.load();) {
      const int a = arm.load();
      if (a == seen) {
        _mm_pause();
        continue;
      }
      seen = a;
      const DWORD r = defrec::WaitMarked(start, mark, a % 16 == 0 ? 0 : 5000);  // JobMain's two waits
      int st = kArmed;
      if (state.compare_exchange_strong(st, kAbort))
        ++(a % 16 == 0 ? gaveUp : lost);
      else if (r != WAIT_OBJECT_0 && defrec::WaitMarked(start, mark, 5000) != WAIT_OBJECT_0)
        ++lost;
      else
        ++ran;
      done = a;
    }
  });
  int resets = 0;
  uint64_t started = 0;
  constexpr int kJobs = 30000;
  for (int k = 1; k <= kJobs; ++k) {
    SetPayloadLean(Next() % 16 ? kPlEvents : 0);
    resets += defrec::ResetAtArm(start, mark);
    state = kArmed;
    arm = k;
    for (uint32_t i = Next() % 200; i; --i) _mm_pause();
    int st = kArmed;
    if (state.compare_exchange_strong(st, kRun)) ++started, defrec::Signal(start, mark);
    while (done.load() != k) _mm_pause();
  }
  stop = true;
  worker.join();
  printf("  (event handshake: %d jobs, %llu ran, %llu given up, %d resets)\n", kJobs,
         static_cast<unsigned long long>(ran.load()), static_cast<unsigned long long>(gaveUp.load()), resets);
  Check(lost == 0 && ran == started && ran + gaveUp == kJobs && resets < kJobs / 2,
        "payload lean (events): 30000 armed jobs: every started one wakes its worker, none is woken by a start before "
        "its own, with the resets skipped, made and the key changing");
  CloseHandle(start);
}

void HelperEventTests() {
  bool ok = true;
  for (const bool lean : {false, true})
    for (uint32_t helpers = 0; helpers < 3; ++helpers)
      for (const bool all : {false, true}) {
        SetPayloadLean(lean ? kPlEvents : 0);
        shrec::Job* s = shrec::NewJob();
        gbrec::Job* g = gbrec::NewJob();
        ok = ok && s && g;
        if (s && g) {
          s->helpers = g->helpers = helpers;
          shrec::ReleaseHelpers(*s, all);
          gbrec::ReleaseHelpers(*g, all);
          const bool every = all || !lean;
          ok = ok && s->preState.load() == shrec::kGoAbort && s->recPhase.load() == shrec::kRpEnd &&
               g->preState.load() == gbrec::kGoAbort && g->recState.load() == gbrec::kGoAbort;
          ok = ok && IsSet(s->preGo) == (every || helpers) && IsSet(g->preGo) == (every || helpers) &&
               IsSet(g->recGo) == (every || helpers);
          for (uint32_t t = 1; t < static_cast<uint32_t>(shrec::kThreads); ++t)
            ok = ok && IsSet(s->helperGo[t]) == (every || t <= helpers);
          shrec::ResetEvents(*s);
          ok = ok && !IsSet(s->preGo) && !IsSet(s->start) && !IsSet(s->go);
        }
        shrec::FreeJob(s);
        gbrec::FreeJob(g);
      }
  Check(ok, "payload lean (events): the end of a job wakes every queued helper (shutdown: all), and the next arm "
            "leaves every event unset");
}

struct SlowJob {
  int spins;
  std::atomic<int> ended{0};
};
bool SlowJobFn(defrec::Worker&, void* u) {
  auto* s = static_cast<SlowJob*>(u);
  for (int i = 0; i < s->spins; ++i) _mm_pause();
  s->ended.fetch_add(1);
  return false;  // no list
}
void PoolWaitTests() {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  if (!srt2test::MakeWarp(&dev, &ctx)) {
    QvSkip("payload lean (events): no WARP device\n");
    return;
  }
  defrec::Pool pool;
  defrec::PoolConfig pc;
  pc.workers = 3;
  pc.spinUs = 0;  // straight to the done events
  pc.name = "payload lean test";
  bool ok = pool.Start(dev, pc);
  for (int round = 0; ok && round < 3000; ++round) {
    SetPayloadLean(Next() % 8 ? kPlEvents : 0);
    SlowJob jobs[3];
    for (int w = 0; w < 3; ++w) {
      jobs[w].spins = static_cast<int>(Next() % 2000);
      ok = ok && pool.Submit(w, &SlowJobFn, &jobs[w], nullptr);
    }
    pool.Wait(60000);
    for (int w = 0; w < 3; ++w) ok = ok && !pool.Busy(w) && jobs[w].ended.load() == 1;
  }
  ok = ok && pool.timeouts() == 0;
  pool.Stop();
  ctx->Release();
  dev->Release();
  Check(ok, "payload lean (events): the pool's Wait returns once every job ended, with the done events left set from "
            "the jobs before (3000 rounds of 3 workers)");
}

// ==== 32: the empty items guard's hooks ================================================================================
Parked* g_parkIn = nullptr;
bool __fastcall ParkedUpdate(void*, uint32_t, const void*, int32_t) {  // DCS's function, called inside the hook
  if (g_parkIn) {
    g_parkIn->inside.fetch_add(1);
    while (!g_parkIn->go.load()) Sleep(0);
  }
  return true;
}
void GuardParkedTests() {
  const auto sb = eiguard::g_sbUpdate;
  const uint32_t lean0 = g_payloadLean.load();
  eiguard::g_sbUpdate = &ParkedUpdate;
  bool held = true, left = true, lane = true;
  for (int mode = 0; mode < 4; ++mode) {
    SetPayloadLean(mode & 1 ? kPlGuard : 0);
    Parked p;
    g_parkIn = &p;
    alignas(16) static uint8_t obj[256] = {};
    p.th.emplace_back([] { eiguard::SbUpdate(obj, 0, obj, 4); });
    p.WaitInside(1);
    lane = lane && eiguard::g_inHook.shared.load() == (mode & 1 ? 0 : 1);
    if (mode & 2) SetPayloadLean(mode & 1 ? 0 : kPlGuard);
    held = held && !eiguard::Uninstall(5);
    p.Release();
    left = left && eiguard::Uninstall(200);
  }
  g_parkIn = nullptr;
  eiguard::g_sbUpdate = sb;
  g_payloadLean = lean0;
  Check(held && left && lane, "payload lean (guard): the empty items guard's uninstall does not pass a thread inside an upload and passes once it left, key "
                              "off, on and changed meanwhile");
}

// ==== costs ==========================================================================================================
double NsPer(uint64_t ticks, uint64_t n) {
  const double hz = ::fixdepth::ckipd::TscPerSec();
  return n && hz > 0 ? static_cast<double>(ticks) * 1e9 / hz / static_cast<double>(n) : 0;
}
// one(lean): ns per call. 21 rounds of old, new and old again (the A/A arm) in a rotating order; medians of the arms and
// of the differences within a round, with the differences' quartiles: a saving counts when it clears the A/A line.
template <class F>
void PerfLine(const char* what, F one) {
  std::vector<double> o, n, d, aa;
  for (int r = 0; r < 21; ++r) {
    double v[3]{};  // old, new, old again
    for (int k = 0; k < 3; ++k) {
      const int arm = (k + r) % 3;
      v[arm] = one(arm == 1);
    }
    o.push_back(v[0]), n.push_back(v[1]), d.push_back(v[1] - v[0]), aa.push_back(v[2] - v[0]);
  }
  for (auto* v : {&o, &n, &d, &aa}) std::sort(v->begin(), v->end());
  printf("%-72s old %8.2f  new %8.2f  new-old %+7.2f [%+.2f, %+.2f]  A/A %+7.2f [%+.2f, %+.2f] ns\n", what, o[10], n[10],
         d[10], d[5], d[15], aa[10], aa[5], aa[15]);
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

// Cold: the caches flushed before each pass over the data (the checks run once a frame on what others wrote).
void PerfPrefetch() {
  MatRig r;
  if (!r.j) return;
  for (const bool cold : {true, false}) {
    PerfLine(cold ? "segment material check per material, caches flushed" : "segment material check per material, warm", [&](bool lean) {
      SetPayloadLean(lean ? kPlPrefetch : 0);
      if (cold) rtlean::FlushCaches();
      gbrec::Seg s{};
      s.matEnd = MatRig::kMats;
      const uint64_t t0 = __rdtsc();
      gbrec::CheckSegmentRaw(*r.j, s);
      return NsPer(__rdtsc() - t0, MatRig::kMats);
    });
  }
}

void PerfObserver() {
  ObserverRig rig;
  srt2test::FakeItem f;
  f.Init(srt2test::g_fakeModelVtbl);
  for (const uint32_t pass : {8u, 1u}) {
    f.Set(pass, 0x55);  // no shader: pass 1 ends in Observe at once
    PerfLine(pass == 1 ? "GbObserver, an item of the G-buffer pass" : "GbObserver, an item of another pass", [&](bool lean) {
      SetPayloadLean(lean ? kPlObserver : 0);
      constexpr int kN = 2000000;
      const uint64_t t0 = __rdtsc();
      for (int i = 0; i < kN; ++i) si::GbObserver(f.r, nullptr);
      return NsPer(__rdtsc() - t0, kN);
    });
  }
}

void PerfEvents() {
  shrec::Job* s = shrec::NewJob();
  if (!s) return;
  PerfLine("shadow job: arm, start taken, end; no helper (render thread and worker)", [&](bool lean) {
    SetPayloadLean(lean ? kPlEvents : 0);
    constexpr int kN = 20000;
    const uint64_t t0 = __rdtsc();
    for (int i = 0; i < kN; ++i) {
      shrec::ResetEvents(*s);
      s->preState = shrec::kGoWait;
      defrec::Signal(s->start, s->startMark);
      defrec::WaitMarked(s->start, s->startMark, 0);
      shrec::ReleaseHelpers(*s);
    }
    return NsPer(__rdtsc() - t0, kN);
  });
  shrec::FreeJob(s);
}

void PerfGuard() {
  const auto sb = eiguard::g_sbUpdate;
  eiguard::g_sbUpdate = &ParkedUpdate;
  alignas(16) static uint8_t obj[256] = {};
  PerfLine("empty items guard: an update of a buffer nobody watches, the whole hook", [](bool lean) {
    SetPayloadLean(lean ? kPlGuard : 0);
    constexpr int kN = 3000000;
    const uint64_t t0 = __rdtsc();
    for (int i = 0; i < kN; ++i) eiguard::SbUpdate(obj, 0, obj, 4);
    return NsPer(__rdtsc() - t0, kN);
  });
  eiguard::g_sbUpdate = sb;
}

void Perf() {
  printf("-- payload lean: costs (medians of 21 interleaved rounds, quartiles in brackets) --\n");
  const uint32_t lean0 = g_payloadLean.load();
  PerfBusy();
  PerfPrefetch();
  PerfObserver();
  PerfEvents();
  PerfGuard();
  g_payloadLean = lean0;
}

void KeyTests() {
  Check(PayloadLeanBits(0) == 0 && PayloadLeanBits(1) == kPlAll && PayloadLeanBits(2) == (kPlAll | kPlOneCheck) && PayloadLeanBits(3) == kPlSet3 &&
            PayloadLeanBits(255) == kPlSet3 && PayloadLeanBits(256) == 0 && PayloadLeanBits(256 + kPlGuard) == kPlGuard && PayloadLeanBits(256 + kPlSet3) == kPlSet3,
        "payload lean: the key's values and the parts they stand for");
}

void Run() {
  printf("-- payload lean ([D3D] PayloadLean) --\n");
  // The test threads take lanes from the first on, whatever earlier groups used: no other thread is inside a hook now,
  // and the test threads leave their lanes balanced.
  const int lanes0 = qvbusy::g_laneNext.load();
  for (auto* t : {&BusyUninstallTests, &BusyCockpitTests, &BusyStressTests, &BusyParkedTests, &GuardParkedTests}) {
    qvbusy::g_laneNext = 0;
    t();
  }
  qvbusy::g_laneNext = lanes0;
  const uint32_t lean0 = g_payloadLean.load();
  KeyTests();
  MatPrefetchTests();
  ObserverLeanTests();
  EventMarkTests();
  EventHandshakeTests();
  HelperEventTests();
  PoolWaitTests();
  g_payloadLean = lean0;
}

}  // namespace pleantest
