// Compute cull of the periphery terrain, step one: the observer ([D3D] ComputeCull=1, default 0, live; measure only).
// Design: notes/compute-cull.md. Nothing DCS draws changes: every call is forwarded as it came, unless the lever
// (compute_cull_lever.h, ComputeCull=2 or 3) hangs on it (g_ops): it uses the window, the pool and the verdicts, and may draw in DCS's place.
//
// What it does. Around DCS's GBufferPass (gb_batch.h g_obs3) a window opens on DCS's context table. Four calls are
// noted: UpdateSubresource, VSSetShaderResources, IASetIndexBuffer, DrawIndexed. The first draw tells the view by its
// depth texture (terrain_items.h ViewMap); a window that is not a periphery view closes there, any other one behind
// the surface: after kForeignClose other draws in a row or kListsAfter command lists in a row, or at the pass end.
//
// What DCS does (key smoke 2026-12-15, and the recorded frames): a view has up to three G-buffer executions (in the
// cockpit: the cockpit, the world, the rest), and the recorder (gb_rec.h) may execute command lists BEFORE the terrain's
// draws; without it DCS's own model draws lead. So neither ends the window before the surface, and executions without surface
// are left alone: only those that had some (g_hot) get a window, all of them on deep and learning frames.
//
// A surface draw, by structure only (no shader name or hash): t0 and t1 structured with stride 36, R32 indices from
// offset 0, the whole IMMUTABLE index buffer, start and base 0, a b0 of 176 bytes whose two matrices only translate.
// Every surface shader has its own b0 buffer and their draws alternate: the bound one is read at each draw (BoundB0).
// One shader draws most of the triangles, in one run of about 140 draws; hundreds of small draws of the others follow. The run
// is what the lever is for, and what its price was set for: the window ends behind it. Its b0 tells it (g_mainCb, learnt on
// deep frames; until then any surface draw counts).
//
// The rest of what the cull takes for granted is read from d3d11 (ReadState): at the first draw of the main run, again after
// any other draw or command list, and on deep frames at every draw of the run. A state the cull cannot serve makes the draw
// stock (kState); one that changed between two reads the lever would not make is counted as moved: it must never happen.
//
// What it answers (the lines: Format below; rule and reader: docs/MEASUREMENTS.md, Retest queue):
//   cost       the render thread's own time per frame, on every kTimeEvery-th frame, timed around every note, window
//              start and end; the timer's floor is taken off and kCallTicks per forwarded call put on. Heavy frames
//              (kHeavyTris surface triangles in both periphery views) are kept apart.
//   coverage   on every kDeepEvery-th frame the window stays open to the pass end, back in after every command list, and
//              every draw's vertex shader is read: all triangles drawn with a surface shader are the denominator, also
//              those the rules refuse. The numerator is what the lever could have changed: known patch, expected,
//              boxes ready, within the memory cap, before the point where a normal window closes.
//   pool       the bookkeeping the lever would do: patches keyed by index buffer and both views, one destruction
//              notice per object, two frames before a patch enters, kFillTris a frame, the memory cap, eviction.
//   shadow     one draw per window is checked against d3d11's getters (b0, t0, t1, index buffer).
//   writes     vertex buffers are DEFAULT: every kAuditMs one pooled buffer is copied, hashed on the worker and compared
//              with its earlier hash.
//
// The two focus views ([D3D] ComputeCullFocus, default 0; only with the lever): g_views 4 instead of 2, taken over at a frame's start. They get the
// same window, pool, rules and verdicts; what the lines say of the periphery (coverage, heavy frames, seen_tris) stays the periphery's.
//
// Table rules. An entry is taken only when it holds d3d11's own code. The billboard spread's setter hooks
// (early_shaders.h R_VsSrv / R_IaIb) and fixation depth's upload hook stay where they are and call the notes. The upload
// capture of the empty items (asub_grid.h H_TpUpdate, in at every pass with [D3D] EmptyItemSkip): ours goes over it. Anything
// else in a slot: the window is refused ("taken"). The table is settled first, as every arm of this payload does. An entry
// is given back only where it is still ours; a lost one is counted. d3d11 rewriting its own entries: KeepEntries. A hook of ours met outside a window forwards.
// Submit thread, a timing session on the table, a D3D proxy: no window.
// Included once from main.cpp inside its anonymous namespace, after terrain_items.h.
#pragma once
#include <emmintrin.h>

namespace ccull {

using Ctx = ID3D11DeviceContext;
using Srv = ID3D11ShaderResourceView;

constexpr uint32_t kCamRows = 49;  // what the surface shader reads of b11, the longer of the two (make_scene.py: 784 bytes)
constexpr uint32_t kCbBytes = 176, kStride = 36, kMinTris = 1024;
constexpr int kForeignClose = 4, kListsBefore = 64, kListsAfter = 2;  // the recorder: up to 20 lists an execution
constexpr int kMaxExec = 32;        // G-buffer executions of a frame told apart by their number
constexpr uint64_t kLearnEvery = 8;  // without a surface execution: every execution is looked at this often (frames)
constexpr uint64_t kTimeEvery = 16, kDeepEvery = 64, kWasteEvery = 16;
constexpr uint32_t kFillTris = 1000000, kHeavyTris = 4000000;
constexpr int kViews = 4;            // ViewMap's: 0 / 1 the periphery (left, right), 2 / 3 the focus; view ^ 1 is the other eye
constexpr uint64_t kCapBytes = 192ull << 20, kEvictFrames = 600;
constexpr ULONGLONG kAuditMs = 2000;
constexpr uint32_t kAuditMaxBytes = 8u << 20;

// What a pair of clock reads around a piece of work adds to it, on average (smoke 2026-12-16). Not the smallest pair: on this
// PC's CPU the counter moves in steps of 46-47 ticks (10 ns), a quarter of all back-to-back pairs read 1 tick, so the smallest
// is 0.2 ns and took nothing off (0.052 ms read where about 0.040 was spent). Sums over many pieces need the mean (7.4 ns there).
// Its own copy (the 12-16 fix of terrain_items.h TimerFloorTicks is not on this line; that header belongs to the terrain items
// work): the two give the same number once both have it.
constexpr size_t kFloorPairs = 2000;
constexpr double kFloorMin = 8, kFloorMax = 400;  // ticks: no x86 reads its clock twice in less; more is a disturbed run
// One batch: the mean without the pairs that were interrupted; 0 = impossible.
inline double FloorOf(std::vector<uint64_t>& v) {
  if (v.empty()) return 0;
  std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
  const uint64_t cut = std::max<uint64_t>(v[v.size() / 2], 1) * 5;
  double sum = 0;
  size_t n = 0;
  for (uint64_t x : v)
    if (x <= cut) sum += static_cast<double>(x), ++n;
  const double m = sum / static_cast<double>(n);
  return m >= kFloorMin && m <= kFloorMax ? m : 0;
}
inline void FloorPairs(std::vector<uint64_t>& v) {
  volatile int sink = 0;
  for (size_t i = 0; i < v.size(); ++i) {
    for (size_t k = 0; k < i % 13; ++k) sink = sink + 1;  // not always at the same point of the counter's step
    const uint64_t a = __rdtsc();
    const uint64_t b = __rdtsc();
    v[i] = b - a;
  }
}
void (*g_floorPairs)(std::vector<uint64_t>&) = &FloorPairs;  // the tests plant their own
constexpr const char* kNoFloor = "the timer floor cannot be measured (impossible readings): nothing timed";
// The middle one of five possible batches, impossible ones repeated; 0 after 25 batches: the caller must refuse (kNoFloor).
double TimerFloorTicks() {
  std::vector<uint64_t> v(kFloorPairs);
  double ok[5];
  int n = 0;
  for (int i = 0; i < 25 && n < 5; ++i) {
    g_floorPairs(v);
    if (const double m = FloorOf(v)) ok[n++] = m;
  }
  if (n < 5) return 0;
  std::sort(ok, ok + 5);
  return ok[2];
}

// ---------------------------------------------------------------------------
// Pure: the surface's constants, the pool (offline tested)
// ---------------------------------------------------------------------------
struct Key {
  const void* ib = nullptr;
  const void* t0 = nullptr;
  const void* t1 = nullptr;
  bool operator==(const Key& o) const { return ib == o.ib && t0 == o.t0 && t1 == o.t1; }
};
struct KeyHash {
  size_t operator()(const Key& k) const {
    uint64_t h = reinterpret_cast<uintptr_t>(k.ib) * 0x9E3779B97F4A7C15ull;
    h ^= (reinterpret_cast<uintptr_t>(k.t0) >> 4) * 0xC2B2AE3D27D4EB4Full + (h >> 29);
    h ^= (reinterpret_cast<uintptr_t>(k.t1) >> 4) * 0x165667B19E3779F9ull + (h >> 31);
    return static_cast<size_t>(h);
  }
};
// What the boxes and the cull depend on: b0 rows 1-3 (to the next surface) and 7-9 (to the world) are translations only
// (TakeMats checks it at every upload), so their six offsets say it all: f[0..2] next surface, f[3..5] world.
struct Mats {
  float f[6];
  bool operator==(const Mats& o) const { return !memcmp(f, o.f, sizeof(f)); }
};
constexpr uint32_t kRowN = 16, kRowW = 112, kVertexAdd = 96, kRowLast = 160;  // bytes
// False: rotated, scaled or not finite: not the surface's; or a vertex offset (row 6.x, added to SV_VertexID) or a last row
// (10) other than 0 0 0 1, which the boxes know nothing of (2026-12-21; all 890 draws of the four recorded frames have neither).
inline bool TakeMats(const void* cb, Mats& m) {
  alignas(16) static const float kI[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
  const __m128 xyz = _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0)), mag = _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff));
  const __m128 inf = _mm_set1_ps(std::numeric_limits<float>::infinity());
  __m128 ok = _mm_castsi128_ps(_mm_set1_epi32(-1));
  for (int k = 0; k < 2; ++k)
    for (int r = 0; r < 3; ++r) {
      const float* const row = reinterpret_cast<const float*>(static_cast<const uint8_t*>(cb) + (k ? kRowW : kRowN) + r * 16);
      const __m128 v = _mm_loadu_ps(row);
      ok = _mm_and_ps(ok, _mm_and_ps(_mm_cmpeq_ps(_mm_and_ps(v, xyz), _mm_load_ps(kI[r])), _mm_cmplt_ps(_mm_and_ps(v, mag), inf)));
      m.f[k * 3 + r] = row[3];
    }
  uint32_t add;
  memcpy(&add, static_cast<const uint8_t*>(cb) + kVertexAdd, 4);
  const __m128 last = _mm_loadu_ps(reinterpret_cast<const float*>(static_cast<const uint8_t*>(cb) + kRowLast));
  ok = _mm_and_ps(ok, _mm_cmpeq_ps(last, _mm_setr_ps(0, 0, 0, 1)));
  return _mm_movemask_ps(ok) == 15 && !add;
}
inline uint64_t PoolBytes(uint32_t tris) { return tris * 8ull + ((tris + 255) / 256) * 240ull; }

enum Reason : int {
  kOk,         // the lever could change it
  kSmall,      // under kMinTris: stays stock by design
  kNew,        // patch seen for fewer than two frames, or its boxes not made yet
  kMoved,      // in the pool, its constants differ from the expected ones
  kUnexpected, // in the pool, not drawn in this view last frame nor in the other eye before
  kNext,       // the next surface's offset changed: the boxes are made again
  kCap,        // over the memory cap
  kShape,      // terrain buffers, but not the surface's shape (constants unknown, partial draw, mutable indices ...)
  kState,      // the pipeline's state is not the one the cull is made for (StateBits)
  kReasons
};
inline const char* const kReasonNames[kReasons] = {"ok", "small", "new", "moved", "unexpected", "next", "cap", "shape", "state"};

// The state at a draw of the main run, as read. Depth and stencil do not matter: only triangles that touch no sample go.
struct PipeState {
  uint64_t topo = 0;
  const void *hs = nullptr, *ds = nullptr, *gs = nullptr, *rs = nullptr, *dsv = nullptr;
  const void *b10 = nullptr, *b11 = nullptr;  // the view's constants: the camera the boxes are tested with
  float vp[4] = {};                           // the first viewport: left, top, width, height
  uint32_t w = 0, h = 0, samples = 0;         // the depth target
  uint32_t fill = D3D11_FILL_SOLID, conservative = 0, forced = 0;  // the rasterizer state
  bool ranged = false;                        // b10 or b11 bound with an offset or cut short: not the constants its buffer starts with
};
inline bool operator==(const PipeState& a, const PipeState& b) {
  return a.topo == b.topo && a.hs == b.hs && a.ds == b.ds && a.gs == b.gs && a.rs == b.rs && a.dsv == b.dsv && a.b10 == b.b10 &&
         a.b11 == b.b11 && !memcmp(a.vp, b.vp, sizeof(a.vp)) && a.w == b.w && a.h == b.h && a.samples == b.samples && a.fill == b.fill &&
         a.conservative == b.conservative && a.forced == b.forced && a.ranged == b.ranged;
}
enum StateBit : int { kSTopology, kSHull, kSDomain, kSGeometry, kSFill, kSConservative, kSSamples, kSViewport, kSFrame, kStateBits };
inline const char* const kStateNames[kStateBits] = {"topology", "hull", "domain", "geometry", "fill", "conservative", "samples",
                                                    "viewport", "frame"};
