// Late draw runs ([D3D] LateDrawRuns, default 0, live): the model and glass draws of DCS's transparent passes, which DCS
// submits one by one on the render thread, without the state calls that repeat the previous draw's.
//
// What stops these draws from being recorded, and what does not (census 2026-11-17, capture 2.9.33): the item list is
// final before the pass and only the material's 304-byte buffer, the vertex / index buffers, the material textures and
// the FX pass change between two model draws; the HUD's and the displays' draws compute their matrix at the draw itself,
// so their data is final only there and a worker cannot take them. This lever is the part of the gain that needs no
// worker: about half of the transparent model draws use the FX pass, and so the whole pipeline state, of the draw before.
//
// How: SimplePassData's execute (vt[19]) opens a run state for TransparentPass, TransparentDecalPass and
// TransparentCockpitPass on the render thread. SceneRenderable's hook (gb_count.h, one hook for everybody) asks us first
// while one is open: an item of ModelMaterialMT or GlassMaterialMT in a plain model pass goes straight to DCS's own code
// (the G-buffer observer and override have nothing to do for it). SPassBlock::Apply (vt[13]) inside such an item, when it
// is the same FX pass and raster index as the last Apply of an unbroken chain of such items, runs our short form:
//   - same as stock (fx_skip.h has the disassembly): the timer step, every record stamp, the dirty constant uploads, the
//     bound arrays, the renderer's view cache and setShaderResources;
//   - left out: the state, sampler, shader and constant-buffer calls whose arguments are, value for value, what the last
//     Apply of the chain bound. A constant buffer whose object changed is bound as stock would.
// Between two such Applies only DCS's submit runs (every function of it hashed: resolver lever LateRuns), which reaches
// the context only through the renderer; our own mask replays put back what they change (fixation_depth.h).
//
// The chain breaks, and DCS's own Apply runs, at: any item that is not one of ours (seen by its place in the live list,
// so items of other classes and switch entries count), any Apply outside an item, another FX pass or raster index, a
// changed state object / factor / mask / reference / sampler / shader, a record DCS would evaluate, another context, a
// ClearState / ExecuteCommandList / SwapDeviceContextState (d3ds::g_omTouch), the renderer's tessellation flag, and FX
// passes with a render target block, a compute block or UAVs.
//
// Guard: one short Apply in LateDrawRunsVerify (default 1024; the first 64 of a session too) is compared with what
// stock leaves behind, memory and context (fx_skip.h's predictions, themselves tested against DCS's code). At the first
// difference stock runs at once and the lever is off for the session.
//
// The line "late runs:" (LateDrawRunsLogSec): items seen, taken, refused by reason; Applies; the share a recorder on a
// worker could take (unbroken stretches of 30 items and more); time saved by our own clock (every 32nd eligible repeat is
// left to stock and timed, another one timed short); and the HUD's and displays' Applies and render-thread time.
// Mode 2 only counts. Refused beside every other user of the two slots (worker.inc).
// Included once from main.cpp inside its anonymous namespace, after fx_skip.h, fwd_split.h and fixation_depth.h.
#pragma once

namespace laterun {

namespace fs = fxskip;
using fs::At;

// ---------------------------------------------------------------------------
// The plan of one FX pass (static part) and what its last Apply bound
// ---------------------------------------------------------------------------

constexpr int kMaxWatch = 112, kMaxCb = 64, kMaxCbDep = 24, kMaxRange = 56, kMaxDyn = 48, kPlans = 64;

enum No : uint8_t {  // why an Apply inside one of our items went to stock
  kNoOk,
  kNoFirst,     // the first of a chain, or another FX pass / raster index than the last
  kNoShape,     // RT block, compute block, UAVs, too large for a plan
  kNoState,     // a state object, factor, sampler or shader changed
  kNoRecord,    // DCS would evaluate a record
  kNoTess,      // the renderer's tessellation flag
  kNoTouch,     // a context call that drops state since the last Apply
  kNoContext,   // not the renderer's context
  kNoFault,
  kNoCount
};
const char* const kNoName[kNoCount] = {"ok",     "new state", "shape",         "state changed", "record",
                                       "tess",   "context touched", "other context", "fault"};

struct Range {
  uint8_t* recs;
  uint32_t n;
};
struct CbDep {
  uint8_t* dep;
  uint16_t at, n;  // its pointers in cbVal
};
struct Plan {
  const uint8_t* pass = nullptr;
  uint32_t rs = 0;
  uint32_t gen = 0;  // the pass execution it was made in
  bool ok = false, tess = false;
  int nWatch = 0, nRange = 0, nDyn = 0, nDep = 0, nCb = 0;
  const uint64_t* watch[kMaxWatch];
  Range range[kMaxRange];
  const uint8_t* dyn[kMaxDyn];
  CbDep dep[kMaxCbDep];
  uint8_t depEnd[fs::kStages];  // CB dependencies of stages 0..k end here
  uint8_t* blk[fs::kStages];
  // What the last Apply of the chain bound (Snap).
  uint64_t val[kMaxWatch];
  void* cbVal[kMaxCb];
};

inline bool AddWatch(Plan& p, const void* at) {
  if (p.nWatch >= kMaxWatch) return false;
  p.watch[p.nWatch++] = static_cast<const uint64_t*>(at);
  return true;
}
inline bool AddRecs(Plan& p, uint8_t* recs, uint32_t n) {
  if (!n) return true;
  if (p.nRange >= kMaxRange || n > fs::kMaxRecs) return false;
  p.range[p.nRange++] = {recs, n};
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t type = At<uint32_t>(recs + i * fs::kRecSize, fs::kRecType);
    if (type != 2 && type != 4 && type != 8) continue;
    if (p.nDyn >= kMaxDyn) return false;
    p.dyn[p.nDyn++] = recs + i * fs::kRecSize;
  }
  return true;
}
inline bool AddBlock(Plan& p, uint8_t* b) {
  return (At<uint8_t>(b, fs::kSbFlags) & 1) || AddRecs(p, At<uint8_t*>(b, fs::kSbAssign), At<uint32_t>(b, fs::kSbAssignN));
}

