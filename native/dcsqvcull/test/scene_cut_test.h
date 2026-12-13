// Offline tests for scene_cut.h: the camera-cut detector on synthetic camera
// sequences (head motion in a parked cockpit, fast flight with a hard turn
// and frame-time jitter, an F1 -> F2 switch parked and at 300 m/s, a
// respawn, a mission-load gap, an instant 90° turn) and the export: resolve
// through the module/export seam, call on a cut, a missing export is a no-op.
#pragma once

namespace sctest {
std::atomic<int> g_fakeResets{0};  // calls of the stand-in export below
std::atomic<int> g_staleCalls{0};  // calls through a stale (cached) function pointer
}  // namespace sctest

// Stands in for the layer's DcsVr_QuadViewsTemporalReset: found by name in
// this executable's export table (scenecut::g_moduleName = test_main.exe).
extern "C" __declspec(dllexport) void DcsQvCullTest_SceneCutReset() { sctest::g_fakeResets++; }

namespace sctest {

using scenecut::Detector;

// The address a previous copy of the layer exported (unloaded since): must
// never be called.
void StaleReset() { g_staleCalls++; }

struct Cam {
  double p[3], f[3];
};

// Runs a sequence; returns the frame indices that were cuts.
std::vector<int> RunSeq(const std::vector<Cam>& seq, const std::vector<double>& t, std::vector<int>* reasons = nullptr,
                        bool stepping = true, int* steps = nullptr) {
  Detector d;
  d.stepping = stepping;
  if (steps) *steps = 0;
  std::vector<int> cuts;
  for (size_t i = 0; i < seq.size(); ++i) {
    const int r = d.Update(seq[i].p, seq[i].f, t[i]);
    if (steps && d.lastStep) ++*steps;
    if (r != scenecut::kNone) {
      cuts.push_back(static_cast<int>(i));
      if (reasons) reasons->push_back(r);
    }
  }
  return cuts;
}

// Frame times at `fps` with +-`jitter` (fraction), deterministic.
std::vector<double> Times(int n, double fps, double jitter) {
  std::vector<double> t(n);
  double now = 100.0;
  uint32_t x = 12345;
  for (int i = 0; i < n; ++i) {
    t[i] = now;
    x = x * 1664525u + 1013904223u;
    const double u = (x >> 8) / 16777216.0 * 2.0 - 1.0;
    now += (1.0 / fps) * (1.0 + jitter * u);
  }
  return t;
}

void Run() {
  printf("-- scene_cut.h --\n");
  const double kPi = 3.14159265358979;
  // 1. Parked cockpit, head motion: 0.15 m sway at 1.5 Hz, yaw +-60° at 1 Hz
  //    (peak about 380°/s), 50 fps with 30 % jitter, 20 s.
  {
    const int n = 1000;
    std::vector<double> t = Times(n, 50, 0.3);
    std::vector<Cam> s(n);
    for (int i = 0; i < n; ++i) {
      const double a = 60.0 * kPi / 180.0 * std::sin(2 * kPi * 1.0 * t[i]);
      s[i] = {{-497832.0 + 0.15 * std::sin(2 * kPi * 1.5 * t[i]), 248.0, -933662.0 + 0.1 * std::cos(2 * kPi * t[i])},
              {std::cos(a), 0, std::sin(a)}};
    }
    Check(RunSeq(s, t).empty(), "scene cut: parked head motion (sway, 380°/s yaw, 30 % frame jitter) is no cut");
  }
  // 2. Fast flight: 600 m/s, a 9 g level turn (radius 4.1 km), 90 fps with
  //    25 % jitter and a 60 ms hitch, head yaw on top.
  {
    const int n = 2000;
    std::vector<double> t = Times(n, 90, 0.25);
    for (int i = 1000; i < n; ++i) t[i] += 0.06;  // one long frame
    std::vector<Cam> s(n);
    const double v = 600, r = v * v / (9 * 9.81), w = v / r;
    for (int i = 0; i < n; ++i) {
      const double a = w * (t[i] - t[0]);
      const double yaw = a + 0.5 * std::sin(3 * t[i]);
      s[i] = {{r * std::sin(a), 3000.0, r * (1 - std::cos(a))}, {std::cos(yaw), 0, std::sin(yaw)}};
    }
    Check(RunSeq(s, t).empty(), "scene cut: 600 m/s with a 9 g turn, frame jitter and a 60 ms hitch is no cut");
  }
  // 2b. A 0.6-0.95 s stall in level flight (a loading hitch, below the 1 s
  //     gap): the camera moved v * dt, which is what was predicted. The
  //     prediction used dt clamped to 0.5 s, so 600 m/s read as a jump of
  //     60-270 m.
  for (const double hitch : {0.6, 0.8, 0.95}) {
    const int n = 400;
    std::vector<double> t = Times(n, 90, 0.1);
    for (int i = 200; i < n; ++i) t[i] += hitch;
    std::vector<Cam> s(n);
    for (int i = 0; i < n; ++i) s[i] = {{600.0 * (t[i] - t[0]), 3000.0, 0}, {1, 0, 0}};
    char name[128];
    snprintf(name, sizeof(name), "scene cut: 600 m/s with a %.2f s stall (under the 1 s gap) is no cut", hitch);
    Check(RunSeq(s, t).empty(), name);
  }
  // 3. F1 -> F2 while parked: the camera moves 18 m back and 4 m up at once.
  {
    const int n = 200;
    std::vector<double> t = Times(n, 50, 0.1);
    std::vector<Cam> s(n);
    for (int i = 0; i < n; ++i) s[i] = {{i < 100 ? 0.0 : -18.0, i < 100 ? 1.0 : 5.0, 0}, {1, 0, 0}};
    std::vector<int> why;
    const std::vector<int> c = RunSeq(s, t, &why);
    Check(c.size() == 1 && c[0] == 100 && why[0] == scenecut::kJump, "scene cut: F1 -> F2 parked is one cut (jump)");
  }
  // 4. F1 -> F2 at 300 m/s: the same 18 m offset on top of the flight path.
  {
    const int n = 400;
    std::vector<double> t = Times(n, 60, 0.2);
    std::vector<Cam> s(n);
    for (int i = 0; i < n; ++i) {
      const double x = 300.0 * (t[i] - t[0]);
      s[i] = {{x - (i >= 200 ? 18.0 : 0.0), 500.0 + (i >= 200 ? 4.0 : 0.0), 0}, {1, 0, 0}};
    }
    const std::vector<int> c = RunSeq(s, t);
    Check(c.size() == 1 && c[0] == 200, "scene cut: F1 -> F2 at 300 m/s is one cut");
  }
  // 5. Respawn: 40 km away, then parked again; and a mission load (3 s gap).
  {
    const int n = 300;
    std::vector<double> t = Times(n, 50, 0.1);
    for (int i = 200; i < n; ++i) t[i] += 3.0;
    std::vector<Cam> s(n);
    for (int i = 0; i < n; ++i) s[i] = {{i < 100 ? 0.0 : 40000.0, 2.0, 0}, {1, 0, 0}};
    std::vector<int> why;
    const std::vector<int> c = RunSeq(s, t, &why);
    Check(c.size() == 2 && c[0] == 100 && why[0] == scenecut::kJump && c[1] == 200 && why[1] == scenecut::kGap,
          "scene cut: respawn (jump) and a 3 s mission-load gap are one cut each, nothing after");
  }
  // 6. An instant 90° turn without moving (external view snap).
  {
    const int n = 100;
    std::vector<double> t = Times(n, 90, 0.1);
    std::vector<Cam> s(n);
    for (int i = 0; i < n; ++i) s[i] = {{0, 2, 0}, {i < 50 ? 1.0 : 0.0, 0, i < 50 ? 0.0 : 1.0}};
    std::vector<int> why;
    const std::vector<int> c = RunSeq(s, t, &why);
    Check(c.size() == 1 && c[0] == 50 && why[0] == scenecut::kTurn, "scene cut: an instant 90° turn is one cut (turn)");
  }
  // 7. A heavy flight as DCS renders it (regress-07: 130-341 false cuts a
  //    minute): the camera moves by simulation steps, not by wall time. Wall
  //    frames at 45-90 fps; per frame the simulation clock (camera content)
  //    either follows the wall clock, holds for 1-2 frames and catches up in
  //    one (stall + double step), advances one 11-22 ms step after a 65-110
  //    ms wall frame (slow motion under load), or a full step after a 3-6 ms
  //    wall frame (bunched). 450-600 m/s in a 3 g turn with head sway on top.
  //    Shapes from live cut lines ("moved 5.5 m, dt 111 ms", "moved 14.3 m,
  //    dt 14 ms", "moved 15.3 m, dt 33 ms"). Then the true cuts inside the same
  //    flight: F2 (18 m behind, 4 m up), F10 (30 km up, looking down), back to
  //    F1, a mission restart (3 s gap).
  {
    struct Flight {
      std::vector<Cam> s;
      std::vector<double> t;
    };
    auto makeFlight = [&](double speed, int n, uint32_t seed, std::vector<int>* cutAt) {
      Flight fl;
      double wall = 50.0, sim = 0.0, held = 0.0;
      uint32_t x = seed;
      auto rnd = [&]() {
        x = x * 1664525u + 1013904223u;
        return (x >> 8) / 16777216.0;
      };
      const double r = speed * speed / (3 * 9.81), w = speed / r;
      for (int i = 0; i < n; ++i) {
        const double u = rnd();
        double wdt = 1.0 / (45 + 45 * rnd()), sdt = wdt;
        if (u < 0.15) {  // stall: the simulation did not step
          held += wdt;
          sdt = 0;
        } else if (u < 0.22) {  // slow motion: one step after a long wall frame
          wdt = 0.065 + 0.045 * rnd();
          sdt = 0.011 + 0.011 * rnd();
        } else if (u < 0.30) {  // bunched: a full step after a short wall frame
          wdt = 0.003 + 0.003 * rnd();
          sdt = 0.011 + 0.006 * rnd();
        }
        if (sdt > 0) {
          sdt += held;  // catch-up
          held = 0;
        }
        if (cutAt && i == cutAt->back()) wall += 3.0;  // restart gap
        wall += wdt;
        sim += sdt;
        const double a = w * sim, yaw = a + 0.3 * std::sin(2.0 * wall);
        Cam c{{r * std::sin(a) + 0.05 * std::sin(9 * wall), 3000.0, r * (1 - std::cos(a))}, {std::cos(yaw), 0, std::sin(yaw)}};
        if (cutAt) {
          const std::vector<int>& k = *cutAt;  // F2, F10, F1, restart
          if (i >= k[0] && i < k[1]) {         // F2: chase camera behind and above
            c.p[0] -= 18.0 * std::cos(a);
            c.p[2] -= 18.0 * std::sin(a);
            c.p[1] += 4.0;
          } else if (i >= k[1] && i < k[2]) {  // F10: map camera high above, looking down
            c.p[1] += 30000.0;
            c.f[0] = 0.05;
            c.f[1] = -1;
            c.f[2] = 0;
          }
          if (i >= k[3]) {  // restart: a new spawn 12 km away
            c.p[0] += 12000.0;
          }
        }
        fl.s.push_back(c);
        fl.t.push_back(wall);
      }
      return fl;
    };
    int falseCuts = 0, frames = 0;
    for (const double speed : {450.0, 600.0}) {
      for (uint32_t seed : {7u, 99u, 4242u}) {
        const Flight fl = makeFlight(speed, 3000, seed, nullptr);
        falseCuts += static_cast<int>(RunSeq(fl.s, fl.t).size());
        frames += 3000;
      }
    }
    char name[160];
    snprintf(name, sizeof(name), "scene cut: jet flight with stalled / slow-motion / bunched frames is no cut (%d in %d frames)",
             falseCuts, frames);
    Check(falseCuts == 0, name);
    std::vector<int> k = {1000, 1500, 2000, 2500};
    const Flight fl = makeFlight(600.0, 3000, 31337u, &k);
    std::vector<int> why;
    const std::vector<int> c = RunSeq(fl.s, fl.t, &why);
    std::string got;
    for (size_t i = 0; i < c.size(); ++i) got += std::to_string(c[i]) + ":" + scenecut::kReasonName[why[i]] + " ";
    snprintf(name, sizeof(name), "scene cut: in that flight F2, F10, back to F1 and a restart are one cut each (got %s)",
             got.c_str());
    Check(c.size() == 4 && c[0] == 1000 && c[1] == 1500 && c[2] == 2000 && c[3] == 2500 && why[3] == scenecut::kGap, name);
  }
  // 8. Paused in flight (the camera holds, head only) for 5 s, then resumes at
  //    600 m/s: no cut during the pause, at most one when the track resumes
  //    (the velocity decayed to none).
  {
    const int n = 900;
    std::vector<double> t = Times(n, 90, 0.1);
    std::vector<Cam> s(n);
    double x = 0;
    for (int i = 0; i < n; ++i) {
      if (i > 0 && (i < 300 || i >= 750)) x += 600.0 * (t[i] - t[i - 1]);
      s[i] = {{x + 0.03 * std::sin(5 * t[i]), 3000.0, 0}, {1, 0, 0}};
    }
    const std::vector<int> c = RunSeq(s, t);
    Check(c.size() <= 1 && (c.empty() || c[0] == 750), "scene cut: a 5 s pause in flight is no cut, resuming at most one");
  }
  // 9. A stall frame keeps the velocity: the logged stall flag, then the
  //    double step after it is on the track.
  {
    Detector d;
    const double f[3] = {1, 0, 0};
    double tt = 1.0, px = 0;
    for (int i = 0; i < 10; ++i, tt += 0.011, px += 6.6) {
      const double p[3] = {px, 3000, 0};
      d.Update(p, f, tt);
    }
    const double vBefore = d.v[0];
    const double pStall[3] = {px - 6.6, 3000, 0};  // no move
    const int rs = d.Update(pStall, f, tt);
    const bool stalled = d.lastStall && rs == scenecut::kNone && fdtest::Near(d.v[0], vBefore, 1e-9);
    const double pCatch[3] = {px + 6.6, 3000, 0};  // two steps in one frame
    const int rc = d.Update(pCatch, f, tt + 0.011);
    Check(stalled && rc == scenecut::kNone && !d.lastStall && fdtest::Near(d.v[0], 600.0, 1.0),
          "scene cut: a zero move is a stall (velocity kept), the catch-up double step is on the track");
  }
  // 10. feature-health item 2: DCS's external camera (F2) moves in steps (pilot flight 2026-12-06, DcsQvCull.log
  //     08:16:48-08:17:58: 112 jump cuts in ~45 s, Quad Views periphery stability reset 2-3 times a second). The trace
  //     is derived from the logged cut lines; what the log does not give is assumed and said here:
  //      - 3X at 90 Hz: 30 fps wall frames (+-10 %), 20 % of them stalls with a catch-up step (638 of 3197 frames
  //        were stalls); logged dt 33-37 ms.
  //      - the aircraft (F-4E, Afghanistan, low level) at an assumed 200 m/s straight and level.
  //      - F1 -> F2: the camera 38 m from the cockpit, view direction turned 116° (as logged).
  //      - in F2 the camera sits at distance R and azimuth az from the aircraft, facing it, and follows it; it steps
  //        2.5 times a second on average (assumed 0.13-0.67 s apart, the log keeps one line per 2 s): zoom steps of
  //        50-530 m straight back or ahead along the view direction with no turn ("moved 353.6 m (-352.0 m along the
  //        old view direction) ... turned 0.0 deg"), then orbit steps at R = 30 m of 7-25° ("moved 5.2 m ... turned
  //        16.8 deg").
  //     True cuts in the same trace: F1 -> F2 (116°), F2 -> F1 (turn > 40°), F10 (30 km up, looking down), back to F1,
  //     F1 -> F2 again with zoom steps and a 40 km teleport inside that stepping episode, F1 -> F2 with no turn at all
  //     (a chase camera 18 m behind looking ahead, > 1 s after the last step), a mission restart (3 s gap). (F2 -> F1
  //     straight ahead along the track stays unseen, as before: the along-track allowance.)
  {
    const double kPi2 = 3.14159265358979;
    std::vector<Cam> s;
    std::vector<double> t;
    int events = 0;
    uint32_t x = 2026;
    auto rnd = [&]() {
      x = x * 1664525u + 1013904223u;
      return (x >> 8) / 16777216.0;
    };
    double wall = 200.0, sim = 0.0, held = 0.0;
    double R = 38.0, az = 64.0;  // F2 offset (m, degrees from +x)
    int nextStep = 315;
    const int n = 2600;
    for (int i = 0; i < n; ++i) {
      double wdt = (1.0 / 30) * (1.0 + 0.2 * (rnd() - 0.5)), sdt = wdt;
      if (rnd() < 0.2) {  // stall: the simulation did not step
        held += wdt;
        sdt = 0;
      } else {
        sdt += held;
        held = 0;
      }
      if (i == 2500) wall += 3.0;  // mission restart
      wall += wdt;
      sim += sdt;
      const double ax = 200.0 * sim, ay = 800.0;
      const bool f2a = i >= 300 && i < 1650, f10 = i >= 1800 && i < 1950, f2b = i >= 2100 && i < 2200,
                 f2c = i >= 2420 && i < 2500;
      if (i == 2100) R = 38.0, az = 64.0, nextStep = 2115;
      // Steps: zoom in the first 25 s of each F2 stretch with steps, then orbit at 30 m.
      if ((f2a && i < 1600) || f2b) {
        if (i == nextStep) {
          ++events;
          if (f2b || i < 1050) {
            double dR = 50.0 + 480.0 * rnd();
            if (rnd() < 0.5 && R - dR >= 30.0) dR = -dR;
            if (R + dR > 700.0) dR = -(R - 30.0 < dR ? R - 30.0 : dR);  // R in 30..700 m
            R += dR;
          } else {
            R = 30.0;
            const double dAz = 7.0 + 18.0 * rnd();
            az += (az > 64.0 ? -dAz : dAz);
          }
          nextStep = i + 4 + static_cast<int>(17 * rnd());  // 0.13-0.67 s (2.5 a second on average)
        }
      }
      Cam c{{ax + 0.03 * std::sin(7 * wall), ay, 0.02 * std::cos(5 * wall)}, {1, 0, 0}};
      if (f2a || f2b) {
        const double a = az * kPi2 / 180.0;
        const double off[3] = {R * std::cos(a), 0.25 * R, R * std::sin(a)};
        const double len = std::sqrt(off[0] * off[0] + off[1] * off[1] + off[2] * off[2]);
        c.p[0] = ax + off[0], c.p[1] = ay + off[1], c.p[2] = off[2];
        c.f[0] = -off[0] / len, c.f[1] = -off[1] / len, c.f[2] = -off[2] / len;
      } else if (f2c) {  // after the teleport, F1 then F2 as a chase camera 18 m behind, 4 m up, looking ahead
        c.p[0] = ax - 18.0, c.p[1] = ay + 4.0, c.p[2] = 0;
      } else if (f10) {
        c.p[1] += 30000.0;
        c.f[0] = 0.05, c.f[1] = -1, c.f[2] = 0;
      }
      if (i >= 2200) c.p[2] += 40000.0;  // the teleport (respawn 40 km away) and everything after it
      s.push_back(c);
      t.push_back(wall);
    }
    std::vector<int> whyOld, whyNew;
    int stepsNew = 0;
    const std::vector<int> cOld = RunSeq(s, t, &whyOld, false);
    const std::vector<int> cNew = RunSeq(s, t, &whyNew, true, &stepsNew);
    std::string got;
    for (size_t i = 0; i < cNew.size(); ++i) got += std::to_string(cNew[i]) + ":" + scenecut::kReasonName[whyNew[i]] + " ";
    const std::vector<int> want = {300, 1650, 1800, 1950, 2100, 2200, 2420, 2500};
    printf("     stepping F2 camera: %d steps in the trace; cuts before %zu, now %zu (%d steps not cut): %s\n", events,
           cOld.size(), cNew.size(), stepsNew, got.c_str());
    char name[256];
    snprintf(name, sizeof(name),
             "scene cut: the trace reproduces the pilot's F2 false cuts without the stepping rule (%zu cuts for %d camera "
             "steps; pilot: 112 in ~45 s)",
             cOld.size(), events);
    Check(events >= 90 && static_cast<int>(cOld.size()) >= events * 2 / 3, name);
    snprintf(name, sizeof(name),
             "scene cut: a stepping F2 camera (zoom 50-530 m, orbit 7-25°, ~2.5 steps/s) is no cut; F1<->F2, F10, back, a "
             "teleport inside a stepping episode, F1 -> F2 without a turn and a restart are one cut each (got %s)",
             got.c_str());
    // (Orbit steps under the limit are no jump at all: the steps counted are the jumps not cut.)
    Check(cNew == want && whyNew.back() == scenecut::kGap && stepsNew >= events / 2, name);
  }
  // 11. Stepping rule edges: a second jump more than 1 s after the first is a cut; a second jump within 1 s with a
  //     turn beyond the limit is a cut (F2 -> F1 while zooming); within 1 s and 1000 m without a turn is a step.
  {
    auto second = [](double gapSec, double turnDeg, double move, bool* stepped) {
      Detector d;
      const double f0[3] = {1, 0, 0};
      const double a = turnDeg * 3.14159265358979 / 180.0;
      const double f1[3] = {std::cos(a), 0, std::sin(a)};
      double tt = 5.0;
      const double p0[3] = {0, 2, 0};
      d.Update(p0, f0, tt);
      d.Update(p0, f0, tt += 0.033);
      const double p1[3] = {-200, 2, 0};  // the first jump: a cut
      const int r1 = d.Update(p1, f0, tt += 0.033);
      int r2 = scenecut::kNone;
      const int frames = static_cast<int>(gapSec / 0.033);
      for (int k = 0; k < frames; ++k) d.Update(p1, f0, tt += 0.033);
      const double p2[3] = {-200 - move, 2, 0};
      r2 = d.Update(p2, f1, tt += 0.033);
      *stepped = d.lastStep;
      return r1 == scenecut::kJump ? r2 : -1;
    };
    bool st1 = false, st2 = false, st3 = false, st4 = false;
    const int within = second(0.5, 0, 300, &st1);
    const int late = second(1.2, 0, 300, &st2);
    const int turned = second(0.5, 60, 300, &st3);
    const int tooFar = second(0.5, 0, 1500, &st4);
    Check(within == scenecut::kNone && st1 && late == scenecut::kJump && !st2 && turned == scenecut::kJump && !st3 &&
              tooFar == scenecut::kJump && !st4,
          "scene cut stepping edges: 2nd jump within 1 s, no turn, <= 1000 m = step; after 1.2 s, with a 60° turn or "
          "1500 m = cut");
    // An episode (two jumps 0.3 s apart) kept alive by an orbit step under the limit (10° turn, 3 m) 0.8 s later: a
    // jump 0.8 s after that is still a step. Without the orbit step the episode ends: that jump is a cut.
    auto keep = [](bool orbitStep) {
      Detector d;
      const double f0[3] = {1, 0, 0};
      const double a = 10.0 * 3.14159265358979 / 180.0;
      const double f1[3] = {std::cos(a), 0, std::sin(a)};
      double tt = 5.0;
      double p[3] = {0, 2, 0};
      d.Update(p, f0, tt);
      d.Update(p, f0, tt += 0.033);
      p[0] = -200;
      const int r1 = d.Update(p, f0, tt += 0.033);  // cut
      for (int k = 0; k < 9; ++k) d.Update(p, f0, tt += 0.033);
      p[0] = -400;
      d.Update(p, f0, tt += 0.033);  // step (episode)
      const bool stepped = d.lastStep;
      for (int k = 0; k < 24; ++k) d.Update(p, f0, tt += 0.033);
      if (orbitStep) {
        p[2] += 3.0;
        d.Update(p, f1, tt += 0.033);
        for (int k = 0; k < 23; ++k) d.Update(p, f1, tt += 0.033);
      } else {
        for (int k = 0; k < 24; ++k) d.Update(p, f0, tt += 0.033);
      }
      p[0] -= 300;
      const int r = d.Update(p, orbitStep ? f1 : f0, tt += 0.033);
      return r1 == scenecut::kJump && stepped ? (d.lastStep ? 1 : r == scenecut::kJump ? 2 : 0) : -1;
    };
    const int kept = keep(true), lapsed = keep(false);
    Check(kept == 1 && lapsed == 2,
          "scene cut stepping: an orbit step under the limit (10°, 3 m) keeps the episode alive (the next jump 0.8 s "
          "later is a step); without it the episode ends after 1 s (that jump is a cut)");
  }
  // The logged numbers: the turn is the angle between the view directions
  // before and after (live: F1 -> the bench's F2 camera, 41 m in front of the
  // cockpit facing back at the aircraft, read 179.3°), the move and its part
  // along the old view direction are real, also for a gap; directions need
  // not be unit length.
  {
    Detector d;
    const double t0 = 10.0;
    const double eye[3] = {0, 2, 0}, fwdF1[3] = {2, 0, 0};  // not unit length
    const double cam[3] = {41, 3, 0}, fwdF2[3] = {-0.9998, -0.02, 0};
    d.Update(eye, fwdF1, t0);
    d.Update(eye, fwdF1, t0 + 0.011);
    const int r = d.Update(cam, fwdF2, t0 + 0.022);
    Check(r == scenecut::kJump && fdtest::Near(d.lastMove, std::sqrt(41.0 * 41 + 1), 1e-6) && fdtest::Near(d.lastAhead, 41, 1e-6) &&
              fdtest::Near(d.lastAngleDeg, 180.0 - std::atan2(0.02, 0.9998) * 57.29577951308232, 1e-3),
          "scene cut log: F1 -> an F2 camera in front facing back = jump, 41 m ahead, about 179° turn");
    const double yaw30[3] = {std::cos(30 * kPi / 180), 0, std::sin(30 * kPi / 180)};
    Detector e;
    e.Update(eye, fwdF1, t0);
    e.Update(eye, yaw30, t0 + 0.011);
    Check(fdtest::Near(e.lastAngleDeg, 30, 1e-6) && fdtest::Near(e.lastMove, 0, 1e-12), "scene cut log: a 30° turn reads 30°, no move");
    Detector g;
    g.Update(eye, fwdF1, t0);
    const int rg = g.Update(cam, fwdF1, t0 + 4.66);
    Check(rg == scenecut::kGap && fdtest::Near(g.lastMove, std::sqrt(41.0 * 41 + 1), 1e-6) && g.lastThr == 0 &&
              fdtest::Near(g.lastAngleDeg, 0, 1e-9),
          "scene cut log: a gap reports the real move (not 0) and no turn for the same direction");
  }
  // Export: resolve through the seam (a real export of kernel32), a missing
  // export, and the call on a cut through a fake function.
  {
    const std::wstring oldMod = scenecut::g_moduleName;
    const std::string oldExp = scenecut::g_exportName;
    scenecut::g_reset = nullptr;
    scenecut::g_resolveState = 0;
    scenecut::g_moduleName = L"no_such_layer_dll.dll";
    scenecut::Resolve();
    Check(!scenecut::g_reset.load() && scenecut::g_resolveState.load() == 0, "scene cut: layer not loaded -> not resolved");
    scenecut::g_moduleName = L"kernel32.dll";
    scenecut::g_exportName = "DcsVr_NoSuchExport";
    scenecut::Resolve();
    Check(!scenecut::g_reset.load() && scenecut::g_resolveState.load() == -1, "scene cut: export missing -> no-op");
    scenecut::g_exportName = "GetCurrentProcessId";
    scenecut::Resolve();
    Check(scenecut::g_reset.load() == reinterpret_cast<scenecut::ResetFn>(
                                          GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetCurrentProcessId")) &&
              scenecut::g_resolveState.load() == 1,
          "scene cut: the export is resolved once the module is loaded");
    // Call on a cut (this executable's export stands in for the layer).
    scenecut::g_moduleName = L"test_main.exe";
    scenecut::g_exportName = "DcsQvCullTest_SceneCutReset";
    scenecut::g_reset = nullptr;
    scenecut::g_resolveState = 0;
    scenecut::Resolve();
    scenecut::g_on = true;
    scenecut::g_det.Reset();
    const uint64_t calls0 = scenecut::g_calls.load(), cuts0 = scenecut::g_cuts.load();
    const double a[3] = {0, 2, 0}, b[3] = {5000, 2, 0}, f[3] = {1, 0, 0};
    scenecut::OnCamera(a, f);
    Sleep(15);
    scenecut::OnCamera(a, f);
    Sleep(15);
    scenecut::OnCamera(b, f);  // respawn
    Check(scenecut::g_resolveState.load() == 1 && g_fakeResets.load() == 1 && scenecut::g_calls.load() == calls0 + 1 &&
              scenecut::g_cuts.load() == cuts0 + 1,
          "scene cut: a cut calls the export once");
    scenecut::g_exportName = "DcsVr_NoSuchExport";  // an older layer
    Sleep(15);
    scenecut::OnCamera(a, f);  // back: another cut, no export -> counted, no call
    Check(g_fakeResets.load() == 1 && scenecut::g_calls.load() == calls0 + 1 && scenecut::g_cuts.load() == cuts0 + 2,
          "scene cut: without the export a cut is only counted");
    // The layer unloaded mid-session (the OpenXR loader frees API layers at
    // xrDestroyInstance): the pointer resolved earlier is stale and must not
    // be called (it was: an access violation or a jump into whatever was
    // mapped there next).
    scenecut::g_moduleName = L"no_such_layer_dll.dll";
    scenecut::g_exportName = "DcsQvCullTest_SceneCutReset";
    scenecut::g_reset = &StaleReset;
    Sleep(15);
    scenecut::OnCamera(b, f);
    Check(g_staleCalls.load() == 0 && scenecut::g_calls.load() == calls0 + 1 && scenecut::g_cuts.load() == cuts0 + 3 &&
              !scenecut::g_reset.load(),
          "scene cut: a layer unloaded mid-session -> the stale pointer is not called (cut only counted)");
    // Reloaded (another copy, another address): the current export is called,
    // never the previous copy's.
    scenecut::g_moduleName = L"test_main.exe";
    scenecut::g_reset = &StaleReset;
    Sleep(15);
    scenecut::OnCamera(a, f);
    Check(g_staleCalls.load() == 0 && g_fakeResets.load() == 2 && scenecut::g_calls.load() == calls0 + 2 &&
              scenecut::g_reset.load() == reinterpret_cast<scenecut::ResetFn>(&DcsQvCullTest_SceneCutReset),
          "scene cut: a layer reloaded mid-session -> its current export is called, not the old pointer");
    scenecut::g_resetOn = false;  // [Perception] SceneCutReset=0
    const int resets0 = g_fakeResets.load();
    Sleep(15);
    scenecut::OnCamera(b, f);
    Check(scenecut::g_cuts.load() == cuts0 + 5 && g_fakeResets.load() == resets0 && scenecut::g_calls.load() == calls0 + 2,
          "scene cut: [Perception] SceneCutReset=0 still counts the cut (other features read it), no reset call");
    scenecut::g_resetOn = true;
    scenecut::g_on = false;
    scenecut::OnCamera(a, f);
    Check(scenecut::g_cuts.load() == cuts0 + 5, "scene cut: the detector off detects nothing");
    scenecut::g_on = true;
    scenecut::g_det.Reset();
    scenecut::g_moduleName = oldMod;
    scenecut::g_exportName = oldExp;
    scenecut::g_resolveState = 0;
  }
}

}  // namespace sctest