// What the cull cannot serve. first: the state at the run's first draw, where the view is culled; a camera or viewport that
// differs from it later makes the result worthless for the draws after it.
inline uint32_t StateBits(const PipeState& s, const PipeState* first) {
  uint32_t b = 0;
  if (s.topo != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST) b |= 1u << kSTopology;
  if (s.hs) b |= 1u << kSHull;
  if (s.ds) b |= 1u << kSDomain;
  if (s.gs) b |= 1u << kSGeometry;
  if (s.fill != D3D11_FILL_SOLID) b |= 1u << kSFill;
  if (s.conservative) b |= 1u << kSConservative;
  if (s.samples != 1 || s.forced > 1) b |= 1u << kSSamples;
  if (s.vp[0] != 0 || s.vp[1] != 0 || !s.w || s.vp[2] != static_cast<float>(s.w) || s.vp[3] != static_cast<float>(s.h) ||
      (first && memcmp(s.vp, first->vp, sizeof(s.vp))))
    b |= 1u << kSViewport;
  if (!s.b10 || !s.b11 || s.ranged || (first && (s.b10 != first->b10 || s.b11 != first->b11))) b |= 1u << kSFrame;
  return b;
}

struct Entry {
  Key key;
  uint32_t tris = 0;
  float n[3] = {};
  Mats last{};                 // constants of its last draw
  uint64_t first = 0, seen = 0;  // frames
  uint64_t drawn[kViews] = {}, drawnPrev[kViews] = {};  // frames per view (+1, 0 = never)
  uint8_t frames = 0;          // frames it was drawn in, up to 2
  enum State : uint8_t { kFree, kWaiting, kReady, kRefused } state = kFree;
  uint32_t serial = 0;         // which patch holds this place (the audit's identity)
  uint64_t hash[2] = {};       // the content of its two vertex buffers (0 = not read yet)
  uint8_t turn = 0;            // which of the two its next re-read takes
};

class Pool {
 public:
  struct Obj {
    uint32_t gen = 0;
    std::vector<uint32_t> users;
  };
  std::vector<Entry> e;
  std::unordered_map<Key, uint32_t, KeyHash> at;
  std::unordered_map<const void*, Obj> obj;  // objects with a notice
  std::vector<uint32_t> freeList, waiting;
  uint64_t bytes = 0, outBytes = 0, made = 0, filled = 0, fillTris = 0, died = 0, evicted = 0, refused = 0;
  uint32_t live = 0, serial = 0;

  int Find(const Key& k) const {
    auto it = at.find(k);
    return it == at.end() ? -1 : static_cast<int>(it->second);
  }
  // A new patch. The caller has put a notice on each of its objects that had none (NeedsNotice).
  uint32_t Add(const Key& k, uint32_t tris, const Mats& m, uint64_t frame) {
    uint32_t i;
    if (!freeList.empty())
      i = freeList.back(), freeList.pop_back();
    else
      i = static_cast<uint32_t>(e.size()), e.emplace_back();
    Entry& x = e[i];
    x = Entry{};
    x.key = k, x.tris = tris, x.first = frame, x.state = Entry::kWaiting, x.serial = ++serial, x.last = m;
    memcpy(x.n, m.f, sizeof(x.n));
    at[k] = i;
    for (const void* p : {k.ib, k.t0, k.t1}) obj[p].users.push_back(i);
    ++made, ++live;
    return i;
  }
  bool NeedsNotice(const void* p) const { return obj.find(p) == obj.end(); }
  void Noticed(const void* p, uint32_t gen) { obj[p].gen = gen; }
  void Drop(uint32_t i) {
    Entry& x = e[i];
    if (x.state == Entry::kFree) return;
    if (x.state == Entry::kReady) bytes -= PoolBytes(x.tris);
    at.erase(x.key);
    for (const void* p : {x.key.ib, x.key.t0, x.key.t1}) {
      auto it = obj.find(p);
      if (it == obj.end()) continue;
      auto& u = it->second.users;
      u.erase(std::remove(u.begin(), u.end(), i), u.end());
    }
    x.state = Entry::kFree;
    freeList.push_back(i);
    --live;
  }
  // An object was destroyed: its patches go before the address can mean another buffer.
  void Died(const void* p, uint32_t gen) {
    auto it = obj.find(p);
    if (it == obj.end() || it->second.gen != gen) return;
    const std::vector<uint32_t> users = it->second.users;
    for (uint32_t i : users) Drop(i), ++died;
    obj.erase(p);
  }
  // The end of a frame: patches drawn in two frames get their boxes, within the fill budget and the cap.
  void Fill(uint64_t frame, uint64_t cap) {
    uint32_t budget = kFillTris;
    size_t keep = 0;
    for (size_t k = 0; k < waiting.size(); ++k) {
      const uint32_t i = waiting[k];
      Entry& x = e[i];
      if (x.state != Entry::kWaiting || x.frames < 2) continue;
      if (x.tris > budget && budget < kFillTris) {  // a patch larger than the whole budget is made alone
        waiting[keep++] = i;
        continue;
      }
      const uint64_t b = PoolBytes(x.tris);
      if (bytes + outBytes + b > cap) Evict(frame);
      if (bytes + outBytes + b > cap) {
        x.state = Entry::kRefused;
        ++refused;
        continue;
      }
      x.state = Entry::kReady;
      bytes += b;
      ++filled, fillTris += x.tris;
      budget -= std::min(budget, x.tris);
    }
    waiting.resize(keep);
  }
  void Evict(uint64_t frame) {
    for (uint32_t i = 0; i < e.size(); ++i)
      if (e[i].state != Entry::kFree && e[i].seen + kEvictFrames < frame) Drop(i), ++evicted;
  }
  void Clear() { *this = Pool{}; }
};

// One view's draws of one frame, in order: what the lever would expect in the next one.
struct Row {
  Key key;
  Mats m;
  uint32_t entry = 0, serial = 0;
};

// What one draw of a known patch would be for the lever. last: this view's rows of the last frame, cur: the search's
// cursor (DCS keeps its order from frame to frame). frame: the current one.
inline Reason Judge(Pool& p, uint32_t i, const Mats& m, int view, uint64_t frame, const std::vector<Row>& last, size_t& cur) {
  Entry& x = p.e[i];
  const uint64_t stamp = frame + 1;
  bool expected = false, known = false;
  const size_t n = last.size();
  for (size_t k = 0; k < n && k < 8; ++k) {  // near the cursor first; far jumps fall to the entry's own frames below
    size_t q = cur + k;
    if (q >= n) q -= n;
    if (last[q].entry != i || last[q].serial != x.serial) continue;
    cur = q + 1 == n ? 0 : q + 1;
    known = true;
    expected = last[q].m == m;
    break;
  }
  if (!known) known = x.drawn[view] == stamp - 1 || x.drawnPrev[view] == stamp - 1;
  const bool other = x.drawn[view ^ 1] == stamp;
  if (!expected && (known || other)) expected = x.last == m;
  known = known || other;
  const bool next = memcmp(x.n, m.f, sizeof(x.n)) != 0;
  Reason r = kOk;
  if (x.tris < kMinTris) {
    r = kSmall;
  } else if (next) {
    r = kNext;
    if (x.state == Entry::kReady) p.bytes -= PoolBytes(x.tris);
    x.state = Entry::kWaiting, x.frames = 0, x.hash[0] = x.hash[1] = 0, x.serial = ++p.serial;  // other boxes: another patch
    memcpy(x.n, m.f, sizeof(x.n));
  } else if (x.state == Entry::kRefused) {
    r = kCap;
  } else if (x.state != Entry::kReady) {
    r = kNew;
  } else if (!known) {
    r = kUnexpected;
  } else if (!expected) {
    r = kMoved;
  }
  if (x.seen != frame || !x.frames) {
    if (x.frames < 2 && ++x.frames == 2 && x.state == Entry::kWaiting && x.tris >= kMinTris) p.waiting.push_back(i);
    x.seen = frame;
  }
  if (x.drawn[view] != stamp) x.drawnPrev[view] = x.drawn[view], x.drawn[view] = stamp;
  x.last = m;
  return r;
}

