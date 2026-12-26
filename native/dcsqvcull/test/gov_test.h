// Offline tests for R30: the frame sampler, the CPU/GPU-bound detector on
// synthetic timings, the governor's hysteresis and stage transitions, the
// stage apply path (pause/resume through the kill-switch path, with the
// kill switch, the benchmark and ini changes), the G-buffer recorder's
// stale-start rule across a pause, the status word's R30 bits and the new
// log lines.
#pragma once

namespace govtest {

using namespace perfgov;

// ---- Frame sampler ----
void Sampler() {
  Init();
  g_frames = 0;
  g_tid = 0;
  g_maxCount = 0;
  g_mainCount = 0;
  g_otherThread = 0;
  g_lastQpc = 0;
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  const int64_t ms = f.QuadPart / 1000;
  int64_t q = 1000 * ms;
  // 20 frames at 11.1 ms; a small call (MFD-sized) in between never counts.
  for (int i = 0; i < 20; ++i) {
    OnCollect(62, 4, 2, q);
    OnCollect(3, -1, -1, q + ms);  // below 4 collections
    q += static_cast<int64_t>(11.1 * ms);
  }
  std::vector<float> iv;
  uint64_t at = ReadIntervals(0, iv);
  bool ok = at == 20 && iv.size() == 19;
  for (float v : iv) ok &= std::fabs(v - 11.1) < 0.05;
  Check(ok && g_views.load() == 4 && g_pairs.load() == 2,
        "perf sampler: one frame per main collect call, 19 intervals of 11.1 ms, view layout kept");
  // A new window: calls under half the main size are not frames.
  RollWindow();
  Check(g_mainCount.load() == 62, "perf sampler: the window's largest call becomes the main-call size");
  OnCollect(20, 2, 0, q);
  Check(g_frames.load() == 20, "perf sampler: a call under half the main size is not a frame");
  // Live 2026-10-11: DCS's collect call runs on pool threads, a different one from frame to frame. Every
  // main call is a frame, whichever thread makes it (counting one thread's calls gave 9-12 fps at 62 fps).
  {
    const uint64_t f0 = g_frames.load();
    std::vector<float> iv2;
    ReadIntervals(f0, iv2);
    int64_t qq = q;
    for (int i = 0; i < 60; ++i) {
      qq += static_cast<int64_t>(16.1 * ms);
      std::thread t([&] { OnCollect(62, 4, 2, qq); });  // a new thread every frame
      t.join();
    }
    iv2.clear();
    ReadIntervals(f0, iv2);
    bool ok2 = g_frames.load() == f0 + 60 && iv2.size() == 60;
    for (size_t i = 1; i < iv2.size(); ++i) ok2 &= std::fabs(iv2[i] - 16.1) < 0.05;  // [0]: from the earlier frames
    double sum = 0;
    for (size_t i = 1; i < iv2.size(); ++i) sum += iv2[i];
    Check(ok2 && std::fabs(sum / (iv2.size() - 1) - 16.1) < 0.05 && g_otherThread.load() >= 59,
          "perf sampler: main calls from changing pool threads all count (62 fps stays 62 fps)");
    q = qq;
    at = g_frames.load();
  }
  // Stereo: 2 views, 0 pairs, still frames.
  const uint64_t fs = g_frames.load();
  OnCollect(40, 2, 0, q + 16 * ms);
  at = ReadIntervals(at, iv);
  Check(g_frames.load() == fs + 1 && g_views.load() == 2 && g_pairs.load() == 0,
        "perf sampler: stereo frames count (2 views, no pairs)");
  // Ring overrun: the reader keeps only the newest kRing - 64.
  for (uint32_t i = 0; i < kRing + 100; ++i) {
    q += 10 * ms;
    OnCollect(62, 4, 2, q);
  }
  iv.clear();
  ReadIntervals(at, iv);
  Check(iv.size() == kRing - 64, "perf sampler: a slow reader gets the newest kRing - 64 intervals");
  g_tid = 0;
  g_frames = 0;
  g_mainCount = 0;
  g_maxCount = 0;
}

// ---- Detector ----
void Detector() {
  Thresholds t;
  auto v = [&](uint32_t fr, double rt, double gpu) {
    Second s;
    s.frames = fr;
    s.renderPct = rt;
    s.gpuPct = gpu;
    return Classify(s, t);
  };
  // GPU-bound VR at 45 fps: GPU full, render thread waits most of the frame.
  Check(v(45, 55, 98) == kGpu, "detector: GPU full, render thread 55% busy -> GPU");
  // CPU-bound airfield: render thread busy all frame, GPU at 70%.
  Check(v(40, 97, 70) == kCpu, "detector: render thread 97%, GPU 70% -> CPU");
  Check(v(40, 95, 88) == kCpu, "detector: render thread 95%, GPU 88% -> CPU");
  // Both full: no clear limit.
  Check(v(40, 96, 97) == kMixed, "detector: both near full (GPU 97%) -> mixed");
  Check(v(67, 93, 99) == kGpu && v(67, 99, 98) == kGpu,
        "detector: GPU at 98% or more is GPU-bound even with a busy (spin-waiting) render thread (live airfield case)");
  // Frame cap / half-rate quantisation: neither full.
  Check(v(45, 50, 60) == kCapped, "detector: render thread 50%, GPU 60% -> capped");
  Check(v(90, 88, 60) == kCpu, "detector: GPU with headroom, render thread 88% -> CPU");
  Check(v(45, 88, 95) == kMixed, "detector: GPU full but the render thread 88% busy -> mixed");
  Check(v(45, 70, 85) == kMixed, "detector: between the thresholds -> mixed");
  Check(v(2, 50, 99) == kNone, "detector: under 3 frames (loading, menu) -> none");
  Check(v(45, -1, 99) == kNone, "detector: no render-thread reading -> none");
  Check(v(45, 95, -1) == kCpu && v(45, 60, -1) == kNone, "detector: no GPU reading: only a full render thread is CPU");
  // Thresholds are honoured.
  t.gpuBusyPct = 98;
  Check(v(45, 55, 97) == kMixed, "detector: GpuBusyPct=98 makes 97% not GPU-bound");
  t.gpuFullPct = 101;
  Check(v(67, 93, 99) == kMixed, "detector: GpuFullPct=101 turns the GPU-full rule off");
}

// ---- Stages ----
void Stages() {
  StageSettings s0 = ForStage(0, 0xf, 2), s1 = ForStage(1, 0xf, 2), s2 = ForStage(2, 0xf, 2), s3 = ForStage(3, 0xf, 2);
  Check(s0.shadowSplit == 0xf && s0.gbHelpers == 2 && !s0.pause, "stages: 0 = as configured");
  Check(s1.shadowSplit == 0x8 && s1.gbHelpers == 2 && !s1.pause, "stages: 1 = shadow split 0xf -> 0x8");
  Check(s2.shadowSplit == 0 && s2.gbHelpers == 0 && !s2.pause, "stages: 2 = no helper lists (split 0, G-buffer 0)");
  Check(s3.shadowSplit == 0 && s3.gbHelpers == 0 && s3.pause, "stages: 3 = recorders paused");
  Check(ForStage(1, 0x3, 2).shadowSplit == 0, "stages: a configured split without cascade 3 has no helpers in stage 1");
  Check(UsableStages(true, true, 0xf, 2) == 0xf, "stages: both recorders, split 0xf, helpers 2: all 4 stages");
  Check(UsableStages(true, false, 0x8, 2) == (1u | 4u | 8u),
        "stages: split already 0x8: stage 1 skipped (it would change nothing)");
  Check(UsableStages(false, true, 0xf, 2) == (1u | 4u | 8u), "stages: G-buffer recorder alone: 0, 2, 3");
  Check(UsableStages(false, true, 0xf, 0) == (1u | 8u), "stages: G-buffer recorder without helpers: 0, 3");
  Check(UsableStages(false, false, 0xf, 2) == 1u, "stages: no recorder: only stage 0");
}

// ---- Governor hysteresis and transitions ----
void Hysteresis() {
  GovConfig c;  // window 8, need 6, dwell 10
  Governor g;
  double t = 0;
  auto feed = [&](Verdict v, int n) {
    int changes = 0;
    for (int i = 0; i < n; ++i) {
      t += 1;
      changes += g.Tick(v, t, c, 0xf) != 0;
    }
    return changes;
  };
  g.Reset(0);
  // 5 GPU seconds of 8: not enough.
  feed(kGpu, 5);
  const int noise = feed(kCpu, 1) + feed(kGpu, 0) + feed(kMixed, 2);
  Check(noise == 0 && g.stage == 0, "governor: 5 of 8 s GPU-bound is not enough (noise ignored)");
  // Sustained GPU-bound: one step after 6 s, never before the dwell.
  g.Reset(t);
  int steps = feed(kGpu, 9);
  Check(steps == 0 && g.stage == 0, "governor: no step inside the minimum dwell (10 s) even when GPU-bound");
  steps = feed(kGpu, 1);
  Check(steps == 1 && g.stage == 1, "governor: GPU-bound for the window and the dwell -> stage 1");
  // The window restarts in the new stage: the next step needs 10 s more.
  steps = feed(kGpu, 9);
  Check(steps == 0 && g.stage == 1, "governor: stage 1 held for its dwell");
  steps = feed(kGpu, 1);
  Check(g.stage == 2, "governor: still GPU-bound -> stage 2");
  feed(kGpu, 10);
  Check(g.stage == 3, "governor: still GPU-bound -> stage 3 (paused)");
  steps = feed(kGpu, 30);
  Check(steps == 0 && g.stage == 3, "governor: stage 3 is the last (no further step)");
  // Mixed holds the stage.
  steps = feed(kMixed, 30);
  Check(steps == 0 && g.stage == 3, "governor: mixed verdicts hold the stage");
  // CPU-bound: step back up, one stage per dwell.
  steps = feed(kCpu, 10);
  Check(steps == 1 && g.stage == 2, "governor: CPU-bound -> back up to stage 2");
  steps = feed(kCapped, 10);
  Check(steps == 1 && g.stage == 1, "governor: capped (GPU headroom) also steps up -> stage 1");
  // Bounce: GPU-bound again right after stepping up from stage 2 -> back down; the next up-step from 2 waits longer.
  steps = feed(kGpu, 10);
  Check(steps == 1 && g.stage == 2 && g.bounces == 1 && g.UpDwell(c, 2) == 2.0 * c.dwellSec,
        "governor: a step down soon after a step up from the same stage is a bounce (its up-dwell doubles)");
  steps = feed(kCpu, 10);
  Check(steps == 0 && g.stage == 2, "governor: after a bounce the step up waits longer (no thrash)");
  steps = feed(kCpu, 10);
  Check(steps == 1 && g.stage == 1, "governor: ... and comes after the doubled dwell");
  // Repeated bounces are capped.
  for (int k = 0; k < 10; ++k) {
    feed(kGpu, 10);
    feed(kCpu, static_cast<int>(g.UpDwell(c, 2)) + 1);
  }
  Check(g.UpDwell(c, 2) <= c.maxDwellSec, "governor: the up-dwell is capped (MaxDwell)");
  // Decay: a step up that held for the bounce time halves the penalty.
  const double before = g.UpDwell(c, 2);
  feed(kMixed, c.bounceSec + 2);
  Check(g.UpDwell(c, 2) < before || before <= c.dwellSec, "governor: a step up that held relaxes the up-dwell");
  // Count stage changes over a long alternating run: at most one per dwell.
  Governor h;
  h.Reset(0);
  double tt = 0;
  int changes = 0;
  for (int i = 0; i < 600; ++i) {
    tt += 1;
    changes += h.Tick((i / 3) % 2 ? kGpu : kCpu, tt, c, 0xf) != 0;  // flips every 3 s
  }
  Check(changes == 0, "governor: verdicts flipping every 3 s never reach 6 of 8: no change in 10 min");
  Governor h2;
  h2.Reset(0);
  tt = 0;
  changes = 0;
  for (int i = 0; i < 1200; ++i) {
    tt += 1;
    changes += h2.Tick((i / 12) % 2 ? kGpu : kCpu, tt, c, 0xf) != 0;  // flips every 12 s
  }
  Check(changes <= 1200 / c.dwellSec, "governor: slow flips change at most once per dwell");
  // Disabled: never steps.
  GovConfig off = c;
  off.enabled = false;
  Governor d;
  d.Reset(0);
  int dc = 0;
  for (int i = 1; i < 100; ++i) dc += d.Tick(kGpu, i, off, 0xf) != 0;
  Check(dc == 0 && d.stage == 0, "governor: Enabled=0 never steps");
  // Usable stages: skipped stages and a stage that stops applying.
  Governor u;
  u.Reset(0);
  double tu = 0;
  for (int i = 0; i < 10; ++i) u.Tick(kGpu, ++tu, c, 1u | 4u | 8u);
  Check(u.stage == 2, "governor: an unusable stage is skipped (0 -> 2)");
  const int r = u.Tick(kMixed, ++tu, c, 1u);
  Check(r == -1 && u.stage == 0, "governor: no recorder left -> back to stage 0 at once");
}

// ---- fps proof: each step must show its effect on fps ----
// Model scene (the F-4 F2 case): GPU-bound with the recorders; the helper
// stages gain a little, but pausing the recorders moves their work to the
// render thread, which becomes the limit (verdict CPU) and fps drops.
struct Scene {
  double fps[kStages];
  Verdict verdict[kStages];
};
struct RunStats {
  int changes = 0, attempts3 = 0, reverts = 0, kept = 0, secondsAt3 = 0, finalStage = 0;
};
RunStats RunScene(const Scene& sc, int seconds, int startStage = 0) {
  GovConfig c;
  Governor g;
  g.stage = startStage;
  g.Reset(0);
  RunStats r;
  for (int t = 1; t <= seconds; ++t) {
    const double noise = ((t * 7919) % 11 - 5) * 0.01;  // +-0.05 fps, deterministic
    const int st = g.stage;
    const int d = g.Tick(sc.verdict[st], sc.fps[st] + noise, t, c, 0xf);
    r.changes += d != 0;
    if (g.lastEvent == kEvDown && g.stage == 3) r.attempts3++;
    r.reverts += g.lastEvent == kEvRevertDown || g.lastEvent == kEvRevertUp;
    r.kept += g.lastEvent == kEvKept;
    r.secondsAt3 += g.stage == 3;
  }
  r.finalStage = g.stage;
  return r;
}

void FpsProof() {
  // 1. Pausing lowers fps (the render thread becomes the limit): stages 1 and 2 kept (+3%), stage 3 reverted and
  //    blocked with a doubling back-off.
  const Scene f2{{45.0, 46.5, 48.0, 43.0}, {kGpu, kGpu, kGpu, kCpu}};
  const RunStats a = RunScene(f2, 3600);
  Check(a.kept == 2 && a.finalStage == 2, "governor fps proof: helper stages that raise fps (+3%) are kept");
  Check(a.attempts3 >= 1 && a.attempts3 <= 4 && a.reverts == a.attempts3,
        "governor fps proof: pausing that lowers fps is reverted every time, retried at most 4 times in an hour "
        "(300, 600, 1200, 2400 s back-off)");
  Check(a.secondsAt3 <= a.attempts3 * 23 && a.changes <= 6 + 2 * a.attempts3,
        "governor fps proof: the paused stage lasts only its trials (no thrash)");
  printf("     F2 model: %d stage changes, %d pause trials, %d s paused in an hour\n", a.changes, a.attempts3,
         a.secondsAt3);
  // 2. Without the fps proof (verdict only) the same scene would bounce between stage 2 and 3.
  {
    GovConfig c;
    Governor g;
    g.Reset(0);
    int changes = 0;
    for (int t = 1; t <= 3600; ++t) changes += g.Tick(f2.verdict[g.stage], t, c, 0xf) != 0;
    Check(changes > 2 * a.changes, "governor fps proof: (verdict-only governor on that scene: many more changes)");
  }
  // 3. A step down with a gain under MinGainPct (2%) is reverted.
  const Scene flat{{45.0, 45.5, 45.5, 45.5}, {kGpu, kGpu, kGpu, kGpu}};
  const RunStats b = RunScene(flat, 600);
  Check(b.finalStage == 0 && b.reverts >= 1 && b.kept == 0,
        "governor fps proof: a step down gaining +1.1% (under MinGainPct 2%) is reverted; the governor stays at 0");
  // 4. A real GPU-bound gain is kept down to the pause.
  const Scene gpu{{45.0, 46.5, 48.0, 50.0}, {kGpu, kGpu, kGpu, kGpu}};
  const RunStats c4 = RunScene(gpu, 600);
  Check(c4.finalStage == 3 && c4.reverts == 0 && c4.kept == 3, "governor fps proof: steps that pay off are kept (stage 3)");
  // 5. A step up that lowers fps is reverted (start paused, verdict capped, the full recorders cost fps here).
  const Scene up{{44.0, 44.0, 44.0, 46.0}, {kCapped, kCapped, kCapped, kCapped}};
  const RunStats d = RunScene(up, 600, 3);
  Check(d.finalStage == 3 && d.reverts >= 1 && d.changes <= 2 * d.reverts,
        "governor fps proof: a step up that lowers fps is reverted and stays reverted (blocked)");
  // 6. Inconclusive trial (no frames after the step): the step stays.
  {
    GovConfig c;
    Governor g;
    g.Reset(0);
    for (int t = 1; t <= 10; ++t) g.Tick(kGpu, 45.0, t, c, 0xf);
    const bool down = g.stage == 1 && g.trial;
    int ev = 0;
    for (int t = 11; t <= 40; ++t) {
      g.Tick(kNone, -1.0, t, c, 0xf);
      if (g.lastEvent != kEvNone) ev = g.lastEvent;
    }
    Check(down && ev == kEvInconclusive && g.stage == 1,
          "governor fps proof: a trial without frames (menu, loading) keeps the step");
    // bugfix-07: that unproven step does not survive a mission change.
    const int d = g.MissionChange(41);
    Check(d == -1 && g.stage == 0 && g.lastEvent == kEvMission && g.unprovenFrom == -1 && g.MissionChange(42) == 0,
          "governor: a mission change reverts the step kept without an fps verdict (once)");
  }
  // bugfix-07: a step proven by its trial stays at a mission change; a trial running at it is dropped.
  {
    GovConfig c;
    Governor g;
    g.Reset(0);
    int kept = 0;
    for (int t = 1; t <= 60 && !kept; ++t) {
      g.Tick(kGpu, g.stage == 1 ? 50.0 : 45.0, t, c, 0xf);
      kept += g.lastEvent == kEvKept;
    }
    const int stageKept = g.stage;
    const bool stays = kept && g.MissionChange(61) == 0 && g.stage == stageKept;
    Governor h;
    h.Reset(0);
    for (int t = 1; t <= 12; ++t) h.Tick(kGpu, 45.0, t, c, 0xf);
    const bool inTrial = h.trial && h.stage == 1;
    const int dh = h.MissionChange(13);
    Check(stays && stageKept == 1 && inTrial && dh == -1 && h.stage == 0 && !h.trial,
          "governor: a mission change keeps a proven step and undoes a step still in its trial");
  }
  // 7. Drift: fps rises 0.1 fps/s on its own, the step does nothing. Before/after alone sees +5% and keeps it;
  //    the A-B-A reference (the old stage rechecked) cancels the drift and reverts.
  {
    auto run = [](int recheck) {
      GovConfig c;
      c.recheckSec = recheck;
      Governor g;
      g.Reset(0);
      int kept = 0, reverted = 0;
      for (int t = 1; t <= 60; ++t) {
        g.Tick(kGpu, 45.0 + 0.1 * t, t, c, 0xf);
        kept += g.lastEvent == kEvKept;
        reverted += g.lastEvent == kEvRevertDown || g.lastEvent == kEvUnsteady;
      }
      return std::make_pair(kept, reverted);
    };
    const auto plain = run(0), paired = run(10);
    Check(plain.first == 1 && paired.first == 0 && paired.second == 1,
          "governor fps proof: a drifting scene fools before/after (kept); the paired A-B-A trial does not keep it");
  }
  // 7b. A step change instead of a drift (live 2026-10-11): the before window caught a 48 fps dip, the scene is
  //     66 fps afterwards whatever the stage. A and A' disagree: A' alone is the reference, and the step goes.
  {
    GovConfig c;
    Governor g;
    g.Reset(0);
    int kept = 0, reverted = 0, unsteady = 0;
    for (int t = 1; t <= 60; ++t) {
      g.Tick(kGpu, t <= 10 ? 48.0 : 66.0 + (g.stage == 1 ? 0.4 : 0.0), t, c, 0xf);
      kept += g.lastEvent == kEvKept;
      reverted += g.lastEvent == kEvRevertDown;
      unsteady += g.lastEvent == kEvUnsteady;
    }
    Check(kept == 0 && reverted == 0 && unsteady == 1 && g.stage == 0,
          "governor fps proof: a dip in the before window gives no verdict: the step down is undone, not kept");
  }
  // 7c. A step up during a scene change: no verdict, the step toward the configuration stays.
  {
    GovConfig c;
    Governor g;
    g.stage = 1;
    g.Reset(0);
    int unsteady = 0;
    for (int t = 1; t <= 60; ++t) {
      g.Tick(kCpu, t <= 10 ? 63.0 : 68.5, t, c, 0xf);
      unsteady += g.lastEvent == kEvUnsteady;
    }
    Check(unsteady == 1 && g.stage == 0 && g.Blocked(1, 50),
          "governor fps proof: a step up during a scene change has no verdict and stays (stage 1 waits 60 s)");
  }
  // 7d. A scene that keeps changing (every trial unsteady): the waits double, so trials get rare.
  {
    GovConfig c;
    Governor g;
    g.Reset(0);
    int trials = 0;
    for (int t = 1; t <= 3600; ++t) {
      const double fps = (t / 25) % 2 ? 60.0 : 68.0;  // the scene flips every 25 s, whatever the stage
      g.Tick(kGpu, fps, t, c, 0xf);
      trials += g.lastEvent == kEvDown;
    }
    Check(trials <= 8 && g.stage == 0,
          "governor fps proof: a scene that keeps changing is retried ever more rarely (waits 60, 120, 240 s...)");
    printf("     changing scene: %d trials in an hour\n", trials);
  }
  // 8. A static GPU-bound scene with +-3% per-second noise and no real effect of any stage: mostly stage 0, rare
  //    retries, never a kept step on noise.
  {
    GovConfig c;
    Governor g;
    g.Reset(0);
    uint32_t rng = 12345;
    int kept = 0, trials = 0, secondsDown = 0, changes = 0;
    for (int t = 1; t <= 3600; ++t) {
      rng = rng * 1664525u + 1013904223u;
      const double noise = ((rng >> 8) % 6001) / 1000.0 - 3.0;  // -3..+3 %
      const int d = g.Tick(kGpu, 60.0 * (1.0 + noise / 100.0), t, c, 0xf);
      changes += d != 0;
      kept += g.lastEvent == kEvKept;
      trials += g.lastEvent == kEvDown;
      secondsDown += g.stage > 0;
    }
    Check(kept == 0 && trials <= 5 && secondsDown <= trials * 24 && g.stage == 0,
          "governor fps proof: +-3% noise on a static scene: no step kept, at most 5 trials an hour, stage 0");
    printf("     noisy static scene: %d trials, %d s off stage 0, %d stage changes in an hour\n", trials, secondsDown,
           changes);
  }
}

// ---- Apply path: pause/resume through the kill-switch path ----
struct RecSave {
  Config cfg = g_cfg;
  int shState = shrec::g_state.load(), gbState = gbrec::g_state.load();
  bool shOn = shrec::g_on.load(), gbOn = gbrec::g_on.load();
  uint32_t split = shrec::g_split.load(), gbHelpers = gbrec::g_helpers.load();
  bool onGb = shadowinst::g_onGb.load(), gbInst = shadowinst::g_gbInstalled.load();
  bool collectGb = shadowinst::g_collectGb.load();
  bool onRec = shadowinst::g_onRec.load(), collect = shadowinst::g_collect.load();
  int stage = g_govStage.load();
  bool engineOff = g_engineOff.load();
  int heapState = frameheap::g_state.load();
  ~RecSave() {
    frameheap::g_state = heapState;
    g_cfg = cfg;
    shrec::g_state = shState;
    gbrec::g_state = gbState;
    shrec::g_on = shOn;
    gbrec::g_on = gbOn;
    shrec::g_split = split;
    gbrec::g_helpers = gbHelpers;
    shadowinst::g_onGb = onGb;
    shadowinst::g_gbInstalled = gbInst;
    shadowinst::g_collectGb = collectGb;
    shadowinst::g_onRec = onRec;
    shadowinst::g_collect = collect;
    g_govStage = stage;
    g_engineOff = engineOff;
  }
};

void ApplyPath() {
  RecSave save;
  // Both recorders "ready" (Install returns at once) with the app's configuration.
  g_cfg.shadowRecorder = true;
  g_cfg.gbufferRecorder = true;
  g_cfg.shadowInst = true;
  g_cfg.gbufferBatch = false;
  g_cfg.shadowRecorderSplit = 0xf;
  g_cfg.gbufferRecorderHelpers = 2;
  shrec::g_state = 1;
  gbrec::g_state = 1;
  frameheap::g_state = 1;  // the reset hooks (the recorders' recycled-heap guard) installed
  shadowinst::g_onGb = true;
  shadowinst::g_gbInstalled = true;
  g_engineOff = false;
  struct Want {
    int stage;
    bool on;
    uint32_t split, helpers;
  };
  const Want want[] = {{0, true, 0xf, 2}, {1, true, 0x8, 2}, {2, true, 0, 0}, {3, false, 0, 0},
                       {2, true, 0, 0},   {1, true, 0x8, 2}, {0, true, 0xf, 2}};
  bool ok = true;
  for (const Want& w : want) {
    perfmon::SetStage(w.stage);
    ok &= shrec::g_on.load() == w.on && gbrec::g_on.load() == w.on && shrec::g_split.load() == w.split &&
          gbrec::g_helpers.load() == w.helpers && g_govStage.load() == w.stage;
  }
  Check(ok, "governor apply: stages 0-3-0 set the split, the G-buffer helpers and pause/resume both recorders");
  // Kill switch (SetEngineOff's recorder part): off wins over every stage; back on restores the governor's stage.
  auto engine = [](bool off) {
    g_engineOff = off;
    ApplyShadowRecorder();
    ApplyGBufferRecorder();
  };
  perfmon::SetStage(3);
  engine(true);
  const bool offOk = !shrec::g_on.load() && !gbrec::g_on.load();
  engine(false);
  const bool stillPaused = !shrec::g_on.load() && !gbrec::g_on.load() && g_govStage.load() == 3;
  perfmon::SetStage(1);
  engine(true);
  engine(false);
  const bool backOn = shrec::g_on.load() && gbrec::g_on.load() && shrec::g_split.load() == 0x8;
  Check(offOk && stillPaused && backOn,
        "governor apply: the kill switch turns both off; back on keeps the governor's stage (3 paused, 1 on with 0x8)");
  // Benchmark start: back to stage 0 (the A/B measures the configured features).
  perfmon::SetStage(3);
  perfmon::GovForBench();
  Check(g_govStage.load() == 0 && shrec::g_on.load() && gbrec::g_on.load() && shrec::g_split.load() == 0xf &&
            gbrec::g_helpers.load() == 2,
        "governor apply: a benchmark start puts stage 0 back (configured split and helpers, recorders on)");
  // An ini re-read (LoadConfig's Apply calls) keeps the stage.
  perfmon::SetStage(2);
  ApplyShadowRecorder();
  ApplyGBufferRecorder();
  Check(shrec::g_split.load() == 0 && gbrec::g_helpers.load() == 0 && shrec::g_on.load(),
        "governor apply: re-applying the ini keeps the governor's stage");
  // Faster shadow drawing off: both recorders stay on, and their keys are still collected.
  g_cfg.shadowInst = false;
  ApplyGBufferBatch();
  ApplyShadowRecorder();
  ApplyGBufferRecorder();
  Check(shrec::g_on.load() && gbrec::g_on.load() && GbKeysWanted() && shadowinst::g_onRec.load(),
        "recorders: on, with their keys wanted, when shadow instancing is off");
  // ... and governed: with the shadow recorder off too, the G-buffer recorder's helpers can still be stepped down.
  {
    const bool rec0 = g_cfg.shadowRecorder, batch0 = g_cfg.gbufferBatch;
    g_cfg.shadowRecorder = false;
    const uint32_t stages = UsableStages(perfmon::ShadowRecGovernable(), perfmon::GBufferRecGovernable(), 0xf, 2);
    g_cfg.gbufferBatch = true;  // no batching without shadow instancing (GbBatchingOn): the recorder runs
    const bool idleBatch = perfmon::GBufferRecGovernable();
    g_cfg.shadowInst = true;  // batching: the recorder is off
    const bool batching = perfmon::GBufferRecGovernable();
    g_cfg.shadowInst = false;
    g_cfg.shadowRecorder = rec0, g_cfg.gbufferBatch = batch0;
    Check(stages == (1u | 4u | 8u) && idleBatch && !batching,
          "governor: the G-buffer recorder alone has its stages with shadow instancing off, none while G-buffer batching runs");
  }
  g_cfg.shadowInst = true;
  // A latched recorder is not governed (UsableStages from what can run).
  shrec::g_disabled = true;
  const bool shGov = perfmon::ShadowRecGovernable();
  shrec::g_disabled = false;
  Check(!shGov && perfmon::GBufferRecGovernable(), "governor apply: a latched recorder is left out of the stages");
  perfmon::SetStage(0);
  // Concurrency: a render-thread stand-in arming jobs (reads of on/split/helpers) while the worker steps.
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> bad{0}, reads{0};
  std::thread reader([&] {
    while (!stop.load()) {
      const bool on = shrec::g_on.load();
      const uint32_t sp = shrec::g_split.load(), hp = gbrec::g_helpers.load();
      if (sp != 0xf && sp != 0x8 && sp != 0) bad++;
      if (hp != 2 && hp != 0) bad++;
      (void)on;
      reads++;
    }
  });
  // The reader must really overlap the steps (a busy machine may start it late): wait for it, then step until it
  // has read many times (bounded).
  for (int i = 0; i < 5000 && reads.load() == 0; ++i) Sleep(1);
  const uint64_t r0 = reads.load();
  const ULONGLONG until = GetTickCount64() + 10000;
  for (int i = 0; (i < 4000 || reads.load() < r0 + 1000) && GetTickCount64() < until; ++i) perfmon::SetStage(i % 4);
  stop = true;
  reader.join();
  perfmon::SetStage(0);
  printf("     concurrent arming: %llu reads, %llu outside a stage's values%c", static_cast<unsigned long long>(reads.load()),
         static_cast<unsigned long long>(bad.load()), 10);
  Check(bad.load() == 0 && reads.load() > 0,
        "governor apply: concurrent arming reads only ever see a stage's split/helpers values");
}

// ---- G-buffer stale start across a pause ----
void StaleAcrossPause() {
  using namespace gbrec;
  // Timeline (QPC ticks): frame entries every 100. A job started by the sort at 250 (frame 2, before its entry
  // at 260); the recorder pauses at 255. Paused entries at 260, 360, 460; resume before the entry at 560.
  int64_t mark = 160;           // the last active entry (frame 1)
  const int64_t tStart = 250;
  int64_t markOld = mark;       // before the fix: not advanced while paused
  for (int64_t e : {260, 360, 460}) mark = e;  // the fix: advanced at paused entries
  const int64_t lastPass = 170;
  const int64_t prevNew = lastPass > mark ? lastPass : mark;
  const int64_t prevOld = lastPass > markOld ? lastPass : markOld;
  Check(StaleStart(kStartRun, 0, tStart, prevNew),
        "gbuffer rec pause: a job started just before a pause is stale at the first entry after the resume");
  Check(!StaleStart(kStartRun, 0, tStart, prevOld),
        "gbuffer rec pause: (without the advancing mark it was not: only the vector check at the pass stopped it)");
  Check(!StaleStart(kStartRun, 0, 470, prevNew) && !StaleStart(kStartArmed, 0, 100, prevNew) &&
            !StaleStart(kStartRun, 7, 100, prevNew),
        "gbuffer rec pause: a start after the last entry, an unstarted job or one given to an entry is not stale");
}

// ---- Issue #3 (0.5.8): Alt+Shift+F11 off and back on in flight ----
// Replays the field log's sequence (dcsqvcull-1.log 20:34:38.190 OFF, 5 s of frames off, 20:34:43.49 ON in the
// middle of a frame, the recorder's first frames back on) through the code that decides it: the kill switch's
// generation step, the frame-heap reset hook with FrameHeap=off(killswitch), the G-buffer recorder's render
// entry and the pass's arming rule, and a re-record of a job from before the switch.
void __fastcall NoHeapReset(void*) {}

void KillSwitchReplay() {
  using namespace gbrec;
  RecSave save;
  const DWORD tid0 = g_renderTid;
  void* const rg0 = g_gbRg;
  const bool dis0 = g_disabled.load(), sd0 = g_shutdown.load(), batch0 = gbbatch::g_on.load(),
             chained0 = gbreccount::g_chained.load(), heapOn0 = g_frameHeapOn.load();
  const int64_t scene0 = g_sceneChangeQpc.load();
  const auto reset0 = frameheap::g_origReset;
  static int rg;
  g_renderTid = GetCurrentThreadId();
  g_gbRg = &rg;
  g_state = 1;
  g_disabled = false;
  g_shutdown = false;
  gbbatch::g_on = false;
  gbreccount::g_chained = false;
  frameheap::g_origReset = &NoHeapReset;
  g_frameHeapOn = true;
  Job* j = NewJob();
  uint8_t* bad = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1 << 16, MEM_RESERVE, PAGE_NOACCESS));
  if (!j || !bad) {
    QvSkip("kill switch replay: no job memory\n");
  } else {
    // Engine ON: a frame the recorder sees from its render entry; a job of that frame (its pass queued re-records).
    g_on = true;
    frameheap::HookReset<0>(nullptr);
    OnRenderBody(&rg, nullptr);
    const bool armOn = PassMayArm(false) && !PassMayArm(true);
    j->n = 4;
    for (uint32_t i = 0; i < 4; ++i) {
      j->snap[i] = bad;  // reading a renderable faults: the test sees any read
      j->cands[i] = Cand();
      j->cands[i].item = i;
      j->cands[i].alive = 1;
    }
    j->heapGen = g_frameHeapGen.load();
    j->tStart = defrec::Qpc();
    j->redoStop = 0;
    // 20:34:38.190 OFF: the switch's generation step, then the recorders off (SetEngineOff's order).
    OnEngineSwitch();
    g_on = false;
    g_frameHeapOn = false;  // FrameHeap=off(killswitch): the slabs stop, the reset hooks stay
    const bool staleAtOff = HeapRecycled(*j) && shrec::SceneChanging(j->tStart);
    // 5 s off: DCS keeps resetting its frame heap every frame; the hooks keep counting.
    const uint64_t g1 = g_frameHeapGen.load();
    for (int f = 0; f < 3; ++f) {
      frameheap::HookReset<0>(nullptr);
      OnRenderBody(&rg, nullptr);
    }
    const bool genMoved = g_frameHeapGen.load() == g1 + 3;
    const bool noArmOff = !PassMayArm(false);
    // 20:34:43.49 ON between this frame's render entry and its G-buffer passes: those passes do not arm.
    g_on = true;
    g_frameHeapOn = true;
    OnEngineSwitch();
    const bool noArmMid = !PassMayArm(false);
    // The next frame: its entry is seen active, its passes arm again.
    frameheap::HookReset<0>(nullptr);
    OnRenderBody(&rg, nullptr);
    const bool armNext = PassMayArm(false);
    // A re-record of the job from before the switch, run late (the field fault's path, RecordRange <- RedoMain):
    // stopped by the generation before its first read of a renderable.
    defrec::Worker w;
    Piece p = Piece();
    p.candFirst = 0;
    p.candEnd = 4;
    p.redo = 1;
    j->recycled = 0;
    const bool stoppedGen = !RecordRange(w, *j, p, 0) && j->recycled.load() == 1;
    // A re-record of this frame's job queued past its pass: stopped by redoStop, still before any read.
    j->heapGen = g_frameHeapGen.load();
    j->recycled = 0;
    j->redoStop = 1;
    const bool stoppedPass = !HeapRecycled(*j) && !RecordRange(w, *j, p, 0) && j->recycled.load() == 0;
    // A fault that still slips in within 2 s of the switch is contained per job, even on the current generation.
    const bool contained = RecycledFilter(EXCEPTION_ACCESS_VIOLATION, *j) == EXCEPTION_EXECUTE_HANDLER;
    printf("     kill switch replay: generation %llu -> %llu over 3 frames off; arm on %d, off %d, mid-frame %d, next %d\n",
           static_cast<unsigned long long>(g1), static_cast<unsigned long long>(g_frameHeapGen.load()), armOn,
           !noArmOff, !noArmMid, armNext);
    Check(armOn && staleAtOff && genMoved,
          "kill switch replay: the switch makes the jobs in flight stale; the frame-heap generation keeps moving while "
          "FrameHeap is off (the reset hooks stay; only the slabs stop)");
    Check(noArmOff && noArmMid && armNext,
          "kill switch replay: no pass arms a job while off, nor in the frame the switch came back on in the middle "
          "of; the next frame's passes do");
    Check(stoppedGen && stoppedPass && contained,
          "kill switch replay: a late re-record stops before reading a renderable (heap generation, its pass over); a "
          "fault near the switch is contained per job");
    g_recycledFaults = 0;
  }
  if (bad) VirtualFree(bad, 0, MEM_RELEASE);
  if (j) FreeJob(j);
  frameheap::g_origReset = reset0;
  g_frameHeapOn = heapOn0;
  g_sceneChangeQpc = scene0;
  gbreccount::g_chained = chained0;
  gbbatch::g_on = batch0;
  g_shutdown = sd0;
  g_disabled = dis0;
  g_gbRg = rg0;
  g_renderTid = tid0;
}

