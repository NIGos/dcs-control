// Prewarm from the cache, the compile workers, the observer of DCS's draws
// Part of shadow_inst.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Prewarm: the cache's own entries name the keys of earlier sessions. After a
// DCS update (a source changed), a compiler update or a new edit version every
// one of them is rejected, and the whole compile used to start only when the
// mission's shaders were first drawn. The workers now check the recently used
// entries from payload start on (the main menu) and recompile the stale ones,
// most recently used first, whenever no live key is waiting. The result goes
// to the cache file only; a live key then hits it like any other entry.
// Entries whose identity cannot be rebuilt exactly (an absent technique: its
// name is not stored) are left to the live path.
// ---------------------------------------------------------------------------

constexpr uint32_t kPrewarmDays = 14;  // entries used (hit or written) in the last 14 days
constexpr size_t kPrewarmMax = 600;    // the most recently used ones
constexpr uint32_t kPrewarmDelayMs = 5000;  // after Install: the config has applied which kinds are collected

struct PrewarmItem {
  Snapshot* s = nullptr;
  FILETIME written = {};  // kept across a rewrite: the prewarm is not a use (LRU, the 14 days above)
  std::wstring path;
};
std::vector<PrewarmItem> g_prewarm;  // under g_mutex; most recently used last
int g_prewarmState = 0;              // under g_mutex: 0 not scanned, 1 scanning, 2 scanned, 3 finished (logged)
int g_prewarmBusy = 0;               // under g_mutex: workers inside PrewarmOne
ULONGLONG g_prewarmAt = 0, g_prewarmT0 = 0;  // GetTickCount64: scan not before / scan start
uint32_t g_prewarmDelayMs = kPrewarmDelayMs;
std::atomic<bool> g_prewarmOn{true};  // [Model] ShaderCachePrewarm
std::atomic<uint32_t> g_prewarmFound{0}, g_prewarmCurrent{0}, g_prewarmCompiled{0}, g_prewarmSkipped{0};
// Benchmark hold (bench.h RunBenchmark through BenchHoldPrewarm): no prewarm entry is taken while an A/B runs. The
// prewarm takes entries only while their kind is collected, and the kill switch stops collecting, so in the suite's
// engine A/B (mode 11) every prewarm compile ran in the ON blocks only: 2026-11-22, Germany, first stock flight after
// the ATMOSX swap, 4 workers recompiled 535 stale entries for 469 s and the ON blocks read +3.8 ms render thread and
// +3 cores of process CPU. Live keys are not held (they are the measured feature's own cost).
std::atomic<bool> g_prewarmHold{false};
// In flight (Quad Views frames advancing: not the main menu, a loading screen or the F10 map) the prewarm uses at most
// kPrewarmFlightWorkers of the compile workers at a time; elsewhere all of them. The same 2026-11-22 flights: with 4
// workers prewarming in flight the render thread was busy 63-65 % (42 % in the second flight) until the prewarm
// ended and 51-52 % (31-33 %) right after, about 2.3-2.7 ms per frame at 45 fps. Live keys (shaders a mission draws
// now) are never limited: they are taken before any prewarm entry, by any idle worker.
constexpr int kPrewarmFlightWorkers = 1;
std::atomic<bool> g_prewarmInFlight{false};  // PrewarmSetFlight (the payload worker, about every 500 ms)

// The inverse of WriteIdentity. false: malformed, or a field longer than a
// Snapshot holds. s is zeroed first (shader pointers stay null).
inline bool ReadIdentity(CacheReader& rd, Snapshot& s) {
  memset(&s, 0, sizeof(s));
  auto take = [&](char* out, size_t cap) {
    const std::string v = rd.Str();
    if (!rd.ok || v.size() >= cap || v.find('\0') != std::string::npos) return rd.ok = false;
    memcpy(out, v.data(), v.size());
    return true;
  };
  const uint32_t kind = rd.U32();
  if (!rd.ok || (kind != kKindShadow && kind != kKindGb)) return false;
  s.kind = static_cast<int>(kind);
  if (!take(s.key, sizeof(s.key)) || !take(s.path, sizeof(s.path))) return false;
  s.defineCount = rd.Count(kMaxDefines);
  for (uint32_t i = 0; i < s.defineCount && rd.ok; ++i) {
    if (!take(s.defines[i].name, sizeof(s.defines[i].name)) || !take(s.defines[i].value, sizeof(s.defines[i].value)))
      return false;
    s.defines[i].keyValue = rd.U8() ? 1 : 0;
  }
  for (int t = 0; t < 2 && rd.ok; ++t) {
    if (!take(s.techName[t], sizeof(s.techName[t]))) return false;
    s.passes[t] = rd.Count(kMaxPasses);
  }
  return rd.ok;
}