// The FX pass's fixed structure. False: DCS's own Apply always runs for it. Reads only.
inline bool Build(uint8_t* pass, uint32_t rs, Plan& p) {
  p.nWatch = p.nRange = p.nDyn = p.nDep = p.nCb = 0;
  p.pass = pass, p.rs = rs, p.ok = false, p.tess = false;
  if (At<void*>(pass, fs::kPRtBlk) || At<void*>(pass, fs::kPCs)) return false;
  if (!AddRecs(p, At<uint8_t*>(pass, fs::kPAssign), At<uint32_t>(pass, fs::kPAssignN))) return false;
  if (uint8_t* b = At<uint8_t*>(pass, fs::kPBlendBlk)) {
    if (!AddBlock(p, b) || !AddWatch(p, b + fs::kSbObj) || !AddWatch(p, pass + fs::kPBlendObj) ||
        !AddWatch(p, pass + fs::kPFactor) || !AddWatch(p, pass + fs::kPFactor + 8) || !AddWatch(p, pass + fs::kPMask))
      return false;
  }
  if (uint8_t* b = At<uint8_t*>(pass, fs::kPDepthBlk)) {
    if (!AddBlock(p, b) || !AddWatch(p, b + fs::kSbObj) || !AddWatch(p, pass + fs::kPDepthObj) ||
        !AddWatch(p, pass + fs::kPRef))
      return false;
  }
  if (uint8_t* b = At<uint8_t*>(pass, fs::kPRasterBlk))
    if (!AddBlock(p, b) || !AddWatch(p, b + static_cast<uint64_t>(rs) * 8 + fs::kSbObj)) return false;
  for (int k = 0; k < fs::kStages; ++k) {
    uint8_t* blk = p.blk[k] = At<uint8_t*>(pass, fs::kStageOff[k]);
    p.depEnd[k] = static_cast<uint8_t>(p.nDep);
    if (!blk) continue;
    if (At<uint32_t>(blk, fs::kBUavN)) return false;
    if (!AddWatch(p, blk + fs::kBShader)) return false;
    if (k >= 3 && At<void*>(blk, fs::kBShader)) p.tess = true;
    const uint32_t nCb = At<uint32_t>(blk, fs::kBCbN), nSamp = At<uint32_t>(blk, fs::kBSampN),
                   nSrv = At<uint32_t>(blk, fs::kBSrvN);
    if (nCb > fs::kMaxDeps || nSamp > fs::kMaxDeps || nSrv > fs::kMaxDeps ||
        At<uint32_t>(blk, fs::kBTbN) > fs::kMaxDeps)
      return false;
    for (uint32_t d = 0; d < nCb; ++d) {
      uint8_t* dep = At<uint8_t*>(blk, fs::kBCb) + d * fs::kDepSize;
      const uint32_t n = At<uint32_t>(dep, fs::kDCount);
      if (p.nDep >= kMaxCbDep || n > static_cast<uint32_t>(kMaxCb - p.nCb)) return false;
      p.dep[p.nDep++] = {dep, static_cast<uint16_t>(p.nCb), static_cast<uint16_t>(n)};
      p.nCb += static_cast<int>(n);
    }
    p.depEnd[k] = static_cast<uint8_t>(p.nDep);
    for (uint32_t d = 0; d < nSamp; ++d) {
      const uint8_t* dep = At<uint8_t*>(blk, fs::kBSamp) + d * fs::kDepSize;
      const uint32_t n = At<uint32_t>(dep, fs::kDCount);
      if (n > fs::kMaxSlots) return false;
      for (uint32_t i = 0; i < n; ++i)
        if (!AddBlock(p, At<uint8_t**>(dep, fs::kDFx)[i]) || !AddWatch(p, At<void**>(dep, fs::kDBound) + i)) return false;
    }
    uint32_t total = 0;
    for (uint32_t d = 0; d < nSrv; ++d) {
      const uint32_t n = At<uint32_t>(At<uint8_t*>(blk, fs::kBSrv) + d * fs::kDepSize, fs::kDCount);
      if (n > fs::kMaxSlots - total) return false;
      total += n;
    }
  }
  p.ok = true;
  return true;
}

