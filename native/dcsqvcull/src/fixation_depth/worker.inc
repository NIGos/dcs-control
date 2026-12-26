// The worker thread: a sample's summary and its publication
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Worker (summary + publication)
// ---------------------------------------------------------------------------

struct Job {
  Slot meta;  // staging/queries not used
  int kind = 0;  // 0 cone (DepthIn), 1 grid (DepthGrid)
  bool gpu = false;
  std::vector<float> data;
  double latency = 0;
  double gpuUs = -1;
};
std::mutex g_jobMutex;
std::condition_variable g_jobCv;
std::vector<Job> g_jobs;
// R60: jobs queued and jobs finished (processed, or dropped from a full queue): equal once the worker is idle (tests
// wait for that instead of a fixed time after the queue emptied).
std::atomic<uint64_t> g_jobsQueued{0}, g_jobsDone{0};
// A pointer (never destroyed at process exit): a joinable std::thread static destructed by the CRT at ExitProcess
// calls std::terminate, which left DCS.exe lingering at quit (user report). Joined at the stop below.
std::thread* g_worker = nullptr;
std::atomic<bool> g_workerStop{false};
int g_mismatchStreak = 0;  // worker only
// R91 (R90 phase 2, M4): the per-frame readback copies (Poll, PollGrid) reuse their buffers: the render thread takes
// one from this pool (empty: a new one), the worker gives it back after the job. Without it every frame allocated
// and freed one or two vectors (a cone readback ~36 KB, the grid ~16 KB) across the two threads.
std::mutex g_poolMutex;
std::vector<std::vector<float>> g_dataPool;  // under g_poolMutex; at most kDataPoolMax
constexpr size_t kDataPoolMax = 8;
std::atomic<uint64_t> g_poolReuses{0}, g_poolNew{0};
std::vector<float> TakeData() {
  {
    std::lock_guard<std::mutex> lock(g_poolMutex);
    if (!g_dataPool.empty()) {
      std::vector<float> v = std::move(g_dataPool.back());
      g_dataPool.pop_back();
      g_poolReuses++;
      return v;
    }
  }
  g_poolNew++;
  return std::vector<float>();
}
void GiveData(std::vector<float>&& v) {
  if (!v.capacity()) return;
  v.clear();
  std::lock_guard<std::mutex> lock(g_poolMutex);
  if (g_dataPool.size() < kDataPoolMax) g_dataPool.push_back(std::move(v));
}

void Publish(const DepthIn& d) {
  void* v = g_depthView.load();
  if (v) SeqWrite(v, d);
  g_published++;
  if (d.flags & kDepthValid) g_publishedValid++;
}

void WriteDump(const Job& j, const Window& w) {
  std::wstring dir = g_dumpDir;
  if (dir.empty()) return;
  wchar_t name[64];
  swprintf_s(name, L"fixdepth_%llu.pgm", static_cast<unsigned long long>(j.meta.frame));
  FILE* f = nullptr;
  if (_wfopen_s(&f, (dir + name).c_str(), L"wb") || !f) return;
  fprintf(f, "P5\n%d %d\n255\n", w.G, w.G);
  const Proj p = ParseProj(w.P);
  for (int k = 0; k < w.G * w.G; ++k) {
    const float raw = w.samples[k];
    uint8_t px = 0;
    if (raw >= 0 && p.ok) {
      const double fwd = ForwardDist(p, w.vp.maxD != w.vp.minD ? (raw - w.vp.minD) / (w.vp.maxD - w.vp.minD) : raw);
      const double m = std::min(fwd, kHistMaxM);
      px = static_cast<uint8_t>(std::clamp(255.0 * std::log(std::max(m, kHistMinM) / kHistMinM) /
                                               std::log(kHistMaxM / kHistMinM), 1.0, 255.0));
    }
    fputc(px, f);
  }
  fclose(f);
  float lo = 1e30f, hi = -1e30f;
  for (int k = 0; k < w.G * w.G; ++k)
    if (w.samples[k] >= 0) lo = std::min(lo, w.samples[k]), hi = std::max(hi, w.samples[k]);
  const float c = w.samples[w.half * w.G + w.half];
  Log("fixation depth: dump gProj rows %+.4g %+.4g %+.4g %+.4g | %+.4g %+.4g %+.4g %+.4g | %+.4g %+.4g %+.4g %+.4g | "
      "%+.4g %+.4g %+.4g %+.4g; centre texel %d,%d raw %.6g, raw range %.6g..%.6g",
      w.P[0], w.P[1], w.P[2], w.P[3], w.P[4], w.P[5], w.P[6], w.P[7], w.P[8], w.P[9], w.P[10], w.P[11], w.P[12],
      w.P[13], w.P[14], w.P[15], w.cx, w.cy, c, lo, hi);
  Log("fixation depth: window dump %ls%ls (%dx%d, stride %d, log range 0.2 m black .. 20 km white, 0 = outside)",
      dir.c_str(), name, w.G, w.G, w.stride);
}