struct ViewAcc {
  uint64_t windows = 0, surf = 0, surfTris = 0, foreign = 0, maxForeignRun = 0, afterClose = 0;
  uint64_t n[kReasons] = {}, tris[kReasons] = {};
  uint64_t wasteFrames = 0, wasteTris = 0;
  // deep frames
  uint64_t deepOk = 0, deepTris = 0, deepRefusedTris = 0;
  uint64_t mainOk = 0, mainTris = 0;  // of them (deepTris) with the surface shader that draws most (the one the lever identifies)
  uint64_t fastMain = 0, fastMainTris = 0, fastOther = 0;  // small draws not looked up (normal frames): in the main run, not
};
// What the lever did (compute_cull_lever.h). Why: a draw it could have replaced and left to DCS.
enum Why : int { kWKilled, kWNotReady, kWVerdict, kWState, kWShaderNew, kWShaderNo, kWTable, kWWatch, kWBoxes, kWList, kWhys };
inline const char* const kWhyNames[kWhys] = {"killed", "not_ready", "verdict", "state", "shader_unknown", "shader_refused", "table", "watch", "boxes", "not_in_list"};
struct LevAcc {
  uint64_t offered = 0, offeredTris = 0, cut = 0, cutTris = 0, culls = 0, cullTris = 0;
  uint64_t floor = 0, coreNo = 0;         // windows: under the floor; refused by the core
  uint64_t batches = 0;                   // culls behind a view's first one
  uint64_t why[kWhys] = {};
  uint64_t builds = 0, buildTris = 0, badPatch = 0, noRoom = 0, dropped = 0, writes = 0, gaps = 0, watched = 0;
  uint64_t fWindows = 0, fOffered = 0, fCut = 0, fCutTris = 0, fCulls = 0, fFloor = 0, fFloorTris = 0;  // the focus views' part of the above; fFloorTris: of the lists under it
  uint64_t sampledTris = 0, sampledLeft = 0;                         // read back from some culls: triangles before, after
  uint64_t checks = 0, controls = 0, controlBad = 0, unable = 0;
};
struct Acc {
  LevAcc lev;
  uint64_t frames = 0, qvFrames = 0, heavyFrames = 0;
  uint64_t windows = 0, notView = 0, taken = 0, lost = 0, stale = 0, standDown = 0, repairs = 0;
  uint64_t skipped = 0, retakes = 0, byList = 0, b0Reads = 0;  // executions known without surface; lists passed; ended by one; b0 asked
  uint64_t smallOdd = 0, smallMiss = 0;  // deep frames and checked draws: small draws the skip would take as the run's and are not; the other way
  uint64_t timedFrames = 0, timedHeavy = 0;
  double ticks = 0, ticksHeavy = 0, maxTicks = 0;
  uint64_t calls = 0;  // noted calls on timed frames
  uint64_t deepFrames = 0, deepLost = 0;
  uint64_t stReads = 0, stMoved = 0, stBad[kStateBits] = {};  // state reads; changed unseen; reads with each fault
  uint64_t camMap = 0;                                       // windows whose camera constants are in mappable buffers
  PipeState st{};                                            // the last one read
  uint64_t checks = 0, badB0 = 0, badSrv = 0, badIb = 0, badVs = 0;  // badVs: the split filter's note of the vertex shader (the skip reads it)
  uint64_t noticeFail = 0, audits = 0, auditChanged = 0, auditBig = 0, auditNotDefault = 0;
  uint64_t made = 0, filled = 0, fillTris = 0, died = 0, evicted = 0, refused = 0;
  uint64_t live = 0, bytes = 0, outBytes = 0, maxBytes = 0;  // levels
  uint64_t owner[4] = {};      // windows in which another lever's hook called the note, per entry
  uint64_t takenSlot[4] = {};  // windows refused, per entry that was somebody else's
  ViewAcc v[kViews];
};
inline void Merge(Acc& a, const Acc& b) {
  uint64_t* const x[] = {&a.frames, &a.qvFrames, &a.heavyFrames, &a.windows, &a.notView, &a.taken, &a.lost, &a.stale,
                         &a.standDown, &a.repairs, &a.timedFrames, &a.timedHeavy, &a.calls, &a.deepFrames, &a.deepLost, &a.skipped, &a.retakes, &a.byList, &a.b0Reads,
                         &a.checks, &a.badB0, &a.badSrv, &a.badIb, &a.noticeFail, &a.audits, &a.auditChanged, &a.auditBig,
                         &a.auditNotDefault, &a.made, &a.filled, &a.fillTris, &a.died, &a.evicted, &a.refused, &a.owner[0],
                         &a.owner[1], &a.owner[2], &a.owner[3], &a.takenSlot[0], &a.takenSlot[1],
                         &a.takenSlot[2], &a.takenSlot[3], &a.smallOdd, &a.smallMiss, &a.badVs};
  const uint64_t y[] = {b.frames, b.qvFrames, b.heavyFrames, b.windows, b.notView, b.taken, b.lost, b.stale, b.standDown, b.repairs,
                        b.timedFrames, b.timedHeavy, b.calls, b.deepFrames, b.deepLost, b.skipped, b.retakes, b.byList, b.b0Reads, b.checks, b.badB0,
                        b.badSrv, b.badIb, b.noticeFail, b.audits, b.auditChanged, b.auditBig, b.auditNotDefault, b.made,
                        b.filled, b.fillTris, b.died, b.evicted, b.refused, b.owner[0], b.owner[1], b.owner[2], b.owner[3],
                        b.takenSlot[0], b.takenSlot[1], b.takenSlot[2], b.takenSlot[3], b.smallOdd, b.smallMiss, b.badVs};
  static_assert(std::size(x) == std::size(y), "Merge");
  static_assert(sizeof(LevAcc) % sizeof(uint64_t) == 0, "only counts");
  for (size_t i = 0; i < sizeof(LevAcc) / sizeof(uint64_t); ++i) reinterpret_cast<uint64_t*>(&a.lev)[i] += reinterpret_cast<const uint64_t*>(&b.lev)[i];
  for (size_t i = 0; i < std::size(x); ++i) *x[i] += y[i];
  a.ticks += b.ticks, a.ticksHeavy += b.ticksHeavy, a.maxTicks = std::max(a.maxTicks, b.maxTicks);
  a.stReads += b.stReads, a.stMoved += b.stMoved, a.camMap += b.camMap;
  for (int k = 0; k < kStateBits; ++k) a.stBad[k] += b.stBad[k];
  if (b.stReads) a.st = b.st;
  a.live = b.live, a.bytes = b.bytes, a.outBytes = b.outBytes, a.maxBytes = std::max(a.maxBytes, b.maxBytes);
  for (int i = 0; i < kViews; ++i) {
    ViewAcc& p = a.v[i];
    const ViewAcc& q = b.v[i];
    p.windows += q.windows, p.surf += q.surf, p.surfTris += q.surfTris, p.foreign += q.foreign;
    p.maxForeignRun = std::max(p.maxForeignRun, q.maxForeignRun), p.afterClose += q.afterClose;
    for (int r = 0; r < kReasons; ++r) p.n[r] += q.n[r], p.tris[r] += q.tris[r];
    p.wasteFrames += q.wasteFrames, p.wasteTris += q.wasteTris;
    p.deepOk += q.deepOk, p.deepTris += q.deepTris, p.deepRefusedTris += q.deepRefusedTris;
    p.mainOk += q.mainOk, p.mainTris += q.mainTris;
    p.fastMain += q.fastMain, p.fastMainTris += q.fastMainTris, p.fastOther += q.fastOther;
  }
}
// Share of the surface's triangles the lever could change (deep frames); -1 without one.
inline double Coverage(const Acc& a) {
  const uint64_t d = a.v[0].deepTris + a.v[1].deepTris;
  return d ? 100.0 * static_cast<double>(a.v[0].deepOk + a.v[1].deepOk) / static_cast<double>(d) : -1.0;
}
inline double MainCoverage(const Acc& a) {
  const uint64_t d = a.v[0].mainTris + a.v[1].mainTris;
  return d ? 100.0 * static_cast<double>(a.v[0].mainOk + a.v[1].mainOk) / static_cast<double>(d) : -1.0;
}
// The main shader's part of all the surface's triangles: a high MainCoverage of a small part would say little.
inline double MainShare(const Acc& a) {
  const uint64_t d = a.v[0].deepTris + a.v[1].deepTris;
  return d ? 100.0 * static_cast<double>(a.v[0].mainTris + a.v[1].mainTris) / static_cast<double>(d) : -1.0;
}
// Share of the passes whose window was refused, stood down or lost: the coverage says nothing about them.
inline double Unseen(const Acc& a) {
  const uint64_t n = a.windows + a.taken + a.standDown;
  return n ? 100.0 * static_cast<double>(a.taken + a.standDown + a.lost) / static_cast<double>(n) : -1.0;
}
inline double CostMs(const Acc& a, bool heavy, double tscHz) {
  const uint64_t n = heavy ? a.timedHeavy : a.timedFrames;
  return n && tscHz > 0 ? (heavy ? a.ticksHeavy : a.ticks) / static_cast<double>(n) * 1000.0 / tscHz : -1.0;
}
// what: "window" (since the last line) or "total" (since the observer started; the verdict reads the last one).
inline std::vector<std::string> Format(const Acc& a, const char* what, double sec, double tscHz) {
  std::vector<std::string> out;
  char b[1400];
  const auto U = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  const double f = a.qvFrames ? static_cast<double>(a.qvFrames) : 1.0, tf = a.timedFrames ? static_cast<double>(a.timedFrames) : 1.0;
  snprintf(b, sizeof(b),
           "compute cull %s: v=1 sec=%.1f frames=%llu qv_frames=%llu heavy_frames=%llu timed_heavy=%llu cost_heavy_ms=%.4f "
           "cost_ms=%.4f cost_max_ms=%.4f calls=%.0f coverage_pct=%.2f deep_windows=%llu deep_lost=%llu windows=%llu "
           "other_pass=%llu taken=%llu taken_by=%llu/%llu/%llu/%llu lost=%llu repairs=%llu stale=%llu stand_down=%llu unseen_pct=%.2f deep_lost_pct=%.2f owners=%llu/%llu/%llu checks=%llu bad_b0=%llu "
           "bad_srv=%llu bad_ib=%llu main_pct=%.2f main_share_pct=%.2f skipped=%llu retakes=%llu by_list=%llu b0_reads=%llu small_odd=%llu small_miss=%llu bad_vs=%llu",
           what, sec, U(a.frames), U(a.qvFrames), U(a.heavyFrames), U(a.timedHeavy), CostMs(a, true, tscHz),
           CostMs(a, false, tscHz), tscHz > 0 ? a.maxTicks * 1000.0 / tscHz : -1.0, a.calls / tf, Coverage(a), U(a.deepFrames),
           U(a.deepLost), U(a.windows), U(a.notView), U(a.taken), U(a.takenSlot[0]), U(a.takenSlot[1]),
           U(a.takenSlot[2]), U(a.takenSlot[3]), U(a.lost), U(a.repairs), U(a.stale), U(a.standDown), Unseen(a),
           a.deepFrames ? 100.0 * static_cast<double>(a.deepLost) / static_cast<double>(a.deepFrames) : -1.0, U(a.owner[0]),
           U(a.owner[1]), U(a.owner[2]), U(a.checks), U(a.badB0), U(a.badSrv), U(a.badIb), MainCoverage(a), MainShare(a), U(a.skipped),
           U(a.retakes), U(a.byList), U(a.b0Reads), U(a.smallOdd), U(a.smallMiss), U(a.badVs));
  out.push_back(b);
  for (int v = 0; v < kViews; ++v) {
    const ViewAcc& x = a.v[v];
    if (!x.windows) continue;
    const double w = static_cast<double>(x.windows);
    std::string s;
    snprintf(b, sizeof(b),
             "compute cull %s view: view=%d windows=%llu surf=%.1f surf_tris=%.0f foreign=%.1f foreign_run=%llu "
             "waste_tris=%.0f deep_unmatched_tris_pct=%.2f late_tris_pct=%.2f fast_main=%.1f fast_main_tris=%.0f fast_other=%.1f",
             what, v, U(x.windows), x.surf / w, x.surfTris / w, x.foreign / w, U(x.maxForeignRun),
             x.wasteFrames ? static_cast<double>(x.wasteTris) / static_cast<double>(x.wasteFrames) : -1.0,
             x.deepTris ? 100.0 * x.deepRefusedTris / x.deepTris : -1.0, x.deepTris ? 100.0 * x.afterClose / x.deepTris : -1.0,
             x.fastMain / w, x.fastMainTris / w, x.fastOther / w);
    s = b;
    for (int r = 0; r < kReasons; ++r) {
      snprintf(b, sizeof(b), " %s=%.1f %s_tris=%.0f", kReasonNames[r], x.n[r] / w, kReasonNames[r], x.tris[r] / w);
      s += b;
    }
    out.push_back(s);
  }
  const double t = sec > 0 ? sec : 1.0;
  snprintf(b, sizeof(b),
           "compute cull %s pool: patches=%llu pool_mb=%.1f out_mb=%.1f max_mb=%.1f new_per_s=%.2f filled_per_s=%.2f "
           "fill_tris_per_frame=%.0f died_per_s=%.2f evicted=%llu refused=%llu notice_fail=%llu vb_reads=%llu vb_changed=%llu "
           "vb_too_big=%llu vb_other_usage=%llu",
           what, U(a.live), a.bytes / 1048576.0, a.outBytes / 1048576.0, a.maxBytes / 1048576.0, a.made / t, a.filled / t,
           a.fillTris / f, a.died / t, U(a.evicted), U(a.refused), U(a.noticeFail), U(a.audits), U(a.auditChanged),
           U(a.auditBig), U(a.auditNotDefault));
  out.push_back(b);
  snprintf(b, sizeof(b), "compute cull %s state: reads=%llu moved=%llu", what, U(a.stReads), U(a.stMoved));
  std::string s = b;
  for (int k = 0; k < kStateBits; ++k) snprintf(b, sizeof(b), " %s=%llu", kStateNames[k], U(a.stBad[k])), s += b;
  snprintf(b, sizeof(b), " camera_mappable=%llu last: topo=%llu viewport=%gx%g@%g,%g target=%ux%u samples=%u forced=%u fill=%u conservative=%u", U(a.camMap), U(a.st.topo), a.st.vp[2],
           a.st.vp[3], a.st.vp[0], a.st.vp[1], a.st.w, a.st.h, a.st.samples, a.st.forced, a.st.fill, a.st.conservative);
  out.push_back(s + b);
  return out;
}

// ---------------------------------------------------------------------------
// State (render thread unless said)
// ---------------------------------------------------------------------------
using UpdFn = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);
using SrvFn = void(STDMETHODCALLTYPE*)(Ctx*, UINT, UINT, Srv* const*);
using IbFn = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11Buffer*, DXGI_FORMAT, UINT);
using DrawFn = void(STDMETHODCALLTYPE*)(Ctx*, UINT, UINT, INT);
enum Slot : int { kUpd, kSrv, kIb, kDraw, kSlots };
const char* const kSlotNames[kSlots] = {"UpdateSubresource", "VSSetShaderResources", "IASetIndexBuffer", "DrawIndexed"};
int g_slot[kSlots] = {-1, -1, -1, -1};
void* volatile g_orig[kSlots] = {};
extern void* const kHooks[kSlots];

std::atomic<bool> g_on{false};
std::atomic<int> g_busy{0};          // inside OnPass (the worker waits for it at the stop)
std::atomic<bool> g_fault{false};
ID3D11Device* g_dev = nullptr;       // AddRef'd while installed
Ctx* g_ctx = nullptr;
ID3D11DeviceContext1* g_ctx1 = nullptr;  // the same object: tells the range of a constant buffer binding
ID3D11Buffer* g_tiny = nullptr;
bool g_ownGbHook = false;
bool g_smallFast = true;  // the small-draw skip (2026-12-21); the bench sets it off for the observer as flown on 12-16
double g_callTicks = 0, g_floorTicks = 0;

// Destruction notices (any thread) -> the render thread.
struct Death {
  const void* p;
  uint32_t gen;
};
std::mutex g_deathMu;
std::vector<Death> g_deaths;         // under g_deathMu
std::atomic<uint32_t> g_deathN{0};   // bumped after each push
uint32_t g_deathSeen = 0;
std::atomic<uint32_t> g_session{1};  // notices of an earlier start stay silent
// {3f0c6b52-91c7-4c0e-8f5e-2a1be7d09c31}: ours only.
constexpr GUID kNoticeGuid = {0x3f0c6b52, 0x91c7, 0x4c0e, {0x8f, 0x5e, 0x2a, 0x1b, 0xe7, 0xd0, 0x9c, 0x31}};
class Notice final : public IUnknown {  // d3d11's private data holds the last reference (vram_count.h Sentinel)
 public:
  Notice(const void* p, uint32_t gen, uint32_t session) : p_(p), gen_(gen), session_(session) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
    if (!out) return E_POINTER;
    *out = riid == __uuidof(IUnknown) ? static_cast<IUnknown*>(this) : nullptr;
    if (!*out) return E_NOINTERFACE;
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return refs_.fetch_add(1, std::memory_order_relaxed) + 1; }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG n = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (n == 0) {
      if (session_ == g_session.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lock(g_deathMu);
        g_deaths.push_back({p_, gen_});
        g_deathN.fetch_add(1, std::memory_order_release);
      }
      delete this;
    }
    return n;
  }

 private:
  std::atomic<ULONG> refs_{1};
  const void* p_;
  uint32_t gen_, session_;
};

