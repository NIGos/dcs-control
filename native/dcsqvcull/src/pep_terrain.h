// Per-eye single pass, terrain stage (DCS Control 0.7; design docs/research/R152_per_eye_single_pass.md).
//
// The terrain-patch draws (surface5.0, splatmap5.1) of an eye's periphery main G-buffer pass are drawn ONCE for the
// periphery and the focus view (NVIDIA single-pass stereo with a full second position, per_eye_pass.h's clones); the
// focus pass then skips the same draws and composites the result. This header is the pure part (no D3D, no NvAPI):
//
//  - EyePlan: the per-eye state machine. Periphery: which draws also go to the focus, and into which focus slice
//    ("run"). Focus: which draws are skipped (deferred), when a slice is composited and when the deferred draws must
//    be replayed stock. Exact by construction: a focus run is composited only when its draws are, key for key and in
//    order, the draws that went into its slice; any other outcome replays what was deferred, so the focus pass
//    renders exactly as stock (a miss costs time, never pixels).
//  - The composite rule (CompositeOk): when "draw the run's draws over the target" equals "reduce the run's draws in a
//    cleared slice, then draw the slice over the target with the same depth-stencil and blend state". Checked on the
//    D3D11 state descriptions, by exhausting the 256 stencil values.
//  - The focus constants: what the merged draws read for the focus view must be the bytes DCS uploads for the focus
//    pass. Rows both views share are read from the periphery's buffers; per-view rows are predicted (the
//    view-projection rows exactly from the shared rows and four projection scalars, pep::BuildVpRows; the jittered
//    centres from a table of the jitter phases already seen; the rest from the last focus upload); the motion-vector
//    rows (cPerView gPrevFrameTransform, gTargetDims) are not needed: the motion vectors of a composited slice are
//    recomputed at the composite with DCS's real focus buffers from the interpolated world position the pixel-shader
//    clone stores (pep::PsPatchOpts::copyInput). VerifyFocus compares bytes, no tolerance.
//
// Nothing here is included by the module yet: the D3D11 part is pep_terrain_d3d.h, the offline proof
// tools/pep_exact/pep_exact.cpp, the tests test/pep_terrain_test.h.
#pragma once

#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <unordered_map>
#include <vector>

#include "per_eye_pass.h"  // pep::BuildVpRows, the DXBC walker (ReadRows)

