// Statistics, the latched fault and its sites, the render thread's state (Slot, Run, State)
// Part of fixation_depth.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Statistics (any thread)
// ---------------------------------------------------------------------------

std::atomic<uint64_t> g_frames{0}, g_runs{0}, g_dispatches{0}, g_published{0}, g_publishedValid{0},
    g_noGaze{0}, g_staleGaze{0}, g_noTarget{0}, g_ringFull{0}, g_noSrv{0}, g_badProj{0}, g_mismatch{0}, g_mismatchLocated{0},
    g_noMatch{0}, g_matchOk{0}, g_retarget{0}, g_omUnbinds{0}, g_mapLate{0}, g_badCb{0};
// Two bits in one word, so that a draw of DCS's reads both with one load: the latched fault (load / store, as a bool),
// and the uninstall's stop. While the stop is set every hook entry only forwards and nothing is armed or re-armed; it
// is set before the hooks are waited for and cleared when everything they use has been released (Uninstall).
struct FaultWord {
  static constexpr uint8_t kFault = 1, kStop = 2;
  std::atomic<uint8_t> w{0};
  bool load(std::memory_order o = std::memory_order_seq_cst) const { return w.load(o) & kFault; }
  void store(bool v, std::memory_order o = std::memory_order_seq_cst) {
    if (v) w.fetch_or(kFault, o);
    else w.fetch_and(static_cast<uint8_t>(~kFault), o);
  }
  bool operator=(bool v) { return store(v), v; }
  // (acquire: what the hook reads next, g_s.ctx first, is not older; a plain load on x64)
  uint8_t Bits() const { return w.load(std::memory_order_acquire); }
  bool Stopped() const { return Bits() & kStop; }
  void SetStop(bool v) {
    if (v) w.fetch_or(kStop);
    else w.fetch_and(static_cast<uint8_t>(~kStop));
  }
};
FaultWord g_fault;
// R69: the first fault of this load, for the log (fault latched line): the SEH site, the exception code and the
// faulting address as module + offset (Tick resolves the module). A site's number is its line in this file when the sites
// were named, and stays: __LINE__ would change the payload's bytes with every line above it. The log names the site too.
enum FaultSite : int {
  kFaultJob = 1381,         // the worker's summary (ProcessJobSeh)
  kFaultToggle = 2319,      // our entries put back after a table toggle (AfterToggleSeh)
  kFaultRepair = 2394,      // ... and the table made normal again (RepairNormal, TpAfter)
  kFaultDrawPre = 7241,     // before a draw of DCS's (DrawPreSeh)
  kFaultDrawPost = 7249,    // after it (DrawPostSeh)
  kFaultPreOverlay = 7855,  // Far depth's pre-overlay copy (FarPreOverlaySeh)
  kFaultBoundary = 8661,    // a pass boundary (OnBoundaryGuarded)
};
inline const char* FaultSiteName(int site) {
  switch (site) {
    case kFaultJob: return "the worker's summary";
    case kFaultToggle: return "after a table toggle";
    case kFaultRepair: return "the table repair";
    case kFaultDrawPre: return "before a draw";
    case kFaultDrawPost: return "after a draw";
    case kFaultPreOverlay: return "the pre-overlay copy";
    case kFaultBoundary: return "a pass boundary";
  }
  return "unnamed";
}
std::atomic<int> g_faultSite{0};
std::atomic<uint32_t> g_faultCode{0};
std::atomic<uintptr_t> g_faultAddr{0};
inline int FaultNote(EXCEPTION_POINTERS* ep, int site) {
  int none = 0;
  if (ep && ep->ExceptionRecord && g_faultSite.compare_exchange_strong(none, site)) {
    g_faultCode = ep->ExceptionRecord->ExceptionCode;
    g_faultAddr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
  }
  return EXCEPTION_EXECUTE_HANDLER;
}
// Which outputs are on ([Perception] FixationDepth, DepthGrid); either alone
// or both (then they share the boundary callback, the in-pass capture and
// the frame logic).
std::atomic<bool> g_coneOn{true}, g_gridOn{false};
// Whether the cone samples (the worker tick: a gaze reader publishes, a test gaze or GazeDof). Review 2026-11-29 (2):
// apart from g_coneOn and never part of Tick's reinstall test, so a gap of the gaze reader only pauses the sampling
// (before, each flip reinstalled fixation depth, and with it restarted the dual camera).
std::atomic<bool> g_coneReader{true};
inline bool ConeSampling() { return g_coneOn.load() && g_coneReader.load(std::memory_order_relaxed); }
std::atomic<uint64_t> g_gridDispatches{0}, g_gridPublished{0}, g_gridValid{0}, g_gridLate{0}, g_gridRingFull{0};
double g_gridUsSum = 0, g_gridUsMax = 0, g_gridCpuUsSum = 0;  // under g_statMutex
uint64_t g_gridUsN = 0, g_gridCpuN = 0;
std::atomic<int> g_targetK{0};     // size mode: rank among the largest runs
std::atomic<int> g_hmdOffset{0};   // HMD mode: HMD view index - GazeOut view index (learned by the FOV check)
std::atomic<uint64_t> g_periphFrames{0}, g_afterWater{0}, g_waterFrames{0};
std::atomic<int> g_passesMin{0}, g_passesMax{0};  // GBufferPass executions in the sampled run (since the last log)
std::atomic<uint64_t> g_execFrame{0};
std::atomic<int> g_verify{0};
std::atomic<bool> g_dumpWanted{false};
std::wstring g_dumpDir;  // set before g_dumpWanted
std::mutex g_statMutex;
double g_gpuUsSum = 0, g_gpuUsMax = 0, g_cpuUsSum = 0, g_cpuUsMax = 0, g_latSum = 0;
uint64_t g_gpuN = 0, g_cpuN = 0, g_latN = 0;
DepthIn g_last{};
int g_lastConv = -1;
std::string g_lastNote;
// Verify mode: per run rank.
struct RankInfo {
  int w = 0, h = 0, best = -2, dcsSamples = 0;
  double fov[4] = {}, camX = 0;
  float median = 0, nearShare = 0;
};
RankInfo g_rank[16];
// Latest DCS FOV of the sampled run (window sizing, test gaze).
// DCS's FOV per sampled index (HMD view or run rank) from the latest readback
// (window sizing; the test gaze writer's fovTan).
std::atomic<float> g_dcsFov[8][4] = {};
std::atomic<bool> g_haveDcsFov[8] = {};