Pool g_pool;
uint32_t g_gen = 0;
std::vector<Row> g_rows[kViews][2];  // [view][this frame's parity]
titem::ViewMap g_map;
std::atomic<bool> g_focusWant{false};  // worker: the focus views too, while the lever hangs on the window
int g_views = 2;                       // render thread: the views with windows this frame, 2 or kViews
std::atomic<uint64_t> g_cap{kCapBytes};  // the bookkeeping's cap: more than the lever's memory needs, so that the lever's own no_room says when that is short
const void* g_ftex[8] = {};
uint32_t g_fw[8] = {};
int g_nf = 0;
uint64_t g_frame = ~0ull;       // perfgov's counter
uint64_t g_seq = 0;             // our own frame number
uint64_t g_frameTris = 0;       // surface triangles of the frame, both periphery views
double g_frameTicks = 0;
uint64_t g_frameCalls = 0;
Acc g_acc;
std::atomic<bool> g_swapReq{false}, g_swapDone{false};
Acc g_taken;                    // handed to the worker

struct Cb {  // a b0 DCS used for a terrain draw (a reference: its address stays its own), and its content as uploaded
  ID3D11Buffer* p = nullptr;
  Mats m{};
  bool fits = false;   // kCbBytes
  bool ok = false;     // TakeMats
  uint32_t known = 0;  // the g_cbEpoch of that upload
};
struct Window {
  bool open = false, timed = false, deep = false, closed = false;  // closed: a normal window would have ended (deep)
  int view = -1;                // -1: not known yet
  bool mine[kSlots] = {}, owner[kSlots] = {};
  void** vt = nullptr;
  Srv* t[2] = {};
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  UINT off = 0;
  bool ask = false;             // the buffers bound are not known: asked at the next draw (after the window's start, a list)
  int foreign = 0;
  int lists = 0;                // command lists since the window opened / the last surface draw
  uint64_t ecl = 0;             // sfilt::g_eclCount at the last list taken in
  ID3D11DepthStencilView* dsv = nullptr;  // st0's, a reference while the window is open: its size is asked once
  bool surf = false;            // a draw of the main surface shader was seen
  bool run = false;             // the draw noted last is one of the main run, whole
  const void* b0 = nullptr;     // of the last surface draw
  PipeState st0{}, st{};        // at the run's first draw, at the last read
  bool st0Set = false, stKnown = false;  // stKnown: nothing but draws of the run since the last read
  bool frameWritten = false;    // the camera's constants were, or may have been, written after the run's first draw
  uint32_t stBad = 0;
  int exec = 0;                 // the execution's number in its frame
  uint32_t draws = 0, checkAt = 0;
  uint64_t deepOk = 0, deepTris = 0, deepRefused = 0, deepLate = 0, mainOk = 0, mainTris = 0;  // counted when the window ends whole
  bool gap = false;             // a command list after which the entries could not be taken again
  uint32_t forget = 0;          // sfilt::g_forgetGen when the bindings were last known (a ClearState or swap since: asked again)
  size_t cursor = 0;
  // for the lever: the draw that comes, when it is a large one of the main run
  int entry = -1;               // its patch, -1: not such a draw
  Reason reason = kShape;
  Mats m{};
} g_w;
// The lever's part in the window. All on the render thread. frame: a new frame, outside any window. draw: true = it has drawn.
// after: behind a draw that went to DCS's targets as it came. pre / post: around each forwarded call.
struct LeverOps {
  void (*frame)();
  bool (*draw)(UINT n);
  void (*after)();
  void (*close)();
  bool (*pre)();
  void (*post)(bool pre);
};
std::atomic<const LeverOps*> g_ops{nullptr};
bool g_ours = false;            // the lever's own calls: not noted
constexpr uint32_t kCbs = 64;
Cb g_cb[kCbs];                  // open addressing by the buffer's address
Cb* g_cbLast = nullptr;         // the last one found (an upload and its draw ask for the same)
uint32_t g_cbN = 0, g_cbEpoch = 1;  // a new epoch: every content unknown (a new window, uploads that may have been missed)
int g_exec = 0;                 // executions of this frame so far
bool g_hot[kMaxExec] = {}, g_sawSurf[kMaxExec] = {};  // had surface when last looked at; had it in this frame
bool g_whole = true, g_relearn = false;  // this frame looks at every execution; the next one must
uint32_t g_checkSeq = 0;
ID3D11RasterizerState* g_rs = nullptr;  // the last rasterizer state read (a reference: its address stays its own)
uint32_t g_rsDesc[3] = {};              // its fill mode, conservative mode, forced sample count
constexpr int kVs = 32;
const void* g_vsSet[kVs] = {};  // vertex shaders seen with surface draws (deep frames)
uint64_t g_vsTris[kVs] = {};
const void* g_vsCb[kVs] = {};   // the b0 each had last (identity only)
const void* g_mainCb = nullptr; // the main one's
const void* g_mainVs = nullptr; // the main one
int g_vsN = 0, g_vsMain = -1;   // the one that drew most triangles in the deep frames before this one

// The vertex buffer re-read: 0 idle, 1 copied, 2 mapped (the worker hashes), 3 hashed
std::atomic<int> g_auState{0};
ID3D11Buffer* g_auStage = nullptr;
const void* g_auPtr = nullptr;
uint32_t g_auBytes = 0, g_auEntry = 0, g_auSerial = 0, g_auNext = 0, g_auVb = 0;
bool g_auPick = false;                   // chosen: its buffer is taken at its next draw, where it is bound and so alive
ID3D11Resource* g_auRes = nullptr;       // that buffer, a reference
void (*g_onChanged)() = nullptr;         // the lever: content that changed and no write was seen
uint64_t g_auHash = 0;
ULONGLONG g_auTick = 0;

inline uint64_t HashBytes(const void* p, size_t n) {
  const uint8_t* b = static_cast<const uint8_t*>(p);
  uint64_t h = 0x9E3779B97F4A7C15ull ^ n, v;
  for (size_t i = 0; i + 8 <= n; i += 8) memcpy(&v, b + i, 8), h = (h ^ v) * 0xC2B2AE3D27D4EB4Full, h ^= h >> 29;
  return h ? h : 1;
}

inline bool OwnEntry(const void* p) { return fixdepth::InD3d11(p) && !d3dsub::IsBase(p) && !d3ds::InPayload(p); }
// What ours goes over in entry k and forwards to: d3d11's own, or the empty items' upload capture, which sees the uploads as before.
inline bool Chains(int k, const void* p) { return OwnEntry(p) || (k == kUpd && p && p == d3ds::g_upCaptureHook); }
// The capture put back below ours where d3d11 has written its own entry over it: else ours, over d3d11's entry, would keep
// it out for the rest of the window (it re-arms only from its own calls and at a pass begin).
inline void KeepCapture(void** vt) {
  if (asubg::g_upWanted && OwnEntry(vt[g_slot[kUpd]])) asubg::ArmUpload(g_ctx);
}
// Who holds an entry, for the log: the hooks of ours by name, any other by module and offset.
std::string Holder(const void* p) {
  char at[300];
  d3ds::DescribeAddress(const_cast<void*>(p), at, sizeof(at));
  const char* const who = p == d3ds::g_upCaptureHook                             ? "EmptyItemSkip's upload capture, "
                          : p == reinterpret_cast<const void*>(&fixdepth::UsHook) ? "fixation depth's upload hook, "
                          : d3ds::InPayload(p)                                    ? "another hook of this module, "
                                                                                  : "";
  return who + std::string(at);
}
std::atomic<const void*> g_takenBy{nullptr};  // the last one that kept a window from opening, and its entry
std::atomic<int> g_takenAt{0};
// Every window refused for kMs on end: said once for each holder.
struct TakenWatch {
  static constexpr uint64_t kMs = 30000;
  uint64_t since = 0;
  const void* said = nullptr;
  // One count of the worker's, begun at from: windows opened and refused in it. True: to be said now.
  bool Step(uint64_t from, uint64_t now, uint64_t opened, uint64_t taken, const void* by) {
    if (opened || !taken) return since = 0, false;
    if (!since) since = from;
    if (now - since < kMs || !by || by == said) return false;
    said = by;
    return true;
  }
};

void DrainDeaths() {
  const uint32_t n = g_deathN.load(std::memory_order_acquire);
  if (n == g_deathSeen) return;
  std::vector<Death> d;
  {
    std::lock_guard<std::mutex> lock(g_deathMu);
    d.swap(g_deaths);
    g_deathSeen = g_deathN.load(std::memory_order_relaxed);
  }
  for (const Death& x : d) g_pool.Died(x.p, x.gen);
}

// One notice on an object of the pool. False: no entry may be keyed by it.
bool PutNotice(ID3D11DeviceChild* o) {
  if (!g_pool.NeedsNotice(o)) return true;
  const uint32_t gen = ++g_gen;
  Notice* s = new (std::nothrow) Notice(o, gen, g_session.load(std::memory_order_relaxed));
  bool ok = s && SUCCEEDED(o->SetPrivateDataInterface(kNoticeGuid, s));
  if (s && !ok) {  // ours alone: goes silently
    g_pool.Noticed(o, gen);
    s->Release();
    g_pool.obj.erase(o);
    ++g_acc.noticeFail;
    return false;
  }
  if (!ok) return ++g_acc.noticeFail, false;
  g_pool.Noticed(o, gen);
  s->Release();  // the store's reference is the one that lasts
  return true;
}

bool SurfaceView(Srv* s, D3D11_USAGE* usage = nullptr) {
  D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
  s->GetDesc(&vd);
  if (vd.ViewDimension != D3D11_SRV_DIMENSION_BUFFER && vd.ViewDimension != D3D11_SRV_DIMENSION_BUFFEREX) return false;
  ID3D11Resource* r = nullptr;
  s->GetResource(&r);
  if (!r) return false;
  D3D11_BUFFER_DESC d{};
  static_cast<ID3D11Buffer*>(r)->GetDesc(&d);  // a buffer view's resource is a buffer
  r->Release();
  if (usage) *usage = d.Usage;
  return (d.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) && d.StructureByteStride == kStride &&
         !(d.BindFlags & (D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_STREAM_OUTPUT)) && vd.Buffer.FirstElement == 0 &&
         vd.Buffer.NumElements == d.ByteWidth / kStride;
}

// The view of the bound depth texture: 0 / 1 the periphery (left, right), 2 / 3 the focus, 4 unknown, -1 none bound.
int ViewBound() {
  ID3D11DepthStencilView* d = nullptr;
  g_ctx->OMGetRenderTargets(0, nullptr, &d);
  if (!d) return -1;
  ID3D11Resource* r = nullptr;
  d->GetResource(&r);
  d->Release();
  if (!r) return -1;
  const void* t = r;
  int i = 0;
  while (i < g_nf && g_ftex[i] != t) ++i;
  if (i == g_nf && g_nf < 8) {
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    r->GetType(&dim);
    D3D11_TEXTURE2D_DESC td{};
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) static_cast<ID3D11Texture2D*>(r)->GetDesc(&td);
    g_ftex[g_nf] = t, g_fw[g_nf] = td.Width, ++g_nf;
  }
  r->Release();  // identity only: DCS holds its depth targets
  return g_map.Lookup(t);
}

inline uint32_t CbSlot(const void* p) {
  return static_cast<uint32_t>((reinterpret_cast<uintptr_t>(p) >> 4) * 0x9E3779B97F4A7C15ull >> 58);
}
inline Cb* FindCb(const void* p) {
  if (g_cbLast && g_cbLast->p == p) return g_cbLast;
  for (uint32_t i = CbSlot(p);; i = (i + 1) % kCbs) {
    if (g_cb[i].p == p) return g_cbLast = &g_cb[i];
    if (!g_cb[i].p) return nullptr;  // never full (LearnCb)
  }
}
void DropCbs() {
  for (Cb& c : g_cb) {
    if (c.p) c.p->Release();
    c = Cb{};
  }
  g_cbN = 0, g_cbLast = nullptr;
}
Cb* LearnCb(ID3D11Buffer* b) {
  if (g_cbN >= kCbs / 2) DropCbs();
  uint32_t i = CbSlot(b);
  while (g_cb[i].p) i = (i + 1) % kCbs;
  D3D11_BUFFER_DESC d{};
  b->GetDesc(&d);
  b->AddRef();
  g_cb[i].p = b, g_cb[i].fits = d.ByteWidth == kCbBytes && !d.CPUAccessFlags;  // a Map would not be seen
  ++g_cbN;
  return &g_cb[i];
}
// The split filter notes every set of these on DCS's context while its hooks are in, and forgets what it cannot follow
// (ClearState, lists, swaps, buffers bound with offsets): true while its hooks for op hold the table.
inline bool Noted(int op) {
  return sfilt::g_live.load(std::memory_order_relaxed) == g_ctx && g_w.vt == sfilt::g_table &&
         g_w.vt[sfilt::g_slot[op]] == sfilt::kHooks[op] && g_w.vt[sfilt::g_slot[sfilt::kHClearState]] == sfilt::kHooks[sfilt::kHClearState];
}
// n buffers of the vertex stage as d3d11 has them, no reference (the context holds them); false: one is bound with an offset or
// with fewer than need constants (16 bytes each).
bool AskCbs(UINT at, UINT n, ID3D11Buffer** b, UINT need) {
  UINT first[2] = {}, num[2] = {};
  if (g_ctx1)
    g_ctx1->VSGetConstantBuffers1(at, n, b, first, num);
  else
    g_ctx->VSGetConstantBuffers(at, n, b);
  bool whole = true;
  for (UINT i = 0; i < n; ++i)
    if (b[i]) whole = whole && (!g_ctx1 || (!first[i] && num[i] >= need)), b[i]->Release();
  return whole;
}
// The buffer bound at b0, no reference. *whole false: not from its start.
ID3D11Buffer* BoundB0(bool* whole = nullptr) {
  if (whole) *whole = true;  // a plain set is noted, one with an offset never
  if (Noted(sfilt::kVSCB) && sfilt::g_sh.vsCb[0] != sfilt::kUnknown) return static_cast<ID3D11Buffer*>(sfilt::g_sh.vsCb[0]);
  ++g_acc.b0Reads;
  ID3D11Buffer* b = nullptr;
  const bool w = AskCbs(0, 1, &b, kCbBytes / 16);
  if (whole) *whole = w;
  return b;
}
// The constants of the draw that comes; null: not known, or not the surface's kind.
const Mats* ConstantsNow() {
  bool whole = true;
  ID3D11Buffer* const b = BoundB0(&whole);
  g_w.b0 = b;
  if (!b) return nullptr;
  const Cb* c = FindCb(b);
  if (!c) c = LearnCb(b);  // its content is known from its next upload on
  return c->ok && c->known == g_cbEpoch && whole ? &c->m : nullptr;
}

