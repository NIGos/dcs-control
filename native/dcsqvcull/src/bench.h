// Automatic A/B benchmark: alternates the optimisation OFF/ON in short blocks
// and compares per-frame CPU cost. Included once from main.cpp after the
// globals it uses (Log, g_cfg, g_enabled, g_dir, g_qpcToUs).
#pragma once

#include <intrin.h>

#include <algorithm>

struct BenchBlock {
  bool on = false;
  double seconds = 0;
  uint64_t frames = 0;
  std::vector<float> intervalsMs;
  double periphRend = 0, focusRend = 0, collectMs = 0, shadowRend = 0;
  uint64_t procCycles = 0;
  uint64_t rtCycles = 0;  // cycles of the collecting thread between consecutive frames
  uint64_t rtFrames = 0;
  double gpuSum = 0;  // NVML utilisation samples
  int gpuSamples = 0;
  // Measurement kit: the render thread's own CPU cycles over the block (pass_timing.h's top-level pass thread,
  // QueryThreadCycleTime from the suite thread: two calls per block), and with [Bench] PassMs=1 the render-thread
  // pass execution and the G-buffer passes' exclusive time (pass_timing.h recording on in both arms); -1 = not taken.
  uint64_t rtThreadCycles = 0;
  bool rtThreadOk = false;
  double passTopUs = -1, passGbUs = -1;
  // Every frame, quad views or not (BenchOnWholeFrame): the stereo fallback's frames, intervals and collect-thread
  // cycles (a stereo runtime has no focus / peripheral pairs, so BenchOnFrame never counts a frame there).
  uint64_t wholeFrames = 0;
  std::vector<float> wholeIntervalsMs;
  uint64_t wholeRtCycles = 0, wholeRtFrames = 0;
  double wholeCollectMs = 0;
};

// Measurement kit (defined at the end of pass_timing.h): the render thread's id (0 = not known yet), and
// the per-block pass recording of [Bench] PassMs.
DWORD BenchRenderTid();
void BenchPassBegin();
void BenchPassEnd(double* topUs, double* gbUs);

struct BenchState {
  std::mutex mutex;
  bool recording = false;
  BenchBlock cur;
  // Kept across blocks so the first frame of a block still has an interval.
  int64_t lastFrameQpc = 0;
  DWORD lastTid = 0;
  uint64_t lastThreadCycles = 0;
  int64_t lastWholeQpc = 0;
  DWORD lastWholeTid = 0;
  uint64_t lastWholeCycles = 0;
};
BenchState g_bench;
std::atomic<bool> g_benchAbort{false};

// True from a bench's start to its end (RunBenchmark): the per-frame hooks below do nothing else (blind-spot audit
// B3: no QueryThreadCycleTime and no lock on DCS's frames while nothing measures).
std::atomic<bool> g_benchRunning{false};

// Called once per quad-view frame from the collect hook; one relaxed load while no bench runs.
void BenchOnFrame(int64_t qpcNow, uint64_t periph, uint64_t focus, uint64_t collectUs) {
  if (!g_benchRunning.load(std::memory_order_relaxed)) return;
  DWORD tid = GetCurrentThreadId();
  ULONG64 cyc = 0;
  QueryThreadCycleTime(GetCurrentThread(), &cyc);
  std::lock_guard<std::mutex> lock(g_bench.mutex);
  int64_t prev = g_bench.lastFrameQpc;
  DWORD prevTid = g_bench.lastTid;
  uint64_t prevCyc = g_bench.lastThreadCycles;
  g_bench.lastFrameQpc = qpcNow;
  g_bench.lastTid = tid;
  g_bench.lastThreadCycles = cyc;
  if (!g_bench.recording) return;
  BenchBlock& b = g_bench.cur;
  b.frames++;
  if (prev) b.intervalsMs.push_back(static_cast<float>((qpcNow - prev) * g_qpcToUs / 1000.0));
  if (prevTid == tid && cyc > prevCyc) {
    b.rtCycles += cyc - prevCyc;
    b.rtFrames++;
  }
  b.periphRend += static_cast<double>(periph);
  b.focusRend += static_cast<double>(focus);
  b.shadowRend += static_cast<double>(g_frameShadowRend.load());
  b.collectMs += collectUs / 1000.0;
}

// Called for every frame's main collect call (wiring.inc, after perfgov::OnCollect counted it); one relaxed load while
// no bench runs.
void BenchOnWholeFrame(int64_t qpcNow, uint64_t collectUs) {
  if (!g_benchRunning.load(std::memory_order_relaxed)) return;
  DWORD tid = GetCurrentThreadId();
  ULONG64 cyc = 0;
  QueryThreadCycleTime(GetCurrentThread(), &cyc);
  std::lock_guard<std::mutex> lock(g_bench.mutex);
  const int64_t prev = g_bench.lastWholeQpc;
  const DWORD prevTid = g_bench.lastWholeTid;
  const uint64_t prevCyc = g_bench.lastWholeCycles;
  g_bench.lastWholeQpc = qpcNow;
  g_bench.lastWholeTid = tid;
  g_bench.lastWholeCycles = cyc;
  if (!g_bench.recording) return;
  BenchBlock& b = g_bench.cur;
  b.wholeFrames++;
  if (prev) b.wholeIntervalsMs.push_back(static_cast<float>((qpcNow - prev) * g_qpcToUs / 1000.0));
  if (prevTid == tid && cyc > prevCyc) {
    b.wholeRtCycles += cyc - prevCyc;
    b.wholeRtFrames++;
  }
  b.wholeCollectMs += collectUs / 1000.0;
}

