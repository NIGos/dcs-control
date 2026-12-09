// Left + right periphery in one pass, stream S8 (src/lrp_guard.h): fallbacks, kill switch, self-test.
//   - the frame verdict: 10 s of steady frames before the self-test (the first NVAPI object), each off reason on its
//     own frame, the resume hold, a resize asks for the 10 s again (and new targets), latches stay for the session
//     (also from another thread, mid-frame);
//   - the stereo block: only on the immediate context, never nested, a clone outside it latches the lever off;
//   - the counters and the status / window lines;
//   - the F10 fixture: R73's live shape (16-24 G-buffer sorts per flight frame after 1-3 heap resets; F10: no sort,
//     ~4.5 resets per frame, with and without a culled world frame): not one paired frame in the map;
//   - the toggle storm (R82's pattern, seed 8221): 300,000 frames of seeded flips and bursts of every input against
//     an independent model of the rule, both ways (never on when it must be off, never stuck off), bounded log lines,
//     every draw counted once, the self-test run once; then latches mid-storm;
//   - the self-test on WARP (the paired pass as two stock draws: the plumbing, the byte compare, the restore of every
//     binding it touches, an injected byte and a wrong right eye caught, a bound OM UAV = not now);
//   - QV_LRP_HW=1 (quiet lock, NVIDIA, no DCS): the self-test under single-pass stereo on the real GPU, and the same
//     two injected faults caught there.
#pragma once

#include "../src/lrp_guard.h"

#include <random>
#include <thread>

#pragma comment(lib, "dxgi.lib")

