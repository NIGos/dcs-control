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
// The scene's seconds scatter around G = 2.5 (p10 2.12, p90 3.08): the pinned set enters at G >= 1.75 (shift 1.5 +
// margin 0.25 since the r10 vbgate fix), so the block mean (G 2.51) enters; the unpinned set (3.0 + 1.0) never does.
void Pinned() {
  Rule base;
  base.mode = kOn;
  const Rule pin = treelim::PinnedCosts(base, true, 1.0, 0.5, 0.25);
  Check(pin.pinned && std::fabs(pin.gpuCostMs - 1.0) < 1e-9 && std::fabs(pin.rtCostMs - 0.5) < 1e-9 &&
            std::fabs(pin.marginMs - 0.25) < 1e-9 && std::fabs(treelim::Shift(pin) - 1.5) < 1e-9 &&
            pin.needSec == base.needSec && pin.dwellSec == base.dwellSec && pin.renderPct == base.renderPct,
        "trees by limit pinned: PinnedCosts swaps the costs and the margin only (shift 1.5 ms), the rest as configured");
  const Rule unp = treelim::PinnedCosts(base, false, 1.0, 0.5, 0.25);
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
  // Closed loop over the pinned effect range (real shift 1.2-1.6 ms, below shift + margin / 2 = 1.625; measured 1.46): a scene just
  // above the entry switches once and never bounces from its own effect.
  const double effects[][2] = {{0.48, 0.98}, {0.4, 0.8}, {0.5, 1.1}, {0.4, 1.2}};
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
  // r10 vbgate 20261210-0900 vg_cpu: the adapter's G scatters p10 1.39 / p50 1.86 / p90 2.56 ms (about 1 ms of other
  // processes' GPU work). A 10-s cycle with those spreads (mean 1.857 ms): never 10 seconds in a row at the entry, so the
  // streak rule never entered; the window's mean does, once, and holds on the measured effect (stock mean 0.40 ms).
  const double scatter[10] = {1.39, 1.6, 1.86, 1.86, 2.1, 2.56, 1.5, 1.9, 2.2, 1.6};
  State w;
  t = 0;
  for (int i = 0; i < 1200; ++i) {
    const double gOn = scatter[i % 10], gpuOn = 17.5, rtOn = gpuOn + gOn, frame = rtOn + 0.5;
    Step(w, pin, w.stock ? Sec(rtOn - 0.48, gpuOn + 0.98, frame - 0.48) : Sec(rtOn, gpuOn, frame), t += 1);
  }
  Check(w.stock && w.switches == 1 && w.bounces == 0 && w.lastChange == 10,
        "trees by limit pinned: vg_cpu scatter (G p10 1.39, p50 1.86): stock at the 10th second, held 20 min");
  // The same scatter 0.3 ms lower (mean 1.557 < 1.75): never.
  State w2;
  t = 0;
  for (int i = 0; i < 1200; ++i) {
    const double gOn = scatter[i % 10] - 0.3, gpuOn = 17.5, rtOn = gpuOn + gOn;
    Step(w2, pin, Sec(rtOn, gpuOn, rtOn + 0.5), t += 1);
  }
  Check(w2.switches == 0, "trees by limit pinned: the scatter 0.3 ms lower (mean below the entry): never stock");
  // GPU-bound (DLSS on, factorial 20261209-0958: GPU at or above the render thread) and the FG 3X ramp (k2trees
  // 20261209-1038: render thread 21.2 ms, DCS's GPU 32.7 ms against the 22.2 ms budget): never stock.
  State g;
  t = 0;
  for (int i = 0; i < 600; ++i) Step(g, pin, Sec(20.5, 20.9, 21.5), t += 1);
  for (int i = 0; i < 600; ++i) Step(g, pin, Sec(21.2, 32.7, 22.2), t += 1);
  Check(!g.stock && g.switches == 0, "trees by limit pinned: GPU-bound (DLSS on) and FG 3X readings: never stock");
  // The scene turns GPU-bound while stock: back on, and held on (G 1.2 < the 1.75 entry).
  State b;
  t = 0;
  for (int i = 0; i < 10; ++i) Step(b, pin, on, t += 1);
  // (stock G -1.6 + shift 1.5 = -0.1 <= 0.125: the trees-on scene is GPU-limited too)
  for (int i = 0; i < 200; ++i) Step(b, pin, b.stock ? Sec(19.0, 20.6, 20.9) : Sec(19.5, 18.3, 19.9), t += 1);
  Check(!b.stock && b.switches == 2, "trees by limit pinned: GPU catches up while stock: back on, held");
  // Exit fix: a stock scene the GPU limits only by the trees' own cost (stock G -0.3 ms: + shift 1.5 = 1.2 > 0.125)
  // stays stock: trees back on would leave the trees-on scene render-bound (the factorial's own-effect bounces).
  State x;
  t = 0;
  for (int i = 0; i < 10; ++i) Step(x, pin, on, t += 1);
  for (int i = 0; i < 300; ++i) Step(x, pin, x.stock ? Sec(19.0, 19.3, 19.6) : on, t += 1);
  Check(x.stock && x.switches == 1, "trees by limit pinned: G -0.3 ms while stock (trees-on scene G 1.2): held stock");
  char line[400];
  treelim::EventLine(line, sizeof(line), kToStock, p, pin);
  Check(strstr(line, "billboard VBs pinned") && strstr(line, "shift 1.50 ms"),
        "trees by limit pinned: the switch line names the pinned set and its shift");
  treelim::EventLine(line, sizeof(line), kToStock, p, unp);
  Check(!strstr(line, "pinned"), "trees by limit pinned: the unpinned switch line does not");
}