// The stereo fallback: a block measured on whole frames (frame count, frame period, process and render-thread
// cycles); the quad-view-only figures (renderables per view type) are left at zero.
inline void UseWholeFrames(BenchBlock& b) {
  b.frames = b.wholeFrames;
  b.intervalsMs.swap(b.wholeIntervalsMs);
  b.rtCycles = b.wholeRtCycles;
  b.rtFrames = b.wholeRtFrames;
  b.collectMs = b.wholeCollectMs;
  b.periphRend = b.focusRend = b.shadowRend = 0;
}

uint64_t ProcessCycles() {
  ULONG64 c = 0;
  QueryProcessCycleTime(GetCurrentProcess(), &c);
  return c;
}

struct BlockMetrics {
  double fps, frameMs, p95Ms, procCpuMs, rtCpuMs, periph, focus, collectMs, gpuUtil, shadow;
  double renderCpuMs, renderBusyPct, passMs, gbPassMs;  // measurement kit; -1 = not measured
};

BlockMetrics Metrics(const BenchBlock& b, double tscHz) {
  BlockMetrics m{};
  if (!b.frames) return m;
  double f = static_cast<double>(b.frames);
  m.fps = f / b.seconds;
  std::vector<float> v = b.intervalsMs;
  if (!v.empty()) {
    double sum = 0;
    for (float x : v) sum += x;
    m.frameMs = sum / v.size();
    size_t k = static_cast<size_t>(v.size() * 0.95);
    if (k >= v.size()) k = v.size() - 1;
    std::nth_element(v.begin(), v.begin() + k, v.end());
    m.p95Ms = v[k];
  }
  m.procCpuMs = b.procCycles / tscHz * 1000.0 / f;
  m.rtCpuMs = b.rtFrames ? b.rtCycles / tscHz * 1000.0 / b.rtFrames : 0;
  m.periph = b.periphRend / f;
  m.focus = b.focusRend / f;
  m.shadow = b.shadowRend / f;
  m.collectMs = b.collectMs / f;
  m.gpuUtil = b.gpuSamples ? b.gpuSum / b.gpuSamples : -1;
  m.renderCpuMs = b.rtThreadOk ? b.rtThreadCycles / tscHz * 1000.0 / f : -1;
  m.renderBusyPct = b.rtThreadOk && b.seconds > 0 ? b.rtThreadCycles / tscHz / b.seconds * 100.0 : -1;
  m.passMs = b.passTopUs >= 0 ? b.passTopUs / 1000.0 / f : -1;
  m.gbPassMs = b.passGbUs >= 0 ? b.passGbUs / 1000.0 / f : -1;
  return m;
}