void DropRs() {
  if (g_rs) g_rs->Release();
  g_rs = nullptr;
}
// The pipeline as it is now. full (deep frames, the window's checked draw): everything asked of d3d11, so that a wrong note of the
// split filter's shows as moved. Otherwise topology, rasterizer state and camera buffers come from its notes while it has them,
// and HS / DS are not asked under a triangle list: d3d11 draws with them from patch lists only.
void ReadState(PipeState& s, bool full) {
  const sfilt::Shadow& note = sfilt::g_sh;
  if (!full && note.topo != ~0u && Noted(sfilt::kTopo)) {
    s.topo = note.topo;
  } else {
    D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    g_ctx->IAGetPrimitiveTopology(&topo);
    s.topo = topo;
  }
  if (full || s.topo != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST) {
    ID3D11HullShader* hs = nullptr;
    ID3D11DomainShader* ds = nullptr;
    g_ctx->HSGetShader(&hs, nullptr, nullptr);
    g_ctx->DSGetShader(&ds, nullptr, nullptr);
    s.hs = hs, s.ds = ds;
    if (hs) hs->Release();
    if (ds) ds->Release();
  }
  ID3D11GeometryShader* gs = nullptr;
  g_ctx->GSGetShader(&gs, nullptr, nullptr);
  s.gs = gs;
  if (gs) gs->Release();
  ID3D11RasterizerState* rs = nullptr;  // the context holds it
  if (!full && note.rs != sfilt::kUnknown && Noted(sfilt::kRS))
    rs = static_cast<ID3D11RasterizerState*>(note.rs);
  else if (g_ctx->RSGetState(&rs), rs)
    rs->Release();
  if (rs && rs != g_rs) {
    D3D11_RASTERIZER_DESC d{};
    rs->GetDesc(&d);
    g_rsDesc[0] = d.FillMode, g_rsDesc[1] = g_rsDesc[2] = 0;
    ID3D11RasterizerState1* r1 = nullptr;
    if (SUCCEEDED(rs->QueryInterface(__uuidof(ID3D11RasterizerState1), reinterpret_cast<void**>(&r1)))) {
      D3D11_RASTERIZER_DESC1 d1{};
      r1->GetDesc1(&d1);
      g_rsDesc[2] = d1.ForcedSampleCount;
      r1->Release();
    }
    ID3D11RasterizerState2* r2 = nullptr;
    if (SUCCEEDED(rs->QueryInterface(__uuidof(ID3D11RasterizerState2), reinterpret_cast<void**>(&r2)))) {
      D3D11_RASTERIZER_DESC2 d2{};
      r2->GetDesc2(&d2);
      g_rsDesc[1] = d2.ConservativeRaster;
      r2->Release();
    }
    DropRs();
    g_rs = rs;
    g_rs->AddRef();
  }
  s.rs = rs;
  if (rs) s.fill = g_rsDesc[0], s.conservative = g_rsDesc[1], s.forced = g_rsDesc[2];  // none bound: the defaults
  UINT n = 1;
  D3D11_VIEWPORT vp{};
  g_ctx->RSGetViewports(&n, &vp);
  if (n) s.vp[0] = vp.TopLeftX, s.vp[1] = vp.TopLeftY, s.vp[2] = vp.Width, s.vp[3] = vp.Height;
  ID3D11DepthStencilView* dsv = nullptr;
  g_ctx->OMGetRenderTargets(0, nullptr, &dsv);
  s.dsv = dsv;
  if (dsv && dsv == g_w.dsv) {
    s.w = g_w.st0.w, s.h = g_w.st0.h, s.samples = g_w.st0.samples;
  } else if (dsv) {
    ID3D11Resource* r = nullptr;
    dsv->GetResource(&r);
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    if (r) r->GetType(&dim);
    if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
      D3D11_TEXTURE2D_DESC td{};
      static_cast<ID3D11Texture2D*>(r)->GetDesc(&td);
      s.w = td.Width, s.h = td.Height, s.samples = td.SampleDesc.Count;
    }
    if (r) r->Release();
  }
  if (dsv) dsv->Release();
  if (!full && note.vsCb[10] != sfilt::kUnknown && note.vsCb[11] != sfilt::kUnknown && Noted(sfilt::kVSCB)) {
    s.b10 = note.vsCb[10], s.b11 = note.vsCb[11];
  } else {
    ID3D11Buffer* b[2] = {};
    s.ranged = !AskCbs(10, 2, b, kCamRows);
    s.b10 = b[0], s.b11 = b[1];
  }
}
// At a draw of the main run. check: also where the lever would not read (deep frames, the window's checked draw).
void JudgeState(bool check) {
  if (g_w.stKnown && !check) return;
  PipeState s;
  ReadState(s, check);
  ++g_acc.stReads;
  if (g_w.stKnown && !(s == g_w.st)) ++g_acc.stMoved;
  if (!g_w.st0Set) {
    g_w.st0 = s, g_w.st0Set = true, g_w.frameWritten = false;
    g_w.dsv = static_cast<ID3D11DepthStencilView*>(const_cast<void*>(s.dsv));
    if (g_w.dsv) g_w.dsv->AddRef();
    bool map = false;
    for (const void* p : {s.b10, s.b11}) {
      D3D11_BUFFER_DESC d{};
      if (p) static_cast<ID3D11Buffer*>(const_cast<void*>(p))->GetDesc(&d);
      map = map || (d.CPUAccessFlags & D3D11_CPU_ACCESS_WRITE);
    }
    if (map) ++g_acc.camMap;  // a Map would not be seen: the lever would have to watch it
  }
  g_w.stBad = StateBits(s, &g_w.st0) | (g_w.frameWritten ? 1u << kSFrame : 0);
  for (int k = 0; k < kStateBits; ++k) g_acc.stBad[k] += g_w.stBad >> k & 1;
  g_w.st = g_acc.st = s;
  g_w.stKnown = true;
}

// ---------------------------------------------------------------------------
// The notes
// ---------------------------------------------------------------------------
inline void NoteUpd(ID3D11Resource* r, UINT sub, const D3D11_BOX* box, const void* src) {
  if (g_w.st0Set && r && (r == g_w.st0.b10 || r == g_w.st0.b11)) g_w.frameWritten = true, g_w.stKnown = false;
  Cb* const c = r ? FindCb(r) : nullptr;
  if (!c || !c->fits) return;
  c->known = !box && !sub && src ? g_cbEpoch : 0;
  if (c->known) c->ok = TakeMats(src, c->m);
}
inline void MissedUploads() {
  ++g_cbEpoch;
  if (g_w.st0Set) g_w.frameWritten = true, g_w.stKnown = false;
}
// d3d11 rewrites its draw and upload entries when it submits work, which can happen inside any call (seen with NVIDIA's
// driver: 2 % of the windows of 180 draws). The two setters' entries are not among them. So ours are put back right after
// each forwarded call, and at the setters for a rewrite in somebody else's call; there an upload may have been missed, and
// the constants are unknown until the next one, the camera for the rest of the window. Fixation depth's upload entry goes back through its own re-arm.
inline bool KeepEntries(bool afterOurs) {  // true: something was put back
  if (!g_w.open) return false;
  void** const vt = g_w.vt;
  void* const upd = vt[g_slot[kUpd]];
  if (upd != (g_w.mine[kUpd] ? kHooks[kUpd] : reinterpret_cast<void*>(&fixdepth::UsHook))) {
    if (!afterOurs) MissedUploads();
  } else if (vt[g_slot[kDraw]] == kHooks[kDraw]) {
    return false;
  }
  ++g_acc.repairs;
  KeepCapture(vt);
  if (g_w.owner[kUpd] && Chains(kUpd, vt[g_slot[kUpd]])) fixdepth::UsRearm();
  for (int k : {int(kUpd), int(kDraw)}) {
    void* const cur = vt[g_slot[k]];
    if (!g_w.mine[k] || cur == kHooks[k]) continue;
    if (!Chains(k, cur)) {  // somebody else's now: the rest of the pass is not seen
      g_w.gap = true;
      continue;
    }
    g_orig[k] = cur;
    d3ds::WriteTablePointer(&vt[g_slot[k]], kHooks[k]);
  }
  return true;
}
inline void NoteSrv(UINT s, UINT n, Srv* const* v) {
  KeepEntries(false);
  for (UINT i = s; i < 2 && i - s < n; ++i) g_w.t[i] = v ? v[i - s] : nullptr;
}
inline void NoteIb(ID3D11Buffer* b, DXGI_FORMAT f, UINT o) { KeepEntries(false), g_w.ib = b, g_w.fmt = f, g_w.off = o; }

void CheckShadow() {
  ++g_acc.checks;
  ID3D11Buffer* const noted = BoundB0();
  ID3D11Buffer *b = nullptr, *ib = nullptr;
  Srv* t[2] = {};
  DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN;
  UINT o = 0;
  g_ctx->VSGetConstantBuffers(0, 1, &b);
  g_ctx->VSGetShaderResources(0, 2, t);
  g_ctx->IAGetIndexBuffer(&ib, &f, &o);
  if (b != noted) ++g_acc.badB0;
  if (t[0] != g_w.t[0] || t[1] != g_w.t[1]) ++g_acc.badSrv, g_w.t[0] = t[0], g_w.t[1] = t[1];
  if (ib != g_w.ib || f != g_w.fmt || o != g_w.off) ++g_acc.badIb, g_w.ib = ib, g_w.fmt = f, g_w.off = o;
  if (Noted(sfilt::kVS) && sfilt::g_sh.vs != sfilt::kUnknown) {
    ID3D11VertexShader* vs = nullptr;
    g_ctx->VSGetShader(&vs, nullptr, nullptr);
    if (vs != sfilt::g_sh.vs) ++g_acc.badVs;
    if (vs) vs->Release();
  }
  for (IUnknown* p : {static_cast<IUnknown*>(b), static_cast<IUnknown*>(ib), static_cast<IUnknown*>(t[0]), static_cast<IUnknown*>(t[1])})
    if (p) p->Release();
}

// The draw's verdict; *surface false: not terrain surface at all.
Reason NoteSurface(UINT n, UINT start, INT base, bool* surface) {
  *surface = false;
  g_w.b0 = nullptr;
  const Mats* m = nullptr;
  if (!g_w.ib || !g_w.t[0] || !g_w.t[1] || g_w.fmt != DXGI_FORMAT_R32_UINT) return kShape;
  if (g_deathN.load(std::memory_order_acquire) != g_deathSeen) DrainDeaths();
  const Key k{g_w.ib, g_w.t[0], g_w.t[1]};
  const std::vector<Row>& last = g_rows[g_w.view][(g_seq + 1) & 1];
  int i = -1;
  if (g_w.cursor < last.size() && last[g_w.cursor].key == k) {  // the same order as in the last frame
    const Row& r = last[g_w.cursor];
    if (g_pool.e[r.entry].serial == r.serial && g_pool.e[r.entry].state != Entry::kFree) i = static_cast<int>(r.entry);
  }
  if (i < 0) i = g_pool.Find(k);
  if (i < 0) {
    if (!SurfaceView(g_w.t[0]) || !SurfaceView(g_w.t[1])) return kShape;
    *surface = true;
    D3D11_BUFFER_DESC d{};
    g_w.ib->GetDesc(&d);
    if (d.Usage != D3D11_USAGE_IMMUTABLE || d.ByteWidth != n * 4ull || n % 3 || start || base || g_w.off || !(m = ConstantsNow()))
      return kShape;
    if (!PutNotice(g_w.ib) || !PutNotice(g_w.t[0]) || !PutNotice(g_w.t[1])) return kShape;
    i = static_cast<int>(g_pool.Add(k, n / 3, *m, g_seq));
  }
  *surface = true;
  if (n != g_pool.e[i].tris * 3 || start || base || g_w.off || (!m && !(m = ConstantsNow()))) return kShape;
  if (g_auPick && static_cast<uint32_t>(i) == g_auEntry) {
    g_auPick = false;
    if (g_pool.e[i].serial == g_auSerial) g_w.t[g_auVb]->GetResource(&g_auRes);
  }
  const Reason r = Judge(g_pool, static_cast<uint32_t>(i), *m, g_w.view, g_seq, last, g_w.cursor);
  g_w.entry = i, g_w.reason = r, g_w.m = *m;
  g_rows[g_w.view][g_seq & 1].push_back(Row{k, *m, static_cast<uint32_t>(i), g_pool.e[i].serial});
  return r;
}

