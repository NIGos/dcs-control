// DLSS features followed from creation to release; idle sets released
// Part of dlss_views.h, included there in its place (inside its namespace); not a header of its own.

constexpr uint32_t kMax = 256;            // entries (8 per mission load in DCS: 32 loads); more are counted, not kept
constexpr double kLoadGapSec = 1.0;       // creations further apart start a new mission load
constexpr double kLoadDoneSec = 2.0;      // a load's totals are logged this long after its last creation
constexpr double kSummarySec = 10.0;
constexpr uint64_t kRuleMinEvals = 300;   // the release rule's N (observation only): newest set's handles each >= N
constexpr int kMaxCapTries = 8;

struct Feat {
  void* handle = nullptr;
  uint32_t id = 0, seq = 0, set = 0, load = 0;
  int cls = kUnknown;
  uint32_t outW = 0, outH = 0;
  int64_t createQpc = 0;
  std::atomic<uint64_t> evals{0}, evalsAfterSuper{0};
  std::atomic<int64_t> firstEval{0}, lastEval{0}, superQpc{0};
  std::atomic<uint32_t> superBy{0};
  std::atomic<bool> released{false};
  uint64_t evalsAtSummary = 0;  // summaries only (under g_mx)
  bool vramOk = false, privOk = false, statsOk = false;
  int64_t vramDelta = 0, privDelta = 0, statsDelta = 0;
  // R132: evaluations since the last mission event (gateGen = the event generation they count for; the evaluating
  // thread resets them lazily), released by us (and NGX's answer), the set refused by the guard (under g_mx).
  std::atomic<uint32_t> gateGen{0};
  std::atomic<uint64_t> gateEvals{0};
  std::atomic<bool> ours{false};
  int relResult = 0;
  bool refused = false;
};
Feat g_f[kMax];
std::atomic<uint32_t> g_n{0};  // published entries (written under g_mx, read lock-free by the evaluate hook)
std::atomic<bool> g_on{false};  // counting: Instrument=1 and the kill switch off
bool g_key = false;             // Instrument=1 (worker)
std::atomic<uint64_t> g_evalTotal{0}, g_evalFail{0}, g_untracked{0}, g_evalFault{0}, g_releases{0}, g_dropped{0};
std::atomic<int> g_evalState{0}, g_releaseState{0};  // 0 not installed, 1 installed, -1 failed (latched)
Detour g_eval{"NVSDK_NGX_D3D11_EvaluateFeature"}, g_release{"NVSDK_NGX_D3D11_ReleaseFeature"};
std::atomic<EvalFn> g_evalOrig{nullptr};
std::atomic<ReleaseFn> g_releaseOrig{nullptr};
std::mutex g_mx;
uint32_t g_load = 0, g_set = 0, g_setFirst = 0, g_loadFirst = 0;
uint32_t g_prevW = 0, g_prevH = 0;
int64_t g_lastCreate = 0, g_loadStart = 0;
bool g_loadOpen = false;
int64_t g_lastSummary = 0;
uint64_t g_evalAtSummary = 0, g_untrackedAtSummary = 0, g_failAtSummary = 0, g_releasesAtSummary = 0;
uint32_t g_changes = 0;  // creations and releases since the last summary
bool g_lastIdle = false, g_onLogged = false, g_pausedLogged = false, g_fullLogged = false;
NgxParam* g_cap = nullptr;  // our own capability parameter block (kept for the process; never DCS's)
StatsCbFn g_statsCb = nullptr;
int g_capTries = 0;
// Tests only: fake targets, a clock, the memory readings.
uint8_t* g_testEvalTarget = nullptr;
uint8_t* g_testReleaseTarget = nullptr;
int64_t (*g_testClock)() = nullptr;
bool (*g_testVram)(void* ctx, uint64_t* local) = nullptr;
bool (*g_testPriv)(uint64_t* bytes) = nullptr;
CapParamsFn g_testCapParams = nullptr;

// R132 ([DLSS] ReleaseIdleSets; the rule in the "R132" section below).
bool g_verbose = false;                  // Instrument=1: summaries (the release key alone tracks without them)
std::atomic<bool> g_relOn{false};        // ReleaseIdleSets=1, kill switch off, not latched, not stopping
bool g_relKey = false;                   // ReleaseIdleSets=1 (worker)
std::atomic<uint64_t> g_relN{kRuleMinEvals};
std::atomic<bool> g_relLatched{false};   // a fault, a failed release, a refused evaluate or a full guard: off for the session
std::atomic<bool> g_noMore{false};       // payload stop or DCS shutdown (quiesce): never another release
std::atomic<uint32_t> g_gateGen{0};      // mission events (onMissionLoadBegin / onSimulationStop / slot change)
std::atomic<uint32_t> g_changeGen{0};    // creations, events, releases: a "no candidate" verdict is redone after one
std::atomic<uint32_t> g_checkedGen{~0u};
std::atomic<uint32_t> g_newestSetA{0};   // the newest set (lock-free copy of g_set)
std::atomic<int64_t> g_lastCreateA{0};   // the last tracked creation (lock-free copy of g_lastCreate)
std::atomic<int> g_inFlight{0};          // EvaluateFeature calls inside NGX right now (any thread)
std::atomic<int> g_creating{0};          // CreateFeature calls inside NGX right now (DCS's loading thread)
std::atomic<int> g_releasing{0};         // our ReleaseFeature calls in progress (CreateHook waits for them)
std::atomic<uint64_t> g_lastRelEval{0};  // g_evalTotal at the last release (one set per frame)
std::atomic<uint64_t> g_ourSets{0}, g_ourFeats{0}, g_refusedEvals{0}, g_swallowed{0}, g_refusedSets{0}, g_relFaults{0},
    g_relFailed{0}, g_relBusy{0};
const char* g_latchWhy = "";
bool g_relLogged = false;

inline int64_t Now() {
  if (g_testClock) return g_testClock();
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return t.QuadPart;
}
inline double Sec(int64_t d) {
  static const int64_t f = [] {
    LARGE_INTEGER x;
    QueryPerformanceFrequency(&x);
    return x.QuadPart;
  }();
  return static_cast<double>(d) / static_cast<double>(f);
}
inline int64_t Ticks(double s) { return static_cast<int64_t>(s / Sec(1)); }
inline char ClassLetter(int c) { return c == kPeriph ? 'P' : c == kFocus ? 'F' : 'U'; }
inline double MB(int64_t b) { return static_cast<double>(b) / (1024.0 * 1024.0); }

void ResetEntry(Feat& f) {
  f.handle = nullptr, f.id = f.seq = f.set = f.load = 0, f.cls = kUnknown, f.outW = f.outH = 0, f.createQpc = 0;
  f.evals = 0, f.evalsAfterSuper = 0, f.firstEval = 0, f.lastEval = 0, f.superQpc = 0, f.superBy = 0;
  f.released = false, f.evalsAtSummary = 0;
  f.vramOk = f.privOk = f.statsOk = false, f.vramDelta = f.privDelta = f.statsDelta = 0;
  f.gateGen = 0, f.gateEvals = 0, f.ours = false, f.relResult = 0, f.refused = false;
}