// ---- gb_rec live crash 2026-10-11 20:09:55: workers reading a recycled frame heap ----
int FaultUnder(gbrec::Job& j, volatile int* bad, bool* handled) {
  __try {
    return *bad;
  } __except ((*handled = gbrec::RecycledFilter(GetExceptionCode(), j) == EXCEPTION_EXECUTE_HANDLER) ? 1 : 0) {
    return -1;
  }
}

void* g_unwound[8];
int g_unwoundN = 0;
int UnwindProbeFilter(EXCEPTION_POINTERS* ep) {
  g_unwoundN = defrec::Pool::UnwindFrames(*ep->ContextRecord, g_unwound, 8);
  return EXCEPTION_EXECUTE_HANDLER;
}
__declspec(noinline) int UnwindProbe(volatile int* bad) {
  __try {
    return *bad;
  } __except (UnwindProbeFilter(GetExceptionInformation())) {
    return -1;
  }
}

void RecycledHeap() {
  using namespace gbrec;
  Job* j = NewJob();
  if (!j) {
    QvSkip("gbuffer rec recycled heap: no job memory\n");
    return;
  }
  // The job's renderables: unmapped memory, as recycled frame-heap bytes give a garbage item pointer.
  uint8_t* bad = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1 << 16, MEM_RESERVE, PAGE_NOACCESS));
  j->n = 100;
  for (size_t i = 0; i < 100 && i < kMaxItems; ++i) j->snap[i] = bad;
  j->heapGen = g_frameHeapGen.load();
  j->recycled = 0;
  j->preNext = 0;
  j->preDone = 0;
  Check(!HeapRecycled(*j), "gbuffer rec heap: a job started in this frame is not recycled");
  g_frameHeapGen.fetch_add(1);  // DCS resets the frame heap: the next frame began
  PreChunks(*j, 0);
  Check(HeapRecycled(*j) && j->recycled.load() == 1 && j->preDone.load() == 100,
        "gbuffer rec heap: stage A after the heap reset counts its chunks without reading a renderable (no fault, "
        "the primary is not left waiting)");
  bool handled = false;
  const int r = FaultUnder(*j, reinterpret_cast<volatile int*>(bad), &handled);
  const uint64_t faults = g_recycledFaults.load();
  Check(r == -1 && handled && faults >= 1,
        "gbuffer rec heap: a fault on a recycled heap is contained per job (the recorder is not latched off)");
  j->heapGen = g_frameHeapGen.load();
  Check(RecycledFilter(EXCEPTION_ACCESS_VIOLATION, *j) == EXCEPTION_CONTINUE_SEARCH &&
            RecycledFilter(EXCEPTION_INT_DIVIDE_BY_ZERO, *j) == EXCEPTION_CONTINUE_SEARCH,
        "gbuffer rec heap: a fault on a live heap is not swallowed (still latches: a real bug)");
  g_recycledFaults = 0;
  VirtualFree(bad, 0, MEM_RELEASE);
  FreeJob(j);
  // The shadow recorder's jobs: the same guard (stage A, commit, recording; per-job containment).
  {
    shrec::Job* sj = shrec::NewJob();
    if (!sj) {
      QvSkip("shadow rec recycled heap: no job memory\n");
    } else {
      uint8_t* bad3 = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1 << 16, MEM_RESERVE, PAGE_NOACCESS));
      sj->n = 100;
      for (size_t i = 0; i < 100; ++i) sj->snap[i] = bad3;
      sj->heapGen = g_frameHeapGen.load();
      sj->recycled = 0;
      sj->preNext = 0;
      sj->preDone = 0;
      const bool live = !shrec::HeapRecycled(*sj);
      g_frameHeapGen.fetch_add(1);
      shrec::PreChunks(*sj, 0);
      Check(live && shrec::HeapRecycled(*sj) && sj->recycled.load() == 1 && sj->preDone.load() == 100,
            "shadow rec heap: stage A after the heap reset reads no caster and counts its chunks");
      bool handled2 = false;
      int r2 = 0;
      __try {
        r2 = *reinterpret_cast<volatile int*>(bad3);
      } __except ((handled2 = shrec::RecycledFilter(GetExceptionCode(), *sj) == EXCEPTION_EXECUTE_HANDLER) ? 1 : 0) {
        r2 = -1;
      }
      sj->heapGen = g_frameHeapGen.load();
      Check(r2 == -1 && handled2 && shrec::RecycledFilter(EXCEPTION_ACCESS_VIOLATION, *sj) == EXCEPTION_CONTINUE_SEARCH,
            "shadow rec heap: a fault on a recycled heap is contained per job, one on a live heap is not");
      sj->heapGen = 0;
      Check(!shrec::HeapRecycled(*sj), "shadow rec heap: a job not started by StartJob (tests) is never recycled");
      shrec::g_recycledFaults = 0;
      VirtualFree(bad3, 0, MEM_RELEASE);
      shrec::FreeJob(sj);
    }
  }
  // The pool's fault line: module+offset of the fault and the frames below it.
  uint8_t* bad2 = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE, PAGE_NOACCESS));
  UnwindProbe(reinterpret_cast<volatile int*>(bad2));
  VirtualFree(bad2, 0, MEM_RELEASE);
  char at[160] = {};
  if (g_unwoundN) defrec::Pool::ModOff(g_unwound[0], at, sizeof(at));
  Check(g_unwoundN >= 3 && strstr(at, ".exe+0x") != nullptr,
        "pool fault line: the faulting address as module+offset and an unwound stack");
  printf("     fault at %s, %d frames\n", at, g_unwoundN);
}