namespace pept {

// ---------------------------------------------------------------------------
// Draw identities
// ---------------------------------------------------------------------------
// id: what the draw is from frame to frame (shaders, index buffer object and offset, the draw arguments, the vertex
// buffers the input layout reads). key: everything the draw reads in this frame except the four per-view constant
// buffers (b5, b7, b10, b11), the viewports and the targets: id + the bytes of every other constant buffer, every
// shader-resource view and sampler object, the depth-stencil / blend / rasterizer state objects, the stencil ref, the
// blend factor, the input layout and topology. Two draws of one frame with equal keys produce the same fragments for
// the same view constants.
struct DrawRef {
  uint64_t id = 0, key = 0;
  uint32_t prims = 0;  // triangles: picks the runs worth a slice
  uint32_t state = 0;  // the composite state (depth-stencil + ref + blend) as a small id; draws of a slice share it
};

inline uint64_t Mix(uint64_t h, uint64_t v) {  // FNV-1a over the 8 bytes, then a final avalanche in Finish
  for (int i = 0; i < 8; ++i) h = (h ^ ((v >> (8 * i)) & 0xff)) * 0x100000001b3ull;
  return h;
}
inline uint64_t MixBytes(uint64_t h, const void* p, size_t n) {
  const uint8_t* b = static_cast<const uint8_t*>(p);
  for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 0x100000001b3ull;
  return h;
}
constexpr uint64_t kHashSeed = 0xcbf29ce484222325ull;

// ---------------------------------------------------------------------------
// The per-eye plan
// ---------------------------------------------------------------------------
constexpr int kMaxSlices = 2;  // focus runs merged per eye (each its own array slice: RT index offset 1, 2)

enum Why : int {  // why a focus run was not composited (counters)
  kWhyNone = 0,
  kWhyConsts,      // the focus constants differ from what the slice was drawn with
  kWhyNoSlice,     // the run's first draw opens no slice (not predicted, or its slice already used)
  kWhyMismatch,    // a draw of the run differs from the slice's draw at that position
  kWhyShort,       // the run ended before the slice's last draw
  kWhyCount
};
inline const char* WhyName(int w) {
  static const char* const n[kWhyCount] = {"composited", "constants", "no slice", "mismatch", "run ended early"};
  return w >= 0 && w < kWhyCount ? n[w] : "?";
}

// What happens before the focus draw that was just reported (in this order): replay the deferred draws, then
// composite slice `composite` (1..kMaxSlices, 0 none). Then the draw itself is deferred (skipped now) or passed.
struct FocusAct {
  uint32_t replay = 0;  // deferred draws to issue stock now, oldest first
  int composite = 0;
  bool defer = false;
};

struct EyeStats {
  uint64_t periphDraws = 0, periphMerged = 0, periphMergedPrims = 0;
  uint64_t focusRuns = 0, focusRunsComposited = 0, focusDrawsSkipped = 0, focusPrimsSkipped = 0, replayed = 0;
  uint64_t slicesWasted = 0;  // a slice was drawn but never composited
  uint64_t why[kWhyCount] = {};
};

class EyePlan {
 public:
  // ---- periphery main pass
  void BeginPeriph() {
    for (auto& s : slices_) s.keys.clear(), s.used = false, s.state = 0, s.stateSet = false;
    runOf_.clear();
    for (int k = 0; k < static_cast<int>(pred_.size()) && k < kMaxSlices; ++k)
      for (uint64_t id : pred_[k]) {
        auto it = runOf_.find(id);
        if (it == runOf_.end()) runOf_.emplace(id, k + 1);
        else it->second = -1;  // an id twice in the prediction: ambiguous, never merged
      }
  }
  // 0: the draw renders the periphery only (stock). k >= 1: also the focus, into slice k.
  int PeriphDraw(const DrawRef& d, bool mergeable) {
    ++stats_.periphDraws;
    if (!mergeable) return 0;
    auto it = runOf_.find(d.id);
    if (it == runOf_.end() || it->second <= 0) return 0;
    Slice& s = slices_[it->second - 1];
    if (s.stateSet && s.state != d.state) return 0;  // one composite state per slice
    s.state = d.state, s.stateSet = true;
    s.keys.push_back(d.key);
    ++stats_.periphMerged, stats_.periphMergedPrims += d.prims;
    return it->second;
  }
  uint32_t SliceDraws(int k) const { return k >= 1 && k <= kMaxSlices ? static_cast<uint32_t>(slices_[k - 1].keys.size()) : 0u; }
  uint32_t SliceState(int k) const { return k >= 1 && k <= kMaxSlices ? slices_[k - 1].state : 0u; }

  // ---- focus main pass of the same eye
  // constantsOk: VerifyFocus passed (the merged draws read for the focus exactly what DCS uploaded).
  void BeginFocus(bool constantsOk) {
    constsOk_ = constantsOk;
    inRun_ = false, runSlice_ = 0, runPos_ = 0, deferred_ = 0, deferredPrims_ = 0;
    seen_.clear();
    cur_.clear(), curPrims_ = 0;
  }
  FocusAct FocusDraw(const DrawRef& d, bool mergeable) {
    FocusAct a;
    if (!mergeable) {
      a = Close();
      return a;
    }
    if (!inRun_) {  // a run starts: the slice whose first draw this is, if any
      inRun_ = true, runSlice_ = 0, runPos_ = 0, deferred_ = 0, deferredPrims_ = 0;
      cur_.clear(), curPrims_ = 0;
      ++stats_.focusRuns;
      if (!constsOk_) {
        runWhy_ = kWhyConsts;
      } else {
        runWhy_ = kWhyNoSlice;
        for (int k = 0; k < kMaxSlices; ++k)
          if (!slices_[k].used && !slices_[k].keys.empty() && slices_[k].keys[0] == d.key) {
            runSlice_ = k + 1, runWhy_ = kWhyNone;
            break;
          }
      }
    }
    cur_.push_back(d.id), curPrims_ += d.prims;
    if (runSlice_) {
      Slice& s = slices_[runSlice_ - 1];
      if (runPos_ < s.keys.size() && s.keys[runPos_] == d.key) {
        ++runPos_, ++deferred_, deferredPrims_ += d.prims;
        a.defer = true;
        return a;
      }
      if (runPos_ == s.keys.size()) {  // the slice is complete: composite it, the rest of the run is stock
        a.composite = Composite();
      } else {  // a different draw: everything deferred goes out stock, then this draw
        a.replay = Replay(kWhyMismatch);
      }
      runSlice_ = 0;
    }
    return a;
  }
  // Any work in the focus pass that is not a mergeable draw (another draw, a clear, a target or viewport change, a
  // copy, a dispatch, the pass end): the open run closes first.
  FocusAct FocusOther() { return Close(); }
  void EndFocus() {
    Close();
    for (auto& s : slices_)
      if (!s.keys.empty() && !s.used) ++stats_.slicesWasted;
    // The next frame's prediction: this frame's focus runs, the kMaxSlices with the most triangles, in pass order.
    std::vector<size_t> order(seen_.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return seen_[a].prims > seen_[b].prims; });
    if (order.size() > static_cast<size_t>(kMaxSlices)) order.resize(kMaxSlices);
    std::sort(order.begin(), order.end());
    pred_.clear();
    for (size_t i : order) pred_.push_back(seen_[i].ids);
  }
  // No focus pass this frame for the eye (F10, a missing view): nothing is predicted next frame.
  void Forget() { pred_.clear(); }

