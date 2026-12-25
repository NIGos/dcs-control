// Per DLSS view: the gate, its state, the developer tuning file, flags, timing
// Part of dlss_repair.h, included there in its place (inside its namespace); not a header of its own.

struct Params {
  int32_t size[2], mvBase[2];
  float mvScale[2];
  uint32_t flags, frames;
  float ratio[2], jitter[2];
  int32_t colorBase[2], outBase[2], outSize[2];
  float strength;
  uint32_t flatFrames;  // [DLSS] EdgeRepairFlatFrames (0: off)
  int32_t depthBase[2];
  float zRatio;
  float lightRatio;  // [DLSS] EdgeRepairLights / 100 (0: off)
  float injRatio;    // [DLSS] EdgeRepairInject / 100: the brightness fallback's ratio (110..2000 %; the exact mask: kLitRatio)
  uint32_t reach;  // [DLSS] EdgeRepairInjectReach scaled by the view (InjectReach: long | short << 16)
  uint32_t partThr, glassThr;  // [DLSS] EdgeRepairParticles, EdgeRepairGlass
};
static_assert(sizeof(Params) == 112, "drep::Params layout");

// The low-light gate ([DLSS] EdgeRepairLowLight=1, fix/day-gate 2026-12-04). By day DLSS's own history is right where an
// object uncovers the world (bright, distinct colours: its colour check drops the stale history), and the repair's
// replacement (one frame at render resolution) is the worse image: the pilot saw a slight trail behind an aircraft
// taking off in daylight. The trail the repair exists for comes at dusk and at night. So with the gate the repair after
// DLSS (age pass, tone pass, blend, light clamp) runs only while the scene is dark:
//  - the level: the log-average luminance of DCS's colour (the meter pass, one sample per 8x8 render tile; the views'
//    means weighted by their samples, readings older than kMeterStaleSec dropped). Scene-referred, before DCS's
//    exposure: day ~0.07-0.2, dusk ~0.002, night ~0.0004 (A1_EXPOSURE.md). With quad views only the periphery views
//    count (REVIEW_R4 #6): they cover the whole field of view around the head, while the focus views (about 3/4 of the
//    samples) follow the gaze, so a level near the threshold would open and close the gate as the pilot looks from the
//    cockpit to the sky. Without a periphery reading (one view, or the class unknown) every view counts;
//  - open (repair) below EdgeRepairLowLightLevel / 100000 (default 0.01), closed above kOffRatio times that (0.02): the
//    band between keeps the state, so a scene near the threshold does not flicker between the two;
//  - a fade of kFadeSec between the states: the weight multiplies the repair's strength and divides the light clamp's
//    ratio (a weaker clamp), so the change is never a step. The first reading of a mission sets the state at once;
//  - weight 0 (closed): nothing of the repair runs and DLSS's output is left exactly as DLSS made it (the meter alone
//    runs, a few microseconds); the ages start over when it opens again.
//  - the meter blind (REVIEW_R4 #2, REVIEW_R5 #1): its readback is taken two evaluations later without waiting; a PC
//    where it never lands in time would keep the gate closed even at night. After kBlindReads failed reads in a row the
//    gate keeps its last known state while the last reading is less than kBlindHoldSec old (a readback that lands only
//    now and then, on a deep GPU queue, must not open the gate by day between two readings), and counts as open, as
//    without the meter (fading in), only when no reading landed for kBlindHoldSec (or none ever did).
// The injection before DLSS (lights, vapour, glass) is not gated. EdgeRepairLowLight=0 (the module's default): the
// repair always runs, as before; the meter runs to log the level. A live switch between the two modes fades over
// kFadeSec too (REVIEW_R4 #9): Always is the gate held open.
namespace gate {
constexpr double kFadeSec = 2.0;
constexpr double kOffRatio = 2.0;
constexpr double kLevelUnit = 1e-5;  // EdgeRepairLowLightLevel's unit
constexpr double kMeterStaleSec = 1.0;
// Failed or empty meter reads in a row (every view counts, one success resets) before the gate counts the meter as
// blind: ~1 s with quad views at 72 fps, ~4 s with one view at 60 fps.
constexpr uint32_t kBlindReads = 240;
// The age of the last reading below which a run of failed reads keeps the last state instead of going blind.
constexpr double kBlindHoldSec = 30.0;
// The weight's state: w -1 until the first reading (then 0 or 1 at once), open = the target of the fade.
struct State {
  double w = -1.0;
  bool open = false;
};
// One step of the gate: the level (scene log-average luminance), the open threshold, the seconds since the last step.
inline State Step(State s, double level, double on, double dtSec) {
  if (level < on) s.open = true;
  else if (level > on * kOffRatio) s.open = false;
  else if (s.w < 0.0) s.open = level < on * 1.41421356;  // the first reading inside the band: its nearer side
  const double target = s.open ? 1.0 : 0.0;
  if (s.w < 0.0) {
    s.w = target;
  } else {
    const double step = dtSec > 0.0 ? dtSec / kFadeSec : 0.0;
    s.w = s.w < target ? (std::min)(target, s.w + step) : (std::max)(target, s.w - step);
  }
  return s;
}
// The meter's fixed-point sum and count as a mean log2 luminance (false without samples).
inline bool MeterMean(uint32_t sum, uint32_t n, double* meanLog2) {
  if (!n) return false;
  *meanLog2 = static_cast<double>(sum) / static_cast<double>(n) / DREP_METER_FIX + DREP_METER_LO;
  return true;
}
// The views' readings into one scene level (2^ weighted mean log2), false when none is recent.
// focus: a quad views focus view (dlssv::Class 2); its reading counts only without a periphery reading.
struct Reading {
  double meanLog2 = 0.0;
  uint32_t n = 0;
  int64_t qpc = 0;
  bool focus = false;
};
// all (optional): the level over every view, focus included (for the log).
inline bool SceneLevel(const Reading* r, int count, int64_t now, int64_t freq, double* level, double* all = nullptr) {
  double sp = 0.0, wp = 0.0, sa = 0.0, wa = 0.0;
  for (int i = 0; i < count; ++i)
    if (r[i].n && r[i].qpc && static_cast<double>(now - r[i].qpc) <= kMeterStaleSec * static_cast<double>(freq)) {
      sa += r[i].meanLog2 * r[i].n, wa += r[i].n;
      if (!r[i].focus) sp += r[i].meanLog2 * r[i].n, wp += r[i].n;
    }
  if (wa <= 0.0) return false;
  *level = wp > 0.0 ? std::exp2(sp / wp) : std::exp2(sa / wa);
  if (all) *all = std::exp2(sa / wa);
  return true;
}
// The gate's controller (render thread): the state, the last step's time, the meter's failed reads in a row, the time
// of the last reading (0: none yet).
struct Ctl {
  State s;
  int64_t qpc = 0;
  uint32_t miss = 0;
  int64_t lastOk = 0;
  bool blind = false;
};
// One meter read at now (QPC ticks, freq per second): 1 a reading, 0 none due yet (no meter, its first two
// evaluations), -1 failed (still in flight, Map failed, or no valid sample). Blind: kBlindReads failed in a row and no
// reading for kBlindHoldSec (or never one).
inline void Read(Ctl& c, int r, int64_t now, int64_t freq) {
  if (r > 0) {
    c.miss = 0, c.blind = false, c.lastOk = now;
    return;
  }
  if (r < 0 && c.miss < kBlindReads) ++c.miss;
  if (c.miss >= kBlindReads)
    c.blind = !c.lastOk || static_cast<double>(now - c.lastOk) > kBlindHoldSec * static_cast<double>(freq);
}
// The weight for one evaluation: -1 while nothing is known (Low light only: counted as closed by the caller; Always:
// full, as without the gate). Always (lowLight false) or a blind meter: the gate held open, fading in from where it
// was (a live switch from Low light only fades over kFadeSec); Low light only: one Step with the level when there is
// one, else the last state kept (a fade under way goes on to its end).
inline double Weight(Ctl& c, bool lowLight, bool haveLevel, double level, double on, double dtSec) {
  if (!lowLight || c.blind) {
    if (c.s.w < 0.0) {
      // Always from the start: full (a later switch to Low light only fades from there). Blind before any reading:
      // from closed, as the caller counted it, fading in.
      c.s = State{lowLight ? 0.0 : 1.0, true};
    } else {
      c.s.open = true;
      c.s.w = (std::min)(1.0, c.s.w + (dtSec > 0.0 ? dtSec / kFadeSec : 0.0));
    }
    return c.s.w;
  }
  if (haveLevel) {
    c.s = Step(c.s, level, on, dtSec);
  } else if (c.s.w >= 0.0 && dtSec > 0.0) {
    const double target = c.s.open ? 1.0 : 0.0, step = dtSec / kFadeSec;
    c.s.w = c.s.w < target ? (std::min)(target, c.s.w + step) : (std::max)(target, c.s.w - step);
  }
  return c.s.w;
}
// The repair's strength and the light clamp's ratio under weight w (w 1: as they are, bit for bit).
inline void Apply(double w, float* strength, float* lightRatio) {
  if (w >= 1.0) return;
  *strength = static_cast<float>(*strength * w);
  if (*lightRatio > 0.f) *lightRatio = w > 1e-3 ? static_cast<float>(*lightRatio / w) : 1e30f;
}
}  // namespace gate