// ---- Status word R30 bits ----
void StatusBits() {
  using namespace qvstatus;
  const uint64_t w = Pack(true, true, 12, 0, 18);
  const uint64_t x = WithExtras(w, true, 3, kGpu, true);
  Check(Warming(x) && GovernorStage(x) == 3 && qvstatus::Verdict(x) == 2 && GovernorOn(x) && ActiveCount(x) == 12 &&
            ConfiguredCount(x) == 18 && (x & 0xffffffffull) == (w | kWarming),
        "status word R30: warm-up bit 3, stage bits 32-33, verdict bits 34-36, governor bit 37; counts unchanged");
  Check(WithExtras(0, true, 2, 1, true) == 0, "status word R30: not running stays 0");
  Check(GovernorStage(WithExtras(w, false, 9, 4, false)) == 3 && qvstatus::Verdict(WithExtras(w, false, 0, 4, false)) == 4 &&
            !GovernorOn(WithExtras(w, false, 0, 0, false)),
        "status word R30: stage saturates at 3, capped = 4, governor off");
  const uint64_t real = ComputeStatus();
  Check(Running(real) && GovernorOn(real) == g_cfg.govEnabled, "status word R30: ComputeStatus carries the governor bit");
}

// ---- Log lines ----
void Lines() {
  // Features: 18 names, states from ComputeStatus.
  ComputeStatus();
  const std::string f = perfmon::FeatureText();
  bool names = true;
  for (const char* n : perfmon::kFeatName) names &= f.find(std::string(" ") + n + "=") != std::string::npos;
  // The app's warning filter (EngineOptimizations.cs) reads lines by these lower-case prefixes: never in this line.
  bool clean = f.find("shadow recorder") == std::string::npos && f.find("gbuffer recorder") == std::string::npos &&
               f.find("split filter") == std::string::npos && f.find("shadow inst:") == std::string::npos;
  Check(names && clean && f.rfind("features: ", 0) == 0,
        "features line: all 18 by name with a state, none of the app's warning prefixes");
  // Aggregation of synthetic seconds: fps, busy, majority verdict, engine-state filter.
  perfmon::g_secCount = 0;
  for (int i = 1; i <= 20; ++i) {
    perfmon::Sec s;
    s.t = i;
    s.frames = i <= 10 ? 45 : 60;
    s.renderPct = i <= 10 ? 55 : 95;
    s.gpuPct = i <= 10 ? 98 : 70;
    s.engineOff = i > 10;
    s.verdict = i <= 10 ? kGpu : kCpu;
    perfmon::g_sec[perfmon::g_secCount++ % perfmon::kSecs] = s;
  }
  const perfmon::Agg on = perfmon::Aggregate(0, 20, 0), off = perfmon::Aggregate(0, 20, 1);
  Check(on.n == 10 && std::fabs(on.Fps() - 45) < 1e-9 && std::fabs(on.Gpu() - 98) < 1e-9 &&
            perfmon::Majority(on) == kGpu && off.n == 10 && std::fabs(off.Fps() - 60) < 1e-9 &&
            perfmon::Majority(off) == kCpu,
        "perf aggregation: per engine state fps, busy and the majority verdict over the seconds");
  perfmon::g_secCount = 0;
  // Environment helpers: strings, never empty.
  const std::string rt = envinfo::XrRuntime(), layers = envinfo::XrLayers(), st = envinfo::Streamers();
  Check(!rt.empty() && !layers.empty() && !st.empty() && !envinfo::CpuBrand().empty(),
        "env: OpenXR runtime, layers, streamers and CPU are named (or 'none')");
  printf("     env: runtime %s; layers %s; streamers %s\n", rt.c_str(), layers.c_str(), st.c_str());
}

// ---- D3DKMT with a fake driver: RunningTime negative (RTX 5090 node 0), the process query unanswered ----
LONGLONG g_fakeRun = -3028944060LL;  // 100 ns units, counting up
bool g_fakeProcAnswers = false;
NTSTATUS APIENTRY FakeQs(const D3DKMT_QUERYSTATISTICS* q) {
  auto* w = const_cast<D3DKMT_QUERYSTATISTICS*>(q);
  if (q->Type == D3DKMT_QUERYSTATISTICS_NODE) {
    w->QueryResult.NodeInformation.GlobalInformation.RunningTime.QuadPart = g_fakeRun;
    return 0;
  }
  if (q->Type == D3DKMT_QUERYSTATISTICS_PROCESS_NODE) {
    if (!g_fakeProcAnswers) return static_cast<NTSTATUS>(0xC000000DL);
    w->QueryResult.ProcessNodeInformation.RunningTime.QuadPart = g_fakeRun / 4;
    return 0;
  }
  return static_cast<NTSTATUS>(0xC000000DL);
}
void KmtFake() {
  perfmon::g_kmt = perfmon::Kmt();
  perfmon::g_kmt.qs = &FakeQs;
  perfmon::g_kmt.ok = true;
  perfmon::g_kmt.nodes = {0};
  perfmon::g_kmt.lastAll.assign(1, 0), perfmon::g_kmt.lastProc.assign(1, 0);
  perfmon::g_kmt.haveAll.assign(1, 0), perfmon::g_kmt.haveProc.assign(1, 0);
  g_fakeProcAnswers = false;
  double a = -1, p = -1;
  // A negative counter that counts up: the first sample primes, the next ones are percentages (was: never valid,
  // -1 doubled as "no previous sample").
  const bool first = perfmon::KmtSample(&a, &p);
  bool later = true;
  int na = 0;
  for (int i = 0; i < 2 * perfmon::kKmtRetry + 2; ++i) {
    Sleep(15);
    g_fakeRun += 20000;  // 2 ms busy per sample
    double a2 = -1, p2 = -1;
    const bool ok = perfmon::KmtSample(&a2, &p2);
    later = later && ok && a2 > 0 && a2 <= 100;
    na += p2 < 0;
  }
  // The process query never answered with either handle kind: one switch, then n/a without more switching.
  const uint32_t sw = perfmon::g_kmt.switches;
  const bool unsupported = perfmon::g_kmt.procUnsupported;
  for (int i = 0; i < 3 * perfmon::kKmtRetry; ++i) {
    g_fakeRun += 20000;
    perfmon::KmtSample(&a, &p);
  }
  const bool noMoreSwitches = perfmon::g_kmt.switches == sw;
  // The driver answers again: picked up at the next probe (once per kKmtProbe samples), then a share.
  g_fakeProcAnswers = true;
  bool back = false;
  for (uint32_t i = 0; i < perfmon::kKmtProbe + 3 && !back; ++i) {
    Sleep(1);
    g_fakeRun += 20000;
    back = perfmon::KmtSample(&a, &p) && p >= 0;
  }
  Check(!first && later && na == 2 * perfmon::kKmtRetry + 2 && sw == 1 && unsupported && noMoreSwitches && back &&
            !perfmon::g_kmt.procUnsupported,
        "gpu busy (D3DKMT, fake driver): a negative RunningTime that counts up gives a busy percentage (a valid "
        "flag, not a -1 sentinel); a process query that never answers (0xC000000D, both handles) degrades to n/a "
        "without more switching and recovers when the driver answers");
  perfmon::g_kmt = perfmon::Kmt();
}

