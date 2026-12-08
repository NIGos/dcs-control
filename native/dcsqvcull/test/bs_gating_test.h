// Blind-spot audit 2026-11-29 B3: the bench and census hooks on the collect path cost nothing while nothing measures.
// BenchOnFrame (every quad-view frame) used to call QueryThreadCycleTime and take g_bench.mutex on every frame, even
// with no bench; CensusRecord took a lock and a map lookup per collect call. Now BenchOnFrame returns at once unless a
// bench runs (as BenchOnWholeFrame did), and CensusRecord unless [Log] Census is on (default 0 since the overhead audit 2026-12-08).
#pragma once

namespace bsgate {

void Run() {
  printf("-- blind-spot B3: bench / census gating --\n");
  {  // no bench: BenchOnFrame leaves the bench state alone (before: it noted the frame's time and thread every frame)
    const bool runningSave = g_benchRunning.load();
    g_benchRunning = false;
    {
      std::lock_guard<std::mutex> lock(g_bench.mutex);
      g_bench.lastFrameQpc = 0;
      g_bench.lastTid = 0;
      g_bench.lastThreadCycles = 0;
      g_bench.lastWholeQpc = 0;  // (an earlier bench test leaves its last frame)
      g_bench.lastWholeTid = 0;
    }
    BenchOnFrame(12345, 10, 20, 30);
    BenchOnWholeFrame(12345, 30);
    {
      std::lock_guard<std::mutex> lock(g_bench.mutex);
      Check(g_bench.lastFrameQpc == 0 && g_bench.lastTid == 0 && g_bench.lastWholeQpc == 0,
            "B3: without a bench, BenchOnFrame / BenchOnWholeFrame touch nothing");
    }
    // A bench running: the frame is noted (the first interval of a block needs the previous frame).
    g_benchRunning = true;
    BenchOnFrame(23456, 10, 20, 30);
    {
      std::lock_guard<std::mutex> lock(g_bench.mutex);
      Check(g_bench.lastFrameQpc == 23456 && g_bench.lastTid == GetCurrentThreadId(),
            "B3: while a bench runs, BenchOnFrame notes the frame as before");
      g_bench.lastFrameQpc = 0;
      g_bench.lastTid = 0;
    }
    g_benchRunning = runningSave;
  }
  {  // census: recorded with [Log] Census=1, not at all with 0 (the default); the switch follows a config read (live)
    Check(!Config{}.logCensus, "B3: [Log] Census off by default (overhead audit 2026-12-08; the app writes 0, Diagnostics 1)");
    const Config cfgSave = g_cfg;
    const bool onSave = g_censusOn.load();
    std::map<uint64_t, CensusEntry> saved;
    {
      std::lock_guard<std::mutex> lock(g_censusMutex);
      saved.swap(g_census);
    }
    const auto entries = [] {
      std::lock_guard<std::mutex> lock(g_censusMutex);
      uint64_t calls = 0;
      for (const auto& kv : g_census) calls += kv.second.calls;
      return calls;
    };
    g_cfg.logCensus = false;
    ApplyR90Config();
    CensusRecord(2, nullptr, 5);
    Check(!g_censusOn.load() && entries() == 0, "B3: [Log] Census=0: no census entry recorded");
    g_cfg.logCensus = true;
    ApplyR90Config();
    CensusRecord(2, nullptr, 5);
    Check(g_censusOn.load() && entries() == 1, "B3: [Log] Census=1: the call is counted");
    {
      std::lock_guard<std::mutex> lock(g_censusMutex);
      g_census.swap(saved);
    }
    g_cfg = cfgSave;
    g_censusOn = onSave;
  }
}

}  // namespace bsgate