template <class T>
inline void Rel(T*& p) {
  if (p) p->Release(), p = nullptr;
}

// A view of one of DCS's textures, kept while the texture is the same: the view holds a reference on it, so the
// texture (and its address) cannot change under it. Recreated only when DCS hands another texture.
struct ViewCache {
  ID3D11Resource* res = nullptr;  // identity only (the view holds the reference)
  ID3D11ShaderResourceView* srv = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  D3D11_TEXTURE2D_DESC desc{};
};
inline void FreeCache(ViewCache& c) {
  Rel(c.srv), Rel(c.uav);
  c.res = nullptr;
  c.desc = D3D11_TEXTURE2D_DESC{};
}

// One DLSS feature's state (a slot, by its handle).
struct ViewState {
  ID3D11Texture2D* age[2] = {};
  ID3D11ShaderResourceView* ageSrv[2] = {};
  ID3D11UnorderedAccessView* ageUav[2] = {};
  // This frame's and the previous frame's depth as reversed Z times 2^15 (R16_FLOAT, DREP_DEPTH_FRONT), indexed like age.
  ID3D11Texture2D* dz[2] = {};
  ID3D11ShaderResourceView* dzSrv[2] = {};
  ID3D11UnorderedAccessView* dzUav[2] = {};
  // The age pass's count of uncovered texels (one R32_UINT each, indexed like age): the camera-cut guard.
  ID3D11Buffer* cut[2] = {};
  ID3D11ShaderResourceView* cutSrv[2] = {};
  ID3D11UnorderedAccessView* cutUav[2] = {};
  // The age pass's 8x8 tile marks (R8_UINT, TileCount of the render size).
  ID3D11Texture2D* tiles = nullptr;
  ID3D11ShaderResourceView* tilesSrv = nullptr;
  ID3D11UnorderedAccessView* tilesUav = nullptr;
  uint32_t w = 0, h = 0;
  int cur = 0;
  int64_t lastQpc = 0;   // the last repaired evaluation (history gap test)
  bool havePrev = false;
  bool ageValid = false;  // age[cur] holds the last frame's ages
  // f7 VRAM ([DLSS] EdgeRepairParkAfter): evaluations in a row the low-light gate left closed, and whether the repair's
  // own textures (ages, depth copies, cut counts, tiles, output copy, tone sums, tile lists) are freed for that run
  // (Park; made again by Unpark when the gate opens: the history starts over then anyway).
  uint32_t closedN = 0;
  bool parked = false;
  // Injection: the feature's own MV copy (DCS's MV format), handed to DLSS.
  ID3D11Texture2D* inj = nullptr;
  ID3D11UnorderedAccessView* injUav = nullptr;
  uint32_t injW = 0, injH = 0;
  DXGI_FORMAT injFmt = DXGI_FORMAT_UNKNOWN;
  // The copy of DLSS's output the blend reads (per feature: the focus and periphery outputs differ in size): only where
  // the device cannot load the output's format from a UAV (InPlaceBlendOk; else the blend reads it in place).
  int inPlace = -1;  // the decision for inPlaceFmt (-1: not made yet)
  DXGI_FORMAT inPlaceFmt = DXGI_FORMAT_UNKNOWN;
  ID3D11Texture2D* old = nullptr;
  ID3D11ShaderResourceView* oldSrv = nullptr;
  uint32_t oldW = 0, oldH = 0;
  DXGI_FORMAT oldFmt = DXGI_FORMAT_UNKNOWN;
  // Views of DCS's textures for this feature (Before and After share them).
  ViewCache color, mv, depth, out;
  const void* handle = nullptr;
  uint64_t used = 0;
  int64_t lastUse = 0;  // QPC of its last evaluation: a slot idle for 2 s gives its textures back
  // The tone pass's per-tile sums (DLSS 5 only; kToneTileBytes each, TileCount of the output size).
  ID3D11Buffer* tone = nullptr;
  ID3D11ShaderResourceView* toneSrv = nullptr;
  ID3D11UnorderedAccessView* toneUav = nullptr;
  uint32_t toneN = 0;
  // The tile lists (kListShader; EnsureList, for an output of listN tiles): the blend's [0] and the tone pass's [1]
  // lists, written each frame (append views for the list pass, plain views for the passes reading them), and [2] every
  // tile in order (made once: the frames where every tile can change); their indirect arguments (two Dispatch argument
  // triples, blend then tone: args counted each frame, argsAll the whole output).
  ID3D11Buffer* list[3] = {};
  ID3D11UnorderedAccessView* listApp[2] = {};
  ID3D11UnorderedAccessView* listUav[3] = {};
  ID3D11Buffer *args = nullptr, *argsAll = nullptr;
  // The lists' counts the tone pass and the blend read (gListN: blend, tone): counts written each frame, countsAll
  // the whole output; for more than kListRow tiles, argsCs turns counts into args (argsUav).
  ID3D11Buffer *counts = nullptr, *countsAll = nullptr;
  ID3D11ShaderResourceView *countsSrv = nullptr, *countsAllSrv = nullptr;
  ID3D11UnorderedAccessView* argsUav = nullptr;
  ID3D11ComputeShader* argsCs = nullptr;
  uint32_t listN = 0;
  uint32_t loggedGen = 0;  // the mission generation its 'first view' line was logged in (0: not yet)
  // The scene meter (kMeterShader): its sum and count (2 x R32_UINT) and three staging copies read back two
  // evaluations later without waiting (meterN: evaluations metered since the buffers were made).
  ID3D11Buffer* meter = nullptr;
  ID3D11UnorderedAccessView* meterUav = nullptr;
  ID3D11Buffer* meterStage[3] = {};
  uint64_t meterN = 0;
};