// Right after an Apply: what it bound.
inline void Snap(Plan& p) {
  for (int i = 0; i < p.nWatch; ++i) p.val[i] = *p.watch[i];
  for (int d = 0; d < p.nDep; ++d)
    memcpy(p.cbVal + p.dep[d].at, At<void**>(p.dep[d].dep, fs::kDBound), p.dep[d].n * sizeof(void*));
}

// May the short Apply stand in for stock's (the last Apply on this context was this plan's, Snap taken after it)?
inline No May(const Plan& p, const uint8_t* r) {
  for (int i = 0; i < p.nWatch; ++i)
    if (*p.watch[i] != p.val[i]) return kNoState;
  for (int i = 0; i < p.nDyn; ++i)
    if (fs::WouldEvaluate(p.dyn[i])) return kNoRecord;
  if ((At<uint8_t>(r, fs::kRTess) != 0) != p.tess) return kNoTess;
  return kNoOk;
}

struct RunCount {
  uint64_t cbKept, cbBound, srvKept, srvBound;
};

// The short Apply. srvFn: what the setShaderResources call site calls now.
inline void Run(Plan& p, void* ctx, uint8_t* r, fs::SrvFn srvFn, RunCount& c) {
  uint8_t* fx = At<uint8_t*>(p.pass, fs::kPEffect);
  const uint64_t t = ++At<uint64_t>(fx, fs::kETimer);
  for (int i = 0; i < p.nRange; ++i) fs::Stamp(p.range[i].recs, p.range[i].n, t);
  int d = 0;
  for (int k = 0; k < fs::kStages; ++k) {
    uint8_t* blk = p.blk[k];
    if (!blk) continue;
    void* const* tbl = At<void* const*>(blk, fs::kBTable);
    bool rebound = false;  // ranges of a stage may overlap: after one is bound again, the later ones are too (DCS's order)
    for (; d < p.depEnd[k]; ++d) {
      const CbDep& cd = p.dep[d];
      uint8_t* const* cbs = At<uint8_t**>(cd.dep, fs::kDFx);
      for (uint32_t i = 0; i < cd.n; ++i) fs::Upload(ctx, cbs[i]);
      void** bound = At<void**>(cd.dep, fs::kDBound);
      bool same = !rebound;
      for (uint32_t i = 0; i < cd.n; ++i) same &= bound[i] == p.cbVal[cd.at + i];
      if (same) {
        c.cbKept++;
        continue;
      }
      reinterpret_cast<fs::SetRangeFn>(tbl[1])(ctx, At<uint32_t>(cd.dep, fs::kDStart), cd.n, bound);
      memcpy(p.cbVal + cd.at, bound, cd.n * sizeof(void*));
      c.cbBound++;
      rebound = true;
    }
    for (uint32_t i = 0, n = At<uint32_t>(blk, fs::kBTbN); i < n; ++i) fs::Upload(ctx, At<uint8_t**>(blk, fs::kBTb)[i]);
    const uint32_t nSrv = At<uint32_t>(blk, fs::kBSrvN);
    if (!nSrv) continue;
    const int st = fs::kStageIdx[k];
    void* const* cache = reinterpret_cast<void* const*>(r + fs::kRSrvCache + st * fs::kRSrvStride);
    uint32_t& cnt = At<uint32_t>(r, fs::kRSrvCount + st * 4);
    uint32_t total = 0;
    bool same = true;
    for (uint32_t s = 0; s < nSrv; ++s) {
      uint8_t* dep = At<uint8_t*>(blk, fs::kBSrv) + s * fs::kDepSize;
      void*** vars = At<void***>(dep, fs::kDFx);
      void** bound = At<void**>(dep, fs::kDBound);
      for (uint32_t i = 0, n = At<uint32_t>(dep, fs::kDCount); i < n; ++i, ++total) {
        void* v = *vars[i];
        bound[i] = v;
        same &= cache[total] == v;
      }
    }
    if (same && (cnt == total || (nSrv == 1 && cnt <= total))) {
      cnt = total;  // 0x1ac20 binds only what differs from its cache: nothing
      c.srvKept++;
      continue;
    }
    c.srvBound++;
    void* views[fs::kMaxSlots];
    uint32_t n = 0;
    for (uint32_t s = 0; s < nSrv; ++s) {
      uint8_t* dep = At<uint8_t*>(blk, fs::kBSrv) + s * fs::kDepSize;
      const uint32_t m = At<uint32_t>(dep, fs::kDCount);
      memcpy(views + n, At<void**>(dep, fs::kDBound), m * sizeof(void*));
      n += m;
      srvFn(r, st, tbl[3], 0, n, views);
    }
  }
}

// ---------------------------------------------------------------------------
// The live list: is this item the one right after our last?
// ---------------------------------------------------------------------------

struct Cursor {
  void** vec = nullptr;  // {begin, end, cap}, read again at every item
  int64_t at = -1;       // index of the last item seen
};
// True when `self` directly follows the last item seen. Moves the cursor to it.
inline bool Step(Cursor& c, void* self) {
  if (!c.vec) return false;
  void* const* b = static_cast<void* const*>(c.vec[0]);
  void* const* e = static_cast<void* const*>(c.vec[1]);
  const int64_t n = b && e > b ? e - b : 0;
  int64_t i = c.at + 1;
  if (i < n && b[i] == self) {
    const bool next = c.at >= 0;
    c.at = i;
    return next;
  }
  for (++i; i < n; ++i)
    if (b[i] == self) {
      c.at = i;
      return false;
    }
  return false;  // not in the list (called from elsewhere): the cursor stays
}