// ---- D3DKMT GPU busy on this machine's first adapter (read-only statistics) ----
void GpuBusy() {
  if (!perfmon::OpenFirstAdapter() || !perfmon::g_ad.haveDesc) {
    QvSkip("gpu busy: no DXGI adapter\n");
    return;
  }
  if (!perfmon::KmtOpen(perfmon::g_ad.desc.AdapterLuid)) {
    QvSkip("gpu busy: D3DKMT statistics not available\n");
    return;
  }
  double a = -1, p = -1;
  const bool first = perfmon::KmtSample(&a, &p);
  Sleep(250);
  const bool second = perfmon::KmtSample(&a, &p);
  Check(!first && second && a >= 0 && a <= 100 && (p < 0 || (p >= 0 && p <= 100)),
        "gpu busy (D3DKMT): the first sample primes, the second is a percentage");
  // The video memory of a second comes from D3DKMT too: DXGI's figures (their own reading, a moment later).
  perfmon::g_vramSeen = perfmon::VramSeen();
  perfmon::VramSecond();
  const perfmon::Vram v = perfmon::ReadVram();
  const perfmon::VramSeen seen = perfmon::g_vramSeen;
  auto near64 = [](uint64_t x, uint64_t y) { return (x > y ? x - y : y - x) <= 64ull << 20; };
  Check(!v.ok || (seen.seconds == 1 && near64(seen.peak, v.usage) && near64(seen.lowest, v.budget)),
        "video memory (D3DKMT): usage and budget as DXGI gives them");
  perfmon::g_vramSeen = perfmon::VramSeen();
  printf("     gpu busy: %s 3D engine %.0f%% (this process %.0f%%) on %zu node(s)\n",
         envinfo::Utf8(perfmon::g_ad.desc.Description).c_str(), a, p, perfmon::g_kmt.nodes.size());
  perfmon::Shutdown();
  perfmon::g_kmt = perfmon::Kmt();
  perfmon::g_ad = perfmon::Adapter();
}

// ---- Frame-rate cap (field 2026-10-11: 5080 + VD locked at 30.0 fps = 90/3) ----
std::vector<float> Steady(double ms, int n, double jitterMs = 0, uint32_t seed = 1, double spikeEvery = 0) {
  std::vector<float> v;
  uint32_t r = seed;
  for (int i = 0; i < n; ++i) {
    r = r * 1664525u + 1013904223u;
    const double j = jitterMs * (((r >> 8) % 2001) / 1000.0 - 1.0);
    double x = ms + j;
    if (spikeEvery > 0 && i % static_cast<int>(spikeEvery) == static_cast<int>(spikeEvery) - 1) x = 2 * ms;  // a missed slot
    v.push_back(static_cast<float>(x));
  }
  return v;
}

// ---- REVIEW_R1 round 2: OFXR adaptive cadence (2X <-> 3X within seconds) as one regime ----
// One second of frame intervals at refresh hz: n3 frames at 3 vsyncs, n2 at 2, then `extra` (ms) as they are.
std::vector<float> CadSec(int hz, int n3, int n2, double jitterMs, uint32_t seed, std::vector<float> extra = {}) {
  std::vector<float> v = Steady(3000.0 / hz, n3, jitterMs, seed);
  const std::vector<float> two = Steady(2000.0 / hz, n2, jitterMs, seed + 7919);
  v.insert(v.end(), two.begin(), two.end());
  v.insert(v.end(), extra.begin(), extra.end());
  return v;
}

// Drives GovTick the way SampleSecond does (the real 5-s CapTracker, SampleCadence on CadenceHzFor), and replays the
// governor before this fix (a cadence = the 5-s cap at refresh/N; cap gone = cadence over) to show the input flaps it.
struct CadRig {
  CapTracker tr;
  double t = 0;
  Cap oldCad;
  int oldStarts = 0, oldEnds = 0, maxFilled = 0, maxStage = 0, inSecs = 0, secs = 0;
  // rtMs: the render thread's busy ms per frame (fable audit 2026-12-05 #4: the cadence judges it per frame).
  void Second(const std::vector<float>& iv, double dcsMs, double rtMs = 15) {
    tr.Add(iv);
    perfmon::Sec s;
    s.t = ++t;
    s.frames = static_cast<uint32_t>(iv.size());
    s.fps = static_cast<double>(iv.size());
    s.renderPct = (std::min)(100.0, rtMs * s.fps / 10.0);
    s.dcsPct = dcsMs * s.fps / 10.0;
    s.gpuPct = s.dcsPct + 4;
    s.cap = tr.last;
    s.verdict = s.cap.fps > 0 ? kCapped : kMixed;
    if (const int hz = perfmon::CadenceHzFor(s.cap)) s.cad = SampleCadence(iv, hz);
    if (s.cap.fps > 0 && s.cap.div >= 2) {
      if (!(oldCad.hz == s.cap.hz && oldCad.div >= 2)) ++oldStarts;
      oldCad = s.cap;
    } else if (oldCad.fps > 0) {
      ++oldEnds;
      oldCad = Cap();
    }
    perfmon::GovTick(s);
    ++secs;
    inSecs += perfmon::g_cadence.inSec;
    maxFilled = (std::max)(maxFilled, perfmon::g_gov.filled);
    maxStage = (std::max)(maxStage, g_govStage.load());
  }
  // The live 2026-12-04 03:34 pattern (two minutes): 3X stretches of 4-10 s, 2X stretches of 3-8 s, a second mixing
  // both at every switch, a loading hitch now and then (frames of 5 vsyncs and off-grid ones). dcs3/dcs2 = DCS's GPU
  // ms per frame at 3X / 2X.
  void Hunt(int hz, int seconds, double dcs3, double dcs2, double jitterMs, uint32_t seed, double rtMs = 15) {
    static const int kPattern[][2] = {{3, 8}, {2, 4}, {3, 6}, {2, 6}, {3, 10}, {2, 3}, {3, 4}, {2, 8}, {3, 5}, {2, 5}};
    const int n3 = hz / 3, n2 = hz / 2;
    int done = 0;
    for (int p = 0; done < seconds; p = (p + 1) % 10) {
      for (int k = 0; k < kPattern[p][1] && done < seconds; ++k, ++done) {
        const uint32_t sd = seed + 31u * done;
        if (k == 0 && done > 0)  // the switch: half a second of each rate
          Second(CadSec(hz, n3 / 2, n2 / 2, jitterMs, sd), (dcs3 + dcs2) / 2, rtMs);
        else if (done % 23 == 11)  // a hitch: two frames of 5 vsyncs, one between the rates
          Second(CadSec(hz, kPattern[p][0] == 3 ? n3 - 4 : 0, kPattern[p][0] == 2 ? n2 - 6 : 0, jitterMs, sd,
                        {static_cast<float>(5000.0 / hz), static_cast<float>(5000.0 / hz),
                         static_cast<float>(2500.0 / hz)}),
                 kPattern[p][0] == 3 ? dcs3 : dcs2, rtMs);
        else if (kPattern[p][0] == 3)
          Second(CadSec(hz, n3, 0, jitterMs, sd), dcs3, rtMs);
        else
          Second(CadSec(hz, 0, n2, jitterMs, sd), dcs2, rtMs);
      }
    }
  }
};

size_t CountOf(const std::string& text, const char* what) {
  size_t n = 0;
  for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) ++n;
  return n;
}

void CadenceRegimeTests() {
  // The second's sample: the grid, the mix, the free-running guard.
  {
    const CadenceSecond s3 = SampleCadence(CadSec(72, 24, 0, 1.5, 3), 72);
    const CadenceSecond s2 = SampleCadence(CadSec(90, 0, 45, 1.2, 4), 90);
    const CadenceSecond mix = SampleCadence(CadSec(72, 12, 18, 1.5, 5), 72);
    const CadenceSecond free90 = SampleCadence(Steady(20.0, 50, 1.0, 6), 90);   // 50 fps at 90 Hz: 1.8 vsyncs
    const CadenceSecond free72 = SampleCadence(Steady(16.7, 60, 2.0, 7), 72);   // 60 fps at 72 Hz: 1.2 vsyncs
    const CadenceSecond onex = SampleCadence(Steady(1000.0 / 72, 72, 0.3, 8), 72);
    const CadenceSecond off = SampleCadence(Steady(34.0, 29, 0.5, 9), 72);      // 2.45 vsyncs: between the rates
    Check(CadenceLike(s3, 72) && s3.div == 3 && CadenceLike(s2, 90) && s2.div == 2 && CadenceLike(mix, 72) &&
              mix.div == 3 && !CadenceLike(s3, 90) && !CadenceLike(free90, 90) && !CadenceLike(free72, 72) &&
              !CadenceLike(onex, 72) && !CadenceLike(off, 72),
          "cadence second: 3X, 2X and a 2X/3X mix sit on the refresh's grid (the mix as its slowest rate); free-running "
          "50 fps at 90 Hz, 60 fps at 72 Hz, refresh/1 and frames between the rates do not");
  }
  // The regime alone: entry on a steady cap, blips kept, exit after exitSec, a real change at once, the slowest rate.
  {
    const CadenceRegimeConfig rc;
    Cap c3, c2, c1, c90;
    c3.fps = 24, c3.hz = 72, c3.div = 3;
    c2.fps = 36, c2.hz = 72, c2.div = 2;
    c1.fps = 72, c1.hz = 72, c1.div = 1;
    c90.fps = 30, c90.hz = 90, c90.div = 3;
    const CadenceSecond g3 = SampleCadence(CadSec(72, 24, 0, 1.0, 1), 72), g2 = SampleCadence(CadSec(72, 0, 36, 1.0, 2), 72);
    const CadenceSecond blip = SampleCadence(Steady(34.0, 29, 0.5, 9), 72), none;
    CadenceRegime r;
    double t = 0;
    const bool noEntry = r.Update(Cap(), g3, ++t, rc) == kRegNone && !r.active;  // no steady cap: no cadence
    const bool enter = r.Update(c3, g3, ++t, rc) == kRegEnter && r.active && r.slow == 3 &&
                       std::fabs(CadenceBudgetMs(r.BudgetCap()) - 2000.0 / 72) < 1e-9;
    bool blipsKept = true;
    for (int i = 0; i < rc.exitSec - 1; ++i) blipsKept &= r.Update(Cap(), blip, ++t, rc) == kRegNone && r.active && !r.inSec;
    const bool back = r.Update(Cap(), g2, ++t, rc) == kRegNone && r.inSec && r.slow == 3;  // 2X within refHoldSec of 3X
    bool exitOk = true;
    for (int i = 0; i < rc.exitSec - 1; ++i) exitOk &= r.Update(Cap(), none, ++t, rc) == kRegNone && r.active;
    exitOk &= r.Update(Cap(), none, ++t, rc) == kRegExit && !r.active;
    r.Update(c3, g3, ++t, rc);
    const bool oneX = r.Update(c1, SampleCadence(Steady(1000.0 / 72, 72, 0.3, 8), 72), ++t, rc) == kRegExit && !r.active;
    r.Update(c3, g3, ++t, rc);
    const bool otherHz = r.Update(c90, SampleCadence(CadSec(90, 30, 0, 1.0, 3), 90), ++t, rc) == kRegEnter && r.hz == 90;
    // Steady 2X longer than refHoldSec: the reference moves to refresh/1 once; 3X again: back to the 2X frame.
    r.Clear();
    r.Update(c3, g3, ++t, rc);
    int slowEvents = 0;
    for (int i = 0; i < rc.refHoldSec + 5; ++i) slowEvents += r.Update(c2, g2, ++t, rc) == kRegSlow;
    const bool to2 = slowEvents == 1 && r.slow == 2;
    const bool to3 = r.Update(Cap(), g3, ++t, rc) == kRegSlow && r.slow == 3;
    Check(noEntry && enter && blipsKept && back && exitOk && oneX && otherHz && to2 && to3,
          "cadence regime: starts on a steady refresh/N cap only; up to exitSec - 1 seconds off the grid keep it (no "
          "verdict for them); exitSec seconds end it; a cap at refresh/1 ends it and one at another refresh restarts "
          "it at once; the reference is the slowest rate of the last refHoldSec (2X held longer: refresh/1, 3X again: "
          "the 2X frame)");
  }
  // The live sequence through GovTick: 72 Hz (the rig) and 90 Hz (the pilot), GPU-bound, at the live numbers, with
  // headroom; then the end of frame generation.
  struct Case {
    const char* name;
    int hz;
    double dcs3, dcs2, jitter;
    int startStage, wantStage;
    double rtMs = 15;  // the render thread's ms per frame
  };
  const Case cases[] = {
      {"72 Hz GPU-bound (26 ms of the 27.8-ms 2X frame)", 72, 26.0, 26.0, 1.6, 0, 2},
      {"72 Hz live numbers (23.5 / 21.8 ms: between, stage 0 stays)", 72, 23.5, 21.8, 1.6, 0, 0},
      {"72 Hz headroom (18 ms) from stage 2", 72, 18.0, 18.0, 1.6, 2, 0},
      {"90 Hz GPU-bound (21 ms of the 22.2-ms 2X frame)", 90, 21.0, 21.0, 1.2, 0, 2},
      {"90 Hz headroom (15 ms) from stage 2", 90, 15.0, 15.0, 1.2, 2, 0},
      // fable audit 2026-12-05 #4: GPU-bound, but the render thread at the 2X frame too (session B, F-14B ramp at 3X:
      // 21.5-22.2 ms per frame, 64-66 % busy): no step down, and back up from stage 2.
      {"90 Hz GPU-bound with the render thread at 20.5 ms of the 22.2-ms 2X frame: stage 0 stays", 90, 21.0, 21.0,
       1.2, 0, 0, 20.5},
      {"90 Hz render thread at 20.5 ms from stage 2: back to stage 0", 90, 21.0, 21.0, 1.2, 2, 0, 20.5},
  };
  for (const Case& k : cases) {
    perfmon::g_gov = Governor();
    perfmon::g_capHoldLogged = false;
    perfmon::g_cadence.Clear();
    perfmon::SetStage(k.startStage);
    perfmon::g_gov.stage = k.startStage;
    CadRig rig;
    rig.t = 40000;
    perfmon::g_gov.Reset(rig.t);
    StartReportCapture();
    rig.Hunt(k.hz, 120, k.dcs3, k.dcs2, k.jitter, 11, k.rtMs);
    const std::string text = StopReportCapture();
    const int endStage = g_govStage.load();
    const size_t starts = CountOf(text, "judged by DCS's GPU time per frame"),
                 ends = CountOf(text, "frame rate no longer capped"), slows = CountOf(text, "slowest rate now"),
                 verdicts = CountOf(text, "GPU-bound in") + CountOf(text, "headroom in");
    printf("     %s: old governor %d starts / %d ends; now %zu start, %zu end, %zu reference changes, %zu steps, "
           "window up to %d s, %d of %d s judged, stage %d -> %d (max %d)\n",
           k.name, rig.oldStarts, rig.oldEnds, starts, ends, slows, verdicts, rig.maxFilled, rig.inSecs, rig.secs,
           k.startStage, endStage, rig.maxStage);
    const bool stepsOk = k.wantStage == k.startStage ? verdicts == 0 : verdicts >= 1;
    Check(rig.oldStarts >= 4 && rig.oldEnds >= 4 && starts == 1 && ends == 0 && slows == 0 &&
              rig.maxFilled == g_cfg.govWindowSec && endStage == k.wantStage && rig.maxStage <= 2 && stepsOk &&
              rig.inSecs >= rig.secs - 8 && text.find("trial:") == std::string::npos &&
              text.find("capped at") == std::string::npos,
          k.name);
    // Frame generation off: DCS free-runs (72 Hz: 60 fps; 90 Hz: 55 fps). The cadence ends once, after exitSec.
    StartReportCapture();
    int endedAfter = -1;
    for (int i = 0; i < 12; ++i) {
      rig.Second(Steady(k.hz == 72 ? 16.7 : 18.2, k.hz == 72 ? 60 : 55, 2.0, 100 + i), 12.0);
      if (endedAfter < 0 && !perfmon::g_cadence.active) endedAfter = i + 1;
    }
    const std::string etext = StopReportCapture();
    Check(endedAfter == CadenceRegimeConfig().exitSec && CountOf(etext, "frame rate no longer capped") == 1 &&
              CountOf(etext, "judged by DCS's GPU time per frame") == 0,
          "cadence: frame generation off (DCS free-running) ends the cadence once, after exitSec seconds");
    perfmon::SetStage(0);
    perfmon::g_gov = Governor();
    perfmon::g_cadence.Clear();
  }
  // REVIEW_R2 #8: a pause of the governor ([General] PerceptionOnly, [Governor] Enabled=0) restarts the cadence regime
  // with the window. Kept across the pause, the regime from before it stayed "active" with old data: up to exitSec
  // seconds after the pause were taken as cadence seconds (and then ended with a "no longer capped" line).
  for (int how = 0; how < 2; ++how) {
    const char* const name = how == 0 ? "PerceptionOnly" : "[Governor] Enabled=0";
    auto pause = [&](bool on) {
      if (how == 0)
        g_perceptionOnly = on;
      else
        g_cfg.govEnabled = !on;
    };
    g_cfg.govEnabled = true;
    g_perceptionOnly = false;
    perfmon::g_gov = Governor();
    perfmon::g_capHoldLogged = false;
    perfmon::g_cadence.Clear();
    perfmon::SetStage(0);
    CadRig rig;
    rig.t = 60000 + 1000 * how;
    perfmon::g_gov.Reset(rig.t);
    for (int i = 0; i < 10; ++i) rig.Second(CadSec(72, 24, 0, 1.6, 300 + i), 26.0);  // 3X at 72 Hz
    const bool inCadence = perfmon::g_cadence.active;
    // Paused while frame generation ends (DCS free-running at 60 fps): no second updates the regime meanwhile.
    pause(true);
    bool clearedInPause = true;
    for (int i = 0; i < 8; ++i) {
      rig.Second(Steady(16.7, 60, 2.0, 320 + i), 12.0);
      clearedInPause &= !perfmon::g_cadence.active;
    }
    pause(false);
    StartReportCapture();
    rig.Second(Steady(16.7, 60, 2.0, 340), 12.0);
    const bool freshAfter = !perfmon::g_cadence.active && perfmon::CadenceHzFor(Cap()) == 0;
    for (int i = 0; i < 8; ++i) rig.Second(Steady(16.7, 60, 2.0, 341 + i), 12.0);
    const std::string ftext = StopReportCapture();
    // Paused during a cadence that goes on: judging again, it starts afresh (its line once), judged at once.
    perfmon::g_gov = Governor();
    perfmon::g_cadence.Clear();
    for (int i = 0; i < 10; ++i) rig.Second(CadSec(72, 24, 0, 1.6, 360 + i), 26.0);
    pause(true);
    for (int i = 0; i < 3; ++i) rig.Second(CadSec(72, 24, 0, 1.6, 370 + i), 26.0);
    const bool clearedInCadence = !perfmon::g_cadence.active;
    pause(false);
    StartReportCapture();
    rig.Second(CadSec(72, 24, 0, 1.6, 380), 26.0);
    const bool again = perfmon::g_cadence.active && perfmon::g_cadence.inSec && perfmon::g_gov.filled == 1;
    for (int i = 0; i < 6; ++i) rig.Second(CadSec(72, 24, 0, 1.6, 381 + i), 26.0);
    const std::string ctext = StopReportCapture();
    pause(false);
    Check(inCadence && clearedInPause && freshAfter && CountOf(ftext, "frame rate no longer capped") == 0 &&
              CountOf(ftext, "cadence") == 0 && clearedInCadence && again &&
              CountOf(ctext, "judged by DCS's GPU time per frame") == 1 &&
              CountOf(ctext, "frame rate no longer capped") == 0,
          (std::string("cadence: a governor pause (") + name +
           ") restarts the cadence regime: no stale cadence seconds after it; a cadence still running starts afresh "
           "(its line once) and is judged from the first second")
              .c_str());
    perfmon::SetStage(0);
    perfmon::g_gov = Governor();
    perfmon::g_cadence.Clear();
  }
  // REVIEW_R3 #6: paused while OFXR hunts 2X / 3X (no steady 5-s cap meanwhile): judging again, the first second on the
  // paused regime's grid re-enters it at once (mixed 2X / 3X included) instead of waiting for a steady cap. A first
  // second off the grid forgets it (the strict entry, as at the session's start).
  {
    g_cfg.govEnabled = true;
    g_perceptionOnly = false;
    perfmon::g_gov = Governor();
    perfmon::g_capHoldLogged = false;
    perfmon::g_cadence.Clear();
    perfmon::SetStage(0);
    CadRig rig;
    rig.t = 70000;
    perfmon::g_gov.Reset(rig.t);
    for (int i = 0; i < 10; ++i) rig.Second(CadSec(72, 24, 0, 1.6, 400 + i), 26.0);  // 3X at 72 Hz: the regime
    const bool inCadence = perfmon::g_cadence.active;
    g_perceptionOnly = true;
    for (int i = 0; i < 6; ++i) rig.Second(CadSec(72, 12, 18, 1.6, 410 + i), 26.0);  // hunting: half 3X, half 2X
    const bool noCapInPause = rig.tr.last.fps <= 0 && !perfmon::g_cadence.active && perfmon::g_cadence.resumeHz == 72;
    g_perceptionOnly = false;
    StartReportCapture();
    rig.Second(CadSec(72, 12, 18, 1.6, 420), 26.0);
    const bool back = perfmon::g_cadence.active && perfmon::g_cadence.inSec && perfmon::g_gov.filled == 1 &&
                      perfmon::g_cadence.hz == 72 && perfmon::g_cadence.slow == 3 && rig.tr.last.fps <= 0;
    for (int i = 0; i < 6; ++i) rig.Second(CadSec(72, 12, 18, 1.6, 421 + i), 26.0);
    const std::string rtext = StopReportCapture();
    const bool judged = perfmon::g_cadence.active && perfmon::g_cadence.inSec;
    // A first second off the grid after a pause (DCS free-running): forgotten, no cadence.
    g_perceptionOnly = true;
    rig.Second(CadSec(72, 12, 18, 1.6, 430), 26.0);
    g_perceptionOnly = false;
    rig.Second(Steady(16.7, 60, 2.0, 431), 12.0);
    const bool forgot = !perfmon::g_cadence.active && perfmon::g_cadence.resumeHz == 0 && perfmon::CadenceHzFor(Cap()) == 0;
    // RC live: the line names the regime's own rate (no steady cap in that second), never the empty cap.
    const bool values = rtext.find("governor: cadence 24.0 fps (72 Hz / 3): judged by DCS's GPU time per frame against the "
                                   "27.8 ms frame of 72 Hz / 2") != std::string::npos &&
                        rtext.find("0.0 fps (0 Hz / 0)") == std::string::npos;
    if (!values) printf("     resume line: %s\n", rtext.c_str());
    Check(inCadence && noCapInPause && back && judged && forgot && CountOf(rtext, "judged by DCS's GPU time per frame") == 1 &&
              CountOf(rtext, "frame rate no longer capped") == 0 && values,
          "cadence: after a governor pause during 2X / 3X hunting (no steady cap), the first second on the paused "
          "regime's grid re-enters it (its line once, with the regime's 24.0 fps (72 Hz / 3), judged from that second); a "
          "first second off the grid forgets it");
    perfmon::SetStage(0);
    perfmon::g_gov = Governor();
    perfmon::g_cadence.Clear();
  }
  // Without frame generation nothing changes: uncapped seconds never sample a grid and never start a cadence.
  {
    perfmon::g_cadence.Clear();
    CadRig rig;
    rig.t = 50000;
    perfmon::g_gov = Governor();
    perfmon::g_gov.Reset(rig.t);
    StartReportCapture();
    for (int i = 0; i < 30; ++i) rig.Second(Steady(14.5, 69, 1.5, 200 + i), 12.0);
    const std::string ntext = StopReportCapture();
    Check(!perfmon::g_cadence.active && rig.inSecs == 0 && ntext.find("cadence") == std::string::npos &&
              perfmon::CadenceHzFor(Cap()) == 0,
          "cadence: uncapped frames (no frame generation) never sample a grid or start a cadence");
    perfmon::SetStage(0);
    perfmon::g_gov = Governor();
  }
}

