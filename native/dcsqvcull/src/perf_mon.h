// R30 field diagnostics (section 5, L1-L7) and the GPU-bound governor's
// driver (R30 proposal 1). Worker thread only, about once per second; the
// render thread only feeds perfgov's frame sampler (gov.h) from the collect
// hook. Every line goes through Log (UTF-8, log_utf8.h).
//
// Lines (examples in R30 / the report):
//   env:        once at start, once when DCS's GPU is known, once when the
//               view layout is known; repeated every 30 min (8 MB tail)
//   perf:       every [Log] PerfIntervalSec (10 s): fps, frame p50/p95,
//               render-thread busy, GPU busy (D3DKMT, any vendor; NVML as a
//               fallback), verdict CPU|GPU|mixed|capped, engine, governor
//   features:   the 18 production optimizations on/idle/latched/off with a
//               short reason, on change (at most every 10 s) and every 60 s
//   warmup:     shader-variant compile start and end
//   toggle:     kill switch: the 10 s before and the 10 s after (2 s settle)
//   vram:       every [Log] VramIntervalSec (60 s): DXGI local budget/usage, then the peak use and the lowest budget
//               of the seconds since the last line (D3DKMT)
//   governor:   every stage change, with its evidence
//
// GPU busy: the 3D engine nodes' running time (D3DKMTQueryStatistics, the
// counter Task Manager shows), whole adapter (DCS + compositor + streamer)
// and DCS's own share. No D3D call is made on DCS's device or context.
// Render-thread busy: QueryThreadCycleTime of DCS's render thread over the
// wall time: the thread our pass hooks run on (shadow batching's pass hook,
// else either recorder's render-entry thread); the collect call runs on pool
// threads and is not it. No busy % (no verdict) until one of them has run.
//
// Included once from main.cpp inside its anonymous namespace, after the
// recorders, shadow_inst.h and split_filter.h.
#pragma once

// [Log] FrameBudget (main/diag.inc): its line right after each perf line, with DCS's GPU from the same seconds.
void BudgetPerfTail(double dcsPct, double allPct, double fps);

namespace perfmon {

// ---------------------------------------------------------------------------
// DCS's device and adapter
// ---------------------------------------------------------------------------
// AddRef'd, or null while no feature has seen DCS's device yet.
ID3D11Device* DcsDevice() {
  {
    std::lock_guard<std::mutex> lock(shadowinst::g_mutex);
    if (shadowinst::g_device) {
      shadowinst::g_device->AddRef();
      return shadowinst::g_device;
    }
  }
  if (sfilt::Ctx* c = sfilt::g_ctx.load()) {
    ID3D11Device* d = nullptr;
    c->GetDevice(&d);
    return d;
  }
  return pdev::Device();  // [General] PerceptionOnly (perception_device.h)
}

// DCS's render thread: the thread our pass hooks run on (0 = not seen yet).
DWORD RenderTid() {
  if (DWORD t = shadowbatch::g_renderThread) return t;
  if (DWORD t = gbrec::g_renderTid) return t;
  return shrec::g_renderTid;
}

struct Adapter {
  IDXGIAdapter3* a3 = nullptr;
  DXGI_ADAPTER_DESC1 desc{};
  bool haveDesc = false;
  bool fromDcs = false;    // DCS's device's adapter (else the first adapter)
  std::string driver;      // UMD version a.b.c.d
  int commandLists = -1;   // D3D11 THREADING.DriverCommandLists of DCS's device (-1 unknown)
  int featureLevel = 0;
};
Adapter g_ad;

void SetAdapter(IDXGIAdapter* a) {
  IDXGIAdapter1* a1 = nullptr;
  if (SUCCEEDED(a->QueryInterface(__uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&a1))) && a1) {
    g_ad.haveDesc = SUCCEEDED(a1->GetDesc1(&g_ad.desc));
    a1->Release();
  }
  LARGE_INTEGER umd{};
  if (SUCCEEDED(a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd))) {
    char b[48];
    snprintf(b, sizeof(b), "%u.%u.%u.%u", HIWORD(umd.HighPart), LOWORD(umd.HighPart), HIWORD(umd.LowPart),
             LOWORD(umd.LowPart));
    g_ad.driver = b;
  }
  if (g_ad.a3) g_ad.a3->Release();
  g_ad.a3 = nullptr;
  a->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&g_ad.a3));
}

bool OpenDcsAdapter() {
  ID3D11Device* dev = DcsDevice();
  if (!dev) return false;
  IDXGIDevice* dx = nullptr;
  IDXGIAdapter* a = nullptr;
  if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dx))) && dx) {
    dx->GetAdapter(&a);
    dx->Release();
  }
  D3D11_FEATURE_DATA_THREADING th{};
  if (SUCCEEDED(dev->CheckFeatureSupport(D3D11_FEATURE_THREADING, &th, sizeof(th))))
    g_ad.commandLists = th.DriverCommandLists ? 1 : 0;
  g_ad.featureLevel = static_cast<int>(dev->GetFeatureLevel());
  dev->Release();
  if (!a) return false;
  SetAdapter(a);
  a->Release();
  g_ad.fromDcs = true;
  return true;
}

// The first DXGI adapter (DCS's device not seen: no shadow instancing and no
// split filter). dxgi.dll is DCS's; nothing is linked.
bool OpenFirstAdapter() {
  HMODULE m = GetModuleHandleW(L"dxgi.dll");
  using Fn = HRESULT(WINAPI*)(REFIID, void**);
  auto create = m ? reinterpret_cast<Fn>(GetProcAddress(m, "CreateDXGIFactory1")) : nullptr;
  IDXGIFactory1* f = nullptr;
  if (!create || FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f))) || !f) return false;
  IDXGIAdapter1* a = nullptr;
  const bool ok = SUCCEEDED(f->EnumAdapters1(0, &a)) && a;
  if (ok) {
    SetAdapter(a);
    a->Release();
  }
  f->Release();
  return ok;
}

struct Vram {
  bool ok = false;
  uint64_t budget = 0, usage = 0, nlUsage = 0;
};
// DXGI on the worker thread, while the render thread uses the immediate context: against the letter of D3D11's
// threading rule (the query goes to the adapter, not to the device; no trouble seen from it). Left here: it runs once
// per [Log] VramIntervalSec (60 s). At the render thread's frame end it would need a request, the result handed back
// and a3 kept alive across the two threads (this one replaces and releases it), and OpenDcsAdapter's GetAdapter would
// still be here.
Vram ReadVram() {
  Vram v;
  DXGI_QUERY_VIDEO_MEMORY_INFO i{};
  if (g_ad.a3 && SUCCEEDED(g_ad.a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &i))) {
    v.ok = true;
    v.budget = i.Budget;
    v.usage = i.CurrentUsage;
  }
  if (g_ad.a3 && SUCCEEDED(g_ad.a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &i)))
    v.nlUsage = i.CurrentUsage;
  return v;
}

// ---------------------------------------------------------------------------
// GPU busy (D3DKMT, gdi32 exports resolved at run time)
// ---------------------------------------------------------------------------
struct Kmt {
  using QsFn = NTSTATUS(APIENTRY*)(const D3DKMT_QUERYSTATISTICS*);
  using OpenFn = NTSTATUS(APIENTRY*)(D3DKMT_OPENADAPTERFROMLUID*);
  using InfoFn = NTSTATUS(APIENTRY*)(const D3DKMT_QUERYADAPTERINFO*);
  using CloseFn = NTSTATUS(APIENTRY*)(const D3DKMT_CLOSEADAPTER*);
  using VmFn = NTSTATUS(APIENTRY*)(D3DKMT_QUERYVIDEOMEMORYINFO*);
  QsFn qs = nullptr;
  VmFn vm = nullptr;
  CloseFn close = nullptr;
  D3DKMT_HANDLE adapter = 0;  // open while the memory is sampled (VramSecond)
  bool ok = false;
  LUID luid{};
  std::vector<ULONG> nodes;  // 3D engine nodes (node 0 when the metadata is not available)
  // The previous sample per node and whether it is there (a flag, not a sentinel: D3DKMT's RunningTime can be
  // negative; node 0 of the RTX 5090 reads about -3.0e9 x 100 ns and still counts up, so -1 as "none" made
  // every sample of that node invalid and the GPU busy line n/a).
  std::vector<LONGLONG> lastAll, lastProc;
  std::vector<char> haveAll, haveProc;
  // The process query never answered with either handle kind (STATUS_INVALID_PARAMETER for a process that has no
  // device on this adapter, or for a LIMITED handle): DCS's share stays n/a, no more switching / logging.
  bool procUnsupported = false, procEver = false;
  uint32_t procProbe = 0;  // while unsupported: samples since the last probe (one query per kKmtProbe samples)
  int64_t lastQpc = 0;
  // This process for D3DKMT_QUERYSTATISTICS_PROCESS_NODE ("(dcs N%)"). The
  // query needs PROCESS_QUERY_INFORMATION: a PROCESS_QUERY_LIMITED_INFORMATION
  // handle makes every process query fail with STATUS_INVALID_PARAMETER
  // (0xC000000D) [M 2026-10-12, Windows 11 26300, RTX 5090: the pseudo handle
  // and a QUERY_INFORMATION handle answer, LIMITED never], which was the
  // permanent "(dcs n/a)" since the switch away from the pseudo handle.
  // selfKind: 0 = that real handle, 1 = the pseudo handle; after kKmtRetry
  // seconds without one process answer the other kind is tried (each switch
  // logged with the status), so the share recovers whatever stops one kind.
  HANDLE self = nullptr;
  int selfKind = 0;
  int procFails = 0;  // consecutive samples without a process answer
  int allFails = 0;   // consecutive samples whose adapter query failed (KmtSample: false)
  NTSTATUS procStatus = 0;  // the last failed process query's status
  uint32_t switches = 0;
};
Kmt g_kmt;
constexpr int kKmtRetry = 5;
constexpr uint32_t kKmtProbe = 60;
std::atomic<uint64_t> g_kmtReopens{0};  // D3DKMT re-opened after its adapter queries failed (LUID change)
uint32_t g_kmtSwitchLogs = 0;

