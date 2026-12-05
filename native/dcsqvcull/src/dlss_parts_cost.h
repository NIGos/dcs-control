// Research only (artifacts\dlss-architecture-2026-12-03\parts-cost): the GPU and render-thread CPU cost of each DLSS
// improvements part ([DLSS] EdgeRepair, EdgeRepairLightMotion, EdgeRepairParticles, EdgeRepairGlass), for a live
// in-session A/B. Measure only: nothing is skipped or changed. Keys (developer ini, live):
//   [DLSS] PartsCost       0 off (default: nothing timed, nothing counted); bit 0 the passes we run around DLSS (GPU
//                          timestamps of the injection and of the repair's age / copy / tone+blend, a 64-slot ring
//                          instead of the release's 16, and the render-thread CPU of the evaluate hook's Before and
//                          After); bit 1 each mask replay draw of DCS's transparent passes (GPU timestamps around the
//                          replayed draw, by kind: emitter, alpha effect, alpha-effect depth, glass) and the replays'
//                          and classification's render-thread CPU; bit 2 the transparent passes' whole GPU span
//                          (TransparentDecalPass, TransparentPass, TransparentCockpitPass, per view, with or without
//                          replays: the pass-level A/B).
//   [DLSS] PartsCostLogSec seconds per "dlss parts cost:" line (2..3600, default 10)
//   [DLSS] PartsCostBlock  the A/B runner's block tag (a change closes the window: a line never mixes two blocks)
// In the shipped build (DCSQV_DEV_RESEARCH 0) every function here is empty and a key set on is logged once as "not in
// this build" (dlss_repair_tick.h). Timestamps are only End()ed inside DCS's passes, never read back there: GetData
// would make d3d11 rewrite its draw entries and drop the masks' draw hook (vbspread run 1); the read-back runs in the
// DLSS evaluate hook (outside the passes, as the release's [DLSS] Instrument already does).
// Included by dlss_views.h after dlss_masks.h (so fixation_depth.h and dlss_repair_tick.h see it).
#pragma once
#include <atomic>
#include <cstdint>