  const EyeStats& Stats() const { return stats_; }
  void ResetStats() { stats_ = EyeStats(); }
  const std::vector<std::vector<uint64_t>>& Prediction() const { return pred_; }

 private:
  struct Slice {
    std::vector<uint64_t> keys;
    uint32_t state = 0;
    bool stateSet = false, used = false;
  };
  struct Run {
    std::vector<uint64_t> ids;
    uint64_t prims = 0;
  };
  int Composite() {
    slices_[runSlice_ - 1].used = true;
    ++stats_.focusRunsComposited, ++stats_.why[kWhyNone];
    stats_.focusDrawsSkipped += deferred_, stats_.focusPrimsSkipped += deferredPrims_;
    const int k = runSlice_;
    deferred_ = 0, deferredPrims_ = 0;
    return k;
  }
  uint32_t Replay(int why) {
    const uint32_t n = deferred_;
    stats_.replayed += n, ++stats_.why[why];
    deferred_ = 0, deferredPrims_ = 0;
    return n;
  }
  FocusAct Close() {
    FocusAct a;
    if (!inRun_) return a;
    inRun_ = false;
    if (runSlice_) {
      if (runPos_ == slices_[runSlice_ - 1].keys.size()) a.composite = Composite();
      else a.replay = Replay(kWhyShort);
      runSlice_ = 0;
    } else if (deferred_ == 0 && runWhy_ != kWhyNone) {
      ++stats_.why[runWhy_];
    }
    seen_.push_back({cur_, curPrims_});
    cur_.clear(), curPrims_ = 0;
    return a;
  }

  Slice slices_[kMaxSlices];
  std::unordered_map<uint64_t, int> runOf_;
  std::vector<std::vector<uint64_t>> pred_;
  std::vector<Run> seen_;
  std::vector<uint64_t> cur_;
  uint64_t curPrims_ = 0;
  bool constsOk_ = false, inRun_ = false;
  int runSlice_ = 0, runWhy_ = kWhyNone;
  size_t runPos_ = 0;
  uint32_t deferred_ = 0;
  uint64_t deferredPrims_ = 0;
  EyeStats stats_;
};

// ---------------------------------------------------------------------------
// The composite rule
// ---------------------------------------------------------------------------
// Plain copies of the D3D11 enums and descriptions this rule needs (no d3d11.h here; pep_terrain_d3d.h converts).
enum Cmp : int { kNever = 1, kLess, kEqual, kLessEqual, kGreater, kNotEqual, kGreaterEqual, kAlways };
enum StOp : int { kKeep = 1, kZero, kReplace, kIncrSat, kDecrSat, kInvert, kIncr, kDecr };
struct StencilFace {
  int fail = kKeep, depthFail = kKeep, pass = kKeep, func = kAlways;
};
struct DepthStencil {
  bool depth = true, depthWrite = true;
  int depthFunc = kGreaterEqual;
  bool stencil = false;
  uint8_t readMask = 0xff, writeMask = 0xff;
  StencilFace front, back;
};
struct Blend {
  bool alphaToCoverage = false, anyBlendOrLogic = false;
  uint32_t sampleMask = 0xffffffffu;
};

