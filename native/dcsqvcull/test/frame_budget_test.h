// Frame budget ([Log] FrameBudget, FrameBudgetMaxUs; diag_kit.h fbud, main/diag.inc; audit 2026-12-14 T2 + T3): the
// bucket rules on synthetic TSC frames (every tick in exactly one bucket, the residual unattr only where a marker hook
// is missing or the cycle is out of order), the frame records, the stop / start generation, the render-thread filter of
// the culling marker, the dpass feed with top-level passes only, the line (format v=1, byte-exact; the same line is in
// tools\test_diag_report.py), the self-cost guard and the sources' wiring. Pure CPU, no GPU, no DCS.
// QV_DIAG_ONLY=1 runs these with the [Diag] tests; QV_BUDGET_PERF=1: the instrument's own render-thread cost per frame
// on a synthetic pass sequence (a timing run: quiet lock, no DCS).
// Included from test_main.cpp after diag_test.h (diagtest::MakePass).
#pragma once

namespace fbtest {

void Drain() {
  fbud::FrameRec r;
  while (fbud::g_frames.Pop(&r)) {
  }
}

// Starts the render-thread side as the worker does (a new generation) with the marker hooks given.
void Begin(bool xrOk, bool cullOk) {
  Drain();
  fbud::g_xrOk = xrOk;
  fbud::g_cullOk = cullOk;
  fbud::g_gen.fetch_add(1);
  fbud::g_on = true;
  fbud::OnRtChange();
}
void End() {
  fbud::g_on = false;
  fbud::g_xrOk = false;
  fbud::g_cullOk = false;
  fbud::OnRtChange();
  Drain();
}

bool SlotsAre(const fbud::FrameRec& r, std::initializer_list<std::pair<int, uint64_t>> want) {
  uint64_t expect[fbud::kSlots] = {};
  for (const auto& p : want) expect[p.first] = p.second;
  uint64_t sum = 0;
  bool ok = true;
  for (int k = 0; k < fbud::kSlots; ++k) {
    sum += r.slot[k];
    if (r.slot[k] != expect[k]) {
      ok = false;
      printf("     frame %llu slot %s: %llu, expected %llu\n", static_cast<unsigned long long>(r.frame),
             fbud::kSlotNames[k], static_cast<unsigned long long>(r.slot[k]), static_cast<unsigned long long>(expect[k]));
    }
  }
  if (sum != r.dur) {
    ok = false;
    printf("     frame %llu: slots sum to %llu, interval %llu\n", static_cast<unsigned long long>(r.frame),
           static_cast<unsigned long long>(sum), static_cast<unsigned long long>(r.dur));
  }
  return ok;
}

// Synthetic frames: the buckets, the residual and the frame interval from TSC values.
void Buckets() {
  Begin(true, true);
  // Frame 1, every marker hooked, the normal cycle: passes, xrEndFrame, two culling calls, the way to the first pass.
  fbud::OnFrame(1000);
  fbud::OnTopPass(true, dpass::kGBuffer, 1000);
  fbud::OnTopPass(false, dpass::kOutside, 1400);   // gbuffer 400
  fbud::OnTopPass(true, dpass::kCascade, 1450);    // between 50
  fbud::OnTopPass(false, dpass::kOutside, 1650);   // cascades 200
  fbud::OnTopPass(true, dpass::kDlss, 1700);       // between 50
  fbud::OnTopPass(false, dpass::kOutside, 1800);   // dlss 100
  fbud::OnXr(true, 1850);                          // between 50
  fbud::OnXr(false, 2050);                         // xr 200
  fbud::CullAt(true, 2100);                        // start 50
  fbud::CullAt(false, 2400);                       // cull 300
  fbud::CullAt(true, 2410);                        // cull 10: the gap between two culling calls
  fbud::CullAt(false, 2450);                       // cull 40
  fbud::g_xrOk = false;                            // frame 2 starts without the xrEndFrame hook
  fbud::OnFrame(2550);                             // topass 100; frame 1 = 1550 ticks
  // Frame 2, no xrEndFrame hook: the time before culling cannot be told apart (unattr).
  fbud::OnTopPass(true, dpass::kGBuffer, 2550);
  fbud::OnTopPass(false, dpass::kOutside, 2650);   // gbuffer 100
  fbud::CullAt(true, 2800);                        // unattr 150
  fbud::CullAt(false, 2900);                       // cull 100
  fbud::g_xrOk = true;
  fbud::OnFrame(2950);                             // topass 50; frame 2 = 400
  // Frame 3: DCS calls xrEndFrame inside a pass (the xr bucket wins), then culling.
  fbud::OnTopPass(true, dpass::kPost, 2950);
  fbud::OnXr(true, 3000);                          // post 50
  fbud::OnXr(false, 3100);                         // xr 100
  fbud::OnTopPass(false, dpass::kOutside, 3150);   // post 50
  fbud::CullAt(true, 3200);                        // start 50 (after xrEndFrame)
  fbud::CullAt(false, 3300);                       // cull 100
  fbud::g_cullOk = false;                          // frame 4 starts without the culling hook
  fbud::OnFrame(3400);                             // topass 100; frame 3 = 450
  // Frame 4, no culling hook: after xrEndFrame nothing can be told apart (unattr); an unknown bucket is "other".
  fbud::OnTopPass(true, dpass::kOutside, 3400);
  fbud::OnTopPass(false, dpass::kOutside, 3500);   // other 100
  fbud::OnXr(true, 3550);                          // between 50
  fbud::OnXr(false, 3600);                         // xr 50
  fbud::g_cullOk = true;
  fbud::OnFrame(3800);                             // unattr 200; frame 4 = 400
  // Frame 5: culling reached without xrEndFrame in a frame that has the hook (a 2D / menu frame): unattr.
  fbud::OnTopPass(true, dpass::kOther, 3800);
  fbud::OnTopPass(false, dpass::kOutside, 3900);   // other 100
  fbud::CullAt(true, 4000);                        // unattr 100
  fbud::CullAt(false, 4100);                       // cull 100
  fbud::g_on = false;
  fbud::OnFrame(4200);                             // off: frame 5 is dropped
  fbud::FrameRec r[6];
  int n = 0;
  while (n < 6 && fbud::g_frames.Pop(&r[n])) ++n;
  const bool f1 = n >= 1 && r[0].dur == 1550 && r[0].passes == 3 &&
                  SlotsAre(r[0], {{fbud::kGb, 400}, {fbud::kCasc, 200}, {fbud::kDlss, 100}, {fbud::kBetween, 150}, {fbud::kXr, 200}, {fbud::kStart, 50},
                                  {fbud::kCull, 350}, {fbud::kToPass, 100}});
  const bool f2 = n >= 2 && r[1].dur == 400 && r[1].passes == 1 &&
                  SlotsAre(r[1], {{fbud::kGb, 100}, {fbud::kUnattr, 150}, {fbud::kCull, 100}, {fbud::kToPass, 50}});
  const bool f3 = n >= 3 && r[2].dur == 450 &&
                  SlotsAre(r[2], {{fbud::kPost, 100}, {fbud::kXr, 100}, {fbud::kStart, 50}, {fbud::kCull, 100}, {fbud::kToPass, 100}});
  const bool f4 = n >= 4 && r[3].dur == 400 && SlotsAre(r[3], {{fbud::kOtherPass, 100}, {fbud::kBetween, 50}, {fbud::kXr, 50}, {fbud::kUnattr, 200}});
  Check(n == 4 && f1 && f2 && f3 && f4 && r[0].frame + 1 == r[1].frame,
        "frame budget: synthetic frames: every tick in one bucket (pass, between, xr, start, cull incl. the gap between "
        "two culling calls, topass), unattr only without a marker hook or with culling before xrEndFrame, xr wins "
        "inside a pass, nothing pushed once off");
  End();
}

// A record open before a stop is dropped at the next start (generation); the culling marker counts only on the render
// thread; a new render thread drops the open frame.
void Lifecycle() {
  Begin(true, true);
  fbud::OnFrame(100);
  fbud::OnTopPass(true, dpass::kGBuffer, 100);
  fbud::OnTopPass(false, dpass::kOutside, 200);
  fbud::g_gen.fetch_add(1);  // the worker stopped and started again
  fbud::OnFrame(300);
  fbud::FrameRec r;
  const bool genDrop = !fbud::g_frames.Pop(&r);
  fbud::OnFrame(400);  // frame 300..400 is the first pushed
  const bool next = fbud::g_frames.Pop(&r) && r.dur == 100;
  fbud::OnRtChange();
  fbud::OnFrame(500);
  const bool rtDrop = !fbud::g_frames.Pop(&r);
  const DWORD savedRt = dpass::g_rt.load();
  dpass::g_rt = GetCurrentThreadId() + 1;
  fbud::OnCull(0, true);  // another thread: ignored
  const bool otherIgnored = !fbud::g_st.cull;
  dpass::g_rt = GetCurrentThreadId();
  fbud::OnCull(0, true);
  const bool rtTaken = fbud::g_st.cull;
  fbud::OnCull(0, false);
  dpass::g_rt = savedRt;
  Check(genDrop && next && rtDrop && otherIgnored && rtTaken && !fbud::g_st.cull && fbud::g_st.phase == 2,
        "frame budget: a record from before a stop / start or a render-thread change is dropped; the culling marker "
        "counts on the render thread only");
  End();
}

// dpass with the frame budget its only user: nested passes return at once (no classification, no bucket change), top-
// level passes reach the budget with their bucket, the frame boundary pushes the record with its own cost.
void DpassFeed() {
  diagtest::FakePass gb = diagtest::MakePass("DepthPass"), other = diagtest::MakePass("Whatever"),
                     nested = diagtest::MakePass("GBufferNested");
  const uint32_t savedUsers = dpass::g_users.load();
  dpass::g_rt = 0;
  dpass::g_sp = 0;
  dpass::g_cur = dpass::kOutside;
  Begin(true, true);
  dpass::g_users = dpass::kUserBudget;
  perfgov::g_frames.fetch_add(1);
  dpass::OnBoundary(&gb, true, 0);  // frame boundary, render thread latched
  const uint64_t classified = dpass::g_classified;
  const int sp = dpass::g_sp, cur = dpass::g_cur;
  dpass::OnBoundary(&nested, true, 1);
  const bool nestedSkipped = dpass::g_classified == classified && dpass::g_sp == sp && dpass::g_cur == cur;
  dpass::OnBoundary(&nested, false, 1);
  dpass::OnBoundary(&gb, false, 0);
  dpass::OnBoundary(&other, true, 0);
  dpass::OnBoundary(&other, false, 0);
  dpass::OnXr(true, GetCurrentThreadId());
  dpass::OnXr(false, GetCurrentThreadId());
  perfgov::g_frames.fetch_add(1);
  dpass::OnBoundary(&gb, true, 0);  // next frame: the record is pushed
  dpass::OnBoundary(&gb, false, 0);
  fbud::FrameRec r;
  const bool got = fbud::g_frames.Pop(&r);
  uint64_t sum = 0;
  for (uint64_t v : r.slot) sum += v;
  Check(nestedSkipped && got && r.passes == 2 && r.slot[fbud::kGb] > 0 && r.slot[fbud::kOtherPass] > 0 &&
            r.slot[fbud::kXr] > 0 && sum == r.dur && r.self > 0 && r.cycOk,
        "frame budget: dpass feeds top-level passes only (nested ones skipped with the budget as the only user), "
        "buckets by the classifier, xr from the wrapper, own cost and thread cycles per frame");
  dpass::g_users = savedUsers;
  dpass::g_rt = 0;
  dpass::g_sp = 0;
  dpass::g_cur = dpass::kOutside;
  End();
}

// The window and the line (format v=1): byte-exact, the residual, "na" fields, the hooks; the guard.
const char kLine[] =
    "frame budget: v=1 sec=1.0 frames=2 fps=2.0 ft=20.000 | start=0.400 cull=3.000 topass=0.500 gbuffer=7.000 "
    "cascades=2.500 flat=1.000 terrain=0.500 forward=0.500 transparent=1.800 post=0.400 dlss=0.400 other=0.100 "
    "between=0.400 xr=1.000 unattr=0.500 | passes=14.200 top_passes=160.0 tupd=2.200 tupd_n=1.00 offcpu=1.000 "
    "rt_busy=19.000 | gpu_dcs=15.000 gpu_all=17.000 | self_us=10.00 drop=0 hooks=xr+cull+tupd miss=3.00";
void Line() {
  fbud::FrameRec a;
  a.dur = 20'000'000;  // 20 ms at 1 GHz
  const uint64_t v[fbud::kSlots] = {400'000, 3'000'000, 500'000, 7'000'000, 2'500'000, 1'000'000, 500'000, 500'000,
                              1'800'000, 400'000, 400'000, 100'000, 400'000, 1'000'000, 500'000};
  for (int k = 0; k < fbud::kSlots; ++k) a.slot[k] = v[k];
  a.cyc = 19'000'000;
  a.cycOk = true;
  a.self = 10'000;
  a.passes = 160;
  a.miss = 3;
  fbud::Window w;
  fbud::AddFrame(w, a, 1e9);
  fbud::AddFrame(w, a, 1e9);
  w.sec = 1.0;
  w.tupdMs = 4.4;
  w.tupdN = 2;
  fbud::Gpu g;
  g.dcsPct = 75;
  g.allPct = 85;
  g.fps = 50;
  fbud::Hooks h;
  h.xr = h.cull = h.tupd = true;
  const std::string line = fbud::FormatLine(w, g, h);
  printf("  %s\n", line.c_str());
  Check(line == kLine, "frame budget line v=1: partition + residual unattr = ft, overlays, DCS GPU per frame, self cost");
  fbud::Window e;
  a.cycOk = false;
  fbud::AddFrame(e, a, 1e9);
  e.sec = 0.5;
  fbud::Hooks h2;
  h2.cull = true;
  const std::string l2 = fbud::FormatLine(e, fbud::Gpu{}, h2);
  Check(l2.find(" tupd=na tupd_n=na offcpu=na rt_busy=na | gpu_dcs=na gpu_all=na | self_us=10.00 drop=0 hooks=cull") !=
                std::string::npos &&
            fbud::FormatLine(e, fbud::Gpu{}, fbud::Hooks{}).find(" hooks=none") != std::string::npos,
        "frame budget line: na where a source is missing, hooks lists the live markers");
  int over = 0;
  const bool g1 = fbud::GuardTrips(25, 20, &over), g2 = fbud::GuardTrips(10, 20, &over), g3 = fbud::GuardTrips(25, 20, &over),
             g4 = fbud::GuardTrips(30, 20, &over);
  int over0 = 0;
  const bool never = !fbud::GuardTrips(500, 0, &over0) && !fbud::GuardTrips(500, 0, &over0);
  Check(!g1 && !g2 && !g3 && g4 && never && !fbud::GuardTrips(20, 20, &over0),
        "frame budget guard: off only after two lines in a row above the limit (equal is fine), never at 0");
  // 2026-12-14 (flight 20261214-0750): the first line after a start is the warm-up: not judged, not counted.
  int overW = 0;
  const bool w1 = fbud::GuardTrips(194, 20, &overW, true), w2 = fbud::GuardTrips(31, 20, &overW),
             w3 = fbud::GuardTrips(31, 20, &overW);
  Check(!w1 && !w2 && w3 && overW == 2,
        "frame budget guard: the warm-up line (first sight of every pass object) does not count; two later lines do");
}

// Sources: the key, its default and range, the perf line's tail, the culling marker's second observer, the worker.
void Sources() {
  const std::string cl = invtest::ReadText(invtest::SrcDir() + L"main\\config_load.inc");
  const std::string pm = invtest::ReadText(invtest::SrcDir() + L"perf_mon.h");
  const std::string ct = invtest::ReadText(invtest::SrcDir() + L"collect_timing.h");
  const std::string dg = invtest::ReadText(invtest::SrcDir() + L"main\\diag.inc");
  const std::string tp = invtest::ReadText(invtest::SrcDir() + L"terrain_phases.h");
  Check(kFrameBudgetDefault == 0 &&
            cl.find("clampInt(L\"Log\", L\"FrameBudget\", kFrameBudgetDefault, 0, 1)") != std::string::npos &&
            cl.find("clampInt(L\"Log\", L\"FrameBudgetMaxUs\", 20, 0, 1000)") != std::string::npos,
        "frame budget: [Log] FrameBudget off until its cost is measured, FrameBudgetMaxUs 20 (0-1000)");
  Config c;
  Check(c.frameBudget == kFrameBudgetDefault && c.frameBudgetMaxUs == 20, "frame budget: Config defaults equal the ini fallbacks");
  const size_t perf = pm.find("void PerfLine(double t) {"), tail = pm.find("BudgetPerfTail(a.Dcs(), a.Gpu(), a.Fps());");
  const size_t hook = ct.find("void __cdecl HookAggregated("), call = ct.find("g_aggregated(n, req, tq, b, stats);", hook);
  const size_t bo1 = ct.find("if (bo) bo(t0, true);", hook), bo2 = ct.find("if (bo) bo(t1, false);", hook);
  Check(perf != std::string::npos && tail > perf && hook != std::string::npos && bo1 < call && call < bo2 &&
            bo2 != std::string::npos && dg.find("BudgetTick(wantBudget);") != std::string::npos &&
            dg.find("PhasesTick(wantPhases, s.budget);") != std::string::npos &&
            dg.find("BudgetStop(\"payload stop\", true);") != std::string::npos &&
            tp.find("fbud::NoteTerrain(s.v[0]);") != std::string::npos,
        "frame budget: its line after the perf line, the culling marker around DCS's call, the worker's tick, the "
        "terrain update read from DCS's own total, the stop at payload stop");
}

// QV_BUDGET_PERF=1: the render-thread cost per frame with the budget the only dpass user: 160 top-level passes, each
// with one nested pass, one xrEndFrame and one culling call per frame (the 2026-12-08 contract line: ~150-170 top-level
// passes per frame in flight). Prints the in-place self_us figure next to the wall cost of the whole sequence.
void Perf() {
  const int passesPerFrame = getenv("QV_BBOX_PASSES") ? atoi(getenv("QV_BBOX_PASSES")) : 160;
  std::vector<diagtest::FakePass> kinds;
  for (const char* n : {"DepthPass", "CascadeShadow", "Forward", "ToneMapping", "Thing", "DLSSPass"})
    kinds.push_back(diagtest::MakePass(n));
  std::vector<diagtest::FakePass> passes(passesPerFrame);
  for (int i = 0; i < passesPerFrame; ++i) passes[i] = kinds[i % kinds.size()];
  diagtest::FakePass nested = diagtest::MakePass("Nested");
  const uint32_t savedUsers = dpass::g_users.load();
  auto run = [&](bool on, int frames, double* selfUs) {
    dpass::g_rt = 0;
    dpass::g_sp = 0;
    dpass::g_users = on ? dpass::kUserBudget : 0;
    if (on) Begin(true, true);
    uint64_t self = 0, n = 0;
    fbud::FrameRec r;
    const uint64_t t0 = __rdtsc();
    for (int f = 0; f < frames; ++f) {
      perfgov::g_frames.fetch_add(1);
      for (int p = 0; p < passesPerFrame; ++p) {
        dpass::OnBoundary(&passes[p], true, 0);
        dpass::OnBoundary(&nested, true, 1);
        dpass::OnBoundary(&nested, false, 1);
        dpass::OnBoundary(&passes[p], false, 0);
      }
      if (on) {
        dpass::OnXr(true, GetCurrentThreadId());
        dpass::OnXr(false, GetCurrentThreadId());
        fbud::OnCull(0, true);
        fbud::OnCull(0, false);
      }
      while (fbud::g_frames.Pop(&r)) self += r.self, ++n;
    }
    const double perFrame = static_cast<double>(__rdtsc() - t0) / frames;
    if (selfUs) *selfUs = n && g_tscHz > 0 ? self * 1e6 / g_tscHz / n : 0;
    if (on) End();
    return perFrame;
  };
  double selfUs = 0, best = 1e30, bestBase = 1e30;
  run(true, 200, nullptr);
  for (int rep = 0; rep < 7; ++rep) {
    double su = 0;
    const double t = run(true, 2000, &su);
    if (t < best) best = t, selfUs = su;
    // Baseline: the same calls with no user at all (dpass' full path for nothing: the classifier and the stack).
    bestBase = std::min(bestBase, run(false, 2000, nullptr));
  }
  dpass::g_users = savedUsers;
  dpass::g_rt = 0;
  dpass::g_sp = 0;
  const double us = g_tscHz > 0 ? best * 1e6 / g_tscHz : 0, usBase = g_tscHz > 0 ? bestBase * 1e6 / g_tscHz : 0;
  printf("  frame budget cost: %d top-level + %d nested passes per frame: %.2f us per frame of callbacks (wall, "
         "incl. the synthetic loop), self_us %.2f (in place, as the line reports it); dpass with no user: %.2f us; "
         "ship-on limit 20 us\n",
         passesPerFrame, passesPerFrame, us, selfUs, usBase);
  Check(us > 0 && selfUs > 0, "frame budget cost measured (QV_BUDGET_PERF)");
}

void Run() {
  Buckets();
  Lifecycle();
  DpassFeed();
  Line();
  Sources();
  if (getenv("QV_BUDGET_PERF")) Perf();
}

}  // namespace fbtest