// A small draw on a normal frame from the notes alone: 1 the main run's, 0 another, -1 not known from them (read it whole).
// The run's: the main shader and its b0, both views bound, and the surface's shape as the whole reading wants it (the whole
// IMMUTABLE R32 index buffer from 0): a partial draw with the run's buffers bound is another draw there too.
int SmallClass(UINT n, UINT start, INT base) {
  if (g_w.ask || !g_mainVs || !Noted(sfilt::kVS) || sfilt::g_sh.vs == sfilt::kUnknown) return -1;
  if (sfilt::g_sh.vs != g_mainVs || g_w.fmt != DXGI_FORMAT_R32_UINT || g_w.off || !g_w.ib || !g_w.t[0] || !g_w.t[1] || !n || n % 3 ||
      start || base || (g_w.b0 = BoundB0()) != g_mainCb)
    return 0;
  D3D11_BUFFER_DESC d{};
  g_w.ib->GetDesc(&d);
  return d.Usage == D3D11_USAGE_IMMUTABLE && d.ByteWidth == n * 4ull;
}
// A small draw read whole (deep frames, the checked draw): surface or not, for the coverage; kShape or kSmall. Never pooled.
Reason SmallSurface(UINT n, UINT start, INT base, bool* surface) {
  *surface = false;
  if (!g_w.ib || !g_w.t[0] || !g_w.t[1] || g_w.fmt != DXGI_FORMAT_R32_UINT) return kShape;
  if (!SurfaceView(g_w.t[0]) || !SurfaceView(g_w.t[1])) return kShape;
  *surface = true;
  D3D11_BUFFER_DESC d{};
  g_w.ib->GetDesc(&d);
  if (d.Usage != D3D11_USAGE_IMMUTABLE || d.ByteWidth != n * 4ull || !n || n % 3 || start || base || g_w.off) return kShape;
  g_w.b0 = BoundB0();  // as NoteSurface: b0 only behind the shape (a draw of another shape is never the main run's)
  return kSmall;
}

void GiveBack(bool byList = false);
void Waste();
void AfterEcl(void* c);
// The end of a normal window (a deep one only remembers the point).
void EndRun() {
  if (g_w.deep) {
    g_w.closed = true;
    return;
  }
  GiveBack();
}

void NoteDraw(UINT n, UINT start, INT base) {
  ++g_w.draws;
  if (g_w.view < 0) {
    const int at = ViewBound();
    g_w.view = at < g_views ? at : -1;
    if (g_w.view < 0) {
      ++g_acc.notView;
      g_w.deep = false;
      GiveBack();
      return;
    }
    ViewAcc& v = g_acc.v[g_w.view];
    ++v.windows;
    if (g_w.view >= 2) ++g_acc.lev.fWindows;
    g_w.checkAt = 2 + g_checkSeq++ % 128;
  }
  ViewAcc& v = g_acc.v[g_w.view];
  if (const uint32_t fg = sfilt::g_forgetGen.load(std::memory_order_relaxed); fg != g_w.forget) {  // the context was reset
    g_w.forget = fg, g_w.ask = true, g_w.stKnown = false;
    MissedUploads();
  }
  const bool check = g_w.draws == g_w.checkAt;
  // A small draw (2026-12-21): under kMinTris triangles by its index count it stays DCS's whatever it is, so on normal frames
  // nothing of it is looked up. Only whether it is the main run's is told, from what is noted anyway: the split filter's vertex
  // shader and b0 (the main shader's, learnt on deep frames), an R32 index buffer from offset 0, both views bound. That keeps the
  // window's end and the state reads where the whole reading puts them. Without the filter's note of the shader, before the main
  // shader is known, after a window start or a list (the bindings are asked at the next draw), on deep frames and at the checked
  // draw: read whole (SmallSurface; never pooled). Deep frames count where the two would differ (small_odd, small_miss).
  const uint32_t tris = n / 3;
  const bool isSmall = g_smallFast && g_mainCb && n < kMinTris * 3;
  const int cls = isSmall ? SmallClass(n, start, base) : -1;
  if (cls >= 0 && !g_w.deep && !check) {
    if (cls) {  // inside the run: no read, the run goes on
      g_w.run = g_w.stKnown;
      ++v.fastMain, v.fastMainTris += tris;
      ++v.surf, v.surfTris += tris, ++v.n[kSmall], v.tris[kSmall] += tris;
      if (g_w.view < 2) g_frameTris += tris;
      g_w.surf = true, g_w.lists = g_w.foreign = 0;
      if (g_w.exec < kMaxExec) g_sawSurf[g_w.exec] = true;
      return;
    }
    ++v.fastOther;  // as any draw that is not the main run's
    g_w.stKnown = false;
    if (g_w.fmt == DXGI_FORMAT_R32_UINT && !g_w.off && g_w.t[0] && g_w.t[1]) {  // likely another surface shader's: its triangles count
      ++v.surf, v.surfTris += tris, ++v.n[kSmall], v.tris[kSmall] += tris;  // towards a heavy frame as the whole reading counts them
      if (g_w.view < 2) g_frameTris += tris;
    }
    if (!g_w.surf) return;
    if (++g_w.foreign >= kForeignClose) return EndRun();
    v.maxForeignRun = std::max<uint64_t>(v.maxForeignRun, g_w.foreign);
    return;
  }
  if (g_w.ask) {
    g_w.ask = false;
    Srv* t[2] = {};
    g_ctx->VSGetShaderResources(0, 2, t);
    g_ctx->IAGetIndexBuffer(&g_w.ib, &g_w.fmt, &g_w.off);
    for (int i = 0; i < 2; ++i) {
      g_w.t[i] = t[i];
      if (t[i]) t[i]->Release();  // identities: the context holds them
    }
    if (g_w.ib) g_w.ib->Release();
  }
  if (check) CheckShadow();
  bool surface = false;
  Reason r;
  if (isSmall) {
    g_w.b0 = nullptr;
    r = SmallSurface(n, start, base, &surface);
  } else {
    r = NoteSurface(n, start, base, &surface);
  }
  const bool main = surface && (!g_mainCb || g_w.b0 == g_mainCb);
  if (cls == 1 && !main) ++g_acc.smallOdd;   // the skip would take it as the run's: the state is not read again behind it
  if (cls == 0 && main) ++g_acc.smallMiss;   // the skip would count it as another draw: the window may end sooner
  if (!main || isSmall) g_w.entry = -1;
  if (main) {
    // A small one is read where the skip would not look only behind the run's first draw: the state must not move over it.
    if (!isSmall || g_w.st0Set) JudgeState(check || g_w.deep);
    if (g_w.stBad && r == kOk) r = kState;
  } else {
    g_w.stKnown = false;
  }
  g_w.reason = r;
  if (g_w.deep) {
    ID3D11VertexShader* vs = nullptr;
    g_ctx->VSGetShader(&vs, nullptr, nullptr);
    int k = 0;
    while (k < g_vsN && g_vsSet[k] != vs) ++k;
    if (surface && r != kShape && k == g_vsN && g_vsN < kVs) g_vsTris[g_vsN] = 0, g_vsCb[g_vsN] = nullptr, g_vsSet[g_vsN++] = vs;
    if (vs) vs->Release();  // identity only
    if (surface || k < g_vsN) {
      g_w.deepTris += tris;
      if (!surface || r == kShape) g_w.deepRefused += tris;
      if (g_w.closed) g_w.deepLate += tris;
      const bool ok = r == kOk && surface && !g_w.closed;
      if (ok) g_w.deepOk += tris;
      if (k < g_vsN) {
        g_vsTris[k] += tris;
        if (g_w.b0) g_vsCb[k] = g_w.b0;
      }
      if (k == g_vsMain) g_w.mainTris += tris, g_w.mainOk += ok && main ? tris : 0;
    }
  }
  if (main) {
    g_w.run = r != kShape && g_mainCb && g_w.st0Set;
    g_w.surf = true, g_w.lists = g_w.foreign = 0;
    if (g_w.exec < kMaxExec) g_sawSurf[g_w.exec] = true;
  }
  if (g_w.closed) return;  // a deep window past the point where a normal one ends: only its coverage counts
  if (surface) {
    ++v.surf, v.surfTris += tris;
    ++v.n[r], v.tris[r] += tris;
    if (g_w.view < 2) g_frameTris += tris;
  } else {
    ++v.foreign;
  }
  if (main || !g_w.surf) return;  // before the run others may lead
  if (++g_w.foreign >= kForeignClose) return EndRun();
  v.maxForeignRun = std::max<uint64_t>(v.maxForeignRun, g_w.foreign);
}

// Time around a note on a timed frame. Faults switch the observer off.
template <class F>
inline void Timed(F&& f) {
  const uint64_t t0 = g_w.timed ? __rdtsc() : 0;
  const bool timed = g_w.timed;
  __try {
    f();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_fault = true;
    g_w.open = false;
  }
  if (timed) g_frameTicks += static_cast<double>(__rdtsc() - t0) - g_floorTicks + g_callTicks, ++g_frameCalls;
}
// The stereo terrain prototype (sps_terrain.h, [D3D] StereoTerrain); null unless it is on. g_drawAsk, before a draw goes on:
// main = one of the main run whose state is vouched for, on a normal frame; answers 0 as it came, 1 not at all, 2 then g_endAsk.
// g_endAsk also at the window's end. It leaves DCS's bindings and this observer's entries as they were.
std::atomic<int (*)(Ctx*, UINT, bool)> g_drawAsk{nullptr};
std::atomic<void (*)(Ctx*)> g_endAsk{nullptr};
inline bool Mine(Ctx* c) { return g_w.open && !g_ours && c == g_ctx && GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed); }

// After a forwarded call of ours (same context, same thread), in the cost like the notes.
inline void KeepAfter(const LeverOps* l = nullptr, bool pre = false) {
  if (!g_w.open) return;
  const uint64_t t0 = g_w.timed ? __rdtsc() : 0;
  if (KeepEntries(true) && l) l->post(pre);
  if (g_w.timed) g_frameTicks += static_cast<double>(__rdtsc() - t0) - g_floorTicks;
}

void STDMETHODCALLTYPE H_Upd(Ctx* c, ID3D11Resource* r, UINT s, const D3D11_BOX* b, const void* p, UINT rp, UINT dp) {
  const bool m = Mine(c);
  const LeverOps* const l = m ? g_ops.load(std::memory_order_acquire) : nullptr;
  bool pre = false;
  if (m) Timed([&] { NoteUpd(r, s, b, p), pre = l && l->pre(); });
  reinterpret_cast<UpdFn>(g_orig[kUpd])(c, r, s, b, p, rp, dp);
  if (m) KeepAfter(l, pre);
}
void STDMETHODCALLTYPE H_Srv(Ctx* c, UINT s, UINT n, Srv* const* v) {
  if (Mine(c)) Timed([&] { NoteSrv(s, n, v); });
  reinterpret_cast<SrvFn>(g_orig[kSrv])(c, s, n, v);
}
void STDMETHODCALLTYPE H_Ib(Ctx* c, ID3D11Buffer* b, DXGI_FORMAT f, UINT o) {
  if (Mine(c)) Timed([&] { NoteIb(b, f, o); });
  reinterpret_cast<IbFn>(g_orig[kIb])(c, b, f, o);
}
void STDMETHODCALLTYPE H_Draw(Ctx* c, UINT n, UINT s, INT b) {
  const bool m = Mine(c);
  // The compute cull lever before the stereo prototype: both act on the same draws, never on one draw together.
  const LeverOps* const l = m ? g_ops.load(std::memory_order_acquire) : nullptr;
  bool pre = false, done = false;
  int ask = 0;
  if (m) {
    if (!l) g_w.run = false;
    Timed([&] {
      g_w.entry = -1;
      NoteDraw(n, s, b);
      if (l && g_w.open) done = l->draw(n), pre = l->pre();
    });
    if (!l)
      if (auto f = g_drawAsk.load(std::memory_order_relaxed)) ask = f(c, n, g_w.open && g_w.view < 2 && g_w.run && !g_w.stBad && !g_w.deep);
  }
  if (!done && ask != 1) reinterpret_cast<DrawFn>(g_orig[kDraw])(c, n, s, b);
  if (ask == 2)
    if (auto f = g_endAsk.load(std::memory_order_relaxed)) f(c);
  if (m) KeepAfter(l, pre);
  if (l && g_w.open) Timed([&] { l->after(); });
}
extern void* const kHooks[kSlots] = {reinterpret_cast<void*>(&H_Upd), reinterpret_cast<void*>(&H_Srv),
                                     reinterpret_cast<void*>(&H_Ib), reinterpret_cast<void*>(&H_Draw)};
