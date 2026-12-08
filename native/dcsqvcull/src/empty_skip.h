// Empty terrain buckets: the decision core of the native skip (REVIEW-2 2026-12-07 §1.1, routes V1 + V2), ground
// shadow cascades c0-c2 first. Pure code: no D3D, no hooks, no DCS memory. The glue is empty_skip_live.h ([RtMeasure]
// EmptySkip, default 0).
//
// Route:
//   - worker: from the last captured chain of cascade p (its block list, the listed blocks' instance summaries, the
//     static tables, the camera constants) computes a REGION proof (empty_region.h): the buckets no camera inside the
//     region can fill. Publishes it (immutable, shared_ptr swap).
//   - render thread, when DCS starts cascade p's chain (its t9 / cb10 / cb11 uploads, before the Parse dispatch):
//     Gate::Arm checks the frame's camera is inside the proof's region, the frame's block list is a subset of the
//     proof's blocks with unchanged contents, the static tables are the proof's, nothing latched. Armed = the proof
//     holds for this chain.
//   - render thread, DCS's Instancer2 vt[8] asks InstanceManager2::hasInstances(v, sub) (vt[30], a pure bit read
//     [V edterrainGraphics41 0xa1f30]) before each sub: the hook answers "no" when Gate::Skip(pass, bucket) is true;
//     DCS then skips that sub's own work (technique, count / sub ints, args, drawIndirect = binders + FX Apply + IA +
//     draw) [V vt[8] 0xb4180: the loop at 0xb43d0 tests vt[30] first]. The item's prologue (instance-manager buffers,
//     type int, material texture) still runs.
//   - verify: every VerifyEvery-th frame each skipped (pass, bucket) is sampled: the glue copies the bucket's args entry
//     (InstanceCount, word 1) on the GPU at the point DCS would have drawn and reads it back frames later; a count > 0
//     latches the skip off for the session. The glue also copies the chain's real inputs (cb10 / cb11 / t9 as the GPU
//     saw them) and reports any difference from the CPU capture Arm used: latch too (empty-draws REPORT: CPU and GPU
//     inputs agreed in ~98.5 % of chains only).
//
// Exactness [what is proven and what is not]:
//   - the bucket is empty in this chain: proven (region proof, same conservative rule as empty_oracle.h, 0 false empty
//     on the 32 live dumps for every margin tried; tools\empty_region\empty_region_study.cpp), verified (sampled count),
//     latched on any failure.
//   - side effects of the skipped sub are NOT proven harmless: (a) the FX bytes it would have written (count, sub, the
//     buffer variable, its binders' parameters) stay as the previous sub left them: harmless only if every later sub
//     writes every byte its shader reads (REVIEW-2 V3, inclusion; not decidable offline); (b) its texture streaming
//     requests (DX11Shader slot 14 inside the binders) are not made: texture residency can differ later (pop-in). Both
//     change the picture in the worst case, so the lever is an OFF-by-default option until (a) is measured and (b) is
//     replayed (the recorder's RestoreRaw does both for skipped items).
//
// Glue: empty_skip_live.h (CPU inputs from DCS's uploads via empty_live.h's fast proof, the (manager, args offset) ->
// bucket map learnt from captured chains, the cascade from vb_spread.h's pass begin, InstanceManager2 vt[30], verify on
// the oracle's captured chains).
#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>
#include <algorithm>
#include "empty_region.h"