// ---------------------------------------------------------------------------
// State and counters
// ---------------------------------------------------------------------------

enum Item : uint8_t { kItTaken, kItClass, kItPass, kItCount };
const char* const kItName[kItCount] = {"taken", "other material", "model pass"};
enum Watch { kWHud, kWDisplay, kWCount };
constexpr int kLatePasses = 3;
constexpr int kKinds[kLatePasses] = {fwdreccount::kTransparent, fwdreccount::kTransparentCockpit,
                                     fwdreccount::kTransparentDecal};
constexpr uint32_t kIsland = 30;       // items a recorded segment must have to pay for its command list
constexpr uint32_t kSample = 32;       // one eligible repeat in 32 stays stock and is timed, another is timed short
constexpr uint64_t kVerifyFirst = 64;  // short Applies compared at the start of a session, whatever the period

struct Counters {  // render thread writes, the worker reads differences
  uint64_t passes[kLatePasses], passCyc[kLatePasses], items[kItCount], breaks;
  uint64_t segs, segItems;
  uint64_t applies, no[kNoCount], eligible, lean;
  RunCount run;
  uint64_t nStock, cycStock, nLean, cycLean, nObs, cycObs, nItem, cycItem, plans, cycPlan;
  uint64_t verified, verifySkipped, mismatches;
  uint64_t wPasses[kWCount], wApplies[kWCount], wSame[kWCount], wCyc[kWCount];
};
Counters g_c{}, g_last{};

struct State {
  Cursor cur;
  Plan* last = nullptr;  // the plan of the chain's last Apply (null: broken)
  void* ctx = nullptr;
  uint8_t* r = nullptr;
  uint64_t touch = 0;
  uint32_t gen = 0, stretch = 0;
  bool inItem = false;
};
State g_s;                          // render thread
Plan g_plan[kPlans];
thread_local State* t_open = nullptr;  // set on the render thread while one of our passes runs
thread_local int t_watch = -1;         // HUD / display pass running
thread_local const void* t_watchPass = nullptr;
thread_local uint64_t t_watchT0 = 0;
thread_local const uint8_t* t_watchLast = nullptr;
thread_local uint64_t t_watchRs = 0;

std::atomic<int> g_mode{0};             // 0 off, 1 on, 2 count only
std::atomic<uint32_t> g_verifyEvery{1024};
std::atomic<bool> g_disabled{false};    // off for the session (a difference or a fault)
std::atomic<uint32_t> g_epoch{0};       // counts installs: a pass open across one is not trusted
uint32_t g_openEpoch = 0;
std::atomic<int> g_inside{0};
std::atomic<int> g_state{0};            // 0 not resolved, 1 ready, -1 refused by this build
bool g_hooked = false;                  // worker
fs::ApplyFn g_origApply = nullptr;
fwdreccount::ExecFn g_origExec = nullptr;
fs::RendererFn g_renderer = nullptr;
const uint8_t* g_srvSite = nullptr;
void** g_slotApply = nullptr;
void** g_slotExec = nullptr;
resolve::Grant g_grantApply, g_grantExec;
const void* g_modelVt = nullptr;
const void* g_glassVt = nullptr;
std::mutex g_sampleMutex;
std::string g_sampleLine;

fs::ExpList g_exp;  // render thread (verify)
fs::DevState g_devBefore, g_devWant, g_devGot;

void Off(const char* why) {
  g_disabled = true;
  std::lock_guard<std::mutex> lock(g_sampleMutex);
  if (g_sampleLine.empty()) g_sampleLine = why;
}

inline void EndStretch(State& s) {
  if (s.stretch >= kIsland) g_c.segs++, g_c.segItems += s.stretch;
  s.stretch = 0;
}

Plan* PlanFor(uint8_t* pass, uint32_t rs, uint32_t gen) {
  const uint64_t h = (reinterpret_cast<uintptr_t>(pass) >> 4) * 0x9E3779B97F4A7C15ull + rs;
  Plan& p = g_plan[(h >> 32) % kPlans];
  if (p.pass == pass && p.rs == rs && p.gen == gen) return &p;
  const uint64_t t0 = __rdtsc();
  p.gen = gen;
  Build(pass, rs, p);
  g_c.plans++;
  g_c.cycPlan += __rdtsc() - t0;
  return &p;
}

// After stock's Apply inside one of our items: the chain's new last one.
void Remember(State& s, uint8_t* pass, uint32_t rs, void* ctx, uint8_t* r) {
  __try {
    Plan* p = PlanFor(pass, rs, s.gen);
    if (p->ok) Snap(*p);
    s.last = p;
    s.ctx = ctx;
    s.r = r;
    s.touch = d3ds::g_omTouch.load(std::memory_order_relaxed);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    s.last = nullptr;
    Off("late runs: a fault reading an FX pass; off for the session");
  }
}