namespace dpc {

// The keys (worker writes, every thread reads).
inline std::atomic<int> g_mode{0};
inline std::atomic<int> g_logSec{10};
inline std::atomic<int> g_block{0};
enum : int { kBitPasses = 1, kBitReplays = 2, kBitSpans = 4 };
inline bool On(int bit) {
#if DCSQV_DEV_RESEARCH
  return (g_mode.load(std::memory_order_relaxed) & bit) != 0;
#else
  (void)bit;
  return false;
#endif
}

// Replay kinds as dlss_masks.h ReplayKind (1 emitter, 2 / 3 alpha effect premultiplied / plain, 4 glass) plus 5: the
// alpha effect's depth replay. Reported: emitter, vapour (2 + 3), vapour depth, glass.
enum : int { kRkEm = 0, kRkFx = 1, kRkFxDepth = 2, kRkGlass = 3, kRkN = 4 };
inline int KindIndex(int replayKind, bool depth) {
  if (depth) return kRkFxDepth;
  return replayKind == 1 ? kRkEm : replayKind == 4 ? kRkGlass : kRkFx;
}
inline const char* const kRkNames[kRkN] = {"emitter", "vapour", "vapourdepth", "glass"};
// Transparent pass kinds (dlss_masks.h kRpDecal / kRpTransparent / kRpCockpit).
inline const char* const kSpanNames[3] = {"decal", "transparent", "cockpit"};

// Window accumulators: the render thread adds, the worker exchanges them to 0 at each line. GPU in nanoseconds.
struct Acc {
  // the passes around DLSS (drep segments: 0 injection, 1 age, 2 output copy, 3 tone + blend): every run, the timed
  // runs and their summed GPU ns
  std::atomic<uint64_t> segRuns[4] = {}, segTimed[4] = {}, segNs[4] = {};
  std::atomic<uint64_t> beforeTicks{0}, beforeN{0}, afterTicks{0}, afterN{0};  // render-thread CPU (QPC ticks)
  std::atomic<uint64_t> evals{0};                                              // DLSS evaluations seen by the hook
  std::atomic<uint64_t> slotEvals[8] = {};                                     // per feature handle (frames = the max)
  // the mask replays by kind: every replayed draw, the timed ones and their GPU ns, their CPU (QPC ticks)
  std::atomic<uint64_t> rpRuns[kRkN] = {}, rpTimed[kRkN] = {}, rpNs[kRkN] = {}, rpTicks[kRkN] = {};
  std::atomic<uint64_t> classifyN{0}, classifyTicks{0};  // MaskDraw (blend state read, shape) CPU
  // the transparent passes' GPU span by kind (summed over views), their count and the timed ones
  std::atomic<uint64_t> spanRuns[3] = {}, spanTimed[3] = {}, spanNs[3] = {};
  std::atomic<uint64_t> fdFrames{0};  // fixation depth frames seen at a transparent pass (a second frame count)
  std::atomic<uint64_t> dropped{0}, disjoint{0}, capped{0};  // ring slot still in flight / disjoint / over the cap
};
inline Acc g_acc;

inline int64_t Qpc() {
  LARGE_INTEGER q;
  QueryPerformanceCounter(&q);
  return q.QuadPart;
}
// CPU timers: 0 when the bit is off (nothing added then).
inline int64_t CpuStart(int bit) { return On(bit) ? Qpc() : 0; }

// The evaluate hook's frame count: evaluations per feature handle (render thread only; 8 handles, LRU-free: a new
// handle takes a free entry, a full table counts into the last one).
inline const void* g_handles[8] = {};
inline void NoteEval(const void* h) {
  if (!On(kBitPasses)) return;
  g_acc.evals.fetch_add(1, std::memory_order_relaxed);
  int i = 0;
  for (; i < 7; ++i) {
    if (g_handles[i] == h) break;
    if (!g_handles[i]) {
      g_handles[i] = h;
      break;
    }
  }
  g_acc.slotEvals[i].fetch_add(1, std::memory_order_relaxed);
}
inline void HookCpu(bool after, int64_t t0) {
  if (!t0) return;
  const uint64_t d = static_cast<uint64_t>(Qpc() - t0);
  (after ? g_acc.afterTicks : g_acc.beforeTicks).fetch_add(d, std::memory_order_relaxed);
  (after ? g_acc.afterN : g_acc.beforeN).fetch_add(1, std::memory_order_relaxed);
}
// A pass segment ran (timed or not): drep's Mark call sites.
inline void SegRan(int seg) {
  if (seg >= 0 && seg < 4 && On(kBitPasses)) g_acc.segRuns[seg].fetch_add(1, std::memory_order_relaxed);
}
inline void SegTimed(int seg, uint64_t ns) {
  if (seg < 0 || seg >= 4) return;
  g_acc.segTimed[seg].fetch_add(1, std::memory_order_relaxed);
  g_acc.segNs[seg].fetch_add(ns, std::memory_order_relaxed);
}
inline void ClassifyCpu(int64_t t0) {
  if (!t0) return;
  g_acc.classifyN.fetch_add(1, std::memory_order_relaxed);
  g_acc.classifyTicks.fetch_add(static_cast<uint64_t>(Qpc() - t0), std::memory_order_relaxed);
}
inline void ReplayCpu(int k, int64_t t0) {
  if (!t0 || k < 0 || k >= kRkN) return;
  g_acc.rpTicks[k].fetch_add(static_cast<uint64_t>(Qpc() - t0), std::memory_order_relaxed);
}

#if DCSQV_DEV_RESEARCH
// GPU timestamps of DCS's transparent passes and of the replays inside them: one group per pass occurrence (one view's
// TransparentDecalPass / TransparentPass / TransparentCockpitPass), a disjoint query around it, a timestamp at its start
// and end (bit 2) and a pair around each replayed draw (bit 1, at most kPairs per group: more are counted, not timed).
// 64 groups in a ring (about 5 frames of 12 passes); a group still in flight when its turn comes is dropped (counted).
// Render thread only (pass boundaries and draws of DCS's immediate context, the evaluate hook's read-back); a lock
// anyway (uncontended), should DCS ever evaluate DLSS from another thread.
constexpr int kGroups = 64, kPairs = 48;
struct Group {
  ID3D11Query* dj = nullptr;
  ID3D11Query* ts[2 + 2 * kPairs] = {};  // [0] start, [1] end, then begin / end of each pair
  int pairKind[kPairs] = {};
  int nPairs = 0;
  int span = -1;     // the pass kind (kSpanNames), -1: no span
  bool open = false, pending = false, made = false;
};
inline Group g_g[kGroups];
inline int g_gNext = 0;
inline int g_gOpen = -1;  // the group of the pass running now
inline SRWLOCK g_lock = SRWLOCK_INIT;
inline uint64_t g_lastFdFrame = ~0ull;
inline bool MakeGroup(ID3D11Device* dev, Group& g) {
  if (g.made) return true;
  D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
  D3D11_QUERY_DESC qt{D3D11_QUERY_TIMESTAMP, 0};
  bool ok = SUCCEEDED(dev->CreateQuery(&qd, &g.dj));
  for (auto*& q : g.ts) ok = ok && SUCCEEDED(dev->CreateQuery(&qt, &q));
  if (!ok) {
    if (g.dj) g.dj->Release(), g.dj = nullptr;
    for (auto*& q : g.ts)
      if (q) q->Release(), q = nullptr;
    return false;
  }
  g.made = true;
  return true;
}
// A transparent pass begins (fixation_depth.h MaskBoundary): spanKind 0..2, frame: fixation depth's frame number.
inline void PassBegin(ID3D11Device* dev, ID3D11DeviceContext* c, int spanKind, uint64_t frame) {
  if (!On(kBitReplays | kBitSpans) || !dev || !c) return;
  AcquireSRWLockExclusive(&g_lock);
  if (frame != g_lastFdFrame) g_lastFdFrame = frame, g_acc.fdFrames.fetch_add(1, std::memory_order_relaxed);
  if (g_gOpen >= 0) {  // a pass that never ended (should not happen): closed here
    Group& o = g_g[g_gOpen];
    c->End(o.ts[1]);
    c->End(o.dj);
    o.open = false, o.pending = true;
    g_gOpen = -1;
  }
  g_acc.spanRuns[spanKind].fetch_add(1, std::memory_order_relaxed);
  Group& g = g_g[g_gNext];
  if (g.pending || !MakeGroup(dev, g)) {
    g_acc.dropped.fetch_add(1, std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_lock);
    return;
  }
  g_gOpen = g_gNext;
  g_gNext = (g_gNext + 1) % kGroups;
  g.nPairs = 0, g.span = On(kBitSpans) ? spanKind : -1, g.open = true;
  c->Begin(g.dj);
  c->End(g.ts[0]);
  ReleaseSRWLockExclusive(&g_lock);
}
inline void PassEnd(ID3D11DeviceContext* c) {
  if (!c) return;
  AcquireSRWLockExclusive(&g_lock);
  if (g_gOpen >= 0) {
    Group& g = g_g[g_gOpen];
    c->End(g.ts[1]);
    c->End(g.dj);
    g.open = false, g.pending = true;
    g_gOpen = -1;
  }
  ReleaseSRWLockExclusive(&g_lock);
}
// Around one replayed draw (after DCS's state was swapped for ours, before it is put back): Begin returns the pair's
// index in the open group, -1 when not timed (bit 1 off, no group, the group full). Every replay is counted by kind.
inline int ReplayBegin(ID3D11DeviceContext* c, int k) {
  if (!On(kBitReplays) || k < 0 || k >= kRkN) return -1;
  g_acc.rpRuns[k].fetch_add(1, std::memory_order_relaxed);
  AcquireSRWLockExclusive(&g_lock);
  int i = -1;
  if (g_gOpen >= 0) {
    Group& g = g_g[g_gOpen];
    if (g.nPairs < kPairs) {
      i = g.nPairs++;
      g.pairKind[i] = k;
      c->End(g.ts[2 + 2 * i]);
    } else {
      g_acc.capped.fetch_add(1, std::memory_order_relaxed);
    }
  }
  ReleaseSRWLockExclusive(&g_lock);
  return i;
}
inline void ReplayEnd(ID3D11DeviceContext* c, int i) {
  if (i < 0) return;
  AcquireSRWLockExclusive(&g_lock);
  if (g_gOpen >= 0) c->End(g_g[g_gOpen].ts[3 + 2 * i]);
  ReleaseSRWLockExclusive(&g_lock);
}
// Read-back without waiting (the DLSS evaluate hook, outside DCS's passes).
inline void Poll(ID3D11DeviceContext* c) {
  if (!c || !On(kBitReplays | kBitSpans) || c->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return;
  AcquireSRWLockExclusive(&g_lock);
  for (Group& g : g_g) {
    if (!g.pending) continue;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    if (c->GetData(g.dj, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) continue;
    UINT64 s0 = 0, s1 = 0;
    if (c->GetData(g.ts[0], &s0, sizeof(s0), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        c->GetData(g.ts[1], &s1, sizeof(s1), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
      continue;
    UINT64 pr[2 * kPairs] = {};
    bool all = true;
    for (int i = 0; i < 2 * g.nPairs && all; ++i)
      all = c->GetData(g.ts[2 + i], &pr[i], sizeof(pr[i]), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
    if (!all) continue;
    g.pending = false;
    if (dj.Disjoint || !dj.Frequency) {
      g_acc.disjoint.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    const double nsPer = 1e9 / static_cast<double>(dj.Frequency);
    if (g.span >= 0 && s1 >= s0) {
      g_acc.spanTimed[g.span].fetch_add(1, std::memory_order_relaxed);
      g_acc.spanNs[g.span].fetch_add(static_cast<uint64_t>(static_cast<double>(s1 - s0) * nsPer), std::memory_order_relaxed);
    }
    for (int i = 0; i < g.nPairs; ++i) {
      const UINT64 a = pr[2 * i], b = pr[2 * i + 1];
      if (b < a) continue;
      const int k = g.pairKind[i];
      g_acc.rpTimed[k].fetch_add(1, std::memory_order_relaxed);
      g_acc.rpNs[k].fetch_add(static_cast<uint64_t>(static_cast<double>(b - a) * nsPer), std::memory_order_relaxed);
    }
  }
  ReleaseSRWLockExclusive(&g_lock);
}
#else
inline void PassBegin(ID3D11Device*, ID3D11DeviceContext*, int, uint64_t) {}
inline void PassEnd(ID3D11DeviceContext*) {}
inline int ReplayBegin(ID3D11DeviceContext*, int) { return -1; }
inline void ReplayEnd(ID3D11DeviceContext*, int) {}
inline void Poll(ID3D11DeviceContext*) {}
#endif

}  // namespace dpc