namespace eskip {

constexpr int kPasses = 3;  // cascades c0, c1, c2

// FNV-1a over bytes: signatures of lists and tables (worker and tests; the render thread compares numbers only).
inline uint64_t Sig(const void* p, size_t n, uint64_t h = 1469598103934665603ull) {
  const uint8_t* b = static_cast<const uint8_t*>(p);
  for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
  return h;
}

// One block's input to the proof: its t8 entry and its instance summaries; sig = its content signature (t8 entry +
// instance words) as the capture computed it when the block was fetched.
struct BlockIn {
  uint32_t id = 0;
  eoracle::Block blk{};
  std::vector<eoracle::Rec> recs;
  uint64_t sig = 0;
};

// An immutable proof for one cascade.
struct Proof {
  eoracle::Cam cam;
  eregion::Region g;
  std::vector<uint32_t> list;        // the chain's block list the proof was made from (fast path: same list)
  uint64_t listSig = 0;
  std::vector<uint32_t> blocks;      // sorted unique ids of the proved blocks
  std::vector<uint64_t> blockSig;    // parallel to blocks
  uint64_t tablesSig = 0;
  eoracle::Result res;               // possible buckets (res.all = nothing provable)
  uint64_t gen = 0;
  size_t Impossible(const std::vector<uint32_t>& buckets) const {
    size_t n = 0;
    for (uint32_t b : buckets) n += !res.Possible(b);
    return n;
  }
};

// Worker: the region proof over a chain's blocks. Missing summaries (a listed block not fetched) give no proof.
inline std::shared_ptr<const Proof> MakeProof(const eoracle::Tables& t, uint64_t tablesSig, const eoracle::Cam& cam,
                                              const eregion::Region& g, const std::vector<uint32_t>& list,
                                              const std::vector<BlockIn>& blocks, uint64_t gen) {
  auto p = std::make_shared<Proof>();
  p->cam = cam, p->g = g, p->list = list, p->listSig = Sig(list.data(), list.size() * 4), p->tablesSig = tablesSig, p->gen = gen;
  std::vector<const BlockIn*> byId;
  byId.reserve(blocks.size());
  for (const BlockIn& b : blocks) byId.push_back(&b);
  std::sort(byId.begin(), byId.end(), [](const BlockIn* a, const BlockIn* b) { return a->id < b->id; });
  for (uint32_t id : list) {
    auto it = std::lower_bound(byId.begin(), byId.end(), id, [](const BlockIn* a, uint32_t v) { return a->id < v; });
    if (it == byId.end() || (*it)->id != id) {
      p->res.all = true;  // a listed block without its instances: nothing provable
      return p;
    }
  }
  for (const BlockIn* b : byId) {
    if (!p->blocks.empty() && p->blocks.back() == b->id) continue;
    p->blocks.push_back(b->id), p->blockSig.push_back(b->sig);
    if (!b->blk.count) continue;
    for (const eoracle::Rec& r : b->recs) eregion::EvalRecRegion(t, cam, g, b->blk, r, p->res);
  }
  if (!p->res.parent.empty()) eoracle::CloseChildren(t, p->res);
  return p;
}

// Why a chain is not armed (counted per pass for the log line).
// v2 ([RtMeasure] EmptySkip2, empty_skip_live.h) adds the reasons from kStale on.
enum Why : int {
  kArmed = 0, kOff, kLatched, kNoProof, kNothingProven, kOutside, kTables, kListNew, kBlockChanged,
  kStale, kCover, kWritable, kR33, kNoReadback, kBusy, kWhyN
};
inline const char* WhyName(int w) {
  static const char* const k[kWhyN] = {"armed", "off", "latched", "no proof", "nothing proven", "camera outside region",
                                       "tables changed", "block not in proof", "block changed", "inputs not fresh",
                                       "write watch gap", "input GPU-writable", "cascade cache refresh",
                                       "no read-back room", "block cache busy"};
  return w >= 0 && w < kWhyN ? k[w] : "?";
}

// Render thread state (one instance; the worker only Publish-es).
class Gate {
 public:
  // worker
  void Publish(int pass, std::shared_ptr<const Proof> p) {
    if (pass < 0 || pass >= kPasses) return;
    std::lock_guard<std::mutex> l(mu_);
    pending_[pass] = std::move(p);
    fresh_[pass].store(true, std::memory_order_release);
  }
  // render thread: chain start of cascade `pass`. blockSig(id) = the capture's current signature of block id (0 =
  // unknown). Returns why (kArmed = Skip may answer true for this chain).
  template <class BlockSigFn>
  int Arm(int pass, const eoracle::Cam& now, const uint32_t* list, size_t n, uint64_t tablesSig, BlockSigFn blockSig) {
    if (pass < 0 || pass >= kPasses) return kNoProof;
    armed_[pass] = nullptr;
    int w = ArmWhy(pass, now, list, n, tablesSig, blockSig);
    if (w == kArmed) armed_[pass] = cur_[pass].get(), ++armedChains_[pass];
    ++why_[pass][w];
    return w;
  }
  void Disarm(int pass) {
    if (pass >= 0 && pass < kPasses) armed_[pass] = nullptr;
  }
  // render thread (v2): a chain of `pass` not armed for a reason found before Arm (counted like Arm's own reasons)
  void Refuse(int pass, int why) {
    if (pass < 0 || pass >= kPasses || why <= kArmed || why >= kWhyN) return;
    armed_[pass] = nullptr;
    ++why_[pass][why];
  }
  // render thread, per sub DCS is about to draw: true = answer "no instances" (DCS skips the sub).
  bool Skip(int pass, uint32_t bucket) {
    if (pass < 0 || pass >= kPasses || !armed_[pass] || latched_.load(std::memory_order_relaxed)) return false;
    if (armed_[pass]->res.Possible(bucket)) {
      ++kept_[pass];
      return false;
    }
    ++skipped_[pass];
    return true;
  }
  // verify (frame counter from the caller): true = sample this frame's skipped subs
  bool VerifyDue(uint64_t frame) const { return every_ > 0 && frame % static_cast<uint64_t>(every_) == 0; }
  // a sampled count came back: > 0 = a false empty (latch, keep the first reason)
  void OnCount(int pass, uint32_t bucket, uint32_t count) {
    verified_.fetch_add(1, std::memory_order_relaxed);
    if (count == 0) return;
    Latch(pass, bucket, "verify: a skipped bucket had instances");
  }
  // the chain's real inputs (GPU copies) differed from the CPU capture used by Arm
  void OnInputMismatch(int pass) { Latch(pass, 0xffffffffu, "verify: the GPU's chain inputs differ from the capture"); }
  // any thread (the worker's verify): Skip and Arm read the latch first, so the render thread's armed proofs need no
  // reset here
  void Latch(int pass, uint32_t bucket, const char* why) {
    std::lock_guard<std::mutex> l(mu_);
    if (latched_.load()) return;
    latchPass_ = pass, latchBucket_ = bucket, latchWhy_ = why;
    latched_.store(true);
  }
  void SetOn(bool on) { on_ = on; }
  void SetVerifyEvery(int n) { every_ = n; }
  bool Latched() const { return latched_.load(); }
  const char* LatchWhy() const { return latched_.load() ? latchWhy_ : ""; }
  int LatchPass() const { return latched_.load() ? latchPass_ : -1; }
  uint32_t LatchBucket() const { return latched_.load() ? latchBucket_ : 0; }
  uint64_t Skipped(int p) const { return skipped_[p]; }
  uint64_t Kept(int p) const { return kept_[p]; }
  uint64_t ArmedChains(int p) const { return armedChains_[p]; }
  uint64_t WhyCount(int p, int w) const { return why_[p][w]; }
  uint64_t Verified() const { return verified_.load(); }
  const Proof* Current(int p) const { return cur_[p].get(); }