namespace lrpgtest {

using namespace lrpguard;

std::vector<std::string> g_lines;
void CaptureLine(const char* s) { g_lines.push_back(s); }

FrameIn Good(uint64_t ms, uint32_t w = 1000, uint32_t h = 800) {
  FrameIn f;
  f.nowMs = ms;
  f.keyOn = true;
  f.quadFrame = true;
  f.sortFresh = true;
  f.views = 4;
  f.lw = f.rw = w;
  f.lh = f.rh = h;
  return f;
}

// Runs good frames every 11 ms from `t` until the self-test is due; returns the time.
uint64_t ToDue(Guard& g, uint64_t t, int* steadyFrames = nullptr) {
  int n = 0;
  while (!g.SelfTestDue() && n < 5000) {
    g.BeginFrame(Good(t));
    t += 11;
    ++n;
  }
  if (steadyFrames) *steadyFrames = n;
  return t;
}

// ---------------------------------------------------------------------------
void Verdict() {
  printf("-- lr periphery guard: the frame verdict --\n");
  Guard g;
  g_lines.clear();
  g.SetLog(&CaptureLine);
  uint64_t t = 1000;
  // 10 s of steady frames before the self-test; an off frame on the way restarts them.
  bool early = false;
  for (int i = 0; i < 400; ++i, t += 11) early |= g.BeginFrame(Good(t)) || g.SelfTestDue() || g.OffReason() != kOffSteady;
  FrameIn f10 = Good(t);
  f10.quadFrame = false;
  g.BeginFrame(f10);
  const bool f10Off = g.OffReason() == kOffF10;
  t += 11;
  const uint64_t restart = t;
  t = ToDue(g, t);
  const uint64_t waited = t - 11 - restart;
  Check(!early && f10Off && waited >= kSteadyMs && waited < kSteadyMs + 12 && g.OffReason() == kOffSelfTest,
        "lr periphery guard: the self-test (the first NVAPI object) is due only after 10 s of steady frames in a row "
        "(an F10 frame restarts them)");
  // The self-test: off while it runs, on after the pass.
  g.SelfTestStarted();
  g.BeginFrame(Good(t)), t += 11;
  const bool running = !g.Engaged() && g.OffReason() == kOffSelfTest && !g.SelfTestDue();
  g.SelfTestDone(true, "test");
  const bool on = g.BeginFrame(Good(t)) && g.Engaged();
  t += 11;
  Check(running && on, "lr periphery guard: off while the self-test runs, on at the first frame after its PASS");

  // Every reason on its own frame, then the resume hold.
  struct Case {
    const char* name;
    int want;
    void (*mod)(FrameIn&);
  };
  const Case cases[] = {
      {"key 0", kOffKey, [](FrameIn& f) { f.keyOn = false; }},
      {"kill switch", kOffKill, [](FrameIn& f) { f.engineOff = true; }},
      {"PerceptionOnly", kOffPerception, [](FrameIn& f) { f.perceptionOnly = true; }},
      {"no culled world frame", kOffF10, [](FrameIn& f) { f.quadFrame = false; }},
      {"no G-buffer sort since the heap reset", kOffF10, [](FrameIn& f) { f.sortFresh = false; }},
      {"3 views", kOffViews, [](FrameIn& f) { f.views = 3; }},
      {"6 views", kOffViews, [](FrameIn& f) { f.views = 6; }},
      {"unequal sizes", kOffSize, [](FrameIn& f) { f.rw += 2; }},
  };
  int bad = 0;
  for (const Case& c : cases) {
    FrameIn f = Good(t);
    c.mod(f);
    const bool offNow = !g.BeginFrame(f) && g.OffReason() == c.want;
    t += 11;
    bool hold = true;
    for (uint32_t k = 1; k < kResumeFrames; ++k, t += 11) hold &= !g.BeginFrame(Good(t)) && g.OffReason() == kOffResume;
    const bool back = g.BeginFrame(Good(t));
    t += 11;
    if (c.want == kOffSize) {  // an unequal size asks for the 10 s again
      const bool steady = !back && g.OffReason() == kOffSteady;
      uint64_t t1 = t;
      while (!g.BeginFrame(Good(t)) && t - t1 < 20000) t += 11;
      t += 11;
      if (!(offNow && steady && t - t1 >= kSteadyMs - 100)) ++bad, printf("     %s: off %d steady %d waited %llu\n", c.name, offNow, steady, static_cast<unsigned long long>(t - t1));
      continue;
    }
    if (!(offNow && hold && back)) ++bad, printf("     %s: off %d (reason %s) hold %d back %d\n", c.name, offNow, OffName(g.OffReason()), hold, back);
  }
  Check(bad == 0, "lr periphery guard: key 0, kill switch, PerceptionOnly, F10 (either signal), view count 3 / 6, "
                  "unequal sizes: each off on its own frame with its reason, back after the resume hold");
  // A frame gap (a load) is off for that frame only (the self-test passed: no 10 s again).
  g.BeginFrame(Good(t + 400));
  const bool gapOff = g.OffReason() == kOffGap;
  t += 411;
  for (uint32_t k = 0; k < kResumeFrames; ++k, t += 11) g.BeginFrame(Good(t));
  Check(gapOff && g.Engaged(), "lr periphery guard: a frame gap over 250 ms is one off frame, then the resume hold");
  // A resize: new targets, 10 s of steady frames again; a resize hidden behind the F10 map too.
  const uint32_t gen0 = g.TargetsGen();
  g.BeginFrame(Good(t, 1200, 960)), t += 11;
  const bool sizeOff = g.OffReason() == kOffSize && g.TargetsGen() == gen0 + 1;
  uint64_t t1 = t;
  while (!g.BeginFrame(Good(t, 1200, 960)) && t - t1 < 20000) t += 11;
  const uint64_t resteady = t - t1;
  t += 11;
  FrameIn hidden = Good(t, 1000, 800);
  hidden.quadFrame = false;
  g.BeginFrame(hidden), t += 11;
  const bool hiddenOff = g.OffReason() == kOffF10 && g.TargetsGen() == gen0 + 2;
  const bool notBack = !g.BeginFrame(Good(t, 1000, 800)) && g.OffReason() == kOffSteady;
  t += 11;
  Check(sizeOff && resteady >= kSteadyMs - 11 && resteady < kSteadyMs + 12 && hiddenOff && notBack,
        "lr periphery guard: a resize = new target set and 10 s of steady frames again (also when it happens in the "
        "F10 map)");
  t = ToDue(g, t);  // not due: the self-test ran
  const bool once = g.SelfTestStateNow() == kStPass && g.Engaged();
  Check(once, "lr periphery guard: the self-test runs once per session");

  // A latch from another thread ends the frame at once and stays for the session.
  const bool before = g.Engaged();
  std::thread th([&g] { g.Latch("test fault"); });
  th.join();
  const bool now = g.Engaged();
  bool never = true;
  for (int i = 0; i < 200; ++i, t += 11) {
    FrameIn f = Good(t);
    f.keyOn = (i % 7) != 0;
    f.engineOff = (i % 13) == 0;
    never &= !g.BeginFrame(f) && g.OffReason() == kOffLatched;
  }
  g.Latch("second fault");
  Check(before && !now && never && strcmp(g.LatchWhy(), "test fault") == 0 && (g.StatusBits() & 4u),
        "lr periphery guard: a latch from another thread ends the frame's pairing at once, holds through key and "
        "kill-switch flips, keeps its first reason");
  // A failed self-test latches; no single-pass stereo latches.
  Guard f;
  uint64_t tf = ToDue(f, 1000);
  f.SelfTestStarted();
  f.SelfTestDone(false, "1 byte differs");
  for (int i = 0; i < 2000; ++i, tf += 11) f.BeginFrame(Good(tf));
  Guard u;
  ToDue(u, 1000);
  u.SetUnsupported("not an NVIDIA adapter");
  u.BeginFrame(Good(20000));
  Check(f.Latched() && !f.Engaged() && f.OffReason() == kOffLatched && f.SelfTestStateNow() == kStFail &&
            u.OffReason() == kOffNoSps && (u.StatusBits() & 32u) && !u.SelfTestDue(),
        "lr periphery guard: a failed self-test and missing single-pass stereo turn the lever off for the session");
  bool logged = false;
  for (const std::string& s : g_lines) logged |= s.find("OFF for this session (test fault)") != std::string::npos;
  Check(logged && g.WindowLogged() <= kMaxLogPerWindow && g.WindowSuppressed() > 0,
        "lr periphery guard: the latch is always logged; transition lines bounded per window (the rest counted)");
}

// ---------------------------------------------------------------------------
void Stereo() {
  printf("-- lr periphery guard: the stereo block --\n");
  Guard g;
  uint64_t t = ToDue(g, 1000);
  g.SelfTestStarted();
  g.SelfTestDone(true, "");
  g.BeginFrame(Good(t));
  int imm = 0, def = 0;
  g.SetImmediate(&imm);
  const bool other = !g.BeginStereo(&def);
  const bool in = g.BeginStereo(&imm);
  const bool nested = !g.BeginStereo(&imm);
  const bool clone = g.CloneDrawOk(&imm);
  const bool cloneOther = !g.CloneDrawOk(&def);  // a deferred context inside the block: stock, and a latch
  g.EndStereo(&imm);
  Check(other && in && nested && clone && cloneOther && g.Latched(),
        "lr periphery guard: the stereo block only on the immediate context, never nested; a clone draw on another "
        "context latches the lever off");
  Guard h;
  t = ToDue(h, 1000);
  h.SelfTestStarted();
  h.SelfTestDone(true, "");
  h.BeginFrame(Good(t));
  h.SetImmediate(&imm);
  const bool outside = !h.CloneDrawOk(&imm);
  Check(outside && h.Latched() && strstr(h.LatchWhy(), "outside a stereo block") != nullptr && !h.BeginStereo(&imm),
        "lr periphery guard: a clone draw asked for with stereo off is refused (draw stock) and latches the lever off");
  Guard k;
  t = ToDue(k, 1000);
  k.SelfTestStarted();
  k.SelfTestDone(true, "");
  k.BeginFrame(Good(t));
  k.SetImmediate(&imm);
  const bool ok = k.BeginStereo(&imm);
  std::thread th([&k] { k.Latch("fault on the worker"); });
  th.join();
  const bool refused = !k.CloneDrawOk(&imm);
  k.EndStereo(&imm);
  Check(ok && refused && strcmp(k.LatchWhy(), "fault on the worker") == 0 && !k.InStereo(),
        "lr periphery guard: a latch inside the stereo block refuses the next clone (stock) and keeps its own reason");
  FrameIn off = Good(t + 11);
  off.engineOff = true;
  Guard m;
  m.SetImmediate(&imm);
  m.BeginFrame(off);
  Check(!m.BeginStereo(&imm), "lr periphery guard: no stereo block while the lever is off");
}

// ---------------------------------------------------------------------------
void Lines() {
  printf("-- lr periphery guard: counters, status and window lines --\n");
  Guard g;
  uint64_t t = ToDue(g, 1000);
  g.SelfTestStarted();
  g.SelfTestDone(true, "");
  g.BeginFrame(Good(t)), t += 11;
  g.WindowLine(nullptr, 0, true);
  g.NotePaired(812);
  g.NoteStock(kSkShader, 90);
  g.NoteStock(kSkPass, 50);
  g.BeginFrame(Good(t)), t += 11;
  char b[512];
  g.StatusLine(b, sizeof(b));
  const bool s1 = strcmp(b, "lrp on | paired 812, stock 140 (shader 90, pass 50)") == 0;
  if (!s1) printf("     status: %s\n", b);
  g.NoteStock(kSkGuard, 950);
  FrameIn f = Good(t);
  f.quadFrame = false;
  g.BeginFrame(f), t += 11;
  g.StatusLine(b, sizeof(b));
  const bool s2 = strcmp(b, "lrp off (F10 map / menu / loading) | paired 0, stock 950 (guard 950)") == 0;
  if (!s2) printf("     status: %s\n", b);
  g.WindowLine(b, sizeof(b), true);
  const bool w = strstr(b, "on 1 of 2 frames (off: f10 1)") && strstr(b, "per frame paired 406.0") &&
                 strstr(b, "shader 45.0") && strstr(b, "pass 25.0") && strstr(b, "guard 475.0") && strstr(b, "self-test PASS");
  if (!w) printf("     window: %s\n", b);
  g.WindowLine(b, sizeof(b), false);
  const bool reset = strstr(b, "on 0 of 0 frames") != nullptr;
  char tiny[16];
  g.StatusLine(tiny, sizeof(tiny));
  Check(s1 && s2 && w && reset && strlen(tiny) < sizeof(tiny),
        "lr periphery guard: per-frame refusal counters in the status line, per-frame averages and off reasons in the "
        "window line (reset after it), a short buffer truncated");
}

// ---------------------------------------------------------------------------
// R73's live shape: sorts set the graph sort generation to the current heap generation; the heap resets bump it.
struct F10World {
  uint64_t heapGen = 1, sortGen = 0;
  void FlightFrame(std::mt19937& rng) {
    heapGen += 1 + rng() % 3;
    const int sorts = 16 + static_cast<int>(rng() % 9);
    for (int s = 0; s < sorts; ++s) sortGen = heapGen;
  }
  void MapFrame(std::mt19937& rng) { heapGen += 4 + rng() % 2; }
  bool Fresh() const { return gbrec::EntryVectorFreshAt(true, sortGen, heapGen); }
};

void F10Fixture() {
  printf("-- lr periphery guard: the F10 fixture (R61 / R73 live shape) --\n");
  Guard g;
  F10World w;
  std::mt19937 rng(73);
  uint64_t t = 1000;
  int flightBad = 0, mapOn = 0, mapFrames = 0, backLate = 0;
  auto flight = [&](int frames) {
    int since = 0;
    for (int i = 0; i < frames; ++i, t += 11) {
      w.FlightFrame(rng);
      FrameIn f = Good(t);
      f.sortFresh = w.Fresh();
      if (!f.sortFresh) ++flightBad;
      g.BeginFrame(f);
      ++since;
      if (g.SelfTestStateNow() == kStPass && since > static_cast<int>(kResumeFrames) && !g.Engaged()) ++backLate;
      if (g.SelfTestDue()) g.SelfTestStarted(), g.SelfTestDone(true, "");
    }
  };
  auto map = [&](int frames, bool quadStill) {
    for (int i = 0; i < frames; ++i, t += 11) {
      w.MapFrame(rng);
      FrameIn f = Good(t);
      f.sortFresh = w.Fresh();
      f.quadFrame = quadStill;
      ++mapFrames;
      if (g.BeginFrame(f) || g.Engaged() || g.OffReason() != kOffF10) ++mapOn;
    }
  };
  flight(1500);  // 16.5 s: steady, self-test, on
  const bool onBefore = g.Engaged();
  map(270, false);  // 3 s of map, no culled world frame
  flight(180);
  map(90, true);  // the map while a world frame still counts: the sort gate alone (R73)
  flight(90);
  map(1, true);  // one map frame
  flight(30);
  Check(onBefore && flightBad == 0 && mapOn == 0 && mapFrames == 361 && backLate == 0 && g.Engaged() &&
            g.WindowOff(kOffF10) == 361,
        "lr periphery guard: F10 fixture: every map frame off by the F10 reason (with or without a culled world "
        "frame: the graph-wide sort gate), every flight frame after the resume hold on");
  if (mapOn || backLate) printf("     map frames on %d, flight frames late %d\n", mapOn, backLate);
}

// ---------------------------------------------------------------------------
// The toggle storm against an independent model of the rule.
struct Model {
  bool known = false, steadyOn = false, passed = false;
  uint32_t w = 0, h = 0, streak = 0;
  uint64_t since = 0, last = 0;
  bool Step(const FrameIn& f) {
    const bool gap = last && (f.nowMs < last || f.nowMs - last > kGapMs);
    last = f.nowMs;
    const bool eq = f.lw && f.lh && f.lw == f.rw && f.lh == f.rh;
    const bool resized = eq && known && (f.lw != w || f.lh != h);
    if (eq) known = true, w = f.lw, h = f.lh;
    const bool good = f.keyOn && !f.engineOff && !f.perceptionOnly && f.quadFrame && f.sortFresh && f.views == 4 && eq &&
                      !resized && !gap;
    if (!good) {
      streak = 0;
      if (!passed || resized || !eq) steadyOn = false;
      return false;
    }
    ++streak;
    if (!steadyOn) steadyOn = true, since = f.nowMs;
    return passed && f.nowMs - since >= kSteadyMs && streak >= kResumeFrames;
  }
  bool SteadyNow(uint64_t now) const { return steadyOn && now - since >= kSteadyMs; }
};

size_t g_stormLines = 0;
void CountLine(const char*) { ++g_stormLines; }

void Storm() {
  printf("-- lr periphery guard: toggle storm (R82 pattern, seed 8221) --\n");
  Guard g;
  g.SetLog(&CountLine);
  Model m;
  std::mt19937_64 rng(8221);
  auto p = [&](double x) { return std::uniform_real_distribution<double>(0, 1)(rng) < x; };
  auto range = [&](int a, int b) { return a + static_cast<int>(rng() % static_cast<uint64_t>(b - a + 1)); };
  const uint32_t sizes[3][2] = {{1000, 800}, {1200, 960}, {880, 704}};
  FrameIn in = Good(1000);
  int f10Left = 0, viewsLeft = 0, burstLeft = 0, testLeft = -1, imm = 0;
  int sizeIx = 0;
  uint64_t t = 1000, frames = 0, flips = 0, onFrames = 0, wrongOn = 0, stuckOff = 0, tests = 0, logOver = 0, windows = 0;
  uint64_t notedDraws = 0, countedDraws = 0, notedPaired = 0, countedPaired = 0, stereoBad = 0;
  constexpr uint64_t kFrames = 300000;
  constexpr uint32_t kDraws = 1000;
  g.SetImmediate(&imm);
  for (uint64_t i = 0; i < kFrames; ++i) {
    t += p(0.0005) ? range(300, 3000) : range(9, 14);  // a load or hitch now and then
    in.nowMs = t;
    if (burstLeft == 0 && p(0.00005)) burstLeft = 300;  // a burst: flag writes faster than one a second
    const double flipP = burstLeft ? 0.2 : 0.002;
    if (burstLeft) --burstLeft;
    if (p(in.keyOn ? flipP : 5 * flipP)) in.keyOn = !in.keyOn, ++flips;  // off stretches 5x shorter than on ones
    if (p(in.engineOff ? 5 * flipP : flipP)) in.engineOff = !in.engineOff, ++flips;
    if (p(0.00002)) in.perceptionOnly = !in.perceptionOnly, ++flips;
    if (!f10Left && p(0.001)) f10Left = range(1, 600);
    if (!viewsLeft && p(0.0005)) viewsLeft = range(1, 20);
    if (f10Left) {
      --f10Left;
      in.quadFrame = p(0.5);
      in.sortFresh = !in.quadFrame ? p(0.5) : false;
    } else {
      in.quadFrame = in.sortFresh = true;
    }
    in.views = viewsLeft ? (--viewsLeft, p(0.5) ? 3 : 2) : 4;
    if (p(0.0002)) sizeIx = range(0, 2), ++flips;
    in.lw = sizes[sizeIx][0], in.lh = sizes[sizeIx][1];
    in.rw = in.lw, in.rh = in.lh;
    if (p(0.0003)) in.rw += 2;  // a frame with unequal sizes
    const bool want = m.Step(in);
    // Counted draws of the previous frame are summed by this BeginFrame.
    const bool on = g.BeginFrame(in);
    countedDraws += g.LastPaired();
    countedPaired += g.LastPaired();
    for (int k = 0; k < kSkCount; ++k) countedDraws += g.LastStock(k);
    ++frames;
    if (on) ++onFrames;
    if (on && !want) ++wrongOn;
    if (!on && want) ++stuckOff;
    // The wiring: the self-test when due (5-30 frames to the answer), the frame's draws counted once each.
    if (testLeft < 0 && g.SelfTestDue()) g.SelfTestStarted(), testLeft = range(5, 30), ++tests;
    if (testLeft > 0 && --testLeft == 0) g.SelfTestDone(true, "storm"), m.passed = true, testLeft = -2;
    if (g.Engaged()) {
      if (!g.BeginStereo(&imm)) ++stereoBad;
      for (uint32_t d = 0; d < kDraws; ++d) {
        if (d % 10 < 7 && g.CloneDrawOk(&imm)) g.NotePaired(), ++notedPaired;
        else g.NoteStock(kSkShader);
      }
      g.EndStereo(&imm);
    } else {
      g.NoteStock(kSkGuard, kDraws);
    }
    notedDraws += kDraws;
    if (i % 600 == 599) {  // the 10-s line
      ++windows;
      if (g.WindowLogged() > kMaxLogPerWindow) ++logOver;
      char b[512];
      g.WindowLine(b, sizeof(b), true);
    }
  }
  g.BeginFrame(Good(t + 11));  // sums the last frame's draws
  countedDraws += g.LastPaired();
  countedPaired += g.LastPaired();
  for (int k = 0; k < kSkCount; ++k) countedDraws += g.LastStock(k);
  printf("     %llu frames, %llu flips, on %llu frames (%.1f %%), %llu windows, %zu log lines, self-test %llu\n",
         static_cast<unsigned long long>(frames), static_cast<unsigned long long>(flips),
         static_cast<unsigned long long>(onFrames), 100.0 * static_cast<double>(onFrames) / static_cast<double>(frames),
         static_cast<unsigned long long>(windows), g_stormLines, static_cast<unsigned long long>(tests));
  Check(wrongOn == 0 && stuckOff == 0 && onFrames > frames / 10 && flips > 1000,
        "lr periphery guard: toggle storm (300,000 frames, key / kill switch / PerceptionOnly / F10 / views / resize / "
        "gaps, bursts): on exactly when the independent model says so (never on when off is due, never stuck off)");
  Check(tests == 1 && !g.Latched() && stereoBad == 0 && logOver == 0 && countedDraws == notedDraws &&
            countedPaired == notedPaired && notedPaired > 0,
        "lr periphery guard: toggle storm: the self-test once, no latch, every stereo block granted while on, at most "
        "12 log lines per 10-s window, every draw counted once (paired and stock)");

  // Latches mid-storm: from the frame of the latch, never on again.
  Guard h;
  h.SetImmediate(&imm);
  uint64_t th = ToDue(h, 1000);
  h.SelfTestStarted();
  h.SelfTestDone(true, "");
  uint64_t onAfter = 0, onBeforeLatch = 0;
  for (int i = 0; i < 50000; ++i, th += 11) {
    FrameIn f = Good(th);
    f.keyOn = !p(0.05);
    f.engineOff = p(0.05);
    if (h.BeginFrame(f) && h.Engaged()) (i <= 20000 ? onBeforeLatch : onAfter) += 1;
    if (i == 20000) {
      std::thread x([&h] { h.Latch("mid-storm fault"); });
      x.join();
    }
  }
  Check(onBeforeLatch > 1000 && onAfter == 0 && h.OffReason() == kOffLatched,
        "lr periphery guard: toggle storm with a latch from another thread: never on again after it");
}

// ---------------------------------------------------------------------------
// The self-test's device part.
struct DeviceRig {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  std::vector<IUnknown*> keep;
  ~DeviceRig() {
    for (IUnknown* u : keep) u->Release();
    if (ctx) ctx->ClearState(), ctx->Flush(), ctx->Release();
    if (dev) dev->Release();
  }
  template <class T>
  T* K(T* p) {
    if (p) keep.push_back(p);
    return p;
  }
};

// DCS-like bindings on the context: targets, viewports, shaders, constant buffers with ranges, states.
bool SetDcsLikeState(DeviceRig& r, pD3DCompile compile) {
  ID3D11Device* d = r.dev;
  ID3D11DeviceContext* c = r.ctx;
  D3D11_TEXTURE2D_DESC td = {320, 200, 1, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
  ID3D11Texture2D *rt = nullptr, *ds = nullptr;
  d->CreateTexture2D(&td, nullptr, &rt);
  td.Format = DXGI_FORMAT_R32G8X24_TYPELESS, td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
  d->CreateTexture2D(&td, nullptr, &ds);
  if (!r.K(rt) || !r.K(ds)) return false;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
  d->CreateRenderTargetView(rt, nullptr, &rtv);
  D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
  dv.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
  d->CreateDepthStencilView(ds, &dv, &dsv);
  if (!r.K(rtv) || !r.K(dsv)) return false;
  ID3D11RenderTargetView* rtvs[2] = {nullptr, rtv};  // slot 1 only
  c->OMSetRenderTargets(2, rtvs, dsv);
  const char src[] = "cbuffer A : register(b3) { float4 a; }; float4 vs(float4 p : POSITION) : SV_Position { return p * a; }"
                     "float4 ps(float4 p : SV_Position) : SV_Target1 { return a; }"
                     "struct G { float4 p : SV_Position; }; [maxvertexcount(1)] void gs(point G i[1], inout PointStream<G> s) { s.Append(i[0]); }";
  ID3DBlob *vsb = nullptr, *psb = nullptr, *gsb = nullptr;
  compile(src, sizeof(src) - 1, "dcs", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vsb, nullptr);
  compile(src, sizeof(src) - 1, "dcs", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &psb, nullptr);
  compile(src, sizeof(src) - 1, "dcs", nullptr, nullptr, "gs", "gs_5_0", 0, 0, &gsb, nullptr);
  if (!vsb || !psb || !gsb) return false;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  d->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
  d->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
  d->CreateGeometryShader(gsb->GetBufferPointer(), gsb->GetBufferSize(), nullptr, &gs);
  const D3D11_INPUT_ELEMENT_DESC il[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  ID3D11InputLayout* lay = nullptr;
  d->CreateInputLayout(il, 1, vsb->GetBufferPointer(), vsb->GetBufferSize(), &lay);
  vsb->Release(), psb->Release(), gsb->Release();
  if (!r.K(vs) || !r.K(ps) || !r.K(gs) || !r.K(lay)) return false;
  c->VSSetShader(vs, nullptr, 0), c->PSSetShader(ps, nullptr, 0), c->GSSetShader(gs, nullptr, 0);
  c->IASetInputLayout(lay);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
  D3D11_BUFFER_DESC bd = {4096, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
  ID3D11Buffer *cb = nullptr, *cb2 = nullptr, *vb = nullptr, *ib = nullptr;
  d->CreateBuffer(&bd, nullptr, &cb);
  d->CreateBuffer(&bd, nullptr, &cb2);
  bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
  d->CreateBuffer(&bd, nullptr, &vb);
  bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
  d->CreateBuffer(&bd, nullptr, &ib);
  if (!r.K(cb) || !r.K(cb2) || !r.K(vb) || !r.K(ib)) return false;
  ID3D11DeviceContext1* c1 = nullptr;
  c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1));
  if (c1) {
    const UINT first[2] = {16, 0}, num[2] = {16, 32};
    ID3D11Buffer* both[2] = {cb, cb2};
    c1->VSSetConstantBuffers1(3, 2, both, first, num);  // b3 with a range, b4 whole
    c1->PSSetConstantBuffers1(11, 2, both, first, num);
    c1->Release();
  } else {
    c->VSSetConstantBuffers(3, 1, &cb);
  }
  c->PSSetConstantBuffers(0, 1, &cb2);
  const UINT stride = 16, off = 32;
  c->IASetVertexBuffers(0, 1, &vb, &stride, &off);
  c->IASetIndexBuffer(ib, DXGI_FORMAT_R32_UINT, 64);
  D3D11_DEPTH_STENCIL_DESC dsd = {};
  dsd.DepthEnable = TRUE, dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO, dsd.DepthFunc = D3D11_COMPARISON_GREATER;
  ID3D11DepthStencilState* dss = nullptr;
  d->CreateDepthStencilState(&dsd, &dss);
  D3D11_BLEND_DESC bld = {};
  bld.RenderTarget[0].BlendEnable = TRUE;
  bld.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE, bld.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
  bld.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD, bld.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
  bld.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO, bld.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
  bld.RenderTarget[0].RenderTargetWriteMask = 0xf;
  ID3D11BlendState* bs = nullptr;
  d->CreateBlendState(&bld, &bs);
  D3D11_RASTERIZER_DESC rd = {};
  rd.FillMode = D3D11_FILL_WIREFRAME, rd.CullMode = D3D11_CULL_FRONT;
  ID3D11RasterizerState* rs = nullptr;
  d->CreateRasterizerState(&rd, &rs);
  D3D11_QUERY_DESC pq = {D3D11_QUERY_OCCLUSION_PREDICATE, 0};
  ID3D11Predicate* pred = nullptr;
  d->CreatePredicate(&pq, &pred);
  if (!r.K(dss) || !r.K(bs) || !r.K(rs) || !r.K(pred)) return false;
  c->OMSetDepthStencilState(dss, 7);
  const float bf[4] = {0.1f, 0.2f, 0.3f, 0.4f};
  c->OMSetBlendState(bs, bf, 0x00ff00ff);
  c->RSSetState(rs);
  const D3D11_VIEWPORT vp[4] = {{0, 0, 100, 50, 0, 1}, {5, 6, 70, 40, 0.1f, 0.9f}, {1, 2, 3, 4, 0, 1}, {0, 0, 320, 200, 0, 1}};
  c->RSSetViewports(4, vp);
  const D3D11_RECT sc[2] = {{1, 2, 300, 190}, {0, 0, 10, 10}};
  c->RSSetScissorRects(2, sc);
  c->SetPredication(pred, TRUE);
  return true;
}

// Every binding StSaved covers, compared field by field.
bool SameState(const StSaved& a, const StSaved& b) {
  bool same = a.il == b.il && a.topo == b.topo && a.vb == b.vb && a.vbStride == b.vbStride && a.vbOffset == b.vbOffset &&
              a.ib == b.ib && a.ibFmt == b.ibFmt && a.ibOffset == b.ibOffset && a.vs == b.vs && a.ps == b.ps && a.gs == b.gs &&
              a.hs == b.hs && a.dsh == b.dsh && a.dsv == b.dsv && a.dss == b.dss && a.sref == b.sref && a.bs == b.bs &&
              memcmp(a.bf, b.bf, sizeof(a.bf)) == 0 && a.mask == b.mask && a.rs == b.rs && a.nvp == b.nvp &&
              memcmp(a.vp, b.vp, sizeof(D3D11_VIEWPORT) * a.nvp) == 0 && a.nsc == b.nsc &&
              memcmp(a.sc, b.sc, sizeof(D3D11_RECT) * a.nsc) == 0 && a.pred == b.pred && a.predValue == b.predValue;
  for (UINT i = 0; i < StSaved::kCb; ++i)
    same = same && a.vsCb[i] == b.vsCb[i] && a.psCb[i] == b.psCb[i] && a.vsFirst[i] == b.vsFirst[i] &&
           a.vsNum[i] == b.vsNum[i] && a.psFirst[i] == b.psFirst[i] && a.psNum[i] == b.psNum[i];
  for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) same = same && a.rtv[i] == b.rtv[i];
  return same;
}

// One self-test end to end on a device: 1 issued and answered (res), 0 not issued (why), -1 failed (why).
int RunSelfTest(ID3D11Device* dev, ID3D11DeviceContext* ctx, const nvsps::Api* api, pD3DCompile compile,
                const SelfTestOpts& o, SelfTestResult& res, char* why, size_t whyLen) {
  SelfTest st;
  if (!st.Prepare(compile, why, whyLen)) return -1;
  const int r = st.Issue(dev, ctx, api, o, why, whyLen);
  if (r <= 0) return r;
  for (int i = 0; i < 100000; ++i) {  // one poll per millisecond (a frame in DCS is 8-20 ms)
    if (st.Poll(ctx, res)) return 1;
    Sleep(1);
  }
  snprintf(why, whyLen, "no answer");
  return -1;
}

void SelfTestWarp() {
  printf("-- lr periphery guard: the self-test on WARP (plumbing, compare, restore) --\n");
  const pD3DCompile compile = LoadCompiler();
  char why[256] = {};
  SelfTest st;
  const bool prep = compile && st.Prepare(compile, why, sizeof(why));
  Check(prep && st.VsClone().why == pep::kPwOk && st.VsClone().viewVaryings == 0 && !st.VsClone().rows.empty(),
        "lr periphery guard: the known DCS-shaped shader clones with the left + right row list (no view varyings), its "
        "pixel shader gets a view-select clone");
  if (!prep) {
    printf("     %s\n", why);
    return;
  }
  printf("     clone: %zu right-eye rows injected at b%u, %u of %u instructions repeated\n", st.VsClone().rows.size(),
         st.VsClone().slot, st.VsClone().twinned, st.VsClone().ins);
  DeviceRig r;
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &r.dev, nullptr, &r.ctx))) {
    Check(false, "lr periphery guard: WARP device");
    return;
  }
  const bool state = SetDcsLikeState(r, compile);
  StSaved before, after;
  before.Save(r.ctx);
  SelfTestOpts o;
  o.fakeSps = true;
  SelfTestResult res;
  const int ran = RunSelfTest(r.dev, r.ctx, nullptr, compile, o, res, why, sizeof(why));
  after.Save(r.ctx);
  const bool restored = SameState(before, after);
  before.Drop(), after.Drop();
  printf("     %s\n", ran == 1 ? res.detail : why);
  Check(state && ran == 1 && res.pass && res.covered[0] > 1000 && res.covered[1] > 1000 && restored,
        "lr periphery guard: self-test on WARP: the paired targets equal the stock reference byte for byte (3 colour "
        "targets, R32G8X24 depth and stencil, both slices), every binding put back (CB ranges, 4 viewports, GS, "
        "predication)");
  SelfTestResult r1, r2;
  o.corrupt = 1;
  const int c1 = RunSelfTest(r.dev, r.ctx, nullptr, compile, o, r1, why, sizeof(why));
  o.corrupt = 2;
  const int c2 = RunSelfTest(r.dev, r.ctx, nullptr, compile, o, r2, why, sizeof(why));
  Check(c1 == 1 && !r1.pass && r1.diff[0] == 0 && r1.diff[1] == 1 && c2 == 1 && !r2.pass && r2.diff[0] == 0 && r2.diff[1] > 0,
        "lr periphery guard: self-test on WARP: one flipped byte and a wrong right eye are both caught (lever off)");
  if (!(c1 == 1 && c2 == 1 && !r1.pass && !r2.pass)) printf("     %s\n     %s\n", r1.detail, r2.detail);
  // An OM UAV bound: not now, nothing touched.
  D3D11_TEXTURE2D_DESC td = {64, 64, 1, 1, DXGI_FORMAT_R32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
  ID3D11Texture2D* ut = nullptr;
  r.dev->CreateTexture2D(&td, nullptr, &ut);
  ID3D11UnorderedAccessView* uav = nullptr;
  if (ut) r.dev->CreateUnorderedAccessView(ut, nullptr, &uav);
  r.K(ut), r.K(uav);
  ID3D11RenderTargetView* rtv1[2] = {};
  ID3D11DepthStencilView* dsv1 = nullptr;
  r.ctx->OMGetRenderTargets(2, rtv1, &dsv1);
  r.ctx->OMSetRenderTargetsAndUnorderedAccessViews(2, rtv1, dsv1, 2, 1, &uav, nullptr);
  for (auto* p : rtv1)
    if (p) p->Release();
  if (dsv1) dsv1->Release();
  StSaved b2, a2;
  ID3D11UnorderedAccessView* u0[2] = {};
  SelfTestOpts o2;
  o2.fakeSps = true;
  SelfTest st2;
  st2.Prepare(compile, why, sizeof(why));
  const int notNow = st2.Issue(r.dev, r.ctx, nullptr, o2, why, sizeof(why));
  r.ctx->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 2, 1, u0);
  const bool uavKept = u0[0] == uav;
  for (auto* p : u0)
    if (p) p->Release();
  Check(uav && notNow == 0 && uavKept && strstr(why, "UAV") != nullptr,
        "lr periphery guard: self-test with an OM UAV bound: not now (the next frame boundary), nothing touched");
  // Without NVAPI the real (stereo) self-test refuses to run.
  SelfTestOpts real;
  SelfTest st3;
  st3.Prepare(compile, why, sizeof(why));
  r.ctx->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 0, nullptr, nullptr);
  Check(st3.Issue(r.dev, r.ctx, nullptr, real, why, sizeof(why)) == -1 && strstr(why, "NVAPI") != nullptr,
        "lr periphery guard: the stereo self-test without bound NVAPI entry points fails (lever off), draws nothing");
  nvsps::Api api;
  Check(!BindSps(r.dev, api, why, sizeof(why)) && strstr(why, "not an NVIDIA adapter") != nullptr,
        "lr periphery guard: WARP is not an NVIDIA adapter: no single-pass stereo (SetUnsupported)");

  // The guard and the self-test together, as the wiring will call them.
  Guard g;
  uint64_t t = ToDue(g, 1000);
  SelfTest gs;
  gs.Prepare(compile, why, sizeof(why));
  const bool due = g.SelfTestDue();
  g.SelfTestStarted();
  o.corrupt = 0;
  const int iss = gs.Issue(r.dev, r.ctx, nullptr, o, why, sizeof(why));
  SelfTestResult gr;
  int frames = 0;
  while (iss == 1 && frames < 100000) {
    g.BeginFrame(Good(t)), t += 11, ++frames;
    if (gs.Poll(r.ctx, gr)) {
      g.SelfTestDone(gr.pass, gr.detail);
      break;
    }
  }
  g.BeginFrame(Good(t)), t += 11;
  Check(due && iss == 1 && gr.pass && g.Engaged(), "lr periphery guard: due -> issue -> poll -> PASS -> on (WARP, plumbing)");
}

