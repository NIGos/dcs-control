// N4 (fable audit 2026-12-07 A5): trees_by_limit.h on synthetic seconds, the perf_mon wiring (the worker's spread key),
// and the config keys. QV_TREES_ONLY=1 runs only these.
#pragma once

namespace treestest {

using treelim::Input;
using treelim::State;
using treelim::Step;
using treelim::HoldsStock;
using treelim::EventLine;
using treelim::kOn;
using treelim::kOff;
using treelim::kObserve;
using treelim::kNone;
using treelim::kToStock;
using treelim::kToOn;
using treelim::kMaxDwellSec;
using Rule = treelim::Config;

Input Sec(double rt, double gpu, double budget) {
  Input in;
  in.valid = true;
  in.fps = 30;
  in.rtMs = rt, in.gpuMs = gpu, in.budgetMs = budget;
  return in;
}

// Ramp F-4E with FG (I_LEVERS §2): render thread 29.4 ms against the 33.3 ms frame of 90/3, DCS's GPU 23.7 ms.
const Input kRamp = Sec(29.4, 23.7, 33.3);
// After the switch: the render thread 0.7 ms lighter, the GPU 1.6 ms heavier: still render-bound, no switch back.
const Input kRampStock = Sec(28.7, 25.3, 33.3);
// Low flight over forest: GPU-bound.
const Input kForest = Sec(24.0, 31.5, 33.3);

// Review 3: closed loop. A steady scene whose trees-on reading sits just above the entry (G = shift + margin + 0.01);
// while the rule holds the trees stock, the reading is the same scene moved by the switch's real effect (render thread
// lighter by rtEff, GPU heavier by gpuEff). Every measured effect (0.45-0.96 ms RT, 1.3-2.0 ms GPU) must give exactly
// one switch in 2000 s: no bounce from the rule's own effect. (The first rule entered at G >= 3 and left at G <= 1:
// with a 2.96 ms effect it went stock at 3.01 and saw 0.05 at once, a bounce by construction.)
void ClosedLoop() {
  Rule c;
  c.mode = kOn;
  const double shift = c.gpuCostMs + c.rtCostMs;
  const double effects[][2] = {{0.45, 1.3}, {0.7, 1.6}, {0.96, 2.0}, {0.45, 2.0}, {0.96, 1.3}};
  for (const auto& e : effects) {
    for (const double gOn : {shift + c.marginMs + 0.01, shift + c.marginMs + 0.5, shift + c.marginMs + 3.0}) {
      State s;
      double t = 0;
      const double gpuOn = 26.0, rtOn = gpuOn + gOn;  // render thread above 85 % of 33.3 ms
      for (int i = 0; i < 2000; ++i) {
        const Input in = s.stock ? Sec(rtOn - e[0], gpuOn + e[1], 33.3) : Sec(rtOn, gpuOn, 33.3);
        Step(s, c, in, t += 1);
      }
      char what[200];
      snprintf(what, sizeof(what), "trees by limit closed loop: effect RT %.2f / GPU %.2f ms, trees-on gap %.2f ms: one switch, "
               "no bounce", e[0], e[1], gOn);
      Check(s.switches == 1 && s.stock && s.bounces == 0, what);
    }
    // A gap the switch would close (trees-on gap 3.2 ms < shift + margin): never taken.
    State g;
    double t = 0;
    for (int i = 0; i < 600; ++i) Step(g, c, g.stock ? Sec(29.2 - e[0], 26.0 + e[1], 33.3) : Sec(29.2, 26.0, 33.3), t += 1);
    Check(g.switches == 0, "trees by limit closed loop: a gap the switch would close is never taken");
  }
  // The scene changes while stock: GPU-bound for real (forest): back on once, then held on.
  State f;
  double t = 0;
  for (int i = 0; i < 100; ++i) Step(f, c, f.stock ? Sec(29.4 - 0.96, 23.7 + 2.0, 33.3) : kRamp, t += 1);
  Check(f.stock && f.switches == 1, "trees by limit closed loop: ramp, stock once");
  for (int i = 0; i < 300; ++i) Step(f, c, f.stock ? Sec(24.0 - 0.96, 31.5 + 2.0, 33.3) : kForest, t += 1);
  Check(!f.stock && f.switches == 2, "trees by limit closed loop: forest, back on once and held");
}

// r10 vbpin gate (PinnedCosts): the readings of run 20261209-1605 vbpin_p (heavy_germany_f4, DLSS off, FG off; per-block
// means from its perf lines): pinned with the spread + packing on, render thread 19.23 ms, adapter GPU 16.72 ms, frame
// 19.82 ms; pinned without the hook (BillboardPack 0), 18.75 / 17.70 / 19.32 ms (effect RT -0.48, GPU +0.98).
// The scene's seconds scatter around G = 2.5 (p10 2.12, p90 3.08): the pinned set enters at G >= 2.0 (shift 1.5 +
// margin 0.5), so the block mean (G 2.51) enters; the unpinned set (3.0 + 1.0) never does.
void Pinned() {
  Rule base;
  base.mode = kOn;
  const Rule pin = treelim::PinnedCosts(base, true, 1.0, 0.5, 0.5);
  Check(pin.pinned && std::fabs(pin.gpuCostMs - 1.0) < 1e-9 && std::fabs(pin.rtCostMs - 0.5) < 1e-9 &&
            std::fabs(pin.marginMs - 0.5) < 1e-9 && std::fabs(treelim::Shift(pin) - 1.5) < 1e-9 &&
            pin.needSec == base.needSec && pin.dwellSec == base.dwellSec && pin.renderPct == base.renderPct,
        "trees by limit pinned: PinnedCosts swaps the costs and the margin only (shift 1.5 ms), the rest as configured");
  const Rule unp = treelim::PinnedCosts(base, false, 1.0, 0.5, 0.5);
  Check(!unp.pinned && unp.gpuCostMs == base.gpuCostMs && unp.rtCostMs == base.rtCostMs && unp.marginMs == base.marginMs,
        "trees by limit pinned: not covered: the configured (unpinned) costs and margin");
  const Input on = Sec(19.23, 16.72, 19.82);       // G 2.51: hook on (vbpin_p OFF state, block mean)
  const Input stockMean = Sec(18.75, 17.70, 19.32);  // hook out (vbpin_p ON state, block mean)
  // The unpinned set (shift 3.0) never switches in this CPU-bound scene: the reason the gate needs the pinned set.
  State u;
  double t = 0;
  for (int i = 0; i < 300; ++i) Step(u, base, on, t += 1);
  Check(!u.stock && u.switches == 0, "trees by limit pinned: the unpinned costs never switch in the vbpin_p scene");
  // The pinned set: stock after needSec, then held on the measured stock reading (G 1.05 > margin / 2): no bounce.
  State p;
  t = 0;
  int ev = 0;
  for (int i = 0; i < 10; ++i) ev |= Step(p, pin, on, t += 1);
  Check(p.stock && ev == kToStock, "trees by limit pinned: 10 seconds of the vbpin_p reading: stock (pin without the hook)");
  for (int i = 0; i < 1200; ++i) Step(p, pin, p.stock ? stockMean : on, t += 1);
  Check(p.stock && p.switches == 1 && p.bounces == 0, "trees by limit pinned: the measured stock reading is held 20 min");
  // Closed loop over the pinned effect range (real shift 1.2-1.7 ms, below shift + margin / 2 = 1.75): a scene just
  // above the entry switches once and never bounces from its own effect.
  const double effects[][2] = {{0.48, 0.98}, {0.4, 0.8}, {0.5, 1.2}, {0.4, 1.3}};
  for (const auto& e : effects) {
    for (const double gOn : {treelim::Shift(pin) + pin.marginMs + 0.01, treelim::Shift(pin) + pin.marginMs + 1.0}) {
      State s;
      double tt = 0;
      const double gpuOn = 16.0, rtOn = gpuOn + gOn, frame = rtOn + 0.6;
      for (int i = 0; i < 2000; ++i)
        Step(s, pin, s.stock ? Sec(rtOn - e[0], gpuOn + e[1], frame - e[0]) : Sec(rtOn, gpuOn, frame), tt += 1);
      char what[200];
      snprintf(what, sizeof(what), "trees by limit pinned closed loop: effect RT %.2f / GPU %.2f ms, gap %.2f ms: one switch",
               e[0], e[1], gOn);
      Check(s.switches == 1 && s.stock && s.bounces == 0, what);
    }
  }
  // GPU-bound (DLSS on, factorial 20261209-0958: GPU at or above the render thread) and the FG 3X ramp (k2trees
  // 20261209-1038: render thread 21.2 ms, DCS's GPU 32.7 ms against the 22.2 ms budget): never stock.
  State g;
  t = 0;
  for (int i = 0; i < 600; ++i) Step(g, pin, Sec(20.5, 20.9, 21.5), t += 1);
  for (int i = 0; i < 600; ++i) Step(g, pin, Sec(21.2, 32.7, 22.2), t += 1);
  Check(!g.stock && g.switches == 0, "trees by limit pinned: GPU-bound (DLSS on) and FG 3X readings: never stock");
  // The scene turns GPU-bound while stock: back on, and held on (G 1.2 < the 2.0 entry).
  State b;
  t = 0;
  for (int i = 0; i < 10; ++i) Step(b, pin, on, t += 1);
  for (int i = 0; i < 200; ++i) Step(b, pin, b.stock ? Sec(19.0, 19.3, 19.6) : Sec(19.5, 18.3, 19.9), t += 1);
  Check(!b.stock && b.switches == 2, "trees by limit pinned: GPU catches up while stock: back on, held");
  char line[400];
  treelim::EventLine(line, sizeof(line), kToStock, p, pin);
  Check(strstr(line, "billboard VBs pinned") && strstr(line, "shift 1.50 ms"),
        "trees by limit pinned: the switch line names the pinned set and its shift");
  treelim::EventLine(line, sizeof(line), kToStock, p, unp);
  Check(!strstr(line, "pinned"), "trees by limit pinned: the unpinned switch line does not");
}

void Pure() {
  Rule c;
  c.mode = kOn;
  State s;
  int ev = 0;
  double t = 0;
  for (int i = 0; i < 9; ++i) ev |= Step(s, c, kRamp, t += 1);
  Check(ev == 0 && !s.stock && s.streak == 9, "trees by limit: 9 render-bound seconds: no switch yet (needSec 10)");
  Check(Step(s, c, kRamp, t += 1) == kToStock && s.stock && HoldsStock(s, c),
        "trees by limit: the 10th render-bound second with the GPU 5.7 ms below: trees stock");
  ev = 0;
  for (int i = 0; i < 120; ++i) ev |= Step(s, c, kRampStock, t += 1);
  Check(ev == 0 && s.stock, "trees by limit: stock with the render thread still limiting: held (no flapping)");
  // The scene turns GPU-bound: back on after needSec seconds (dwell long passed).
  for (int i = 0; i < 9; ++i) ev |= Step(s, c, kForest, t += 1);
  Check(ev == 0 && s.stock, "trees by limit: 9 GPU-bound seconds: still stock");
  Check(Step(s, c, kForest, t += 1) == kToOn && !s.stock, "trees by limit: the 10th GPU-bound second: trees back on");
  Check(s.switches == 2 && s.bounces == 0 && s.dwell == c.dwellSec, "trees by limit: two switches, no bounce");

  // A broken streak: an invalid or a non-qualifying second restarts the count.
  State b;
  t = 0;
  for (int i = 0; i < 9; ++i) Step(b, c, kRamp, t += 1);
  Step(b, c, Input(), t += 1);
  for (int i = 0; i < 9; ++i) Step(b, c, kRamp, t += 1);
  Check(!b.stock && b.streak == 9, "trees by limit: a second without a reading restarts the streak");
  Step(b, c, Sec(29.4, 27.0, 33.3), t += 1);  // GPU only 2.4 ms below: not enough room for the trees' 2 ms + 1 ms
  Check(!b.stock && b.streak == 0, "trees by limit: GPU without room for the stock trees: no switch, streak reset");
  // Render thread with room (busy below 85 % of the deciding frame): no switch even with a GPU far below.
  State r;
  t = 0;
  for (int i = 0; i < 30; ++i) Step(r, c, Sec(20.0, 12.0, 33.3), t += 1);
  Check(!r.stock && r.switches == 0, "trees by limit: render thread with room: trees stay on");
  // A loading stall (4.7 fps, 146 ms of render thread): not judged.
  State l;
  t = 0;
  for (int i = 0; i < 30; ++i) {
    Input in = Sec(146.8, 19.1, 212.0);
    in.fps = 4.7;
    Step(l, c, in, t += 1);
  }
  Check(!l.stock && l.streak == 0, "trees by limit: seconds under 10 fps (loading) are not judged");
  for (int i = 0; i < 30; ++i) Step(l, c, Sec(80.2, 20.8, 22.2), t += 1);
  Check(!l.stock && l.streak == 0, "trees by limit: a render thread over two deciding frames (a stall) is not judged");

  // Dwell and bounce: switch, back after the dwell, again: the dwell doubles, then halves back after a calm switch.
  State d;
  t = 0;
  for (int i = 0; i < 10; ++i) Step(d, c, kRamp, t += 1);  // stock at t 10
  for (int i = 0; i < 40; ++i) Step(d, c, kForest, t += 1);
  Check(d.stock, "trees by limit: no switch back inside the dwell (60 s)");
  int k = 0;
  while (d.stock && k++ < 100) Step(d, c, kForest, t += 1);
  Check(!d.stock && d.lastChange == 70 && d.bounces == 1 && d.dwell == 120,
        "trees by limit: back on at the end of the dwell (t 70): a bounce, dwell doubled to 120 s");
  k = 0;
  while (!d.stock && k++ < 400) Step(d, c, kRamp, t += 1);
  Check(d.stock && d.lastChange == 190 && d.bounces == 2 && d.dwell == 240,
        "trees by limit: stock again at t 190 (120 s dwell): a second bounce, dwell 240 s");
  k = 0;
  while (d.stock && k++ < 1000) Step(d, c, kForest, t += 1);
  Check(!d.stock && d.lastChange == 430 && d.dwell == 480, "trees by limit: a third bounce: dwell 480");
  for (int i = 0; i < 2000; ++i) Step(d, c, kRamp, t += 1);
  Check(d.stock && d.dwell <= kMaxDwellSec, "trees by limit: the dwell is capped at 600 s");
  // Observe: decides as on but holds nothing; off: clears.
  Rule o = c;
  o.mode = kObserve;
  State ob;
  t = 0;
  for (int i = 0; i < 10; ++i) Step(ob, o, kRamp, t += 1);
  Check(ob.stock && !HoldsStock(ob, o), "trees by limit: observe decides but holds the trees on");
  char line[400];
  EventLine(line, sizeof(line), kToStock, ob, o);
  Check(strstr(line, "observe only") && strstr(line, "distant trees stock") && strstr(line, "29.4"),
        "trees by limit: the switch line (observe) names the numbers and the decision");
  Rule off = c;
  off.mode = kOff;
  Check(Step(ob, off, kRamp, t += 1) == kNone && !ob.stock && !HoldsStock(ob, off), "trees by limit: mode 0 clears the state");
  ClosedLoop();
  Pinned();
}

// The wiring: the module's tick against the governor's second, the worker's spread key, the kill paths.
void Wiring() {
  const int vb = g_cfg.billboardVbSpread, mode = g_cfg.treesByLimit;
  const bool engineOff = g_engineOff.load();
  g_cfg.billboardVbSpread = 256;
  g_cfg.treesByLimit = 1;
  perfmon::g_trees.Reset();
  perfmon::g_treesModeWas = 0;
  perfmon::g_treesMissionSeen = perfmon::g_missionEvents.load();
  perfmon::g_treesStock = false;
  perfmon::Sec s;
  s.fps = 30;  // 30 fps: 1 % busy = 0.33 ms; RT 29.4 ms = 88 %, GPU 23.7 ms = 71 %
  s.renderPct = 88.2;
  s.dcsPct = 60;
  s.gpuPct = 71.1;  // the adapter's share decides
  for (int i = 0; i < 10; ++i) {
    s.t = 100 + i;
    perfmon::TreesByLimitTick(s);
  }
  Check(perfmon::g_treesStock.load(), "trees by limit wiring: 10 render-bound seconds at 30 fps: the worker's spread goes stock");
  g_engineOff = true;
  s.t = 111;
  perfmon::TreesByLimitTick(s);
  Check(!perfmon::g_treesStock.load() && !perfmon::g_trees.stock, "trees by limit wiring: the kill switch puts the trees back on");
  g_engineOff = engineOff;
  for (int i = 0; i < 10; ++i) {
    s.t = 120 + i;
    perfmon::TreesByLimitTick(s);
  }
  Check(perfmon::g_treesStock.load(), "trees by limit wiring: stock again after the kill switch is released");
  perfmon::g_missionEvents.fetch_add(1);
  s.t = 131;
  perfmon::TreesByLimitTick(s);
  Check(!perfmon::g_treesStock.load(), "trees by limit wiring: a mission event puts the trees back on");
  g_cfg.treesByLimit = 2;
  for (int i = 0; i < 12; ++i) {
    s.t = 140 + i;
    perfmon::TreesByLimitTick(s);
  }
  Check(!perfmon::g_treesStock.load() && perfmon::g_trees.stock,
        "trees by limit wiring: observe decides stock, the worker's spread stays on");
  g_cfg.treesByLimit = 1;
  g_cfg.billboardVbSpread = 0;
  for (int i = 0; i < 12; ++i) {
    s.t = 160 + i;
    perfmon::TreesByLimitTick(s);
  }
  Check(!perfmon::g_treesStock.load() && !perfmon::g_trees.stock, "trees by limit wiring: spread key 0: nothing to switch");
  // r10 vbpin gate: the vbpin_p reading (19.23 / 16.72 ms at 50.5 fps) switches only with the pin's coverage.
  g_cfg.billboardVbSpread = 256;
  perfmon::g_trees.Reset();
  perfmon::g_treesStock = false;
  perfmon::g_treesMissionSeen = perfmon::g_missionEvents.load();
  perfmon::Sec q;
  q.fps = 1000.0 / 19.82;
  q.renderPct = 19.23 / 19.82 * 100.0;
  q.gpuPct = 16.72 / 19.82 * 100.0;
  q.dcsPct = 15.47 / 19.82 * 100.0;
  perfmon::g_treesPinned = false;
  for (int i = 0; i < 15; ++i) {
    q.t = 200 + i;
    perfmon::TreesByLimitTick(q);
  }
  Check(!perfmon::g_treesStock.load(), "trees by limit wiring: vbpin_p reading, billboard VBs not pinned: trees stay on");
  perfmon::g_treesPinned = true;
  for (int i = 0; i < 12; ++i) {
    q.t = 220 + i;
    perfmon::TreesByLimitTick(q);
  }
  Check(perfmon::g_treesStock.load() && perfmon::g_treesPinnedWas == 1,
        "trees by limit wiring: vbpin_p reading, every billboard VB pinned: stock (the pin without the hook)");
  perfmon::g_treesPinned = false;
  q.t = 240;
  perfmon::TreesByLimitTick(q);
  Check(!perfmon::g_treesStock.load() && !perfmon::g_trees.stock && perfmon::g_treesPinnedWas == 0,
        "trees by limit wiring: coverage lost while stock: back on at once");
  g_cfg.billboardVbSpread = vb;
  g_cfg.treesByLimit = mode;
  perfmon::g_trees.Reset();
  perfmon::g_treesStock = false;
  perfmon::g_treesPinned = false;
  perfmon::g_treesPinnedWas = -1;
  perfmon::g_treesModeWas = mode;
}

// Called by invariants_test.h (its ini and Load helpers, its saved state) after it loaded this ini:
//   [D3D] TreesByLimit=1, TreesByLimitGpuMs=1.5, TreesByLimitSec=5, TreesByLimitDwellSec=1
const char kKeysIni[] = "[D3D]\r\nTreesByLimit=1\r\nTreesByLimitGpuMs=1.5\r\nTreesByLimitSec=5\r\nTreesByLimitDwellSec=1\r\n";
void CheckKeys(const ::Config& c) {
  Check(c.treesByLimit == 1 && std::fabs(c.treesByLimitGpuMs - 1.5) < 1e-9 && c.treesByLimitSec == 5 &&
            std::fabs(c.treesByLimitRtMs - 1.0) < 1e-9 &&
            c.treesByLimitDwellSec == 5 && std::fabs(c.treesByLimitMarginMs - 1.0) < 1e-9 && c.treesByLimitRenderPct == 85,
        "trees by limit keys: read, clamped (dwell at least 5 s), defaults for the rest");
  ::Config d;
  Check(d.treesByLimit == 0, "trees by limit keys: off by default");
  Check(std::fabs(c.treesByLimitPinnedGpuMs - 1.0) < 1e-9 && std::fabs(c.treesByLimitPinnedRtMs - 0.5) < 1e-9 &&
            std::fabs(c.treesByLimitPinnedMarginMs - 0.5) < 1e-9 && std::fabs(d.treesByLimitPinnedGpuMs - 1.0) < 1e-9 &&
            std::fabs(d.treesByLimitPinnedRtMs - 0.5) < 1e-9 && std::fabs(d.treesByLimitPinnedMarginMs - 0.5) < 1e-9,
        "trees by limit keys: pinned costs default 1.0 / 0.5 ms, pinned margin 0.5 ms");
}

void Run() {
  Pure();
  Wiring();
}

}  // namespace treestest