// One cache file -> the snapshot of its key, or nullptr: not a file of this
// format, damaged, an identity that does not rebuild the file's own name, or
// one stored without a technique's name.
inline Snapshot* PrewarmSnapshot(const std::wstring& path) {
  std::string file;
  if (!ReadWholeFile(path, file) || file.size() < kCacheHeader || memcmp(file.data(), kCacheMagic, 8) != 0) return nullptr;
  const auto* b = reinterpret_cast<const uint8_t*>(file.data());
  uint32_t format = 0;
  uint64_t size = 0, sum = 0;
  memcpy(&format, b + 8, 4);
  memcpy(&size, b + 16, 8);
  memcpy(&sum, b + 24, 8);
  if (format != kCacheFormat || size != file.size() - kCacheHeader) return nullptr;
  if (Fnv64(b + kCacheHeader, static_cast<size_t>(size)) != sum) return nullptr;
  CacheReader rd(b + kCacheHeader, static_cast<size_t>(size));
  Snapshot* s = new Snapshot;
  bool ok = ReadIdentity(rd, *s) && s->passes[0] && s->passes[1];
  if (ok) {
    CacheWriter w;
    WriteIdentity(w, *s);
    ok = w.b.size() == rd.pos && memcmp(w.b.data(), b + kCacheHeader, rd.pos) == 0;
  }
  if (ok) {
    std::wstring own;
    {
      std::lock_guard<std::mutex> lock(g_cacheMutex);
      own = CachePathLocked(*s);
    }
    ok = _wcsicmp(own.c_str(), path.c_str()) == 0;
  }
  if (!ok) {
    delete s;
    return nullptr;
  }
  return s;
}

// The cache folder's entries used in the last kPrewarmDays, at most
// kPrewarmMax, most recently used last. Worker thread, outside g_mutex.
std::vector<PrewarmItem> PrewarmScan(uint64_t nowTicks = prune::NowTicks()) {
  std::vector<PrewarmItem> out;
  std::wstring dir;
  {
    std::lock_guard<std::mutex> lock(g_cacheMutex);
    if (!g_cacheWritable) return out;
    dir = g_cacheDir;
  }
  if (dir.empty()) return out;
  std::vector<prune::Entry> v = prune::List(dir, L"*.qvc", false);
  const uint64_t window = kPrewarmDays * 864000000000ull;
  v.erase(std::remove_if(v.begin(), v.end(),
                         [&](const prune::Entry& e) { return nowTicks > e.written && nowTicks - e.written > window; }),
          v.end());
  std::sort(v.begin(), v.end(), [](const prune::Entry& a, const prune::Entry& b) { return a.written < b.written; });
  if (v.size() > kPrewarmMax) v.erase(v.begin(), v.end() - kPrewarmMax);
  for (const prune::Entry& e : v) {
    if (g_stop.load()) break;
    Snapshot* s = PrewarmSnapshot(e.path);
    if (!s) continue;
    PrewarmItem it;
    it.s = s;
    it.path = e.path;
    it.written.dwLowDateTime = static_cast<DWORD>(e.written);
    it.written.dwHighDateTime = static_cast<DWORD>(e.written >> 32);
    out.push_back(std::move(it));
  }
  return out;
}

// The file's last-write time in FILETIME ticks, 0 when it cannot be read.
inline uint64_t PrewarmWriteTicks(const std::wstring& path) {
  WIN32_FILE_ATTRIBUTE_DATA a;
  return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) ? prune::Ticks(a.ftLastWriteTime) : 0;
}