void ProcessGrid(const Job& j) {
  DepthGrid g{};
  if (j.gpu && j.data.size() >= static_cast<size_t>(kGridWords)) {
    g = BuildGrid(reinterpret_cast<const uint32_t*>(j.data.data()), j.meta.gaze.displayTime, j.meta.view,
                  j.meta.afterWater);
  } else {
    g.displayTime = j.meta.gaze.displayTime;
    g.view = j.meta.view;
    g.w = g.h = kGridN;
  }
  if (void* v = g_gridView.load()) SeqWrite(v, g);
  g_gridPublished++;
  if (g.flags & kDepthValid) g_gridValid++;
  std::lock_guard<std::mutex> lock(g_statMutex);
  if (j.gpuUs >= 0) {
    g_gridUsSum += j.gpuUs;
    g_gridUsMax = std::max(g_gridUsMax, j.gpuUs);
    ++g_gridUsN;
  }
  g_gridCpuUsSum += j.meta.cpuUs;
  ++g_gridCpuN;
}

void ProcessJob(const Job& j) {
  if (j.kind == 1) {
    ProcessGrid(j);
    return;
  }
  DepthIn d{};
  d.displayTime = j.meta.gaze.displayTime;
  d.view = j.meta.view;
  d.coneDeg = static_cast<float>(j.meta.coneDeg);
  d.latencyFrames = static_cast<float>(j.latency);
  if (j.gpu && j.data.size() >= static_cast<size_t>(kHeader) + 2 * static_cast<size_t>(j.meta.G) * j.meta.G) {
    Window w;
    memcpy(w.P, j.data.data(), sizeof(w.P));
    w.cx = static_cast<int>(j.data[16]);
    w.cy = static_cast<int>(j.data[17]);
    w.G = j.meta.G;
    w.half = j.meta.half;
    w.stride = j.meta.stride;
    w.vp = j.meta.vp;
    w.gx = j.meta.gx;
    w.gy = j.meta.gy;
    w.samples = j.data.data() + kHeader;
    w.stencil = j.data.data() + kHeader + static_cast<size_t>(w.G) * w.G;
    const Summary s = Summarize(w, j.meta.coneDeg, j.meta.ringDeg);
    const Proj pr = ParseProj(w.P);
    if (!pr.ok) g_badProj++;
    bool ok = s.valid;
    Match m;
    if (pr.ok) {
      const int fi = j.meta.rank & 7;
      for (int k = 0; k < 4; ++k) g_dcsFov[fi][k] = static_cast<float>(s.dcsFov[k]);
      g_haveDcsFov[fi] = true;
      m = MatchFov(j.meta.gaze, s.dcsFov);
      if (m.best < 0) {
        g_noMatch++;
      } else if (m.decisive && m.best != static_cast<int>(j.meta.view) && j.meta.hmdMode &&
                 (LocatedViewHasFov(j.meta.view, s.dcsFov, m.convention) == 1 ||
                  SubmittedViewHasFov(j.meta.view, s.dcsFov, m.convention))) {
        // (Submitted: with Pimax's own Quad Views DCS moves the focus FOVs itself. At one head angle the left one is
        // the right one at rest; the offset went to -1 for ~4 frames there and they had no mask and no symbols.)
        // #64 round 5: DCS locates the next frame's views (its simulation thread) while the render thread draws
        // this one, so the GazeOut read at the run can be the next frame's; in a fast head turn its focus FOVs move
        // and the run seemed to match the other focus view. The FOV of view `view` that DCS itself located for a
        // recent frame is the run's: no mismatch, no retarget (before, 3 in a row set the HMD offset to -1 for
        // ~4 frames, and the cockpit mask, far depth and the other HMD consumers skipped those frames).
        // REVIEW_R3 #3, the limit: DCS's located views come from the cockpit mask's xrLocateViews ring, which records
        // only while the mask export runs with a reader (frame generation with OFXR). Without it (Depth boost, far depth
        // or cockpit ipd alone) LocatedViewHasFov returns -1 and the rule before applies: a burst of mismatches in a fast
        // head turn can still retarget for a few frames there. Recording the ring for them too would install the mask's
        // xrEndFrame / xrLocateViews hooks without the export: not a small or exact change, so not done.
        // REVIEW_R3 #7: the sample stays valid (`ok` unchanged), although its window was placed with the GazeOut of
        // another frame (N + 1): about one frame of focus motion (~0.004 of tangent, ~0.25 deg), negligible for the
        // fixation depth. Before round 5 a mismatch made the sample invalid.
        g_matchOk++;
        g_mismatchLocated++;
        g_mismatchStreak = 0;
      } else if (m.decisive && m.best != static_cast<int>(j.meta.view)) {
        g_mismatch++;
        ok = false;
        if (!g_verify.load() && ++g_mismatchStreak >= 3) {
          g_mismatchStreak = 0;
          g_retarget++;
          if (j.meta.hmdMode) {
            // HMD view index = GazeOut view index + offset (0 when, as
            // measured, DCS renders the views in GazeOut order).
            const int off = std::clamp(j.meta.rank - m.best, -3, 3);
            g_hmdOffset = off;
            Log("fixation depth: HMD view %d matches GazeOut view %d, not %u; HMD index offset now %d", j.meta.rank,
                m.best, j.meta.view, off);
          } else {
            g_targetK = g_targetK.load() ^ 1;
            Log("fixation depth: the sampled run matches GazeOut view %d, not %u; switching to the other eye's run "
                "(rank %d)",
                m.best, j.meta.view, g_targetK.load());
          }
        }
      } else {
        g_matchOk++;
        g_mismatchStreak = 0;
      }
    }
    if (g_verify.load() && j.meta.rank >= 0 && j.meta.rank < 16) {
      std::lock_guard<std::mutex> lock(g_statMutex);
      RankInfo& r = g_rank[j.meta.rank];
      r.w = j.meta.w;
      r.h = j.meta.h;
      r.best = m.best;
      for (int k = 0; k < 4; ++k) r.fov[k] = s.dcsFov[k];
      r.median = s.medianM;
      r.nearShare = s.nearShare;
      // Camera position along its own right axis (eye separation sign).
      r.camX = static_cast<double>(j.data[20]) * j.data[23] + static_cast<double>(j.data[21]) * j.data[24] +
               static_cast<double>(j.data[22]) * j.data[25];
      ++r.dcsSamples;
    }
    if (g_dumpWanted.exchange(false)) WriteDump(j, w);
    if (s.valid && s.water > 0) g_waterFrames++;
    if (s.valid) {
      d.nearShare = s.nearShare;
      d.farShare = s.farShare;
      d.edgeNearShare = s.edgeNearShare;
      d.edgeFarShare = s.edgeFarShare;
      d.medianM = s.medianM;
      g_lastMedianM.store(s.medianM, std::memory_order_relaxed);
      d.nearestM = s.nearestM;
      d.farMedianM = s.farMedianM;
      memcpy(d.histogram, s.hist, sizeof(d.histogram));
    }
    d.flags = (ok ? kDepthValid : 0) | (pr.ok && pr.reverse ? kDepthReverseZ : 0) |
              (j.meta.wantFocus ? kDepthFocus : 0) | (s.valid && s.water > 0 ? kDepthWater : 0) |
              (j.meta.afterWater ? kDepthWaterPass : 0) | (j.meta.periphery ? kDepthPeriphery : 0);
    std::lock_guard<std::mutex> lock(g_statMutex);
    if (j.gpuUs >= 0) {
      g_gpuUsSum += j.gpuUs;
      g_gpuUsMax = std::max(g_gpuUsMax, j.gpuUs);
      ++g_gpuN;
    }
    g_latSum += j.latency;
    ++g_latN;
    g_lastConv = m.best >= 0 ? m.convention : g_lastConv;
    char note[256];
    snprintf(note, sizeof(note),
             "HMD/run %d, cone %.2f deg: %d samples (water %d), ring %d, %s%s, %s, match view %d err %.4f (2nd %.4f)",
             j.meta.rank, j.meta.coneDeg, s.cone, s.water, s.ring,
             pr.ok ? (pr.reverse ? "reverse-Z" : "forward-Z") : "bad projection",
             pr.ok ? (pr.infinite ? " infinite far" : " finite far") : "",
             j.meta.afterWater ? "after the water passes" : "right after the G-buffer", m.best,
             m.err < 1e8 ? m.err : -1.0, m.second < 1e8 ? m.second : -1.0);
    g_lastNote = note;
  } else {
    d.flags = (j.meta.wantFocus ? kDepthFocus : 0) | (j.meta.periphery ? kDepthPeriphery : 0);
  }
  Publish(d);
  std::lock_guard<std::mutex> lock(g_statMutex);
  g_last = d;
}