// The headset's rate passed at launch (run 20261216-1513: uncapped 54-60 fps on a 90 Hz headset read as 120 Hz / 2).
void HeadsetRateTests() {
  Check(HeadsetHzFrom(L"90") == 90 && HeadsetHzFrom(L"72.4") == 72 && HeadsetHzFrom(L"89.1") == 90 && HeadsetHzFrom(L"75") == 75 &&
            HeadsetHzFrom(L"119.9") == 120 && HeadsetHzFrom(nullptr) == 0 && HeadsetHzFrom(L"") == 0 && HeadsetHzFrom(L"90 Hz") == 0 &&
            HeadsetHzFrom(L"90,0") == 0 && HeadsetHzFrom(L"0") == 0 && HeadsetHzFrom(L"nan") == 0 && HeadsetHzFrom(L"1e9") == 0,
        "headset rate: the common rate near the measured one, else the rounded one; anything else is unknown");
  auto at = [](double fps, int hz) { return DetectCap(Steady(1000.0 / fps, 300, 0.5, 3), 1.5, 8.0, 20, hz); };
  auto is = [](const Cap& c, int hz, int div) { return c.hz == hz && c.div == div && c.fps > 0; };
  Check(at(60, 90).fps == 0 && at(40, 90).fps == 0 && at(36, 90).fps == 0 && at(72, 90).fps == 0,
        "headset rate: at 90 Hz, 60 / 40 / 36 / 72 fps are not fractions of it: no cap");
  Check(is(at(90, 90), 90, 1) && is(at(45, 90), 90, 2) && is(at(30, 90), 90, 3) && is(at(22.5, 90), 90, 4) && is(at(60, 120), 120, 2) &&
            is(at(40, 120), 120, 3) && is(at(30, 120), 120, 4) && is(at(36, 72), 72, 2) && is(at(37.5, 75), 75, 2),
        "headset rate: its own fractions are still caps, named with its own rate (30 fps at 120 Hz = 120/4)");
  Check(is(at(60, 0), 120, 2) && is(at(30, 0), 90, 3), "headset rate unknown: the common rates, as before");
  // The governor: the same uncapped 54-60 fps, the rate known and unknown.
  for (const int hz : {90, 0}) {
    perfmon::g_gov = Governor();
    perfmon::g_cadence.Clear();
    perfmon::g_capHoldLogged = false;
    perfmon::SetStage(0);
    CadRig rig;
    rig.tr.headsetHz = hz;
    rig.t = 90000 + hz;
    perfmon::g_gov.Reset(rig.t);
    bool any = false;
    for (int i = 0; i < 60; ++i) {
      rig.Second(Steady(i < 20 ? 1000.0 / 60 : 1000.0 / 57, i < 20 ? 60 : 57, 0.6, 900 + i), 13.5, 17.0);
      any |= perfmon::g_cadence.active;
    }
    if (hz)
      Check(!any, "headset rate: uncapped 57-60 fps at 90 Hz never starts a cadence");
    else
      Check(any && perfmon::g_cadence.active, "headset rate unknown: the same frames still read as 120 Hz / 2 (as before)");
  }
  {  // a real 3X cadence at 90 Hz stays one
    perfmon::g_gov = Governor();
    perfmon::g_cadence.Clear();
    CadRig rig;
    rig.tr.headsetHz = 90;
    rig.t = 91000;
    perfmon::g_gov.Reset(rig.t);
    for (int i = 0; i < 20; ++i) rig.Second(CadSec(90, 30, 0, 1.0, 40 + i), 24.0);
    Check(perfmon::g_cadence.active && perfmon::g_cadence.hz == 90 && perfmon::g_cadence.slow == 3,
          "headset rate: frame generation at 90 Hz / 3 is still its cadence");
  }
  {  // the launch variable reaches both detectors
    wchar_t was[32] = {};
    const DWORD n = GetEnvironmentVariableW(L"DCSVR_HEADSET_HZ", was, 32);
    const int hzWas = perfgov::g_headsetHz;
    SetEnvironmentVariableW(L"DCSVR_HEADSET_HZ", L"72.4");
    perfmon::ReadHeadsetHz();
    const bool told = perfgov::g_headsetHz == 72 && perfmon::g_capTrack.headsetHz == 72;
    SetEnvironmentVariableW(L"DCSVR_HEADSET_HZ", nullptr);
    perfmon::ReadHeadsetHz();
    Check(told && perfgov::g_headsetHz == 0 && perfmon::g_capTrack.headsetHz == 0, "headset rate: read from DCSVR_HEADSET_HZ, unknown without it");
    if (n && n < 32) SetEnvironmentVariableW(L"DCSVR_HEADSET_HZ", was);
    perfmon::SetHeadsetHz(hzWas);
  }
  perfmon::g_cadence.Clear();
  perfmon::SetStage(0);
  perfmon::g_gov = Governor();
}