// Config (worker), counters (any thread). g_on: the repair pass (After, [DLSS] EdgeRepair) runs; g_injOn: the injection
// pass (Before: [DLSS] EdgeRepairLightMotion, EdgeRepairParticles, EdgeRepairGlass) runs. Each without the other.
inline std::atomic<bool> g_on{false};
inline std::atomic<bool> g_injOn{false};
// The passes' tunings: the [DLSS] values (dlss_keys.h), each clamped when it was set.
using Tuning = ::dkeys::Values;
// The tunings as one snapshot: the worker stores them together (dlssv::Tick), a load is consistent (no mix of two
// ticks' values within one load; After, Before and EvalHook each load once, and the values only change on an ini
// edit). A sequence lock over atomic fields: one writer (the worker; the tests on their own thread), readers retry
// while a store is in progress (a dozen ints, about once a second). Race-free in the C++ memory model: every field is
// an atomic, the sequence orders.
class TuningBox {
 public:
  static constexpr int kN = ::dkeys::kCount;
  TuningBox() { Store(Tuning{}); }
  void Store(const Tuning& t) {
    int v[kN];
    for (int i = 0; i < kN; ++i) v[i] = t[static_cast<::dkeys::Id>(i)];
    const uint32_t s0 = seq_.load(std::memory_order_relaxed);
    seq_.store(s0 + 1, std::memory_order_relaxed);  // odd: a store in progress
    std::atomic_thread_fence(std::memory_order_release);
    for (int i = 0; i < kN; ++i) f_[i].store(v[i], std::memory_order_relaxed);
    seq_.store(s0 + 2, std::memory_order_release);
  }
  Tuning Load() const {
    int v[kN];
    for (;;) {
      const uint32_t s0 = seq_.load(std::memory_order_acquire);
      if (s0 & 1u) {
        YieldProcessor();
        continue;
      }
      for (int i = 0; i < kN; ++i) v[i] = f_[i].load(std::memory_order_relaxed);
      std::atomic_thread_fence(std::memory_order_acquire);
      if (seq_.load(std::memory_order_relaxed) == s0) break;
    }
    Tuning t;
    for (int i = 0; i < kN; ++i) t.Set(static_cast<::dkeys::Id>(i), v[i]);  // (stored clamped: Set keeps them as they are)
    return t;
  }

