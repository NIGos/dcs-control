// [RtMeasure] EmptySkip=1 (REVIEW-2 2026-12-07 §1.1, routes V1 + V2): DCS skips the instanced terrain draws of ground
// cascades c0-c2 that a region proof shows empty. Developer ini only, default 0 = nothing installed, nothing changes.
// REVIEW-3 §4 (2026-12-07): the proof is NOT solid; do not fly it, not even opt-in. It needs [Dev] EmptySkipResearch=1
// besides [RtMeasure] EmptySkip=1 (config_load.inc), so it cannot be turned on by accident. Open defects (TODO):
//   TODO 1 fake block signatures: bi.sig = 1 and a lambda returning 1 (empty_live.h ~749, here ~220); invalidation
//          rests on a data generation that only sees UpdateSubresource: Map, Copy* and UAV writes are not hooked.
//   TODO 2 stale cache stamped fresh: a t7 write raises the generation but does not reload the instance cache.
//   TODO 3 b10 / b11 not checked for freshness: proof and arm can use the same wrong camera.
//   TODO 4 the bucket map can learn a wrong but consistent pairing; verify checks the learnt bucket, not the skipped one.
//   TODO 5 verify too sparse (~1 chain per 270 frames per cascade).
//   TODO 6 "0 false empties at every margin" is the trivial case (each proof against its own chain, 161-202 draws; the
//          rule asks >= 2000); the cross-chain test has no results file.
//   TODO 7 global hook on InstanceManager2 slot 30: every other caller gets "no" too; if the R33 cascade cache reuses
//          it, a false empty lasts more than a frame.
//   TODO 8 the 0.5 m region probably arms only when stationary.
// Not exact by construction (empty_skip.h: a skipped sub leaves its FX bytes and texture requests out), so it never goes
// on by default; its first live run is a measurement (see the live checks in the round's reply).
//
// Pieces (the decision core is empty_skip.h; this file is the glue, empty_live.h calls it):
//   - EmptySkip turns the EmptyOracle machinery on (rt_measure.h TickOracle): DCS's own uploads of the chain's list and
//     constants seen on the CPU (asub_grid.h H_TpUpdate -> ObsUpload), the mirrored tables, the instance blocks, the
//     fast proof thread, the captured chains read back every EmptyOracleEvery-th frame.
//   - fast thread (empty_live.h FastRun): after a cascade chain's proof, the REGION proof (Region kRegion) from the same
//     summaries, published to the gate for that cascade.
//   - render thread, the Parse dispatch of a chain (FastOnParse): Arm with the CPU inputs of THIS chain (fresh list,
//     b10 / b11); the data generation (every observed write of t3 / t4 / t7 / t8 / sub-objects, every mirror or block
//     change the worker finds, a mission reset, a new instance buffer) must be the proof's. An aux producer dispatched in
//     the chain disarms it (OnAux; REVIEW-2 V4: aux records are outside the proof).
//   - render thread, InstanceManager2 vt[30] hasInstances(v, sub) [V edterrainGraphics41; found by content, S7c]:
//     DCS's answer AND the proof's. The bucket of (manager, args offset) is learnt from the captured chains: the drawn
//     sub's key (the last "yes" before the draw) and its args entry word 7; a key is used after kLearnMin agreeing
//     captures, never after a disagreement.
//   - verify (worker, every captured chain): a skipped bucket with records in DCS's mainBuffer, an armed chain whose
//     CPU list / constants differ from the GPU's, or an aux producer in an armed captured chain latches the skip off
//     for the session (one log line with the reason).
//
// ===================================================================================================================
// [RtMeasure] EmptySkip2=1: v2, the same skip made exact by construction and checked on every skipped draw. Default 0 =
// nothing installed. Its own key (no research gate; it never ships on before a live A/B, the pilot decides). It takes
// the place of v1 when both are set. What answers each REVIEW-3 §4 point:
//   1 signatures / invalidation: a block's signature is FNV of its t8 entry and instance words (eskip2::BlockSig),
//     stored when fetched; every buffer write entry point is watched (empty_skip_watch.h), with coverage checked.
//   2 stale cache: a write into t7 marks the blocks it touches (eskip2::BlockSeq); a fetch issued before that write is
//     stale and fetched again; a table write marks its mirror stale until a copy issued after it has been read.
//   3 b10 / b11: shadows of DCS's own writes with byte coverage in the watch's epoch (eskip2::Shadow; Map writes taken
//     at Unmap); the chain arms only when the list, b10 and b11 are whole and current.
//   4 bucket: the draw's own args record (manager -> DCS's args buffer from the sub's own draw, D3D offset = 4 x entry;
//     the record's bucket from a read-back of it), no pairing learnt from counts.
//   5 verify: every skipped record is copied right after DCS's vt[8] returns and read back frames later (no wait): an
//     instance count other than 0, or another bucket, latches the skip off at once (one log line).
//   7 only vt[8]: the hook answers "no" only for a vt[30] call made by MetaMaterial_Instancer2 vt[8] (return address in
//     its .pdata range, after a `call [reg+0xf0]`); vt[6] and every other caller get DCS's answer. Never armed while
//     the R33 cascade cache draws a slice it will keep; a latch makes the cache redraw its slices.
// Live checks still needed (the round's reply): leftover state of the stages a later pass leaves unset after a skipped
// last sub, the read-back cost, how often the watch has gaps, b10 / b11 usage, t7 write rate.
#pragma once
#include <unordered_map>
#include <new>
#include <unordered_set>
#include <intrin.h>
#include "empty_skip.h"
#include "empty_skip2.h"
#include "empty_skip_watch.h"