// The same notes from the hooks of other levers (they hold the entry in this pass).
void O_Upd(Ctx* c, ID3D11Resource* r, UINT s, const D3D11_BOX* b, const void* p) {
  if (Mine(c)) Timed([&] { NoteUpd(r, s, b, p); });
}
void O_Srv(UINT s, UINT n, Srv* const* v) {
  if (g_w.open) Timed([&] { NoteSrv(s, n, v); });
}
void O_Ib(ID3D11Buffer* b, DXGI_FORMAT f, UINT o) {
  if (g_w.open) Timed([&] { NoteIb(b, f, o); });
}

// ---------------------------------------------------------------------------
// The window
// ---------------------------------------------------------------------------
// The table in d3d11's normal state (fixation_depth.h, early_shaders.h Normalize).
void Settle() {
  const LeverOps* const l = g_ops.load(std::memory_order_acquire);
  const bool pre = l && l->pre();
  fixdepth::RevalidateTable(g_ctx);
  static const uint32_t zero[4] = {};
  if (g_tiny) g_ctx->UpdateSubresource(g_tiny, 0, nullptr, zero, 0, 0);
  if (l) l->post(pre);  // rewritten in here: put back, nothing was missed
}
void* Owners(int k) {  // the hook of another lever that may hold this entry and tells us
  return k == kUpd ? reinterpret_cast<void*>(&fixdepth::UsHook) : k == kSrv ? eshd::kRpHooks[eshd::kRpVsSrv] : k == kIb ? eshd::kRpHooks[eshd::kRpIaIb] : nullptr;
}
// Takes the entries; false (nothing changed) when one of them belongs to somebody else. again: inside an open window,
// after a command list (some entries are still ours).
bool Take(bool again = false) {
  void** vt = *reinterpret_cast<void***>(g_ctx);
  KeepCapture(vt);
  bool mine[kSlots] = {}, owner[kSlots] = {};
  for (int k = 0; k < kSlots; ++k) {
    void* const cur = vt[g_slot[k]];
    if (cur == kHooks[k]) {
      if (!again) ++g_acc.stale;  // put back by somebody who had saved it: it forwards to d3d11's entry, ours again
      mine[k] = true;
    } else if (k != kDraw && cur == Owners(k)) {
      owner[k] = true;
    } else if (Chains(k, cur)) {
      mine[k] = true;
    } else {
      if (!again) ++g_acc.takenSlot[k], g_takenAt = k, g_takenBy = cur;
      return false;
    }
  }
  if (owner[kUpd]) {
    ptiming::UploadObserverFn was = nullptr;
    if (!ptiming::g_uploadObserver.compare_exchange_strong(was, &O_Upd) && was != &O_Upd) {  // the VRS probe's
      if (!again) ++g_acc.takenSlot[kUpd], g_takenAt = kUpd, g_takenBy = reinterpret_cast<const void*>(was);
      return false;
    }
  }
  eshd::SetSetterNotes(owner[kSrv] ? &O_Srv : nullptr, owner[kIb] ? &O_Ib : nullptr);
  for (int k = 0; k < kSlots; ++k) {
    g_w.mine[k] = mine[k], g_w.owner[k] = owner[k];
    if (owner[k] && !again) ++g_acc.owner[k];
    if (!mine[k] || vt[g_slot[k]] == kHooks[k]) continue;
    g_orig[k] = vt[g_slot[k]];
    d3ds::WriteTablePointer(&vt[g_slot[k]], kHooks[k]);
  }
  g_w.vt = vt;
  return true;
}
// The entries back where they are still ours; a lost one is counted (the calls since then were not seen). byList: right
// after a command list, which rewrote some of them: nothing was missed.
void GiveBack(bool byList) {
  if (!g_w.open) return;
  if (auto f = g_endAsk.load(std::memory_order_acquire)) f(g_ctx);
  if (const LeverOps* const l = g_ops.load(std::memory_order_acquire)) l->close();
  g_w.open = false;
  bool lost = g_w.gap || *reinterpret_cast<void***>(g_ctx) != g_w.vt;
  for (int k = 0; k < kSlots; ++k)
    if (g_w.mine[k]) {
      if (g_w.vt[g_slot[k]] == kHooks[k])
        d3ds::WriteTablePointer(&g_w.vt[g_slot[k]], g_orig[k]);
      else
        lost = true;
    } else if (g_w.owner[k] && g_w.vt[g_slot[k]] != Owners(k)) {
      lost = true;  // its owner's hook is gone: the calls since then were not told
    }
  if (g_w.dsv) g_w.dsv->Release(), g_w.dsv = nullptr;
  ptiming::UploadObserverFn me = &O_Upd;
  ptiming::g_uploadObserver.compare_exchange_strong(me, nullptr);
  eshd::SetSetterNotes(nullptr, nullptr);
  if (g_w.deep && g_w.view >= 0) {
    ++g_acc.deepFrames;
    if (lost) {
      ++g_acc.deepLost;  // part of the pass went unseen: not in the coverage
    } else {
      ViewAcc& v = g_acc.v[g_w.view];
      v.deepOk += g_w.deepOk, v.deepTris += g_w.deepTris, v.deepRefusedTris += g_w.deepRefused, v.afterClose += g_w.deepLate;
      v.mainOk += g_w.mainOk, v.mainTris += g_w.mainTris;
    }
  } else if (lost && !byList) {
    ++g_acc.lost;
  }
  if (byList) ++g_acc.byList;
  if (g_w.view >= 0 && g_seq % kWasteEvery == kWasteEvery / 2 && !g_w.deep) Waste();
}
// What would have been culled for nothing: expected here, not drawn.
void Waste() {
  const int v = g_w.view;
  ViewAcc& a = g_acc.v[v];
  ++a.wasteFrames;
  const uint64_t stamp = g_seq + 1;
  const auto add = [&](const Row& r) {
    const Entry& x = g_pool.e[r.entry];
    if (x.serial == r.serial && x.state == Entry::kReady && x.drawn[v] != stamp) a.wasteTris += x.tris;
  };
  for (const Row& r : g_rows[v][(g_seq + 1) & 1]) add(r);
  if (g_pool.e.empty()) return;
  for (const Row& r : g_rows[v ^ 1][g_seq & 1]) {
    const Entry& x = g_pool.e[r.entry];
    if (x.drawn[v ^ 1] == stamp && x.drawn[v] != stamp - 1) add(r);  // not counted above
  }
}

void Audit() {
  if (!g_auStage) return;
  const int st = g_auState.load(std::memory_order_acquire);
  if (st == 1) {
    D3D11_MAPPED_SUBRESOURCE m{};
    if (g_ctx->Map(g_auStage, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m) != S_OK) return;
    g_auPtr = m.pData;
    g_auState.store(2, std::memory_order_release);
  } else if (st == 3) {
    g_ctx->Unmap(g_auStage, 0);
    g_auState.store(0, std::memory_order_relaxed);
    if (g_auEntry < g_pool.e.size()) {
      Entry& x = g_pool.e[g_auEntry];
      if (x.serial == g_auSerial && x.state != Entry::kFree) {
        ++g_acc.audits;
        if (x.hash[g_auVb] && x.hash[g_auVb] != g_auHash) {
          ++g_acc.auditChanged;
          if (g_onChanged) g_onChanged();
        }
        x.hash[g_auVb] = g_auHash;
      }
    }
  } else if (st == 0 && g_auRes) {
    ID3D11Resource* const r = g_auRes;
    g_auRes = nullptr;
    if (g_auEntry < g_pool.e.size()) g_pool.e[g_auEntry].turn = static_cast<uint8_t>(g_auVb ^ 1);
    const ULONGLONG now = GetTickCount64();
    D3D11_BUFFER_DESC d{};
    static_cast<ID3D11Buffer*>(r)->GetDesc(&d);
    if (d.Usage != D3D11_USAGE_DEFAULT) ++g_acc.auditNotDefault;
    if (d.ByteWidth > kAuditMaxBytes) {
      ++g_acc.auditBig;
    } else if (g_auSerial) {
      const D3D11_BOX box{0, 0, 0, d.ByteWidth, 1, 1};
      g_ctx->CopySubresourceRegion(g_auStage, 0, 0, 0, 0, r, 0, &box);
      g_auBytes = d.ByteWidth;
      g_auState.store(1, std::memory_order_relaxed);
    }
    g_auTick = now;
    r->Release();
  } else if (st == 0 && !g_pool.e.empty()) {
    const ULONGLONG now = GetTickCount64();
    if (now - g_auTick < kAuditMs) return;
    g_auTick = now - kAuditMs + 100;  // nothing to read: again soon
    // In turn, whether read before or not, and each patch's two buffers in turn (the boxes read both). The bound: with N
    // patches in use (drawn every frame) each has its turn every N re-reads and each buffer every 2 N, one re-read per
    // kAuditMs (and the few frames it takes): a buffer is read first within 4 N seconds, a write behind that found within 4 N more.
    for (uint32_t k = 0; k < g_pool.e.size(); ++k) {
      if (g_auNext >= g_pool.e.size()) g_auNext = 0;
      const uint32_t i = g_auNext++;
      const Entry& x = g_pool.e[i];
      if (x.state != Entry::kReady || x.seen + 1 < g_seq) continue;  // drawn in the last frame: alive
      g_auVb = x.turn;
      g_auEntry = i, g_auSerial = x.serial, g_auPick = true;
      return;
    }
  }
}

void NewFrame(uint64_t fc) {
  // the frame that ended
  if (g_seq) {
    const bool qv = g_map.learnt && (g_nf == 4 || !g_whole);  // a frame that skipped executions did not meet every view
    ++g_acc.frames;
    if (qv) ++g_acc.qvFrames;
    const bool heavy = g_frameTris >= kHeavyTris;
    if (heavy) ++g_acc.heavyFrames;
    if (g_seq % kTimeEvery == 0 && qv) {
      ++g_acc.timedFrames;
      g_acc.ticks += g_frameTicks;
      g_acc.maxTicks = std::max(g_acc.maxTicks, g_frameTicks);
      g_acc.calls += g_frameCalls;
      if (heavy) ++g_acc.timedHeavy, g_acc.ticksHeavy += g_frameTicks;
    }
    g_map.Learn(g_ftex, g_fw, g_nf);
    uint64_t out = 0;
    for (int v = 0; v < kViews; ++v) {
      uint64_t t = 0;
      for (const Row& r : g_rows[v][g_seq & 1])
        if (r.entry < g_pool.e.size() && g_pool.e[r.entry].state == Entry::kReady) t += g_pool.e[r.entry].tris;
      out = std::max(out, t * 12);
    }
    g_pool.outBytes = std::max(g_pool.outBytes, out);  // the lever's output buffer only grows
    g_pool.Fill(g_seq, g_cap.load(std::memory_order_relaxed));
    if (g_seq % 64 == 0) g_pool.Evict(g_seq);
    g_acc.live = g_pool.live, g_acc.bytes = g_pool.bytes, g_acc.outBytes = g_pool.outBytes;
    g_acc.maxBytes = std::max(g_acc.maxBytes, g_pool.bytes + g_pool.outBytes);
    if (g_swapReq.load(std::memory_order_acquire) && !g_swapDone.load(std::memory_order_relaxed)) {
      g_acc.made = g_pool.made, g_acc.filled = g_pool.filled, g_acc.fillTris = g_pool.fillTris, g_acc.died = g_pool.died;
      g_acc.evicted = g_pool.evicted, g_acc.refused = g_pool.refused;
      g_pool.made = g_pool.filled = g_pool.fillTris = g_pool.died = g_pool.evicted = g_pool.refused = 0;
      g_taken = g_acc;
      g_acc = Acc{};
      g_swapDone.store(true, std::memory_order_release);
    }
  }
  // Which executions get a window: those that had surface. One that had none this time: all are looked at in the next frame.
  bool any = false;
  for (int i = 0; i < kMaxExec; ++i) {
    if (g_hot[i] && !g_sawSurf[i]) g_relearn = true;
    g_hot[i] = g_sawSurf[i], g_sawSurf[i] = false;
    any = any || g_hot[i];
  }
  if (g_seq % kDeepEvery == kDeepEvery / 2 + 3) {  // a deep frame ended: the main surface shader, older scenes fading
    g_vsMain = -1;
    for (int k = 0; k < g_vsN; ++k) {
      if (g_vsTris[k] && (g_vsMain < 0 || g_vsTris[k] > g_vsTris[g_vsMain])) g_vsMain = k;
    }
    g_mainCb = g_vsMain < 0 ? nullptr : g_vsCb[g_vsMain];
    g_mainVs = g_vsMain < 0 ? nullptr : g_vsSet[g_vsMain];
    for (int k = 0; k < g_vsN; ++k) g_vsTris[k] /= 2;
  }
  g_frame = fc;
  ++g_seq;
  if (const int views = g_focusWant.load(std::memory_order_relaxed) && g_ops.load(std::memory_order_relaxed) ? kViews : 2; views != g_views) g_views = views, g_relearn = true;
  g_whole = g_relearn || !g_map.learnt || g_seq % kDeepEvery == kDeepEvery / 2 + 3 || (!any && g_seq % kLearnEvery == 3);
  g_relearn = false;
  g_exec = 0;
  for (int v = 0; v < kViews; ++v) g_rows[v][g_seq & 1].clear();
  g_frameTris = 0, g_frameTicks = 0, g_frameCalls = 0;
  g_nf = 0;
  DrainDeaths();
  if (const LeverOps* const l = g_ops.load(std::memory_order_acquire)) l->frame();
}