// Sets the file's last-write time to `ticks` only when it is still the write made between `from` and `to`: a file
// written later (a live key's own write) or touched later (a live hit, disk_prune.h Touch) keeps its newer time.
// Through one handle, so the check and the set see the same file.
inline bool PrewarmRestoreTime(const std::wstring& path, uint64_t from, uint64_t to, uint64_t ticks) {
  HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  bool set = false;
  FILETIME w;
  if (GetFileTime(h, nullptr, nullptr, &w) && prune::Ticks(w) >= from && prune::Ticks(w) <= to && ticks) {
    FILETIME t;
    t.dwLowDateTime = static_cast<DWORD>(ticks);
    t.dwHighDateTime = static_cast<DWORD>(ticks >> 32);
    set = SetFileTime(h, nullptr, nullptr, &t) != 0;
  }
  CloseHandle(h);
  return set;
}

inline uint64_t PrewarmPreciseTicks() {
  FILETIME f;
  GetSystemTimePreciseAsFileTime(&f);
  return prune::Ticks(f);
}

// Worker: one entry. Current -> nothing. Stale -> compiled (at idle priority)
// and stored under its old last-use time. 0 current, 1 recompiled, 2 skipped
// (gone meanwhile, or the compile is not storable).
int PrewarmOne(const PrewarmItem& it) {
  KeyResult cur;
  std::string detail;
  const char* why = CacheLoad(*it.s, cur, detail, false);
  if (!why) return 0;
  if (strcmp(why, "missing") == 0 || strcmp(why, "unreadable") == 0) return 2;
  KeyResult r;
  SourceLog log;
  t_sourceLog = &log;
  const int prio = GetThreadPriority(GetCurrentThread());
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_IDLE);
  CompileKey(*it.s, r);
  SetThreadPriority(GetCurrentThread(), prio == THREAD_PRIORITY_ERROR_RETURN ? THREAD_PRIORITY_NORMAL : prio);
  t_sourceLog = nullptr;
  if (!Cacheable(r, log)) return 2;
  // A live key of the same identity may write or hit the file meanwhile: its last-use time is a real use and must
  // stay. The old time goes back only on the prewarm's own write (written between saveFrom and saveTo), never over
  // an older one than a live use seen before the save.
  const uint64_t seen = PrewarmWriteTicks(it.path);
  const uint64_t saveFrom = prune::NowTicks();
  CacheSave(*it.s, r, log);
  const uint64_t saveTo = PrewarmPreciseTicks();
  PrewarmRestoreTime(it.path, saveFrom, saveTo, std::max(prune::Ticks(it.written), seen));
  return 1;
}

// Caller holds g_mutex. Whether the scan is due: once per Install, after the
// delay, with the prewarm on.
inline bool PrewarmScanDueLocked() {
  return g_prewarmState == 0 && g_prewarmOn.load(std::memory_order_relaxed) && GetTickCount64() >= g_prewarmAt;
}

// What the config wants collected, per kind, apart from the in-flight kill
// switch and the hooks' readiness (main/config_load.inc): 1 wanted, 0 off,
// -1 not applied yet. g_collect / g_collectGb only turn on once the kind's
// hooks are installed (InstallGb, gbcount::Install: possibly after the 5 s
// prewarm delay) and stay off while the kill switch is on, so a kind that is
// wanted but not collected yet keeps its entries queued.
std::atomic<int> g_prewarmWantShadow{-1}, g_prewarmWantGb{-1};

inline bool PrewarmCollectedNow(int kind) { return kind == kKindGb ? g_collectGb.load() : g_collect.load(); }
inline bool PrewarmKindOff(int kind) { return (kind == kKindGb ? g_prewarmWantGb.load() : g_prewarmWantShadow.load()) == 0; }

