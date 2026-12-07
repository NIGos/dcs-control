// Frame-block A/B ([Bench] FrameAb, frame_ab.h / main/frame_ab.inc; final audit T1 / T2): the block scheduler, the
// per-frame runner (guard frames not counted, a thread change not counted), the pair ring, the statistics against
// ab_verdict.py's formulas, the RtLeanOff arms, the pass hook's column, the render-thread entry (one apply per arm
// switch, nothing while off) and one worker run end to end (start, pairs in the log and the TSV, A/A summary, stop,
// the key applied again). QV_FRAMEAB_ONLY=1: only these.
#pragma once

namespace fabtest {

void Scheduler() {
  frameab::Scheduler s;
  s.Reset(4, 1);
  // cycle 0: ON guard, ON x4, OFF guard, OFF x4; cycle 1: OFF guard, OFF x4, ON guard, ON x4
  const int wantArm[] = {0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};
  const bool wantCnt[] = {0, 1, 1, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1, 1, 1};
  bool ok = s.CycleFrames() == 10;
  int ends = 0;
  for (int i = 0; i < 20; ++i) {
    const frameab::Slot x = s.Next();
    ok = ok && x.arm == wantArm[i] && x.counted == wantCnt[i] && x.cycle == static_cast<uint64_t>(i / 10);
    ok = ok && x.pairEnd == (i == 9 || i == 19);
    ends += x.pairEnd;
  }
  Check(ok && ends == 2, "frame ab: scheduler 4 / 1: guard first in each arm, N counted, pair ends at the cycle's end, "
                         "first arm alternating per cycle (ON OFF, OFF ON)");
  // Defaults 32 / 4 and the clamps.
  s.Reset(32, 4);
  int on = 0, off = 0, guard = 0;
  for (uint32_t i = 0; i < s.CycleFrames(); ++i) {
    const frameab::Slot x = s.Next();
    if (!x.counted) ++guard;
    else if (x.arm == frameab::kOn) ++on;
    else ++off;
  }
  frameab::Scheduler c, z;
  c.Reset(1, 5000);
  z.Reset(32, 0);
  Check(on == 32 && off == 32 && guard == 8 && c.n == frameab::kMinFrames && c.g == frameab::kMaxGuard && z.g == 1,
        "frame ab: scheduler 32 / 4: 32 counted per arm, 8 guard frames per cycle; N and G clamped (G at least 1: the "
        "switch frame is never counted)");
  const std::string cl = invtest::ReadText(invtest::SrcDir() + L"main\\config_load.inc");
  Check(cl.find("c.frameAbGuard = std::max(static_cast<int>(frameab::kMinGuard)") != std::string::npos,
        "frame ab: [Bench] FrameAbGuard clamped to at least 1 at load");
}

// A synthetic render thread: each interval costs the arm's cycles, the first interval after an arm switch a
// transient on top (which the guard must hide).
void Runner() {
  frameab::Runner r;
  r.Reset(8, 2);
  const uint64_t cost[2] = {1000, 1300}, pass[2] = {400, 470};
  uint64_t cyc = 0;
  int64_t qpc = 0;
  int arm = -1, prevArm = -1;
  std::vector<frameab::PairRec> pairs;
  for (int f = 0; f < 200; ++f) {
    uint64_t c = 0, p = 0;
    if (arm >= 0) {
      c = cost[arm] + (arm != prevArm ? 50000 : 0);  // transient on the first frame of an arm
      p = pass[arm];
    }
    cyc += c;
    qpc += 100;
    frameab::PairRec rec;
    bool emitted = false;
    const int next = r.OnFrame(7, cyc, qpc, p, &rec, &emitted);
    if (emitted) pairs.push_back(rec);
    prevArm = arm;
    arm = next;
  }
  bool ok = pairs.size() == 200 / 20 - 1;  // the first boundary only starts the first interval
  for (const frameab::PairRec& x : pairs)
    ok = ok && x.a[0].frames == 8 && x.a[1].frames == 8 && x.a[0].bad == 0 && x.a[0].rtCycles == 8 * cost[0] &&
         x.a[1].rtCycles == 8 * cost[1] && x.a[0].passTicks == 8 * pass[0] && x.a[1].passTicks == 8 * pass[1] &&
         x.a[0].qpc == 800 && x.a[1].qpcMax == 100;
  ok = ok && !pairs.empty() && pairs[0].firstArm == frameab::kOn && pairs.size() > 1 && pairs[1].firstArm == frameab::kOff;
  Check(ok, "frame ab: runner: each pair holds N counted frames per arm with exactly that arm's cycles and pass ticks; "
            "the switch transient falls in the guard frames");
  // A counted frame on another thread (or a cycle count going back) is not a sample: counted as bad.
  r.Reset(4, 1);
  frameab::PairRec rec;
  bool emitted = false;
  cyc = 0;
  qpc = 0;
  std::vector<frameab::PairRec> got;
  for (int f = 0; f < 11; ++f) {
    cyc += 100;
    qpc += 10;
    r.OnFrame(f == 3 ? 8 : 7, cyc, qpc, 0, &rec, &emitted);
    if (emitted) got.push_back(rec);
  }
  Check(got.size() == 1 && got[0].a[0].frames == 2 && got[0].a[0].bad == 2 && got[0].a[1].frames == 4,
        "frame ab: runner: an interval that starts or ends on another thread is counted bad, not sampled");
  // 3: a pass on another thread in a counted frame flags the pair: passtid=other, its pass column does not count.
  r.Reset(4, 1);
  got.clear();
  cyc = 0;
  qpc = 0;
  for (int f = 0; f < 11; ++f) {
    cyc += 100;
    qpc += 10;
    r.OnFrame(7, cyc, qpc, 5, &rec, &emitted, f == 8);
    if (emitted) got.push_back(rec);
  }
  bool foreignOk = got.size() == 1 && got[0].a[1].passForeign == 1 && got[0].a[0].passForeign == 0;
  if (foreignOk) {
    const frameab::PairMs fm = frameab::ToMs(got[0], 3e9, 1.0, true);
    foreignOk = fm.passOther && frameab::PairLine(1, got[0], fm).find(" passtid=other") != std::string::npos;
    got[0].a[1].passForeign = 0;
    const frameab::PairMs sm = frameab::ToMs(got[0], 3e9, 1.0, true);
    foreignOk = foreignOk && !sm.passOther && frameab::PairLine(1, got[0], sm).find(" passtid=same") != std::string::npos;
  }
  frameab::g_frameTid = GetCurrentThreadId() + 1;  // the boundary on "another" thread: this thread's pass is foreign
  frameab::g_passTicks = 0;
  frameab::g_passForeign = false;
  frameab::AddPassTicks(1000);
  const bool flagged = frameab::g_passForeign.load() && frameab::g_passTicks.load() == 0;
  frameab::g_frameTid = GetCurrentThreadId();
  frameab::g_passForeign = false;
  frameab::AddPassTicks(1000);
  const bool counted = !frameab::g_passForeign.load() && frameab::g_passTicks.load() == 1000;
  frameab::g_frameTid = 0;
  frameab::g_passTicks = 0;
  Check(foreignOk && flagged && counted,
        "frame ab: a top-level pass on another thread than the boundary flags its frame (no ticks mixed in); the pair "
        "reads passtid=other");
}

void Ring() {
  static frameab::Ring ring;  // static: ~100 KB
  frameab::PairRec r;
  bool ok = !ring.Pop(&r);
  for (uint32_t i = 0; i < frameab::kRing; ++i) {
    r.cycle = i;
    ok = ok && ring.Push(r);
  }
  ok = ok && !ring.Push(r) && ring.dropped.load() == 1;
  for (uint32_t i = 0; i < frameab::kRing; ++i) ok = ok && ring.Pop(&r) && r.cycle == i;
  ok = ok && !ring.Pop(&r);
  Check(ok, "frame ab: pair ring: FIFO, a full ring drops and counts the pair");
}

void Stats() {
  using namespace frameab;
  const Summary s = Summarize({1, 2, 3, 4, 5});
  const double half = 2.776 * std::sqrt(2.5) / std::sqrt(5.0), mde = (2.776 + 0.941) * std::sqrt(2.5) / std::sqrt(5.0);
  Check(s.n == 5 && std::fabs(s.mean - 3) < 1e-12 && std::fabs(s.sd - std::sqrt(2.5)) < 1e-12 &&
            std::fabs(s.lo - (3 - half)) < 1e-9 && std::fabs(s.hi - (3 + half)) < 1e-9 && std::fabs(s.mde - mde) < 1e-9 &&
            s.pos == 5 && s.neg == 0,
        "frame ab: statistics: mean, sd, t-based 95 % CI and MDE (80 % power) as ab_verdict.py");
  Check(T975(1) == 12.706 && T975(20) == 2.086 && T975(22) == 2.086 && T975(30) == 2.042 && T975(100) == 1.960 &&
            T80(4) == 0.941 && T80(100) == 0.842,
        "frame ab: statistics: ab_verdict.py's t tables (df > 30: the normal's)");
  std::vector<double> neg(10), pos(10), zero(10);
  for (int i = 0; i < 10; ++i) neg[i] = -0.1 + 0.01 * (i % 3), pos[i] = 0.1 + 0.01 * (i % 3), zero[i] = (i % 2 ? 0.05 : -0.05);
  const Summary sn = Summarize(neg), sp = Summarize(pos), sz = Summarize(zero);
  Check(!strcmp(Verdict(sn, false, 8), "GO") && !strcmp(Verdict(sp, false, 8), "NO-GO") &&
            !strcmp(Verdict(sz, false, 8), "NOT RESOLVED") && !strcmp(Verdict(sz, true, 8), "A/A PASS") &&
            !strcmp(Verdict(sn, true, 8), "A/A FAIL") && !strcmp(Verdict(Summarize({-1, -1.1, -0.9}), false, 8), "INVALID"),
        "frame ab: verdicts GO / NO-GO / NOT RESOLVED / A/A PASS / A/A FAIL / INVALID (fewer than 8)");
  const std::vector<double> b = Batch({1, 2, 3, 4, 5, 6, 7}, 3);
  Check(b.size() == 2 && b[0] == 2 && b[1] == 5 && Batch({1, 2}, 1).size() == 2,
        "frame ab: batch means of k pairs (a short last batch left out)");
  Check(BatchPairs(2.0, 72, 23.8) == 1 && BatchPairs(2.0, 72, 11.1) == 3 && BatchPairs(2.0, 72, 0) == 1 &&
            BatchPairs(0, 72, 11.1) == 1,
        "frame ab: ~2 s batches: 1 cycle at 42 fps, 3 at 90 fps");
  // ToMs / PairClean
  PairRec r;
  r.a[0].frames = r.a[1].frames = 32;
  r.a[0].rtCycles = 32ull * 3000000, r.a[1].rtCycles = 32ull * 3300000;  // 1.000 / 1.100 ms at 3 GHz
  r.a[0].passTicks = 32ull * 1500000, r.a[1].passTicks = 32ull * 1500000;
  r.a[0].qpc = r.a[1].qpc = 32 * 238;  // 23.8 ms at 10 us per tick
  r.a[0].qpcMax = 250, r.a[1].qpcMax = 600;
  const PairMs m = ToMs(r, 3e9, 100.0, true), mNoPass = ToMs(r, 3e9, 100.0, false);
  Check(std::fabs(m.rt[0] - 1.0) < 1e-9 && std::fabs(m.rt[1] - 1.1) < 1e-9 && std::fabs(m.pass[0] - 0.5) < 1e-9 &&
            std::fabs(m.ft[0] - 23.8) < 1e-9 && std::fabs(m.ftMax[1] - 60.0) < 1e-9 && mNoPass.pass[0] == -1,
        "frame ab: pair in ms per frame (cycles / TSC, QPC ticks); pass -1 when not taken");
  PairMs ok = m;
  ok.ftMax[1] = 25.0;
  PairMs few = ok;
  few.n[1] = 15;
  Check(!PairClean(m, 32, 2.0) && PairClean(ok, 32, 2.0) && !PairClean(few, 32, 2.0),
        "frame ab: a pair with a 2x hitch or under half its frames in an arm is not clean");
  const std::string line = PairLine(3, r, m), row = TsvRow(3, r, m);
  Check(line.find("frame ab pair: run=3 cycle=0 first=on n=32/32 bad=0/0 rt_ms=1.0000/1.1000 pass_ms=0.5000/0.5000") == 0 &&
            row.find("3\t0\ton\t32\t32\t0\t0\t1.0000\t1.1000\t") == 0 && std::string(TsvHeader()).find("rt_on_ms\trt_off_ms") != std::string::npos,
        "frame ab: the pair's log line and TSV row (frame_ab.py's input)");
}

void Keys() {
  const Config d{};
  Check(d.frameAb == frameab::kModeOff && d.frameAbFrames == 32 && d.frameAbGuard == 4 && d.frameAbMask == 0 &&
            !frameab::g_active.load() && !frameab::g_passOn.load() && !frameab::g_ownsRtLean.load(),
        "frame ab: [Bench] FrameAb off by default (32 / 4), nothing active at load");
  Check(frameab::ParseLever(L"RtLeanOff") == frameab::kLeverRtLeanOff && frameab::ParseLever(L"rtleanoff") == 1 &&
            frameab::ParseLever(L"Water") == frameab::kLeverNone && frameab::ParseLever(L"") == frameab::kLeverNone,
        "frame ab: FrameAbLever names RtLeanOff (case-insensitive); anything else is no lever");
  uint32_t on = 0, off = 0, held = 0;
  fabw::RtLeanArms(frameab::kModeAB, 512, 512, &on, &off, &held);
  bool ok = on == 0 && off == 512 && !held;
  fabw::RtLeanArms(frameab::kModeAB, 512, 1024 | 4096, &on, &off, &held);
  ok = ok && on == 512 && off == (512 | 1024) && held == 4096;
  fabw::RtLeanArms(frameab::kModeAB, 512, 8 | 512, &on, &off, &held);  // bit 8 held: the key's 0 in both arms
  ok = ok && on == 0 && off == 512 && held == 8;
  fabw::RtLeanArms(frameab::kModeAB, 8, 8 | 1024, &on, &off, &held);   // bit 8 held: the key's 8 in both arms
  ok = ok && on == 8 && off == (8 | 1024) && held == 8;
  fabw::RtLeanArms(frameab::kModeAA, 512, 1024, &on, &off, &held);
  ok = ok && on == 512 && off == 512;
  fabw::RtLeanArms(frameab::kModeAB, 0, 0xffffffffu, &on, &off, &held);
  ok = ok && on == 0 && off == (kRtLeanOffMask & ~(4096u | 8u)) && held == (4096u | 8u);
  Check(ok, "frame ab: RtLeanOff arms: ON = key without the mask, OFF = key with it; A/A = the key in both; bits 8 "
            "(probe back-off: hysteresis) and 4096 (a hook-slot swap) held at the key's value");
  // FrameAbApply reaches the same flags as the worker's second.
  const uint32_t off0 = g_smallRtOff.load();
  FrameAbApply(frameab::kLeverRtLeanOff, kSr2ObsLane | kSr2ClRelease);
  ok = !SmallRt(kSr2ObsLane) && !SmallRt(kSr2ClRelease) && SmallRt(kSr2VbCount);
  FrameAbApply(frameab::kLeverRtLeanOff, 0);
  ok = ok && SmallRt(kSr2ObsLane) && SmallRt(kSr2ClRelease);
  FrameAbApply(frameab::kLeverNone, kSr2ObsLane);
  ok = ok && SmallRt(kSr2ObsLane);
  FrameAbApply(frameab::kLeverRtLeanOff, kSr5PrefilterSize);  // the prefilter size cache (32768): alternatable
  ok = ok && vbsp::g_sizeCacheLeanOff.load() && SmallRt(kSr2ObsLane);
  FrameAbApply(frameab::kLeverRtLeanOff, 0);
  ok = ok && !vbsp::g_sizeCacheLeanOff.load();
  ApplyRtLeanOffBits(off0);
  Check(ok, "frame ab: FrameAbApply(RtLeanOff) sets the same render-thread flags as the key; no lever: nothing");
  // Off: one branch in the hooks (source).
  const std::string wr = invtest::ReadText(invtest::SrcDir() + L"main\\wiring.inc");
  const std::string pt = invtest::ReadText(invtest::SrcDir() + L"pass_timing.h");
  const std::string wk = invtest::ReadText(invtest::SrcDir() + L"main\\worker.inc");
  Check(wr.find("frameab::") == std::string::npos &&
            pt.find("if (frameab::g_active.load(std::memory_order_relaxed) && !t_abTop) {") != std::string::npos &&
            pt.find("frameab::OnTopPass(perfgov::g_frames.load(std::memory_order_relaxed));") != std::string::npos &&
            wk.find("TickFrameAb(po);") < wk.find("ConfigurePerception();", wk.find("TickFrameAb(po);")),
        "frame ab: the boundary in the pass hook (render thread, the main collect's frame counter), none in the "
        "collect hook; ticked before ConfigurePerception");
}

// A fake DCS pass execute: spins for g_fakeCost TSC ticks (the arm's cost, set by the lever's apply).
std::atomic<uint64_t> g_fakeCost{0};
void __fastcall FakeExec(void*, uint64_t) {
  const uint64_t t0 = __rdtsc(), n = g_fakeCost.load();
  while (__rdtsc() - t0 < n) {
  }
}

// The pass hook's column: top-level trees only, nested passes inside their parent's time.
void PassColumn() {
  static int top = 0, child = 0;
  struct Fake {
    static void __fastcall Exec(void* pass, uint64_t) {
      const uint64_t t0 = __rdtsc();
      while (__rdtsc() - t0 < 20000) {
      }
      if (pass == &top) ptiming::Hook(&child, 0);
    }
  };
  const ptiming::ExecFn origSave = ptiming::g_orig;
  ptiming::g_orig = &Fake::Exec;
  frameab::g_passTicks = 0;
  ptiming::Hook(&top, 0);
  const bool offZero = frameab::g_passTicks.load() == 0;
  frameab::g_frameTid = 0;
  frameab::g_gen.fetch_add(1);
  frameab::g_active = true;
  frameab::g_passOn = true;
  // The least of 5 tries each: a preemption (this suite runs at below-normal priority) only adds ticks.
  uint64_t one = ~0ull, half = ~0ull;
  for (int i = 0; i < 5; ++i) {
    frameab::g_passTicks = 0;
    ptiming::Hook(&top, 0);  // the first makes this thread the run's render thread (a boundary, then the pass timed)
    one = (std::min)(one, frameab::g_passTicks.load());
    frameab::g_passTicks = 0;
    ptiming::Hook(&child, 0);  // a top-level child alone: ~half
    half = (std::min)(half, frameab::g_passTicks.load());
  }
  frameab::g_passOn = false;
  frameab::g_active = false;
  frameab::g_passTicks = 0;
  frameab::g_frameTid = 0;
  ptiming::g_orig = origSave;
  {
    frameab::PairRec r;
    while (frameab::g_ring.Pop(&r)) {
    }
  }
  if (!(offZero && one >= 40000 && half >= 20000 && half < one))
    printf("     pass column: offZero %d one %llu half %llu recording %d boundary cbs %d %d %d %d tid %lu\n", offZero ? 1 : 0,
           static_cast<unsigned long long>(one), static_cast<unsigned long long>(half), ptiming::g_recording.load() ? 1 : 0,
           ptiming::g_boundary.load() != nullptr, ptiming::g_eachPass.load() != nullptr, ptiming::g_afterTop.load() != nullptr,
           ptiming::g_intercept.load() != nullptr, static_cast<unsigned long>(frameab::g_frameTid.load()));
  Check(offZero && one >= 40000 && half >= 20000 && half < one,
        "frame ab: pass column: nothing while off; a top-level tree's ticks include its nested passes once");
}

// The render-thread entry with the real worker glue: one run of A/A then A/B, driven from this thread.
std::vector<std::pair<int, uint32_t>> g_applied;
void RecordApply(int lever, uint32_t v) { g_applied.push_back({lever, v}); }

void RenderEntry() {
  using namespace frameab;
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  if (g_qpcToUs <= 0) g_qpcToUs = 1e6 / static_cast<double>(f.QuadPart);
  const ptiming::ExecFn origSave = ptiming::g_orig;
  ptiming::g_orig = &FakeExec;
  g_fakeCost = 0;
  const uint64_t frames0 = perfgov::g_frames.load();
  // Off: the pass hook takes no boundary.
  const uint32_t gen0 = g_runGen;
  const uint32_t head0 = g_ring.head.load();
  g_applied.clear();
  g_apply = &RecordApply;
  ++perfgov::g_frames;
  ptiming::Hook(&g_fakeCost, 0);
  Check(g_runGen == gen0 && g_ring.head.load() == head0 && g_applied.empty(), "frame ab: off: the pass hook does nothing");
  // On: N=4, G=1; applies only at arm switches; a pair per 10 frames; two top-level passes per frame, one boundary.
  g_frames = 4, g_guard = 1, g_lever = kLeverRtLeanOff, g_val[kOn] = 11, g_val[kOff] = 22;
  g_run = 100;
  g_frameTid = 0;
  g_gen.fetch_add(1);
  g_active = true;
  for (int i = 0; i < 41; ++i) {
    ++perfgov::g_frames;  // the main collect counted a frame
    ptiming::Hook(&g_fakeCost, 0);
    ptiming::Hook(&g_fakeCost, 0);
  }
  g_active = false;
  g_frameTid = 0;
  ptiming::g_orig = origSave;
  perfgov::g_frames = frames0;
  PairRec r;
  int n = 0;
  bool runOk = true;
  while (g_ring.Pop(&r)) ++n, runOk = runOk && r.run == 100 && r.a[0].frames == 4 && r.a[1].frames == 4;
  // arms: c0 ON..OFF, c1 OFF..ON, c2 ON..OFF, c3 OFF..ON, c4 ON: applies at frames 1 (first), 6, 16, 26, 36
  bool seq = g_applied.size() >= 5 && g_applied[0] == std::make_pair(1, 11u) && g_applied[1] == std::make_pair(1, 22u) &&
             g_applied[2] == std::make_pair(1, 11u);
  for (size_t i = 1; i < g_applied.size(); ++i) seq = seq && g_applied[i].second != g_applied[i - 1].second;
  Check(n == 4 && runOk && seq && g_applied.size() == 5,
        "frame ab: on: one apply per arm switch (ABBA: ON OFF | OFF ON keeps OFF across the cycle edge), a pair per "
        "cycle into the ring with the run id");
  g_apply = nullptr;
  g_applied.clear();
}

// The live case (2026-12-07 flight): the main collect runs on rotating worker threads, the passes on one render thread.
// Two "collect" threads bump the frame counter in turn; a third thread runs the passes, whose cost the lever sets (ON
// 20k TSC ticks per pass, OFF 40k). Every pair must be clean: n = N / N, no bad frame, passes on the boundary thread,
// and ON cheaper than OFF on both columns.
void ApplyCost(int, uint32_t v) { g_fakeCost = v == 11 ? 20000 : 40000; }
void CrossThread() {
  using namespace frameab;
  const ptiming::ExecFn origSave = ptiming::g_orig;
  ptiming::g_orig = &FakeExec;
  const uint64_t frames0 = perfgov::g_frames.load();
  {
    PairRec r;
    while (g_ring.Pop(&r)) {
    }
  }
  g_frames = 8, g_guard = 1, g_lever = kLeverRtLeanOff, g_val[kOn] = 11, g_val[kOff] = 22;
  g_run = 200;
  g_apply = &ApplyCost;
  g_frameTid = 0;
  g_passOn = true;
  g_gen.fetch_add(1);
  g_active = true;
  constexpr int kFrames = 18 * 8 + 1;  // 8 pairs
  HANDLE frameReady = CreateEventW(nullptr, FALSE, FALSE, nullptr), frameDone = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  std::atomic<int> turn{0};
  std::atomic<DWORD> renderTid{0}, collectTid[2] = {0, 0};
  std::thread render([&] {
    renderTid = GetCurrentThreadId();
    for (int f = 0; f < kFrames; ++f) {
      WaitForSingleObject(frameReady, 5000);
      ptiming::Hook(&g_fakeCost, 0);
      ptiming::Hook(&g_fakeCost, 0);
      SetEvent(frameDone);
    }
  });
  std::thread collect[2];
  for (int k = 0; k < 2; ++k)
    collect[k] = std::thread([&, k] {
      collectTid[k] = GetCurrentThreadId();
      for (int f = k; f < kFrames; f += 2) {
        while (turn.load() != f) Sleep(0);
        ++perfgov::g_frames;  // the main collect of frame f, on this worker
        SetEvent(frameReady);
        WaitForSingleObject(frameDone, 5000);
        turn = f + 1;
      }
    });
  for (auto& t : collect) t.join();
  render.join();
  g_active = false;
  g_passOn = false;
  CloseHandle(frameReady);
  CloseHandle(frameDone);
  std::vector<PairMs> pairs;
  PairRec r;
  bool runOk = true;
  while (g_ring.Pop(&r)) pairs.push_back(ToMs(r, 3e9, 1.0, true)), runOk = runOk && r.run == 200;
  bool clean = pairs.size() == 8 && runOk && g_frameTid.load() == renderTid.load() &&
               collectTid[0].load() != renderTid.load() && collectTid[1].load() != renderTid.load();
  double rtOn = 0, rtOff = 0;
  for (const PairMs& m : pairs) {
    clean = clean && m.n[0] == 8 && m.n[1] == 8 && m.bad[0] == 0 && m.bad[1] == 0 && !m.passOther &&
            m.pass[kOn] < m.pass[kOff];
    rtOn += m.rt[kOn], rtOff += m.rt[kOff];
  }
  printf("     cross-thread: %zu pairs, rt on %.4f / off %.4f ms per frame (at 3 GHz)\n", pairs.size(),
         pairs.empty() ? 0.0 : rtOn / pairs.size(), pairs.empty() ? 0.0 : rtOff / pairs.size());
  Check(clean && rtOn < rtOff,
        "frame ab: collect on two rotating threads, passes on a third: every pair clean (N / N frames, no bad frame, "
        "passes on the boundary thread), the boundary thread is the render thread, ON cheaper on rt and pass");
  g_apply = nullptr;
  g_fakeCost = 0;
  g_frameTid = 0;
  ptiming::g_orig = origSave;
  perfgov::g_frames = frames0;
}

// One worker run end to end: start after the 10 s gate, pairs from frames on this thread, the log lines and the TSV,
// a key change restarts, FrameAb=0 stops and gives RtLeanOff back to the key.
void WorkerRun() {
  using namespace frameab;
  const Config save = g_cfg;
  const std::wstring dirSave = g_dir;
  const double tscSave = g_tscHz;
  if (g_tscHz <= 0) g_tscHz = 3e9;
  g_dir = L"./";
  const ptiming::ExecFn origSave = ptiming::g_orig;  // the pass hook takes the boundary: a fake DCS execute
  ptiming::g_orig = &FakeExec;
  const uint32_t off0 = g_smallRtOff.load();
  const uint64_t frames0 = perfgov::g_frames.load();
  perfgov::g_frames = frames0 + 1;
  fabw::g_w.firstFrameTick = 0;
  g_cfg.frameAb = kModeAA;
  g_cfg.frameAbLever = kLeverRtLeanOff;
  g_cfg.frameAbMask = 1024;
  g_cfg.frameAbFrames = 4;
  g_cfg.frameAbGuard = 1;
  g_cfg.frameAbPassMs = false;
  g_cfg.frameAbLogSec = 2;
  g_cfg.rtLeanOff = 512;
  StartReportCapture();
  TickFrameAb(false);
  const bool gated = !g_active.load() && fabw::g_w.firstFrameTick != 0;
  fabw::g_w.firstFrameTick = GetTickCount64() - 11000;  // the 10 s after the first 3D frame have passed
  TickFrameAb(false);
  const bool started = g_active.load() && g_ownsRtLean.load() && g_val[kOn].load() == 512 && g_val[kOff].load() == 512;
  g_fakeCost = 30000;
  const auto frames = [&](int n) {
    for (int i = 0; i < n; ++i) {
      ++perfgov::g_frames;
      ptiming::Hook(&g_fakeCost, 0);
    }
  };
  frames(10 * 12 + 1);  // 12 pairs
  fabw::g_w.lastLog = 0;  // the summary now
  TickFrameAb(false);
  const size_t pairsAA = fabw::g_w.pairs;
  // A/B with mask 1024: a key change stops (a second to release), then starts a new run.
  g_cfg.frameAb = kModeAB;
  TickFrameAb(false);  // stop
  const bool stopped = !g_active.load() && g_ownsRtLean.load() && fabw::g_w.releasePending;
  TickFrameAb(false);  // finish: end line, ownership released
  const bool released = !g_ownsRtLean.load();
  TickFrameAb(false);  // start A/B
  const bool ab = g_active.load() && g_val[kOn].load() == 512 && g_val[kOff].load() == (512 | 1024);
  frames(10 * 3 + 1);
  // 4: the engine state changes (F9): the run stops, the undrained pairs are dropped
  const bool enabled0 = g_enabled.load();
  g_enabled = !enabled0;
  TickFrameAb(false);  // stop (engine)
  const bool engineStop = !g_active.load() && fabw::g_w.discardPending;
  TickFrameAb(false);  // finish: 3 pairs dropped
  g_enabled = enabled0;
  g_cfg.frameAb = kModeOff;
  TickFrameAb(false);  // nothing to start
  // 1: a mask of held bits only alternates nothing: not started
  g_cfg.frameAb = kModeAB;
  g_cfg.frameAbMask = 8 | 4096;
  TickFrameAb(false);
  const bool heldRefused = !g_active.load() && !fabw::g_w.running;
  g_cfg.frameAb = kModeOff;
  TickFrameAb(false);
  ConfigurePerception();  // the worker's next step: the key again
  const bool back = !g_active.load() && !g_ownsRtLean.load() && (g_smallRtOff.load() & kSr2All) == (512u & kSr2All);
  const std::string log = StopReportCapture();
  const auto has = [&](const char* s) { return log.find(s) != std::string::npos; };
  Check(gated && started && pairsAA == 12, "frame ab: worker: no run before 10 s after the first 3D frame; then A/A "
                                           "starts with the key in both arms; 12 pairs drained");
  Check(has("frame ab: start run=") && has("mode=A/A on=512 off=512 frames=4 guard=1 pass=off") &&
            has("frame ab pair: run=") && has("frame ab: run="),
        "frame ab: worker: start line, pair lines and the summary line in the log");
  Check(stopped && released && ab && back && has("frame ab: stop run=") && has("(keys changed)") &&
            has("frame ab: end run=") && has("mode=A/B on=512 off=1536"),
        "frame ab: worker: a key change stops, releases RtLeanOff a second later, restarts as A/B (512 / 1536); "
        "FrameAb=0 stops and the key is applied again");
  Check(engineStop && has("frame ab: stop run=") && has("(engine state changed (F9 optimisation / kill switch))") &&
            has(": 3 pairs since the last drain dropped"),
        "frame ab: worker: an engine state change (F9) stops the run and drops the undrained pairs, logged");
  Check(heldRefused && has("alternates no RtLeanOff bit (bits 8 and 4096 are held"),
        "frame ab: worker: FrameAbMask of held bits only (8 | 4096): not started, logged");
  // The TSV of the last run: header and rows.
  bool tsvOk = false;
  {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(L"./frame_ab_*.tsv", &fd);
    if (h != INVALID_HANDLE_VALUE) {  // the A/A run's file (12 rows; the A/B run's 3 pairs were dropped at the F9 change)
      do {
        const std::string s = invtest::ReadText(std::wstring(L"./") + fd.cFileName);
        tsvOk = tsvOk || (s.find("# frame ab run=") == 0 && s.find("rt_on_ms") != std::string::npos &&
                          s.find("ftmax_off_ms\tpasstid") != std::string::npos && std::count(s.begin(), s.end(), '\n') >= 14);
      } while (FindNextFileW(h, &fd));
      FindClose(h);
    }
  }
  Check(tsvOk, "frame ab: worker: frame_ab_<time>.tsv with the run header, the column header and a row per pair");
  perfgov::g_frames = frames0;
  ptiming::g_orig = origSave;
  g_fakeCost = 0;
  g_cfg = save;
  g_dir = dirSave;
  g_tscHz = tscSave;
  ApplyRtLeanOffBits(off0);
  g_smallRtOff = off0;
}

void Run() {
  printf("-- frame-block A/B ([Bench] FrameAb, final audit T1 / T2) --\n");
  Scheduler();
  Runner();
  Ring();
  Stats();
  Keys();
  PassColumn();
  RenderEntry();
  CrossThread();
  WorkerRun();
}

}  // namespace fabtest