// --- frame pacing (GitHub #77): from the frame intervals the A/B already keeps, worked out on the suite thread after the
// last block. Nothing more is taken per frame. ---
// The q quantile by nearest rank, only when at least one frame is slower than it: p99 from 100 frames, p99.9 from 1000;
// -1 with fewer (it would be the worst frame under another name).
inline float PacingQuantile(const std::vector<float>& sorted, double q) {
  const double n = static_cast<double>(sorted.size());
  if (n * (1.0 - q) < 1.0 - 1e-6) return -1;
  return sorted[static_cast<size_t>(std::ceil(n * q - 1e-6)) - 1];
}
struct Pacing {
  size_t frames = 0;
  float worst = -1, p99 = -1, p999 = -1, median = -1;
  size_t late = 0;  // longer than limitMs (0: no limit)
};
inline Pacing PacingOf(std::vector<float> v, double limitMs) {
  Pacing p;
  p.frames = v.size();
  if (v.empty()) return p;
  std::sort(v.begin(), v.end());
  p.worst = v.back();
  p.median = v[v.size() / 2];
  p.p99 = PacingQuantile(v, 0.99);
  p.p999 = PacingQuantile(v, 0.999);
  if (limitMs > 0)
    p.late = static_cast<size_t>(v.end() - std::upper_bound(v.begin(), v.end(), static_cast<float>(limitMs)));
  return p;
}
// The time a frame has, the same for both states: the cap both are held at (the faster one when they differ), else one
// refresh of the headset (the rate the app measured, or the one a cap in one state shows); 0 = not known.
// A frame is late half a refresh after it: 1.5 x the budget at the full rate. At a cap of refresh / N frames come in whole
// refreshes: 1.5 x would lie on a real frame time at / 2 (3 refreshes: jitter would decide) and past the first late one
// at / 3.
struct PacingBudget {
  double ms = 0, lateMs = 0;
  char from[96] = "";
};
inline PacingBudget PacingBudgetOf(const perfgov::Cap& off, const perfgov::Cap& on, int headsetHz) {
  PacingBudget b;
  if (off.fps > 0 && on.fps > 0) {
    const perfgov::Cap& c = on.fps > off.fps ? on : off;
    b.ms = 1000.0 / c.fps, b.lateMs = b.ms + 500.0 / c.hz;
    snprintf(b.from, sizeof(b.from), "the detected cap, %.1f fps = %d Hz / %d", c.fps, c.hz, c.div);
  } else if (headsetHz > 0) {
    b.ms = 1000.0 / headsetHz, b.lateMs = b.ms * 1.5;
    snprintf(b.from, sizeof(b.from), "the headset's %d Hz", headsetHz);
  } else if (off.fps > 0 || on.fps > 0) {
    const perfgov::Cap& c = on.fps > 0 ? on : off;
    b.ms = 1000.0 / c.hz, b.lateMs = b.ms * 1.5;
    snprintf(b.from, sizeof(b.from), "%d Hz, from the cap detected in the %s blocks", c.hz, on.fps > 0 ? "ON" : "OFF");
  }
  return b;
}
constexpr size_t kPacingMinFrames = 1000;  // a state with fewer: its worst frames are chance
inline std::string PacingRow(const char* name, const Pacing& p, const PacingBudget& b) {
  char t[256], q99[24], q999[24], late[64];
  auto ms = [](char (&o)[24], float v) { v < 0 ? snprintf(o, sizeof(o), "too few") : snprintf(o, sizeof(o), "%.1f", v); };
  ms(q99, p.p99), ms(q999, p.p999);
  if (b.ms > 0 && p.frames)
    snprintf(late, sizeof(late), "%zu (%.2f %%)", p.late, 100.0 * p.late / p.frames);
  else
    snprintf(late, sizeof(late), "-");
  snprintf(t, sizeof(t), "    %-10s frames %6zu  worst %7.1f  p99 %7s  p99.9 %7s  late %s", name, p.frames, p.worst, q99, q999, late);
  return t;
}
// The report's pacing part, one string per line (pure: offline tested). frameGen: the frame generation layer is loaded.
inline std::vector<std::string> PacingLines(const std::vector<BenchBlock>& blocks, const perfgov::Cap& offCap,
                                            const perfgov::Cap& onCap, int headsetHz, bool frameGen) {
  std::vector<std::string> out;
  std::vector<float> iv[2];
  for (const auto& b : blocks)
    if (b.frames) iv[b.on].insert(iv[b.on].end(), b.intervalsMs.begin(), b.intervalsMs.end());
  if (iv[0].empty() && iv[1].empty()) return out;
  const PacingBudget bud = PacingBudgetOf(offCap, onCap, headsetHz);
  const double limit = bud.lateMs;
  const Pacing st[2] = {PacingOf(iv[0], limit), PacingOf(iv[1], limit)};
  char t[400];
  if (bud.ms > 0)
    snprintf(t, sizeof(t), "  frame pacing, ms between DCS's frames; late = over %.1f ms, half a refresh past the frame budget of %.1f ms (%s)",
             limit, bud.ms, bud.from);
  else
    snprintf(t, sizeof(t), "  frame pacing, ms between DCS's frames; late frames not counted: no frame budget, the headset's rate "
                           "is not known and no cap was detected");
  out.push_back(t);
  out.push_back(PacingRow("all OFF", st[0], bud));
  out.push_back(PacingRow("all ON", st[1], bud));
  for (size_t i = 0; i < blocks.size(); ++i) {
    if (!blocks[i].frames) continue;
    char name[24];
    snprintf(name, sizeof(name), "%zu %s", i + 1, blocks[i].on ? "ON" : "OFF");
    out.push_back(PacingRow(name, PacingOf(blocks[i].intervalsMs, limit), bud));
  }
  if (st[0].frames < kPacingMinFrames || st[1].frames < kPacingMinFrames) {
    snprintf(t, sizeof(t), "  pacing NOT MEANINGFUL: too few frames (OFF %zu, ON %zu, at least %zu each): the worst frames are chance",
             st[0].frames, st[1].frames, kPacingMinFrames);
    out.push_back(t);
  }
  if ((offCap.fps > 0 && offCap.div > 1) || (onCap.fps > 0 && onCap.div > 1))
    out.push_back("  pacing NOT MEANINGFUL for what you see: DCS runs at a fraction of the headset's rate (frame generation, "
                  "reprojection or a cap); these are DCS's own frames, not the ones the headset shows");
  else if (frameGen)  // loaded for the headset panel alone too: whether it generates is not known here
    out.push_back("  pacing: the frame generation layer is loaded; if it is generating, these are DCS's own frames, not the "
                  "ones the headset shows, and not meaningful for what you see");
  if (limit > 0 && (st[0].median > limit || st[1].median > limit))
    out.push_back("  pacing: more than half the frames are late in one state: the count shows load here, not stutter");
  return out;
}

// A field's change in %: the mean over the ON blocks of each one's change against its OFF neighbours. tooFew: no
// percentage is given.
//  - Fewer than 3 pairs: with 2 the 95 % interval is 12.7 times the standard error, with 1 there is none.
//  - Zero in more than half of a state's blocks: the few others alone would make the figure (#77: 2 of 24 blocks, one
//    pair, -100 %). Zero in every ON block is a real result (the work is gone) and stays.
// A value below 0 was not measured in that block (BlockMetrics) and is left out.
constexpr size_t kMinPairs = 3;
struct FieldChange {
  double off = 0, on = 0;  // means over the state's blocks
  int nOff = 0, nOn = 0;
  std::vector<double> pct;
  bool tooFew = false;
};
inline FieldChange ChangeOf(const std::vector<BenchBlock>& blocks, const std::vector<BlockMetrics>& ms,
                            double BlockMetrics::*ptr) {
  FieldChange c;
  int zero[2] = {};
  auto has = [&](size_t i) { return i < blocks.size() && blocks[i].frames && ms[i].*ptr >= 0; };
  for (size_t i = 0; i < blocks.size(); ++i) {
    if (!has(i)) continue;
    const double v = ms[i].*ptr;
    zero[blocks[i].on] += v == 0;
    (blocks[i].on ? c.on : c.off) += v;
    ++(blocks[i].on ? c.nOn : c.nOff);
    if (!blocks[i].on) continue;
    double base = 0;
    int nb = 0;
    for (const size_t j : {i - 1, i + 1})  // (0 - 1 is past the end)
      if (has(j) && !blocks[j].on) base += ms[j].*ptr, ++nb;
    if (nb && base != 0) c.pct.push_back((v - base / nb) / (base / nb) * 100.0);
  }
  if (c.nOff) c.off /= c.nOff;
  if (c.nOn) c.on /= c.nOn;
  c.tooFew = c.pct.size() < kMinPairs || zero[0] * 2 > c.nOff || (zero[1] * 2 > c.nOn && zero[1] < c.nOn);
  return c;
}