No Decide(const State& s, const uint8_t* pass, uint32_t rs, const void* ctx, const uint8_t* r) {
  __try {
    if (!s.last || s.last->pass != pass || s.last->rs != rs) return kNoFirst;
    if (g_openEpoch != g_epoch.load(std::memory_order_relaxed)) return kNoFirst;  // hooks out and in again meanwhile
    if (ctx != s.ctx || r != s.r || !r || At<void*>(r, fs::kRCtx) != ctx) return kNoContext;
    if (d3ds::g_omTouch.load(std::memory_order_relaxed) != s.touch) return kNoTouch;
    if (!s.last->ok) return kNoShape;
    return May(*s.last, r);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kNoFault;
  }
}

bool RunSeh(Plan& p, void* ctx, uint8_t* r) {
  __try {
    const auto srv = reinterpret_cast<fs::SrvFn>(fs::Via5(g_srvSite));
    if (!srv) return false;
    Run(p, ctx, r, srv, g_c.run);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    Off("late runs: a fault in the short Apply; off for the session");
    return false;
  }
}

bool PredictSeh(uint8_t* pass, uint32_t rs, uint8_t* r, fs::Plan& fp, uint8_t& mask, uint32_t* nSrv, bool& om) {
  __try {
    fs::Check(pass, rs, r, fp);
    if (fp.why != fs::kOk) return false;
    om = At<void*>(pass, fs::kPBlendBlk) || At<void*>(pass, fs::kPDepthBlk);
    for (int k = 0; k < fs::kStages; ++k) {
      const uint8_t* blk = At<uint8_t*>(pass, fs::kStageOff[k]);
      if (!blk) continue;
      mask |= static_cast<uint8_t>(1u << k);
      if ((fp.srvFast >> k) & 1) nSrv[k] = At<uint32_t>(At<uint8_t*>(blk, fs::kBSrv), fs::kDCount);
    }
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// The short Apply, then everything stock would have left compared with what is there. False: it did not run, or a
// difference (stock must run now).
__declspec(noinline) bool RunVerified(Plan& p, uint8_t* pass, uint32_t rs, void* ctx, uint8_t* r) {
  auto* c = static_cast<ID3D11DeviceContext*>(ctx);
  fs::Plan fp;
  uint8_t mask = 0;
  uint32_t nSrv[fs::kStages] = {};
  bool om = false;
  if (!PredictSeh(pass, rs, r, fp, mask, nSrv, om)) {
    g_c.verifySkipped++;
    return false;
  }
  fs::ReadDev(c, mask, nSrv, om, g_devBefore);
  g_exp.n = 0;
  g_exp.overflow = false;
  fs::PredictMem(pass, rs, r, fp, g_exp);
  fs::PredictDev(pass, rs, fp, g_devBefore, g_devWant);
  // A stage with several view ranges: DCS binds the front ones again each time, so its views must be the variables'.
  for (int k = 0; k < fs::kStages; ++k) {
    const uint8_t* blk = At<uint8_t*>(pass, fs::kStageOff[k]);
    const uint32_t n = blk ? At<uint32_t>(blk, fs::kBSrvN) : 0;
    if (n < 2) continue;
    uint32_t& c2 = g_devWant.nSrv[k];
    c2 = 0;
    for (uint32_t s = 0; s < n; ++s) {
      const uint8_t* dep = At<uint8_t*>(blk, fs::kBSrv) + s * fs::kDepSize;
      for (uint32_t i = 0; i < At<uint32_t>(dep, fs::kDCount) && c2 < fs::kMaxSlots; ++i)
        g_devWant.srv[k][c2++] = *At<void***>(dep, fs::kDFx)[i];
    }
  }
  if (g_exp.overflow) {
    g_c.verifySkipped++;
    return false;
  }
  if (!RunSeh(p, ctx, r)) return false;
  for (int k = 0; k < fs::kStages; ++k) nSrv[k] = g_devWant.nSrv[k];
  fs::ReadDev(c, mask, nSrv, om, g_devGot);
  g_c.verified++;
  char why[200];
  const int bad = fs::CheckMem(g_exp);
  if (bad < 0 && fs::CompareDev(g_devWant, g_devGot, why, sizeof(why))) return true;
  if (bad >= 0)
    snprintf(why, sizeof(why), "memory %+lld from the FX pass (%d bytes)",
             static_cast<long long>(static_cast<uint8_t*>(g_exp.e[bad].at) - pass), g_exp.e[bad].size);
  g_c.mismatches++;
  char line[320];
  snprintf(line, sizeof(line), "late runs: the short Apply differs from DCS's (named lean: what DCS leaves, stock: what we left): %s; off for the session",
           why);
  Off(line);
  return false;
}

uint64_t __fastcall ApplyHook(uint8_t* pass, uint64_t flags, void* ctx, uint64_t rsIndex) {
  State* s = t_open;
  if (!s) {
    if (const int w = t_watch; w >= 0) {
      g_c.wApplies[w]++;
      if (t_watchLast == pass && t_watchRs == rsIndex) g_c.wSame[w]++;
      t_watchLast = pass, t_watchRs = rsIndex;
    }
    return g_origApply(pass, flags, ctx, rsIndex);
  }
  if (!s->inItem) {
    s->last = nullptr;
    return g_origApply(pass, flags, ctx, rsIndex);
  }
  Counters& c = g_c;
  c.applies++;
  const uint32_t rs = static_cast<uint32_t>(rsIndex);
  uint8_t* r = g_renderer();
  // The sample is chosen before the decision, so its clock covers the decision too.
  const uint64_t turn = c.eligible % kSample;
  const bool timed = turn == kSample / 2;
  const uint64_t t0 = timed ? __rdtsc() : 0;
  const No no = Decide(*s, pass, rs, ctx, r);
  c.no[no]++;
  if (no == kNoOk) {
    c.eligible++;
    const bool act = g_mode.load(std::memory_order_relaxed) == 1 && !g_disabled.load(std::memory_order_relaxed);
    if (act && turn != 0) {
      const uint32_t every = g_verifyEvery.load(std::memory_order_relaxed);
      const bool check = every && (c.eligible % every == 2 % every || c.verified + c.verifySkipped < kVerifyFirst);
      const bool done = check ? RunVerified(*s->last, pass, rs, ctx, r) : RunSeh(*s->last, ctx, r);
      if (done) {
        c.lean++;
        if (timed && !check) c.nLean++, c.cycLean += __rdtsc() - t0;
        return 0;  // as 0x65850
      }
    } else if (turn == 0) {
      const uint64_t a = __rdtsc();
      const uint64_t ret = g_origApply(pass, flags, ctx, rsIndex);
      c.nStock++, c.cycStock += __rdtsc() - a;
      Remember(*s, pass, rs, ctx, r);
      return ret;
    }
  }
  const uint64_t ret = g_origApply(pass, flags, ctx, rsIndex);
  if (r && At<void*>(r, fs::kRCtx) == ctx)
    Remember(*s, pass, rs, ctx, r);
  else
    s->last = nullptr;
  return ret;
}

// Which of our two materials the item draws with, and in which model pass.
Item ClassOf(void* self) {
  __try {
    const uint8_t* item = At<uint8_t*>(self, 0x10);
    const uint8_t* mat = item ? At<uint8_t*>(item, 0x10) : nullptr;
    const void* vt = mat ? At<void*>(mat, 0) : nullptr;
    if (!vt || (vt != g_modelVt && vt != g_glassVt)) return kItClass;
    const uint32_t pass = At<uint32_t>(self, 0x60);
    return pass == 0 || pass == 3 || pass > 14 ? kItTaken : kItPass;  // 1 / 2: the observer's; 4..14: other routes
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return kItClass;
  }
}
bool StepSeh(Cursor& c, void* self) {
  __try {
    return Step(c, self);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    c.vec = nullptr;
    return false;
  }
}

// gb_count.h's hook, first of all, while one of our passes is open. True: the item is drawn (*ret).
bool ItemEarly(void* self, void* ctx, uint64_t* ret) {
  State* s = t_open;
  if (!s || s->inItem || g_openEpoch != g_epoch.load(std::memory_order_relaxed)) return false;
  Counters& c = g_c;
  const uint64_t n = c.items[kItTaken] % 64;
  const uint64_t t0 = n == 32 ? __rdtsc() : 0;
  const bool next = StepSeh(s->cur, self);
  const Item it = ClassOf(self);
  c.items[it]++;
  if (!next || it != kItTaken) {
    if (s->last) c.breaks++;
    s->last = nullptr;
    EndStretch(*s);
  }
  if (it != kItTaken) return false;
  s->stretch++;
  if (n == 32) c.nItem++, c.cycItem += __rdtsc() - t0;
  if (n == 0) {  // what the observer costs an item (it has nothing to do for these model passes)
    if (const auto ob = gbcount::g_observer.load(std::memory_order_relaxed)) {
      const uint64_t a = __rdtsc();
      ob(self, ctx);
      c.nObs++, c.cycObs += __rdtsc() - a;
    }
  }
  s->inItem = true;
  *ret = gbcount::g_orig(self, ctx);
  s->inItem = false;
  return true;
}

int LateIndex(int kind) {
  for (int i = 0; i < kLatePasses; ++i)
    if (kKinds[i] == kind) return i;
  return -1;
}
// Another user of the item hook is counting: its numbers need every item.
bool Shared() {
  return fwdreccount::g_chained.load(std::memory_order_relaxed) || fwdsplit::g_on.load(std::memory_order_relaxed) ||
         gbcount::g_on.load(std::memory_order_relaxed) || shadowinst::g_texCountOn.load(std::memory_order_relaxed) ||
         shadowinst::g_selCounting.load(std::memory_order_relaxed);
}

void __fastcall ExecHook(void* pass, void* ctx) {
  if (!g_mode.load(std::memory_order_relaxed) || t_open ||
      GetCurrentThreadId() != ptiming::g_topTid.load(std::memory_order_relaxed)) {
    g_origExec(pass, ctx);
    return;
  }
  char name[40];
  fwdreccount::PassNameRaw(pass, name);
  const int k = LateIndex(fwdreccount::KindOfName(name));
  if (k < 0 || Shared()) {
    g_origExec(pass, ctx);
    return;
  }
  g_inside.fetch_add(1);
  State& s = g_s;
  const uint32_t gen = s.gen + 1 ? s.gen + 1 : 1;
  s = State{};
  s.gen = gen;
  s.cur.vec = fwdreccount::ItemVector(pass, ctx);
  g_openEpoch = g_epoch.load();
  t_open = &s;
  gbcount::g_early.store(&ItemEarly, std::memory_order_relaxed);
  const uint64_t a = __rdtsc();
  __try {
    g_origExec(pass, ctx);
  } __finally {
    gbcount::g_early.store(nullptr, std::memory_order_relaxed);
    t_open = nullptr;
    s.last = nullptr;
    g_inside.fetch_sub(1);
  }
  g_c.passes[k]++;
  g_c.passCyc[k] += __rdtsc() - a;
  EndStretch(s);
}

inline int WatchOf(const char* name) {
  return strstr(name, "OverlayHDRPass") ? kWHud : strstr(name, "AuxColorPass") ? kWDisplay : -1;
}
// pass_timing.h, every pass: the HUD's and the displays' cost (measured, never changed).
void OnBoundary(void* pass, bool begin, int) {
  if (begin) {
    if (t_watch >= 0) return;  // nested
    char name[40];
    fwdreccount::PassNameRaw(pass, name);
    const int w = WatchOf(name);
    if (w < 0 || GetCurrentThreadId() != ptiming::g_topTid.load(std::memory_order_relaxed)) return;
    t_watch = w, t_watchPass = pass, t_watchLast = nullptr;
    t_watchT0 = __rdtsc();
  } else if (t_watch >= 0 && pass == t_watchPass) {
    g_c.wCyc[t_watch] += __rdtsc() - t_watchT0;
    g_c.wPasses[t_watch]++;
    t_watch = -1, t_watchPass = nullptr;
  }
}

// ---------------------------------------------------------------------------
// Worker: install, log
// ---------------------------------------------------------------------------

// 1 ready, 0 not loaded yet, -1 this build is refused (logged once).
int Resolve() {
  if (const int st = g_state.load()) return st;
  auto* dx = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"dx11backend.dll"));
  auto* ng = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"NGModel.dll"));
  auto* gc = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"GraphicsCore.dll"));
  if (!dx || !ng || !gc) return 0;
  auto refuse = [](const char* why) {
    Log("late runs: %s; off", why);
    g_state = -1;
    return -1;
  };
  std::string why;
  if (!ngb::Ready(ng, resolve::gen::kLeverLateRuns, &why)) return refuse(why.c_str());
  fs::Resolved r;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    if (const char* w = fs::ResolveIn(resolve::payload::Get(), dx, &r)) why = w;
  }
  if (!why.empty()) return refuse(why.c_str());
  if (const char* w = fwdreccount::VerifyBuild(gc, &g_grantExec)) return refuse(w);
  if (!gbcount::Install()) return refuse("the SceneRenderable hook is not available");
  g_grantApply = r.slot;
  resolve::ledger::Register(g_grantApply);
  resolve::ledger::Register(g_grantExec);
  g_slotApply = reinterpret_cast<void**>(g_grantApply.data());
  g_slotExec = reinterpret_cast<void**>(g_grantExec.data());
  g_origApply = reinterpret_cast<fs::ApplyFn>(dx + r.apply);
  g_origExec = reinterpret_cast<fwdreccount::ExecFn>(SlotOriginal(g_slotExec));
  g_renderer = reinterpret_cast<fs::RendererFn>(dx + r.getter);
  g_srvSite = dx + r.sites[3];
  g_modelVt = ng + ngb::At(ng, 0x592f0);
  g_glassVt = ng + ngb::At(ng, 0x590d8);
  g_state = 1;
  return 1;
}