inline bool CmpTrue(int f, uint32_t a, uint32_t b) {
  switch (f) {
    case kNever: return false;
    case kLess: return a < b;
    case kEqual: return a == b;
    case kLessEqual: return a <= b;
    case kGreater: return a > b;
    case kNotEqual: return a != b;
    case kGreaterEqual: return a >= b;
    case kAlways: return true;
  }
  return false;
}
inline int StencilAfter(int op, uint32_t v, uint8_t ref) {  // -1: an op this rule does not accept
  switch (op) {
    case kKeep: return static_cast<int>(v);
    case kZero: return 0;
    case kReplace: return ref;
  }
  return -1;
}

enum CompositeWhy : int {
  kCoOk = 0,
  kCoDepth,        // no depth test, no depth write, or a function other than <, <=, >, >=
  kCoBlend,        // blending / logic op / alpha to coverage / a partial sample mask
  kCoStencilOps,   // a stencil fail / depth-fail op other than KEEP, a pass op other than KEEP / ZERO / REPLACE
  kCoStencilTest,  // a fragment's own stencil write can change the stencil test of a later fragment of the run
  kCoNoClear,      // no stencil value passes the test (the slice could not be cleared to "pass")
  kCoCount
};
inline const char* CompositeWhyName(int w) {
  static const char* const n[kCoCount] = {"ok", "depth", "blend", "stencil ops", "stencil test", "stencil clear"};
  return w >= 0 && w < kCoCount ? n[w] : "?";
}
// Draws D1..Dn of a run, drawn in order over a target T, equal "D1..Dn drawn in order into a slice whose depth is
// cleared to the far value and whose stencil is cleared to a value every fragment passes, then one full-screen
// fragment per covered slice texel, with the slice's depth (SV_Depth) and colours, drawn over T with the SAME depth-
// stencil state, stencil ref and blend state" when:
//  - opaque: no blending, no logic op, no alpha to coverage, a full sample mask (the slice keeps the winner's
//    colours; write masks are the same state in both);
//  - a depth test (<, <=, >, >=) with depth write: per texel the stock result is the fragment with the extreme depth
//    (ties: the later one for <= / >=, the earlier for < / >), which is what the slice keeps, and the slice's
//    fragment passes over T exactly when one of the run's fragments would have;
//  - stencil (if on): fail and depth-fail ops KEEP, pass op KEEP / ZERO / REPLACE (idempotent: n fragments write what
//    one writes), and a texel's test result never changes by the run's own writes (every value that passes still
//    passes after its own write), so the test is a property of the texel's value in T, applied once at the composite.
// sliceStencil: a clear value that passes the test (the slice draws then keep every fragment's depth).
inline int CompositeOk(const DepthStencil& d, const Blend& b, uint8_t ref, uint8_t* sliceStencil) {
  if (b.alphaToCoverage || b.anyBlendOrLogic || b.sampleMask != 0xffffffffu) return kCoBlend;
  if (!d.depth || !d.depthWrite) return kCoDepth;
  if (d.depthFunc != kLess && d.depthFunc != kLessEqual && d.depthFunc != kGreater && d.depthFunc != kGreaterEqual)
    return kCoDepth;
  if (sliceStencil) *sliceStencil = 0;
  if (!d.stencil) return kCoOk;
  const StencilFace* faces[2] = {&d.front, &d.back};
  for (const StencilFace* f : faces)
    if (f->fail != kKeep || f->depthFail != kKeep || (f->pass != kKeep && f->pass != kZero && f->pass != kReplace))
      return kCoStencilOps;
  int clear = -1;
  for (uint32_t v = 0; v < 256; ++v) {
    bool passAll = true;
    for (const StencilFace* f : faces) {
      const bool pass = CmpTrue(f->func, ref & d.readMask, v & d.readMask);
      passAll = passAll && pass;
      if (!pass) continue;
      const int w = StencilAfter(f->pass, v, ref);
      const uint32_t nv = (v & ~d.writeMask) | (static_cast<uint32_t>(w) & d.writeMask);
      for (const StencilFace* g : faces)  // the next fragment may face either way
        if (!CmpTrue(g->func, ref & d.readMask, nv & d.readMask) && CmpTrue(g->func, ref & d.readMask, v & d.readMask))
          return kCoStencilTest;
      if (!CmpTrue(f->func, ref & d.readMask, nv & d.readMask)) return kCoStencilTest;
    }
    if (passAll && clear < 0) clear = static_cast<int>(v);
  }
  if (clear < 0) return kCoNoClear;
  if (sliceStencil) *sliceStencil = static_cast<uint8_t>(clear);
  return kCoOk;
}