// after: what the A/B left behind, for the last line.
void Summarize(const std::vector<BenchBlock>& blocks, double tscHz, const char* after, const char* what,
               bool wholeFrame = false) {
  std::vector<BlockMetrics> ms;
  for (const auto& b : blocks) ms.push_back(Metrics(b, tscHz));

  perfgov::Cap offCap, onCap;
  {
    std::vector<float> offIv, onIv;
    for (const auto& b : blocks) {
      if (!b.frames) continue;
      std::vector<float>& d = b.on ? onIv : offIv;
      d.insert(d.end(), b.intervalsMs.begin(), b.intervalsMs.end());
    }
    offCap = perfgov::DetectCap(offIv, 1.5, 8.0, 20, perfgov::g_headsetHz);
    onCap = perfgov::DetectCap(onIv, 1.5, 8.0, 20, perfgov::g_headsetHz);
  }
  const double lateMs = PacingBudgetOf(offCap, onCap, perfgov::g_headsetHz).lateMs;

  SYSTEMTIME st;
  GetLocalTime(&st);
  wchar_t name[64];
  swprintf_s(name, L"bench_%04d%02d%02d_%02d%02d%02d.csv", st.wYear, st.wMonth, st.wDay, st.wHour,
             st.wMinute, st.wSecond);
  FILE* csv = nullptr;
  _wfopen_s(&csv, (g_dir + name).c_str(), L"w");
  if (csv) {
    fprintf(csv,
            "block,on,seconds,frames,fps,frame_ms,p95_ms,process_cpu_ms_per_frame,"
            "collect_thread_cpu_ms_per_frame,collect_ms,periph_renderables,focus_renderables,gpu_util,"
            "render_thread_cpu_ms_per_frame,render_thread_busy_pct,pass_ms_per_frame,gbuffer_pass_ms_per_frame,"
            "worst_ms,p99_ms,p999_ms,late_frames,late_over_ms\n");
    for (size_t i = 0; i < blocks.size(); ++i) {
      const BlockMetrics& m = ms[i];
      fprintf(csv, "%zu,%d,%.2f,%llu,%.2f,%.3f,%.3f,%.3f,%.3f,%.3f,%.0f,%.0f,%.1f,%.3f,%.1f,%.3f,%.3f", i,
              blocks[i].on ? 1 : 0, blocks[i].seconds,
              static_cast<unsigned long long>(blocks[i].frames), m.fps, m.frameMs, m.p95Ms,
              m.procCpuMs, m.rtCpuMs, m.collectMs, m.periph, m.focus, m.gpuUtil, m.renderCpuMs, m.renderBusyPct,
              m.passMs, m.gbPassMs);
      // Frame pacing, at the end so that the columns before keep their places; empty = not given.
      const Pacing p = blocks[i].frames ? PacingOf(blocks[i].intervalsMs, lateMs) : Pacing{};
      for (const float v : {p.worst, p.p99, p.p999}) v < 0 ? fprintf(csv, ",") : fprintf(csv, ",%.3f", v);
      p.frames && lateMs > 0 ? fprintf(csv, ",%zu,%.3f\n", p.late, lateMs) : fprintf(csv, ",,\n");
    }
    fclose(csv);
  }

  // Each ON block is compared with the mean of its OFF neighbours, which
  // cancels slow drift (heat, streaming, scene changes).
  struct Field {
    const char* name;
    double BlockMetrics::*ptr;
    bool optional;  // measurement kit: not taken in every A/B (a field no block measured, -1, is left out)
    bool quadOnly = false;  // a quad-view figure: left out of a whole-frame (stereo) comparison
  };
  const Field fields[] = {{"fps", &BlockMetrics::fps, false},
                          {"frame_ms", &BlockMetrics::frameMs, false},
                          {"p95_frame_ms", &BlockMetrics::p95Ms, false},
                          {"process_cpu_ms/frame", &BlockMetrics::procCpuMs, false},
                          {"collect_thread_cpu_ms/frame", &BlockMetrics::rtCpuMs, false},
                          {"collect_ms/frame", &BlockMetrics::collectMs, false},
                          {"periph_renderables", &BlockMetrics::periph, false, true},
                          {"focus_renderables", &BlockMetrics::focus, false, true},
                          {"shadow_renderables", &BlockMetrics::shadow, false, true},
                          {"gpu_util_%", &BlockMetrics::gpuUtil, false},
                          {"render_thread_cpu_ms/frame", &BlockMetrics::renderCpuMs, true},
                          {"render_thread_busy_%", &BlockMetrics::renderBusyPct, true},
                          {"pass_ms/frame", &BlockMetrics::passMs, true},
                          {"gbuffer_pass_ms/frame", &BlockMetrics::gbPassMs, true}};
  Log("==== BENCH RESULT: %s (%zu blocks, file %ls) ====", what, blocks.size(), name);
  if (wholeFrame)
    Log("NOTE: stereo runtime (no quad views): this is a whole-frame comparison (fps, frame time, process and "
        "render-thread CPU per frame); the per-view figures are left out");
  // R30: a frame-rate cap in both states (VD/SteamVR at refresh/N with SSW or a cap) pins fps: say so first.
  {
    if (offCap.fps > 0 && onCap.fps > 0) {
      if (offCap == onCap)
        Log("NOTE: frame rate was locked at %.1f fps (refresh %d Hz / %d) in both OFF and ON blocks; fps cannot show "
            "CPU gains in this run. Compare process_cpu_ms/frame and render-thread busy instead, or disable SSW / the "
            "frame cap for the test",
            onCap.fps, onCap.hz, onCap.div);
      else
        Log("NOTE: frame rate was locked in both states (OFF %.1f fps = %d/%d, ON %.1f fps = %d/%d); fps differences "
            "are cap steps, not gains. Compare process_cpu_ms/frame and render-thread busy instead, or disable SSW / "
            "the frame cap for the test",
            offCap.fps, offCap.hz, offCap.div, onCap.fps, onCap.hz, onCap.div);
    }
  }
  {
    std::string empty;
    for (size_t i = 0; i < blocks.size(); ++i)
      if (!blocks[i].frames)
        empty += (empty.empty() ? "" : ", ") + std::to_string(i + 1) + (blocks[i].on ? " (ON)" : " (OFF)");
    if (!empty.empty())
      Log("NOTE: no frames counted in block %s of %zu: left out of every figure below (blocks count from 1 here, from 0 "
          "in the csv file)",
          empty.c_str(), blocks.size());
  }
  Log("NOTE: OFF and ON are means over all blocks; change is the mean of each ON block's own change against the OFF "
      "blocks next to it, which takes out slow drift. The two can differ, even in sign");
  for (const Field& fd : fields) {
    if (wholeFrame && fd.quadOnly) continue;
    const FieldChange fc = ChangeOf(blocks, ms, fd.ptr);
    if (!fc.nOff && !fc.nOn) continue;  // measured in no block
    const std::vector<double>& diffsPct = fc.pct;
    if (fc.tooFew) {  // not the form of a figure: the readers then have no row for it
      Log("  %-28s OFF %9.3f  ON %9.3f  change  too few values (pairs: %zu)", fd.name, fc.off, fc.on, diffsPct.size());
      continue;
    }
    double mean = 0, sd = 0;
    for (double d : diffsPct) mean += d;
    mean /= diffsPct.size();
    for (double d : diffsPct) sd += (d - mean) * (d - mean);
    sd = std::sqrt(sd / (diffsPct.size() - 1));
    // 95% interval with Student's t for n-1 degrees of freedom (short runs
    // have few pairs, so a fixed t would overstate the confidence).
    static const double kT95[] = {0, 12.71, 4.30, 3.18, 2.78, 2.57, 2.45, 2.36, 2.31, 2.26, 2.23, 2.20, 2.18};
    const size_t dof = diffsPct.size() - 1;
    double t95 = dof < sizeof(kT95) / sizeof(kT95[0]) ? kT95[dof] : 2.10;
    const double ci = t95 * sd / std::sqrt(static_cast<double>(diffsPct.size()));
    const bool significant = std::fabs(mean) > ci;
    Log("  %-28s OFF %9.3f  ON %9.3f  change %+6.2f%% +/- %.2f%% %s", fd.name, fc.off, fc.on, mean, ci,
        significant ? "(significant)" : "(within noise)");
  }
  const bool frameGen = GetModuleHandleW(L"XR_APILAYER_XRFrameBridge_diagnostic.dll") != nullptr;
  for (const std::string& l : PacingLines(blocks, offCap, onCap, perfgov::g_headsetHz, frameGen)) Log("%s", l.c_str());
  Log("==== end of bench: %s ====", after);
}