 private:
  std::atomic<uint32_t> seq_{0};
  std::atomic<int> f_[kN] = {};
};
inline TuningBox g_tuning;
// The light clamp's ratio when on (EdgeRepairLights > 0): at least 1.1x (the key itself allows 1..109 percent, read
// as 110).
constexpr int kLightRatioOnMin = 110;
// Injections that ran with the lights' motion on (flag 256 off), for the summary's light part.
inline std::atomic<uint64_t> g_injLights{0};
inline std::atomic<uint64_t> g_injected{0};
inline std::atomic<uint64_t> g_lmMatched{0}, g_lmUnmatched{0};  // evaluations with / without this frame's emitter mask
inline std::atomic<uint64_t> g_applied{0}, g_skipped{0};
inline std::atomic<uint64_t> g_inPlaceN{0}, g_copyN{0};  // blends over DLSS's output in place / over its copy
inline std::atomic<bool> g_dead{false};
// A fault in Before(), or the shaders both passes share could not be made: the injection off for the session (the
// worker's tick no longer turns it back on). A fault of the repair pass (g_dead) leaves the injection running.
inline std::atomic<bool> g_injDead{false};
inline std::atomic<const char*> g_injWhy{"a fault in the injection pass"};  // set before g_injDead (logged once)
// QPC of the last DLSS evaluation seen by the evaluate hook (render thread; 0 = none yet): the worker's tick draws the
// masks only while DCS evaluates DLSS (dlss_views.h Tick).
inline std::atomic<int64_t> g_lastEvalQpc{0};
// The clock of the evaluations' and slots' times (g_lastEvalQpc, a slot's lastUse and lastQpc, the worker's idle test):
// QueryPerformanceCounter; tests put a clock of their own in g_testQpc (QPC ticks; null: the QPC).
inline int64_t (*g_testQpc)() = nullptr;
inline int64_t NowQpc() {
  if (g_testQpc) return g_testQpc();
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return q.QuadPart;
}
// The worker turned the repair or the injection off: the next evaluation (render thread) releases what neither uses
// (ReleaseUnused).
inline std::atomic<bool> g_releasePending{false};
// Shaders: compiled by the worker (no device), created on the render thread. g_blendInBlob: the blend reading DLSS's
// output in place (DREP_INPLACE; empty when it does not compile: the copy path then).
inline std::vector<uint8_t> g_ageBlob, g_blendBlob, g_blendInBlob, g_injBlob;
// The tile lists' two stages (kListShader: the blend's, DREP_LIST_TONE the tone pass's).
inline std::vector<uint8_t> g_listBlob, g_listToneBlob;
// The lists' indirect arguments from their counts (kListArgsShader: outputs of more than kListRow tiles).
inline std::vector<uint8_t> g_listArgsBlob;
// The tone pass and the toned blend, each over the copy and in place (optional: without them the repair
// leaves DLSS 5's output alone).
inline std::vector<uint8_t> g_toneBlob, g_toneInBlob, g_blendToneBlob, g_blendToneInBlob;
inline std::vector<uint8_t> g_meterBlob;  // the scene meter (optional: without it the gate stays open)
inline std::atomic<bool> g_blobs{false};
// The low-light gate (render thread: g_gate, g_gateRd, g_gateGen; the worker reads the atomics for its lines).
inline gate::Ctl g_gate;
inline gate::Reading g_gateRd[8];  // by view slot (g_v)
inline uint32_t g_gateGen = 0;
inline std::atomic<float> g_gateLevel{-1.f};   // the last scene level (-1: none yet)
inline std::atomic<float> g_gateLevelAll{-1.f};  // the same over every view, the focus views included
inline std::atomic<int> g_gateBlind{0};        // 1 while the meter's reads keep failing (the gate held open)
inline std::atomic<int> g_gateNoMeter{0};      // Low light only without the meter: 1 shader missing, 2 buffers failed
inline std::atomic<float> g_gateW{-1.f};       // the last weight (-1: unknown)
inline std::atomic<int> g_gateOpen{-1};        // the last state (-1: unknown, 0 closed, 1 open)
inline int g_gateState = -1;                     // render thread: -1 unknown or Always, 0 closed, 1 open, 2 blind
inline std::atomic<uint64_t> g_gateChanges{0};   // Low light only: changes between closed, open and blind (the log)
inline std::atomic<uint64_t> g_parks{0};        // f7: views whose repair textures the closed gate freed (Park)
inline std::atomic<uint64_t> g_unparks{0};      // f7: made again when the gate opened (Unpark)
inline std::atomic<uint64_t> g_unparkFailed{0};  // f7: an Unpark that could not make them (that evaluation left stock)
inline std::atomic<uint64_t> g_gateStock{0};   // evaluations the gate left as DLSS made them
inline std::atomic<uint64_t> g_gateFading{0};  // evaluations repaired at a weight below 1
// Diagnostics: totals for the always-on summary (the Instrument line's in-place / copy counts are
// reset by its 30 s line), DLSS 5 evaluations toned / left out, the mission generation ('first view' again after a
// mission change) and the summary request (dlssv::life::NoteMissionEvent).
inline std::atomic<uint64_t> g_inPlaceAll{0}, g_copyAll{0}, g_toned{0}, g_toneMissed{0};
inline std::atomic<uint32_t> g_missionGen{1};
inline std::atomic<bool> g_summaryReq{false};
inline char g_why[192] = {};  // the first reason it stopped (logged once); written before g_dead is set, read after
inline char g_optWhy[256] = {};  // the first optional shader that did not compile (worker)
// [DLSS] Instrument (worker): the passes' GPU timestamps (Before's injection, each pass of After) are taken only then.
inline std::atomic<bool> g_instr{false};