// Caller holds g_mutex. The most recently used entry of a kind that is
// collected now. Entries of a kind the config has off are dropped (nothing
// would use their result this session); entries of a kind that is wanted but
// not collected yet stay queued for a later call.
inline bool PrewarmTakeLocked(PrewarmItem& out) {
  if (g_prewarmState != 2 || !g_prewarmOn.load(std::memory_order_relaxed)) return false;
  if (g_prewarmHold.load(std::memory_order_relaxed)) return false;  // an A/B runs: entries wait (BenchHoldPrewarm)
  if (g_prewarmInFlight.load(std::memory_order_relaxed) && g_prewarmBusy >= kPrewarmFlightWorkers) return false;
  for (size_t i = g_prewarm.size(); i-- > 0;) {
    const int kind = g_prewarm[i].s->kind;
    if (PrewarmCollectedNow(kind)) {
      out = std::move(g_prewarm[i]);
      g_prewarm.erase(g_prewarm.begin() + static_cast<std::ptrdiff_t>(i));
      ++g_prewarmBusy;
      return true;
    }
    if (PrewarmKindOff(kind)) {
      delete g_prewarm[i].s;
      g_prewarm.erase(g_prewarm.begin() + static_cast<std::ptrdiff_t>(i));
      g_prewarmSkipped.fetch_add(1);
    }
  }
  return false;
}

// Caller holds g_mutex. Entries waiting for their kind to be collected.
inline size_t PrewarmParkedLocked() {
  size_t n = 0;
  for (const PrewarmItem& it : g_prewarm) n += !PrewarmCollectedNow(it.s->kind);
  return n;
}

// Caller holds g_mutex. The summary line, once, when the last entry is done.
inline bool PrewarmFinishedLocked() {
  if (g_prewarmState != 2 || !g_prewarm.empty() || g_prewarmBusy) return false;
  g_prewarmState = 3;
  return g_prewarmFound.load() != 0;
}

// The prewarm's progress for the warm-up status (perf_mon.h WarmTick; worker thread, about once per second).
struct PrewarmProgress {
  bool running = false, scanning = false;
  uint32_t found = 0, processed = 0, current = 0, compiled = 0;
};
inline PrewarmProgress PrewarmSnap() {
  PrewarmProgress p;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    p.scanning = g_prewarmState == 1;
    // Entries that only wait for their kind to be collected (kill switch on, hooks not ready) are not a warm-up in
    // progress: the panel would otherwise stay on "prewarm" for the whole session.
    p.running = g_prewarmOn.load(std::memory_order_relaxed) &&
                (g_prewarmState == 1 || (g_prewarmState == 2 && (g_prewarmBusy || g_prewarm.size() > PrewarmParkedLocked())));
  }
  p.found = g_prewarmFound.load();
  p.current = g_prewarmCurrent.load();
  p.compiled = g_prewarmCompiled.load();
  p.processed = p.current + p.compiled + g_prewarmSkipped.load();
  if (p.processed > p.found) p.processed = p.found;
  return p;
}

// The benchmark hold (g_prewarmHold above). Returns the entries still queued; *busy = prewarm compiles in flight
// (they finish: a compile is not interrupted).
inline size_t PrewarmSetHold(bool hold, int* busy) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_prewarmHold = hold;
  if (!hold) g_cv.notify_all();
  if (busy) *busy = g_prewarmBusy;
  return g_prewarmState == 2 ? g_prewarm.size() : 0;
}
// In flight or not (g_prewarmInFlight above). A change while the prewarm still has entries queued is logged; leaving
// flight wakes the idle workers. Returns true when the state changed.
inline bool PrewarmSetFlight(bool inFlight) {
  size_t queued = 0;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_prewarmInFlight.load(std::memory_order_relaxed) == inFlight) return false;
    g_prewarmInFlight = inFlight;
    if (!inFlight) g_cv.notify_all();
    queued = g_prewarmState == 2 && g_prewarmOn.load(std::memory_order_relaxed) ? g_prewarm.size() : 0;
  }
  if (queued) {
    if (inFlight)
      Log("shader cache prewarm: in flight, %d compile worker (%zu stale entries left; live shaders use every worker)",
          kPrewarmFlightWorkers, queued);
    else
      Log("shader cache prewarm: not in flight (menu, loading or the F10 map), %d compile workers (%zu stale entries "
          "left)",
          g_workerCount, queued);
  }
  return true;
}
inline int PrewarmBusyNow() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_prewarmBusy;
}

inline void LogPrewarm() {
  Log("shadow inst: cache prewarm: %u entries used in the last %u days checked in %.0f s: %u current, %u stale "
      "recompiled, %u skipped",
      g_prewarmFound.load(), kPrewarmDays, (GetTickCount64() - g_prewarmT0) / 1000.0, g_prewarmCurrent.load(),
      g_prewarmCompiled.load(), g_prewarmSkipped.load());
}