// The newest live entry for a handle pointer (NGX may reuse a released handle's memory), -1 if none.
inline int Find(const void* h) {
  const uint32_t n = g_n.load(std::memory_order_acquire);
  for (uint32_t i = n; i-- > 0;)
    if (g_f[i].handle == h && !g_f[i].released.load(std::memory_order_relaxed)) return static_cast<int>(i);
  return -1;
}
// No C++ objects with destructors (SEH). *idx: the entry counted (-1 untracked).
void CountEvalImpl(const void* h, int r, int* idx) {
  g_evalTotal.fetch_add(1, std::memory_order_relaxed);
  if (r != kNgxSuccess) g_evalFail.fetch_add(1, std::memory_order_relaxed);
  const int i = Find(h);
  *idx = i;
  if (i < 0) {
    g_untracked.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  Feat& f = g_f[i];
  const int64_t t = Now();
  f.evals.fetch_add(1, std::memory_order_relaxed);
  int64_t zero = 0;
  f.firstEval.compare_exchange_strong(zero, t, std::memory_order_relaxed);
  f.lastEval.store(t, std::memory_order_relaxed);
  if (f.superQpc.load(std::memory_order_relaxed)) f.evalsAfterSuper.fetch_add(1, std::memory_order_relaxed);
  // R132: evaluations since the last mission event (the release rule's proof counts only these).
  const uint32_t gen = g_gateGen.load(std::memory_order_acquire);
  if (f.gateGen.load(std::memory_order_relaxed) != gen) {
    f.gateEvals.store(0, std::memory_order_relaxed);
    f.gateGen.store(gen, std::memory_order_relaxed);
  }
  f.gateEvals.fetch_add(1, std::memory_order_relaxed);
}
int CountEval(const void* h, int r) {
  int idx = -1;
  __try {
    CountEvalImpl(h, r, &idx);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_evalFault.fetch_add(1, std::memory_order_relaxed);
    idx = -1;
  }
  return idx;
}
int FindGuarded(const void* h) {
  __try {
    return Find(h);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}

// ---- cost readings ----
// DXGI local-segment CurrentUsage of the adapter of DCS's context. Raw COM, no destructors (SEH).
bool LocalUsageImpl(void* ctx, uint64_t* out) {
  auto* c = static_cast<ID3D11DeviceContext*>(ctx);
  ID3D11Device* dev = nullptr;
  c->GetDevice(&dev);
  if (!dev) return false;
  IDXGIDevice* dx = nullptr;
  IDXGIAdapter* a = nullptr;
  if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dx))) && dx) {
    dx->GetAdapter(&a);
    dx->Release();
  }
  dev->Release();
  if (!a) return false;
  IDXGIAdapter3* a3 = nullptr;
  a->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&a3));
  a->Release();
  if (!a3) return false;
  DXGI_QUERY_VIDEO_MEMORY_INFO i{};
  const bool ok = SUCCEEDED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &i));
  a3->Release();
  if (ok) *out = i.CurrentUsage;
  return ok;
}
bool LocalUsage(void* ctx, uint64_t* out) {
  if (g_testVram) return g_testVram(ctx, out);
  if (!ctx) return false;
  __try {
    return LocalUsageImpl(ctx, out);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
bool PrivateBytes(uint64_t* out) {
  if (g_testPriv) return g_testPriv(out);
  PROCESS_MEMORY_COUNTERS_EX pmc{};
  pmc.cb = sizeof(pmc);
  if (!K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
    return false;
  *out = pmc.PrivateUsage;
  return true;
}
// NGX_DLSS_GET_STATS (nvsdk_ngx_helpers.h) on our own capability block: the snippet's callback writes SizeInBytes
// (VRAM allocated by DLSS) into the block it is given. No destructors (SEH).
int CallCap(CapParamsFn fn, NgxParam** p) {
  __try {
    return fn(p);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}
bool StatsImpl(uint64_t* out) {
  if (g_statsCb(g_cap) != kNgxSuccess) return false;
  unsigned long long v = 0;
  if (g_cap->Get("SizeInBytes", &v) != kNgxSuccess) return false;
  *out = v;
  return true;
}
bool GetCbImpl(void** cb) { return g_cap->Get("DLSSGetStatsCallback", cb) == kNgxSuccess; }
bool GetCbGuarded(void** cb) {
  __try {
    return GetCbImpl(cb);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
void AcquireStats() {
  if (g_statsCb || g_capTries >= kMaxCapTries) return;
  ++g_capTries;
  CapParamsFn get = g_testCapParams;
  if (!get) {
    HMODULE core = GetModuleHandleW(kNgxCore);
    if (!core) return;
    get = reinterpret_cast<CapParamsFn>(GetProcAddress(core, "NVSDK_NGX_D3D11_GetCapabilityParameters"));
  }
  if (!get) return;
  if (!g_cap) {
    NgxParam* p = nullptr;
    if (CallCap(get, &p) != kNgxSuccess || !p) return;
    g_cap = p;
  }
  void* cb = nullptr;
  if (GetCbGuarded(&cb) && cb) {
    g_statsCb = reinterpret_cast<StatsCbFn>(cb);
    return;
  }
  // A block taken before the snippet was loaded has no callback: a fresh one next time (the old one is left; it is a
  // few KB, at most kMaxCapTries per payload).
  g_cap = nullptr;
}
bool DlssStats(uint64_t* out) {
  AcquireStats();
  if (!g_statsCb || !g_cap) return false;
  __try {
    return StatsImpl(out);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
struct Meas {
  bool vram = false, priv = false, stats = false;
  uint64_t local = 0, privBytes = 0, statsBytes = 0;
};
void Measure(void* ctx, Meas* m) {
  m->vram = LocalUsage(ctx, &m->local);
  m->priv = PrivateBytes(&m->privBytes);
  m->stats = DlssStats(&m->statsBytes);
}

// ---- summaries (under g_mx) ----
inline bool Live(const Feat& f) { return !f.released.load(std::memory_order_relaxed); }
// The newest set with a live entry (0 = none).
uint32_t NewestLiveSet(uint32_t n) {
  for (uint32_t i = n; i-- > 0;)
    if (Live(g_f[i])) return g_f[i].set;
  return 0;
}
// The release rule's verdict for an older set (observation only): 1 eligible, 0 not yet (the newest set has not been
// evaluated N times by each handle), -1 refused by the guard (evaluated after it was superseded), -2 not superseded.
struct Rule {
  uint64_t newestMin = 0;
  bool newestKnown = false;
};
Rule NewestMin(uint32_t n, uint32_t newest) {
  Rule r;
  for (uint32_t i = 0; i < n; ++i) {
    const Feat& f = g_f[i];
    if (f.set != newest || !Live(f)) continue;
    const uint64_t e = f.evals.load(std::memory_order_relaxed);
    r.newestMin = r.newestKnown ? (std::min)(r.newestMin, e) : e;
    r.newestKnown = true;
  }
  return r;
}
int SetVerdict(uint32_t n, uint32_t set, const Rule& nr, uint64_t minEvals) {
  bool any = false;
  for (uint32_t i = 0; i < n; ++i) {
    const Feat& f = g_f[i];
    if (f.set != set || !Live(f)) continue;
    any = true;
    if (!f.superQpc.load(std::memory_order_relaxed)) return -2;
    if (f.evalsAfterSuper.load(std::memory_order_relaxed)) return -1;
  }
  if (!any) return -2;
  return nr.newestKnown && nr.newestMin >= minEvals ? 1 : 0;
}

// Appends to a bounded line buffer.
struct Line {
  char b[1800];
  size_t n = 0;
  bool cut = false;
  void Add(const char* fmt, ...) {
    if (n >= sizeof(b) - 1) {
      cut = true;
      return;
    }
    va_list a;
    va_start(a, fmt);
    const int w = vsnprintf(b + n, sizeof(b) - n, fmt, a);
    va_end(a);
    if (w < 0 || static_cast<size_t>(w) >= sizeof(b) - n) {
      n = sizeof(b) - 1;
      cut = true;
    } else {
      n += static_cast<size_t>(w);
    }
  }
};

// One summary: a header, one line per set that is newest or still evaluated, one line for the idle older sets, one
// rule line. why: "periodic" / "mission load".
void SummaryLocked(const char* why, int64_t now) {
  const uint32_t n = g_n.load(std::memory_order_acquire);
  const uint64_t ev = g_evalTotal.load(), un = g_untracked.load(), fl = g_evalFail.load(), rl = g_releases.load();
  uint32_t live = 0, minSet = 0, maxSet = 0;
  for (uint32_t i = 0; i < n; ++i)
    if (Live(g_f[i])) {
      ++live;
      if (!minSet || g_f[i].set < minSet) minSet = g_f[i].set;
      maxSet = (std::max)(maxSet, g_f[i].set);
    }
  const uint32_t newest = NewestLiveSet(n);
  Log("dlss life: summary (%s, %.1f s since the last): %u live DLSS handles in sets %u-%u (newest set %u, load %u); "
      "%llu evaluations since the last summary (%llu of untracked handles, %llu failed); %llu releases seen%s",
      why, g_lastSummary ? Sec(now - g_lastSummary) : 0.0, live, minSet, maxSet, newest, g_load,
      static_cast<unsigned long long>(ev - g_evalAtSummary), static_cast<unsigned long long>(un - g_untrackedAtSummary),
      static_cast<unsigned long long>(fl - g_failAtSummary), static_cast<unsigned long long>(rl),
      g_dropped.load() ? " (entry table full: later creations not tracked)" : "");
  if (g_ourSets.load() || g_refusedEvals.load() || g_swallowed.load())  // R132
    Log("dlss life:   released by DcsQvCull: %llu set(s), %llu feature(s); %llu evaluation(s) of them refused, %llu DCS "
        "release(s) of them swallowed",
        static_cast<unsigned long long>(g_ourSets.load()), static_cast<unsigned long long>(g_ourFeats.load()),
        static_cast<unsigned long long>(g_refusedEvals.load()), static_cast<unsigned long long>(g_swallowed.load()));
  // Sets, newest first.
  Line idle;
  idle.Add("dlss life:   IDLE older sets (no evaluation since superseded):");
  uint32_t idleSets = 0, idleHandles = 0, idleListed = 0;
  for (uint32_t s = maxSet; s >= minSet && s > 0; --s) {
    uint32_t cnt = 0, firstId = 0, lastId = 0, load = 0, by = 0;
    uint64_t after = 0, lifetime = 0;
    int64_t sup = 0, last = 0;
    for (uint32_t i = 0; i < n; ++i) {
      const Feat& f = g_f[i];
      if (f.set != s || !Live(f)) continue;
      if (!cnt) firstId = f.id, load = f.load, sup = f.superQpc.load(), by = f.superBy.load();
      lastId = f.id;
      ++cnt;
      after += f.evalsAfterSuper.load();
      lifetime += f.evals.load();
      last = (std::max)(last, f.lastEval.load());
    }
    if (!cnt) continue;
    if (s != newest && sup && !after) {  // idle older set
      ++idleSets, idleHandles += cnt;
      if (idleListed < 8) {
        ++idleListed;
        if (last)
          idle.Add(" set %u (ids %u-%u, load %u, superseded by set %u %.1f s ago; %llu evals before, last %.1f s ago);", s,
                   firstId, lastId, load, by, Sec(now - sup), static_cast<unsigned long long>(lifetime), Sec(now - last));
        else
          idle.Add(" set %u (ids %u-%u, load %u, superseded by set %u %.1f s ago; never evaluated);", s, firstId, lastId,
                   load, by, Sec(now - sup));
      }
      continue;
    }
    Line l;
    if (s == newest)
      l.Add("dlss life:   set %u (newest, load %u):", s, load);
    else
      l.Add("dlss life:   set %u (load %u, superseded by set %u %.1f s ago): STILL EVALUATED (%llu since superseded):", s,
            load, by, sup ? Sec(now - sup) : 0.0, static_cast<unsigned long long>(after));
    for (uint32_t i = 0; i < n; ++i) {
      Feat& f = g_f[i];
      if (f.set != s || !Live(f)) continue;
      const uint64_t e = f.evals.load(), le = f.lastEval.load();
      if (le)
        l.Add(" id %u %c +%llu (total %llu) last %.2f s ago;", f.id, ClassLetter(f.cls),
              static_cast<unsigned long long>(e - f.evalsAtSummary), static_cast<unsigned long long>(e), Sec(now - le));
      else
        l.Add(" id %u %c never evaluated;", f.id, ClassLetter(f.cls));
    }
    Log("%s%s", l.b, l.cut ? " ..." : "");
  }
  if (idleSets) {
    if (idleSets > idleListed) idle.Add(" and %u more set(s)", idleSets - idleListed);
    idle.Add(" [%u handle(s)]", idleHandles);
    Log("%s%s", idle.b, idle.cut ? " ..." : "");
  }
  // The release rule, as it would decide now (R130: observation only; R132: ReleaseIdleSets=1 acts on it).
  if (newest && minSet < newest) {
    const Rule nr = NewestMin(n, newest);
    const uint64_t ruleN = g_relKey ? g_relN.load() : kRuleMinEvals;
    Line r;
    r.Add("dlss life:   release rule (%s, N=%llu; newest set %u min %llu evals per handle):",
          g_relKey ? "ReleaseIdleSets=1" : "observation only", static_cast<unsigned long long>(ruleN), newest,
          static_cast<unsigned long long>(nr.newestMin));
    for (uint32_t s = minSet; s < newest; ++s) {
      const int v = SetVerdict(n, s, nr, ruleN);
      if (v == -2) continue;
      r.Add(" set %u %s;", s, v == 1 ? "eligible" : v == 0 ? "not yet (newest set below N)" : "REFUSED (guard: evaluated after superseded)");
    }
    Log("%s%s", r.b, r.cut ? " ..." : "");
  }
  for (uint32_t i = 0; i < n; ++i) g_f[i].evalsAtSummary = g_f[i].evals.load();
  g_lastIdle = ev == g_evalAtSummary && !g_changes;
  g_evalAtSummary = ev, g_untrackedAtSummary = un, g_failAtSummary = fl, g_releasesAtSummary = rl;
  g_lastSummary = now;
  g_changes = 0;
}

// Per-set totals of a load that has closed.
void LoadTotalsLocked(int64_t now) {
  const uint32_t n = g_n.load(std::memory_order_acquire);
  Line l;
  uint32_t creates = 0, sets = 0, lastSet = 0;
  int64_t tv = 0, tp = 0, ts = 0;
  bool okv = true, okp = true, oks = true;
  for (uint32_t i = g_loadFirst; i < n; ++i) creates += g_f[i].load == g_load;
  l.Add("dlss life: load %u done: %u DLSS creations over %.1f ms;", g_load, creates, Sec(g_lastCreate - g_loadStart) * 1000.0);
  for (uint32_t i = g_loadFirst; i < n; ++i) {
    const Feat& f = g_f[i];
    if (f.load != g_load || f.set == lastSet) continue;
    lastSet = f.set;
    ++sets;
    int64_t v = 0, p = 0, s = 0;
    bool sv = true, sp = true, ss = true;
    uint32_t firstId = 0, lastId = 0;
    char pat[40] = {};
    size_t pn = 0;
    for (uint32_t j = i; j < n; ++j) {
      const Feat& g = g_f[j];
      if (g.set != f.set) continue;
      if (!firstId) firstId = g.id;
      lastId = g.id;
      if (pn + 2 < sizeof(pat)) {
        if (pn) pat[pn++] = ',';
        pat[pn++] = ClassLetter(g.cls);
      }
      v += g.vramDelta, p += g.privDelta, s += g.statsDelta;
      sv = sv && g.vramOk, sp = sp && g.privOk, ss = ss && g.statsOk;
    }
    tv += v, tp += p, ts += s;
    okv = okv && sv, okp = okp && sp, oks = oks && ss;
    l.Add(" set %u ids %u-%u (%s): VRAM %s%+.1f MB, private %s%+.1f MB, DLSS stats %s%+.1f MB;", f.set, firstId, lastId,
          pat, sv ? "" : "~", MB(v), sp ? "" : "~", MB(p), ss ? "" : "~", MB(s));
  }
  // regress-07: "VRAM +0.0 MB" read as "DLSS uses no memory": these are measured around each creation call, and NGX
  // allocates most of a feature's memory at its first evaluation (the summary lines show it).
  l.Add(" load total VRAM %s%+.1f MB, private %s%+.1f MB, DLSS stats %s%+.1f MB (~ = some readings missing; measured "
        "around the creation calls: NGX allocates most of a feature's memory at its first evaluation)",
        okv ? "" : "~", MB(tv), okp ? "" : "~", MB(tp), oks ? "" : "~", MB(ts));
  (void)sets;
  (void)now;
  Log("%s%s", l.b, l.cut ? " ..." : "");
}

// R132: one line with the release counters (at each mission load, at the shutdown signal, at a latch).
void RelStatus(const char* why) {
  Log("dlss release: status %s: %llu set(s) / %llu feature(s) released this session; %llu evaluation(s) of a released "
      "handle refused; %llu DCS release(s) of one swallowed; %llu set(s) refused by the guard; %llu fault(s), %llu failed "
      "release(s); %s%s",
      why, static_cast<unsigned long long>(g_ourSets.load()), static_cast<unsigned long long>(g_ourFeats.load()),
      static_cast<unsigned long long>(g_refusedEvals.load()), static_cast<unsigned long long>(g_swallowed.load()),
      static_cast<unsigned long long>(g_refusedSets.load()), static_cast<unsigned long long>(g_relFaults.load()),
      static_cast<unsigned long long>(g_relFailed.load()),
      g_relLatched.load() ? "OFF for this session: " : g_noMore.load() ? "stopped" : g_relOn.load() ? "on" : "paused",
      g_relLatched.load() ? g_latchWhy : "");
}

// A DLSS-SR creation (from CreateHook, after the original). t0: just before the original. Returns the text appended to
// the create line.
// Cheeky's deferred focus-view handle (native/cheeky/source/src/dcs_deferred_feature.inc:
// struct DcsDeferredHandle { unsigned id; unsigned magic; }, ids from 0x7FD00000, magic 'DCSF').
constexpr uint32_t kCheekyFirstId = 0x7FD00000u, kCheekyMagic = 0x44435346u;
bool g_cheekyLogged = false;
inline bool IsCheekyStandIn(const void* h) {
  uint32_t v[2] = {};
  return h && SafeRead(h, v, sizeof v) && (v[1] == kCheekyMagic || v[0] >= kCheekyFirstId);
}

void NoteCreate(int64_t t0, uint32_t seq, void** handle, int cls, uint32_t outW, uint32_t outH, int r, const Meas& m0,
                const Meas& m1, char* tail, size_t tn) {
  std::lock_guard<std::mutex> lock(g_mx);
  const bool newLoad = !g_load || t0 - g_lastCreate > Ticks(kLoadGapSec);
  if (newLoad) {
    if (g_loadOpen) LoadTotalsLocked(t0);  // (a load closed by the next one before the worker saw it)
    if (g_load && g_verbose) SummaryLocked("mission load", t0);
    if (g_load && g_relKey) RelStatus("at a mission load");  // R132
    ++g_load;
    g_loadOpen = true;
    g_loadStart = t0;
    g_loadFirst = g_n.load();
  }
  const uint32_t n = g_n.load();
  bool seen = false;
  for (uint32_t i = g_setFirst; i < n && !newLoad; ++i)
    if (g_f[i].set == g_set && g_f[i].outW == outW && g_f[i].outH == outH) seen = true;
  const bool newSet = newLoad || (seen && (g_prevW != outW || g_prevH != outH));
  if (newSet) {
    if (g_set)
      for (uint32_t i = 0; i < n; ++i) {
        int64_t z = 0;
        if (Live(g_f[i]) && g_f[i].superQpc.compare_exchange_strong(z, t0)) g_f[i].superBy = g_set + 1;
      }
    ++g_set;
    g_setFirst = n;
  }
  g_prevW = outW, g_prevH = outH;
  g_lastCreate = t0;
  ++g_changes;
  g_newestSetA.store(g_set, std::memory_order_release);  // R132
  g_lastCreateA.store(t0, std::memory_order_release);
  g_changeGen.fetch_add(1, std::memory_order_acq_rel);
  void* h = nullptr;
  uint32_t id = 0;
  const bool haveH = handle && SafeRead(handle, &h, sizeof(h)) && h;
  if (haveH) SafeRead(h, &id, sizeof(id));
  // regress-07: Cheeky's stand-in for a focus view (DLSS 5 / Foveated SR defer DCS's own feature): an opaque handle
  // { id >= 0x7FD00000, 'DCSF' }, not an NGX feature. Never tracked (so never released by R132), and its creation
  // measures nothing (the real feature, if any, is made later inside Cheeky): said once.
  if (haveH && IsCheekyStandIn(h)) {
    snprintf(tail, tn, "; life: Cheeky's stand-in handle (id 0x%x), not tracked", id);
    if (!g_cheekyLogged) {
      g_cheekyLogged = true;
      Log("dlss life: Cheeky defers DCS's DLSS feature of the focus views (stand-in handles, ids from 0x7FD00000): those "
          "are not NGX features; the lifetime, release and VRAM lines here cover only DCS's real features (the periphery)");
    }
    return;
  }
  const int64_t dv = static_cast<int64_t>(m1.local - m0.local), dp = static_cast<int64_t>(m1.privBytes - m0.privBytes),
                ds = static_cast<int64_t>(m1.statsBytes - m0.statsBytes);
  const bool okv = m0.vram && m1.vram, okp = m0.priv && m1.priv, oks = m0.stats && m1.stats;
  char sv[32] = "n/a", sp[32] = "n/a", ss[32] = "n/a";
  if (okv) snprintf(sv, sizeof(sv), "%+.1f MB", MB(dv));
  if (okp) snprintf(sp, sizeof(sp), "%+.1f MB", MB(dp));
  if (oks) snprintf(ss, sizeof(ss), "%+.1f MB", MB(ds));
  snprintf(tail, tn, "; life: set %u, load %u; VRAM local %s, private %s, DLSS stats %s", g_set, g_load, sv, sp, ss);
  if (r != kNgxSuccess || !haveH) return;  // nothing to track
  if (n >= kMax) {
    g_dropped.fetch_add(1);
    if (!g_fullLogged) Log("dlss life: entry table full (%u); later DLSS creations are not tracked", kMax);
    g_fullLogged = true;
    return;
  }
  Feat& f = g_f[n];
  ResetEntry(f);
  f.handle = h, f.id = id, f.seq = seq, f.set = g_set, f.load = g_load, f.cls = cls, f.outW = outW, f.outH = outH;
  f.createQpc = t0;
  f.vramOk = okv, f.privOk = okp, f.statsOk = oks, f.vramDelta = dv, f.privDelta = dp, f.statsDelta = ds;
  g_n.store(n + 1, std::memory_order_release);
}

void NoteRelease(int i, const void* h, int r) {
  std::lock_guard<std::mutex> lock(g_mx);
  ++g_changes;
  if (r != kNgxSuccess) {
    Log("dlss life: ReleaseFeature(0x%llx) by DCS failed 0x%x", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)),
        static_cast<unsigned>(r));
    return;
  }
  g_releases.fetch_add(1);
  if (i < 0) {
    if (!IsCheekyStandIn(h))  // regress-07: Cheeky's stand-ins are never tracked (NoteCreate)
      Log("dlss life: DCS released an untracked DLSS handle 0x%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)));
    return;
  }
  Feat& f = g_f[i];
  f.released = true;
  const int64_t le = f.lastEval.load();
  char last[48] = "never";
  if (le) snprintf(last, sizeof(last), "last %.1f s ago", Sec(Now() - le));
  Log("dlss life: DCS released id %u (set %u, load %u, %c): evaluated %llu times, %s", f.id, f.set, f.load,
      ClassLetter(f.cls), static_cast<unsigned long long>(f.evals.load()), last);
}

// The trampoline: g_*Orig, or (in the instant between the detour's slot switch and the g_*Orig store, which DCS's
// render thread can hit: it evaluates every frame) the detour's own trampoline, written before the switch.
inline EvalFn EvalOrig() {
  const EvalFn o = g_evalOrig.load(std::memory_order_acquire);
  return o ? o : reinterpret_cast<EvalFn>(g_eval.tramp);
}
inline ReleaseFn ReleaseOrig() {
  const ReleaseFn o = g_releaseOrig.load(std::memory_order_acquire);
  return o ? o : reinterpret_cast<ReleaseFn>(g_release.tramp);
}

// ---- R132: release of idle DLSS sets ([DLSS] ReleaseIdleSets=1, opt-in, default 0) ---------------------------------
// R131 (live): at every load DCS creates two sets of four features about 1 s apart and evaluates only the second; the
// previous load's sets are never evaluated again; DCS never calls ReleaseFeature; it also creates a set of four while
// it closes. Each idle set holds about 0.66-0.7 GB of private memory. R130's harness: a release returns nothing at
// once (NGX keeps the memory) but the next creations reuse it, so releasing stops the growth per load.
// The rule (agreed with Dev):
//   - Candidates: an older set none of whose handles was evaluated after a newer set was created
//     (evalsAfterSuper == 0 on every handle; a set evaluated BEFORE it was superseded qualifies).
//   - Proof of replacement: every live handle of the newest set has >= N evaluations ([DLSS] ReleaseAfterEvals,
//     default 300) since the last mission event (onMissionLoadBegin / onSimulationStop / slot change) and since its
//     creation, and the load has closed (2 s without a creation).
//   - Guard before: a candidate handle evaluated after it was superseded (even once) refuses its set (logged once;
//     stricter than "for this load": the count never goes back to 0, so for the session).
//   - Guard after: the released handles are kept in a persistent guard block (never freed; found again by a later
//     payload through the process environment). An evaluate of one never reaches NGX: it returns
//     NVSDK_NGX_Result_FAIL_FeatureNotFound and switches releasing off for the session. A ReleaseFeature by DCS on
//     one is swallowed (success, no double free). After a payload stop the two hooks' slots point at small persistent
//     filters in the guard block that do the same lookup in front of the trampolines. A new creation that gets a
//     released handle's address back (NGX reuses memory) clears that address from the block first.
//   - Where: on DCS's render thread, in the evaluate hook of a newest-set handle after NGX returned success; one set
//     per frame (every newest handle evaluated once more in between); never while a load is open, never after the
//     payload stop or DCS's shutdown signal. The set created while DCS closes is the newest set and never evaluated:
//     the proof never holds after it, so it (and everything older) is left alone.
//   - Safety: the release step runs under SEH (our bookkeeping and NGX's ReleaseFeature); a fault, a failed release
//     or a full guard block latches releasing off; handles already in the block stay guarded.
//   - Logging: one line per release (set, handles, why, private and DLSS-stats deltas), one line per refused set, a
//     status line at each mission load and at shutdown.
constexpr uint32_t kGuardMagic = 0x32333152;  // "R132"
constexpr uint32_t kGuardCap = (kPage - 64) / 8;
const wchar_t* const kGuardEnv = L"DCSQV_DLSS_RELEASE_GUARD";
void* const kTomb = reinterpret_cast<void*>(static_cast<uintptr_t>(1));  // a cleared slot (never a handle)
struct GuardData {  // the block's data page (read-write)
  uint32_t magic;
  std::atomic<uint32_t> count;  // slots in use (cleared ones included); the filters scan [0, count)
  void* evalTramp;              // where the filters go on: the detours' trampolines
  void* relTramp;
  uint64_t reserved[5];
  std::atomic<void*> h[kGuardCap];
};
static_assert(sizeof(GuardData) == kPage, "one page");
constexpr size_t kEvalFilterOff = 0, kRelFilterOff = 64;
uint8_t* g_guardBase = nullptr;  // code page (+kPage: GuardData)
inline GuardData* Gd() { return g_guardBase ? reinterpret_cast<GuardData*>(g_guardBase + kPage) : nullptr; }

// The persistent filter (x64, 45 bytes): the handle (rdx for EvaluateFeature, rcx for ReleaseFeature) against the
// block's slots; a match returns `refuse` without calling NGX, anything else jumps to the trampoline untouched.
//   mov r10d,[count]; lea rax,[h]; test r10,r10; jz pass; loop: cmp rdx|rcx,[rax]; je refuse; add rax,8; dec r10;
//   jnz loop; pass: jmp [tramp]; refuse: mov eax,imm32; ret
void WriteFilter(uint8_t* code, bool handleInRdx, int32_t refuse, size_t trampOff) {
  uint8_t* data = g_guardBase + kPage;
  const auto rel = [](const uint8_t* at, size_t len, const uint8_t* target) {
    return static_cast<int32_t>(target - (at + len));
  };
  uint8_t c[45] = {0x44, 0x8B, 0x15, 0, 0, 0, 0, 0x48, 0x8D, 0x05, 0, 0, 0, 0, 0x4D, 0x85, 0xD2, 0x74, 0x0E,
                   0x48, 0x3B, static_cast<uint8_t>(handleInRdx ? 0x10 : 0x08), 0x74, 0x0F, 0x48, 0x83, 0xC0, 0x08,
                   0x49, 0xFF, 0xCA, 0x75, 0xF2, 0xFF, 0x25, 0, 0, 0, 0, 0xB8, 0, 0, 0, 0, 0xC3};
  const int32_t dCount = rel(code + 0, 7, data + offsetof(GuardData, count));
  const int32_t dH = rel(code + 7, 7, data + offsetof(GuardData, h));
  const int32_t dT = rel(code + 33, 6, data + trampOff);
  memcpy(c + 3, &dCount, 4);
  memcpy(c + 10, &dH, 4);
  memcpy(c + 35, &dT, 4);
  memcpy(c + 40, &refuse, 4);
  memcpy(code, c, sizeof(c));
}
// An earlier payload's guard block (named by the process environment), taken over so that its released handles stay
// guarded through this payload's hooks. Any key that installs a DLSS hook adopts it (a payload with only Instrument or
// PeripheryPreset must not lose the guard). True when this payload has a block.
bool GuardAdopt() {
  if (g_guardBase) return true;
  wchar_t v[32] = {};
  if (GetEnvironmentVariableW(kGuardEnv, v, 32) > 0) {
    const unsigned long long a = wcstoull(v, nullptr, 16);
    uint8_t* base = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(a));
    uint32_t magic = 0;
    uint8_t code[3] = {};
    if (base && !(a & (kPage - 1)) && SafeRead(base + kPage, &magic, 4) && magic == kGuardMagic &&
        SafeRead(base, code, 3) && code[0] == 0x44 && code[1] == 0x8B && code[2] == 0x15) {
      g_guardBase = base;
      GuardData* d = Gd();
      if (g_eval.tramp) d->evalTramp = g_eval.tramp;
      if (g_release.tramp) d->relTramp = g_release.tramp;
      uint32_t live = 0;
      for (uint32_t i = 0; i < d->count.load(); ++i) live += d->h[i].load() != kTomb;
      Log("dlss release: guard block of an earlier payload adopted (%u released handle(s) still guarded)", live);
      return true;
    }
  }
  return false;
}
// The guard block: this payload's, an earlier payload's (adopted), or a new one. False: no memory.
bool GuardEnsure() {
  if (GuardAdopt()) return true;
  auto* p = static_cast<uint8_t*>(VirtualAlloc(nullptr, 2 * kPage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!p) return false;
  memset(p, 0xCC, kPage);
  g_guardBase = p;
  GuardData* d = Gd();
  d->magic = kGuardMagic;
  d->evalTramp = g_eval.tramp;
  d->relTramp = g_release.tramp;
  WriteFilter(p + kEvalFilterOff, true, kNgxFeatureNotFound, offsetof(GuardData, evalTramp));
  WriteFilter(p + kRelFilterOff, false, kNgxSuccess, offsetof(GuardData, relTramp));
  DWORD old;
  if (!VirtualProtect(p, kPage, PAGE_EXECUTE_READ, &old)) {
    g_guardBase = nullptr;
    VirtualFree(p, 0, MEM_RELEASE);
    return false;
  }
  FlushInstructionCache(GetCurrentProcess(), p, kPage);
  wchar_t s[32];
  swprintf_s(s, L"%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(p)));
  SetEnvironmentVariableW(kGuardEnv, s);
  return true;
}
// Lock-free: is h a handle we released (or are releasing)? Any thread.
inline bool GuardHas(const void* h) {
  GuardData* d = Gd();
  if (!d || !h) return false;
  const uint32_t n = d->count.load(std::memory_order_acquire);
  for (uint32_t i = 0; i < n; ++i)
    if (d->h[i].load(std::memory_order_relaxed) == h) return true;
  return false;
}
inline bool GuardAny() {
  GuardData* d = Gd();
  return d && d->count.load(std::memory_order_relaxed) != 0;
}
// Under g_mx. The slot used, -1 when full.
int GuardAdd(void* h) {
  GuardData* d = Gd();
  if (!d) return -1;
  const uint32_t n = d->count.load();
  for (uint32_t i = 0; i < n; ++i)
    if (d->h[i].load() == kTomb) {
      d->h[i].store(h, std::memory_order_seq_cst);
      return static_cast<int>(i);
    }
  if (n >= kGuardCap) return -1;
  d->h[n].store(h, std::memory_order_seq_cst);
  d->count.store(n + 1, std::memory_order_seq_cst);
  return static_cast<int>(n);
}
void GuardClear(int slot) {
  GuardData* d = Gd();
  if (d && slot >= 0) d->h[slot].store(kTomb, std::memory_order_seq_cst);
}
// A new feature got the address of a handle we released: it is DCS's new feature now (CreateHook, after NGX returned).
uint32_t GuardForget(const void* h) {
  GuardData* d = Gd();
  if (!d || !h) return 0;
  uint32_t k = 0;
  const uint32_t n = d->count.load();
  for (uint32_t i = 0; i < n; ++i)
    if (d->h[i].load() == h) d->h[i].store(kTomb), ++k;
  return k;
}

void Latch(const char* why) {
  if (g_relLatched.exchange(true)) return;
  g_relOn = false;
  g_latchWhy = why;
  Log("dlss release: OFF for this session: %s; released handles stay guarded", why);
}

// The entry (newest first, released ones included) for a handle, -1 if none. Logging only.
int FindAny(const void* h) {
  const uint32_t n = g_n.load(std::memory_order_acquire);
  for (uint32_t i = n; i-- > 0;)
    if (g_f[i].handle == h) return static_cast<int>(i);
  return -1;
}
// An evaluate of a handle we released: refused before NGX (the guard after).
int RefuseEval(const void* h) {
  const uint64_t k = g_refusedEvals.fetch_add(1) + 1;
  try {
    if (k <= 8) {
      const int i = FindAny(h);
      Log("dlss release: DCS evaluated handle 0x%llx (id %u, set %u) that DcsQvCull released: refused before NGX "
          "(0x%x FeatureNotFound)%s",
          static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(h)), i >= 0 ? g_f[i].id : 0u,
          i >= 0 ? g_f[i].set : 0u, static_cast<unsigned>(kNgxFeatureNotFound), k == 8 ? "; further ones counted only" : "");
    }
    Latch("DCS evaluated a released handle (guard after)");
  } catch (...) {
  }
  return kNgxFeatureNotFound;
}

// The release step (render thread, under g_mx). No C++ objects with destructors (SEH).
struct RelOut {
  int what = 0;  // 0 nothing to do, 1 released, 2 set refused (guard before), 3 busy (retry), 4 guard full, 5 release failed
  uint32_t set = 0, by = 0, load = 0, count = 0, newest = 0, firstId = 0, lastId = 0;
  int idx[16] = {};
  uint64_t newestMin = 0, lifetime = 0, after = 0;
  int64_t supQpc = 0, lastEval = 0;
  bool privOk = false, statsOk = false;
  int64_t privDelta = 0, statsDelta = 0;
  int failResult = 0;
  bool proof = false;  // the newest set's proof held (what 0: then no candidate)
};
// Tests: the release step faults on this handle (stands for a fault inside NGX's ReleaseFeature or our bookkeeping).
const void* g_testFaultOn = nullptr;
void ReleaseStepImpl(int64_t now, RelOut* o) {
  const uint32_t n = g_n.load(std::memory_order_acquire);
  const uint32_t newest = g_set;
  const uint64_t need = g_relN.load();
  const uint32_t gen = g_gateGen.load(std::memory_order_acquire);
  // Proof: every live handle of the newest set evaluated >= N times since the last event.
  uint64_t mn = 0;
  uint32_t nh = 0;
  for (uint32_t i = 0; i < n; ++i) {
    const Feat& f = g_f[i];
    if (f.set != newest || !Live(f)) continue;
    const uint64_t e = f.gateGen.load() == gen ? f.gateEvals.load() : 0;
    mn = nh ? (std::min)(mn, e) : e;
    ++nh;
  }
  o->newest = newest, o->newestMin = mn;
  if (!nh || mn < need || now - g_lastCreate <= Ticks(kLoadDoneSec)) return;  // (the load closes 2 s after its last creation)
  o->proof = true;
  // The oldest candidate set.
  for (uint32_t s = 1; s < newest; ++s) {
    uint32_t cnt = 0;
    bool unsup = false, used = false, refused = false;
    for (uint32_t i = 0; i < n; ++i) {
      const Feat& f = g_f[i];
      if (f.set != s || !Live(f)) continue;
      ++cnt;
      unsup = unsup || !f.superQpc.load();
      used = used || f.evalsAfterSuper.load() != 0;
      refused = refused || f.refused;
    }
    if (!cnt || unsup || refused || cnt > 16) continue;
    o->set = s, o->count = 0, o->lifetime = 0, o->after = 0, o->lastEval = 0;
    for (uint32_t i = 0; i < n; ++i) {
      Feat& f = g_f[i];
      if (f.set != s || !Live(f)) continue;
      if (!o->count) o->firstId = f.id, o->load = f.load, o->by = f.superBy.load(), o->supQpc = f.superQpc.load();
      o->lastId = f.id;
      o->idx[o->count++] = static_cast<int>(i);
      o->lifetime += f.evals.load();
      o->after += f.evalsAfterSuper.load();
      o->lastEval = (std::max)(o->lastEval, f.lastEval.load());
      if (used) f.refused = true;
    }
    if (used) {  // the guard before
      o->what = 2;
      return;
    }
    // Guard the handles first, then make sure no evaluate is inside NGX right now (another thread could hold one of
    // them): any evaluate that starts from here on sees the guard.
    int slots[16];
    for (uint32_t k = 0; k < o->count; ++k) {
      slots[k] = GuardAdd(g_f[o->idx[k]].handle);
      if (slots[k] < 0) {
        for (uint32_t j = 0; j < k; ++j) GuardClear(slots[j]);
        o->what = 4;
        return;
      }
    }
    bool late = false;
    for (uint32_t k = 0; k < o->count; ++k) late = late || g_f[o->idx[k]].evalsAfterSuper.load() != 0;
    // No NGX creation may run beside our release (DCS creates on another thread, e.g. the set made while it closes):
    // CreateHook counts itself in before calling NGX and waits while g_releasing is set.
    g_releasing.store(1, std::memory_order_seq_cst);
    if (g_inFlight.load(std::memory_order_seq_cst) != 0 || g_creating.load(std::memory_order_seq_cst) != 0 || late) {
      g_releasing.store(0, std::memory_order_seq_cst);
      for (uint32_t k = 0; k < o->count; ++k) GuardClear(slots[k]);
      if (late) {
        for (uint32_t k = 0; k < o->count; ++k) g_f[o->idx[k]].refused = true;
        o->what = 2;
      } else {
        o->what = 3;
      }
      return;
    }
    uint64_t p0 = 0, p1 = 0, s0 = 0, s1 = 0;
    const bool pa = PrivateBytes(&p0), sa = DlssStats(&s0);
    const ReleaseFn rel = ReleaseOrig();
    int bad = 0;
    for (uint32_t k = 0; k < o->count; ++k) {
      Feat& f = g_f[o->idx[k]];
      if (g_testFaultOn && f.handle == g_testFaultOn) RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
      f.relResult = rel(f.handle);  // NGX frees the feature (the handle stays in the guard block)
      f.ours = true;
      f.released = true;
      if (f.relResult != kNgxSuccess && !bad) bad = f.relResult;
    }
    g_releasing.store(0, std::memory_order_seq_cst);
    o->privOk = pa && PrivateBytes(&p1);
    o->statsOk = sa && DlssStats(&s1);
    o->privDelta = static_cast<int64_t>(p1 - p0), o->statsDelta = static_cast<int64_t>(s1 - s0);
    o->what = bad ? 5 : 1;
    o->failResult = bad;
    return;
  }
}
bool ReleaseStep(int64_t now, RelOut* o) {
  __try {
    ReleaseStepImpl(now, o);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_releasing.store(0, std::memory_order_seq_cst);
    return false;
  }
}
void ReportRelease(const RelOut& o, int64_t now) {
  Line l;
  l.Add("dlss release: released set %u (load %u; ids %u-%u;", o.set, o.load, o.firstId, o.lastId);
  for (uint32_t k = 0; k < o.count; ++k) {
    const Feat& f = g_f[o.idx[k]];
    l.Add(" %c 0x%llx%s", ClassLetter(f.cls), static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(f.handle)),
          f.relResult == kNgxSuccess ? "" : " (NGX FAILED)");
  }
  char last[64] = "never evaluated";
  if (o.lastEval)
    snprintf(last, sizeof(last), "%llu evaluations before (%u handles), last %.1f s ago",
             static_cast<unsigned long long>(o.lifetime), o.count, Sec(now - o.lastEval));
  char pv[32] = "n/a", sv[32] = "n/a";
  if (o.privOk) snprintf(pv, sizeof(pv), "%+.1f MB", MB(o.privDelta));
  if (o.statsOk) snprintf(sv, sizeof(sv), "%+.1f MB", MB(o.statsDelta));
  l.Add("): idle since superseded by set %u %.1f s ago (0 evaluations since; %s); newest set %u has >= %llu evaluations "
        "per handle since the last mission event (min %llu); private %s, DLSS stats %s; %llu set(s) / %llu feature(s) "
        "released this session",
        o.by, Sec(now - o.supQpc), last, o.newest, static_cast<unsigned long long>(g_relN.load()),
        static_cast<unsigned long long>(o.newestMin), pv, sv, static_cast<unsigned long long>(g_ourSets.load()),
        static_cast<unsigned long long>(g_ourFeats.load()));
  Log("%s%s", l.b, l.cut ? " ..." : "");
}

// After a successful evaluate of handle entry i (render thread). Cheap checks first; the step itself under try_lock.
void MaybeRelease(int i) {
  if (i < 0 || g_relLatched.load(std::memory_order_relaxed) || g_noMore.load(std::memory_order_relaxed)) return;
  const Feat& f = g_f[i];
  if (f.set != g_newestSetA.load(std::memory_order_acquire)) return;
  if (f.gateGen.load(std::memory_order_relaxed) != g_gateGen.load(std::memory_order_relaxed) ||
      f.gateEvals.load(std::memory_order_relaxed) < g_relN.load(std::memory_order_relaxed))
    return;
  const int64_t now = Now();
  if (now - g_lastCreateA.load(std::memory_order_acquire) <= Ticks(kLoadDoneSec)) return;
  const uint32_t cg = g_changeGen.load(std::memory_order_acquire);
  if (g_checkedGen.load(std::memory_order_relaxed) == cg) return;  // nothing to release since the last look
  const uint64_t ev = g_evalTotal.load(std::memory_order_relaxed);
  if (g_ourSets.load(std::memory_order_relaxed) && ev - g_lastRelEval.load(std::memory_order_relaxed) < 4) return;
  if (!g_mx.try_lock()) return;  // a creation or a summary right now: next evaluate
  RelOut o;
  const bool ok = ReleaseStep(now, &o);
  if (ok && o.what == 1) {
    g_ourSets.fetch_add(1);
    g_ourFeats.fetch_add(o.count);
  }
  if (ok && (o.what == 1 || o.what == 5)) {
    g_lastRelEval.store(ev);
    ++g_changes;
    g_changeGen.fetch_add(1);
  } else if (ok && o.what == 2) {
    g_refusedSets.fetch_add(1);
    ++g_changes;
    g_changeGen.fetch_add(1);  // look again: an older or newer candidate may remain
  } else if (ok && o.what == 0 && o.proof) {
    g_checkedGen.store(cg);  // proof held, no candidate: wait for a creation, an event or a release
  }
  g_mx.unlock();
  try {
    if (!ok) {
      g_relFaults.fetch_add(1);
      Latch("a fault in the release step (SEH)");
    } else if (o.what == 1) {
      ReportRelease(o, now);
    } else if (o.what == 5) {
      g_relFailed.fetch_add(1);
      ReportRelease(o, now);
      Latch("NGX ReleaseFeature failed");
    } else if (o.what == 2) {
      Log("dlss release: set %u (load %u; ids %u-%u) REFUSED for this session (guard before): %llu evaluation(s) after "
          "set %u was created; DCS still uses it",
          o.set, o.load, o.firstId, o.lastId, static_cast<unsigned long long>(o.after), o.by);
    } else if (o.what == 3) {
      g_relBusy.fetch_add(1);
    } else if (o.what == 4) {
      Latch("the guard block is full");
    }
  } catch (...) {
  }
}

// fg-ghosting: the exposure inputs DCS hands DLSS (a wrong exposure is NVIDIA's first named cause of ghosting in dark
// scenes). Logged on the first four evaluations of the session; no C++ objects (called under SEH).
inline void LogInputs(const NgxParam* p) {
  g_inputsLogged.fetch_add(1);
  D3D11Res* ex = nullptr;
  const bool exOk = p->Get("ExposureTexture", &ex) == kNgxSuccess;
  float pre = 0.f, sc = 0.f, sh = 0.f, jx = 0.f, mvx = 0.f;
  const bool preOk = p->Get("DLSS.Pre.Exposure", &pre) == kNgxSuccess;
  const bool scOk = p->Get("DLSS.Exposure.Scale", &sc) == kNgxSuccess;
  const bool shOk = p->Get("Sharpness", &sh) == kNgxSuccess;
  p->Get("Jitter.Offset.X", &jx);
  p->Get("MV.Scale.X", &mvx);
  int reset = -1;
  p->Get("Reset", &reset);
  Log("dlss inputs: eval exposure texture %s%p, pre-exposure %s%.4f, exposure scale %s%.4f, sharpness %s%.3f, jitter x %.3f, mv scale x %.2f, reset %d",
      exOk ? "" : "(none) ", static_cast<void*>(ex), preOk ? "" : "(none) ", pre, scOk ? "" : "(none) ", sc,
      shOk ? "" : "(none) ", sh, jx, mvx, reset);
}

// ---- the edge repair and the injection ([DLSS] EdgeRepair*: drep) -----------------------------------------------
// In namespace life, next to the evaluate hook that runs them (EvalHook: drep::Before, NGX, drep::After); after the
// lifetime code, whose IsCheekyStandIn / SafeRead it uses.