void SelfTestGpu() {
  printf("-- lr periphery guard: the self-test on the GPU (single-pass stereo, QV_LRP_HW=1) --\n");
  IDXGIFactory1* fac = nullptr;
  IDXGIAdapter1* ad = nullptr;
  if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&fac)))) {
    for (UINT i = 0; fac->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; ++i) {
      DXGI_ADAPTER_DESC1 d = {};
      ad->GetDesc1(&d);
      if (d.VendorId == 0x10de) break;
      ad->Release(), ad = nullptr;
    }
    fac->Release();
  }
  if (!ad) {
    QvSkip("lr periphery guard: GPU self-test: no NVIDIA adapter\n");
    return;
  }
  DeviceRig r;
  const D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;  // DCS's
  const HRESULT hr = D3D11CreateDevice(ad, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &r.dev, nullptr, &r.ctx);
  ad->Release();
  if (FAILED(hr)) {
    Check(false, "lr periphery guard: GPU device");
    return;
  }
  char why[256] = {};
  uint32_t vendor = 0;
  uint16_t ver[4] = {};
  wchar_t name[128] = {};
  AdapterInfo(r.dev, &vendor, ver, name, 128);
  nvsps::Api api;
  const bool bound = BindSps(r.dev, api, why, sizeof(why));
  printf("     %ls, driver %u.%u.%u.%u, single-pass stereo: %s\n", name, ver[0], ver[1], ver[2], ver[3], bound ? "yes" : why);
  Check(bound, "lr periphery guard: NVIDIA single-pass stereo with a full second position on this GPU");
  if (!bound) return;
  const pD3DCompile compile = LoadCompiler();
  const bool state = SetDcsLikeState(r, compile);
  StSaved before, after;
  before.Save(r.ctx);
  SelfTestOpts o;
  SelfTestResult res;
  const int ran = RunSelfTest(r.dev, r.ctx, &api, compile, o, res, why, sizeof(why));
  after.Save(r.ctx);
  const bool restored = SameState(before, after);
  before.Drop(), after.Drop();
  printf("     %s\n", ran == 1 ? res.detail : why);
  Check(state && ran == 1 && res.pass && res.covered[0] > 1000 && res.covered[1] > 1000 && restored,
        "lr periphery guard: GPU self-test: one single-pass stereo draw of the cloned known shader = two stock draws, "
        "byte for byte, both views right (view index, colour, depth, stencil); every binding put back");
  SelfTestResult r1, r2;
  o.corrupt = 1;
  const int c1 = RunSelfTest(r.dev, r.ctx, &api, compile, o, r1, why, sizeof(why));
  o.corrupt = 2;
  const int c2 = RunSelfTest(r.dev, r.ctx, &api, compile, o, r2, why, sizeof(why));
  printf("     corrupt 1: %s\n     corrupt 2: %s\n", c1 == 1 ? r1.detail : why, c2 == 1 ? r2.detail : why);
  Check(c1 == 1 && !r1.pass && r1.diff[1] == 1 && c2 == 1 && !r2.pass && r2.diff[0] == 0 && r2.diff[1] > 0,
        "lr periphery guard: GPU self-test: a flipped byte and a wrong right eye under stereo are both caught");
  // Ten more runs: the verdict is stable (the driver gives the same bytes every time) and what it costs.
  int passes = 0;
  double worst = 0, sum = 0;
  uint32_t pollsMax = 0;
  o.corrupt = 0;
  for (int i = 0; i < 10; ++i) {
    SelfTestResult ri;
    if (RunSelfTest(r.dev, r.ctx, &api, compile, o, ri, why, sizeof(why)) == 1 && ri.pass) ++passes;
    worst = ri.issueMs > worst ? ri.issueMs : worst, sum += ri.issueMs;
    pollsMax = ri.polls > pollsMax ? ri.polls : pollsMax;
  }
  printf("     10 runs: %d PASS, Issue %.2f ms mean / %.2f ms worst (render thread, incl. resource creation), answer "
         "within %u polls of 1 ms\n", passes, sum / 10, worst, pollsMax);
  Check(passes == 10, "lr periphery guard: GPU self-test PASS 10 of 10 runs");
}

void Run(bool hw) {
  Verdict();
  Stereo();
  Lines();
  F10Fixture();
  Storm();
  SelfTestWarp();
  if (hw)
    SelfTestGpu();
  else
    printf("     (lr periphery guard: the GPU self-test runs with QV_LRP_HW=1: quiet lock, no DCS)\n");
}

}  // namespace lrpgtest
