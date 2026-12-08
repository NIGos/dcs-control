// Production overhead audit 2026-12-08 (DcsQvCull items 1-12): the render thread's measure-only cost timers and counters
// are off by default ([Log] CostTiming=0, cost_timing.h) and work as before with the key on; the defaults that moved
// ([Log] Census 0, StatsIntervalSec 10, DumpViews 0; the invariants table pins them against an empty ini).
// Pure CPU tests: no GPU, no DCS.
#pragma once

namespace ohtest {

namespace ck = ::fixdepth::ckipd;
namespace sy = ::fixdepth::cmask::sym;

// Runs fn with the cost-timing flag set to `on`, then restores it.
template <typename F>
void With(bool on, F fn) {
  const bool saved = qvcost::g_on.exchange(on);
  fn();
  qvcost::g_on = saved;
}

void CostScopes() {
  // Item 1: cockpit ipd's cost scopes (uploads, draw hooks, observer, pass boundaries, cpu overlay path).
  const uint64_t keep = ck::g_cost[ck::kCostUpload].exchange(0);
  With(false, [] {
    { ck::CostScope s(ck::kCostUpload); }
    { ck::CostScopeIf s(ck::kCostUpload, true); }
  });
  Check(ck::g_cost[ck::kCostUpload].load() == 0, "overhead 1: [Log] CostTiming=0: CostScope and CostScopeIf(true) add nothing");
  With(true, [] {
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    ck::CostScope s(ck::kCostUpload);
    QueryPerformanceCounter(&a);
    do {
      QueryPerformanceCounter(&b);
    } while (b.QuadPart - a.QuadPart < f.QuadPart / 1000);
  });
  const double us = ck::g_cost[ck::kCostUpload].exchange(keep) * 1e6 / ck::TscPerSec();
  Check(us >= 950 && us < 20000, "overhead 1: CostTiming=1: a cost scope times its interval as before (1 ms -> 1 ms)");
  // A scope that opened while the key was off stays off when the key is switched on before it ends (and the reverse
  // ends cleanly): no garbage sample from a zero start.
  const uint64_t keep2 = ck::g_cost[ck::kCostUpload].exchange(0);
  {
    qvcost::g_on = false;
    ck::CostScope s(ck::kCostUpload);
    qvcost::g_on = true;
  }
  Check(ck::g_cost[ck::kCostUpload].exchange(keep2) == 0, "overhead 1: a scope opened with the key off adds nothing when it ends after a switch on");
}

// Item 2: the dormant mode's 1-in-32 full-work reference frames exist only to compare cost.
void DormantReference() {
  const auto fSave = ck::g_f;
  const int modeSave = ck::g_cfgMode.load();
  const bool dormSave = ck::g_cfgDormant.load();
  const uint64_t frameSave = ck::g_frame;
  const int logSave = ck::g_logLeft.load(), prevLogSave = ck::g_prevLogLeft.load();
  const uint64_t eligible0 = ck::g_dormEligible.load(), dormant0 = ck::g_dormFrames.load(), ref0 = ck::g_dormRefFrames.load();
  const bool knownSave = ck::g_dormKnown, wasSave = ck::g_dormWasEligible;
  double prevDw[4][3];
  memcpy(prevDw, ck::g_prevDw, sizeof(prevDw));
  memset(ck::g_prevDw, 0, sizeof(ck::g_prevDw));
  ck::g_cfgMode = 1;
  ck::g_cfgDormant = true;
  ck::g_logLeft = 0;
  ck::g_prevLogLeft = 0;
  auto run = [&](bool costOn, int& eligible, int& dormant, int& refs) {
    eligible = dormant = refs = 0;
    With(costOn, [&] {
      for (uint64_t fr = 1; fr <= 4096; ++fr) {
        ck::g_frame = fr;
        ck::g_f = ck::Frame{};
        ck::g_f.h = 0;
        ck::g_f.off = false;
        ck::g_f.observe = false;
        ck::g_f.lo.ambiguous = false;
        ck::DormantDecide();
        eligible += ck::g_f.dormEligible;
        dormant += ck::g_f.dormant;
        refs += ck::g_f.dormRef;
      }
    });
  };
  int e0 = 0, d0 = 0, r0 = 0, e1 = 0, d1 = 0, r1 = 0;
  run(false, e0, d0, r0);
  run(true, e1, d1, r1);
  Check(e0 == 4096 && d0 == 4096 && r0 == 0, "overhead 2: CostTiming=0: every eligible frame is dormant, no full-work reference frame");
  Check(e1 == 4096 && r1 > 60 && r1 < 220 && d1 == e1 - r1, "overhead 2: CostTiming=1: about 1 frame in 32 runs the full work as before");
  // DormEndFrame with the key off compares nothing and drops the base (the next sample starts a new one).
  const uint64_t cn = ck::g_dormCostN.load(), fn = ck::g_fullCostN.load();
  With(false, [&] {
    ck::Frame f{};
    f.latched = true;
    f.dormEligible = true;
    ck::g_costBaseOk = true;
    ck::DormEndFrame(f);
  });
  Check(!ck::g_costBaseOk && ck::g_dormCostN.load() == cn && ck::g_fullCostN.load() == fn,
        "overhead 2: CostTiming=0: the frame end adds no cost sample");
  ck::g_f = fSave;
  ck::g_cfgMode = modeSave;
  ck::g_cfgDormant = dormSave;
  ck::g_frame = frameSave;
  ck::g_logLeft = logSave;
  ck::g_prevLogLeft = prevLogSave;
  memcpy(ck::g_prevDw, prevDw, sizeof(prevDw));
  ck::g_dormEligible = eligible0;
  ck::g_dormFrames = dormant0;
  ck::g_dormRefFrames = ref0;
  ck::g_dormKnown = knownSave;
  ck::g_dormWasEligible = wasSave;
  ck::g_costBaseOk = false;
}

// Item 5: the symbology's CPU scopes.
void SymbologyScopes() {
  const bool workSave = sy::g_frameWork;
  double cpuSave[sy::kCCats];
  memcpy(cpuSave, sy::g_frameCpu, sizeof(cpuSave));
  for (double& x : sy::g_frameCpu) x = 0;
  sy::g_frameWork = false;
  With(false, [] { sy::CpuScope s(sy::kCRec); });
  Check(!sy::g_frameWork && sy::g_frameCpu[sy::kCRec] == 0, "overhead 5: CostTiming=0: a symbology CpuScope reads no clock and marks no work");
  With(true, [] {
    sy::CpuScope s(sy::kCRec);
    Sleep(2);
  });
  Check(sy::g_frameWork && sy::g_frameCpu[sy::kCRec] > 0, "overhead 5: CostTiming=1: it times and marks the frame as before");
  sy::g_frameWork = workSave;
  memcpy(sy::g_frameCpu, cpuSave, sizeof(cpuSave));
}

// Item 6: the collect timeline's accumulators run only once the timeline is installed (suite or Diagnostics).
void CollectTimeline() {
  const bool saved = ctiming::g_installed.exchange(false);
  const uint64_t calls0 = ctiming::g_acc[ctiming::kObjects].calls.load();
  ctiming::Add(ctiming::kObjects, 100, 200);
  Check(ctiming::g_acc[ctiming::kObjects].calls.load() == calls0, "overhead 6: not installed: the collect call adds nothing to the timeline");
  ctiming::g_installed = true;
  ctiming::Add(ctiming::kObjects, 100, 200);
  Check(ctiming::g_acc[ctiming::kObjects].calls.load() == calls0 + 1, "overhead 6: installed: it counts as before");
  ctiming::g_installed = saved;
}

uint64_t __fastcall FakeTexBind(void*, uint64_t) { return 0; }

// Item 9: texbind::g_passed counts only with CostTiming=1 (190,000 requests a frame).
void TextureCounter() {
  const texbind::Fn orig0 = texbind::g_orig;
  const bool meas0 = texbind::g_measure.load(), dd0 = texbind::g_dedupe.load();
  const uint64_t passed0 = texbind::g_passed;
  const double tsc0 = texbind::g_tscPerMs;
  texbind::g_orig = &FakeTexBind;
  texbind::g_measure = false;
  texbind::g_dedupe = false;
  texbind::g_tscPerMs = 0;
  alignas(16) static uint8_t t[8][16];
  const uint64_t size = 64ull | (64ull << 32);
  texbind::g_passed = 0;
  With(false, [&] {
    for (auto& x : t) texbind::Hook(x, size);
  });
  Check(texbind::g_passed == 0, "overhead 9: CostTiming=0: the streaming hook does not count its requests");
  With(true, [&] {
    for (auto& x : t) texbind::Hook(x, size);
  });
  Check(texbind::g_passed == 8, "overhead 9: CostTiming=1: it counts every request passed on, as before");
  // The lever line says so instead of reading 0 per second.
  perfmon::LeverSnap a{}, b{};
  b.texPassed = 6000;
  With(false, [&] {
    const std::string off = perfmon::LeverText(b, a, 60);
    Check(off.find("requests passed not counted (CostTiming=0)") != std::string::npos && off.find("requests passed 100/s") == std::string::npos,
          "overhead 9: the levers line says the request count is off");
  });
  With(true, [&] {
    Check(perfmon::LeverText(b, a, 60).find("requests passed 100/s") != std::string::npos, "overhead 9: CostTiming=1: the levers line counts as before");
  });
  texbind::g_orig = orig0;
  texbind::g_measure = meas0;
  texbind::g_dedupe = dd0;
  texbind::g_passed = passed0;
  texbind::g_tscPerMs = tsc0;
}

// Item 11: a cockpit job's counters are added once, with the totals of one add per item.
void RecorderTally() {
  const uint64_t items0 = gbrec::g_ckItems.load(), unclean0 = gbrec::g_ckUnclean[gbrec::kCkInherit].load(),
                 mixed0 = gbrec::g_ckUnclean[gbrec::kCkMixed].load();
  {
    gbrec::CkTally t;
    for (int i = 0; i < 1000; ++i) ++t.items;
    for (int i = 0; i < 7; ++i) ++t.unclean[gbrec::kCkInherit];
    Check(gbrec::g_ckItems.load() == items0 && gbrec::g_ckUnclean[gbrec::kCkInherit].load() == unclean0,
          "overhead 11: nothing is added to the shared counters while the job runs");
  }
  Check(gbrec::g_ckItems.load() == items0 + 1000 && gbrec::g_ckUnclean[gbrec::kCkInherit].load() == unclean0 + 7 &&
            gbrec::g_ckUnclean[gbrec::kCkMixed].load() == mixed0,
        "overhead 11: the job's counts land once when it ends, the same totals");
  gbrec::g_ckItems = items0;
  gbrec::g_ckUnclean[gbrec::kCkInherit] = unclean0;
}

// The switch itself: the key, Diagnostics and a running suite turn it on; nothing else does.
void Switch() {
  const Config cfgSave = g_cfg;
  const bool benchSave = g_benchRunningFlag.load();
  const bool onSave = qvcost::g_on.load();
  const bool forceSave = qvcost::g_testForce.exchange(false);
  Check(!Config{}.costTiming && !Config{}.logCensus && Config{}.statsIntervalSec == 10 && Config{}.dumpViews == 0,
        "overhead defaults: CostTiming 0, Census 0, StatsIntervalSec 10, DumpViews 0 (Config{} = the ini fallbacks; the invariants table pins the ini side)");
  g_cfg.costTiming = false;
  g_cfg.diagnostics = false;
  g_benchRunningFlag = false;
  ApplyCostTiming();
  Check(!qvcost::g_on.load(), "overhead: with the key off, no Diagnostics and no suite, cost timing is off");
  g_cfg.costTiming = true;
  ApplyCostTiming();
  Check(qvcost::g_on.load(), "overhead: [Log] CostTiming=1 turns it on (live)");
  g_cfg.costTiming = false;
  g_cfg.diagnostics = true;
  ApplyCostTiming();
  Check(qvcost::g_on.load(), "overhead: [General] Diagnostics=1 turns it on");
  g_cfg.diagnostics = false;
  g_benchRunningFlag = true;
  ApplyCostTiming();
  Check(qvcost::g_on.load(), "overhead: a running suite turns it on (its profiles read the counters)");
  g_benchRunningFlag = false;
  ApplyCostTiming();
  Check(!qvcost::g_on.load(), "overhead: and off again when the suite ends");
  g_cfg = cfgSave;
  g_benchRunningFlag = benchSave;
  qvcost::g_testForce = forceSave;
  qvcost::g_on = onSave;
}

void Run() {
  printf("-- overhead audit 2026-12-08: measure-only costs off by default --\n");
  CostScopes();
  DormantReference();
  SymbologyScopes();
  CollectTimeline();
  TextureCounter();
  RecorderTally();
  Switch();
}

}  // namespace ohtest