// Pure (dlss_cost_test.h). The tiles of a render size (8x8, one an age-pass group).
inline uint32_t TileCount(uint32_t n) { return (n + 7u) / 8u; }
// The tile lists' indirect grid (DREP_GROUP_OF, kListArgsShader): rows of kListRow groups (D3D11's limit a dimension).
// A list of n tiles: X = min(n, kListRow), Y = ceil(n / kListRow), so X <= 65535, Y <= 65535 and X * Y >= n (the
// spare groups of the last row write nothing).
constexpr uint32_t kListRow = 65535;
inline void ListArgs(uint32_t n, uint32_t out[3]) {
  out[0] = n < kListRow ? n : kListRow;
  out[1] = (n + kListRow - 1u) / kListRow;
  out[2] = 1;
}
// The camera-cut limit of a w x h view (DREP_SHARED CUT_LIMIT): more uncovered texels than this at once is a cut.
inline uint32_t CutLimit(uint32_t w, uint32_t h) { return w * h * kCutTenths / 10u; }
// The blend reads DLSS's output in place (no copy) when the device loads the output's format from a typed UAV
// (D3D11_FEATURE_D3D11_OPTIONS2 TypedUAVLoadAdditionalFormats, then the format's D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD;
// R32_FLOAT / R32_UINT / R32_SINT load on every D3D11 device) and the in-place shader was made.
inline bool InPlaceBlendOk(DXGI_FORMAT f, bool additionalFormats, UINT support2, bool shaderMade) {
  if (!shaderMade) return false;
  if (f == DXGI_FORMAT_R32_FLOAT || f == DXGI_FORMAT_R32_UINT || f == DXGI_FORMAT_R32_SINT) return true;
  return additionalFormats && (support2 & D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD) != 0;
}
// The bytes the repair keeps per feature (VRAM estimate for the tests): two ages (R16_UINT), two depth copies (R16F),
// the tiles (R8), the two cut counters, and the output copy when the blend cannot read in place.
inline uint64_t RepairBytes(uint32_t w, uint32_t h, uint32_t outW, uint32_t outH, uint32_t outBpp, bool inPlace) {
  const uint64_t px = static_cast<uint64_t>(w) * h;
  return 2 * px * 2 + 2 * px * 2 + static_cast<uint64_t>(TileCount(w)) * TileCount(h) + 2 * 4 +
         (inPlace ? 0 : static_cast<uint64_t>(outW) * outH * outBpp);
}