// Publishes one snapshot of a finished key (caller holds g_mutex). With a
// single-threaded device the render thread creates and publishes instead.
void FinishLocked(Snapshot* s, KeyResult* r) {
  PublishTexLocked(*s, *r);
  if (r->ok && g_device && g_deviceSingleThreaded) {
    g_pendingCreate.push_back({s, r});
    g_pendingCount = static_cast<uint32_t>(g_pendingCreate.size());
    return;
  }
  PublishLocked(*s, *r);
  delete s;
}

DWORD WINAPI Worker(void*) {
  // Below the game's threads; CompileKeyCached drops to idle while compiling,
  // so compiles only fill the idle cores.
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  for (;;) {
    Snapshot* s = nullptr;
    KeyResult* r = nullptr;
    PrewarmItem pre;
    bool scan = false, preDone = false;
    {
      std::unique_lock<std::mutex> lock(g_mutex);
      for (;;) {  // R90 H2: the render thread's pushes may arrive without a notify (its try_lock failed)
        DrainInboxLocked();
        if (g_stop.load() || !g_queue.empty()) break;
        // Nothing live is waiting: the prewarm (live keys always go first).
        if (PrewarmScanDueLocked()) {
          g_prewarmState = 1;
          scan = true;
          break;
        }
        if (PrewarmTakeLocked(pre)) break;
        if (PrewarmFinishedLocked()) {
          preDone = true;
          break;
        }
        g_cv.wait_for(lock, std::chrono::milliseconds(100));
      }
      if (g_stop.load()) {
        if (pre.s) {
          delete pre.s;
          --g_prewarmBusy;
        }
        return 0;
      }
    }
    if (preDone) {
      LogPrewarm();
      continue;
    }
    if (scan) {
      g_prewarmT0 = GetTickCount64();
      std::vector<PrewarmItem> found = PrewarmScan();
      std::lock_guard<std::mutex> lock(g_mutex);
      g_prewarmFound = static_cast<uint32_t>(found.size());
      g_prewarm = std::move(found);
      g_prewarmState = 2;
      g_cv.notify_all();
      continue;
    }
    if (pre.s) {
      const int what = PrewarmOne(pre);
      (what == 0 ? g_prewarmCurrent : what == 1 ? g_prewarmCompiled : g_prewarmSkipped).fetch_add(1);
      delete pre.s;
      std::lock_guard<std::mutex> lock(g_mutex);
      --g_prewarmBusy;
      continue;
    }
    {
      std::unique_lock<std::mutex> lock(g_mutex);
      // Another worker may have taken the key between the two locks.
      DrainInboxLocked();
      if (g_stop.load()) return 0;
      if (g_queue.empty()) continue;
      s = g_queue.front();
      g_queue.erase(g_queue.begin());
      const std::string rk = ResultKey(*s);
      auto it = g_results.find(rk);
      if (it != g_results.end()) {
        // Same key through another DX11Shader: publish now, or when the
        // worker compiling it finishes.
        if (it->second->done)
          FinishLocked(s, it->second);
        else
          it->second->waiters.push_back(s);
        g_cv.notify_all();
        continue;
      }
      r = new KeyResult;
      r->key = s->key;
      r->kind = s->kind;
      g_results[rk] = r;
      ++g_busy;
      for (Snapshot*& c : g_compiling)
        if (!c) {
          c = s;  // ForgetShader can mark it dead while it compiles
          break;
        }
    }
    CompileKeyCached(*s, *r);
    ID3D11Device* dev = nullptr;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (!g_deviceSingleThreaded && g_device) {
        dev = CreatingDevice();
        dev->AddRef();
      }
    }
    // R90 H2: outside g_mutex (the driver may take milliseconds per VS; the render thread's ForgetShader and
    // the single-threaded drain wait on g_mutex). r is not done yet: no other thread reads its VS objects.
    if (dev) {
      CreateVsOn(dev, *r);
      dev->Release();
    }
    const uint32_t idx = g_logIndex.fetch_add(1) + 1;
    if (!g_stop.load()) LogResult(*r, idx);
    bool idle;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      for (Snapshot*& c : g_compiling)
        if (c == s) c = nullptr;  // only here: a shader destroyed while its VS objects were created is marked dead too
      r->done = true;
      (r->kind == kKindGb ? g_keysDoneGb : g_keysDone).fetch_add(1);
      if (r->ok) (r->kind == kKindGb ? g_keysOkGb : g_keysOk).fetch_add(1);
      if (g_stop.load()) {
        delete s;  // Shutdown frees the waiters with the result
        --g_busy;
        return 0;
      }
      FinishLocked(s, r);
      for (Snapshot* w : r->waiters) FinishLocked(w, r);
      r->waiters.clear();
      --g_busy;
      g_cv.notify_all();
      idle = g_queue.empty() && g_busy == 0;
    }
    if (idle) LogCacheSummaryIfChanged();
  }
}