void BenchReportTests();
void BenchPacingTests();
void CapTests() {
  HeadsetRateTests();
  struct Want {
    double ms;
    int hz, div;
  };
  const Want exact[] = {{1000.0 / 30, 90, 3}, {1000.0 / 45, 90, 2}, {1000.0 / 72, 72, 1}, {1000.0 / 90, 90, 1},
                        {1000.0 / 40, 80, 2},  {1000.0 / 120, 120, 1}, {1000.0 / 144, 144, 1}, {1000.0 / 36, 72, 2},
                        {1000.0 / 60, 120, 2}, {1000.0 / 75, 75, 1}, {1000.0 / 37.5, 75, 2}, {1000.0 / 25, 75, 3},
                        {1000.0 / 24, 72, 3}};
  bool ok = true;
  for (const Want& w : exact) {
    const Cap c = DetectCap(Steady(w.ms, 300));
    ok &= c.hz == w.hz && c.div == w.div && std::fabs(c.fps - static_cast<double>(w.hz) / w.div) < 1e-9;
  }
  Check(ok, "cap: exact caps found as refresh/N (30 = 90/3, 45 = 90/2, 72, 90, 40 = 80/2, 120, 144, 36 = 72/2, 60 = "
            "120/2, 75, 37.5 = 75/2, 25 = 75/3, 24 = 72/3)");
  const Cap noisy = DetectCap(Steady(1000.0 / 30, 300, 1.5, 7, 50));
  Check(noisy.hz == 90 && noisy.div == 3, "cap: +-1.5 ms jitter and a missed slot every 50 frames: still 30 = 90/3");
  const Cap var = DetectCap(Steady(16.0, 600, 4.0, 3));
  const Cap steady68 = DetectCap(Steady(1000.0 / 68.5, 600, 0.3, 5));
  const Cap near72 = DetectCap(Steady(1000.0 / 69.0, 600, 0.2, 9));
  Check(var.fps == 0 && steady68.fps == 0 && near72.fps == 0,
        "cap: variable 12-20 ms and steady uncapped 68.5 / 69 fps (live airfield, GPU-bound) are not caps");
  Check(DetectCap(Steady(1000.0 / 30, 10)).fps == 0, "cap: too few frames is no cap");
  {
    const Thresholds th;
    Check(!CapPlausible(97, 100, th) && !CapPlausible(96, 88, th) && CapPlausible(50, 99, th) && CapPlausible(97, 60, th) &&
              CapPlausible(-1, -1, th) && CapPlausible(97, -1, th),
          "cap: a plateau with the render thread full and the GPU busy is not a cap (GitHub #27: 60, 45, 26.7 fps at "
          "72 Hz); with one of them waiting, or no reading, it still is");
  }
  // A long tail (median at 30 fps, mean far below): not a cap.
  std::vector<float> tail = Steady(1000.0 / 30, 200);
  for (int i = 0; i < 40; ++i) tail[i * 5] = 120.0f;
  Check(DetectCap(tail).fps == 0, "cap: a median on 33.3 ms with a long tail of 120 ms frames is not a cap");
  // Cap change mid-run (SSW 90/3 -> 90/2): the 5-s tracker follows within the window, never reports a wrong cap.
  CapTracker t;
  bool before = false, wrong = false;
  int switchedAt = -1;
  for (int sec = 0; sec < 20; ++sec) {
    t.Add(sec < 10 ? Steady(1000.0 / 30, 30, 0.5, sec + 1) : Steady(1000.0 / 45, 45, 0.5, sec + 1));
    if (sec == 9) before = t.last.hz == 90 && t.last.div == 3;
    if (sec >= 10 && t.last.fps > 0 && !(t.last.hz == 90 && t.last.div == 2) && sec > 10 + t.seconds) wrong = true;
    if (sec >= 10 && switchedAt < 0 && t.last.hz == 90 && t.last.div == 2) switchedAt = sec;
  }
  Check(before && !wrong && switchedAt >= 10 && switchedAt <= 10 + t.seconds && t.last.div == 2,
        "cap: a change from 30 to 45 fps (90/3 -> 90/2) is followed within the 5-s window");
  printf("     cap change seen %d s after it happened\n", switchedAt - 10);
  // Governor: capped seconds hold the stage (no trial), once logged; uncapped again logged.
  RecSave save;
  g_cfg.shadowRecorder = true;
  g_cfg.gbufferRecorder = true;
  g_cfg.shadowInst = true;
  g_cfg.gbufferBatch = false;
  g_cfg.govEnabled = true;
  shrec::g_state = 1;
  gbrec::g_state = 1;
  shadowinst::g_onGb = true;
  shadowinst::g_gbInstalled = true;
  g_engineOff = false;
  perfmon::g_gov = Governor();
  perfmon::g_govAnnounced = true;
  perfmon::g_capHoldLogged = false;
  perfmon::SetStage(0);
  StartReportCapture();
  double tt = 5000;
  perfmon::g_gov.Reset(tt);
  for (int i = 0; i < 60; ++i) {  // a refresh/1 cap (vsync at 90): held
    perfmon::Sec s;
    s.t = ++tt;
    s.frames = 90;
    s.fps = 90.0;
    s.renderPct = 50;
    s.gpuPct = 99;  // the thresholds alone would say GPU-bound
    s.verdict = kGpu;
    s.cap.fps = 90.0;
    s.cap.hz = 90;
    s.cap.div = 1;
    perfmon::GovTick(s);
  }
  const int heldStage = g_govStage.load();
  perfmon::Sec u;
  u.t = ++tt;
  u.frames = 60;
  u.fps = 60;
  u.verdict = kMixed;
  perfmon::GovTick(u);
  const std::string text = StopReportCapture();
  perfmon::SetStage(0);
  size_t holds = 0;
  for (size_t p = text.find("governor holding"); p != std::string::npos; p = text.find("governor holding", p + 1))
    ++holds;
  Check(heldStage == 0 && holds == 1 && text.find("capped at 90.0 fps (90 Hz / 1): governor holding") != std::string::npos &&
            text.find("frame rate no longer capped") != std::string::npos &&
            text.find("GPU-bound in") == std::string::npos,
        "cap: the governor holds while capped (no step, no trial, logged once) and says when the cap ends");
  // perf-ground 2026-12-03 (REEVAL 3.2): under a frame-generation cadence (refresh/N, N >= 2) the GPU time per DCS
  // frame against the refresh/(N-1) frame decides; exact stages only (1, 2), no fps trial; the render thread's
  // headroom guards.
  {
    CadenceThresholds ct;
    Cap c3;
    c3.fps = 30, c3.hz = 90, c3.div = 3;
    Cap c1;
    c1.fps = 90, c1.hz = 90, c1.div = 1;
    double ms = 0;
    const bool budget = std::fabs(CadenceBudgetMs(c3) - 1000.0 * 2 / 90) < 1e-9 && CadenceBudgetMs(c1) == 0;
    double rms = 0;
    const Verdict vg = ClassifyCadence(30, 50, 64, c3, ct, &ms, &rms);  // 64 % at 30 fps = 21.3 ms of 22.2
    const bool msOk = std::fabs(ms - 64.0 / 100 * 1000 / 30) < 1e-9 && std::fabs(rms - 50.0 / 100 * 1000 / 30) < 1e-9;
    const Verdict vf = ClassifyCadence(30, 50, 50, c3, ct);         // 16.7 ms < 80 % of 22.2
    const Verdict vm = ClassifyCadence(30, 50, 57, c3, ct);         // 19.0 ms: between
    const Verdict vc = ClassifyCadence(30, 90, 64, c3, ct);         // render thread 30 ms per frame
    const Verdict vn = ClassifyCadence(90, 50, 99, c1, ct);         // refresh/1: no cadence
    CadenceThresholds off;
    off.gpuPct = 0;
    Check(budget && msOk && vg == kGpu && vf == kCapped && vm == kMixed && vc == kCpu && vn == kNone &&
              ClassifyCadence(30, 58, 64, c3, off) == kNone && ClassifyCadence(30, -1, 64, c3, ct) == kNone,
          "cadence: DCS's GPU ms per frame against the next cadence's frame (90/3 -> 22.2 ms): >= 90 % GPU, < 80 % "
          "headroom, between mixed, render thread over its share CPU; refresh/1, CadenceGpuPct=0 or no reading: no "
          "verdict");
    // fable audit 2026-12-05 #4: the render thread judged in ms per DCS frame against the same frame, not by its busy
    // share of the wall time (which the cap dilutes). Session B (perf-ground 2026-12-03), 3X at 90 Hz: F-4E ramp 58 %
    // busy = 19.3 ms, F-14B ramp 65 % = 21.7 ms: no headroom for a step down (before: < 85 % busy = headroom, so
    // "GPU"). 17.3 ms (52 %) still has it. 2X at 90 Hz against refresh/1 (11.1 ms): 45 % busy at 45 fps = 10.0 ms is
    // none; 30 % = 6.7 ms is. 85 % of the frame is the edge (18.9 ms of 22.2). CadenceRenderPct=0: not judged.
    Cap c2;
    c2.fps = 45, c2.hz = 90, c2.div = 2;
    CadenceThresholds noRt;
    noRt.renderPct = 0;
    const Verdict b4 = ClassifyCadence(30, 58, 64, c3, ct, nullptr, &rms);
    const bool b4ms = std::fabs(rms - 58.0 / 100 * 1000 / 30) < 1e-9;
    const Verdict b14 = ClassifyCadence(30, 65, 74, c3, ct);
    const Verdict ok17 = ClassifyCadence(30, 52, 64, c3, ct);
    const Verdict edgeBelow = ClassifyCadence(30, 56.6, 64, c3, ct);  // 18.87 ms
    const Verdict edgeAt = ClassifyCadence(30, 56.7, 64, c3, ct);     // 18.90 ms
    const Verdict x2cpu = ClassifyCadence(45, 45, 46, c2, ct);        // 10.0 ms of 11.1
    const Verdict x2gpu = ClassifyCadence(45, 30, 46, c2, ct);        // render 6.7 ms, GPU 10.2 ms
    const Verdict off4 = ClassifyCadence(30, 58, 64, c3, noRt);
    const Verdict offFull = ClassifyCadence(30, 100, 50, c3, noRt);
    Check(b4 == kCpu && b4ms && b14 == kCpu && ok17 == kGpu && edgeBelow == kGpu && edgeAt == kCpu && x2cpu == kCpu &&
              x2gpu == kGpu && off4 == kGpu && offFull == kCapped,
          "cadence: the render thread's ms per frame >= 85 % of the next cadence's frame is CPU (session B F-4E 19.3 "
          "ms, F-14B 21.7 ms; 2X against refresh/1 alike), below it the GPU decides; CadenceRenderPct=0 leaves it "
          "out");
    perfmon::g_gov = Governor();
    perfmon::g_capHoldLogged = false;
    perfmon::g_cadence.Clear();
    perfmon::SetStage(3);  // a pause from before the cadence: not an exact stage
    perfmon::g_gov.stage = 3;
    double tc = 20000;
    perfmon::g_gov.Reset(tc);
    auto sec = [&](double dcs, double rt) {
      perfmon::Sec s;
      s.t = ++tc;
      s.frames = 30;
      s.fps = 30.0;
      s.renderPct = rt;
      s.gpuPct = 73;
      s.dcsPct = dcs;
      s.verdict = kCapped;
      s.cap = c3;
      perfmon::GovTick(s);
    };
    StartReportCapture();
    sec(64, 50);
    const bool leftPause = g_govStage.load() == 2;
    int maxStage = 0;
    bool trialSeen = false;
    perfmon::SetStage(0);
    perfmon::g_gov.stage = 0;
    perfmon::g_gov.Reset(tc);
    int downAt1 = -1, downAt2 = -1;
    for (int i = 0; i < 60; ++i) {
      sec(64, 50);
      maxStage = (std::max)(maxStage, g_govStage.load());
      trialSeen |= perfmon::g_gov.trial;
      if (downAt1 < 0 && g_govStage.load() == 1) downAt1 = i;
      if (downAt2 < 0 && g_govStage.load() == 2) downAt2 = i;
    }
    const bool down2 = g_govStage.load() == 2 && maxStage == 2 && !trialSeen && downAt1 >= 0 && downAt2 > downAt1;
    for (int i = 0; i < 40; ++i) sec(50, 50);  // headroom: back up
    const int afterFree = g_govStage.load();
    for (int i = 0; i < 40; ++i) sec(64, 50);  // GPU-bound again
    const int again = g_govStage.load();
    for (int i = 0; i < 90; ++i) sec(64, 90);  // render thread full: back up (the up-dwell doubled by the bounce)
    const int afterRt = g_govStage.load();
    for (int i = 0; i < CadenceRegimeConfig().exitSec; ++i) {  // uncapped: the cadence ends after exitSec seconds
      perfmon::Sec u;
      u.t = ++tc;
      u.frames = 60;
      u.fps = 60;
      u.verdict = kMixed;
      perfmon::GovTick(u);
    }
    const std::string ctext = StopReportCapture();
    perfmon::SetStage(0);
    perfmon::g_gov = Governor();
    printf("     cadence: left pause %d, down at %d / %d s, max stage %d, trial %d, after headroom %d, again %d, after RT %d\n",
           leftPause, downAt1, downAt2, maxStage, trialSeen, afterFree, again, afterRt);
    // fable audit 2026-12-05 #4, a synthetic window: GPU-bound at 21.3 ms, the render thread at 19.3 ms per frame
    // (58 % busy at 30 fps, session B's F-4E ramp): 60 s at stage 0 take no step (before: down to stage 2).
    perfmon::g_gov = Governor();
    perfmon::g_capHoldLogged = false;
    perfmon::g_cadence.Clear();
    perfmon::SetStage(0);
    perfmon::g_gov.Reset(tc);
    StartReportCapture();
    int maxRt = 0;
    for (int i = 0; i < 60; ++i) {
      sec(64, 58);
      maxRt = (std::max)(maxRt, g_govStage.load());
    }
    const bool rtHeld = maxRt == 0 && perfmon::g_gov.lastGpu == 0 && perfmon::g_gov.lastFree == perfmon::g_gov.lastN;
    const std::string ctext2 = StopReportCapture();
    perfmon::SetStage(0);
    perfmon::g_gov = Governor();
    perfmon::g_cadence.Clear();
    Check(rtHeld && ctext2.find("GPU-bound in") == std::string::npos,
          "cadence: GPU-bound, but the render thread at 19.3 ms of the 22.2-ms frame (58 % busy at 30 fps): no step "
          "down in 60 s");
    Check(leftPause && down2 && afterFree == 0 && again == 2 && afterRt == 0 &&
              ctext.find("governor: cadence 30.0 fps (90 Hz / 3): judged by DCS's GPU time per frame against the 22.2 ms "
                         "frame of 90 Hz / 2") != std::string::npos &&
              ctext.find("governor: cadence 90 Hz / 3: stage 3 is not an exact stage") != std::string::npos &&
              ctext.find("governor: cadence 90 Hz / 3: GPU-bound in") != std::string::npos &&
              ctext.find("governor: cadence 90 Hz / 3: headroom in") != std::string::npos &&
              ctext.find("frame rate no longer capped") != std::string::npos && ctext.find("trial:") == std::string::npos,
          "cadence: GPU-bound per DCS frame -> stages 1 then 2 (never 3, a paused stage left at once), no fps trial; "
          "headroom or a full render thread -> back to stage 0; logged; the cap's end said");
  }
  // REVIEW_R1 #7: frame generation hunting between 2X and 3X every second (90 Hz / 3 and 90 Hz / 2), DCS's GPU 21.3 ms
  // per frame in both (64 % at 30 fps, 96 % at 45 fps) against the one reference of the hunt, the 22.2-ms 2X frame:
  // one cadence, the window goes on and reaches its verdicts; the cadence line once, not at every switch.
  {
    Cap c3, c2, c2b;
    c3.fps = 30, c3.hz = 90, c3.div = 3;
    c2.fps = 45, c2.hz = 90, c2.div = 2;
    c2b.fps = 60, c2b.hz = 120, c2b.div = 2;
    const bool same = c2b.hz != c2.hz;
    perfmon::g_gov = Governor();
    perfmon::g_capHoldLogged = false;
    perfmon::g_cadence.Clear();
    perfmon::SetStage(0);
    double th = 30000;
    perfmon::g_gov.Reset(th);
    StartReportCapture();
    int maxStage = 0;
    for (int i = 0; i < 60; ++i) {
      perfmon::Sec s;
      s.t = ++th;
      s.cap = (i & 1) ? c2 : c3;
      s.fps = s.cap.fps;
      s.frames = static_cast<uint32_t>(s.fps);
      s.renderPct = 50, s.gpuPct = 99, s.dcsPct = (i & 1) ? 96 : 64;  // 21.3 ms of the 22.2-ms 2X frame: GPU-bound
                                                                      // (render thread 16.7 / 11.1 ms per frame)
      s.verdict = kCapped;
      perfmon::GovTick(s);
      maxStage = (std::max)(maxStage, g_govStage.load());
    }
    const std::string htext = StopReportCapture();
    perfmon::SetStage(0);
    perfmon::g_gov = Governor();
    perfmon::g_cadence.Clear();
    size_t starts = 0;
    for (size_t at = htext.find("judged by DCS's GPU time per frame"); at != std::string::npos;
         at = htext.find("judged by DCS's GPU time per frame", at + 1))
      ++starts;
    printf("     cadence hunting 2X/3X: max stage %d, cadence lines %zu\n", maxStage, starts);
    Check(same && maxStage == 2 && starts == 1,
          "cadence: 2X <-> 3X every second at the same refresh is one cadence: the governor still steps down to stage 2, "
          "the cadence line logged once");
  }
  // [Governor] Enabled=0 in the middle of a step's fps trial: stage 0 at once,
  // and the trial is dropped. It stayed armed: re-enabled, its old B seconds
  // and new seconds at stage 0 decided the step (recheck, then kept or
  // reverted) on data from before the pause.
  {
    perfmon::g_gov = Governor();
    perfmon::SetStage(0);
    double tg = 9000;
    perfmon::g_gov.Reset(tg);
    auto sec = [&](double fps, int verdict) {
      perfmon::Sec s;
      s.t = ++tg;
      s.frames = static_cast<uint32_t>(fps);
      s.fps = fps;
      s.renderPct = 50;
      s.gpuPct = verdict == kGpu ? 99 : 70;
      s.verdict = verdict;
      perfmon::GovTick(s);
    };
    bool stepped = false;
    for (int i = 0; i < 120 && !stepped; ++i) {
      sec(60, kGpu);
      stepped = perfmon::g_gov.trial && g_govStage.load() == 1;
    }
    for (int i = 0; i < 15; ++i) sec(75, kGpu);  // B: 15 s at stage 1
    const bool midTrial = perfmon::g_gov.trial && perfmon::g_gov.trialPhase == 1;
    g_cfg.govEnabled = false;
    sec(75, kGpu);
    const bool off = g_govStage.load() == 0 && !perfmon::g_gov.trial;
    g_cfg.govEnabled = true;
    bool trialEvent = false;
    for (int i = 0; i < 40; ++i) {
      sec(60, kMixed);
      const int ev = perfmon::g_gov.lastEvent;
      trialEvent |= ev == perfgov::kEvRecheck || ev == perfgov::kEvKept || ev == perfgov::kEvInconclusive ||
                    ev == perfgov::kEvRevertDown || ev == perfgov::kEvUnsteady;
    }
    Check(stepped && midTrial && off && !trialEvent && g_govStage.load() == 0,
          "governor: Enabled=0 during a trial -> stage 0 and the trial dropped (re-enabled, no stale verdict)");
    perfmon::SetStage(0);
    perfmon::g_gov = Governor();
  }
  // bugfix-07: a mission event (exports.inc OnMissionEvent) during a step's trial: the worker's next GovTick puts the
  // stage back and says so.
  {
    perfmon::g_gov = Governor();
    perfmon::SetStage(0);
    perfmon::g_missionEventsSeen = perfmon::g_missionEvents.load();
    double tg = 12000;
    perfmon::g_gov.Reset(tg);
    auto sec = [&](double fps, int verdict) {
      perfmon::Sec s;
      s.t = ++tg;
      s.frames = static_cast<uint32_t>(fps);
      s.fps = fps;
      s.renderPct = 50;
      s.gpuPct = verdict == kGpu ? 99 : 70;
      s.verdict = verdict;
      perfmon::GovTick(s);
    };
    bool stepped = false;
    for (int i = 0; i < 120 && !stepped; ++i) {
      sec(60, kGpu);
      stepped = perfmon::g_gov.trial && g_govStage.load() == 1;
    }
    StartReportCapture();
    perfmon::g_missionEvents.fetch_add(1);
    sec(60, kGpu);
    const std::string text = StopReportCapture();
    Check(stepped && g_govStage.load() == 0 && !perfmon::g_gov.trial &&
              text.find("governor: mission change: step 1 had no fps verdict") != std::string::npos,
          "governor: a mission event during a step's trial -> back to stage 0 at the next second, logged");
    perfmon::SetStage(0);
    perfmon::g_gov = Governor();
  }
  // Bench: both states capped -> a note at the top of the result.
  {
    std::vector<BenchBlock> blocks;
    for (int i = 0; i < 4; ++i) {
      BenchBlock b;
      b.on = i % 2 == 1;
      b.seconds = 5;
      b.frames = 150;
      b.intervalsMs = Steady(1000.0 / 30, 150, 0.4, i + 3);
      b.procCycles = 1000000;
      blocks.push_back(b);
    }
    StartReportCapture();
    Summarize(blocks, 3e9, "the switch is back", "cap test");
    const std::string r = StopReportCapture();
    const size_t head = r.find("==== BENCH RESULT"), note = r.find("NOTE: frame rate was locked at 30.0 fps (refresh 90 Hz / 3)");
    Check(head != std::string::npos && note != std::string::npos && note > head &&
              r.find("process_cpu_ms/frame") != std::string::npos,
          "bench: both states capped -> the note right under BENCH RESULT (compare process CPU per frame instead)");
  }
  CadenceRegimeTests();
  BenchReportTests();
  BenchPacingTests();
}