void Unhook() {
  if (!g_hooked) return;
  g_hooked = false;
  ptiming::BoundaryFn me = &OnBoundary;
  ptiming::g_lateBoundary.compare_exchange_strong(me, nullptr);
  UnhookSlot(g_slotExec, reinterpret_cast<void*>(g_origExec));
  UnhookSlot(g_slotApply, reinterpret_cast<void*>(g_origApply));
  g_epoch.fetch_add(1);  // a pass open now takes no further item
}

bool HookBoth() {
  if (*g_slotApply != reinterpret_cast<void*>(g_origApply) || *g_slotExec != reinterpret_cast<void*>(g_origExec))
    return false;  // another user's (asked again at the next tick)
  g_epoch.fetch_add(1);
  if (!resolve::ledger::HookSlot(g_grantApply, reinterpret_cast<void*>(&ApplyHook), nullptr)) return false;
  if (!resolve::ledger::HookSlot(g_grantExec, reinterpret_cast<void*>(&ExecHook), nullptr)) {
    UnhookSlot(g_slotApply, reinterpret_cast<void*>(g_origApply));
    return false;
  }
  ptiming::g_lateBoundary.store(&OnBoundary);
  g_hooked = true;
  return true;
}

struct Keys {
  int mode = 0;            // [D3D] LateDrawRuns
  int verifyEvery = 1024;  // LateDrawRunsVerify
  int logSec = 10;         // LateDrawRunsLogSec
  const char* refuse = nullptr;
};