// ---------------------------------------------------------------------------
// The focus constants
// ---------------------------------------------------------------------------
// A constant-buffer row the merged shaders read, and where its focus value comes from.
enum RowSrc : uint8_t {
  kRowShared = 0,  // read from the periphery's buffer: must equal the focus upload
  kRowVp,          // TerrainContext 20 / 21: pep::BuildVpRows from the periphery's rows 0-2 and the focus scalars
  kRowLast,        // the last focus upload (render size, target dims, mip bias, the projection rows 16 / 17)
  kRowDeferred     // motion-vector inputs: recomputed at the composite with the focus pass's own buffers
};
constexpr uint32_t kSlots = 14;
constexpr uint32_t kMaxRows = 160;  // cPerView has 151 rows, the TerrainContext 136, SharedParams 80
struct RowPlan {
  uint8_t read[kSlots][kMaxRows] = {};  // 1: some merged shader reads the row (per_eye_pass.h, ReadRows)
  uint8_t src[kSlots][kMaxRows] = {};   // RowSrc
};
// The per-view constant buffers of one view as DCS uploaded them (bytes; null / 0 if not seen).
struct ViewBufs {
  const uint8_t* b[kSlots] = {};
  uint32_t n[kSlots] = {};
  const uint8_t* Row(uint32_t slot, uint32_t row) const {
    return slot < kSlots && b[slot] && 16ull * row + 16 <= n[slot] ? b[slot] + 16 * row : nullptr;
  }
};

// The DLSS jitter moves the projection centre by the same pixels in both views of an eye, but the focus centre's
// float form is not a closed formula of the periphery's (the y axis, design 4.2). The table pairs the periphery's
// jittered centre (bits of rows 16.z / 17.z) with the focus's seen with it; a jitter sequence repeats, so with a fixed
// gaze every phase hits after one period. A moving gaze misses (the focus renders stock). A focus centre change
// clears the table (the gaze moved): new phases are learnt again.
class JitterTable {
 public:
  bool Find(uint64_t periphCentre, uint64_t* focusCentre) const {
    for (const E& e : e_)
      if (e.p == periphCentre) return *focusCentre = e.f, true;
    return false;
  }
  void Learn(uint64_t periphCentre, uint64_t focusCentre, uint64_t focusUnjitteredKey) {
    if (focusUnjitteredKey != base_) e_.clear(), base_ = focusUnjitteredKey;
    for (E& e : e_)
      if (e.p == periphCentre) return void(e.f = focusCentre);
    if (e_.size() >= 64) e_.erase(e_.begin());
    e_.push_back({periphCentre, focusCentre});
  }
  size_t Size() const { return e_.size(); }

 private:
  struct E {
    uint64_t p, f;
  };
  std::vector<E> e_;
  uint64_t base_ = 0;
};
inline uint64_t CentreBits(const uint8_t* tc) {  // TerrainContext rows 16.z, 17.z (the projection centres)
  uint32_t cx, cy;
  memcpy(&cx, tc + 16 * 16 + 8, 4);
  memcpy(&cy, tc + 16 * 17 + 8, 4);
  return static_cast<uint64_t>(cx) | static_cast<uint64_t>(cy) << 32;
}

constexpr uint32_t kTcSlot = 11, kPerViewSlot = 7, kSharedSlot = 10;