void ProcessJobSeh(const Job& j) {
  __try {
    ProcessJob(j);
  } __except (FaultNote(GetExceptionInformation(), kFaultJob)) {
    g_fault = true;
  }
}

void WorkerLoop() {
  for (;;) {
    Job j;
    {
      std::unique_lock<std::mutex> lock(g_jobMutex);
      g_jobCv.wait(lock, [] { return g_workerStop.load() || !g_jobs.empty(); });
      if (g_jobs.empty()) return;  // stop requested and drained
      j = std::move(g_jobs.front());
      g_jobs.erase(g_jobs.begin());
    }
    if (!g_fault.load()) ProcessJobSeh(j);
    GiveData(std::move(j.data));  // R91 (M4)
    g_jobsDone.fetch_add(1, std::memory_order_release);
  }
}

void PushJob(Job&& j) {
  {
    std::lock_guard<std::mutex> lock(g_jobMutex);
    if (g_jobs.size() >= 8) {  // the worker is stuck: keep the newest
      g_jobs.erase(g_jobs.begin());
      g_jobsDone.fetch_add(1, std::memory_order_release);
    }
    g_jobsQueued.fetch_add(1, std::memory_order_release);
    g_jobs.push_back(std::move(j));
  }
  g_jobCv.notify_one();
}