// ---------------------------------------------------------------------------
// Render-thread state
// ---------------------------------------------------------------------------

struct Slot {
  bool busy = false, gpu = false, timed = false;
  uint64_t frame = 0;
  ID3D11Buffer* staging = nullptr;
  ID3D11Query* ts0 = nullptr;
  ID3D11Query* ts1 = nullptr;
  ID3D11Query* dj = nullptr;
  // meta
  GazeOut gaze{};
  uint32_t view = 0;
  int G = 0, half = 0, stride = 1, rank = 0, w = 0, h = 0;
  Viewport vp;
  double gx = 0, gy = 0, cpuUs = 0;
  bool wantFocus = false;
  bool hmdMode = false;  // rank = HMD view index (else rank among the largest runs)
  bool afterWater = false, periphery = false;
  double coneDeg = kConeDeg, ringDeg = kRingDeg;
};

struct SrvEntry {
  ID3D11Resource* tex = nullptr;  // identity only (the SRV holds the reference)
  UINT slice = 0;
  int variant = 0;
  ID3D11ShaderResourceView* srv = nullptr;
  ID3D11ShaderResourceView* stencil = nullptr;  // may be null (no stencil plane)
  uint64_t lastFrame = 0;
};

struct Run {
  bool open = false;
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11Resource* tex = nullptr;  // identity (held by dsv)
  UINT slice = 0;
  int variant = 0;
  DXGI_FORMAT texFmt = DXGI_FORMAT_UNKNOWN;
  UINT texW = 0, texH = 0;
  D3D11_VIEWPORT vp{};
  ID3D11Buffer* cb = nullptr;
  UINT cbFirst = 0, cbNum = 0;
  D3D11_COMPARISON_FUNC depthFunc = D3D11_COMPARISON_NEVER;
  int passes = 0;  // GBufferPass executions merged into this run so far
  // Far depth export (far_depth.h): DCS's texture as it is (texFmt is
  // UNKNOWN without an SRV bind flag), whether the in-pass arm held, and the
  // CPU copy of this pass's cPerView matrices (logical P[r][c] at r * 4 + c).
  DXGI_FORMAT rawFmt = DXGI_FORMAT_UNKNOWN;
  UINT mipLevels = 1;
  bool armOk = false, cpuProj = false;
  float proj[16] = {}, viewInv[16] = {};
  float origin[3] = {};    // R71: this pass's gOrigin (DCS's floating render origin) when originOk
  bool originOk = false;
};

struct State {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  ID3D11DeviceContext1* ctx1 = nullptr;
  ID3D11ComputeShader* cs[4] = {};
  ID3D11Buffer* params = nullptr;
  ID3D11Buffer* out = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  Slot ring[3];
  int head = 0, count = 0;
  // Depth grid: shaders, parameters, the raw output buffer and its ring.
  ID3D11ComputeShader* gridCs[4] = {};
  ID3D11Buffer* gridParams = nullptr;
  ID3D11Buffer* gridOut = nullptr;
  ID3D11UnorderedAccessView* gridUav = nullptr;
  Slot gridRing[3];  // staging, queries, frame, gaze, view, afterWater
  int gridHead = 0, gridCount = 0;
  Run gridPending;
  bool hasGridPending = false;
  SrvEntry srv[8];  // R65: 8 (was 4): the cockpit mask samples up to four HMD views' targets besides the cone / grid
  Run run;
  // Frame.
  uint64_t frame = 0;
  int runsThisFrame = 0;
  bool sampled = false;
  std::vector<std::pair<int, int>> sizes, lastSizes;
  uint32_t verifyCounter = 0;
  bool loggedSetup = false;
  int hmdOrd = 0, lastHmdCount = 0;  // CopyToHMDPass ends in this / the last frame
  // The frame's decision (Decide): gaze, GazeOut view to sample, fallback.
  bool decided = false, haveGaze = false, focus = false, periphery = false;
  GazeOut gaze{};
  uint32_t want = 2;
  // The target run waits for DCS's water passes (FlushPending).
  Run pending;
  bool hasPending = false, pendingHmd = false, waterSeen = false;
  int pendingIdx = 0, pendingW = 0, pendingH = 0;
  bool content = false;              // a G-buffer run or an HMD copy since the frame began
  // Far depth export: the focus view waiting for its WaterSeaPass end.
  Run farPending;
  bool hasFarPending = false;
  int farIdx = 0;
  // Gaze freshness.
  uint64_t lastGazeSeq = 0;
  uint64_t gazeSeqFrame = 0;
};
State g_s;
// R51 VrFx (color_pass.h FxViewPre): every HMD view's last G-buffer run (its depth target and cPerView), kept until
// the view's next run; render thread only.
Run g_fxRun[4];
bool g_fxRunValid[4] = {};