// Render thread: first sight of a shader -> snapshot -> queue.
void ObserveBody(uint8_t* mat, int kind, bool cockpit = false) {
  uint8_t* sh = *reinterpret_cast<uint8_t**>(mat + 0x30);
  if (!sh || *reinterpret_cast<void**>(sh) != g_shaderVtbl) return;
  if (cockpit) {  // once per shader, only while its cockpit technique's pass 0 has no entry
    const uint64_t ckTech = *reinterpret_cast<uint64_t*>(mat + 0x1e0);
    if (ckTech < 1 || ckTech > kCkTechMax || FindEntry(sh, ckTech, 0) ||
        !MarkSeen(CkSeenKey(sh, ckTech), kind, true))  // once per (shader, cockpit technique)
      return;
    g_ckResnaps.fetch_add(1, std::memory_order_relaxed);
  } else {
    if (!MarkSeen(sh, kind)) return;
    (kind == kKindGb ? g_seenGb : g_seenShaders).fetch_add(1, std::memory_order_relaxed);
  }
  Snapshot* s = new Snapshot;
  memset(s, 0, sizeof(*s));
  s->kind = kind;
  s->why = SnapshotGuarded(mat, sh, *s);
  if (s->why) {
    (kind == kKindGb ? g_rejectedGb : g_rejectedSnapshots).fetch_add(1);
    std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);  // R90 H2: a sample line only; never wait
    if (lock.owns_lock() && g_rejectLog.size() < 16) {
      char b[400];
      snprintf(b, sizeof(b), "%sshader %p (%s): %s", kind == kKindGb ? "g-buffer " : "", sh,
               s->path[0] ? s->path : "?", s->why);
      g_rejectLog.push_back(b);
    }
    delete s;
    return;
  }
  CheckDevice(*s);
  InboxPush(s);  // R90 H2
}

// DCS's caster loop calls this: a std::bad_alloc (the 27 KB snapshot, the
// queue) must not unwind into DCS's frames. The shader is then not compiled
// this session (it is marked seen), as for any rejected snapshot.
void Observe(uint8_t* mat, int kind = kKindShadow, bool cockpit = false) {
  try {
    ObserveBody(mat, kind, cockpit);
  } catch (...) {
  }
}

// Single-threaded device: create the VS objects here, a few per call.
void DrainCreates() {
  std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);
  if (!lock.owns_lock()) return;
  for (int n = 0; n < 4 && !g_pendingCreate.empty(); ++n) {
    auto [s, r] = g_pendingCreate.back();
    g_pendingCreate.pop_back();
    PublishLocked(*s, *r);
    delete s;
  }
  g_pendingCount = static_cast<uint32_t>(g_pendingCreate.size());
  if (g_pendingCreate.empty()) g_cv.notify_all();
}

void Observer(void* self, void*) {
  g_inObserver.fetch_add(1, std::memory_order_acquire);
  if (!g_stop.load(std::memory_order_relaxed)) {
    if (g_collect.load(std::memory_order_relaxed)) {
      uint8_t* item = *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(self) + 0x10);
      uint8_t* mat = item ? *reinterpret_cast<uint8_t**>(item + 0x10) : nullptr;
      if (mat && *reinterpret_cast<void**>(mat) == g_modelVtbl) Observe(mat);
    }
    if (g_deviceSingleThreaded && g_pendingCount.load(std::memory_order_relaxed)) DrainCreates();
  }
  g_inObserver.fetch_sub(1, std::memory_order_release);
}
