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
//   - render thread, InstanceManager2 vt[30] hasInstances(v, sub) [V edterrainGraphics41 0xa1f30, vtable 0x14f4f8]:
//     DCS's answer AND the proof's. The bucket of (manager, args offset) is learnt from the captured chains: the drawn
//     sub's key (the last "yes" before the draw) and its args entry word 7; a key is used after kLearnMin agreeing
//     captures, never after a disagreement.
//   - verify (worker, every captured chain): a skipped bucket with records in DCS's mainBuffer, an armed chain whose
//     CPU list / constants differ from the GPU's, or an aux producer in an armed captured chain latches the skip off
//     for the session (one log line with the reason).
#pragma once
#include <unordered_map>
#include <new>
#include <unordered_set>
#include "empty_skip.h"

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
// InstanceManager2 (edterrainGraphics41): vtable RVA, hasInstances (slot 30) and its byte image with the two field
// offsets it reads (0xe0: the (v, sub) table, 16-byte entries, +0 bit index; 0x210: the view's type set); the args
// offset getter (slot 33) reads entry +0xc. Any other build: not installed (logged).
constexpr uint32_t kVtableRva = 0x14f4f8, kHasRva = 0xa1f30, kArgsOffRva = 0xa0980;
constexpr int kHasSlot = 30, kArgsOffSlot = 33;
constexpr uint32_t kTableOff = 0xe0, kEntryBytes = 16, kEntryArgsOff = 0xc;
// hasInstances [V 2.9.x edterrainGraphics41 0xa1f30]: test edx / jns / xor al / ret / movsxd rax, edx / lea rcx,[rax+rax*2]
// / movsxd rax, r8d / add rcx, rax / mov rax, [r9+0xe0] / add rcx, rcx / movsxd rcx, [rax+rcx*8] / mov rax, [r9+0x210]
const uint8_t kHasBytes[] = {0x4c, 0x8b, 0xc9, 0x85, 0xd2, 0x79, 0x03, 0x32, 0xc0, 0xc3, 0x48, 0x63, 0xc2, 0x48, 0x8d,
                             0x0c, 0x40, 0x49, 0x63, 0xc0, 0x48, 0x03, 0xc8, 0x49, 0x8b, 0x81, 0xe0, 0x00, 0x00, 0x00,
                             0x48, 0x03, 0xc9, 0x48, 0x63, 0x0c, 0xc8, 0x49, 0x8b, 0x81, 0x10, 0x02, 0x00, 0x00};
using HasFn = bool(__fastcall*)(void*, int, int);
HasFn g_orig = nullptr;
std::atomic<bool> g_hookLive{false};
std::atomic<int> g_install{0};  // 0 not tried, 1 in, 2 refused (this build)
DWORD g_rtThread = 0;           // the render thread (learnt at the first Arm)
// render thread: the last "yes" (the draw that follows is its sub's)
const void* g_lastIm = nullptr;
int32_t g_lastAoff = 0;
bool g_lastValid = false;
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
bool __fastcall H_Has(void* im, int v, int sub) {
  const bool r = g_orig(im, v, sub);
  if (!g_hookLive.load(std::memory_order_relaxed) || GetCurrentThreadId() != g_rtThread) return r;
  return Answer(r, im, v, sub);
}
// Checks the build (pure: module image bytes; the tests run it on DCS's DLL from disk).
inline bool BuildMatches(const uint8_t* base, void* const* vtbl, void* hasTarget, void* argsTarget) {
  if (hasTarget != base + kHasRva || argsTarget != base + kArgsOffRva) return false;
  if (memcmp(base + kHasRva, kHasBytes, sizeof kHasBytes) != 0) return false;
  // slot 33 (im, v, out, sub) [V 0xa0980]: mov rax, [r11+0xe0] / add rcx, rcx / mov ecx, [rax+rcx*8+0xc] (*out = it)
  static const uint8_t kArgsBytes[] = {0x49, 0x8b, 0x83, 0xe0, 0x00, 0x00, 0x00, 0x48, 0x03, 0xc9, 0x8b, 0x4c, 0xc8, 0x0c};
  const uint8_t* a = base + kArgsOffRva;
  (void)vtbl;
  for (int i = 0; i + static_cast<int>(sizeof kArgsBytes) <= 64; ++i)
    if (!memcmp(a + i, kArgsBytes, sizeof kArgsBytes)) return true;
  return false;
}
bool Install() {
  if (g_install.load() == 1) return true;
  if (g_install.load() == 2) return false;
  auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"edterrainGraphics41.dll"));
  if (!base) return false;  // retried
  auto** vtbl = reinterpret_cast<void**>(base + kVtableRva);
  if (!allocslab::RttiIs(base, vtbl, ".?AVInstanceManager2@edtg41@@") ||
      !BuildMatches(base, vtbl, SlotOriginal(&vtbl[kHasSlot]), SlotOriginal(&vtbl[kArgsOffSlot]))) {
    Log("empty skip: InstanceManager2 does not match this DCS build; not installed");
    g_install = 2;
    return false;
  }
  g_orig = reinterpret_cast<HasFn>(SlotOriginal(&vtbl[kHasSlot]));
  if (!HookSlot(&vtbl[kHasSlot], reinterpret_cast<void*>(&H_Has), nullptr)) {
    Log("empty skip: hasInstances slot not hooked; not installed");
    g_install = 2;
    return false;
  }
  g_install = 1;
  Log("empty skip: in (InstanceManager2 vt[30] hasInstances, edterrainGraphics41 +0x%x)", kHasRva);
  return true;
}

// ---- render thread: chain start (empty_live.h FastOnParse) -------------------------------------------------------
// listFresh: DCS uploaded the list since the previous Parse; list / cb10 / cb11: the CPU shadows of this chain.
inline int ArmChain(const uint32_t* list, size_t n, bool listFresh, const std::vector<uint8_t>& cb10,
                    const std::vector<uint8_t>& cb11) {
  g_chainList = nullptr, g_armedCascade = -1, g_lastValid = false;
  if (!g_on.load(std::memory_order_relaxed)) return eskip::kOff;
  if (!g_rtThread) g_rtThread = GetCurrentThreadId();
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
  c_asked = 0, c_skipped = 0, c_unknownKey = 0, c_learnConflicts = 0, c_offEq = 0, c_offX4 = 0, c_offX32 = 0, c_offOther = 0;
}

// ---- worker tick (rt_measure.h TickOracle)------------------------------------------------------------------------
inline void Tick(bool on, bool due) {
  const bool was = g_on.exchange(on);
  g_gate.SetOn(on);
  if (on && !was) Log("empty skip: on (cascades c0-c2, region %.1f m / %.0f deg, learn %d)", kRegion.move,
                      kRegion.rot * 180.0 / kPi, kLearnMin);
  if (on) Install();
  g_hookLive = on && g_install.load() == 1;
  if (!on) return;
  static bool latchLogged = false;
  if (g_gate.Latched() && !latchLogged) {
    latchLogged = true;
    Log("empty skip: latched off (%s; cascade c%d bucket %u)", g_gate.LatchWhy(), g_gate.LatchPass(), g_gate.LatchBucket());
  }
  if (!due) return;
  {  // why chains were not armed, per cascade (cumulative)
    char w[512];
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