// The A/B report (bench.h, GitHub #77): what a reader can take from it.
std::vector<BenchBlock> ReportBlocks(int n, int frames, double ms) {
  std::vector<BenchBlock> v;
  for (int i = 0; i < n; ++i) {
    BenchBlock b;
    b.on = i % 2 == 1;
    b.seconds = frames * ms / 1000;
    b.frames = frames;
    b.intervalsMs = Steady(ms, frames, 3.0, i + 11);  // too uneven for a cap
    b.procCycles = 3000000ull * frames;               // 1 ms per frame at 3 GHz
    v.push_back(std::move(b));
  }
  return v;
}
std::string ReportText(const std::vector<BenchBlock>& blocks) {
  StartReportCapture();
  Summarize(blocks, 3e9, "the engine optimizations are ON again as configured", "report test");
  return StopReportCapture();
}
std::string ReportRow(const std::string& r, const char* field) {  // the line that starts with the field's name
  const size_t a = r.find("\n  " + std::string(field) + " ");
  return a == std::string::npos ? "" : r.substr(a + 1, r.find('\n', a + 1) - a - 1);
}
void BenchReportTests() {
  const int hz0 = g_headsetHz;
  g_headsetHz = 72;
  {  // #77: collect-thread CPU non-zero in 2 of 24 blocks (OFF and ON, 0.96 and 1.03 ms): reported as -100 %
    std::vector<BenchBlock> b = ReportBlocks(24, 286, 17.0);
    b[0].rtCycles = 2868000ull * 286, b[0].rtFrames = 286;   // next to block 1 (ON, zero): the only pair
    b[13].rtCycles = 3090000ull * 286, b[13].rtFrames = 286;  // between two zero OFF blocks: no pair
    const std::string r = ReportText(b), row = ReportRow(r, "collect_thread_cpu_ms/frame");
    Check(row.find("too few values (pairs: 1)") != std::string::npos && row.find('%') == std::string::npos &&
              row.find("OFF     0.080  ON     0.086") != std::string::npos,
          "bench report: a value in 2 of 24 blocks (#77) gets no percentage, its means stay");
    Check(ReportRow(r, "process_cpu_ms/frame").find("% +/- ") != std::string::npos, "bench report: ... the other rows keep theirs");
  }
  {  // enough pairs, but most OFF blocks are zero: three lucky blocks would make the figure
    std::vector<BenchBlock> b = ReportBlocks(16, 286, 17.0);
    for (int i : {0, 4, 8}) b[i].rtCycles = 3000000ull * 286, b[i].rtFrames = 286;
    Check(ReportRow(ReportText(b), "collect_thread_cpu_ms/frame").find("too few values") != std::string::npos,
          "bench report: zero in most OFF blocks: no percentage, also with five pairs");
    for (int i = 0; i < 16; i += 2) b[i].rtCycles = 3000000ull * 286, b[i].rtFrames = 286;
    Check(ReportRow(ReportText(b), "collect_thread_cpu_ms/frame").find("change -100.00% +/- 0.00% (significant)") != std::string::npos,
          "bench report: work that is gone in every ON block is a real -100 %");
  }
  {  // two pairs (a run cut short by discarded blocks), three pairs
    std::vector<BenchBlock> b = ReportBlocks(6, 286, 17.0);
    Check(ReportRow(ReportText(b), "process_cpu_ms/frame").find("change  +0.00% +/- 0.00%") != std::string::npos,
          "bench report: three pairs give a percentage");
    b[3].frames = 0;
    const std::string r = ReportText(b);
    Check(ReportRow(r, "process_cpu_ms/frame").find("too few values (pairs: 2)") != std::string::npos, "bench report: two pairs do not");
    Check(r.find("no frames counted in block 4 (ON) of 6") != std::string::npos, "bench report: a block without frames is named");
    Check(ReportText(ReportBlocks(6, 286, 17.0)).find("no frames counted") == std::string::npos, "bench report: ... and only then");
  }
  {  // a drift: the means say less, each pair says more
    std::vector<BenchBlock> b = ReportBlocks(8, 286, 17.0);
    const double cpu[8] = {8, 7, 4, 3.5, 2, 1.8, 1, 5};
    for (int i = 0; i < 8; ++i) b[i].procCycles = static_cast<uint64_t>(cpu[i] * 3e6 * 286);
    const std::string r = ReportText(b);
    const size_t note = r.find("NOTE: OFF and ON are means over all blocks; change is the mean of each ON block's own change"),
                 row = r.find("  process_cpu_ms/frame ");
    Check(note != std::string::npos && row != std::string::npos && note < row && r.find("even in sign", note) < row,
          "bench report: the line above the rows says what change is and why it can differ from OFF / ON");
  }
  {  // the last line
    const std::string r = ReportText(ReportBlocks(6, 286, 17.0));
    Check(r.find("==== end of bench") != std::string::npos && r.find("restored to") == std::string::npos &&
              r.find("the engine optimizations are ON again as configured ====") != std::string::npos,
          "bench report: the last line says what is back; its first words stay (the rig readers end the part there)");
  }
  {  // pacing: 72 Hz, uncapped: late = over 20.8 ms; one state with three long frames
    std::vector<BenchBlock> b = ReportBlocks(8, 300, 14.5);
    b[2].intervalsMs[7] = 61.5f, b[2].intervalsMs[90] = 25.0f, b[4].intervalsMs[3] = 33.0f;
    const std::string r = ReportText(b);
    Check(r.find("late = over 20.8 ms, half a refresh past the frame budget of 13.9 ms (the headset's 72 Hz)") != std::string::npos,
          "bench report: pacing names its limit and where the budget comes from");
    Check(r.find("    all OFF    frames   1200  worst    61.5  p99 ") != std::string::npos &&
              r.find("late 3 (0.25 %)") != std::string::npos && r.find("    all ON     frames   1200") != std::string::npos,
          "bench report: pacing per state: worst frame and late frames");
    Check(r.find("    3 OFF      frames    300  worst    61.5  p99 ") != std::string::npos &&
              r.find("p99.9 too few  late 2 (0.67 %)") != std::string::npos,
          "bench report: pacing per block; p99.9 is not given from 300 frames");
    Check(r.find("NOT MEANINGFUL") == std::string::npos, "bench report: pacing of 1200 frames a state without a warning");
    // the csv file: the old columns first, the pacing after them
    const size_t f = r.find("bench_");
    const std::string name = f == std::string::npos ? "" : r.substr(f, r.find(')', f) - f);
    std::string head, third;
    if (FILE* csv = _wfsopen((g_dir + std::wstring(name.begin(), name.end())).c_str(), L"r", _SH_DENYNO)) {
      char line[1024];
      for (int i = 0; fgets(line, sizeof(line), csv); ++i) {
        if (i == 0) head = line;
        if (i == 3) third = line;
      }
      fclose(csv);
    }
    Check(head.rfind("block,on,seconds,frames,fps,frame_ms,p95_ms,process_cpu_ms_per_frame,", 0) == 0 &&
              head.find("gbuffer_pass_ms_per_frame,worst_ms,p99_ms,p999_ms,late_frames,late_over_ms\n") != std::string::npos &&
              third.rfind("2,0,", 0) == 0 && third.find(",61.500,") != std::string::npos && third.find(",,2,20.833\n") != std::string::npos,
          "bench report: the csv keeps its columns and gets the pacing at the end, empty where not given");
  }
  {  // too few frames; and DCS held at a fraction of the rate
    Check(ReportText(ReportBlocks(6, 200, 17.0)).find("NOT MEANINGFUL: too few frames (OFF 600, ON 600") != std::string::npos,
          "bench report: pacing from 600 frames a state says that it is not meaningful");
    std::vector<BenchBlock> b = ReportBlocks(8, 300, 1000.0 / 36);
    for (auto& x : b) x.intervalsMs = Steady(1000.0 / 36, 300, 0.4, 5);
    const std::string r = ReportText(b);
    Check(r.find("frame budget of 27.8 ms (the detected cap, 36.0 fps = 72 Hz / 2)") != std::string::npos &&
              r.find("NOT MEANINGFUL for what you see: DCS runs at a fraction") != std::string::npos,
          "bench report: held at half the rate: the budget is the cap's, and the figures are said to be DCS's own frames");
    for (auto& x : b) x.intervalsMs[9] = 41.4f, x.intervalsMs[70] = 41.95f;  // one refresh late (41.7), with jitter
    const std::string l = ReportText(b);
    Check(l.find("late = over 34.7 ms") != std::string::npos && l.find("late 8 (0.67 %)") != std::string::npos &&
              l.find("late 2 (0.67 %)") != std::string::npos,
          "bench report: at half the rate a frame one refresh late counts, whatever the jitter (1.5 x would lie on it)");
    g_headsetHz = 90;
    for (auto& x : b) x.intervalsMs = Steady(x.on ? 2000.0 / 90 : 3000.0 / 90, 300, 0.4, 5);
    const std::string d = ReportText(b);
    Check(d.find("late = over 27.8 ms") != std::string::npos && d.find("late 1200 (100.00 %)") != std::string::npos &&
              d.find("late 0 (0.00 %)") != std::string::npos && d.find("more than half the frames are late") != std::string::npos,
          "bench report: 90 / 3 against 90 / 2: every frame of the slower state is late, none by chance");
    g_headsetHz = 0;
    const std::string u = ReportText(ReportBlocks(8, 300, 15.7));
    Check(u.find("late frames not counted: no frame budget") != std::string::npos && u.find("late -") != std::string::npos,
          "bench report: no rate and no cap: no late frames are counted, and the report says why");
  }
  g_headsetHz = hz0;
}
void BenchPacingTests() {
  std::vector<float> v;
  for (int i = 1; i <= 1000; ++i) v.push_back(static_cast<float>(i));
  const Pacing p = PacingOf(v, 900);
  Check(p.worst == 1000 && p.p99 == 990 && p.p999 == 999 && p.late == 100, "bench pacing: nearest rank over 1000 frames");
  v.resize(999);
  Check(PacingOf(v, 0).p999 < 0 && PacingOf(v, 0).late == 0, "bench pacing: no p99.9 from 999 frames, no late frames without a limit");
  v.resize(99);
  Check(PacingOf(v, 0).p99 < 0 && PacingOf({}, 5).frames == 0, "bench pacing: no p99 from 99 frames; no frames, no figure");
  Cap c72, c36, none;
  c72.fps = 72, c72.hz = 72, c72.div = 1, c36.fps = 36, c36.hz = 72, c36.div = 2;
  Check(std::fabs(PacingBudgetOf(c36, c72, 0).ms - 1000.0 / 72) < 1e-9 && std::fabs(PacingBudgetOf(c36, none, 0).ms - 1000.0 / 72) < 1e-9 &&
            std::fabs(PacingBudgetOf(c36, c36, 90).ms - 1000.0 / 36) < 1e-9 && PacingBudgetOf(none, none, 0).ms == 0,
        "bench pacing: one budget for both states: the faster cap, else one refresh, else none");
  std::string all;
  for (const std::string& l : PacingLines(ReportBlocks(8, 300, 15.7), none, none, 72, true)) all += l + "\n";
  Check(all.find("if it is generating") != std::string::npos && all.find("NOT MEANINGFUL") == std::string::npos,
        "bench pacing: the frame generation layer loaded (the headset panel alone loads it too): said, without a verdict");
}

// Every new log line runs once with plausible data (a format/argument
// mismatch would show here, not in DCS); the captured text is checked.
void LinesRun() {
  RecSave save;
  Init();
  g_frames = 0;
  g_tid = 0;
  g_lastQpc = 0;
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  int64_t q = f.QuadPart;
  for (int i = 0; i < 450; ++i) {
    OnCollect(62, 4, 2, q);
    q += f.QuadPart / 45;
  }
  perfmon::g_secCount = 0;
  perfmon::g_framesPerfAt = 0;
  perfmon::g_lastPerfT = 0;
  for (int i = 1; i <= 10; ++i) {
    perfmon::Sec s;
    s.t = i;
    s.frames = 45;
    s.renderPct = 58;
    s.gpuPct = 97;
    s.dcsPct = 90;
    s.verdict = i == 3 ? kMixed : kGpu;
    perfmon::g_sec[perfmon::g_secCount++ % perfmon::kSecs] = s;
  }
  StartReportCapture();
  perfmon::PerfLine(10.0);
  perfmon::LogViews(4, 2);
  perfmon::LogViews(2, 0);
  perfmon::LogEnvStart();
  const bool ad = perfmon::OpenFirstAdapter();
  if (ad) {
    perfmon::LogGpuEnv();
    perfmon::g_vramSeen = perfmon::VramSeen();
    perfmon::g_vramSeen.Add(900000ull << 20, 3ull << 20);  // two seconds since the last line
    perfmon::g_vramSeen.Add(800000ull << 20, 7ull << 20);
    perfmon::LogVram();
    perfmon::LogVram();  // the next line starts over: no second between them
  }
  perfmon::OnToggle(true);
  perfmon::ToggleTick(perfmon::Now() + 13);
  // The governor stepping down and up through GovTick (both recorders "ready").
  g_cfg.shadowRecorder = true;
  g_cfg.gbufferRecorder = true;
  g_cfg.shadowInst = true;
  g_cfg.gbufferBatch = false;
  g_cfg.shadowRecorderSplit = 0xf;
  g_cfg.gbufferRecorderHelpers = 2;
  g_cfg.govEnabled = true;
  shrec::g_state = 1;
  gbrec::g_state = 1;
  shadowinst::g_onGb = true;
  shadowinst::g_gbInstalled = true;
  g_engineOff = false;
  perfmon::g_gov = Governor();
  perfmon::g_govAnnounced = false;
  perfmon::SetStage(0);
  double t = 1000;
  perfmon::g_gov.Reset(t);
  for (int i = 0; i < 12; ++i) {
    perfmon::Sec s;
    s.t = ++t;
    s.renderPct = 55;
    s.gpuPct = 98;
    s.verdict = kGpu;
    perfmon::GovTick(s);
  }
  const int down = g_govStage.load();
  for (int i = 0; i < 12; ++i) {
    perfmon::Sec s;
    s.t = ++t;
    s.renderPct = 96;
    s.gpuPct = 70;
    s.verdict = kCpu;
    perfmon::GovTick(s);
  }
  const int up = g_govStage.load();
  // With fps: a step down that loses fps is reverted and logged.
  perfmon::g_gov = Governor();
  perfmon::g_gov.Reset(t);
  for (int i = 0; i < 50; ++i) {
    perfmon::Sec s;
    s.t = ++t;
    s.frames = 45;
    s.fps = g_govStage.load() >= 1 ? 44.0 : 45.0;
    s.renderPct = 55;
    s.gpuPct = 98;
    s.verdict = kGpu;
    perfmon::GovTick(s);
  }
  const int reverted = g_govStage.load();
  g_cfg.govEnabled = false;
  perfmon::SetStage(2);
  perfmon::Sec s;
  s.t = ++t;
  perfmon::GovTick(s);
  const int offStage = g_govStage.load();
  const std::string text = StopReportCapture();
  perfmon::SetStage(0);
  perfmon::Shutdown();
  perfmon::g_kmt = perfmon::Kmt();
  perfmon::g_ad = perfmon::Adapter();
  perfmon::g_secCount = 0;
  g_tid = 0;
  g_frames = 0;
  auto has = [&](const char* k) { return text.find(k) != std::string::npos; };
  Check(has("perf: fps=45.0 ft p50/p95=22.2/22.2 ms render-thread busy=58% gpu util=97% (dcs 90%) verdict=capped 45.0 fps = 90/2 (9 s GPU") &&
            has("views=4 pairs=2"),
        "perf line: fps, frame p50/p95, busy, gpu, verdict with its seconds, views (exactly 45 fps: a 90/2 cap wins over GPU)");
  {
    // regress-07: the process's handles, threads and private memory at the end of the line (this test process's own).
    const perfmon::ProcCounts c = perfmon::ReadProcCounts();
    const auto at = text.find("views=4 pairs=2 handles=");
    Check(c.ok && c.handles > 10 && c.threads >= 1 && c.privateMb > 1 && at != std::string::npos &&
              text.find(" threads=", at) != std::string::npos && text.find(" private=", at) != std::string::npos &&
              text.find(" MB", at) != std::string::npos,
          "perf line: handle, thread and private memory counts of the process (a leak shows as a trend)");
  }
  Check(has("quad views recognised yes") && has("quad views recognised NO (stereo"), "env views line: quad and stereo");
  Check(has("env: DCS ") && has("OpenXR runtime ") && has("streamers/runtimes running: "), "env start line");
  Check(!ad || (has("env: GPU ") && has("driver ") && has("VRAM budget")), "env GPU line (first adapter here)");
  if (has("vram: DCS uses ")) {
    // What the readers of the line parse stays in front (tools/vram/vramcount.py).
    const auto at = text.find("vram: DCS uses "), next = text.find("vram: DCS uses ", at + 1);
    const std::string line = at == std::string::npos ? "" : text.substr(at, text.find('\n', at) - at);
    const std::string tail = "; since the last line: peak 900000 MB, lowest budget 3 MB";
    Check(line.find(" MB local budget (") != std::string::npos && line.find("%), non-local ") != std::string::npos &&
              line.size() > tail.size() && line.compare(line.size() - tail.size(), tail.size(), tail) == 0 &&
              next != std::string::npos && text.substr(next, text.find('\n', next) - next).find("peak") == std::string::npos,
          "vram line: ends with the peak use and the lowest budget of the seconds since the last one");
  }
  Check(has("toggle: engine OFF; the 10 s before (engine ON)") && has("toggle: the 10 s after (engine OFF"),
        "toggle lines: before and after");
  Check(down == 1 && up == 0 && has("governor: on (") && has("governor: GPU-bound in") && has("-> stage 1") &&
            has("governor: not GPU-bound in") && has("-> stage 0"),
        "governor lines: announced, stepped down to 1 and back up to 0 through GovTick");
  Check(offStage == 0 && has("governor: off ([Governor] Enabled=0)"), "governor: Enabled=0 returns to stage 0");
  Check(reverted == 0 && has("trial: kept only if fps rises") && has("governor: step 1 reverted: fps 45.0 -> 44.0") &&
            has("stage 1 blocked for 300 s") && has("rechecking stage 0 for 10 s"),
        "governor lines: a step down that lowers fps is logged as reverted with both fps values");
}