// The passes' constant-buffer flags, pure (the tests check them without a GPU). After: the
// emitter mask's two roles, apart.
//  32: the emitter ages and the light clamp's gate, whenever the emitter coverage is drawn (maskExpected: the masks on
//      and dmask::g_emOn, i.e. [DLSS] EdgeRepairLightMask with the repair or the lights running). Set from that, not
//      from a mask found: a view whose mask is missing this frame binds none, reads 0 (no emitter), its emitter ages run
//      on and the clamp stays gated (it never turns on everywhere for a frame).
//  512: Repair() leaves the emitters' lit texels to DLSS: only while their motion is injected (emittersInjected).
inline bool AfterMaskExpected(bool lmOn, bool emOn) { return lmOn && emOn; }
inline bool AfterEmittersInjected(bool lightOn, bool injOn, bool injDead) { return lightOn && injOn && !injDead; }
inline uint32_t AfterFlags(bool ageValid, int mode, bool maskExpected, bool emittersInjected, bool depthNotInverted) {
  return (ageValid ? flag::kAgeValid : 0u) | (mode == 2 ? flag::kPaint : 0u) | (mode == 3 ? flag::kClip : 0u) |
         (maskExpected ? flag::kEmitterAges : 0u) | (maskExpected && emittersInjected ? flag::kLeaveLitEmitters : 0u) |
         (depthNotInverted ? flag::kDepthNotInverted : 0u);
}
// Before: kInjExactMask the view's exact emitter mask (else the brightness fallback, whose point test is unconditional),
// kInjNoLights no light is an emitter (the alpha effects and the glass only), kInjAlphaFx the alpha-effect mask,
// kInjGlass the cockpit-glass mask. The last two come only with kInjExactMask (FindViewMasks hands the alpha-effect and
// glass masks off the view's emitter-mask entry).
inline uint32_t InjectFlags(bool depthNotInverted, bool haveLight, bool lights, bool havePart, bool haveGlass) {
  return (depthNotInverted ? flag::kDepthNotInverted : 0u) | (haveLight ? flag::kInjExactMask : 0u) |
         (lights ? 0u : flag::kInjNoLights) | (havePart ? flag::kInjAlphaFx : 0u) | (haveGlass ? flag::kInjGlass : 0u);
}
// The injection's reach in render px, scaled by the view's render width against a reference so
// that views of different render density reach about the same angle: [DLSS] EdgeRepairInjectReach (8..256, default 64)
// and the short reach (8) hold at kReachRefWidth = 1176 px, the focus views' render width with the user's Quad Views
// settings (DCS 2.9: periphery 604, focus 1176: dlss_views.h). The periphery (604) gets about half: 33 and 4 px.
// The width is all the DLSS hook knows of a view: within one Quad Views setup the focus covers a smaller angle than the
// periphery, so its density ratio is larger than its width ratio (the scaling narrows the gap, it does not close it);
// a stereo or 2D view (no foveated split) is taken by its width alone. Scale clamped to [0.25, 4]; long reach
// 2..1024, short 2..long. Packed for the shader: long in the low 16 bits, short in the high 16 bits. key: the key's
// value as Tuning holds it (8..256).
constexpr uint32_t kReachRefWidth = 1176;
inline uint32_t InjectReach(int key, uint32_t renderW) {
  const double s = std::clamp(renderW ? static_cast<double>(renderW) / kReachRefWidth : 1.0, 0.25, 4.0);
  const int longR = std::clamp(static_cast<int>(std::lround(key * s)), 2, 1024);
  const int shortR = std::clamp(static_cast<int>(std::lround(8.0 * s)), 2, longR);
  return static_cast<uint32_t>(longR) | (static_cast<uint32_t>(shortR) << 16);
}
// Worker: the passes' new states, then (a pass turned off) the release request. The render thread clears the request
// and then reads the states, so it must never see the request with the old ones (it would release nothing and the
// request would be lost). Returns whether a pass turned off. g_testBeforeRelease: tests only (sees the states the
// request will be published with).
inline void (*g_testBeforeRelease)() = nullptr;
inline bool SetPassStates(bool repairNow, bool injNow) {
  const bool passOff = (!repairNow && g_on.load()) || (!injNow && g_injOn.load());
  g_on.store(repairNow);
  g_injOn.store(injNow);
  if (passOff) {
    if (g_testBeforeRelease) g_testBeforeRelease();
    g_releasePending.store(true);
  }
  return passOff;
}