std::atomic<int> g_benchActiveMode{0};  // read by SetBenchVariant
// Optional per-block callbacks (suite thread), set by a mode's phase around
// RunBenchmark: after the settle time, right before a block records; after it
// recorded (valid = not discarded).
void (*g_benchBlockBegin)(bool on) = nullptr;
void (*g_benchBlockEnd)(bool on, bool valid) = nullptr;
// The engine shader cache prewarm held for the whole A/B, both arms (set by main/wiring.inc, after shadow_inst.h):
// its compiles would otherwise run in the ON blocks only (the kill switch parks them), and read as the engine's cost.
void (*g_benchHoldPrewarm)(bool hold) = nullptr;

// Blocks until done. mode: 0 = exclusion OFF/ON, 1 = collect threads.
// Returns false if aborted.
bool RunBenchmark(int mode, bool beeps) {
  g_benchActiveMode = mode;
  gpu::Init();
  const int blocks = std::max(4, g_cfg.benchBlocks & ~1);
  const int blockMs = std::max(2000, g_cfg.benchBlockSec * 1000);
  const int settleMs = std::min(blockMs / 2, std::max(0, static_cast<int>(g_cfg.benchSettleSec * 1000)));
  const bool restoreOn = g_enabled.load();
  // R77: the kill switch (Alt+Shift+F11) as the user left it: mode 11 switches it per block and used to end with
  // everything ON, so a user who had switched the engine OFF found it ON and their next toggle turned it OFF.
  const bool engineWasOff = g_engineOff.load();
  g_benchAbort = g_stop.load() || g_collectMissing.load();  // a fault latch (worker died) stays an abort
  if (mode >= 2) {
    g_enabled = restoreOn;
    Log(mode == 2   ? "bench: mode shader time cache, OFF = real timer per draw, ON = cached"
        : mode == 3 ? "bench: mode culling partition, OFF = DCS default, ON = 16 parse tasks"
        : mode == 4 ? "bench: mode render thread isolation, OFF = DCS scheduling, ON = own core + high priority"
        : mode == 5 ? "bench: mode timer resolution, OFF = system default, ON = 0.5 ms"
        : mode == 6 ? "bench: mode D3D11 filter, OFF = all calls forwarded, ON = redundant calls skipped"
        : mode == 7 ? "bench: mode D3D11 filter end to end, OFF = no hooks installed, ON = filter"
        : mode == 8 ? "bench: mode shadow casters, OFF = DCS culling, ON = tightened"
        : mode == 9 ? "bench: mode allocator slabs, OFF = DCS allocator (locked), ON = per-thread slabs"
        : mode == 10 ? "bench: mode texture streaming dedupe, OFF = every request, ON = repeats within 1 ms skipped"
        : mode == 11 ? "bench: mode all engine optimizations, OFF = parts off, module loaded, ON = as configured"
        : mode == 12 ? "bench: mode triangle counter, OFF = locked add, ON = plain add"
        : mode == 13 ? "bench: mode FX constant buffer, OFF = every set, ON = same buffer skipped"
        : mode == 14 ? "bench: mode micro, OFF = both off, ON = constant buffer skip + plain triangle counter"
        : mode == 15 ? "bench: mode cost weights, OFF = DCS weights, ON = measured per-object cost"
        : mode == 16 ? "bench: mode constant-buffer upload, OFF = every upload, ON = identical uploads skipped"
        : mode == 17 ? "bench: mode pacer, OFF = PAUSE spin, ON = MWAITX wait"
        : mode == 18 ? "bench: mode frame heap, OFF = shared cursor, ON = per-thread slabs"
        : mode == 19 ? "bench: mode shadow texture skip, OFF = every texture set, ON = sets no shadow pass reads skipped"
        : mode == 20 ? "bench: mode texture dedupe table, OFF = previous 24-byte entries, ON = 16-byte entries"
        : mode == 21 ? "bench: mode big model pages, OFF = stock 63.5 KB pages, ON = big pages"
        : mode == 25 ? "bench: mode shadow batching plans, OFF = planned on the render thread, ON = planner threads"
        : mode == 26 ? "bench: mode direct upload, OFF = stock memcpy upload, ON = model data written into mapped pages"
        : mode == 27 ? "bench: mode split-path D3D11 state filter, OFF = stock (no patch or hook), ON = redundant state calls skipped at the dx11backend sites"
        : mode == 28 ? "bench: mode shadow recorder, OFF = DCS draws every caster, ON = recorded casters from a worker's command list"
        : mode == 29 ? "bench: mode g-buffer recorder, OFF = DCS draws every item, ON = recorded G-buffer draws from command lists"
        : mode == 30 ? "bench: mode pass flush, OFF = no Flush, ON = Flush at the configured pass boundaries"
        : mode == 31 ? "bench: mode setShaderResources tail trim, OFF = stock call sites, ON = identical tail not rebound"
        : mode == 32 ? "bench: mode periphery-only instancer LOD (LOSSY), OFF = stock tables, ON = scaled tables in the peripheral views"
        : mode == 33 ? "bench: mode terrain prefetch fix, OFF = observe (every call to the kernel), ON = repeats within WindowMs skipped"
        : mode == 34 ? "bench: mode prefetch repeat table, OFF = 2^16 entries, ON = [Prefetch] TableBits (measurement kit, R41 p95 check)"
        : mode == 35 ? "bench: mode g-buffer recorder cockpit part, OFF = recorder without cockpit items, ON = with them (measurement kit, R24 re-test)"
        : mode == 36 ? "bench: mode FX Apply repeat skip, OFF = stock Apply (hook out), ON = lean Apply on identical repeats"
                    : "bench: mode shadow instancing, OFF = one draw per caster, ON = one instanced draw per group");
  }
  if (mode == 1) {
    g_enabled = restoreOn;  // exclusion stays as it was; the variant is the thread count
    Log("bench: mode threads, OFF = DCS default, ON = %d collect threads", g_cfg.benchThreadsB);
  }
  Log("bench: start, %d blocks x %d s (settle %.1f s), alternating OFF/ON", blocks, blockMs / 1000,
      settleMs / 1000.0);
  if (blocks < 8)
    Log("bench: [Bench] Blocks under 8: one discarded block, or 4 blocks, leave fewer than %zu pairs and the report then "
        "gives no percentages", kMinPairs);
  if (beeps) {
    Chime(800, 100);
    Chime(1200, 100);
  }

  LARGE_INTEGER q0;
  QueryPerformanceCounter(&q0);
  uint64_t tsc0 = __rdtsc();
  std::vector<BenchBlock> done;
  int zeroQuad = 0;  // consecutive focused blocks without a quad-view frame
  // The stereo fallback: decided by the first block that counted (not discarded): no quad-view frame in it but whole
  // frames drawn -> every block is compared on whole frames. Quad views found there: the quad-view bench as before.
  bool decided = false, wholeFrame = false;
  const uint64_t frames0 = perfgov::g_frames.load();
  // Measurement kit: the render thread's handle for its cycle count (0 / nullptr: not known, column left out).
  const DWORD rtTid = BenchRenderTid();
  HANDLE rtThread = rtTid ? OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, rtTid) : nullptr;
  {
    std::lock_guard<std::mutex> lock(g_bench.mutex);
    g_bench.lastWholeQpc = 0;  // no interval across two benches
    g_bench.lastFrameQpc = 0;  // (the settle before the first block notes the first frame again)
  }
  if (g_benchHoldPrewarm) g_benchHoldPrewarm(true);
  g_benchRunning = true;
  for (int i = 0; i < blocks && !g_benchAbort; ++i) {
    bool on = (i % 2) == 1;
    SetBenchVariant(on);
    Sleep(settleMs);
    if (g_benchBlockBegin) g_benchBlockBegin(on);
    uint64_t losses0 = g_focusLosses.load();
    bool focusedAtStart = g_xrFocused.load();
    LARGE_INTEGER a, b;
    uint64_t pc0;
    ULONG64 rt0 = 0;
    const bool rtOk0 = rtThread && QueryThreadCycleTime(rtThread, &rt0);
    if (g_cfg.benchPassMs) BenchPassBegin();
    {
      std::lock_guard<std::mutex> lock(g_bench.mutex);
      g_bench.cur = BenchBlock{};
      g_bench.cur.on = on;
      g_bench.cur.intervalsMs.reserve(1024);
      g_bench.recording = true;
      QueryPerformanceCounter(&a);
      pc0 = ProcessCycles();
    }
    for (int t = 0; t < blockMs - settleMs && !g_benchAbort; t += 50) {
      Sleep(50);
      if (t % 250 == 0) {
        int u = gpu::Utilization();
        if (u >= 0) {
          std::lock_guard<std::mutex> lock(g_bench.mutex);
          g_bench.cur.gpuSum += u;
          g_bench.cur.gpuSamples++;
        }
      }
    }
    BenchBlock blk;
    {
      std::lock_guard<std::mutex> lock(g_bench.mutex);
      g_bench.recording = false;
      QueryPerformanceCounter(&b);
      g_bench.cur.procCycles = ProcessCycles() - pc0;
      g_bench.cur.seconds = (b.QuadPart - a.QuadPart) * g_qpcToUs / 1e6;
      blk = std::move(g_bench.cur);
    }
    {
      ULONG64 rt1 = 0;
      if (rtOk0 && QueryThreadCycleTime(rtThread, &rt1) && rt1 >= rt0) {
        blk.rtThreadCycles = rt1 - rt0;
        blk.rtThreadOk = true;
      }
      if (g_cfg.benchPassMs) BenchPassEnd(&blk.passTopUs, &blk.passGbUs);
    }
    if (!focusedAtStart || g_focusLosses.load() != losses0 || !g_xrFocused.load()) {
      Log("bench: block %d/%d discarded (OpenXR session not FOCUSED)", i + 1, blocks);
      blk.frames = 0;
    } else if (!decided && (blk.frames || blk.wholeFrames)) {
      decided = true;
      wholeFrame = !blk.frames;
      if (wholeFrame) {
        Log("bench: no quad-view frame in the first block (%d views per frame): stereo runtime, comparing whole "
            "frames",
            perfgov::g_views.load());
        UseWholeFrames(blk);
      }
    } else if (wholeFrame) {
      UseWholeFrames(blk);
    } else if (!blk.frames && ++zeroQuad >= 2 && !g_benchAbort) {
      // R30 L8: focused, but no frame was classified as quad views: nothing to compare.
      const int views = perfgov::g_views.load(), pairs = perfgov::g_pairs.load();
      const uint64_t all = perfgov::g_frames.load() - frames0;
      Log("bench: 0 quad-view frames in 2 blocks while %llu frames were drawn: this A/B bench counts only frames "
          "with recognised quad views (a focus and a peripheral view per eye); the runtime shows %d views per frame "
          "(%d focus/peripheral pairs)%s. Stopped: nothing to compare. Use the kill switch (Alt+Shift+F11) and the "
          "perf: lines instead",
          static_cast<unsigned long long>(all), views, pairs,
          views >= 0 && views < 4 ? " (stereo)" : views < 0 ? " (no frame classified)" : "");
      g_benchAbort = true;
    } else if (blk.frames) {
      zeroQuad = 0;
    }
    if (g_benchBlockEnd) g_benchBlockEnd(on, blk.frames != 0);
    Log("bench: block %d/%d %s frames=%llu", i + 1, blocks, on ? "ON " : "OFF",
        static_cast<unsigned long long>(blk.frames));
    done.push_back(std::move(blk));
  }
  g_benchRunning = false;
  if (g_benchHoldPrewarm) g_benchHoldPrewarm(false);
  if (rtThread) CloseHandle(rtThread);
  LARGE_INTEGER q1;
  QueryPerformanceCounter(&q1);
  double tscHz = (__rdtsc() - tsc0) / ((q1.QuadPart - q0.QuadPart) * g_qpcToUs / 1e6);
  SetBenchVariant(false);
  g_enabled = restoreOn;
  if (mode == 2) ApplyTimerConfig();  // back to the configured state
  if (mode == 3) g_partitionBoost = g_cfg.partitionBoost && !g_engineOff.load();
  if (mode == 5) SetTimerResolution(g_cfg.fineTimer);
  if (mode == 8) g_shadowTight = g_cfg.shadowTight;
  if (mode == 9) g_allocSlabsOn = g_cfg.allocSlabs && !g_engineOff.load();
  if (mode == 10) {
    g_texDedupeOn = g_cfg.texDedupe && !g_engineOff.load();
    ApplyTextureHook();
  }
  if (mode == 11) {
    BenchSetEngineOff(engineWasOff);
    if (engineWasOff) Log("bench: engine optimizations left OFF (the kill switch as before the A/B)");
  }
  if (mode == 18) g_frameHeapOn = g_cfg.frameHeapSlabs && !g_engineOff.load();
  if (mode == 20) BenchUseCompactTexTable(true);
  if (mode == 21) ApplyBigPages(g_cfg.bigPages && !g_engineOff.load());
  if (mode == 22 || mode == 25) ApplyShadowBatch();
  if (mode == 24) ApplyParUpload(g_cfg.parUpload && !g_engineOff.load());
  if (mode == 26) ApplyDirectUpload(g_cfg.directUpload && !g_engineOff.load());
  if (mode == 27) ApplySplitFilter(g_cfg.splitFilter && !g_engineOff.load());
  if (mode == 28) ApplyShadowRecorder();
  if (mode == 29) ApplyGBufferRecorder();
  if (mode == 30) ApplyPassFlush();
  if (mode == 31) ApplySrvTailTrim(g_cfg.srvTailTrim && !g_engineOff.load());
  if (mode == 33 || mode == 34) ApplyPrefetch();
  if (mode == 35) ApplyGBufferRecorder();
  if (mode == 36) FxApplySkipBenchEnd();  // A3: the configured state back
  if (mode == 23) ApplyGBufferBatch();
  if (mode == 19) {
    g_shadowTexSkipOn = g_cfg.shadowTexSkip && !g_engineOff.load();
    ApplyShadowTexSkip();
  }
  if (mode == 17) {
    g_pacerLowPowerOn = g_cfg.pacerLowPower && !g_engineOff.load();
    ApplyPacer();
  }
  if (mode == 16) g_cbUploadSkipOn = g_cfg.cbUploadSkip && !g_engineOff.load();
  if (mode == 15) g_costWeightsOn = g_cfg.costWeights && !g_engineOff.load();
  if (mode == 14) {
    g_cbSkipOn = g_cfg.cbSkip && !g_engineOff.load();
    ApplyCbSkip();
    g_triPlainOn = g_cfg.triPlain && !g_engineOff.load();
    ApplyTriCounter();
  }
  if (mode == 13) {
    g_cbSkipOn = g_cfg.cbSkip && !g_engineOff.load();
    ApplyCbSkip();
  }
  if (mode == 12) {
    g_triPlainOn = g_cfg.triPlain && !g_engineOff.load();
    ApplyTriCounter();
  }
  if (mode == 6 || mode == 7) g_d3dMode = g_cfg.d3dFilter ? 1 : 0;
  if (mode == 7) RestoreD3dHooks();
  if (g_benchAbort) {
    Log("bench: aborted");
    Chime(300, 300);
    return false;
  }
  Log("bench: TSC %.0f MHz", tscHz / 1e6);
  Summarize(done, tscHz,
            mode == 0    ? (restoreOn ? "the peripheral exclusion is ON again, as before the test"
                                      : "the peripheral exclusion is OFF again, as before the test")
            : mode == 11 ? (g_engineOff.load() ? "the engine optimizations stay OFF, as before the test"
                                               : "the engine optimizations are ON again as configured")
            : mode == 1 || mode == 4 || mode == 32 ? "the tested part is off again"  // tests only, no setting of their own
            : g_engineOff.load() ? "the tested part is back as it was, the engine optimizations OFF"
                                 : "the tested part is back as configured",
            mode == 1   ? "collect threads (OFF = DCS default, ON = ThreadsB)"
            : mode == 2 ? "shader time cache OFF/ON"
            : mode == 3 ? "culling partition 12 -> 16 tasks"
            : mode == 4 ? "render thread isolation"
            : mode == 5 ? "system timer resolution 0.5 ms"
            : mode == 6 ? "skip redundant D3D11 state calls"
            : mode == 7 ? "D3D11 filter end to end (OFF = no hooks)"
            : mode == 8 ? "tighter shadow caster culling"
            : mode == 9 ? "per-thread slabs for the model data allocator"
            : mode == 10 ? "skip repeated texture streaming requests within 1 ms"
            : mode == 11 ? "all engine optimizations vs parts off, module loaded"
            : mode == 12 ? "plain add on the triangle statistics counter"
            : mode == 13 ? "skip setting the same FX constant buffer again"
            : mode == 14 ? "micro: constant buffer skip + plain triangle counter"
            : mode == 15 ? "culling partition weighted by measured cost"
            : mode == 16 ? "skip identical constant-buffer uploads"
            : mode == 17 ? "Main-thread pacer wait with MWAITX"
            : mode == 18 ? "per-thread slabs for the edCore frame heap"
            : mode == 19 ? "skip shadow-caster texture sets no shadow pass reads"
            : mode == 20 ? "texture dedupe: 16-byte table vs previous 24-byte table"
            : mode == 21 ? "big model data pages"
            : mode == 22 ? "shadow caster instancing"
            : mode == 24 ? "parallel copy for large structured-buffer uploads"
            : mode == 23 ? "g-buffer instancing"
            : mode == 25 ? "shadow batching plans on planner threads"
            : mode == 26 ? "direct upload into mapped GPU pages"
            : mode == 27 ? "split-path D3D11 state filter"
            : mode == 28 ? "shadow recorder (R17 S3)"
            : mode == 29 ? "g-buffer recorder (R18 S3)"
            : mode == 30 ? "Flush at pass boundaries (R20 h)"
            : mode == 31 ? "setShaderResources identical-tail trim (R15 F2)"
            : mode == 32 ? "periphery-only instancer LOD (R26 13, LOSSY)"
            : mode == 33 ? "terrain prefetch fix (observe vs skip)"
            : mode == 34 ? "prefetch repeat table 2^16 vs TableBits (R41 p95)"
            : mode == 35 ? "g-buffer recorder cockpit part (R24)"
            : mode == 36 ? "FX Apply repeat skip (A3, lean Apply)"
                        : "peripheral exclusion OFF/ON",
            wholeFrame);
  if (beeps)
    for (int k = 0; k < 3; ++k) Chime(1500, 90);
  return true;
}