std::string FormatLine(const Counters& d, double secs, double f, double tscHz, int mode, bool off) {
  const double us = 1e6 / tscHz;
  auto ns = [&](uint64_t cyc, uint64_t n) { return n ? cyc * us * 1000.0 / static_cast<double>(n) : 0.0; };
  uint64_t seen = 0;
  for (uint64_t v : d.items) seen += v;
  const double stock = ns(d.cycStock, d.nStock), lean = ns(d.cycLean, d.nLean), obs = ns(d.cycObs, d.nObs),
               item = ns(d.cycItem, d.nItem);
  // Saved = the short Applies' difference to stock plus the observer's calls, less our own work per item and the plans.
  const double saved = ((d.nStock && d.nLean ? (stock - lean) * d.lean : 0.0) + (obs - item) * d.items[kItTaken]) / 1000.0 / f -
                       d.cycPlan * us / f;
  char b[1800];
  int n = snprintf(b, sizeof(b),
                   "late runs: mode %d%s, %.1f s, %.0f frames; items/frame %.0f, taken %.0f, refused: %s %.0f, %s %.0f; "
                   "chain breaks %.0f; Applies %.0f, repeats short %.0f of %.0f; stock because of:",
                   mode, off ? " (OFF FOR THE SESSION)" : "", secs, f, seen / f, d.items[kItTaken] / f, kItName[kItClass],
                   d.items[kItClass] / f, kItName[kItPass], d.items[kItPass] / f, d.breaks / f, d.applies / f, d.lean / f,
                   d.eligible / f);
  for (int i = 1; i < kNoCount; ++i)
    if (d.no[i]) n += snprintf(b + n, sizeof(b) - n, " %s %.0f", kNoName[i], d.no[i] / f);
  n += snprintf(b + n, sizeof(b) - n,
                "; Apply %.0f ns stock, %.0f short; observer %.0f ns, our item work %.0f ns, plans %.1f us; SAVED %.0f us/frame; "
                "in short Applies: CB binds kept %.0f / made %.0f, views kept %.0f / made %.0f; ",
                stock, lean, obs, item, d.cycPlan * us / f, saved, d.run.cbKept / f, d.run.cbBound / f, d.run.srvKept / f,
                d.run.srvBound / f);
  n += snprintf(b + n, sizeof(b) - n,
                "a worker could record %.0f items in %.1f stretches of %u+; pass ms: transparent %.3f, cockpit %.3f, decal %.3f; "
                "HUD %.0f Applies (%.0f repeats) %.3f ms, displays %.0f (%.0f) %.3f ms; checked %llu, not checkable %llu, "
                "differences %llu",
                d.segItems / f, d.segs / f, kIsland, d.passCyc[0] * us / 1000 / f, d.passCyc[1] * us / 1000 / f,
                d.passCyc[2] * us / 1000 / f, d.wApplies[kWHud] / f, d.wSame[kWHud] / f, d.wCyc[kWHud] * us / 1000 / f,
                d.wApplies[kWDisplay] / f, d.wSame[kWDisplay] / f, d.wCyc[kWDisplay] * us / 1000 / f,
                static_cast<unsigned long long>(d.verified), static_cast<unsigned long long>(d.verifySkipped),
                static_cast<unsigned long long>(d.mismatches));
  return b;
}