namespace eskiplive {

constexpr double kPi = 3.14159265358979323846;
const eregion::Region kRegion{0.5, 5.0 * kPi / 180.0, 0.01};  // empty_region_study: m0.5/r5 keeps 95-100 % of the point proof
constexpr int kLearnMin = 3;

std::atomic<bool> g_on{false};
eskip::Gate g_gate;               // render thread; Publish from the fast thread, latch requests from the worker
std::atomic<int> g_pass{-1};      // rt_measure.h pass index of the open top-level pass (vb_spread.h PassBegin)
std::atomic<uint64_t> g_dataGen{1};
inline void BumpData() { g_dataGen.fetch_add(1, std::memory_order_acq_rel); }
// rt_measure.h kPC0..kPC2 -> cascade 0..2 (c3 and every other pass: -1)
inline int Cascade(int rtmPass) { return rtmPass >= 1 && rtmPass <= 3 ? rtmPass - 1 : -1; }

// ---- the skipped buckets of one chain (render thread writes; the worker reads after the capture's read-back) -------
struct SkipList {
  SRWLOCK lock = SRWLOCK_INIT;
  int cascade = -1;
  std::vector<uint32_t> buckets;
  void Add(uint32_t b) {
    AcquireSRWLockExclusive(&lock);
    if (std::find(buckets.begin(), buckets.end(), b) == buckets.end()) buckets.push_back(b);
    ReleaseSRWLockExclusive(&lock);
  }
  std::vector<uint32_t> Get() {
    AcquireSRWLockShared(&lock);
    std::vector<uint32_t> v = buckets;
    ReleaseSRWLockShared(&lock);
    return v;
  }
};
using SkipP = std::shared_ptr<SkipList>;
SkipP g_chainList;          // render thread: the open chain's list (null: not armed)
int g_armedCascade = -1;    // render thread
bool g_lastValid = false;   // render thread: the last "yes" (v1; the draw that follows is its sub's)
// A top-level pass begins (vb_spread.h PassBegin, render thread): its index, and no chain armed. A chain is armed by
// the Parse dispatch inside its own pass and answers only there; left armed, a pass of the same cascade whose Parse
// the dispatch hook does not see (the next frame's) would be answered with the previous frame's proof and camera.
inline void OnPassBegin(int rtmPass) {
  g_chainList = nullptr, g_armedCascade = -1, g_lastValid = false;
  g_pass.store(rtmPass, std::memory_order_relaxed);
}

// ---- bucket map ------------------------------------------------------------------------------------------------
struct Key {
  const void* im = nullptr;
  int32_t aoff = 0;
  bool operator==(const Key& o) const { return im == o.im && aoff == o.aoff; }
};
struct KeyHash {
  size_t operator()(const Key& k) const { return std::hash<const void*>()(k.im) ^ (static_cast<size_t>(k.aoff) * 0x9e3779b97f4a7c15ull); }
};
struct Learnt {
  uint32_t bucket = 0, d3dOff = 0;  // the args entry's bucket (word 7) and the draw's byte offset into DCS's args buffer
  int seen = 0;
  bool bad = false;
};
SRWLOCK g_mapLock = SRWLOCK_INIT;
std::unordered_map<Key, Learnt, KeyHash> g_map;
std::atomic<uint64_t> c_learnConflicts{0};
// how the draw's D3D offset relates to the manager's args offset (diagnostic for the first live run: = off, x4, x32)
std::atomic<uint64_t> c_offEq{0}, c_offX4{0}, c_offX32{0}, c_offOther{0};
// worker: one captured draw's key, its bucket and its D3D args offset. A key seen with another bucket or another D3D
// offset (a "yes" whose sub drew nothing, paired with an unrelated draw) is never used.
inline void Learn(const void* im, int32_t aoff, uint32_t bucket, uint32_t d3dOff) {
  if (!im) return;
  const int64_t a = aoff;
  (d3dOff == a ? c_offEq : d3dOff == a * 4 ? c_offX4 : d3dOff == a * 32 ? c_offX32 : c_offOther).fetch_add(1, std::memory_order_relaxed);
  AcquireSRWLockExclusive(&g_mapLock);
  Learnt& l = g_map[Key{im, aoff}];
  if (l.seen == 0) l.bucket = bucket, l.d3dOff = d3dOff;
  if (l.bucket != bucket || l.d3dOff != d3dOff) {
    if (!l.bad) c_learnConflicts.fetch_add(1, std::memory_order_relaxed);
    l.bad = true;
  }
  ++l.seen;
  if (g_map.size() > 200000) g_map.clear();  // a leak guard (DCS's managers are few: thousands of keys)
  ReleaseSRWLockExclusive(&g_mapLock);
}
inline bool BucketOf(const void* im, int32_t aoff, uint32_t& b) {
  AcquireSRWLockShared(&g_mapLock);
  auto it = g_map.find(Key{im, aoff});
  const bool ok = it != g_map.end() && !it->second.bad && it->second.seen >= kLearnMin;
  if (ok) b = it->second.bucket;
  ReleaseSRWLockShared(&g_mapLock);
  return ok;
}
inline void ForgetMap() {
  AcquireSRWLockExclusive(&g_mapLock);
  g_map.clear();
  ReleaseSRWLockExclusive(&g_mapLock);
}

// ---- the hook ----------------------------------------------------------------------------------------------------
// InstanceManager2 (edterrainGraphics41): hasInstances (slot 30) and its byte image with the two field offsets it reads
// (0xe0: the (v, sub) table, 16-byte entries, +0 bit index; 0x210: the view's type set); the args offset getter (slot
// 33) reads entry +0xc. Update-robust S7c: the vtable by its RTTI name, both slots' targets (pdata-less leaves) by their
// exact bytes (resolve/manifest_gen.h kLeverEmptySkip, gen::kLeaves), any build; slot 30 written only through the
// resolver's grant. hasInstances is a leaf (no call): it cannot reach the zone check; kWrite all the same (forbid.h).
// Any refusal: not installed (logged).
constexpr int kHasSlot = 30, kArgsOffSlot = 33;  // the manifest's ETG_im2HasInstances, ETG_im2ArgsEntry
constexpr uint32_t kTableOff = 0xe0, kEntryBytes = 16, kEntryArgsOff = 0xc;
constexpr uint32_t kArgsHandleOff = 0x370;  // slot 33 returns im + 0x370: the args buffer's handle (8 bytes; v2's key)
// hasInstances [V 2.9.x edterrainGraphics41 0xa1f30]: test edx / jns / xor al / ret / movsxd rax, edx / lea rcx,[rax+rax*2]
// / movsxd rax, r8d / add rcx, rax / mov rax, [r9+0xe0] / add rcx, rcx / movsxd rcx, [rax+rcx*8] / mov rax, [r9+0x210]
const uint8_t kHasBytes[] = {0x4c, 0x8b, 0xc9, 0x85, 0xd2, 0x79, 0x03, 0x32, 0xc0, 0xc3, 0x48, 0x63, 0xc2, 0x48, 0x8d,
                             0x0c, 0x40, 0x49, 0x63, 0xc0, 0x48, 0x03, 0xc8, 0x49, 0x8b, 0x81, 0xe0, 0x00, 0x00, 0x00,
                             0x48, 0x03, 0xc9, 0x48, 0x63, 0x0c, 0xc8, 0x49, 0x8b, 0x81, 0x10, 0x02, 0x00, 0x00};
using HasFn = bool(__fastcall*)(void*, int, int);
HasFn g_orig = nullptr;
std::atomic<bool> g_hookLive{false};
std::atomic<int> g_install{0};  // 0 not tried, 1 in, 2 refused (this build)
// The render thread: learnt at the first Arm, and taken again at every frame step (audit 2026-12-08 M4: a mission
// reload may render on a new thread; the hook answers only on this one).
std::atomic<DWORD> g_rtThread{0};
// render thread: the last "yes" (the draw that follows is its sub's)
const void* g_lastIm = nullptr;
int32_t g_lastAoff = 0;
std::atomic<uint64_t> c_asked{0}, c_skipped{0}, c_unknownKey{0};

// The (v, sub) entry's args offset, as DCS's slot 33 reads it (pure; the tests' reference).
inline int32_t ArgsOffOf(const void* im, int v, int sub) {
  const uint8_t* tab = *reinterpret_cast<const uint8_t* const*>(static_cast<const uint8_t*>(im) + kTableOff);
  const int64_t i = static_cast<int64_t>(v) * 3 + sub;
  int32_t o;
  memcpy(&o, tab + i * kEntryBytes + kEntryArgsOff, 4);
  return o;
}
// The decision after DCS's own answer (pure apart from the gate; the tests drive it on a fake manager).
inline bool Answer(bool dcs, void* im, int v, int sub) {
  if (!dcs) return false;
  if (v < 0 || sub < 0 || sub > 2) return true;
  const int32_t aoff = ArgsOffOf(im, v, sub);
  const int p = g_armedCascade;
  if (p >= 0 && p == Cascade(g_pass.load(std::memory_order_relaxed)) && g_chainList) {
    c_asked.fetch_add(1, std::memory_order_relaxed);
    uint32_t b;
    if (!BucketOf(im, aoff, b)) c_unknownKey.fetch_add(1, std::memory_order_relaxed);
    else if (g_gate.Skip(p, b)) {
      g_chainList->Add(b);
      c_skipped.fetch_add(1, std::memory_order_relaxed);
      g_lastValid = false;
      return false;
    }
  }
  g_lastIm = im, g_lastAoff = aoff, g_lastValid = true;
  return true;
}
// ===================================================================================================================
// v2 ([RtMeasure] EmptySkip2): state, the decision, the read-back
// ===================================================================================================================
std::atomic<bool> g_v2{false};
eskip2::Caller g_caller;     // render thread after setup (Tick sets it before the hook goes live)
eskip2::LocMap g_loc;        // render thread
eskip2::ArgsOf g_argsOf;     // render thread
std::atomic<int> g_v2Setup{0};  // 0 not tried, 1 ready, 2 refused (logged)
std::atomic<bool> g_v2UninstallReq{false};
ID3D11DeviceContext* g_v2Ctx = nullptr;  // render thread: DCS's immediate context (chain_fast.h's; the tests set it)
int g_itemDepth = 0;                     // render thread: inside MetaMaterial_Instancer2 vt[8] (empty_live.h ItemHook)
uint32_t g_itemSeq = 0;                  // render thread: the vt[8] call a "yes" and its draw must share
// render thread: the last vt[8] "yes" (its draw comes next, inside the same vt[8] call)
struct V2Yes {
  const void* im = nullptr;
  uint64_t handle = 0;
  int32_t aoff = 0;
  uint32_t item = 0;
  bool valid = false;
};
V2Yes g_v2Yes;
std::vector<eskip2::Want> g_itemWant;  // render thread: this vt[8] call's skipped records (copied when it returns)
std::atomic<uint64_t> c2_vf8{0}, c2_vf6{0}, c2_otherCaller{0}, c2_skipped{0}, c2_noBuf{0}, c2_noBucket{0}, c2_noRoom{0},
    c2_r33{0}, c2_judged{0}, c2_seeds{0}, c2_learnt{0}, c2_rbLost{0}, c2_copies{0}, c2_copyBytes{0}, c2_drawPairs{0},
    c2_offMismatch{0}, c2_bufConflict{0}, c2_notInItem{0}, c2_rbUnpredicated{0};
std::atomic<uint64_t> c2_locN{0}, c2_locConflicts{0}, c2_mgrN{0};  // the render thread's map sizes, for the log line
// Audit 2026-12-08 M6: the "other" callers' return addresses (render thread counts, open addressing, until the worker
// logged the top 4 once per session: then nothing more is counted). A full table drops new addresses (counted).
namespace othercallers {
constexpr int kN = 64;        // a power of two
constexpr uint64_t kLogMin = 256;  // samples before the line (or 3 log windows with any)
std::atomic<const void*> g_addr[kN];
std::atomic<uint64_t> g_count[kN];
std::atomic<uint64_t> g_samples{0}, g_dropped{0};
std::atomic<bool> g_logged{false};
int g_windows = 0;  // worker
inline void Note(const void* ret) {
  if (g_logged.load(std::memory_order_relaxed)) return;
  g_samples.fetch_add(1, std::memory_order_relaxed);
  const uint64_t h = (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(ret)) * 0x9E3779B97F4A7C15ull) >> 58;
  for (int i = 0; i < 8; ++i) {
    const int s = static_cast<int>((h + static_cast<uint64_t>(i)) & (kN - 1));
    const void* a = g_addr[s].load(std::memory_order_relaxed);
    if (!a && g_addr[s].compare_exchange_strong(a, ret, std::memory_order_relaxed)) a = ret;
    if (a == ret) {
      g_count[s].fetch_add(1, std::memory_order_relaxed);
      return;
    }
  }
  g_dropped.fetch_add(1, std::memory_order_relaxed);
}
// The top `n` addresses, "module+offset xcount" (d3ds::DescribeAddress), most frequent first.
inline std::string Top(int n) {
  std::vector<std::pair<uint64_t, const void*>> v;
  for (int i = 0; i < kN; ++i)
    if (const void* a = g_addr[i].load(std::memory_order_relaxed)) v.emplace_back(g_count[i].load(std::memory_order_relaxed), a);
  std::sort(v.begin(), v.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
  std::string s;
  for (int i = 0; i < n && i < static_cast<int>(v.size()); ++i) {
    char d[160];
    d3ds::DescribeAddress(const_cast<void*>(v[i].second), d, sizeof d);
    char e[200];
    snprintf(e, sizeof e, "%s%s x%llu", s.empty() ? "" : ", ", d, static_cast<unsigned long long>(v[i].first));
    s += e;
  }
  return s.empty() ? std::string("none") : s;
}
// Worker, at a log window (EmptySkip2 on): the line once, when there are enough samples.
inline void MaybeLog() {
  const uint64_t n = g_samples.load(std::memory_order_relaxed);
  if (g_logged.load(std::memory_order_relaxed) || !n) return;
  if (n < kLogMin && ++g_windows < 3) return;
  g_logged.store(true, std::memory_order_relaxed);
  Log("empty skip2: other callers, top 4 return addresses of %llu samples (%zu addresses%s; once): %s",
      static_cast<unsigned long long>(n), [] {
        size_t k = 0;
        for (int i = 0; i < kN; ++i) k += g_addr[i].load(std::memory_order_relaxed) ? 1 : 0;
        return k;
      }(), g_dropped.load() ? ", some dropped: table full" : "", Top(4).c_str());
}
inline void ResetForTests() {
  for (int i = 0; i < kN; ++i) g_addr[i] = nullptr, g_count[i] = 0;
  g_samples = 0, g_dropped = 0, g_logged = false, g_windows = 0;
}
}  // namespace othercallers
// the latch's details (render thread writes before the latch, Tick logs)
struct LatchInfo {
  const void* buf = nullptr;
  uint32_t off = 0, bucket = 0, count = 0, word7 = 0;
  int cascade = -1;
};
LatchInfo g_latchInfo;

// The R33 cascade cache is drawing a slice it will keep (cascade_cache.h ExecInner, render thread): a skip there would
// be kept for frames. Never armed, never skipped then.
inline bool R33Refreshing() { return cascache::g_cur.di >= 0 && cascache::g_cur.plan.mode == cascache::kRefresh; }

// ---- read-back ring (render thread) -----------------------------------------------------------------------------
constexpr int kRb = 6;
constexpr UINT kRbBytes = 64u << 10;  // 2048 records per frame
constexpr int kRbWaitMax = 240;       // frames
constexpr int kSeedsPerFrame = 64;
struct RbSlot {
  ID3D11Buffer* st = nullptr;
  std::vector<eskip2::Want> w;
  UINT used = 0;
  int state = 0;  // 0 free, 1 filling (this frame), 2 copied (waiting for the GPU)
  int waits = 0;
  bool skips = false;
};
RbSlot g_rb[kRb];
int g_rbFill = -1;
int g_seedsLeft = 0;
// room for `bytes` more besides this vt[8] call's skipped records not copied yet (worst case: none of them touch)
inline bool RbRoom(UINT bytes) {
  return g_rbFill >= 0 && g_rb[g_rbFill].used + g_itemWant.size() * eskip2::kRec + bytes <= kRbBytes;
}
// The wanted records into this frame's staging buffer: one copy per run of touching records of one buffer.
inline bool RbCopy(ID3D11DeviceContext* c, std::vector<eskip2::Want>& w) {
  if (w.empty()) return true;
  if (!c || g_rbFill < 0) return false;
  RbSlot& s = g_rb[g_rbFill];
  std::vector<eskip2::CopyOp> ops;
  const UINT need = eskip2::Plan(w, s.used, ops);
  if (s.used + need > kRbBytes) return false;
  // Predication. The SetPredication documentation lists CopyResource and CopySubresourceRegion among the calls a set
  // predicate affects (with the draws, dispatches, clears, UpdateSubresource, GenerateMips, ResolveSubresource): under
  // one (W1's water blocks, w1_water.h BeginUnpred, or DCS's own) the GPU may drop this copy, and the reused staging
  // slot would keep an older frame's bytes (a false "verified empty", a false seed). The copies run unpredicated: the
  // predicate is cleared for them and put back exactly (same object, same value), nothing else runs in between.
  ID3D11Predicate* pred = nullptr;
  BOOL predValue = FALSE;
  c->GetPredication(&pred, &predValue);
  if (pred) c->SetPredication(nullptr, FALSE), c2_rbUnpredicated.fetch_add(1, std::memory_order_relaxed);
  for (const eskip2::CopyOp& op : ops) {
    const D3D11_BOX box{op.src, 0, 0, op.src + op.bytes, 1, 1};
    c->CopySubresourceRegion(s.st, 0, op.dst, 0, 0, static_cast<ID3D11Buffer*>(const_cast<void*>(op.buf)), 0, &box);
    c2_copies.fetch_add(1, std::memory_order_relaxed);
    c2_copyBytes.fetch_add(op.bytes, std::memory_order_relaxed);
  }
  if (pred) c->SetPredication(pred, predValue), pred->Release();
  for (const eskip2::Want& x : w) s.skips |= x.kind == eskip2::kSkip;
  s.w.insert(s.w.end(), w.begin(), w.end());
  s.used += need;
  w.clear();
  return true;
}
// DCS's vt[8] call returned (empty_live.h ItemHook), or a skip outside one: its skipped records are copied now. Nothing
// between the skip and this copy writes DCS's args buffer (vt[8]'s own work: effect variables, its other sub's draw).
inline void FlushItem() {
  if (g_itemWant.empty()) return;
  if (!RbCopy(g_v2Ctx, g_itemWant)) {
    // never happens: room was taken before each skip. If it did, those skips are unverifiable: latched.
    g_gate.Latch(g_itemWant.front().cascade, g_itemWant.front().bucket, "read-back: a skipped record could not be copied");
    g_itemWant.clear();
  }
}
inline void BeforeItem() {
  ++g_itemDepth;
  ++g_itemSeq;
}
inline void AfterItem() {
  if (g_itemDepth > 0) --g_itemDepth;
  g_v2Yes.valid = false;
  if (g_itemDepth == 0) FlushItem();
}

// ---- the decision (render thread, inside DCS's vt[30] call) ------------------------------------------------------
// ret: vt[30]'s return address. dcs: DCS's own answer.
inline bool Answer2(bool dcs, void* im, int v, int sub, const void* ret) {
  if (!dcs) return false;
  const int cls = g_caller.Classify(ret);
  if (cls != eskip2::kVf8) {  // vt[6] (the whole-item gate) and everything else: DCS's answer, always
    (cls == eskip2::kVf6 ? c2_vf6 : c2_otherCaller).fetch_add(1, std::memory_order_relaxed);
    if (cls != eskip2::kVf6) othercallers::Note(ret);  // M6
    return true;
  }
  c2_vf8.fetch_add(1, std::memory_order_relaxed);
  if (v < 0 || sub < 0 || sub > 2) return true;
  const int32_t aoff = ArgsOffOf(im, v, sub);
  uint64_t handle;
  memcpy(&handle, static_cast<const uint8_t*>(im) + kArgsHandleOff, 8);
  g_v2Yes = V2Yes{im, handle, aoff, g_itemSeq, true};  // a "yes" from here on (its draw may teach the location)
  const int p = g_armedCascade;
  if (p < 0 || p != Cascade(g_pass.load(std::memory_order_relaxed)) || !g_chainList || g_gate.Latched()) return true;
  if (R33Refreshing()) {
    c2_r33.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  void* buf = g_argsOf.BufOf(im, handle);
  if (!buf || aoff < 0) {
    c2_noBuf.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  const uint32_t off = static_cast<uint32_t>(aoff) * 4;
  uint32_t b;
  if (!g_loc.Bucket(buf, off, b)) {
    c2_noBucket.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  if (!RbRoom(eskip2::kRec)) {
    c2_noRoom.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  if (!g_gate.Skip(p, b)) return true;
  eskip2::Want w;
  w.buf = buf, w.off = off, w.bucket = b, w.cascade = static_cast<int8_t>(p), w.kind = eskip2::kSkip;
  g_itemWant.push_back(w);
  g_chainList->Add(b);
  g_v2Yes.valid = false;
  c2_skipped.fetch_add(1, std::memory_order_relaxed);
  if (g_itemDepth == 0) c2_notInItem.fetch_add(1, std::memory_order_relaxed), FlushItem();  // no vt[8] wrapper: now
  return false;
}

// The draw after a vt[8] "yes" (empty_live.h OnDraw, before DCS's DrawIndexedInstancedIndirect; render thread): the
// manager's args buffer (exact offset rule), and a seed read-back of the record when its bucket is not known yet.
inline void OnDrawV2(ID3D11DeviceContext* c, ID3D11Buffer* args, UINT off, int rtmPass) {
  if (!g_v2.load(std::memory_order_relaxed)) return;
  const V2Yes y = g_v2Yes;
  g_v2Yes.valid = false;
  if (!y.valid || !args || (g_itemDepth > 0 && y.item != g_itemSeq)) return;
  c2_drawPairs.fetch_add(1, std::memory_order_relaxed);
  const int r = g_argsOf.Learn(y.im, y.handle, args, off, y.aoff);
  if (r == eskip2::ArgsOf::kOffMismatch) c2_offMismatch.fetch_add(1, std::memory_order_relaxed);
  if (r == eskip2::ArgsOf::kConflict) c2_bufConflict.fetch_add(1, std::memory_order_relaxed);
  if (r != eskip2::ArgsOf::kNew && r != eskip2::ArgsOf::kSame) return;
  if (Cascade(rtmPass) < 0 || g_loc.Known(args, off) || g_seedsLeft <= 0 || !RbRoom(eskip2::kRec)) return;
  for (const eskip2::Want& x : g_rb[g_rbFill].w)  // already asked this frame
    if (x.buf == args && x.off == off) return;
  std::vector<eskip2::Want> one(1);
  one[0].buf = args, one[0].off = off, one[0].kind = eskip2::kSeed, one[0].cascade = static_cast<int8_t>(Cascade(rtmPass));
  if (RbCopy(c, one)) --g_seedsLeft, c2_seeds.fetch_add(1, std::memory_order_relaxed);
}

// A latch: the R33 cache's slices may hold a false empty: it redraws them (cascade_cache.h's mission-event refresh).
inline void LatchV2(const eskip2::Want& w, const uint32_t* rec, const char* why) {
  if (g_gate.Latched()) return;
  g_latchInfo = LatchInfo{w.buf, w.off, w.bucket, rec[1], rec[7], w.cascade};
  g_gate.Latch(w.cascade, w.bucket, why);
  cascache::OnMissionEvent();
}
// One read-back slot that came back: every record judged.
inline void JudgeSlot(const uint8_t* p, RbSlot& s) {
  for (const eskip2::Want& w : s.w) {
    uint32_t rec[8];
    memcpy(rec, p + w.dst, sizeof rec);
    if (w.kind == eskip2::kSeed && !g_argsOf.Holds(w.buf)) continue;  // its buffer was dropped meanwhile
    const int v = eskip2::Judge(w, rec, g_loc);
    if (v == eskip2::kLearnt) {
      c2_learnt.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    c2_judged.fetch_add(1, std::memory_order_relaxed);
    if (v == eskip2::kCount) LatchV2(w, rec, "read-back: a skipped draw had instances");
    else if (v == eskip2::kWrongBucket) LatchV2(w, rec, "read-back: the skipped record holds another bucket");
    else g_gate.OnCount(w.cascade, w.bucket, 0);  // verified empty
  }
}
#define DCSQV_ESKIP_NOARM_GIVEUP 1  // (the tests of it compile against a build without it, and fail there)
// The second give-up (audit 2026-12-08 I2): chains of the skip's cascades seen, none armed for g_noArmGiveUpSec of
// chain time (a pause without chains, a menu or a load, does not count). The watch then costs its hooks and checks for
// nothing: it is taken out for the session (as eswatch's own give-up), one log line with the refusals.
double g_noArmGiveUpSec = 60.0;  // the tests shorten it
int64_t g_noArmSince = 0;        // render thread: the last arm, or the first chain after the install
int64_t g_noArmLastChain = 0;    // render thread: the previous chain seen
uint64_t g_noArmChains = 0;      // chains seen since the last arm
inline void ResetNoArm() { g_noArmSince = 0, g_noArmLastChain = 0, g_noArmChains = 0; }
inline void GiveUpNoArm(int64_t now) {
  char why[600];
  int n = snprintf(why, sizeof why, "no chain armed for %.0f s while %llu chains were seen (refused:",
                   double(now - g_noArmSince) / double(eswatch::QpcFreq()), (unsigned long long)g_noArmChains);
  for (int k = 1; k < eskip::kWhyN && n < static_cast<int>(sizeof why) - 40; ++k) {
    uint64_t c = 0;
    for (int p = 0; p < eskip::kPasses; ++p) c += g_gate.WhyCount(p, k);
    if (c) n += snprintf(why + n, sizeof why - n, " %s=%llu", eskip::WhyName(k), (unsigned long long)c);
  }
  snprintf(why + n, sizeof why - n, ")");
  eswatch::GiveUpFor(why);
  Log("empty skip2: %s: watch taken out, the skip stays off for this session", why);
}
// Every chain of a cascade (ArmChainV2), before its decision. False: given up now.
inline bool NoteChainSeen(int64_t now) {
  const int64_t f = eswatch::QpcFreq();
  if (!g_noArmSince) g_noArmSince = now;
  if (g_noArmLastChain && now - g_noArmLastChain > f) g_noArmSince += now - g_noArmLastChain;  // a pause: not counted
  g_noArmLastChain = now;
  ++g_noArmChains;
  if (now - g_noArmSince <= static_cast<int64_t>(g_noArmGiveUpSec * double(f)) || !eswatch::g_live.load()) return true;
  GiveUpNoArm(now);
  return false;
}

// Frame step (empty_live.h FrameStep, render thread, every top-level pass begin; newFrame at the first of a frame).
inline void FrameStepV2(ID3D11DeviceContext* c, bool newFrame) {
  if (g_v2UninstallReq.exchange(false)) {
    eswatch::Uninstall();
    g_argsOf.Forget();
    g_loc.Forget();
  }
  if (c) g_rtThread.store(GetCurrentThreadId(), std::memory_order_relaxed);  // M4: the thread that renders now
  if (newFrame) eswatch::g_frames.fetch_add(1, std::memory_order_relaxed);
  if (!g_v2.load(std::memory_order_relaxed) || !c) {
    if (c && eswatch::g_onTexture.load(std::memory_order_relaxed) && eswatch::Install(c)) eswatch::Check(c);  // the watch's second client alone
    return;
  }
  g_v2Ctx = c;
  if (!eswatch::g_live.load()) eswatch::Install(c), ResetNoArm();  // I2: the no-arm clock starts at the install
  eswatch::Check(c);
  if (!newFrame) return;
  FlushItem();
  ID3D11Device* d = nullptr;
  for (int i = 0; i < kRb; ++i) {
    RbSlot& s = g_rb[i];
    if (s.state == 1) s.state = s.w.empty() ? 0 : 2, s.waits = 0;  // last frame's copies
    if (s.state != 2) continue;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(s.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
      if (++s.waits < kRbWaitMax) continue;
    }
    if (FAILED(hr) || !m.pData) {  // lost: its skips are unverified
      c2_rbLost.fetch_add(1, std::memory_order_relaxed);
      if (s.skips && !g_gate.Latched()) g_gate.Latch(-1, 0xffffffffu, "read-back: a copy never came back");
    } else {
      JudgeSlot(static_cast<const uint8_t*>(m.pData), s);
      c->Unmap(s.st, 0);
    }
    s.w.clear(), s.used = 0, s.state = 0, s.skips = false;
  }
  g_rbFill = -1;
  for (int i = 0; i < kRb && g_rbFill < 0; ++i) {
    RbSlot& s = g_rb[i];
    if (s.state != 0) continue;
    if (!s.st) {
      if (!d) c->GetDevice(&d);
      D3D11_BUFFER_DESC bd{kRbBytes, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
      if (!d || FAILED(d->CreateBuffer(&bd, nullptr, &s.st)) || !s.st) {
        s.st = nullptr;
        continue;
      }
    }
    s.state = 1, s.used = 0, s.skips = false, s.w.clear();
    g_rbFill = i;
  }
  if (d) d->Release();
  g_seedsLeft = kSeedsPerFrame;
  c2_locN = g_loc.Size(), c2_locConflicts = g_loc.Conflicts(), c2_mgrN = g_argsOf.Size();
}

// ---- the chain (empty_live.h FastOnParse, render thread, before DCS's Parse dispatch) ------------------------------
// inputsWhy: kArmed when the list, b10, b11 are whole and current (else the reason); sig: the cache's current
// signature of a block (0 unknown); sigLock: the block cache's lock, taken shared without waiting.
template <class SigFn>
inline int ArmChainV2(const uint32_t* list, size_t n, int inputsWhy, const std::vector<uint8_t>& cb10,
                      const std::vector<uint8_t>& cb11, SRWLOCK* sigLock, SigFn sig) {
  g_chainList = nullptr, g_armedCascade = -1, g_lastValid = false;
  if (!g_on.load(std::memory_order_relaxed) || !g_v2.load(std::memory_order_relaxed)) return eskip::kOff;
  if (!g_rtThread.load(std::memory_order_relaxed)) g_rtThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
  const int p = Cascade(g_pass.load(std::memory_order_relaxed));
  if (p < 0) return eskip::kNoProof;
  auto refuse = [&](int w) {
    g_gate.Refuse(p, w);
    return w;
  };
  const int64_t now = eswatch::QpcNow();
  if (!NoteChainSeen(now)) return refuse(eskip::kCover);  // I2: given up (the watch is out)
  if (g_gate.Latched()) return refuse(eskip::kLatched);
  if (R33Refreshing()) return refuse(eskip::kR33);
  if (!eswatch::Check(g_v2Ctx)) return refuse(eskip::kCover);
  if (eswatch::AnyWritable()) return refuse(eskip::kWritable);
  if (inputsWhy != eskip::kArmed) return refuse(inputsWhy);
  if (!RbRoom(eskip2::kRec * 2)) return refuse(eskip::kNoReadback);
  eoracle::Cam cam;
  if (!eoracle::CamFrom(cb10.data(), cb10.size(), cb11.data(), cb11.size(), cam)) return refuse(eskip::kStale);
  if (sigLock && !TryAcquireSRWLockShared(sigLock)) return refuse(eskip::kBusy);
  const uint64_t gen = g_dataGen.load(std::memory_order_acquire);
  const int w = g_gate.Arm(p, cam, list, n, gen, sig);
  if (sigLock) ReleaseSRWLockShared(sigLock);
  if (w == eskip::kArmed) {
    g_armedCascade = p;
    g_chainList = std::make_shared<SkipList>();
    g_chainList->cascade = p;
    g_noArmSince = now, g_noArmChains = 0;  // I2
  }
  return w;
}

// ---- setup (worker, Tick) ---------------------------------------------------------------------------------------
// MetaMaterial_Instancer2's vtable by its RTTI name, vt[8] and vt[6] by their masked hashes (resolve/manifest_gen.h
// kLeverEmptySkipCaller, S7c; read through SlotOriginal: under our own vt[8] hook too), their .pdata ranges.
inline bool SetupV2() {
  if (g_v2Setup.load() == 1) return true;
  if (g_v2Setup.load() == 2) return false;
  auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  if (!base) return false;  // retried
  namespace rg = resolve::gen;
  std::string line;
  const char* why = slotres::PayloadLever(rg::kLeverEmptySkipCaller, &line);
  const uint8_t* iv = nullptr;
  if (!why) {
    const slotres::Slot s8 = slotres::PayloadAt(rg::ETG_instancerRender), s6 = slotres::PayloadAt(rg::ETG_instancerGate);
    iv = s8.slot ? reinterpret_cast<const uint8_t*>(s8.slot - 8) : nullptr;
    if (!s8.ok() || !s6.ok() || !g_caller.Set(base, s8.fn, s6.fn))
      why = "MetaMaterial_Instancer2 vt[8] / vt[6] have no .pdata range of their own";
  }
  if (why) {
    Log("empty skip2: not available (%s)", why);
    g_v2Setup = 2;
    return false;
  }
  g_argsOf.addRef = [](void* b) { static_cast<IUnknown*>(b)->AddRef(); };
  g_argsOf.release = [](void* b) {
    g_loc.ForgetBuf(b);  // a later buffer at this address starts with nothing learnt
    static_cast<IUnknown*>(b)->Release();
  };
  Log("empty skip2: vt[8] +0x%x..+0x%x, vt[6] +0x%x..+0x%x (MetaMaterial_Instancer2 vtable +0x%llx)", g_caller.Vf8Begin(),
      g_caller.Vf8End(), g_caller.Vf6Begin(), g_caller.Vf6End(),
      (unsigned long long)(iv - base));
  g_v2Setup = 1;
  return true;
}

bool __fastcall H_Has(void* im, int v, int sub) {
  const bool r = g_orig(im, v, sub);
  if (!g_hookLive.load(std::memory_order_relaxed) || GetCurrentThreadId() != g_rtThread.load(std::memory_order_relaxed)) return r;
  if (g_v2.load(std::memory_order_relaxed)) return Answer2(r, im, v, sub, _ReturnAddress());
  return Answer(r, im, v, sub);
}
// slot 33 (im, v, out, sub) [V 0xa0980]: mov rax, [r11+0xe0] / add rcx, rcx / mov ecx, [rax+rcx*8+0xc] (*out = it)
const uint8_t kArgsBytes[] = {0x49, 0x8b, 0x83, 0xe0, 0x00, 0x00, 0x00, 0x48, 0x03, 0xc9, 0x8b, 0x4c, 0xc8, 0x0c};
inline bool Has(const uint8_t* a, int span, const uint8_t* pat, size_t n) {
  for (int i = 0; i + static_cast<int>(n) <= span; ++i)
    if (!memcmp(a + i, pat, n)) return true;
  return false;
}
// The code the hook relies on, by its bytes wherever the build put it (pure; the tests run it on DCS's DLL from disk):
// slot 30's bit read, slot 33's entry read and its returned handle address (lea rax, [reg+0x370]: v2 reads +0x370).
inline bool CodeMatches(const uint8_t* hasCode, const uint8_t* argsCode) {
  if (!hasCode || !argsCode || memcmp(hasCode, kHasBytes, sizeof kHasBytes) != 0) return false;
  if (!Has(argsCode, 64, kArgsBytes, sizeof kArgsBytes)) return false;
  static const uint8_t kHandle[] = {0x70, 0x03, 0x00, 0x00};  // disp32 0x370 of the lea
  for (int i = 0; i + 7 <= 80; ++i)
    if ((argsCode[i] & 0xf8) == 0x48 && argsCode[i + 1] == 0x8d && (argsCode[i + 2] & 0xc0) == 0x80 &&
        !memcmp(argsCode + i + 3, kHandle, 4))
      return true;
  return false;
}
// Slot 30 in engine `e` (production: the payload's; tests: a private one) for image `etg`: the lever Ready, both
// leaves byte-exact, the layout the hook reads (CodeMatches). nullptr when found, else why not.
const char* ResolveIn(resolve::Engine& e, const uint8_t* etg, slotres::Slot* has) {
  namespace rg = resolve::gen;
  static thread_local std::string line;
  const uint8_t* bases[rg::kModuleCount] = {};
  bases[rg::kedterrainGraphics41] = etg;
  if (const char* why = slotres::Lever(e, rg::kLeverEmptySkip, bases, &line)) return why;
  if (const char* leaf = resolve::LeavesOk(e, etg, rg::kLeverEmptySkip)) {
    line = std::string("InstanceManager2 leaf differs: ") + leaf;
    return line.c_str();
  }
  if (!CodeMatches(etg + e.Dep(rg::ETG_im2HasInstances).rva, etg + e.Dep(rg::ETG_im2ArgsEntry).rva))
    return "InstanceManager2 vt[30] / vt[33] do not read the analysed layout";
  *has = slotres::At(e, etg, rg::ETG_im2HasInstances);
  return has->ok() ? nullptr : "InstanceManager2 vt[30] has no write grant";
}
bool Install() {
  if (g_install.load() == 1) return true;
  if (g_install.load() == 2) return false;
  auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  if (!base) return false;  // retried
  slotres::Slot has;
  const char* why = nullptr;
  {
    std::lock_guard<std::mutex> lock(resolve::payload::Mu());
    why = ResolveIn(resolve::payload::Get(), base, &has);
  }
  if (why) {
    Log("empty skip: InstanceManager2 does not match this DCS build (%s); not installed", why);
    g_install = 2;
    return false;
  }
  g_orig = reinterpret_cast<HasFn>(SlotOriginal(has.slot));
  if (!slotres::Hook(has, reinterpret_cast<void*>(&H_Has), nullptr)) {
    Log("empty skip: hasInstances slot not hooked; not installed");
    g_install = 2;
    return false;
  }
  g_install = 1;
  Log("empty skip: in (InstanceManager2 vt[30] hasInstances, edterrainGraphics41 +0x%llx)",
      (unsigned long long)(reinterpret_cast<uint8_t*>(reinterpret_cast<void*>(g_orig)) - base));
  return true;
}

// ---- render thread: chain start (empty_live.h FastOnParse) -------------------------------------------------------
// listFresh: DCS uploaded the list since the previous Parse; list / cb10 / cb11: the CPU shadows of this chain.
inline int ArmChain(const uint32_t* list, size_t n, bool listFresh, const std::vector<uint8_t>& cb10,
                    const std::vector<uint8_t>& cb11) {
  g_chainList = nullptr, g_armedCascade = -1, g_lastValid = false;
  if (!g_on.load(std::memory_order_relaxed)) return eskip::kOff;
  if (!g_rtThread.load(std::memory_order_relaxed)) g_rtThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
  const int p = Cascade(g_pass.load(std::memory_order_relaxed));
  if (p < 0) return eskip::kNoProof;
  eoracle::Cam cam;
  if (!listFresh || !eoracle::CamFrom(cb10.data(), cb10.size(), cb11.data(), cb11.size(), cam)) {
    g_gate.Disarm(p);
    return eskip::kListNew;
  }
  const uint64_t gen = g_dataGen.load(std::memory_order_acquire);
  const int w = g_gate.Arm(p, cam, list, n, gen, [](uint32_t) { return uint64_t(1); });
  if (w == eskip::kArmed) {
    g_armedCascade = p;
    g_chainList = std::make_shared<SkipList>();
    g_chainList->cascade = p;
  }
  return w;
}
// An aux producer in the open chain (render thread): its records are outside the proof.
inline void OnAux() {
  if (g_armedCascade >= 0) g_gate.Disarm(g_armedCascade);
  g_armedCascade = -1, g_chainList = nullptr;
}

// ---- fast thread: publish a cascade's region proof -------------------------------------------------------------
inline void PublishProof(int cascade, const eoracle::Tables& t, uint64_t gen, const eoracle::Cam& cam,
                         const std::vector<uint32_t>& list, const std::vector<eskip::BlockIn>& blocks, uint64_t id) {
  if (!g_on.load(std::memory_order_relaxed) || cascade < 0 || cascade >= eskip::kPasses) return;
  g_gate.Publish(cascade, eskip::MakeProof(t, gen, cam, kRegion, list, blocks, id));
}

// ---- worker: one captured chain ------------------------------------------------------------------------------------
// recs(bucket) = DCS's mainBuffer records of that bucket; inputsSame: CPU list / constants = the GPU's; aux: an aux
// producer ran in the chain.
template <class RecsOf>
inline void VerifyChain(const SkipP& l, RecsOf recs, bool inputsSame, bool aux) {
  if (!l || l->cascade < 0) return;
  if (!inputsSame) return g_gate.OnInputMismatch(l->cascade);
  if (aux) return g_gate.Latch(l->cascade, 0xffffffffu, "verify: an aux producer ran in an armed chain");
  for (uint32_t b : l->Get()) g_gate.OnCount(l->cascade, b, recs(b));
}

// The tests' fresh state (never called by the payload: a latch holds for the session).
inline void ResetForTests() {
  g_gate.~Gate();
  new (&g_gate) eskip::Gate();
  ForgetMap();
  g_chainList = nullptr, g_armedCascade = -1, g_lastValid = false, g_lastIm = nullptr;
  g_pass = -1, g_on = false, g_hookLive = false, g_rtThread = 0;
  othercallers::ResetForTests();
  ResetNoArm(), g_noArmGiveUpSec = 60.0;
  c_asked = 0, c_skipped = 0, c_unknownKey = 0, c_learnConflicts = 0, c_offEq = 0, c_offX4 = 0, c_offX32 = 0, c_offOther = 0;
  // v2 (the read-back staging buffers are kept: the same device in every test)
  g_v2 = false, g_v2Yes = V2Yes{}, g_itemWant.clear(), g_itemDepth = 0, g_itemSeq = 0, g_latchInfo = LatchInfo{};
  g_argsOf.Forget();
  g_loc.Forget();
  for (RbSlot& s : g_rb) s.w.clear(), s.used = 0, s.state = 0, s.waits = 0, s.skips = false;
  g_rbFill = -1, g_seedsLeft = 0;
  for (auto* c : {&c2_vf8, &c2_vf6, &c2_otherCaller, &c2_skipped, &c2_noBuf, &c2_noBucket, &c2_noRoom, &c2_r33, &c2_judged,
                  &c2_seeds, &c2_learnt, &c2_rbLost, &c2_copies, &c2_copyBytes, &c2_drawPairs, &c2_offMismatch,
                  &c2_bufConflict, &c2_notInItem, &c2_rbUnpredicated})
    c->store(0);
}

// ---- worker tick (rt_measure.h TickOracle)------------------------------------------------------------------------
// on: EmptySkip or EmptySkip2; v2: EmptySkip2 (v2 takes v1's place).
inline void Tick(bool on, bool v2, bool due) {
  const bool was = g_on.exchange(on);
  g_gate.SetOn(on);
  if (on && !was)
    Log("empty skip%s: on (cascades c0-c2, region %.1f m / %.0f deg%s)", v2 ? "2" : "", kRegion.move,
        kRegion.rot * 180.0 / kPi, v2 ? ", every skipped draw read back" : ", learnt buckets");
  if (on) Install();
  const bool v2ready = on && v2 && SetupV2();
  const bool wasV2 = g_v2.exchange(v2ready);
  if (wasV2 && !v2ready) g_v2UninstallReq = true;  // the render thread takes the write watch out (FrameStepV2)
  // v2 asked but not available: nothing is answered "no" (v1's decision never stands in for it)
  g_hookLive = on && g_install.load() == 1 && (!v2 || v2ready);
  if (!on) return;
  static bool latchLogged = false;
  if (g_gate.Latched() && !latchLogged) {
    latchLogged = true;
    const LatchInfo& li = g_latchInfo;
    Log("empty skip%s: latched off (%s; cascade c%d bucket %u; record +%u of %p: count %u word7 %u)", v2 ? "2" : "",
        g_gate.LatchWhy(), g_gate.LatchPass(), g_gate.LatchBucket(), li.off, li.buf, li.count, li.word7);
  }
  if (!due) return;
  if (v2) {
    Log("empty skip2: callers vf8=%llu vf6=%llu other=%llu; skipped=%llu (outside vt[8] %llu) noArgsBuffer=%llu "
        "noBucket=%llu noRoom=%llu r33=%llu; draws paired=%llu offMismatch=%llu bufConflict=%llu; read-back seeds=%llu "
        "learnt=%llu judged=%llu lost=%llu copies=%llu bytes=%llu unpredicated=%llu; locations=%llu (conflicts %llu) managers=%llu",
        (unsigned long long)c2_vf8.exchange(0), (unsigned long long)c2_vf6.exchange(0),
        (unsigned long long)c2_otherCaller.exchange(0), (unsigned long long)c2_skipped.exchange(0),
        (unsigned long long)c2_notInItem.exchange(0), (unsigned long long)c2_noBuf.exchange(0),
        (unsigned long long)c2_noBucket.exchange(0), (unsigned long long)c2_noRoom.exchange(0),
        (unsigned long long)c2_r33.exchange(0), (unsigned long long)c2_drawPairs.exchange(0),
        (unsigned long long)c2_offMismatch.load(), (unsigned long long)c2_bufConflict.load(),
        (unsigned long long)c2_seeds.exchange(0), (unsigned long long)c2_learnt.exchange(0),
        (unsigned long long)c2_judged.exchange(0), (unsigned long long)c2_rbLost.load(),
        (unsigned long long)c2_copies.exchange(0), (unsigned long long)c2_copyBytes.exchange(0),
        (unsigned long long)c2_rbUnpredicated.exchange(0),
        (unsigned long long)c2_locN.load(), (unsigned long long)c2_locConflicts.load(), (unsigned long long)c2_mgrN.load());
    Log("%s", eswatch::Line().c_str());
    othercallers::MaybeLog();  // M6: the other callers, once
  }
  {  // why chains were not armed, per cascade (cumulative)
    char w[1024];
    int n = 0;
    for (int p = 0; p < eskip::kPasses; ++p) {
      n += snprintf(w + n, sizeof w - n, " c%d:", p);
      for (int k = 1; k < eskip::kWhyN && n < static_cast<int>(sizeof w) - 40; ++k)
        if (const uint64_t c = g_gate.WhyCount(p, k)) n += snprintf(w + n, sizeof w - n, " %s=%llu", eskip::WhyName(k), (unsigned long long)c);
    }
    Log("empty skip: not armed:%s; args offset = manager offset x1 %llu x4 %llu x32 %llu other %llu", w,
        (unsigned long long)c_offEq.load(), (unsigned long long)c_offX4.load(), (unsigned long long)c_offX32.load(),
        (unsigned long long)c_offOther.load());
  }
  Log("empty skip: asked=%llu skipped=%llu unknownKey=%llu learnConflicts=%llu verified=%llu latched=%d "
      "c0 armed=%llu skip=%llu keep=%llu c1 armed=%llu skip=%llu keep=%llu c2 armed=%llu skip=%llu keep=%llu",
      (unsigned long long)c_asked.exchange(0), (unsigned long long)c_skipped.exchange(0),
      (unsigned long long)c_unknownKey.exchange(0), (unsigned long long)c_learnConflicts.load(),
      (unsigned long long)g_gate.Verified(), g_gate.Latched() ? 1 : 0, (unsigned long long)g_gate.ArmedChains(0),
      (unsigned long long)g_gate.Skipped(0), (unsigned long long)g_gate.Kept(0), (unsigned long long)g_gate.ArmedChains(1),
      (unsigned long long)g_gate.Skipped(1), (unsigned long long)g_gate.Kept(1), (unsigned long long)g_gate.ArmedChains(2),
      (unsigned long long)g_gate.Skipped(2), (unsigned long long)g_gate.Kept(2));
}

}  // namespace eskiplive