// The stall guard inside a cadence at refresh / 2 (run 20261216-1513): the deciding frame is half the real frame there, so
// steady render-thread work of one whole frame must not read as a stall.
void StallLimit() {
  Rule c;
  c.mode = kOn;
  c = treelim::PinnedCosts(c, true, 1.0, 0.5, 0.5);
  // Uncapped at 58 fps on a 90 Hz headset, taken for 120 Hz / 2: judged against 8.33 ms.
  Input f = Sec(17.1, 13.5, 1000.0 / 120);
  f.fps = 58;
  State a;
  double t = 0;
  int ev = 0;
  for (int i = 0; i < 10; ++i) ev |= Step(a, c, f, t += 1);
  Check(ev == kToStock && a.stock && a.lastValid == 10 && !a.undecided,
        "trees by limit: 58 fps taken for 120 Hz / 2, render thread 17.1 ms: judged, stock after 10 s");
  // A real 2X cadence at 90 Hz with the render thread at the whole 22.2 ms frame.
  Input r = Sec(22.3, 18.0, 1000.0 / 90);
  r.fps = 44.8;
  State b;
  t = 0;
  ev = 0;
  for (int i = 0; i < 10; ++i) ev |= Step(b, c, r, t += 1);
  Check(ev == kToStock && b.stock && b.lastValid == 10, "trees by limit: a real 2X cadence with a full render thread: judged, stock");
  // The same 2X cadence limited by the GPU: judged, and the trees stay on.
  Input g = Sec(20.0, 21.5, 1000.0 / 90);
  g.fps = 44.8;
  State d;
  t = 0;
  for (int i = 0; i < 300; ++i) Step(d, c, g, t += 1);
  Check(!d.stock && d.switches == 0 && d.lastValid == 10, "trees by limit: a 2X cadence the GPU limits: judged, trees stay on");
  // Undecided: only stalls say so, with their numbers; a window without readings, a short one and a judged one do not.
  State u;
  t = 0;
  for (int i = 0; i < 9; ++i) Step(u, c, Sec(80.2, 20.8, 22.2), t += 1);
  const bool early = u.undecided;
  Step(u, c, Sec(80.2, 20.8, 22.2), t += 1);
  char line[400];
  treelim::UndecidedLine(line, sizeof(line), u, c);
  Check(!early && u.undecided && u.dropped == 10 && !u.stock && strstr(line, "undecided: 10 of the last 10 s not judged") &&
            strstr(line, "80.2 ms") && strstr(line, "66.6 ms") && strstr(line, "22.2 ms") && strstr(line, "stay on"),
        "trees by limit: ten stall seconds: undecided, the line gives the count, the limit and the render thread");
  for (int i = 0; i < 8; ++i) Step(u, c, kForest, t += 1);
  Check(!u.undecided && u.lastValid == 8, "trees by limit: 8 judged seconds again: no longer undecided");
  State n;
  t = 0;
  for (int i = 0; i < 20; ++i) Step(n, c, Input{}, t += 1);
  Check(!n.undecided, "trees by limit: seconds without a reading are not stalls: nothing to say");
}