// The focus buffers the merged draws read, built at the periphery pass: every slot starts as the periphery's bytes
// (shared rows), per-view rows replaced by their source. focusCentre: the jitter table's answer (CentreBits form).
// False when a needed source is missing (no focus seen yet, a buffer of another size).
inline bool PredictFocus(const RowPlan& plan, const ViewBufs& periph, const ViewBufs& focusLast, uint64_t focusCentre,
                         std::vector<uint8_t> out[kSlots]) {
  for (uint32_t s = 0; s < kSlots; ++s) {
    out[s].clear();
    bool any = false;
    for (uint32_t r = 0; r < kMaxRows && !any; ++r) any = plan.read[s][r] != 0;
    if (!any) continue;
    if (!periph.b[s] || !focusLast.b[s] || periph.n[s] != focusLast.n[s]) return false;
    out[s].assign(periph.b[s], periph.b[s] + periph.n[s]);
    for (uint32_t r = 0; r < kMaxRows; ++r) {
      if (!plan.read[s][r] || plan.src[s][r] == kRowShared || plan.src[s][r] == kRowVp) continue;
      const uint8_t* src = focusLast.Row(s, r);
      if (!src || 16ull * r + 16 > out[s].size()) return false;
      memcpy(&out[s][16ull * r], src, 16);
    }
  }
  // The view-projection rows: float(float(s * V) + float(c * W)) of the periphery's rows 0-2 (shared by both views of
  // an eye) with the focus's scalars (16.x, 17.y last seen; the centres from the jitter table).
  bool vp = false;
  for (uint32_t r = 0; r < kMaxRows; ++r) vp = vp || (plan.read[kTcSlot][r] && plan.src[kTcSlot][r] == kRowVp);
  if (vp) {
    const uint8_t* tl = focusLast.b[kTcSlot];
    if (!tl || out[kTcSlot].size() < 16 * 22) return false;
    pep::FocusP p;
    memcpy(&p.sx, tl + 16 * 16, 4);
    memcpy(&p.sy, tl + 16 * 17 + 4, 4);
    const uint32_t cx = static_cast<uint32_t>(focusCentre), cy = static_cast<uint32_t>(focusCentre >> 32);
    memcpy(&p.cx, &cx, 4);
    memcpy(&p.cy, &cy, 4);
    float rows[3][4], x[4], y[4];
    memcpy(rows, periph.b[kTcSlot], 48);
    pep::BuildVpRows(rows[0], rows[1], rows[2], p, x, y);
    memcpy(&out[kTcSlot][16 * 20], x, 16);
    memcpy(&out[kTcSlot][16 * 21], y, 16);
    // rows 16 / 17 as the focus has them (the centres included), when read
    if (plan.read[kTcSlot][16]) memcpy(&out[kTcSlot][16 * 16 + 8], &cx, 4);
    if (plan.read[kTcSlot][17]) memcpy(&out[kTcSlot][16 * 17 + 8], &cy, 4);
  }
  return true;
}
// 0 = every row the merged draws read for the focus (deferred rows excepted) is the focus upload's, byte for byte;
// else 1 + slot * 1000 + row of the first difference (logged).
inline int VerifyFocus(const RowPlan& plan, const std::vector<uint8_t> used[kSlots], const ViewBufs& focus) {
  for (uint32_t s = 0; s < kSlots; ++s)
    for (uint32_t r = 0; r < kMaxRows; ++r) {
      if (!plan.read[s][r] || plan.src[s][r] == kRowDeferred) continue;
      const uint8_t* f = focus.Row(s, r);
      if (!f || 16ull * r + 16 > used[s].size() || memcmp(f, &used[s][16ull * r], 16) != 0)
        return 1 + static_cast<int>(s * 1000 + r);
    }
  return 0;
}

// ---------------------------------------------------------------------------
// Shader facts the plan needs (DXBC, read-only)
// ---------------------------------------------------------------------------
// Rows of constant-buffer slot `slot` a shader may read: immediate rows, and for an indexed read every row from its
// base to the declared size (a D3D11 read past the declaration returns 0, never another row). False: not parsed.
inline bool ReadRows(const uint8_t* blob, size_t size, uint32_t slot, uint8_t rows[kMaxRows]) {
  std::vector<pep::Chunk> ch;
  if (!pep::ParseContainer(blob, size, ch)) return false;
  int shex = -1;
  for (size_t i = 0; i < ch.size(); ++i)
    if (ch[i].fourcc == pep::FourCc('S', 'H', 'D', 'R') || ch[i].fourcc == pep::FourCc('S', 'H', 'E', 'X')) shex = static_cast<int>(i);
  if (shex < 0) return false;
  pep::Code c;
  const uint32_t program = pep::Rd32(blob + ch[shex].off) >> 16;
  if (pep::ReadCode(blob + ch[shex].off, ch[shex].size, c, program) != pep::kPwOk) return false;
  uint32_t declared = 0;
  for (size_t k = 0; k < c.ins.size(); ++k) {
    const pep::Ins& i = c.ins[k];
    const uint32_t* t = c.tok.data() + i.pos;
    if (i.op == pep::kOpCustomData || (pep::IsDeclaration(i.op) && i.op != pep::kOpDclConstantBuffer)) continue;
    pep::Opnd o;
    for (uint32_t p = i.first; p < i.len; p += o.len) {
      if (!pep::DecodeOperand(t + p, i.len - p, o)) return false;
      if (o.type != pep::kOtConstantBuffer || o.dim != 2 || o.rep[0] != 0 || t[p + o.imm[0]] != slot) continue;
      if (i.op == pep::kOpDclConstantBuffer) {
        declared = t[p + o.imm[1]];
        break;
      }
      if (o.rep[1] == 0) {
        const uint32_t r = t[p + o.imm[1]];
        if (r < kMaxRows) rows[r] = 1;
      } else {
        const uint32_t base = o.rep[1] == 3 ? t[p + o.imm[1]] : 0;  // immediate + relative, or relative only
        for (uint32_t r = base; r < kMaxRows && (declared == 0 || r < declared); ++r) rows[r] = 1;
      }
    }
  }
  return true;
}