ULONGLONG g_lastMs = 0;
uint64_t g_lastFrames = 0;
const char* g_refused = nullptr;

void Tick(const Keys& k, ULONGLONG now, uint64_t frames, double tscHz) {
  g_verifyEvery = static_cast<uint32_t>(k.verifyEvery);
  const int want = k.refuse ? 0 : k.mode;
  if (k.mode && k.refuse && g_refused != k.refuse) Log("late runs: off while %s", k.refuse);
  g_refused = k.mode ? k.refuse : nullptr;
  if (!want) {
    if (g_mode.exchange(0)) Log("late runs: off");
    Unhook();
    return;
  }
  if (g_state.load() < 0 || Resolve() <= 0) return;
  if (!g_hooked) {
    if (!HookBoth()) return;
    g_last = g_c;
    g_lastMs = now;
    g_lastFrames = frames;
  }
  if (g_mode.exchange(want) != want) Log("late runs: on, mode %d (%s)", want, want == 1 ? "repeated state left out" : "count only");
  {
    std::lock_guard<std::mutex> lock(g_sampleMutex);
    if (!g_sampleLine.empty() && g_sampleLine != "-") Log("%s", g_sampleLine.c_str()), g_sampleLine = "-";
  }
  if (now - g_lastMs < static_cast<ULONGLONG>(k.logSec) * 1000 || tscHz <= 0) return;
  const Counters c = g_c;
  Counters d;
  for (size_t i = 0; i < sizeof(Counters) / 8; ++i)
    reinterpret_cast<uint64_t*>(&d)[i] = reinterpret_cast<const uint64_t*>(&c)[i] - reinterpret_cast<const uint64_t*>(&g_last)[i];
  const double secs = (now - g_lastMs) / 1000.0, f = static_cast<double>(frames - g_lastFrames);
  g_last = c;
  g_lastMs = now;
  g_lastFrames = frames;
  if (f <= 0) return;  // menu, loading or paused
  Log("%s", FormatLine(d, secs, f, tscHz, want, g_disabled.load()).c_str());
}

// Payload stop, and the engine kill switch at once (the worker's next tick takes the hooks out).
void Shutdown() {
  g_mode = 0;
  Unhook();
  for (int i = 0; i < 400 && g_inside.load(); ++i) Sleep(5);
}

}  // namespace laterun