 private:
  template <class BlockSigFn>
  int ArmWhy(int pass, const eoracle::Cam& now, const uint32_t* list, size_t n, uint64_t tablesSig, BlockSigFn blockSig) {
    if (!on_) return kOff;
    if (latched_.load(std::memory_order_relaxed)) return kLatched;
    if (fresh_[pass].exchange(false, std::memory_order_acq_rel)) {
      std::lock_guard<std::mutex> l(mu_);
      if (pending_[pass]) cur_[pass] = std::move(pending_[pass]);
    }
    const Proof* p = cur_[pass].get();
    if (!p) return kNoProof;
    if (p->res.all) return kNothingProven;
    if (p->tablesSig != tablesSig) return kTables;
    if (!eregion::Inside(p->cam, now, p->g)) return kOutside;
    // the list: same as the proof's (fast path) or every entry a proved block
    const bool same = n == p->list.size() && (n == 0 || memcmp(list, p->list.data(), n * 4) == 0);
    for (size_t i = 0; i < n; ++i) {
      size_t k;
      if (same) {
        k = static_cast<size_t>(std::lower_bound(p->blocks.begin(), p->blocks.end(), list[i]) - p->blocks.begin());
      } else {
        auto it = std::lower_bound(p->blocks.begin(), p->blocks.end(), list[i]);
        if (it == p->blocks.end() || *it != list[i]) return kListNew;
        k = static_cast<size_t>(it - p->blocks.begin());
      }
      const uint64_t s = blockSig(list[i]);
      if (!s || s != p->blockSig[k]) return kBlockChanged;
    }
    return kArmed;
  }

  bool on_ = false;
  int every_ = 30;
  std::mutex mu_;
  std::shared_ptr<const Proof> pending_[kPasses];
  std::atomic<bool> fresh_[kPasses] = {};
  std::shared_ptr<const Proof> cur_[kPasses];  // render thread
  const Proof* armed_[kPasses] = {};
  std::atomic<bool> latched_{false};
  int latchPass_ = -1;
  uint32_t latchBucket_ = 0;
  const char* latchWhy_ = "";
  uint64_t skipped_[kPasses] = {}, kept_[kPasses] = {}, armedChains_[kPasses] = {}, why_[kPasses][kWhyN] = {};
  std::atomic<uint64_t> verified_{0};
};

}  // namespace eskip