// The handle the process queries use now.
inline HANDLE KmtSelf() { return g_kmt.self ? g_kmt.self : GetCurrentProcess(); }
// Opens this process's handle of kind `kind` (0: real, PROCESS_QUERY_INFORMATION;
// 1: the pseudo handle). A failed OpenProcess leaves the pseudo handle.
void KmtSetSelf(int kind) {
  if (g_kmt.self) CloseHandle(g_kmt.self);
  g_kmt.self = kind == 0 ? OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, GetCurrentProcessId()) : nullptr;
  g_kmt.selfKind = g_kmt.self ? 0 : 1;
}

void KmtClose() {
  if (g_kmt.self) CloseHandle(g_kmt.self);
  if (g_kmt.adapter && g_kmt.close) {
    D3DKMT_CLOSEADAPTER c{};
    c.hAdapter = g_kmt.adapter;
    g_kmt.close(&c);
  }
  g_kmt = Kmt();
}

bool KmtOpen(LUID luid) {
  KmtClose();
  HMODULE g = GetModuleHandleW(L"gdi32.dll");
  if (!g) g = LoadLibraryExW(L"gdi32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!g) return false;
  g_kmt.qs = reinterpret_cast<Kmt::QsFn>(GetProcAddress(g, "D3DKMTQueryStatistics"));
  auto open = reinterpret_cast<Kmt::OpenFn>(GetProcAddress(g, "D3DKMTOpenAdapterFromLuid"));
  auto info = reinterpret_cast<Kmt::InfoFn>(GetProcAddress(g, "D3DKMTQueryAdapterInfo"));
  g_kmt.close = reinterpret_cast<Kmt::CloseFn>(GetProcAddress(g, "D3DKMTCloseAdapter"));
  g_kmt.vm = reinterpret_cast<Kmt::VmFn>(GetProcAddress(g, "D3DKMTQueryVideoMemoryInfo"));
  if (!g_kmt.qs) return false;
  D3DKMT_QUERYSTATISTICS q{};
  q.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
  q.AdapterLuid = luid;
  if (g_kmt.qs(&q) != 0) return false;
  const ULONG n = q.QueryResult.AdapterInformation.NodeCount;
  if (!n || n > 256) return false;
  D3DKMT_OPENADAPTERFROMLUID o{};
  o.AdapterLuid = luid;
  if (open && info && open(&o) == 0) {
    for (ULONG i = 0; i < n; ++i) {
      D3DKMT_NODEMETADATA m{};
      m.NodeOrdinalAndAdapterIndex = i;
      D3DKMT_QUERYADAPTERINFO qi{};
      qi.hAdapter = o.hAdapter;
      qi.Type = KMTQAITYPE_NODEMETADATA;
      qi.pPrivateDriverData = &m;
      qi.PrivateDriverDataSize = sizeof(m);
      if (info(&qi) == 0 && m.NodeData.EngineType == DXGK_ENGINE_TYPE_3D) g_kmt.nodes.push_back(i);
    }
    g_kmt.adapter = o.hAdapter;
  }
  if (g_kmt.nodes.empty()) g_kmt.nodes.push_back(0);
  g_kmt.luid = luid;
  KmtSetSelf(0);
  g_kmt.lastAll.assign(g_kmt.nodes.size(), 0);
  g_kmt.lastProc.assign(g_kmt.nodes.size(), 0);
  g_kmt.haveAll.assign(g_kmt.nodes.size(), 0);
  g_kmt.haveProc.assign(g_kmt.nodes.size(), 0);
  g_kmt.ok = true;
  return true;
}

// Busy percent of the busiest 3D node since the previous call, whole adapter
// and this process; false on the first call or a failed query.
bool KmtSample(double* all, double* proc) {
  if (!g_kmt.ok) return false;
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  LARGE_INTEGER fq;
  QueryPerformanceFrequency(&fq);
  const double wall100ns = g_kmt.lastQpc ? (now.QuadPart - g_kmt.lastQpc) * 1e7 / static_cast<double>(fq.QuadPart) : 0;
  g_kmt.lastQpc = now.QuadPart;
  double bestAll = -1, bestProc = -1;
  bool valid = wall100ns > 0;
  bool procAnswered = false;
  const bool probeNow = g_kmt.procUnsupported && ++g_kmt.procProbe >= kKmtProbe;
  if (probeNow) g_kmt.procProbe = 0;
  for (size_t k = 0; k < g_kmt.nodes.size(); ++k) {
    D3DKMT_QUERYSTATISTICS q{};
    q.Type = D3DKMT_QUERYSTATISTICS_NODE;
    q.AdapterLuid = g_kmt.luid;
    q.QueryNode.NodeId = g_kmt.nodes[k];
    if (g_kmt.qs(&q) != 0) {
      ++g_kmt.allFails;  // SampleSecond re-opens after kKmtRetry (the adapter's LUID may have changed)
      return false;
    }
    const LONGLONG a = q.QueryResult.NodeInformation.GlobalInformation.RunningTime.QuadPart;
    D3DKMT_QUERYSTATISTICS p{};
    p.Type = D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
    p.AdapterLuid = g_kmt.luid;
    p.hProcess = KmtSelf();
    p.QueryProcessNode.NodeId = g_kmt.nodes[k];
    const bool askProc = !g_kmt.procUnsupported || probeNow;
    const NTSTATUS ps = askProc ? g_kmt.qs(&p) : static_cast<NTSTATUS>(0xC000000DL);
    if (ps != 0) g_kmt.procStatus = ps;
    procAnswered |= ps == 0;
    const LONGLONG b = ps == 0 ? p.QueryResult.ProcessNodeInformation.RunningTime.QuadPart : 0;
    if (!g_kmt.haveAll[k]) valid = false;
    if (valid) {
      // A counter that went back (reset / wrap) gives no busy value for this node in this sample.
      if (a >= g_kmt.lastAll[k])
        bestAll = (std::max)(bestAll, 100.0 * static_cast<double>(a - g_kmt.lastAll[k]) / wall100ns);
      if (ps == 0 && g_kmt.haveProc[k] && b >= g_kmt.lastProc[k])
        bestProc = (std::max)(bestProc, 100.0 * static_cast<double>(b - g_kmt.lastProc[k]) / wall100ns);
    }
    g_kmt.lastAll[k] = a;
    g_kmt.haveAll[k] = 1;
    g_kmt.lastProc[k] = b;
    g_kmt.haveProc[k] = ps == 0;
  }
  g_kmt.allFails = 0;
  if (procAnswered) {
    g_kmt.procFails = 0;
    g_kmt.procEver = true;
    if (g_kmt.procUnsupported) {
      g_kmt.procUnsupported = false;
      Log("perf: DCS's GPU share query answers again (%s handle)", g_kmt.selfKind == 0 ? "PROCESS_QUERY_INFORMATION" : "pseudo");
    }
  } else if (!g_kmt.procUnsupported && ++g_kmt.procFails >= kKmtRetry) {
    if (!g_kmt.procEver && g_kmt.switches >= 1) {
      // Neither handle kind ever answered (STATUS_INVALID_PARAMETER: the driver keeps no statistics for a
      // process without a device on this adapter). Degrade: the share n/a, probed once a minute, no switching.
      g_kmt.procUnsupported = true;
      g_kmt.procFails = 0;
      g_kmt.procProbe = 0;
      Log("perf: DCS's GPU share is not available (NTSTATUS 0x%08lx with both handle kinds; the driver answers "
          "per-process statistics only for a process with a device on this adapter); shown as n/a, probed every %u s",
          static_cast<unsigned long>(g_kmt.procStatus), kKmtProbe);
    } else {
      // No process answer for kKmtRetry samples: the other handle kind (its
      // first sample primes again).
      const int from = g_kmt.selfKind;
      KmtSetSelf(1 - from);
      g_kmt.procFails = 0;
      ++g_kmt.switches;
      g_kmt.haveProc.assign(g_kmt.nodes.size(), 0);
      if (g_kmtSwitchLogs < 8) {
        ++g_kmtSwitchLogs;
        Log("perf: DCS's GPU share query failed for %d s (NTSTATUS 0x%08lx with the %s handle); now using the %s "
            "handle",
            kKmtRetry, static_cast<unsigned long>(g_kmt.procStatus), from == 0 ? "PROCESS_QUERY_INFORMATION" : "pseudo",
            g_kmt.selfKind == 0 ? "PROCESS_QUERY_INFORMATION" : "pseudo");
      }
    }
  }
  if (!valid) return false;
  *all = (std::min)(100.0, (std::max)(0.0, bestAll));
  *proc = bestProc < 0 ? -1 : (std::min)(100.0, bestProc);
  return true;
}

// ---------------------------------------------------------------------------
// Per-second samples
// ---------------------------------------------------------------------------
struct Sec {
  double t = 0;  // seconds since the monitor started (QPC)
  uint32_t frames = 0;
  double fps = 0;  // frames / the second's exact length
  double renderPct = -1, gpuPct = -1, dcsPct = -1;
  bool engineOff = false;
  int verdict = perfgov::kNone;
  int stage = 0;
  perfgov::Cap cap;  // the frame-rate cap over the last 5 s (fps 0 = none)
  perfgov::CadenceSecond cad;  // this second's intervals on the cadence's refresh grid (CadenceHzFor; hz 0: not sampled)
};
constexpr int kSecs = 128;
Sec g_sec[kSecs];
int g_secCount = 0;  // total written

const Sec& SecAt(int i) { return g_sec[i % kSecs]; }

struct Agg {
  int n = 0;
  uint32_t frames = 0;
  double seconds = 0, rt = 0, gpu = 0, dcs = 0;
  int rtN = 0, gpuN = 0, dcsN = 0;
  int verdicts[5] = {};
  double Fps() const { return seconds > 0 ? frames / seconds : 0; }
  double Rt() const { return rtN ? rt / rtN : -1; }
  double Gpu() const { return gpuN ? gpu / gpuN : -1; }
  double Dcs() const { return dcsN ? dcs / dcsN : -1; }
};
// Samples with t in (t0, t1], optionally only those with engineOff == off.
Agg Aggregate(double t0, double t1, int off = -1) {
  Agg a;
  for (int i = (std::max)(0, g_secCount - kSecs); i < g_secCount; ++i) {
    const Sec& s = SecAt(i);
    if (s.t <= t0 || s.t > t1 || (off >= 0 && s.engineOff != (off != 0))) continue;
    ++a.n;
    a.frames += s.frames;
    a.seconds += 1.0;
    if (s.renderPct >= 0) a.rt += s.renderPct, ++a.rtN;
    if (s.gpuPct >= 0) a.gpu += s.gpuPct, ++a.gpuN;
    if (s.dcsPct >= 0) a.dcs += s.dcsPct, ++a.dcsN;
    if (s.verdict >= 0 && s.verdict < 5) a.verdicts[s.verdict]++;
  }
  return a;
}

// Most frequent verdict among those with frames; kNone when there are none.
int Majority(const Agg& a) {
  int best = perfgov::kNone, bestN = 0;
  for (int v = 1; v < 5; ++v)
    if (a.verdicts[v] > bestN) best = v, bestN = a.verdicts[v];
  return best;
}

std::string Pct(double v) {
  if (v < 0) return "n/a";
  char b[16];
  snprintf(b, sizeof(b), "%.0f%%", v);
  return b;
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
int64_t g_qpc0 = 0;
double g_lastSecT = 0, g_lastPerfT = 0, g_lastVramT = 0, g_lastFeatT = -1e9, g_lastFeatFullT = -1e9;
double g_dcsAdapterRetryT = 0;  // Tick: the last try for DCS's adapter after the first-adapter fallback
double g_lastEnvT = -1e9, g_lastRollT = 0;
perfgov::CapTracker g_capTrack;
uint64_t g_framesCapAt = 0;
bool g_capHoldLogged = false;
perfgov::CadenceRegime g_cadence;  // the frame-generation cadence the governor judges by GPU ms (inactive: none)
perfgov::CadenceReach g_reach;     // feature-health item 3: out-of-reach hysteresis of the cadence verdict
double g_reachLineT = -1e9;        // the last "target out of reach" line (at most one a minute)
int g_reachSecs = 0;               // out-of-reach seconds since that line
// The refresh a second's intervals are sampled against: the steady cap's at refresh/N (N >= 2), else the running
// cadence's, else the refresh of a cadence a governor pause ended (REVIEW_R3 #6: its first second after the pause), 0: none.
int CadenceHzFor(const perfgov::Cap& cap) {
  return cap.fps > 0 && cap.div >= 2 ? cap.hz : g_cadence.active ? g_cadence.hz : g_cadence.resumeHz;
}
uint64_t g_framesAt = 0, g_framesPerfAt = 0;
HANDLE g_rt = nullptr;
DWORD g_rtTid = 0;
ULONG64 g_rtCycles = 0;
bool g_rtHave = false;
int g_gpuSource = 0;  // 0 none, 1 D3DKMT, 2 NVML
bool g_kmtTried = false;
double g_kmtRetryT = -1e9;  // the last D3DKMT re-open attempt
bool g_gpuLogged = false, g_viewsLogged = false;
int g_viewsRecognised = -1;
double g_firstFrameT = -1;
bool g_noFramesLogged = false;
std::string g_lastFeatures;
// Warm-up.
bool g_warm = false;
double g_warmT0 = 0;
uint32_t g_warmHits0 = 0, g_warmCompiled0 = 0, g_warmKeys0 = 0;
// warmup.json (warmup_status.h): the last state written ("" = none yet), the last ended warm-up, the prewarm's start.
std::string g_warmFileState;
qvwarm::State g_warmLast;
bool g_warmEnded = false;
double g_prewarmSeenT = -1;
// Toggle quantification.
double g_toggleT = -1;
bool g_toggleOff = false;
// Governor.
perfgov::Governor g_gov;
bool g_govAnnounced = false;
uint32_t g_govUsable = 1;
std::string g_envLine, g_gpuLine, g_viewsLine;

double Now() {
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return (q.QuadPart - g_qpc0) * g_qpcToUs / 1e6;
}

// ---------------------------------------------------------------------------
// env lines
// ---------------------------------------------------------------------------
void LogEnvStart() {
  const std::string ver = envinfo::ExeVersion();
  std::string head = envinfo::FirstLineWith(g_dir + L"..\\..\\Logs\\dcs.log", "DCS/");
  if (head.size() > 120) head.resize(120);
  SYSTEM_INFO si{};
  GetSystemInfo(&si);
  char b[1800];
  snprintf(b, sizeof(b),
           "env: DCS %s%s%s%s; CPU %s, %lu logical; OpenXR runtime %s; API layers: %s; streamers/runtimes running: %s",
           ver.empty() ? "?" : ver.c_str(), head.empty() ? "" : " (dcs.log: ", head.c_str(), head.empty() ? "" : ")",
           envinfo::CpuBrand().c_str(), si.dwNumberOfProcessors, envinfo::XrRuntime().c_str(),
           envinfo::XrLayers().c_str(), envinfo::Streamers().c_str());
  g_envLine = b;
  Log("%s", b);
}

void LogGpuEnv() {
  const Vram v = ReadVram();
  char b[700];
  snprintf(b, sizeof(b),
           "env: GPU %s (%s, vendor 0x%04x), driver %s, dedicated %.0f MB, VRAM budget %.0f MB, DCS uses %.0f MB; "
           "DriverCommandLists=%s; feature level %x; GPU busy from %s",
           g_ad.haveDesc ? envinfo::Utf8(g_ad.desc.Description).c_str() : "?",
           g_ad.fromDcs ? "DCS's device" : "first adapter, DCS's device not seen",
           g_ad.haveDesc ? g_ad.desc.VendorId : 0, g_ad.driver.empty() ? "?" : g_ad.driver.c_str(),
           g_ad.haveDesc ? g_ad.desc.DedicatedVideoMemory / 1048576.0 : 0.0, v.ok ? v.budget / 1048576.0 : 0.0,
           v.ok ? v.usage / 1048576.0 : 0.0,
           g_ad.commandLists < 0                                         ? "?"
           : g_ad.commandLists                                            ? "1"
           : defrec::g_allowEmulatedLists.load(std::memory_order_relaxed) ? "0 (recorders on emulated lists)"
                                                                          : "0 (the recorders do not run)",
           static_cast<unsigned>(g_ad.featureLevel),
           g_gpuSource == 1 ? "D3DKMT 3D engine running time" : g_gpuSource == 2 ? "NVML" : "nothing (no GPU verdict)");
  g_gpuLine = b;
  Log("%s", b);
}

void LogViews(int views, int pairs) {
  char b[600];
  const bool quad = pairs >= 2;
  snprintf(b, sizeof(b),
           "env: views: %d per frame in DCS's main collect call (%u collections), %d focus/peripheral pairs: quad "
           "views recognised %s%s; render thread %s",
           views, perfgov::g_mainCount.load() ? perfgov::g_mainCount.load() : perfgov::g_maxCount.load(), pairs,
           quad ? "yes" : "NO",
           quad ? ""
                : " (stereo or an unrecognised layout: the A/B bench, the quad statistics and the G-buffer recorder's "
                  "cockpit filter need quad views)",
           RenderTid() ? "known (the pass hooks' thread; busy % is measured on it)"
                       : "not known yet (no pass hook ran: no busy %, no verdict)");
  g_viewsLine = b;
  Log("%s", b);
}

// ---------------------------------------------------------------------------
// features line
// ---------------------------------------------------------------------------
const char* const kFeatName[18] = {"AllocSlabs",  "BigPages",      "FrameHeap",   "TriCounter",   "TaskClock",
                                   "TimerCache",  "TexDedupe",     "CbSkip",      "CostWeights",  "PartitionBoost",
                                   "ShadowInst",  "ShadowBatch",   "PlanAsync",   "ShadowTexSkip", "ShadowRec",
                                   "GBufferRec",  "SplitFilter",   "Prefetch"};

std::string FeatureText() {
  int on = 0, conf = 0;
  std::string s;
  for (int i = 0; i < 18; ++i) {
    const qvstatus::Feature& f = g_featLast[i];
    conf += f.configured;
    const char* st;
    std::string why;
    if (!f.configured) {
      st = "off";
      why = "ini";
    } else if (f.latched || g_collectMissing.load()) {  // latched for the session (also the whole engine: collect hook missing, worker died)
      st = "latched";
    } else if (g_engineOff.load()) {
      st = "off";
      why = "killswitch";
    } else if (f.active) {
      st = "on";
      ++on;
    } else {
      st = "idle";
      const bool rec = i == 14 || i == 15;
      const bool keys = i >= 10 && i <= 15;
      if (rec && g_govStage.load() >= 3)
        why = "governor";
      else if (g_benchRunningFlag.load())
        why = "bench";
      else if (keys && g_warming.load())
        why = "warming up";
      else if (rec && !(i == 14 ? shrec::Ready() : gbrec::Ready()))
        why = "starting";
      else if (rec)
        why = "no passes";
      else
        why = "waiting";
    }
    s += " ";
    s += kFeatName[i];
    s += "=";
    s += st;
    if (!why.empty()) s += "(" + why + ")";
  }
  char b[64];
  snprintf(b, sizeof(b), "features: %d of %d configured on;", on, conf);
  return b + s;
}

// ---------------------------------------------------------------------------
// Lever counters (feature-health item 12): the features line says only "on" for the levers below; their own counters
// were only in suite / census output. One compact line every 60 s (with the full features line) from counters the
// levers keep anyway and from their hook slots: nothing is added on a draw or a call. A lever that stopped working
// shows here (its hook no longer in its slot, its count at 0 while its feature reads "on").
//   texdedupe  hook in DX11Texture slot 23, streaming requests passed on to DCS per s (texbind::g_passed, the
//              render thread's plain add; the skips themselves are not counted outside the suite)
//   cbskip     hook in SConstantBuffer slot 31 (hits are only counted while a suite measures: per-call cost)
//   timer      cached-time refreshes per s (timercache::g_refreshes, monotonic)
//   shadow     batching: passes planned, casters, instanced draws (groups' leaders), casters skipped into them,
//              fallbacks; instancing: VS keys compiled ok of done (shadow and G-buffer kinds)
// ---------------------------------------------------------------------------
struct LeverSnap {
  bool texHook = false, cbHook = false;
  uint64_t texPassed = 0, refreshes = 0;
  uint64_t sbPasses = 0, sbCasters = 0, sbLeaders = 0, sbSkipped = 0, sbFallbacks = 0;
  uint32_t instDone = 0, instOk = 0;
};
LeverSnap TakeLevers() {
  LeverSnap s;
  // Any of the hook's variants (Small RT 2: HookOne by default, HookTimed while measured; final audit R1).
  s.texHook = texbind::g_slot && (*texbind::g_slot == reinterpret_cast<void*>(&texbind::Hook) ||
                                  *texbind::g_slot == reinterpret_cast<void*>(&texbind::HookOne) ||
                                  *texbind::g_slot == reinterpret_cast<void*>(&texbind::HookTimed));
  s.cbHook = cbskip::g_slot && *cbskip::g_slot == reinterpret_cast<void*>(&cbskip::Hook);
  s.texPassed = *static_cast<volatile uint64_t*>(&texbind::g_passed);  // the render thread's plain counter (aligned)
  s.refreshes = timercache::g_refreshes.load(std::memory_order_relaxed);
  s.sbPasses = shadowbatch::g_passes.load(std::memory_order_relaxed);
  s.sbCasters = shadowbatch::g_casters.load(std::memory_order_relaxed);
  s.sbLeaders = shadowbatch::g_leaders.load(std::memory_order_relaxed);
  s.sbSkipped = shadowbatch::g_skipped.load(std::memory_order_relaxed);
  s.sbFallbacks = shadowbatch::g_fallbacks.load(std::memory_order_relaxed);
  s.instDone = shadowinst::g_keysDone.load() + shadowinst::g_keysDoneGb.load();
  s.instOk = shadowinst::g_keysOk.load() + shadowinst::g_keysOkGb.load();
  return s;
}
// The line for the counters between prev and cur over secs (a counter reset in between, e.g. by a suite: its value).
std::string LeverText(const LeverSnap& cur, const LeverSnap& prev, double secs) {
  auto d = [](uint64_t c, uint64_t p) { return c >= p ? c - p : c; };
  const double s = secs > 0 ? secs : 1.0;
  // The request count (texbind::g_passed) runs only with [Log] CostTiming=1 (cost_timing.h): off, the line says so.
  char passedText[64];
  if (qvcost::On()) snprintf(passedText, sizeof(passedText), "%.0f/s", d(cur.texPassed, prev.texPassed) / s);
  else snprintf(passedText, sizeof(passedText), "not counted (CostTiming=0)");
  char b[512];
  snprintf(b, sizeof(b),
           "levers (last %.0f s): texdedupe hook %s, requests passed %s; cbskip hook %s; timer cache %.0f "
           "refreshes/s; shadow batching %llu passes, %llu casters, %llu instanced draws, %llu casters skipped into them, "
           "%llu fallbacks; shadow instancing keys ok %u of %u",
           secs, cur.texHook ? "in" : "out", passedText, cur.cbHook ? "in" : "out",
           d(cur.refreshes, prev.refreshes) / s, static_cast<unsigned long long>(d(cur.sbPasses, prev.sbPasses)),
           static_cast<unsigned long long>(d(cur.sbCasters, prev.sbCasters)),
           static_cast<unsigned long long>(d(cur.sbLeaders, prev.sbLeaders)),
           static_cast<unsigned long long>(d(cur.sbSkipped, prev.sbSkipped)),
           static_cast<unsigned long long>(d(cur.sbFallbacks, prev.sbFallbacks)), cur.instOk, cur.instDone);
  return b;
}
LeverSnap g_leverPrev;
double g_leverT = -1;  // the last lever line (-1: none yet; the first one only takes the baseline)
void LeverLine(double t) {
  const LeverSnap cur = TakeLevers();
  if (g_leverT >= 0) Log("%s", LeverText(cur, g_leverPrev, t - g_leverT).c_str());
  g_leverPrev = cur;
  g_leverT = t;
}

// ---------------------------------------------------------------------------
// Warm-up (shader variants)
// ---------------------------------------------------------------------------
void WarmTick(double t) {
  if (shadowinst::g_state.load() != 1) {
    // No compile pipeline (not installed yet, failed, or shut down): nothing warms up. A warm-up or prewarm shown
    // before must not stay on the panel ("warming up NN%") or in warmup.json: idle, written once.
    if (g_warm) Log("warmup: ended without finishing (shader instancing is not running)");
    g_warm = false;
    g_warming = false;
    g_warmPercent = -1;
    g_prewarmNow = false;
    g_prewarmSeenT = -1;
    g_warmEnded = false;
    qvwarm::Publish(g_warmFileState, g_dir, qvwarm::State{}, false);
    return;
  }
  const shadowinst::Totals tot = shadowinst::Snap();
  const uint32_t pending = tot.queued + tot.busy;
  const bool busy = pending > 0;
  uint32_t hits = 0, compiled = 0;
  {
    std::lock_guard<std::mutex> lock(shadowinst::g_cacheMutex);
    hits = shadowinst::g_cacheHits;
    compiled = shadowinst::g_cacheCompiled;
  }
  // Keys finished (compiled or read from the cache), both kinds: the warm-up's progress counts from its start.
  const uint32_t keys = shadowinst::g_keysDone.load() + shadowinst::g_keysDoneGb.load();
  if (busy && !g_warm) {
    g_warm = true;
    g_warmT0 = t;
    g_warmHits0 = hits;
    g_warmCompiled0 = compiled;
    g_warmKeys0 = keys;
    g_warming = true;
    Log("warmup: shader variants compiling (%u keys queued, %u in progress); shadow instancing, batching, the texture "
        "skip and the recorders are only partly active until done",
        tot.queued, tot.busy);
  } else if (!busy && g_warm) {
    g_warm = false;
    g_warming = false;
    Log("warmup: done after %.0f s (cache: %u hits, %u compiled in this batch; %u hits, %u compiled since start)",
        t - g_warmT0, hits - g_warmHits0, compiled - g_warmCompiled0, hits, compiled);
    g_warmLast.state = "done";
    g_warmLast.done = g_warmLast.total = keys - g_warmKeys0;
    g_warmLast.hits = hits - g_warmHits0;
    g_warmLast.compiled = compiled - g_warmCompiled0;
    g_warmLast.seconds = t - g_warmT0;
    g_warmEnded = true;
  }
  // Progress: the status word's bits 44-52 and warmup.json. The live warm-up first, else the menu prewarm.
  const shadowinst::PrewarmProgress pw = shadowinst::PrewarmSnap();
  if (pw.running && g_prewarmSeenT < 0) g_prewarmSeenT = t;
  if (!pw.running) g_prewarmSeenT = -1;
  qvwarm::State s;
  int percent = -1;
  if (g_warm) {
    const uint32_t done = keys - g_warmKeys0;
    percent = qvstatus::ProgressPercent(done, pending);
    s = {"warming", done, done + pending, hits - g_warmHits0, compiled - g_warmCompiled0, t - g_warmT0};
  } else if (pw.running) {
    percent = pw.scanning ? 0 : qvstatus::ProgressPercent(pw.processed, pw.found - pw.processed);
    s = {"prewarm", pw.processed, pw.found, pw.current, pw.compiled, t - g_prewarmSeenT};
  } else if (g_warmEnded) {
    s = g_warmLast;
  }
  g_warmPercent = percent;
  g_prewarmNow = pw.running;
  // Every second while something runs; once for idle and done.
  // The state counts as written only once the write succeeded, so a final done or idle is retried.
  qvwarm::Publish(g_warmFileState, g_dir, s, g_warm || pw.running);
}

// ---------------------------------------------------------------------------
// Kill switch quantification
// ---------------------------------------------------------------------------
std::string AggText(const Agg& a) {
  char b[200];
  if (!a.n || !a.frames) return "no frames";
  snprintf(b, sizeof(b), "fps %.1f (%d s), render-thread busy %s, gpu %s, verdict %s", a.Fps(), a.n,
           Pct(a.Rt()).c_str(), Pct(a.Gpu()).c_str(), perfgov::VerdictName(Majority(a)));
  return b;
}

void OnToggle(bool off) {
  const double t = Now();
  if (g_toggleT >= 0) {  // the previous toggle's "after" line was not written yet
    const Agg a = Aggregate(g_toggleT + 2, t, g_toggleOff ? 1 : 0);
    Log("toggle: after %.0f s with the engine %s (toggled again early): %s", t - g_toggleT, g_toggleOff ? "OFF" : "ON",
        AggText(a).c_str());
  }
  const Agg before = Aggregate(t - 10.5, t, off ? 0 : 1);
  Log("toggle: engine %s; the 10 s before (engine %s): %s", off ? "OFF" : "ON", off ? "ON" : "OFF",
      AggText(before).c_str());
  g_toggleT = t;
  g_toggleOff = off;
  g_gov.Clear();  // the verdicts before the toggle describe the other state
}

void ToggleTick(double t) {
  if (g_toggleT < 0 || t < g_toggleT + 12.5) return;
  const Agg a = Aggregate(g_toggleT + 2, g_toggleT + 12.5, g_toggleOff ? 1 : 0);
  const Agg b = Aggregate(g_toggleT - 10.5, g_toggleT, g_toggleOff ? 0 : 1);
  char d[64] = "";
  if (a.frames && b.frames && b.Fps() > 0) snprintf(d, sizeof(d), " (fps %+.1f%%)", 100.0 * (a.Fps() / b.Fps() - 1));
  Log("toggle: the 10 s after (engine %s, 2 s settle): %s%s", g_toggleOff ? "OFF" : "ON", AggText(a).c_str(), d);
  g_toggleT = -1;
}

// ---------------------------------------------------------------------------
// Governor
// ---------------------------------------------------------------------------
bool ShadowRecGovernable() {
  return g_cfg.shadowRecorder && !(g_cfg.gbufferBatch && g_cfg.shadowInst) && !shrec::g_disabled.load() &&
         shrec::g_state.load() >= 0;
}
bool GBufferRecGovernable() {
  return g_cfg.gbufferRecorder && !(g_cfg.gbufferBatch && g_cfg.shadowInst) && !gbrec::g_disabled.load() &&
         gbrec::g_state.load() >= 0;
}

std::string StageText(int stage) {
  const perfgov::StageSettings s = perfgov::ForStage(stage, g_cfg.shadowRecorderSplit,
                                                     static_cast<uint32_t>(g_cfg.gbufferRecorderHelpers));
  char b[200];
  if (s.pause)
    snprintf(b, sizeof(b), "stage %d: both recorders paused (DCS draws shadows and the G-buffer itself)", stage);
  else
    snprintf(b, sizeof(b), "stage %d: ShadowRec split 0x%x, GBufferRec helpers %u%s", stage, s.shadowSplit, s.gbHelpers,
             stage == 0 ? " (as configured)" : "");
  return b;
}

void SetStage(int stage) {
  g_govStage = stage;
  g_gov.stage = stage;
  ApplyShadowRecorder();
  ApplyGBufferRecorder();
}

// StartBench (worker): the benchmark measures the configured features.
void GovForBench() {
  if (g_govStage.load() == 0) return;
  Log("governor: back to stage 0 for the benchmark");
  SetStage(0);
  g_gov.Reset(Now());
}

std::string RecheckText() {
  if (g_gov.evRecheck <= 0) return std::string();
  char b[48];
  snprintf(b, sizeof(b), "; recheck %.1f", g_gov.evRecheck);
  return b;
}

// Mission events (main/exports.inc OnMissionEvent: mission load, slot change, simulation stopped), taken by GovTick.
std::atomic<uint32_t> g_missionEvents{0};
uint32_t g_missionEventsSeen = 0;  // worker

// The governor is not judging (PerceptionOnly, [Governor] Enabled=0): its window restarts and so does the cadence
// regime, which no second updates meanwhile. Judging again, a cadence starts afresh (its line logged again) instead of
// carrying the regime from before the pause for up to exitSec seconds: from a steady refresh/N cap, or (REVIEW_R3 #6)
// already from the first second after the pause when it sits on the paused regime's grid (2X / 3X mixed included).
void GovIdle(double t) {
  g_gov.Reset(t);
  g_cadence.Pause();
  g_capHoldLogged = false;
}

void GovTick(const Sec& s) {
  if (g_perceptionOnly.load()) {  // [General] PerceptionOnly: no recorder to govern, no governor action
    GovIdle(s.t);
    return;
  }
  {  // a step down no fps trial proved was taken for the previous scene: back to the stage below it
    const uint32_t ev = g_missionEvents.load(std::memory_order_acquire);
    if (ev != g_missionEventsSeen) {
      g_missionEventsSeen = ev;
      const int from = g_gov.stage;
      if (g_gov.MissionChange(s.t)) {
        SetStage(g_gov.stage);
        Log("governor: mission change: step %d had no fps verdict (no trial, too few frames or still in its trial) -> "
            "%s (from stage %d)",
            g_gov.evStage, StageText(g_gov.stage).c_str(), from);
      }
    }
  }
  perfgov::GovConfig c;
  c.enabled = g_cfg.govEnabled;
  c.windowSec = g_cfg.govWindowSec;
  c.needSec = g_cfg.govNeedSec;
  c.dwellSec = g_cfg.govDwellSec;
  c.minGainPct = g_cfg.govMinGainPct;
  c.trialSec = g_cfg.govTrialSec;
  c.recheckSec = g_cfg.govRecheckSec;
  c.revertBackoffSec = g_cfg.govRevertBackoffSec;
  const bool sh = ShadowRecGovernable(), gb = GBufferRecGovernable();
  g_govUsable = perfgov::UsableStages(sh, gb, g_cfg.shadowRecorderSplit,
                                      static_cast<uint32_t>(g_cfg.gbufferRecorderHelpers));
  if (!c.enabled) {
    if (g_govStage.load() != 0) {
      Log("governor: off ([Governor] Enabled=0): %s", StageText(0).c_str());
      SetStage(0);
    }
    // A trial in progress is dropped with its stage: re-enabled, it would
    // otherwise decide on seconds from before the pause.
    GovIdle(s.t);
    g_govAnnounced = false;
    return;
  }
  if (!g_govAnnounced && (sh || gb)) {
    g_govAnnounced = true;
    Log("governor: on (GPU-bound: gpu >= %d%%, or >= %d%% with the render thread <= %d%% busy, in %d of %d s; back "
        "up when gpu < %d%% "
        "or render thread >= %d%%; at least %d s per stage; each step a paired fps trial: %d s before, %d s after, %d s "
        "back at the old stage (2 s settle each), kept only beyond %.1f%%; a reverted stage blocked for %d s, "
        "doubling); usable stages 0x%x",
        g_cfg.govGpuFullPct, g_cfg.govGpuBusyPct, g_cfg.govRenderIdlePct, c.needSec, c.windowSec, g_cfg.govGpuFreePct,
        g_cfg.govCpuBusyPct, c.dwellSec, c.trialSec, c.trialSec, c.recheckSec, c.minGainPct, c.revertBackoffSec,
        g_govUsable);
  }
  // Capped frame rate: fps cannot change, so no fps trial means anything. At refresh/N with N >= 2 (frame generation,
  // reprojection) the GPU time per DCS frame decides, through the exact stages only (gov.h ClassifyCadence); at
  // refresh/1, or with [Governor] CadenceGpuPct=0, the stage is held.
  perfgov::CadenceThresholds ct;
  ct.gpuPct = g_cfg.govCadenceGpuPct;
  ct.freePct = g_cfg.govCadenceFreePct;
  ct.renderPct = g_cfg.govCadenceRenderPct;
  ct.reachPct = g_cfg.govCadenceReachPct;
  // The cadence is one regime with hysteresis (gov.h CadenceRegime): 2X <-> 3X and short blips off the grid keep it
  // and its window; only a real change (exitSec seconds off the grid, a cap at refresh/1 or another refresh) ends it.
  const bool wasCadence = g_cadence.active;
  perfgov::RegimeEvent rev = perfgov::kRegNone;
  if (ct.gpuPct > 0) {
    rev = g_cadence.Update(s.cap, s.cad, s.t, perfgov::CadenceRegimeConfig());
  } else if (g_cadence.active) {
    g_cadence.Clear();
    rev = perfgov::kRegExit;
  }
  const bool cadence = g_cadence.active;
  const perfgov::Cap cadCap = g_cadence.BudgetCap();
  if (s.cap.fps > 0 && !cadence) {
    if (!g_capHoldLogged)
      Log("governor: capped at %.1f fps (%d Hz / %d): governor holding %s", s.cap.fps, s.cap.hz, s.cap.div,
          StageText(g_gov.stage).c_str());
    g_capHoldLogged = true;
    g_gov.Reset(s.t);
    return;
  }
  if (rev == perfgov::kRegEnter) {  // a cadence starts (or its refresh changes): its own verdicts from here
    g_capHoldLogged = false;
    g_reach.Clear();
    g_gov.Reset(s.t);
    // The rate in the line: this second's steady cap, or (a resume on the paused regime's grid, REVIEW_R3 #6, with no
    // steady cap) the regime's own refresh and slowest division (RC live: it printed the empty cap, "0.0 fps (0 Hz / 0)").
    const perfgov::Cap shown = s.cap.fps > 0 ? s.cap : cadCap;
    Log("governor: cadence %.1f fps (%d Hz / %d): judged by DCS's GPU time per frame against the %.1f ms frame of %d Hz "
        "/ %d (GPU-bound at >= %d%%, headroom below %d%%, the render thread's ms per frame below %d%% of it); exact stages "
        "only (up to %d), no fps trial; now %s",
        shown.fps, shown.hz, shown.div, perfgov::CadenceBudgetMs(cadCap), cadCap.hz, cadCap.div - 1, ct.gpuPct,
        ct.freePct, ct.renderPct, perfgov::kCadenceMaxStage, StageText(g_gov.stage).c_str());
  } else if (rev == perfgov::kRegSlow) {  // the slowest rate of the hunt moved: the reference follows, the window goes on
    Log("governor: cadence %d Hz: slowest rate now %d Hz / %d (was / %d): judged against the %.1f ms frame of %d Hz / %d",
        cadCap.hz, cadCap.hz, cadCap.div, g_cadence.prevSlow, perfgov::CadenceBudgetMs(cadCap), cadCap.hz,
        cadCap.div - 1);
  } else if (!cadence && (g_capHoldLogged || wasCadence)) {
    g_capHoldLogged = false;
    if (wasCadence) g_gov.Reset(s.t);  // the cadence's verdicts are not fps verdicts
    Log("governor: frame rate no longer capped; governing again");
  }
  // Frozen: kill switch, benchmark, nothing to govern. The window restarts afterwards.
  if (g_engineOff.load() || g_benchRunningFlag.load() || !(sh || gb)) {
    g_gov.Reset(s.t);
    return;
  }
  const int from = g_gov.stage;
  const double held = s.t - g_gov.lastChange;
  const double fps = s.frames ? s.fps : -1.0;
  perfgov::Verdict v = static_cast<perfgov::Verdict>(s.verdict);
  uint32_t usable = g_govUsable;
  double cadMs = -1, cadRtMs = -1;
  if (cadence) {
    // A second off the grid (a blip the regime rides out) gives no verdict.
    v = g_cadence.inSec
            ? perfgov::ClassifyCadence(s.fps, s.renderPct, s.dcsPct >= 0 ? s.dcsPct : s.gpuPct, cadCap, ct, &cadMs,
                                       &cadRtMs, &g_reach)
            : perfgov::kNone;
    usable &= (1u << (perfgov::kCadenceMaxStage + 1)) - 1u;
    c.trials = false;
    // REVIEW_R5 #2 (the rule unchanged): a second the render thread's ms call CPU while DCS's GPU ms alone would be
    // GPU-bound. QueryThreadCycleTime also counts a driver's spin-wait inside the thread (Present, Map), so a GPU-bound
    // frame can look like a busy render thread: this line puts the two ms side by side, at most once a minute, with the
    // number of such seconds since the last line. If both rise together the spin is the likely cause.
    static double cpuHoldLineT = -1e9;
    static int cpuHoldSecs = 0;
    const double budget = perfgov::CadenceBudgetMs(cadCap);
    // feature-health item 3: DCS's GPU per frame far above the next cadence's frame. The exact stages give ~0.3 ms, so
    // no step down can reach it: stage 0 is held (the second counts as headroom). One line a minute at most, with the
    // number of such seconds since the last line.
    if (v == perfgov::kFar) {
      ++g_reachSecs;
      if (s.t - g_reachLineT >= 60.0) {
        Log("governor: cadence %d Hz / %d: target out of reach: DCS's GPU %.1f ms per frame against the %.1f ms frame of "
            "%d Hz / %d (above %d%%; reachable again at <= %d%%): no step down, stage 0 held (now stage %d; %d such s "
            "since the last line)",
            cadCap.hz, cadCap.div, cadMs, budget, cadCap.hz, cadCap.div - 1, ct.reachPct,
            ct.reachPct > perfgov::kReachBandPct ? ct.reachPct - perfgov::kReachBandPct : 0, g_gov.stage, g_reachSecs);
        g_reachLineT = s.t;
        g_reachSecs = 0;
      }
    }
    if (v == perfgov::kCpu && cadMs >= 0 && budget > 0 && cadMs >= ct.gpuPct / 100.0 * budget) {
      ++cpuHoldSecs;
      if (s.t - cpuHoldLineT >= 60.0) {
        Log("governor: cadence %d Hz / %d: render thread %.1f ms, DCS's GPU %.1f ms per frame of the %.1f ms: the render "
            "thread counts as busy, so the GPU's load does not step down (%d such s since the last line)",
            cadCap.hz, cadCap.div, cadRtMs, cadMs, budget, cpuHoldSecs);
        cpuHoldLineT = s.t;
        cpuHoldSecs = 0;
      }
    }
  }
  const int d = g_gov.Tick(v, fps, s.t, c, usable);
  const int to = g_gov.stage;
  if (d) SetStage(to);
  const double gain = g_gov.evFpsBefore > 0 ? 100.0 * (g_gov.evFpsAfter / g_gov.evFpsBefore - 1.0) : 0.0;
  if (cadence && (g_gov.lastEvent == perfgov::kEvDown || g_gov.lastEvent == perfgov::kEvUp ||
                  (g_gov.lastEvent == perfgov::kEvUnusable && from > perfgov::kCadenceMaxStage))) {
    const double budget = perfgov::CadenceBudgetMs(cadCap);
    if (g_gov.lastEvent == perfgov::kEvDown)
      Log("governor: cadence %d Hz / %d: GPU-bound in %d of the last %d s (DCS's GPU %.1f ms per frame of the %.1f ms "
          "at %d Hz / %d, render thread %.1f ms) -> %s",
          cadCap.hz, cadCap.div, g_gov.lastGpu, g_gov.lastN, cadMs, budget, cadCap.hz, cadCap.div - 1, cadRtMs,
          StageText(to).c_str());
    else if (g_gov.lastEvent == perfgov::kEvUp)
      Log("governor: cadence %d Hz / %d: headroom in %d of the last %d s (on the GPU, none on the render thread for a "
          "step down, or the target out of reach: DCS's GPU %.1f ms, render thread %.1f ms per frame of the %.1f ms) -> %s (after %.0f s in stage %d)",
          cadCap.hz, cadCap.div, g_gov.lastFree, g_gov.lastN, cadMs, cadRtMs, budget, StageText(to).c_str(), held,
          from);
    else
      Log("governor: cadence %d Hz / %d: stage %d is not an exact stage -> %s", cadCap.hz, cadCap.div, from,
          StageText(to).c_str());
    return;
  }
  switch (g_gov.lastEvent) {
    case perfgov::kEvDown:
      Log("governor: GPU-bound in %d of the last %d s (gpu %s, render thread %s busy) -> %s%s", g_gov.lastGpu,
          g_gov.lastN, Pct(s.gpuPct).c_str(), Pct(s.renderPct).c_str(), StageText(to).c_str(),
          g_gov.trial ? "; trial: kept only if fps rises" : "");
      break;
    case perfgov::kEvUp:
      Log("governor: not GPU-bound in %d of the last %d s (gpu %s, render thread %s busy) -> %s (after %.0f s in stage "
          "%d%s%s)",
          g_gov.lastFree, g_gov.lastN, Pct(s.gpuPct).c_str(), Pct(s.renderPct).c_str(), StageText(to).c_str(), held,
          from, to > 0 && g_gov.UpDwell(c, to) > c.dwellSec ? "; the next step up waits longer after a bounce" : "",
          g_gov.trial ? "; trial: reverted if fps falls" : "");
      break;
    case perfgov::kEvUnusable:
      Log("governor: stage %d no longer applies (a recorder is off or the ini changed) -> %s", from,
          StageText(to).c_str());
      break;
    case perfgov::kEvRecheck:
      Log("governor: step %d trial: fps %.1f before, %.1f after; rechecking stage %d for %d s", g_gov.evStage,
          g_gov.evFpsBefore, g_gov.evFpsAfter, to, c.recheckSec);
      break;
    case perfgov::kEvUnsteady:
      Log("governor: step %d trial without a verdict: the scene changed during it (fps %.1f before, %.1f after, "
          "%.1f on the recheck) -> %s; stage %d waits %.0f s",
          g_gov.evStage, g_gov.evFpsBefore, g_gov.evFpsAfter, g_gov.evRecheck, StageText(to).c_str(),
          g_gov.evWaitStage, g_gov.evBlockSec);
      break;
    case perfgov::kEvKept:
      Log("governor: step %d kept: fps %.1f -> %.1f (%+.1f%% against the before/recheck reference%s) -> %s",
          g_gov.evStage, g_gov.evFpsBefore, g_gov.evFpsAfter, gain, RecheckText().c_str(), StageText(to).c_str());
      break;
    case perfgov::kEvInconclusive:
      Log("governor: step %d kept without an fps verdict (too few frames in its trial)", g_gov.evStage);
      break;
    case perfgov::kEvRevertDown:
    case perfgov::kEvRevertUp:
      Log("governor: step %d reverted: fps %.1f -> %.1f (%+.1f%%%s, %s%.1f%%) -> %s; stage %d blocked for %.0f s",
          g_gov.evStage, g_gov.evFpsBefore, g_gov.evFpsAfter, gain, RecheckText().c_str(),
          g_gov.lastEvent == perfgov::kEvRevertDown ? "a step down needs more than +" : "a step up may lose at most ",
          c.minGainPct, StageText(to).c_str(), g_gov.evStage, g_gov.evBlockSec);
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------------------
// Per-second tick (worker)
// ---------------------------------------------------------------------------
// N4 (trees_by_limit.h, [D3D] TreesByLimit): one judged second after the governor's. The render thread's and DCS's
// GPU ms per frame from this second's shares; the deciding frame is the cadence's budget inside a frame-generation
// cadence (as the governor), else this second's mean frame. g_treesStock is what the worker applies (mode 1 only).
std::atomic<bool> g_treesStock{false};
treelim::State g_trees;
uint32_t g_treesMissionSeen = 0;
int g_treesModeWas = 0;
// r10 vbpin gate: every billboard VB pinned at creation (vb_pin.h CoversNow, written by the worker's engine tick every
// second; vb_pin.h is included after this file). Picks the pinned cost set (trees_by_limit.h PinnedCosts).
std::atomic<bool> g_treesPinned{false};
int g_treesPinnedWas = -1;  // the cost set last logged (-1 none yet)
// Why it is not pinned (vb_pin.h MissingNow): worker thread only, written just before this tick's reader runs.
treelim::Missing g_treesMissing;
treelim::Missing g_treesMissingLogged;  // what the waiting line last gave
bool g_treesWaiting = false;            // and whether it was written since the rule began to wait
// For tree_cull.h's gate: GPU minus render thread of the last judged second, ms a frame (NaN: not known), and how many seconds so far.
std::atomic<double> g_gapMs{std::numeric_limits<double>::quiet_NaN()};
std::atomic<uint32_t> g_gapSeq{0};
void GapTick(const Sec& s) {
  const double gpuPct = s.gpuPct >= 0 ? s.gpuPct : s.dcsPct;
  const bool known = s.fps >= 3 && s.renderPct >= 0 && gpuPct >= 0;
  g_gapMs = known ? (gpuPct - s.renderPct) * 10.0 / s.fps : std::numeric_limits<double>::quiet_NaN();
  g_gapSeq.fetch_add(1, std::memory_order_release);
}
constexpr double kTreesUndecidedLineSec = 60.0;  // the undecided line: at most one in this time, key switches included
double g_treesUndecidedLineT = -1e9;
void TreesByLimitTick(const Sec& s) {
  treelim::Config c;
  c.gpuCostMs = g_cfg.treesByLimitGpuMs;
  c.rtCostMs = g_cfg.treesByLimitRtMs;
  c.marginMs = g_cfg.treesByLimitMarginMs;
  c.needSec = g_cfg.treesByLimitSec;
  c.dwellSec = g_cfg.treesByLimitDwellSec;
  c.renderPct = g_cfg.treesByLimitRenderPct;
  const bool pinned = g_treesPinned.load(std::memory_order_relaxed);
  c.mode = treelim::EffectiveMode(g_cfg.treesByLimit, pinned);
  c = treelim::PinnedCosts(c, pinned, g_cfg.treesByLimitPinnedGpuMs, g_cfg.treesByLimitPinnedRtMs,
                          g_cfg.treesByLimitPinnedMarginMs);
  if (c.mode != treelim::kOff && (pinned ? 1 : 0) != g_treesPinnedWas) {
    Log("trees by limit: cost set %s: GPU %.2f ms when stock, render thread %.2f ms when on (shift %.2f ms; stock at "
        ">= %.2f ms above the GPU, back on at <= %.2f ms)",
        pinned ? "pinned (every billboard VB pinned at creation: stock = the pinned VB without the spread's hook)"
               : "unpinned (stock = DCS's own billboard VB)",
        c.gpuCostMs, c.rtCostMs, treelim::Shift(c), treelim::Shift(c) + c.marginMs, c.marginMs / 2 - treelim::Shift(c));
    // Coverage lost while stock (a billboard VB without a fast address): the stock state now draws a slow VB, which the
    // pinned costs do not describe. Back on at once; the rule judges again with the unpinned set.
    if (!pinned && g_treesPinnedWas == 1 && g_trees.stock) {
      if (c.mode == treelim::kOn) Log("trees by limit: distant trees back on (not every billboard VB is pinned any more)");
      g_trees.Reset();
      g_treesStock.store(false, std::memory_order_relaxed);
    }
    g_treesPinnedWas = pinned ? 1 : 0;
  }
  const uint32_t ev = g_missionEvents.load(std::memory_order_acquire);
  const bool missionEvent = ev != g_treesMissionSeen;
  const bool frozen = g_perceptionOnly.load() || g_engineOff.load() || g_benchRunningFlag.load() ||
                      g_cfg.billboardVbSpread == 0 || missionEvent;
  g_treesMissionSeen = ev;
  // Mode 3 without the pin's coverage: one line when it starts to wait and one whenever the number of missing VBs moves.
  if (g_cfg.treesByLimit == treelim::kOnPinned && c.mode == treelim::kOff) {
    if (!g_treesWaiting || !g_treesMissing.SameReason(g_treesMissingLogged)) {
      char line[400];
      treelim::WaitingLine(line, sizeof(line), g_treesMissing);
      Log("%s", line);
      g_treesMissingLogged = g_treesMissing;
      g_treesWaiting = true;
    }
  } else {
    g_treesWaiting = false;
  }
  if (c.mode != g_treesModeWas) {
    if (c.mode != treelim::kOff)
      Log("trees by limit: %s ([D3D] TreesByLimit=%d): judged on the means of the last %d s (at least %d of them "
          "judged): distant trees stock with the render thread >= %d%% "
          "of the deciding frame and at least %.2f ms above the GPU per frame (the switch's own shift %.2f ms + margin "
          "%.2f ms); back on with the GPU at least %.2f ms above it (the trees-on scene GPU-limited) or "
          "the render thread (with the trees' %.2f ms) below %d%%; at least %d s between switches",
          c.mode == treelim::kOn ? "on" : "observe only", g_cfg.treesByLimit, treelim::WindowSec(c.needSec),
          treelim::MinValid(treelim::WindowSec(c.needSec)), c.renderPct, c.gpuCostMs + c.rtCostMs + c.marginMs,
          c.gpuCostMs + c.rtCostMs, c.marginMs, treelim::Shift(c) - c.marginMs / 2, c.rtCostMs, c.renderPct - 10, c.dwellSec);
    else if (g_cfg.treesByLimit != treelim::kOnPinned)
      Log("trees by limit: off ([D3D] TreesByLimit=0): the distant trees follow their own keys");
    g_treesModeWas = c.mode;
    g_treesPinnedWas = -1;  // the cost set is logged again at the next second
    g_trees.Reset();
  }
  if (frozen || c.mode == treelim::kOff) {
    if (g_trees.stock && c.mode == treelim::kOn) Log("trees by limit: distant trees back on (mission event, kill switch, benchmark or the spread off)");
    if (missionEvent)
      g_trees.Settle(s.t);  // the first kSettleSec seconds of a mission are not judged
    else
      g_trees.Reset();
    g_treesStock.store(false, std::memory_order_relaxed);
    return;
  }
  treelim::Input in;
  const double gpuPct = s.gpuPct >= 0 ? s.gpuPct : s.dcsPct;  // the adapter's (conservative: room for the trees)
  in.fps = s.fps;
  in.valid = s.fps >= 3 && s.renderPct >= 0 && gpuPct >= 0;
  if (in.valid) {
    in.rtMs = s.renderPct / 100.0 * 1000.0 / s.fps;
    in.gpuMs = gpuPct / 100.0 * 1000.0 / s.fps;
    const double cad = g_cadence.active && g_cadence.inSec ? perfgov::CadenceBudgetMs(g_cadence.BudgetCap()) : 0.0;
    in.budgetMs = cad > 0 ? cad : 1000.0 / s.fps;
  }
  const treelim::Event e = treelim::Step(g_trees, c, in, s.t);
  if (e != treelim::kNone) {
    char line[400];
    treelim::EventLine(line, sizeof(line), e, g_trees, c);
    Log("%s", line);
  }
  if (g_trees.undecided && s.t - g_treesUndecidedLineT >= kTreesUndecidedLineSec) {
    char line[400];
    treelim::UndecidedLine(line, sizeof(line), g_trees, c);
    Log("%s", line);
    g_treesUndecidedLineT = s.t;
  }
  g_treesStock.store(treelim::HoldsStock(g_trees, c), std::memory_order_relaxed);
}

void SampleSecond(double t) {
  Sec s;
  s.t = t;
  const double dt = t - g_lastSecT;
  g_lastSecT = t;
  const uint64_t fr = perfgov::g_frames.load(std::memory_order_acquire);
  s.frames = static_cast<uint32_t>(fr - g_framesAt);
  g_framesAt = fr;
  // Render thread busy.
  const DWORD tid = RenderTid();
  if (tid && tid != g_rtTid) {
    if (g_rt) CloseHandle(g_rt);
    g_rt = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
    g_rtTid = tid;
    g_rtHave = false;
  }
  ULONG64 cyc = 0;
  if (g_rt && QueryThreadCycleTime(g_rt, &cyc)) {
    if (g_rtHave && dt > 0.2 && g_tscHz > 0 && cyc >= g_rtCycles)
      s.renderPct = (std::min)(100.0, 100.0 * (cyc - g_rtCycles) / g_tscHz / dt);
    g_rtCycles = cyc;
    g_rtHave = true;
  }
  // GPU busy.
  if (!g_kmtTried && g_ad.haveDesc) {
    g_kmtTried = true;
    if (KmtOpen(g_ad.desc.AdapterLuid))
      g_gpuSource = 1;
    else if (gpu::Init())
      g_gpuSource = 2;
  }
  if (g_gpuSource == 1) {
    double a = -1, p = -1;
    if (KmtSample(&a, &p)) {
      s.gpuPct = a;
      s.dcsPct = p;
    } else if ((!g_kmt.ok || g_kmt.allFails >= kKmtRetry) && t - g_kmtRetryT >= kKmtRetry) {
      // The adapter queries keep failing (or a re-open failed): DCS's adapter
      // again (a driver reset gives it a new LUID), D3DKMT opened for it;
      // tried every kKmtRetry seconds.
      g_kmtRetryT = t;
      const LUID was = g_kmt.luid;
      OpenDcsAdapter();
      if (KmtOpen(g_ad.desc.AdapterLuid)) {
        g_kmtReopens++;
        Log("perf: GPU statistics re-opened (adapter LUID %08lx:%08lx -> %08lx:%08lx)",
            static_cast<unsigned long>(was.HighPart), was.LowPart,
            static_cast<unsigned long>(g_ad.desc.AdapterLuid.HighPart), g_ad.desc.AdapterLuid.LowPart);
      }
    }
  } else if (g_gpuSource == 2) {
    const int u = gpu::Utilization();
    if (u >= 0) s.gpuPct = u;
  }
  s.engineOff = g_engineOff.load();
  perfgov::Thresholds th;
  th.gpuBusyPct = g_cfg.govGpuBusyPct;
  th.renderIdlePct = g_cfg.govRenderIdlePct;
  th.cpuBusyPct = g_cfg.govCpuBusyPct;
  th.gpuFreePct = g_cfg.govGpuFreePct;
  th.gpuFullPct = g_cfg.govGpuFullPct;
  perfgov::Second sec;
  s.fps = dt > 0 ? s.frames / dt : 0;
  sec.frames = static_cast<uint32_t>(s.fps + 0.5);
  sec.renderPct = s.renderPct;
  sec.gpuPct = s.gpuPct;
  s.verdict = perfgov::Classify(sec, th);
  // Frame-rate cap: pinned at refresh/N, neither the GPU nor the render thread decides fps (verdict capped).
  {
    std::vector<float> iv;
    g_framesCapAt = perfgov::ReadIntervals(g_framesCapAt, iv);
    g_capTrack.Add(iv);
    s.cap = g_capTrack.last;
    if (s.cap.fps > 0 && !perfgov::CapPlausible(s.renderPct, s.gpuPct, th)) s.cap = perfgov::Cap();  // #27
    if (s.cap.fps > 0 && s.verdict != perfgov::kNone) s.verdict = perfgov::kCapped;
    if (const int hz = CadenceHzFor(s.cap)) s.cad = perfgov::SampleCadence(iv, hz);
  }
  s.stage = g_govStage.load();
  g_sec[g_secCount % kSecs] = s;
  ++g_secCount;
  // The verdict the status word shows: majority of the last 8 s.
  g_verdictNow = Majority(Aggregate(t - 8.5, t));
  GovTick(s);
  GapTick(s);
  TreesByLimitTick(s);  // N4 (trees_by_limit.h)
}

// The seconds since the last vram line: a short peak, or a budget another program cut for a moment, shows in it.
struct VramSeen {
  uint64_t peak = 0, lowest = ~0ull;
  uint32_t seconds = 0;
  void Add(uint64_t usage, uint64_t budget) {
    if (usage > peak) peak = usage;
    if (budget < lowest) lowest = budget;
    ++seconds;
  }
};
VramSeen g_vramSeen;
// Once per second, by the kernel's call and not DXGI's (ReadVram's threading note).
void VramSecond() {
  D3DKMT_QUERYVIDEOMEMORYINFO q{};  // hProcess null: this one
  q.hAdapter = g_kmt.adapter;
  q.MemorySegmentGroup = D3DKMT_MEMORY_SEGMENT_GROUP_LOCAL;
  if (g_kmt.vm && g_kmt.adapter && g_kmt.vm(&q) == 0 && q.Budget) g_vramSeen.Add(q.CurrentUsage, q.Budget);
}

// Readers parse the line's start (tools/vram/vramcount.py, tools/rig/vramguard.ps1): new figures go to its end.
void LogVram() {
  const Vram v = ReadVram();
  if (!v.ok || !v.budget) return;
  char seen[96] = "";
  if (g_vramSeen.seconds) {
    g_vramSeen.Add(v.usage, v.budget);
    snprintf(seen, sizeof(seen), "; since the last line: peak %.0f MB, lowest budget %.0f MB", g_vramSeen.peak / 1048576.0,
             g_vramSeen.lowest / 1048576.0);
  }
  g_vramSeen = VramSeen();
  Log("vram: DCS uses %.0f of %.0f MB local budget (%.0f%%), non-local %.0f MB%s%s", v.usage / 1048576.0, v.budget / 1048576.0,
      100.0 * v.usage / v.budget, v.nlUsage / 1048576.0,
      v.usage * 10 >= v.budget * 9 ? "   <-- near the budget (textures may be demoted or paged)" : "", seen);
}

// The process's handle and thread counts and private memory, for the perf line: a leak over a long session (a handle
// or thread per mission, a private heap that only grows) shows as a trend across the lines (regress-07).
struct ProcCounts {
  unsigned long handles = 0, threads = 0;
  double privateMb = 0;
  bool ok = false;
};
ProcCounts ReadProcCounts() {
  ProcCounts c;
  DWORD h = 0;
  if (GetProcessHandleCount(GetCurrentProcess(), &h)) c.handles = h;
  PROCESS_MEMORY_COUNTERS_EX pmc{};
  if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
    c.privateMb = pmc.PrivateUsage / 1048576.0;
  // Threads: this process's own thread list (NtGetNextThread, patch_threads.h). Not a Toolhelp process snapshot:
  // that is a system-wide SystemProcessInformation query (every thread of every process), the snapshot R90 removed
  // from thread placement and code-site patching for its 4-12 ms render-frame spikes. A failed walk: no count.
  const int n = qvpatch::ForEachProcessThread(THREAD_QUERY_LIMITED_INFORMATION, [](HANDLE) { return false; });
  if (n > 0) c.threads = static_cast<unsigned long>(n);
  c.ok = c.handles > 0 && c.threads > 0 && c.privateMb > 0;
  return c;
}
// " handles=1234 threads=56 private=7890 MB", or "" when nothing could be read.
std::string ProcCountsText(const ProcCounts& c) {
  if (!c.ok) return std::string();
  char text[96];
  snprintf(text, sizeof(text), " handles=%lu threads=%lu private=%.0f MB", c.handles, c.threads, c.privateMb);
  return text;
}

void PerfLine(double t) {
  const double secs = t - g_lastPerfT;
  g_lastPerfT = t;
  std::vector<float> iv;
  iv.reserve(4096);
  const uint64_t from = g_framesPerfAt;
  g_framesPerfAt = perfgov::ReadIntervals(g_framesPerfAt, iv);
  const uint64_t frames = g_framesPerfAt - from;  // fps from the frame counter itself (not the 1-s samples)
  const Agg a = Aggregate(t - secs, t);  // the seconds sampled since the last line (the same Tick wrote both)
  if (!a.frames || iv.empty()) {
    if (!g_noFramesLogged) Log("perf: no frames in the last %.0f s (menu, loading or the mission is paused)", secs);
    g_noFramesLogged = true;
    return;
  }
  g_noFramesLogged = false;
  std::sort(iv.begin(), iv.end());
  auto q = [&](double p) { return iv[(std::min)(iv.size() - 1, static_cast<size_t>(p * iv.size()))]; };
  const int v = Majority(a);
  // A frame-rate cap over the whole window wins over the thresholds (the GPU and the render thread have slack).
  perfgov::Thresholds th;
  th.cpuBusyPct = g_cfg.govCpuBusyPct;
  th.gpuFreePct = g_cfg.govGpuFreePct;
  perfgov::Cap cap = perfgov::DetectCap(iv, 1.5, 8.0, 20, perfgov::g_headsetHz);
  if (cap.fps > 0 && !perfgov::CapPlausible(a.Rt(), a.Gpu(), th)) cap = perfgov::Cap();  // both working: not a cap (#27)
  char vtext[64];
  if (cap.fps > 0)
    snprintf(vtext, sizeof(vtext), "capped %.1f fps = %d/%d", cap.fps, cap.hz, cap.div);
  else
    snprintf(vtext, sizeof(vtext), "%s", perfgov::VerdictName(v));
  Log("perf: fps=%.1f ft p50/p95=%.1f/%.1f ms render-thread busy=%s gpu util=%s (dcs %s) verdict=%s (%d s GPU, %d CPU, "
      "%d capped, %d mixed of %d) engine=%s governor=%d views=%d pairs=%d%s",
      frames / (secs > 0 ? secs : 1.0), q(0.5), q(0.95), Pct(a.Rt()).c_str(), Pct(a.Gpu()).c_str(),
      Pct(a.Dcs()).c_str(), vtext, a.verdicts[perfgov::kGpu], a.verdicts[perfgov::kCpu],
      a.verdicts[perfgov::kCapped], a.verdicts[perfgov::kMixed], a.n, g_engineOff.load() ? "off" : "on",
      g_govStage.load(), perfgov::g_views.load(), perfgov::g_pairs.load(), ProcCountsText(ReadProcCounts()).c_str());
  BudgetPerfTail(a.Dcs(), a.Gpu(), a.Fps());  // [Log] FrameBudget: its own line (nothing while it is off)
}

void SetHeadsetHz(int hz) { perfgov::g_headsetHz = g_capTrack.headsetHz = hz; }

void ReadHeadsetHz() {
  wchar_t hz[32] = {};
  const DWORD n = GetEnvironmentVariableW(L"DCSVR_HEADSET_HZ", hz, 32);
  SetHeadsetHz(n && n < 32 ? perfgov::HeadsetHzFrom(hz) : 0);
}

void Start() {
  perfgov::Init();
  ReadHeadsetHz();
  if (perfgov::g_headsetHz)
    Log("perf: headset at %d Hz (measured by DCS Control at launch): only its fractions count as a held frame rate",
        perfgov::g_headsetHz);
  else
    Log("perf: the headset's refresh rate is not known (not measured at launch): a held frame rate is matched against the common rates");
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  g_qpc0 = q.QuadPart;
  LogEnvStart();
  g_lastEnvT = 0;
}

// Fell back to the first adapter: DCS's device tried again every 5 s, so the GPU verdict and the VRAM line move to
// DCS's adapter once a feature exposes it (a hybrid or multi-GPU PC: the first adapter may not be DCS's).
void TryDcsAdapter(double t) {
  if (g_ad.fromDcs || t - g_dcsAdapterRetryT < 5) return;
  g_dcsAdapterRetryT = t;
  const LUID was = g_ad.desc.AdapterLuid;
  if (!OpenDcsAdapter()) return;
  const LUID now = g_ad.desc.AdapterLuid;
  if (now.LowPart != was.LowPart || now.HighPart != was.HighPart) {
    if (KmtOpen(now)) g_gpuSource = 1;
    g_vramSeen = VramSeen();  // the seconds so far were the other adapter's
    Log("perf: GPU statistics moved to DCS's adapter (LUID %08lx:%08lx -> %08lx:%08lx)",
        static_cast<unsigned long>(was.HighPart), was.LowPart, static_cast<unsigned long>(now.HighPart), now.LowPart);
  }
  LogGpuEnv();  // the gpu line again, now naming DCS's device
}

void Tick() {
  const double t = Now();
  if (t - g_lastSecT < 1.0) return;
  // GPU and adapter: DCS's device once a feature saw it; the first adapter after 30 s of frames without it.
  // The first frame's time is taken whether or not the adapter is already known (confirm audit N1: with DCS's adapter
  // known before the first frame it was never set, and the lines that wait on it, levers and env: views, never came).
  if (perfgov::g_frames.load() > 0 && g_firstFrameT < 0) g_firstFrameT = t;
  if (!g_gpuLogged) {
    const bool frames = perfgov::g_frames.load() > 0;
    if (OpenDcsAdapter() || (frames && t - g_firstFrameT > 30 && OpenFirstAdapter())) {
      g_gpuLogged = true;
      SampleSecond(t);  // opens D3DKMT, so the line names the GPU source
      LogGpuEnv();
      g_lastVramT = t;
      return;
    }
  }
  if (g_gpuLogged) TryDcsAdapter(t);
  SampleSecond(t);
  WarmTick(t);
  ToggleTick(t);
  if (t - g_lastRollT >= 10) {  // the main-call size follows the scene (sampler window)
    g_lastRollT = t;
    perfgov::RollWindow();
  }
  // View layout: 5 s after the first frames, and when recognition changes.
  const int pairs = perfgov::g_pairs.load(), views = perfgov::g_views.load();
  if (g_firstFrameT >= 0 && t - g_firstFrameT > 5 && views >= 0) {
    const int rec = pairs >= 2 ? 1 : 0;
    if (!g_viewsLogged || rec != g_viewsRecognised) {
      g_viewsLogged = true;
      g_viewsRecognised = rec;
      LogViews(views, pairs);
    }
  }
  const int perfSec = g_cfg.perfIntervalSec;
  if (perfSec > 0 && t - g_lastPerfT >= perfSec - 0.01) PerfLine(t);
  // Features: on change (at most every 10 s) and every 60 s.
  if (perfSec > 0 && t - g_lastFeatT >= 10) {
    std::string f = FeatureText();
    if (f != g_lastFeatures || t - g_lastFeatFullT >= 60) {
      Log("%s", f.c_str());
      g_lastFeatures = f;
      g_lastFeatT = g_lastFeatFullT = t;
    }
  }
  // feature-health item 12: the levers' own counters, every 60 s.
  if (perfSec > 0 && (g_leverT < 0 || t - g_leverT >= 60)) {
    if (g_leverT < 0 || (g_firstFrameT >= 0 && !g_benchRunningFlag.load()))
      LeverLine(t);
    else
      g_leverT = t, g_leverPrev = TakeLevers();  // no frames yet or a bench: the window restarts
  }
  const int vramSec = g_cfg.vramIntervalSec;
  if (vramSec > 0) VramSecond();
  if (vramSec > 0 && g_ad.a3 && t - g_lastVramT >= vramSec) {
    g_lastVramT = t;
    LogVram();
  }
  // Footer every 30 min: the env lines again, so a long log's tail still has them.
  if (t - g_lastEnvT >= 1800) {
    g_lastEnvT = t;
    if (!g_envLine.empty()) Log("%s (repeat)", g_envLine.c_str());
    if (!g_gpuLine.empty()) Log("%s (repeat)", g_gpuLine.c_str());
    if (!g_viewsLine.empty()) Log("%s (repeat)", g_viewsLine.c_str());
  }
}

void Shutdown() {
  if (g_rt) CloseHandle(g_rt);
  g_rt = nullptr;
  g_rtTid = 0;
  if (g_ad.a3) g_ad.a3->Release();
  g_ad.a3 = nullptr;
  KmtClose();
}

}  // namespace perfmon