// Render thread state.
inline ID3D11Device* g_dev = nullptr;
inline ID3D11ComputeShader* g_ageCs = nullptr;
inline ID3D11ComputeShader *g_listCs = nullptr, *g_listToneCs = nullptr;
inline ID3D11ComputeShader* g_blendCs = nullptr;
inline ID3D11ComputeShader* g_blendInCs = nullptr;  // null: no in-place blend on this device (the copy path)
inline int g_typedLoad = -1;  // the device's TypedUAVLoadAdditionalFormats (-1: not asked yet)
inline ID3D11ComputeShader* g_injCs = nullptr;
inline ID3D11ComputeShader* g_meterCs = nullptr;  // the scene meter (null: the gate stays open)
inline ID3D11ComputeShader *g_toneCs = nullptr, *g_toneInCs = nullptr, *g_blendToneCs = nullptr, *g_blendToneInCs = nullptr;
inline ID3D11Buffer* g_cb = nullptr;
inline ViewState g_v[8];  // the DLSS features (by handle; four with Quad Views, two in stereo)
inline uint64_t g_useClock = 0;
inline bool g_firstLogged = false;  // the 'first view' line
inline bool g_badLogged = false;    // the 'not usable' line
// GPU time of the passes ([DLSS] Instrument only; D3D11 timestamps, a ring of 16, read back without waiting): per
// segment microseconds summed and counted, for the worker's 30 s lines. An evaluation's timing starts with a stamp and
// each Mark ends a segment (After: age, copy, blend; Before: injection). g_gpuUs / g_gpuN: After's whole span.
enum Seg { kSegInject = 0, kSegAge, kSegCopy, kSegBlend, kSegCount };
struct Timing {
  ID3D11Query* dj = nullptr;
  ID3D11Query* ts[4] = {};  // the start, then one per Mark
  int seg[3] = {};          // the segment each Mark ends
  int n = 0;                // Marks taken
  bool after = false;       // After's span (g_gpuUs)
  bool pending = false;
};
inline Timing g_t[16];
inline int g_tNext = 0;
inline std::atomic<uint64_t> g_gpuUs{0}, g_gpuN{0};
inline std::atomic<uint64_t> g_segUs[kSegCount] = {}, g_segN[kSegCount] = {};
inline void PollTiming(ID3D11DeviceContext* c) {
  for (Timing& t : g_t) {
    if (!t.pending) continue;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    if (c->GetData(t.dj, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
    UINT64 s[4] = {};
    bool all = true;
    for (int i = 0; i <= t.n && all; ++i) all = c->GetData(t.ts[i], &s[i], sizeof(s[i]), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
    if (!all) continue;
    t.pending = false;
    if (dj.Disjoint || !dj.Frequency) continue;
    for (int i = 0; i < t.n; ++i)
      if (s[i + 1] >= s[i]) {
        g_segUs[t.seg[i]].fetch_add((s[i + 1] - s[i]) * 1000000ull / dj.Frequency, std::memory_order_relaxed);
        g_segN[t.seg[i]].fetch_add(1, std::memory_order_relaxed);
      }
    if (t.after && t.n && s[t.n] > s[0]) {
      g_gpuUs.fetch_add((s[t.n] - s[0]) * 1000000ull / dj.Frequency, std::memory_order_relaxed);
      g_gpuN.fetch_add(1, std::memory_order_relaxed);
    }
  }
}
// Null (nothing timed) without [DLSS] Instrument, while the ring's slot is still in flight, or without queries.
inline Timing* BeginTiming(ID3D11Device* dev, ID3D11DeviceContext* c, bool after) {
  if (!g_instr.load(std::memory_order_relaxed)) return nullptr;
  PollTiming(c);
  Timing& t = g_t[g_tNext];
  if (t.pending) return nullptr;  // still in flight: this one is not timed
  if (!t.dj) {
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    D3D11_QUERY_DESC qt{D3D11_QUERY_TIMESTAMP, 0};
    bool ok = SUCCEEDED(dev->CreateQuery(&qd, &t.dj));
    for (auto*& q : t.ts) ok = ok && SUCCEEDED(dev->CreateQuery(&qt, &q));
    if (!ok) {
      Rel(t.dj);
      for (auto*& q : t.ts) Rel(q);
      return nullptr;
    }
  }
  g_tNext = (g_tNext + 1) & 15;
  t.n = 0, t.after = after;
  c->Begin(t.dj);
  c->End(t.ts[0]);
  return &t;
}
inline void MarkTiming(ID3D11DeviceContext* c, Timing* t, int seg) {
  if (!t || t->n >= 3) return;
  t->seg[t->n] = seg;
  c->End(t->ts[++t->n]);
}
inline void EndTiming(ID3D11DeviceContext* c, Timing* t) {
  if (!t) return;
  c->End(t->dj);
  t->pending = true;
}
inline void FreeTiming() {
  for (Timing& tm : g_t) {
    Rel(tm.dj);
    for (auto*& q : tm.ts) Rel(q);
    tm.pending = false, tm.n = 0;
  }
}