// feature-health item 3 (B4): 2X at 90 Hz judged against the 11.1-ms frame of 90/1, DCS's GPU 15.3-18.8 ms per frame
// (pilot flight 2026-12-06, Kola night, DcsQvCull.log 08:22:04-08:23:44). The exact stages give ~0.3 ms: out of reach.
// Before: stage 0 -> 1 -> 2 (render thread 7.7 -> 11.1 ms), then the full render thread sent it back up, 8 changes in
// 100 s at a fixed 45 fps. The model: the render thread grows with the stage as logged (7.7 ms at 0, ~9.4 at 1, 11.1 at
// 2), DCS's GPU walks through the logged 15.3..18.8 ms. Only the classification and GovTick run; no image path.
void ReachTests() {
  Cap c2;
  c2.fps = 45, c2.hz = 90, c2.div = 2;
  CadenceThresholds ct;  // defaults: 90 / 80 / 85, reach 105
  const double budget = CadenceBudgetMs(c2);
  auto pctOf = [](double ms) { return ms * 45.0 / 10.0; };  // ms per frame at 45 fps -> % busy
  // Classification: 15.3 ms (138 %) out of reach whatever the render thread; 11.0 ms (99 %) still GPU-bound; the edge.
  const Verdict out15 = ClassifyCadence(45, pctOf(7.7), pctOf(15.3), c2, ct);
  const Verdict out18 = ClassifyCadence(45, pctOf(11.1), pctOf(18.8), c2, ct);  // render thread full too: CPU (no step either)
  const Verdict in11 = ClassifyCadence(45, pctOf(7.7), pctOf(11.0), c2, ct);
  const Verdict edgeIn = ClassifyCadence(45, pctOf(7.7), pctOf(budget * 1.049), c2, ct);
  const Verdict edgeOut = ClassifyCadence(45, pctOf(7.7), pctOf(budget * 1.051), c2, ct);
  CadenceThresholds off = ct;
  off.reachPct = 0;
  const Verdict old15 = ClassifyCadence(45, pctOf(7.7), pctOf(15.3), c2, off);
  // 3X at 90 Hz against the 22.2-ms 2X frame: 15.2 ms is headroom (08:23:22), not out of reach.
  Cap c3;
  c3.fps = 30, c3.hz = 90, c3.div = 3;
  const Verdict x3 = ClassifyCadence(30, 8.7 * 3, 15.2 * 3, c3, ct);
  Check(out15 == kFar && out18 == kCpu && in11 == kGpu && edgeIn == kGpu && edgeOut == kFar && old15 == kGpu &&
            x3 == kCapped && std::string(VerdictName(kFar)) == "out of reach",
        "cadence reach: DCS's GPU above 105 % of the next cadence's frame is out of reach (pilot B4: 15.3 and 18.8 ms of "
        "11.1; a full render thread still reads CPU, both hold the stage); <= 105 % still GPU-bound; CadenceReachPct=0 as before");
  // Hysteresis: once out of reach, reachable again only at <= 100 %. An edge scene alternating 103.6 % / 106.3 % stays
  // out of reach (no flap between the verdicts); 99 % is GPU-bound again.
  CadenceReach r;
  bool hystOk = ClassifyCadence(45, pctOf(7.7), pctOf(11.5), c2, ct, nullptr, nullptr, &r) == kGpu && !r.out;
  hystOk &= ClassifyCadence(45, pctOf(7.7), pctOf(11.8), c2, ct, nullptr, nullptr, &r) == kFar && r.out;
  int flips = 0;
  Verdict prev = kFar;
  for (int i = 0; i < 40; ++i) {
    const Verdict v = ClassifyCadence(45, pctOf(7.7), pctOf((i & 1) ? 11.8 : 11.5), c2, ct, nullptr, nullptr, &r);
    flips += v != prev;
    prev = v;
  }
  int flipsNoHyst = 0;
  prev = kFar;
  for (int i = 0; i < 40; ++i) {
    const Verdict v = ClassifyCadence(45, pctOf(7.7), pctOf((i & 1) ? 11.8 : 11.5), c2, ct);
    flipsNoHyst += v != prev;
    prev = v;
  }
  hystOk &= ClassifyCadence(45, pctOf(7.7), pctOf(11.0), c2, ct, nullptr, nullptr, &r) == kGpu && !r.out;
  Check(hystOk && flips == 0 && flipsNoHyst >= 39,
        "cadence reach: hysteresis: out of reach above 105 %, reachable again only at <= 100 % (an edge scene at "
        "103.6 / 106.3 % keeps one verdict; without the state it flips every second)");
  // GovTick with the pilot's numbers: 120 s at 2X (both recorders on, as CapTests sets them).
  RecSave save;
  g_cfg.shadowRecorder = true;
  g_cfg.gbufferRecorder = true;
  g_cfg.shadowInst = true;
  g_cfg.gbufferBatch = false;
  g_cfg.govEnabled = true;
  shrec::g_state = 1;
  gbrec::g_state = 1;
  shadowinst::g_onGb = true;
  shadowinst::g_gbInstalled = true;
  g_engineOff = false;
  perfmon::g_govAnnounced = true;
  const double gpuMs[] = {15.3, 16.3, 18.8, 17.5, 16.9, 15.8, 15.5, 16.6, 16.4, 15.4};
  int endStage = -1;
  auto run = [&](int reachPct, int startStage, int* changes, int* maxStage, std::string* text) {
    const int saved = g_cfg.govCadenceReachPct;
    g_cfg.govCadenceReachPct = reachPct;
    perfmon::g_gov = Governor();
    perfmon::g_capHoldLogged = false;
    perfmon::g_cadence.Clear();
    perfmon::g_reach.Clear();
    perfmon::g_reachLineT = -1e9;
    perfmon::SetStage(startStage);
    perfmon::g_gov.stage = startStage;
    double t = 50000;
    perfmon::g_gov.Reset(t);
    *changes = 0;
    *maxStage = startStage;
    int last = startStage;
    StartReportCapture();
    for (int i = 0; i < 120; ++i) {
      const int st = g_govStage.load();
      perfmon::Sec s;
      s.t = ++t;
      s.frames = 45;
      s.fps = 45;
      s.renderPct = pctOf(7.7 + 1.7 * st);
      s.gpuPct = 86;
      s.dcsPct = pctOf(gpuMs[(i / 10) % 10]);
      s.verdict = kCapped;
      s.cap = c2;
      perfmon::GovTick(s);
      const int now = g_govStage.load();
      *changes += now != last;
      last = now;
      *maxStage = (std::max)(*maxStage, now);
    }
    *text = StopReportCapture();
    endStage = g_govStage.load();
    perfmon::SetStage(0);
    perfmon::g_gov = Governor();
    perfmon::g_cadence.Clear();
    perfmon::g_reach.Clear();
    g_cfg.govCadenceReachPct = saved;
  };
  int chOld = 0, maxOld = 0, chNew = 0, maxNew = 0, chBack = 0, maxBack = 0;
  std::string tOld, tNew, tBack;
  run(0, 0, &chOld, &maxOld, &tOld);    // before: the B4 limit cycle
  run(105, 0, &chNew, &maxNew, &tNew);  // now: stage 0 held
  run(105, 2, &chBack, &maxBack, &tBack);  // a stage 2 from before (a cadence that changed): back to 0, then held
  const int endBack = endStage;
  printf("     cadence reach (pilot B4 numbers, 120 s at 2X): before %d changes (max stage %d), now %d (max %d); from "
         "stage 2: %d changes\n",
         chOld, maxOld, chNew, maxNew, chBack);
  Check(chOld >= 4 && maxOld == 2,
        "cadence reach: the model reproduces B4 without the rule (stage 0 -> 2 and back, >= 4 changes in 120 s)");
  Check(chNew == 0 && maxNew == 0 && tNew.find("target out of reach: DCS's GPU 15.3 ms per frame against the 11.1 ms "
                                               "frame of 90 Hz / 1 (above 105%; reachable again at <= 100%)") !=
                                         std::string::npos &&
            tNew.find("GPU-bound in") == std::string::npos,
        "cadence reach: with the pilot's numbers stage 0 is held for 120 s (0 changes), 'target out of reach' logged");
  Check(maxBack == 2 && chBack <= 2 && tBack.find("-> stage 0") != std::string::npos &&
            tBack.find("GPU-bound in") == std::string::npos && endBack == 0,
        "cadence reach: from stage 2, out-of-reach seconds count as headroom: back to stage 0 and held there");
}

// feature-health item 12: the 60-s lever line from counters the levers keep anyway.
void LeverTests() {
  perfmon::LeverSnap a, b;
  b.texHook = true;
  b.cbHook = false;
  a.texPassed = 1000, b.texPassed = 1000 + 60 * 250;
  a.refreshes = 5000, b.refreshes = 5000 + 60 * 680;
  a.sbPasses = 10, b.sbPasses = 10 + 7200;
  a.sbCasters = 100, b.sbCasters = 100 + 900000;
  a.sbLeaders = 0, b.sbLeaders = 40000;
  a.sbSkipped = 0, b.sbSkipped = 300000;
  a.sbFallbacks = 5, b.sbFallbacks = 2;  // reset in between (a suite): its value
  b.instDone = 120, b.instOk = 118;
  // R1 (final audit): TakeLevers sees the texture-bind hook in its slot whatever variant Small RT 2 put there.
  {
    void** const savedSlot = texbind::g_slot;
    void* slot = nullptr;
    texbind::g_slot = &slot;
    bool all = true;
    for (void* v : {reinterpret_cast<void*>(&texbind::Hook), reinterpret_cast<void*>(&texbind::HookOne),
                    reinterpret_cast<void*>(&texbind::HookTimed)}) {
      slot = v;
      all = all && perfmon::TakeLevers().texHook;
    }
    slot = reinterpret_cast<void*>(&perfmon::TakeLevers);  // anything else: not ours
    const bool other = !perfmon::TakeLevers().texHook;
    texbind::g_slot = savedSlot;
    Check(all && other, "levers: the texture-bind hook counts as in for Hook, HookOne and HookTimed, out for anything else");
  }
  const std::string text = perfmon::LeverText(b, a, 60);
  const bool ok = text == "levers (last 60 s): texdedupe hook in, requests passed 250/s; cbskip hook out; timer cache "
                          "680 refreshes/s; shadow batching 7200 passes, 900000 casters, 40000 instanced draws, 300000 "
                          "casters skipped into them, 2 fallbacks; shadow instancing keys ok 118 of 120";
  // The worker's path: the first call takes the baseline only, the next logs; outside DCS no hook is in a slot.
  perfmon::g_leverT = -1;
  StartReportCapture();
  perfmon::LeverLine(100);
  const std::string first = StopReportCapture();
  StartReportCapture();
  perfmon::LeverLine(160);
  const std::string second = StopReportCapture();
  perfmon::g_leverT = -1;
  if (!ok) printf("     lever line: %s\n", text.c_str());
  Check(ok && first.find("levers (") == std::string::npos &&
            second.find("levers (last 60 s): texdedupe hook out") != std::string::npos &&
            second.find("cbskip hook out") != std::string::npos,
        "lever line: per-s rates and per-window counts from the levers' own counters (a reset counter reads its value), "
        "hook states; the first call only takes the baseline");
}

// The statistics move from the first adapter to DCS's (a PC with two graphics cards): what the vram line says of the
// seconds since the last one is of DCS's adapter alone.
void VramAdapterMove() {
  ID3D11Device* dev = nullptr;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, nullptr))) {
    QvSkip("vram line: no WARP device\n");
    return;
  }
  ID3D11Device* const devWas = shadowinst::g_device;
  const double retryWas = perfmon::g_dcsAdapterRetryT;
  const int sourceWas = perfmon::g_gpuSource;
  shadowinst::g_device = dev;
  // Two seconds of another card with more memory than DCS's.
  const auto other = [](LUID luid) {
    perfmon::g_ad.desc.AdapterLuid = luid, perfmon::g_ad.fromDcs = false, perfmon::g_dcsAdapterRetryT = 0;
    perfmon::g_vramSeen = perfmon::VramSeen();
    perfmon::g_vramSeen.Add(20ull << 30, 22ull << 30), perfmon::g_vramSeen.Add(19ull << 30, 23ull << 30);
  };
  other(LUID{0x1234, 0x77});
  StartReportCapture();
  perfmon::TryDcsAdapter(10);
  const std::string log = StopReportCapture();
  const bool moved = perfmon::g_ad.fromDcs && log.find("GPU statistics moved to DCS's adapter") != std::string::npos;
  const bool fresh = !perfmon::g_vramSeen.seconds && !perfmon::g_vramSeen.peak && perfmon::g_vramSeen.lowest == ~0ull;
  Check(moved && fresh, "vram line: the statistics move to DCS's adapter: its peak and lowest budget begin anew");
  other(perfmon::g_ad.desc.AdapterLuid);
  StartReportCapture();
  perfmon::TryDcsAdapter(20);
  StopReportCapture();
  Check(perfmon::g_ad.fromDcs && perfmon::g_vramSeen.seconds == 2 && perfmon::g_vramSeen.peak == 20ull << 30,
        "vram line: DCS's adapter was the first one all along: they are kept");
  perfmon::KmtClose();
  perfmon::g_vramSeen = perfmon::VramSeen();
  if (perfmon::g_ad.a3) perfmon::g_ad.a3->Release();
  perfmon::g_ad = perfmon::Adapter();
  perfmon::g_dcsAdapterRetryT = retryWas, perfmon::g_gpuSource = sourceWas;
  shadowinst::g_device = devWas;
  dev->Release();
}

void Run() {
  Sampler();
  Detector();
  Stages();
  Hysteresis();
  FpsProof();
  ApplyPath();
  StaleAcrossPause();
  KillSwitchReplay();
  RecycledHeap();
  StatusBits();
  Lines();
  LinesRun();
  CapTests();
  ReachTests();
  LeverTests();
  KmtFake();
  GpuBusy();
  VramAdapterMove();
}

}  // namespace govtest