void Pure() {
  Rule c;
  c.mode = kOn;
  State s;
  int ev = 0;
  double t = 0;
  for (int i = 0; i < 9; ++i) ev |= Step(s, c, kRamp, t += 1);
  Check(ev == 0 && !s.stock && s.n == 9, "trees by limit: 9 render-bound seconds: no switch yet (window 10 s)");
  Check(Step(s, c, kRamp, t += 1) == kToStock && s.stock && HoldsStock(s, c),
        "trees by limit: the 10th render-bound second with the GPU 5.7 ms below: trees stock");
  ev = 0;
  for (int i = 0; i < 120; ++i) ev |= Step(s, c, kRampStock, t += 1);
  Check(ev == 0 && s.stock, "trees by limit: stock with the render thread still limiting: held (no flapping)");
  // The scene turns GPU-bound: back on once the window's mean G (stock 3.4 ms, forest -7.5 ms) plus the shift (3.0)
  // falls to margin / 2 (dwell long passed): 5 forest seconds in 10 leave G -2.05 (+3.0 = 0.95), 6 leave -3.14 (-0.14).
  for (int i = 0; i < 5; ++i) ev |= Step(s, c, kForest, t += 1);
  Check(ev == 0 && s.stock, "trees by limit: 5 GPU-bound seconds in the window: still stock (trees-on scene not GPU-limited)");
  Check(Step(s, c, kForest, t += 1) == kToOn && !s.stock, "trees by limit: the 6th GPU-bound second: trees back on");
  Check(s.switches == 2 && s.bounces == 0 && s.dwell == c.dwellSec, "trees by limit: two switches, no bounce");

  // The window (r10 vbgate fix): the means of the last 10 s with at least 8 of them judged, not 10 in a row.
  State b;
  t = 0;
  for (int i = 0; i < 9; ++i) Step(b, c, kRamp, t += 1);
  Check(Step(b, c, Input(), t += 1) == kToStock && b.stock && b.lastValid == 9 && b.lastWindow == 10,
        "trees by limit: one second without a reading in the window: 9 of 10 judged, stock at the 10th second");
  State b3;
  t = 0;
  ev = 0;
  for (int i = 0; i < 7; ++i) ev |= Step(b3, c, kRamp, t += 1);
  for (int i = 0; i < 3; ++i) ev |= Step(b3, c, Input(), t += 1);
  for (int i = 0; i < 7; ++i) ev |= Step(b3, c, kRamp, t += 1);  // t 17: the window still holds the 3 unjudged
  Check(ev == 0 && !b3.stock, "trees by limit: 3 unjudged seconds in the window (7 of 10 judged): no decision");
  Check(Step(b3, c, kRamp, t += 1) == kToStock && b3.lastValid == 8,
        "trees by limit: the first unjudged second leaves the window (8 of 10): stock");
  State b1;
  t = 0;
  ev = 0;
  for (int i = 0; i < 9; ++i) ev |= Step(b1, c, kRamp, t += 1);
  // One second with the GPU only 2.4 ms below (no room for the trees' 2 + 1 ms) in a window of 5.7 ms: mean 5.37.
  ev |= Step(b1, c, Sec(29.4, 27.0, 33.3), t += 1);
  Check(ev == kToStock && b1.stock, "trees by limit: one second without room in a window with room: the mean decides, stock");
  State b0;
  t = 0;
  for (int i = 0; i < 60; ++i) Step(b0, c, Sec(29.4, 27.0, 33.3), t += 1);
  Check(!b0.stock && b0.switches == 0, "trees by limit: GPU without room for the stock trees: no switch");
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
  Check(!l.stock && l.switches == 0 && l.lastValid == 0, "trees by limit: seconds under 10 fps (loading) are not judged");
  for (int i = 0; i < 30; ++i) Step(l, c, Sec(80.2, 20.8, 22.2), t += 1);
  Check(!l.stock && l.switches == 0 && l.lastValid == 0,
        "trees by limit: a render thread over three deciding frames (a stall) is not judged");
  // A mission start (Settle): the vg_fg start (render thread 38.6 ms against a 26.5 ms GPU for 2 s, then G -2.4 ms,
  // then the FG ramp's G 2.9-5.4 ms) is not judged for 30 s; the same window later would be.
  State st;
  st.Settle(0);
  t = 0;
  ev = 0;
  for (int i = 0; i < 30; ++i) ev |= Step(st, c, kRamp, t += 1);
  Check(ev == 0 && !st.stock && st.lastValid == 0, "trees by limit: the 30 s after a mission event are not judged");
  for (int i = 0; i < 10; ++i) ev |= Step(st, c, kRamp, t += 1);
  Check(ev == kToStock && st.lastChange == 38 && st.lastValid == 8,
        "trees by limit: judged again from second 31: stock at second 38 (8 of the last 10 judged)");
  // Two stall seconds inside a render-bound window are left out of the means (8 of 10 judged): stock.
  State l2;
  t = 0;
  ev = 0;
  for (int i = 0; i < 8; ++i) ev |= Step(l2, c, kRamp, t += 1);
  for (int i = 0; i < 2; ++i) ev |= Step(l2, c, Sec(80.2, 20.8, 22.2), t += 1);
  Check(ev == kToStock && l2.stock && std::fabs(l2.lastRt - 29.4) < 1e-3,
        "trees by limit: stall seconds in the window are not in the means");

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
  StallLimit();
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
  // The mission's first kSettleSec (30) seconds are not judged: render-bound seconds 132..161 switch nothing.
  for (int i = 0; i < 30; ++i) {
    s.t = 132 + i;
    perfmon::TreesByLimitTick(s);
  }
  Check(!perfmon::g_treesStock.load() && perfmon::g_trees.switches == 0 && perfmon::g_trees.lastValid == 0,
        "trees by limit wiring: 30 s after a mission event: nothing judged");
  for (int i = 0; i < 10; ++i) {
    s.t = 162 + i;
    perfmon::TreesByLimitTick(s);
  }
  Check(perfmon::g_treesStock.load(), "trees by limit wiring: 10 judged seconds after the settle: stock");
  g_cfg.treesByLimit = 2;
  for (int i = 0; i < 12; ++i) {
    s.t = 180 + i;
    perfmon::TreesByLimitTick(s);
  }
  Check(!perfmon::g_treesStock.load() && perfmon::g_trees.stock,
        "trees by limit wiring: observe decides stock, the worker's spread stays on");
  g_cfg.treesByLimit = 1;
  g_cfg.billboardVbSpread = 0;
  for (int i = 0; i < 12; ++i) {
    s.t = 200 + i;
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
  // Mode 3 (the app's key with Packed distant trees): mode 1 while every billboard VB is pinned, off otherwise.
  Check(treelim::EffectiveMode(treelim::kOnPinned, false) == treelim::kOff && treelim::EffectiveMode(treelim::kOnPinned, true) == treelim::kOn &&
            treelim::EffectiveMode(treelim::kOn, false) == treelim::kOn && treelim::EffectiveMode(treelim::kObserve, true) == treelim::kObserve,
        "trees by limit: mode 3 follows the pin's coverage, the other modes do not");
  g_cfg.treesByLimit = treelim::kOnPinned;
  perfmon::g_trees.Reset();
  // A reading that switches even with the unpinned costs (G 9 ms): not under mode 3 without the coverage.
  perfmon::Sec w = q;
  w.gpuPct = w.dcsPct = 10.0 / 19.82 * 100.0;
  for (int i = 0; i < 15; ++i) {
    w.t = 300 + i;
    perfmon::TreesByLimitTick(w);
  }
  Check(!perfmon::g_treesStock.load() && perfmon::g_treesModeWas == treelim::kOff,
        "trees by limit wiring: mode 3 without the pin's coverage: the rule does not run");
  {  // the waiting line: what is missing, and again when the count moves (not every second)
    treelim::Missing m;
    char a[400], b[400], g[400], k[400], z[400], h[400], o[400];
    m.hook = true;
    treelim::WaitingLine(z, sizeof(z), m);
    m.seen = 155, m.unpinned = 3, m.budget = 3;
    treelim::WaitingLine(a, sizeof(a), m);
    m.gap = true, m.unseen = 2;
    treelim::WaitingLine(b, sizeof(b), m);
    m.unpinned = m.budget = 0;
    treelim::WaitingLine(g, sizeof(g), m);
    // The longest line: the largest counts, a gap and the hook out, whole.
    treelim::WaitingLine(h, sizeof(h), treelim::Missing{UINT64_MAX, UINT64_MAX, 10000000000000000000u, UINT64_MAX, true, false});
    treelim::WaitingLine(o, sizeof(o), treelim::Missing{155, 0, 0, 2, true, false});  // a gap only, and the hook out
    treelim::WaitingLine(k, sizeof(k), treelim::Missing{});
    Check(strstr(a, "waiting ([D3D] TreesByLimit=3): 3 of 155 billboard VBs have no fast address (time budget 3, other 0); the rule "
                    "switches nothing") &&
              strstr(b, "others may have been created before the pin's hook or while it was out (2 counted)") && strstr(g, "(2 counted)") &&
              strstr(k, "the pin is not in") && strstr(z, "no billboard VB was created yet") && strstr(b, "own keys") &&
              !strstr(a, "out now") && !strstr(g, "out now") && strstr(h, "the pin is out now") && strstr(h, "own keys") &&
              strstr(o, "(2 counted), and the pin is out now; the rule"),
          "trees by limit: the waiting line says how many VBs are missing, why, and that nothing is switched");
    perfmon::g_treesMissing = treelim::Missing{155, 1, 1, 0, false, true};
    w.t = 316;
    perfmon::TreesByLimitTick(w);
    const uint64_t one = perfmon::g_treesMissingLogged.unpinned;
    perfmon::g_treesMissing.unpinned = 3;
    w.t = 317;
    perfmon::TreesByLimitTick(w);
    const uint64_t three = perfmon::g_treesMissingLogged.unpinned;
    perfmon::g_treesMissing.seen = 200;  // another VB pinned: no new line
    w.t = 318;
    perfmon::TreesByLimitTick(w);
    Check(one == 1 && three == 3 && perfmon::g_treesMissingLogged.seen == 155 && !perfmon::g_treesStock.load(),
          "trees by limit wiring: the waiting line is written again when another VB is missing");
    perfmon::g_treesMissing.hook = false;  // only the hook: another reason in the line
    w.t = 319;
    perfmon::TreesByLimitTick(w);
    const bool hookLine = !perfmon::g_treesMissingLogged.hook;
    // Begins to wait with nothing missing to name (the pin is off): the line is written all the same, once.
    perfmon::g_treesMissing = perfmon::g_treesMissingLogged = treelim::Missing{};
    perfmon::g_treesWaiting = false;
    w.t = 320;
    perfmon::TreesByLimitTick(w);
    Check(hookLine && perfmon::g_treesWaiting,
          "trees by limit wiring: the waiting line is written when only the hook went, and when there is no count to give");
  }
  perfmon::g_treesPinned = true;
  for (int i = 0; i < 12; ++i) {
    w.t = 320 + i;
    perfmon::TreesByLimitTick(w);
  }
  Check(perfmon::g_treesStock.load() && perfmon::g_treesModeWas == treelim::kOn, "trees by limit wiring: mode 3 with it: stock");
  {  // the undecided line: written once, again only after a minute, the key switched off and on between them included
    const perfgov::CadenceRegime cad = perfmon::g_cadence;
    perfmon::g_cadence.Clear();
    perfmon::g_cadence.active = perfmon::g_cadence.inSec = true;
    perfmon::g_cadence.hz = 120, perfmon::g_cadence.slow = 2;
    perfmon::Sec x;
    x.fps = 20;  // 50 ms: 6 deciding frames of 8.33 ms
    x.renderPct = 97, x.gpuPct = x.dcsPct = 70;
    double first = 0;
    int lines = 0;
    double was = perfmon::g_treesUndecidedLineT = -1e9;
    for (int i = 0; i < 85; ++i) {
      g_cfg.treesByLimit = i == 30 ? treelim::kOff : treelim::kOnPinned;
      x.t = 400 + i;
      perfmon::TreesByLimitTick(x);
      if (perfmon::g_treesUndecidedLineT == was) continue;
      was = perfmon::g_treesUndecidedLineT;
      if (!lines++) first = was;
    }
    Check(lines == 2 && first > 400 && was - first == 60, "trees by limit wiring: undecided: one line, the next a minute later");
    perfmon::g_cadence = cad;
    perfmon::g_treesUndecidedLineT = -1e9;
    g_cfg.treesByLimit = treelim::kOnPinned;
    perfmon::g_trees.Reset();
    for (int i = 0; i < 12; ++i) {
      w.t = 500 + i;
      perfmon::TreesByLimitTick(w);
    }
    Check(perfmon::g_treesStock.load() && perfmon::g_treesUndecidedLineT == -1e9, "trees by limit wiring: judged seconds write no undecided line");
  }
  perfmon::g_treesPinned = false;
  w.t = 520;
  perfmon::TreesByLimitTick(w);
  Check(!perfmon::g_treesStock.load() && !perfmon::g_trees.stock, "trees by limit wiring: mode 3, coverage lost while stock: back on at once");
  g_cfg.treesByLimit = treelim::kOn;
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
        "trees by limit keys: pinned costs default 1.0 / 0.5 ms, pinned margin 0.5 ms (flown GO 2026-12-14)");
}

void Run() {
  Pure();
  Wiring();
}

}  // namespace treestest