void OpenBody() {
  const uint64_t fc = perfgov::g_frames.load(std::memory_order_relaxed);
  const bool first = fc != g_frame;
  const uint64_t t0 = __rdtsc();
  double carried = 0;
  if (first) {
    const bool timedNext = (g_seq + 1) % kTimeEvery == 0;
    NewFrame(fc);
    if (timedNext) carried = static_cast<double>(__rdtsc() - t0);
    Audit();  // before the table is settled: its Map may toggle it. Not in the cost: the lever has no re-read
  }
  const uint64_t t1 = __rdtsc();
  g_w = Window{};
  g_w.exec = g_exec++;
  if (!g_whole && g_w.exec < kMaxExec && !g_hot[g_w.exec]) {
    ++g_acc.skipped;
    if (g_seq % kTimeEvery == 0) g_frameTicks += static_cast<double>(__rdtsc() - t1) + carried;
    return;
  }
  ++g_cbEpoch;
  g_w.timed = g_seq % kTimeEvery == 0;
  g_w.deep = g_seq % kDeepEvery == kDeepEvery / 2 + 3;
  if (gpt::g_opsHooked.load(std::memory_order_relaxed) || d3ds::g_vtblCount.load(std::memory_order_relaxed) > 0 ||
      fixdepth::g_cycleLatched.load(std::memory_order_relaxed) ||
      sfilt::g_afterEclProbe.load(std::memory_order_relaxed) != &AfterEcl) {  // lists would go unseen: the notes could be stale
    ++g_acc.standDown;
    return;
  }
  Settle();
  if (!Take()) {
    ++g_acc.taken;
    return;
  }
  g_w.ask = true;
  g_w.forget = sfilt::g_forgetGen.load(std::memory_order_relaxed);
  ++g_acc.windows;
  g_w.open = true;
  if (g_w.timed) g_frameTicks += static_cast<double>(__rdtsc() - t1) + carried;
}
void CloseBody() {
  if (!g_w.open) return;
  const uint64_t t0 = __rdtsc();
  const bool timed = g_w.timed;
  GiveBack();
  if (timed) g_frameTicks += static_cast<double>(__rdtsc() - t0);
}
// gb_batch.h's outermost observer: around one GBufferPass execution.
void OnPass(void*, void*, bool begin) {
  if (GetCurrentThreadId() != ptiming::g_topTid.load(std::memory_order_relaxed) || !g_ctx) return;
  g_busy.fetch_add(1, std::memory_order_acq_rel);
  if (g_on.load(std::memory_order_acquire) && !g_fault.load(std::memory_order_relaxed)) {
    __try {
      begin ? OpenBody() : CloseBody();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
      g_fault = true;
    }
  } else if (g_w.open || (g_fault.load(std::memory_order_relaxed) && g_w.vt)) {  // switched off or faulted inside a window
    __try {
      g_w.open = true;
      GiveBack();
      g_w.vt = nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
  }
  g_busy.fetch_sub(1, std::memory_order_acq_rel);
}
// Every entry of the window is still the one that reports to us (d3d11 does not rewrite the table for every list).
bool Intact() {
  void** const vt = g_w.vt;
  if (*reinterpret_cast<void***>(g_ctx) != vt) return false;
  for (int k = 0; k < kSlots; ++k)
    if (vt[g_slot[k]] != (g_w.mine[k] ? kHooks[k] : Owners(k))) return false;
  return true;
}
bool ListWrites(const void* b) { return defrec::ListOwned(static_cast<ID3D11DeviceChild*>(const_cast<void*>(b))); }
void RetakeBody() {
  // One list can be told twice: by the split filter's hook, which counts them, and by the recorder that executed it.
  const uint64_t ecl = sfilt::g_eclCount.load(std::memory_order_relaxed);
  const bool intact = Intact();
  if (intact && g_w.lists && ecl == g_w.ecl && Noted(sfilt::kHExecuteCommandList)) return;
  g_w.ecl = ecl;
  g_w.stKnown = false;
  g_w.ask = true;
  ++g_cbEpoch;  // a list of DCS's may have written them
  // The recorder's lists write its own tagged buffers only (deferred_rec.h List writes); any other may have written the camera.
  if (g_w.st0Set && !g_w.frameWritten)
    g_w.frameWritten = !defrec::t_ownedWritesEcl || ListWrites(g_w.st0.b10) || ListWrites(g_w.st0.b11);
  const bool done = ++g_w.lists >= (g_w.surf ? kListsAfter : kListsBefore);
  // A focus view's window (not served: g_views 2) ends at its first list; the targets are asked for once, the first draw asks for itself.
  const bool focus = g_views == 2 && !g_w.deep && !done && g_w.view < 0 && g_w.lists == 1 && g_map.learnt && ViewBound() >= 2;
  if (!g_w.deep && (done || focus)) {
    GiveBack(true);
    return;
  }
  g_w.closed = g_w.closed || done;
  if (intact) return;
  if (*reinterpret_cast<void***>(g_ctx) != g_w.vt) {  // another table: ours go back into the one they are in (GiveBack)
    g_w.gap = true;
    return;
  }
  Settle();
  if (!Take(true)) {
    g_w.gap = true;
    return;
  }
  ++g_acc.retakes;
}
// After a command list: d3d11 rewrote the table. The window goes back in, unless the surface is done (kListsAfter lists in a
// row behind it) or this is a focus view; a deep one always does, and what it sees from there on is not counted as reachable.
void AfterEcl(void* c) {
  if (c != g_ctx || !g_w.open || GetCurrentThreadId() != ptiming::g_topTid.load(std::memory_order_relaxed)) return;
  const uint64_t t0 = __rdtsc();
  const bool timed = g_w.timed;
  __try {
    RetakeBody();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_fault = true;
  }
  if (timed) g_frameTicks += static_cast<double>(__rdtsc() - t0);
}

// ---------------------------------------------------------------------------
// Install / stop (worker)
// ---------------------------------------------------------------------------
volatile int g_sink = 0;
__declspec(noinline) void STDMETHODCALLTYPE EmptyDraw(Ctx*, UINT, UINT, INT) { g_sink = 0; }
// One more indirect call with its check, in ticks (the part of a hook the timer does not see).
double CallTicks() {
  DrawFn volatile fn = &EmptyDraw;
  double best = 1e30;
  for (int rep = 0; rep < 5; ++rep) {
    const uint64_t a = __rdtsc();
    for (int i = 0; i < 2000; ++i) {
      volatile DWORD tid = GetCurrentThreadId();
      (void)tid;
      fn(nullptr, 0, 0, 0);
    }
    best = std::min(best, static_cast<double>(__rdtsc() - a) / 2000.0);
  }
  return best;
}

// "" or why not. dev: null = DCS's device (tests pass their own).
std::string Install(ID3D11Device* dev = nullptr, bool hookPass = true) {
  if (g_on.load()) return "";
  if (g_fault.load()) return "off for this session after a fault";
  if (d3dsub::g_installed.load()) return "[D3D] SubmitThread is on";
  for (int k = 0; k < kSlots; ++k)
    if ((g_slot[k] = DcsQv_ContextSlot(kSlotNames[k])) < 0) return "context slots unknown";
  if (!(g_floorTicks = TimerFloorTicks())) return kNoFloor;
  g_dev = dev ? (dev->AddRef(), dev) : perfmon::DcsDevice();
  if (!g_dev) return "no D3D device yet";
  g_dev->GetImmediateContext(&g_ctx);
  if (FAILED(g_ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&g_ctx1)))) g_ctx1 = nullptr;
  const char* why = nullptr;
  if (!dev && d3dproxy::Classify(g_ctx).kind == d3dproxy::kProxy) why = "DCS's context is behind a D3D proxy";
  if (!why && shadowinst::g_deviceSingleThreaded) why = "DCS's device is single threaded";
  if (!why) {
    D3D11_BUFFER_DESC d{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    if (FAILED(g_dev->CreateBuffer(&d, nullptr, &g_tiny))) g_tiny = nullptr, why = "a buffer could not be made";
    D3D11_BUFFER_DESC s{kAuditMaxBytes, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
    if (!why && FAILED(g_dev->CreateBuffer(&s, nullptr, &g_auStage))) g_auStage = nullptr;  // no re-reads then
  }
  if (!why && hookPass) {
    g_ownGbHook = gbpass::g_state == 0;
    if (!gbpass::Install()) why = "the G-buffer pass hook is not available on this build";
  }
  gbpass::ObsFn none = nullptr;
  if (!why && !gbpass::g_obs3.compare_exchange_strong(none, &OnPass)) why = "the pass observer is taken";
  if (why) {
    if (g_tiny) g_tiny->Release(), g_tiny = nullptr;
    if (g_auStage) g_auStage->Release(), g_auStage = nullptr;
    if (g_ctx1) g_ctx1->Release(), g_ctx1 = nullptr;
    g_ctx->Release(), g_ctx = nullptr;
    g_dev->Release(), g_dev = nullptr;
    return why;
  }
  void (*noProbe)(void*) = nullptr;
  if (!sfilt::g_afterEclProbe.compare_exchange_strong(noProbe, &AfterEcl) && noProbe != &AfterEcl) {  // lists unseen: stale notes
    gbpass::ObsFn me = &OnPass;
    gbpass::g_obs3.compare_exchange_strong(me, nullptr);
    if (g_ownGbHook && !gbpass::g_obs.load() && !gbpass::g_obs2.load()) gbpass::Uninstall();
    g_ownGbHook = false;
    if (g_tiny) g_tiny->Release(), g_tiny = nullptr;
    if (g_auStage) g_auStage->Release(), g_auStage = nullptr;
    if (g_ctx1) g_ctx1->Release(), g_ctx1 = nullptr;
    g_ctx->Release(), g_ctx = nullptr;
    g_dev->Release(), g_dev = nullptr;
    return "the command-list probe is taken (GapAttrib or the VRS probe)";
  }
  g_callTicks = CallTicks();
  g_pool.Clear();
  {
    std::lock_guard<std::mutex> lock(g_deathMu);
    g_session.fetch_add(1);
    g_deaths.clear();
    g_deathSeen = g_deathN.load();
  }
  for (auto& v : g_rows)
    for (auto& r : v) r.clear(), r.reserve(256);
  g_map = titem::ViewMap{};
  g_nf = g_vsN = 0, g_vsMain = -1, g_mainCb = g_mainVs = nullptr;
  g_frame = ~0ull, g_seq = 0;
  DropCbs();
  DropRs();
  for (int i = 0; i < kMaxExec; ++i) g_hot[i] = g_sawSurf[i] = false;
  g_exec = 0, g_whole = true, g_relearn = false, g_views = 2;
  g_w = Window{};
  g_acc = Acc{};
  g_auState = 0, g_auTick = GetTickCount64(), g_auNext = 0, g_auPick = false;
  g_swapReq = g_swapDone = false;
  g_on.store(true, std::memory_order_release);
  return "";
}
// The worker's part of the re-read, at every tick.
void WorkerHash() {
  if (g_auState.load(std::memory_order_acquire) != 2) return;
  g_auHash = HashBytes(g_auPtr, g_auBytes);
  g_auState.store(3, std::memory_order_release);
}
bool g_drained = true;  // the last stop: no pass was left inside our hooks
void Uninstall() {
  if (!g_on.exchange(false)) return;
  // The pass that is running gives the entries back at its end (OnPass); after it nothing of ours is in the table.
  g_drained = false;
  for (int i = 0; i < 200 && !g_drained; ++i) Sleep(5), g_drained = !g_busy.load() && !g_w.open;
  gbpass::ObsFn me = &OnPass;
  gbpass::g_obs3.compare_exchange_strong(me, nullptr);
  void (*probe)(void*) = &AfterEcl;
  sfilt::g_afterEclProbe.compare_exchange_strong(probe, nullptr);
  if (g_ownGbHook && !gbpass::g_obs.load() && !gbpass::g_obs2.load()) gbpass::Uninstall();
  g_ownGbHook = false;
  Sleep(20);
  g_session.fetch_add(1);  // the notices left on DCS's buffers stay silent (the payload is pinned)
  g_pool.Clear();
  DropCbs();
  DropRs();
  if (g_auRes) g_auRes->Release(), g_auRes = nullptr;
  // A staging buffer still mapped is released as it is: d3d11 unmaps it with the buffer.
  if (g_auStage) g_auStage->Release(), g_auStage = nullptr;
  if (g_tiny) g_tiny->Release(), g_tiny = nullptr;
  if (g_ctx1) g_ctx1->Release(), g_ctx1 = nullptr;
  if (g_ctx) g_ctx->Release(), g_ctx = nullptr;
  if (g_dev) g_dev->Release(), g_dev = nullptr;
  g_swapReq = g_swapDone = false;
}

}  // namespace ccull