// The motion vectors of DCS's G-buffer pixel shaders (2.9.31, every terrain-family shader of the census): the clip
// position c = (v_k . TerrainContext[20..23]) of an input v_k (the interpolated world position), then
//   prev = (c . cPerView[32], c . cPerView[33]) / (c . cPerView[35]); cur = c.xy / c.w;
//   mv = ((prev - cur) * 0.5) * float2(cPerView[106].xy); o_m.xy = mv * (1, -1).
// MvShape finds v_k (the input of the dp4 with row 20) and o_m (the output written by a mul with the literal
// (1, -1)); the composite recomputes o_m.xy from the stored v_k with the focus's real buffers (pep_terrain_d3d.h),
// and the offline harness proves the recomputation bit-equal to each shader's own (tools/pep_exact). False: another
// shape (that pixel shader is never merged).
struct MvShape {
  int input = -1, output = -1;
};
inline bool FindMvShape(const uint8_t* blob, size_t size, MvShape* out) {
  std::vector<pep::Chunk> ch;
  if (!pep::ParseContainer(blob, size, ch)) return false;
  int shex = -1;
  for (size_t i = 0; i < ch.size(); ++i)
    if (ch[i].fourcc == pep::FourCc('S', 'H', 'D', 'R') || ch[i].fourcc == pep::FourCc('S', 'H', 'E', 'X')) shex = static_cast<int>(i);
  if (shex < 0) return false;
  pep::Code c;
  if (pep::ReadCode(blob + ch[shex].off, ch[shex].size, c, 0) != pep::kPwOk) return false;
  MvShape m;
  int inputs = 0, outputs = 0, rows35 = 0, rows106 = 0;
  for (size_t k = c.firstCode; k < c.ins.size(); ++k) {
    const pep::Ins& i = c.ins[k];
    const uint32_t* t = c.tok.data() + i.pos;
    std::vector<pep::Opnd> ops;
    std::vector<uint32_t> at;
    pep::Opnd o;
    for (uint32_t p = i.first; p < i.len; p += o.len) {
      if (!pep::DecodeOperand(t + p, i.len - p, o)) return false;
      ops.push_back(o), at.push_back(p);
    }
    auto isCb = [&](size_t j, uint32_t slot, uint32_t row) {
      return ops[j].type == pep::kOtConstantBuffer && ops[j].dim == 2 && ops[j].rep[0] == 0 && ops[j].rep[1] == 0 &&
             t[at[j] + ops[j].imm[0]] == slot && t[at[j] + ops[j].imm[1]] == row;
    };
    if (i.op == 17 /*dp4*/ && ops.size() == 3) {
      if (isCb(2, kTcSlot, 20) && ops[1].type == pep::kOtInput && ops[1].dim == 1 && ops[1].rep[0] == 0)
        m.input = static_cast<int>(t[at[1] + ops[1].imm[0]]), ++inputs;
      if (isCb(2, kPerViewSlot, 35)) ++rows35;
    }
    if (i.op == 0x56 /*utof*/ && ops.size() == 2 && isCb(1, kPerViewSlot, 106)) ++rows106;
    if (i.op == 56 /*mul*/ && ops.size() == 3 && ops[0].type == pep::kOtOutput && ops[2].type == pep::kOtImm32 &&
        ops[2].ncomp == 2) {
      float l[2];
      memcpy(l, t + at[2] + ops[2].len - 4, 8);
      if (l[0] == 1.0f && l[1] == -1.0f) m.output = static_cast<int>(t[at[0] + ops[0].imm[0]]), ++outputs;
    }
  }
  if (inputs != 1 || outputs != 1 || rows35 != 1 || rows106 != 1) return false;
  *out = m;
  return true;
}

}  // namespace pept
