// Compute cull of the distant trees, the observer ([D3D] TreeCull=1, default 0, live; measure only). The lever on top of it
// (TreeCull=2, 3): tree_cull.h. Design: notes/tree-cull.md. As the observer nothing DCS draws changes: it looks at the billboard draws vb_spread.h's hook already meets in the
// G-buffer passes, after the spread and the packing have done their part, and sets no state.
//
// What it answers (Format below; rule and reader: docs/MEASUREMENTS.md, Retest queue):
//   recognised  trees in draws the lever could have culled / all trees of the billboard draws in the two periphery views,
//               from DCS's own instance counts (GPU copies on every kDeepEvery-th frame, read back later, never waited for).
//   trees       per periphery view and pass, and how many draws of a pass the lever would serve (its price is per draw).
//   state       what the lever needs at each such draw (State bits); every new depth, raster and blend state is written to
//               the log once (the stencil state was never captured before).
//   lists       on the same frames: the count in DCS's list equals the draw's instance count; whether a record keeps its
//               bucket (the lever reads it live; this only says what it may foresee).
//   cost        the render thread's own time of the checks the lever would add to the hook, every kTimeEvery-th frame,
//               timer floor taken off, plus its share of the tree counts' read-back: the lever asks for each once in kAskEvery
//               frames, a deep frame asks for all, so the deep frames are timed apart and divided (read_ms, in cost_ms).
//               Not in it, unlike version 1: a question in a timed frame itself, and the record of a draw the packing left.
//   lost        sampled draws (deep frames) that could not be read, or whose count could not be compared / all of them. Questions outside deep frames: ask_lost.
// Seen live (2026-12-15, Germany ramp): two of the 17 billboard draws of a view are no trees (b0 of 64 bytes, no count list). They
// have no bucket; version 1 took that for a loss and asked again every frame.
// Shares, states and batches are those of the worse of the two views: one good eye hides nothing.
//
// No hook of its own: without the spread and the packing (key off, kill switch, TreesByLimit) there is nothing to see and
// nothing to cull. Included once from main.cpp inside its anonymous namespace, after terrain_items.h.
#pragma once

#include <d3d11_3.h>

namespace tcull {

using Ctx = ID3D11DeviceContext;
uint64_t g_timeEvery = 16;  // a frame in so many is timed (a test: every one)
constexpr uint64_t kDeepEvery = 32, kDeepPhase = 21, kAskEvery = 128, kRecStale = 600;
uint32_t g_floorTrees = 100000;         // a view with fewer: no cull (a variable only for the tests)
// A draw with fewer: left to the packing. A batch costs the render thread the same whatever its size and saves GPU time by the tree;
// from about here on it saves five times its price (notes/tree-cull.md).
uint32_t g_drawTrees = 65000;
UINT BucketRow() { return (bbpk::g_rt.cullVs.st4 ? 32 : 31) * 16; }  // b0, row 31 (speedtree4.1: 32): z is the bucket
std::atomic<int> g_mode{1};               // 1 observer, 2 lever with the gate, 3 lever
std::atomic<bool> g_gateOpen{false};
bool Lever() { return g_mode.load(std::memory_order_relaxed) >= 2; }
constexpr uint64_t kNoBucket = ~0ull;     // not read, or the draw has none (wider than any bucket DCS can hold)

// ---------------------------------------------------------------------------
// Pure: the state rules
// ---------------------------------------------------------------------------
enum State : uint32_t {
  kDepthFn = 1,     // not "test on, GREATER_EQUAL, writes on"
  kStencil = 2,     // a hidden tree would write stencil
  kRaster = 4,      // bias, no depth clip, wireframe, conservative, forced samples
  kBlend = 8,       // alpha to coverage
  kDepthTex = 16,   // not one plain texture that can be read, not float depth, or another one than at the pass's first tree
  kViewport = 32,   // not one viewport over the whole depth texture, depth 0..1
  kUav = 64,        // an unordered view at the output
  kPredicate = 128,
  kInputs = 256,    // records, lists or cameras not bound where the tree shader reads them
  kStages = 512,    // a geometry or tessellation stage (without one there is no stream output either)
  kStates = 10
};
inline const char* const kStateNames[kStates] = {"depth", "stencil", "raster", "blend", "depth_tex", "viewport", "uav", "predicate", "inputs", "stages"};

inline uint32_t JudgeDepth(const D3D11_DEPTH_STENCIL_DESC& d) {
  uint32_t r = 0;
  if (!d.DepthEnable || d.DepthFunc != D3D11_COMPARISON_GREATER_EQUAL || d.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ALL) r |= kDepthFn;
  // A hidden tree fails the stencil test or the depth test. Under ALWAYS the first cannot happen: that operation never runs
  // (DCS: ALWAYS, REPLACE on stencil fail and on pass, KEEP on depth fail).
  const auto keeps = [](const D3D11_DEPTH_STENCILOP_DESC& f) {
    return (f.StencilFailOp == D3D11_STENCIL_OP_KEEP || f.StencilFunc == D3D11_COMPARISON_ALWAYS) && f.StencilDepthFailOp == D3D11_STENCIL_OP_KEEP;
  };
  if (d.StencilEnable && d.StencilWriteMask && !(keeps(d.FrontFace) && keeps(d.BackFace))) r |= kStencil;
  return r;
}
inline uint32_t JudgeRaster(const D3D11_RASTERIZER_DESC2& d) {
  return d.FillMode != D3D11_FILL_SOLID || d.DepthBias != 0 || d.SlopeScaledDepthBias != 0.0f || !d.DepthClipEnable || d.ForcedSampleCount != 0 ||
                 d.ConservativeRaster != D3D11_CONSERVATIVE_RASTERIZATION_MODE_OFF
             ? kRaster
             : 0u;
}
inline uint32_t JudgeTexture(const D3D11_TEXTURE2D_DESC& t, const D3D11_DEPTH_STENCIL_VIEW_DESC& v) {
  if (t.SampleDesc.Count != 1 || t.ArraySize != 1 || v.ViewDimension != D3D11_DSV_DIMENSION_TEXTURE2D || v.Texture2D.MipSlice != 0 ||
      !(t.BindFlags & D3D11_BIND_SHADER_RESOURCE) || v.Flags != 0 ||
      (v.Format != DXGI_FORMAT_D32_FLOAT && v.Format != DXGI_FORMAT_D32_FLOAT_S8X24_UINT))  // fixed point would round to equal
    return kDepthTex;
  return 0;
}
inline uint32_t JudgeViewport(UINT n, const D3D11_VIEWPORT& p, float w, float h) {
  return n != 1 || p.TopLeftX != 0 || p.TopLeftY != 0 || p.Width != w || p.Height != h || p.MinDepth != 0 || p.MaxDepth != 1 ? kViewport : 0u;
}
inline uint32_t JudgeTarget(const D3D11_TEXTURE2D_DESC& t, const D3D11_DEPTH_STENCIL_VIEW_DESC& v, UINT nVp, const D3D11_VIEWPORT& p) {
  return JudgeTexture(t, v) | JudgeViewport(nVp, p, static_cast<float>(t.Width), static_cast<float>(t.Height));
}
// The vertices of a tree mesh (72 bytes each): two cards, standing (type 4) and flat (type 5), finite. Else the cull has
// no bounds for it.
bool CardsKnown(const uint8_t* v, unsigned nVtx = 10) {
  for (unsigned k = 0; k < nVtx; ++k) {
    float f[18];
    memcpy(f, v + k * 72, sizeof(f));
    if (f[13] != 4.0f && f[13] != 5.0f) return false;
    for (int i : {0, 1, 2, 9, 10, 11, 12})
      if (!std::isfinite(f[i])) return false;
  }
  return true;
}

// What the lever would do with a draw, the first that holds.
enum Reason : int {
  kOk,        // cull it
  kUnpacked,  // the packing left it (or is off)
  kNew,       // its tree count not read back yet
  kFew,       // under g_drawTrees
  kThin,      // the view had under g_floorTrees the last time
  kCards,     // a mesh without bounds
  kBadState,
  kShader,    // not a vertex shader the bounds are for, or a pixel shader of DCS's writes depth
  kReasons
};
inline const char* const kReasonNames[kReasons] = {"ok", "unpacked", "new", "few", "thin", "cards", "state", "shader"};

struct ViewAcc {
  uint64_t passes = 0, draws = 0, fewer = 0;
  uint64_t why[kReasons] = {};
  uint64_t state[kStates] = {};
  // deep frames
  uint64_t deepPasses = 0, underFloor = 0, trees = 0, maxTrees = 0;
  uint64_t whyTrees[kReasons] = {};
  uint64_t cut = 0;  // the lever's: batches culled
};
struct Acc {
  uint64_t frames = 0, treeFrames = 0, otherPasses = 0, noTarget = 0;
  uint64_t timedFrames = 0, timedDraws = 0;
  double ticks = 0, maxTicks = 0, readTicks = 0;
  uint64_t samples = 0, lost = 0, uncompared = 0, unverified = 0, badCount = 0, badArgs = 0, bucketChanged = 0, asks = 0, full = 0, askLost = 0;
  uint64_t packedSamples = 0, counted = 0, deepFrames = 0;  // counted: the list's count could be compared
  ViewAcc v[2];
  // the lever's: frames with trees and the gate shut, frames with a culled batch; the shaders' counters (batches, refused, trees, kept);
  // identity checks per view, and those that differed or could not be made
  uint64_t closed = 0, cutFrames = 0, gpu[4] = {}, checks[2] = {}, controls[2] = {}, checkBad = 0, controlBad = 0, unable = 0;
  double cutTicks = 0;  // of ticks: the cull itself
  int unsettled = 0;    // DCS's tree shaders the packing is still comparing (bb_pack.h EndRound), at the window's end
  bool views = true;    // the four views told apart (g_map), at the window's end
};
inline void Merge(Acc& a, const Acc& b) {
  uint64_t* const x[] = {&a.frames, &a.treeFrames, &a.otherPasses, &a.noTarget, &a.timedFrames, &a.timedDraws, &a.samples,
                         &a.lost, &a.badCount, &a.badArgs, &a.bucketChanged, &a.asks, &a.full, &a.packedSamples, &a.counted, &a.deepFrames, &a.askLost, &a.uncompared, &a.unverified};
  const uint64_t y[] = {b.frames, b.treeFrames, b.otherPasses, b.noTarget, b.timedFrames, b.timedDraws, b.samples,
                        b.lost, b.badCount, b.badArgs, b.bucketChanged, b.asks, b.full, b.packedSamples, b.counted, b.deepFrames, b.askLost, b.uncompared, b.unverified};
  static_assert(std::size(x) == std::size(y), "Merge");
  for (size_t i = 0; i < std::size(x); ++i) *x[i] += y[i];
  a.closed += b.closed, a.cutFrames += b.cutFrames, a.checkBad += b.checkBad, a.controlBad += b.controlBad, a.unable += b.unable;
  a.cutTicks += b.cutTicks;
  for (int i = 0; i < 4; ++i) a.gpu[i] += b.gpu[i];
  for (int i = 0; i < 2; ++i) a.checks[i] += b.checks[i], a.controls[i] += b.controls[i], a.v[i].cut += b.v[i].cut;
  a.ticks += b.ticks, a.readTicks += b.readTicks, a.maxTicks = std::max(a.maxTicks, b.maxTicks);
  for (int i = 0; i < 2; ++i) {
    ViewAcc& p = a.v[i];
    const ViewAcc& q = b.v[i];
    p.passes += q.passes, p.draws += q.draws, p.fewer += q.fewer;
    for (int k = 0; k < kReasons; ++k) p.why[k] += q.why[k], p.whyTrees[k] += q.whyTrees[k];
    for (int k = 0; k < kStates; ++k) p.state[k] += q.state[k];
    p.deepPasses += q.deepPasses, p.underFloor += q.underFloor, p.trees += q.trees;
    p.maxTrees = std::max(p.maxTrees, q.maxTrees);
  }
}
inline double Pct(uint64_t n, uint64_t d) { return d ? 100.0 * static_cast<double>(n) / static_cast<double>(d) : -1.0; }
// The worse view; -1 if either was not measured.
template <class F>
double Worse(const Acc& a, bool low, F f) {
  const double x = f(a.v[0]), y = f(a.v[1]);
  return x < 0 || y < 0 ? -1.0 : low ? std::min(x, y) : std::max(x, y);
}
inline double Recognised(const Acc& a) {
  return Worse(a, true, [](const ViewAcc& v) { return Pct(v.whyTrees[kOk], v.trees); });
}
// Of the draws the lever would serve by everything else: those whose state is not as assumed.
inline double StateOff(const Acc& a) {
  return Worse(a, false, [](const ViewAcc& v) { return Pct(v.why[kBadState], v.why[kBadState] + v.why[kOk]); });
}
// Draws the lever would serve in a pass: the bench's price is for two.
inline double Served(const Acc& a) {
  return Worse(a, false, [](const ViewAcc& v) { return v.passes ? static_cast<double>(v.why[kOk]) / static_cast<double>(v.passes) : -1.0; });
}
// The read-back's share of a frame.
inline double ReadMs(const Acc& a, double tscHz) {
  return a.deepFrames && tscHz > 0 ? a.readTicks / static_cast<double>(a.deepFrames) / static_cast<double>(kAskEvery) * 1000.0 / tscHz : -1.0;
}
inline double CostMs(const Acc& a, double tscHz) {
  return a.timedFrames && a.deepFrames && tscHz > 0 ? a.ticks / static_cast<double>(a.timedFrames) * 1000.0 / tscHz + ReadMs(a, tscHz) : -1.0;
}
// Mean trees of a pass in the view with fewer of them.
inline double TreesMin(const Acc& a) {
  double r = -1;
  for (const ViewAcc& v : a.v) {
    if (!v.deepPasses) return -1;
    const double m = static_cast<double>(v.trees) / static_cast<double>(v.deepPasses);
    r = r < 0 ? m : std::min(r, m);
  }
  return r;
}
// what: "window" (since the last line) or "total" (since the observer started; the verdict reads the last one).
// dcsFrames: frames DCS drew meanwhile, also those without the hook.
inline std::vector<std::string> Format(const Acc& a, const char* what, double sec, uint64_t dcsFrames, double tscHz) {
  std::vector<std::string> out;
  char b[1000];
  const auto U = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  snprintf(b, sizeof(b),
           "tree cull %s: v=2 sec=%.1f dcs_frames=%llu frames=%llu tree_frames=%llu timed_frames=%llu cost_ms=%.6f read_ms=%.6f cost_max_ms=%.4f "
           "timed_draws=%llu recognised_pct=%.4f state_off_pct=%.5f served_per_pass=%.4f trees_min=%.1f samples=%llu lost_pct=%.7f counted_pct=%.7f bad_count=%llu "
           "bad_args=%llu bucket_changed=%llu asks=%llu full=%llu other_pass=%llu no_target=%llu ask_lost=%llu uncompared=%llu unverified=%llu",
           what, sec, U(dcsFrames), U(a.frames), U(a.treeFrames), U(a.timedFrames), CostMs(a, tscHz), ReadMs(a, tscHz),
           tscHz > 0 ? a.maxTicks * 1000.0 / tscHz : -1.0, U(a.timedDraws), Recognised(a), StateOff(a), Served(a), TreesMin(a), U(a.samples),
           Pct(a.lost + a.full + a.uncompared, a.samples + a.lost + a.full), Pct(a.counted, a.packedSamples), U(a.badCount), U(a.badArgs), U(a.bucketChanged), U(a.asks), U(a.full), U(a.otherPasses), U(a.noTarget), U(a.askLost), U(a.uncompared), U(a.unverified));
  out.push_back(b);
  for (int i = 0; i < 2; ++i) {
    const ViewAcc& v = a.v[i];
    int n = snprintf(b, sizeof(b), "tree cull %s view: view=%d passes=%llu draws=%llu fewer=%llu deep_passes=%llu trees=%.0f trees_max=%llu "
                     "under_floor_pct=%.1f recognised_pct=%.2f", what, i, U(v.passes), U(v.draws), U(v.fewer), U(v.deepPasses),
                     v.deepPasses ? static_cast<double>(v.trees) / static_cast<double>(v.deepPasses) : -1.0, U(v.maxTrees),
                     Pct(v.underFloor, v.deepPasses), Pct(v.whyTrees[kOk], v.trees));
    for (int k = 0; k < kReasons && n < static_cast<int>(sizeof(b)) - 64; ++k)
      n += snprintf(b + n, sizeof(b) - n, " %s=%llu/%.1f", kReasonNames[k], U(v.why[k]), Pct(v.whyTrees[k], v.trees));
    for (int k = 0; k < kStates && n < static_cast<int>(sizeof(b)) - 48; ++k)
      n += snprintf(b + n, sizeof(b) - n, " off_%s=%llu", kStateNames[k], U(v.state[k]));
    out.push_back(b);
  }
  return out;
}

// ---------------------------------------------------------------------------
// Render thread
// ---------------------------------------------------------------------------
std::atomic<bool> g_on{false}, g_fault{false}, g_swapReq{false}, g_swapDone{false}, g_restart{false};
double g_floorTicks = 0;
Acc g_acc, g_taken;

// A draw record of DCS's: an argument buffer (AddRef'd: its address means it) and an offset.
struct Rec {
  ID3D11Buffer* args = nullptr;
  UINT off = 0;
  int view = 0;  // each view has its own lists
  bool known = false, waiting = false;
  uint64_t bucket = kNoBucket;  // as last read back
  uint32_t trees = 0;
  const void* vb = nullptr;
  int cards = -1;  // bb_pack.h MeshCards: 1 bounds known, 0 not, -1 not read yet
  uint64_t asked = 0, seen = 0;
};
std::vector<Rec> g_recs;
constexpr size_t kMaxRecs = 256;
struct Known {
  IUnknown* o = nullptr;  // AddRef'd; null = the default state
  uint32_t bad = 0;
};
constexpr int kMaxKnown = 16;
struct KnownSet {
  Known k[kMaxKnown];
  int n = 0;
} g_dss, g_rss, g_bss, g_pss;

// One staging buffer per frame that asks. A row per draw.
constexpr uint32_t kWindow = 256;  // counts of the list copied with a draw: its bucket is known only once the copy is read
struct Row {
  uint32_t args[5], pad0[3], cb[4], pad1[4], counts[kWindow];
};
static_assert(sizeof(Row) == 1088);
constexpr int kRows = 128, kStaging = 4, kMaxPasses = 16;
struct RowInfo {
  int rec = -1, view = 0, pass = 0, why = kOk;
  uint32_t ni = 18;  // the indices its mesh has
  bool deep = false, bucket = false;
  uint32_t list = 0, first = 0, num = 0;  // the list's length (0: none that could be read) and which counts were copied
};
struct Stage {
  ID3D11Buffer* b = nullptr;
  int n = 0, passes = 0;
  uint64_t frame = 0;
  bool open = false, busy = false;
  RowInfo r[kRows];
};
Stage g_stage[kStaging];
int g_cur = -1;

struct PassNow {
  bool first = true, periphery = false, unknown = false;  // unknown: not one of the four views either
  int view = -1, n = 0, deepPass = -1;
  const void* tex = nullptr;  // the first tree draw's depth texture: compared only
  ID3D11DepthStencilView* dsv = nullptr;  // its view, AddRef'd until the pass ends: the same view is the same texture
  uint32_t texBad = 0;        // what is wrong with that texture
  float w = 0, h = 0;
  uint64_t trees = 0;         // by the last read-back
};
PassNow g_p;
titem::ViewMap g_map;
const void* g_ftex[4] = {};
uint32_t g_fw[4] = {};
int g_nf = 0, g_prevDraws[2] = {};  // g_nf 5: more than four textures, not the Quad Views shape
uint64_t g_viewTrees[2] = {};
std::vector<int> g_order[2];  // per view: which record the n-th draw of a pass had the last time
uint64_t g_frame = ~0ull, g_seq = 0;
bool g_timed = false, g_deep = false, g_frameTrees = false;
bool g_frameCut = false;
double g_frameTicks = 0, g_readNow = 0, g_cutNow = 0;
uint64_t g_frameDraws = 0;

// tree_cull.h
void CutFrame(Ctx* c);
bool Cut(Ctx* c, ID3D11Device* d, ID3D11Buffer* vb, uint32_t trees);
void ResetCut();
bool g_keepPairs = false;  // render thread
void ReleaseLever();
ID3D11DeviceContext1* CutCtx();

template <class T>
void Rel(T*& p) {
  if (p) p->Release(), p = nullptr;
}
// What the state check read of a draw that is about to be culled, kept (AddRef'd) so that the cull need not ask d3d11 again. Null: ask.
struct Seen {
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11ShaderResourceView* vs[4] = {};  // records, ids, offsets, counts
  ID3D11Buffer* cb[3] = {};              // b0, b10, b11
  UINT first[3] = {}, num[3] = {};
} g_seen;
void GetLists(Ctx* c, VsSlots at, ID3D11ShaderResourceView** v) {
  const bool row = at.counts == at.records + 3;
  c->VSGetShaderResources(at.records, row ? 4 : 3, v);
  if (!row) c->VSGetShaderResources(at.counts, 1, v + 3);
}
void DropSeen() {
  for (auto*& x : g_seen.rtv) Rel(x);
  Rel(g_seen.dsv);
  for (auto*& x : g_seen.vs) Rel(x);
  for (auto*& x : g_seen.cb) Rel(x);
}
// A draw the observer wanted to read and could not. unverified: packed draws of deep frames whose list count was never compared, for
// whatever reason: the same fault could be behind all of them.
void Lost(bool deep, bool packed) {
  ++(deep ? g_acc.lost : g_acc.askLost);
  if (deep && packed) ++g_acc.unverified;
}
void Full(bool packed) {
  ++g_acc.full;
  if (packed) ++g_acc.unverified;
}
// Render thread (a mission's reset, vb_spread.h ReleaseCache), or the worker once nothing of ours is under way there
// (early_shaders.h Drained).
void Reset() {
  for (Rec& r : g_recs) Rel(r.args);
  g_recs.clear();
  for (Stage& s : g_stage) {
    for (int i = 0; s.busy && i < s.n; ++i)
      if (s.r[i].rec >= 0) Lost(s.r[i].deep, s.r[i].why != kUnpacked);  // never read: not left out in silence
    s.open = s.busy = false, s.n = 0;
  }
  g_cur = -1;
  g_map = titem::ViewMap{};
  g_nf = 0;
  g_prevDraws[0] = g_prevDraws[1] = 0;
  g_viewTrees[0] = g_viewTrees[1] = 0;
  g_order[0].clear(), g_order[1].clear();
  Rel(g_p.dsv);
  g_p = PassNow{};
  DropSeen();
  ResetCut();
}
void ReleaseAll() {
  Reset();
  ReleaseLever();
  for (Stage& s : g_stage) Rel(s.b);
  for (KnownSet* k : {&g_dss, &g_rss, &g_bss, &g_pss}) {
    for (int i = 0; i < k->n; ++i) Rel(k->k[i].o);
    *k = KnownSet{};
  }
}

// The verdict of a state object, made once per object (kept alive, so its address stays its own).
template <class F>
uint32_t KnownState(KnownSet& k, IUnknown* o, F judge) {
  for (int i = 0; i < k.n; ++i)
    if (k.k[i].o == o) return k.k[i].bad;
  const uint32_t bad = judge();
  if (k.n < kMaxKnown) {
    if (o) o->AddRef();
    k.k[k.n++] = Known{o, bad};
  }
  return bad;
}
uint32_t DepthOf(ID3D11DepthStencilState* s, UINT ref) {
  return KnownState(g_dss, s, [&] {
    D3D11_DEPTH_STENCIL_DESC d{};
    if (s)
      s->GetDesc(&d);
    else
      d.DepthEnable = TRUE, d.DepthFunc = D3D11_COMPARISON_LESS, d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    const uint32_t bad = JudgeDepth(d);
    vbsp::Note("tree cull: depth state at a tree draw: depth %d write %d func %d, stencil %d read %02x write %02x ref %u, fail/depth fail/pass/func "
               "front %d/%d/%d/%d back %d/%d/%d/%d -> %s",
               d.DepthEnable, d.DepthWriteMask, d.DepthFunc, d.StencilEnable, d.StencilReadMask, d.StencilWriteMask, ref, d.FrontFace.StencilFailOp,
               d.FrontFace.StencilDepthFailOp, d.FrontFace.StencilPassOp, d.FrontFace.StencilFunc, d.BackFace.StencilFailOp,
               d.BackFace.StencilDepthFailOp, d.BackFace.StencilPassOp, d.BackFace.StencilFunc, bad ? "NOT as assumed" : "as assumed");
    return bad;
  });
}
uint32_t RasterOf(ID3D11RasterizerState* s) {
  return KnownState(g_rss, s, [&] {
    D3D11_RASTERIZER_DESC2 d{};
    d.FillMode = D3D11_FILL_SOLID, d.CullMode = D3D11_CULL_BACK, d.DepthClipEnable = TRUE;
    if (s) {
      ID3D11RasterizerState2* s2 = nullptr;
      if (SUCCEEDED(s->QueryInterface(__uuidof(ID3D11RasterizerState2), reinterpret_cast<void**>(&s2))) && s2) {
        s2->GetDesc2(&d);
        s2->Release();
      } else {
        D3D11_RASTERIZER_DESC o{};
        s->GetDesc(&o);
        d.FillMode = o.FillMode, d.CullMode = o.CullMode, d.DepthBias = o.DepthBias, d.SlopeScaledDepthBias = o.SlopeScaledDepthBias;
        d.DepthClipEnable = o.DepthClipEnable, d.ScissorEnable = o.ScissorEnable;
      }
    }
    const uint32_t bad = JudgeRaster(d);
    vbsp::Note("tree cull: raster state at a tree draw: fill %d cull %d bias %d/%g clip %d scissor %d forced samples %u conservative %d -> %s",
               d.FillMode, d.CullMode, d.DepthBias, d.SlopeScaledDepthBias, d.DepthClipEnable, d.ScissorEnable, d.ForcedSampleCount,
               d.ConservativeRaster, bad ? "NOT as assumed" : "as assumed");
    return bad;
  });
}
uint32_t BlendOf(ID3D11BlendState* s) {
  return KnownState(g_bss, s, [&] {
    D3D11_BLEND_DESC d{};
    if (s) s->GetDesc(&d);
    vbsp::Note("tree cull: blend state at a tree draw: alpha to coverage %d -> %s", d.AlphaToCoverageEnable,
               d.AlphaToCoverageEnable ? "NOT as assumed" : "as assumed");
    return d.AlphaToCoverageEnable ? static_cast<uint32_t>(kBlend) : 0u;
  });
}

// -1: the table is full of records still in use.
int FindRec(ID3D11Buffer* args, UINT off) {
  std::vector<int>& order = g_order[g_p.view];
  const size_t n = static_cast<size_t>(g_p.n - 1);  // DCS keeps its order from frame to frame
  if (n >= order.size() && n < kMaxRecs) order.resize(n + 1, -1);
  if (n < order.size() && order[n] >= 0 && order[n] < static_cast<int>(g_recs.size())) {
    const Rec& r = g_recs[order[n]];
    if (r.args == args && r.off == off && r.view == g_p.view) return order[n];
  }
  int at = -1;
  for (size_t i = 0; i < g_recs.size(); ++i) {
    const Rec& r = g_recs[i];
    if (r.args == args && r.off == off && r.view == g_p.view) {
      if (n < order.size()) order[n] = static_cast<int>(i);
      return static_cast<int>(i);
    }
    if (!r.waiting && r.seen + kRecStale < g_seq) at = static_cast<int>(i);
  }
  if (g_recs.size() < kMaxRecs) at = static_cast<int>(g_recs.size()), g_recs.emplace_back();
  if (at < 0) return -1;
  Rec& r = g_recs[at];
  Rel(r.args);
  r = Rec{};
  args->AddRef();
  r.args = args, r.off = off, r.view = g_p.view;
  return at;
}
Stage* StageNow(ID3D11Device* d) {
  if (g_cur >= 0) return &g_stage[g_cur];
  for (int i = 0; i < kStaging; ++i) {
    Stage& s = g_stage[i];
    if (s.busy) continue;
    if (!s.b) {
      D3D11_BUFFER_DESC bd{sizeof(Row) * kRows, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
      if (FAILED(d->CreateBuffer(&bd, nullptr, &s.b))) return s.b = nullptr, g_fault = true, nullptr;
    }
    s.n = s.passes = 0, s.frame = g_seq, s.open = s.busy = true;
    g_cur = i;
    return &s;
  }
  return nullptr;
}
bool Copy(Ctx* c, Stage& s, int row, size_t at, ID3D11Buffer* from, uint64_t byte, UINT bytes) {
  D3D11_BUFFER_DESC bd{};
  from->GetDesc(&bd);
  if (byte + bytes > bd.ByteWidth) return false;
  const D3D11_BOX b{static_cast<UINT>(byte), 0, 0, static_cast<UINT>(byte) + bytes, 1, 1};
  c->CopySubresourceRegion(s.b, 0, static_cast<UINT>(row * sizeof(Row) + at), 0, 0, from, 0, &b);
  return true;
}
// The bucket's row of the draw's own b0.
bool CopyBucket(Ctx* c, Stage& s, int row) {
  ID3D11Buffer* cb = nullptr;
  UINT first = 0, num = 0;
  ID3D11DeviceContext1* c1 = nullptr;
  if (SUCCEEDED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&c1))) && c1) {
    c1->VSGetConstantBuffers1(0, 1, &cb, &first, &num);
    c1->Release();
  } else {
    c->VSGetConstantBuffers(0, 1, &cb);
  }
  if (!cb) return false;
  if (num && num * 16 < BucketRow() + 16) return cb->Release(), false;  // the shader would read 0 there
  const bool ok = Copy(c, s, row, offsetof(Row, cb), cb, first * 16ull + BucketRow(), 16);
  cb->Release();
  return ok;
}
// The counts the tree shader can read (VS t7, or where a known one has them), kWindow of them: from 0, or around the bucket as last read. False: no list to read.
bool CopyCounts(Ctx* c, Stage& s, int row, uint64_t bucket, RowInfo& q) {
  ID3D11ShaderResourceView* t = nullptr;
  c->VSGetShaderResources(bbpk::g_rt.cullVs ? bbpk::g_rt.cullVs.counts : 7, 1, &t);
  if (!t) return false;
  D3D11_SHADER_RESOURCE_VIEW_DESC v{};
  t->GetDesc(&v);
  ID3D11Resource* o = nullptr;
  t->GetResource(&o);
  t->Release();
  ID3D11Buffer* b = nullptr;
  if (o) o->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&b)), o->Release();
  if (!b) return false;
  D3D11_BUFFER_DESC bd{};
  b->GetDesc(&bd);  // one uint an element, or this is not where the shader reads
  bool ok = v.ViewDimension == D3D11_SRV_DIMENSION_BUFFER && v.Buffer.NumElements &&
            (v.Format == DXGI_FORMAT_R32_UINT || (v.Format == DXGI_FORMAT_UNKNOWN && bd.StructureByteStride == 4));
  if (ok) {
    const uint32_t n = v.Buffer.NumElements, first = bucket < n ? static_cast<uint32_t>(bucket) / kWindow * kWindow : 0, num = std::min(kWindow, n - first);
    ok = Copy(c, s, row, offsetof(Row, counts), b, (static_cast<uint64_t>(v.Buffer.FirstElement) + first) * 4, num * 4);
    if (ok) q.list = n, q.first = first, q.num = num;
  }
  b->Release();
  return ok;
}

void ReadStage(Ctx* c, Stage& s) {
  D3D11_MAPPED_SUBRESOURCE m{};
  const HRESULT h = c->Map(s.b, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);  // never a waiting Map (vb_spread.h)
  if (h == DXGI_ERROR_WAS_STILL_DRAWING && g_seq < s.frame + 120) return;
  s.busy = s.open = false;
  if (FAILED(h)) {
    if (h != DXGI_ERROR_WAS_STILL_DRAWING) g_fault = true;  // the device is gone
    for (int i = 0; i < s.n; ++i)
      if (s.r[i].rec >= 0) g_recs[s.r[i].rec].waiting = false, Lost(s.r[i].deep, s.r[i].why != kUnpacked);
    return;
  }
  uint64_t trees[kMaxPasses] = {};
  int view[kMaxPasses];
  for (int& v : view) v = -1;
  for (int i = 0; i < s.n; ++i) {
    const RowInfo& ri = s.r[i];
    if (ri.rec < 0) continue;
    const Row& w = static_cast<const Row*>(m.pData)[i];  // only what is needed of it is read
    Rec& r = g_recs[ri.rec];
    r.waiting = false;
    const uint64_t bucket = ri.bucket ? w.cb[2] : kNoBucket;
    if (r.bucket != kNoBucket && bucket != kNoBucket && r.bucket != bucket) ++g_acc.bucketChanged;
    if (ri.deep) {
      ++g_acc.samples;
      if (ri.why != kUnpacked) {  // the rest may be no trees at all
        ++g_acc.packedSamples;
        if (w.args[0] != ri.ni || w.args[2] || w.args[3] || w.args[4]) ++g_acc.badArgs;
        if (ri.list && bucket != kNoBucket && bucket >= ri.list) {
          ++g_acc.counted, ++g_acc.badCount;  // outside what the shader can read
        } else if (ri.list && bucket >= ri.first && bucket < static_cast<uint64_t>(ri.first) + ri.num) {
          ++g_acc.counted;
          if (w.counts[bucket - ri.first] != w.args[1]) ++g_acc.badCount;
        } else {
          ++g_acc.uncompared, ++g_acc.unverified;  // no list, or the bucket lies outside the copied part: never left out in silence
        }
      }
      ViewAcc& v = g_acc.v[ri.view];
      v.trees += w.args[1], v.whyTrees[ri.why] += w.args[1];
      trees[ri.pass] += w.args[1], view[ri.pass] = ri.view;
    }
    r.known = true, r.trees = w.args[1];
    if (bucket != kNoBucket) r.bucket = bucket;
  }
  c->Unmap(s.b, 0);
  for (int i = 0; i < kMaxPasses; ++i) {
    if (view[i] < 0) continue;
    ViewAcc& v = g_acc.v[view[i]];
    ++v.deepPasses;
    v.maxTrees = std::max(v.maxTrees, trees[i]);
    if (trees[i] < g_floorTrees) ++v.underFloor;
  }
}

void EndPass() {
  if (!g_p.first && g_p.periphery) {
    if (g_p.n < g_prevDraws[g_p.view]) ++g_acc.v[g_p.view].fewer;
    g_prevDraws[g_p.view] = g_p.n;
    g_viewTrees[g_p.view] = g_p.trees;
  }
  Rel(g_p.dsv);
  g_p = PassNow{};
}
// Counts of packed draws still on their way: no total is given out meanwhile, it would not tell what they say. They come back or
// expire (ReadStage) within 120 frames, and no new ones are asked for while a total waits (NewFrame): it always comes.
bool Underway() {
  for (const Stage& s : g_stage)
    for (int i = 0; s.busy && i < s.n; ++i)
      if (s.r[i].rec >= 0 && s.r[i].deep && s.r[i].why != kUnpacked) return true;
  return false;
}
void NewFrame(Ctx* c, uint64_t frame) {
  if (g_restart.exchange(false)) {  // switched on again: nothing of the last time but the proven shaders of this mission
    g_keepPairs = true;
    Reset();
    g_keepPairs = false;
    g_acc = Acc{};
    g_frame = ~0ull;
  }
  EndPass();
  if (g_frame != ~0ull) {
    ++g_acc.frames;
    if (g_frameTrees) ++g_acc.treeFrames;
    if (g_deep && g_frameTrees) ++g_acc.deepFrames;
    if (g_timed && g_frameTrees)
      ++g_acc.timedFrames, g_acc.ticks += g_frameTicks, g_acc.maxTicks = std::max(g_acc.maxTicks, g_frameTicks), g_acc.timedDraws += g_frameDraws, g_acc.cutTicks += g_cutNow;
    if (g_frameCut) ++g_acc.cutFrames;
    if (g_frameTrees && g_mode.load(std::memory_order_relaxed) == 2 && !g_gateOpen.load(std::memory_order_relaxed)) ++g_acc.closed;
    g_map.Learn(g_ftex, g_fw, g_nf);
  }
  if (g_cur >= 0) g_stage[g_cur].open = false, g_cur = -1;
  g_frame = frame;
  ++g_seq;
  g_nf = 0;
  g_timed = g_seq % g_timeEvery == 0;
  const bool totalWaits = g_swapReq.load(std::memory_order_acquire) && !g_swapDone.load(std::memory_order_relaxed);
  g_deep = g_map.learnt && !totalWaits && !Lever() && g_seq % kDeepEvery == kDeepPhase;  // not before the views are known
  g_frameTrees = g_frameCut = false;
  g_frameTicks = g_cutNow = 0;
  g_frameDraws = 0;
  g_readNow = 0;
  for (Stage& s : g_stage)
    if (s.busy && !s.open && s.frame + 3 <= g_seq) {
      const uint64_t t0 = __rdtsc();
      ReadStage(c, s);
      g_readNow += static_cast<double>(__rdtsc() - t0);
    }
  g_acc.readTicks += g_readNow;
  if (Lever()) CutFrame(c);
  if (g_swapReq.load(std::memory_order_acquire) && !g_swapDone.load(std::memory_order_relaxed) && !Underway()) {
    g_taken = g_acc;
    for (const bbpk::VsEntry& v : bbpk::g_vs) g_taken.unsettled += !v.flat && v.state < 2 && v.rounds > 0;
    g_taken.views = g_map.learnt;
    g_acc = Acc{};
    g_swapDone.store(true, std::memory_order_release);
  }
}

// The bound depth view (AddRef'd, null: none), with rtv the eight targets too; *bad: kUav with an unordered view at the output.
ID3D11DepthStencilView* TargetNow(Ctx* c, ID3D11Device* d, uint32_t* bad, ID3D11RenderTargetView** rtv) {
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11UnorderedAccessView* u[D3D11_1_UAV_SLOT_COUNT] = {};
  static ID3D11Device* s_dev = nullptr;  // compared only
  static UINT s_slots = 0;
  if (d != s_dev || !s_slots) s_dev = d, s_slots = d->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1 ? D3D11_1_UAV_SLOT_COUNT : D3D11_PS_CS_UAV_REGISTER_COUNT;
  c->OMGetRenderTargetsAndUnorderedAccessViews(rtv ? 8 : 0, rtv, &dsv, 0, s_slots, u);
  for (ID3D11UnorderedAccessView*& x : u)
    if (x) *bad |= kUav, x->Release();
  return dsv;
}
// The pass's depth texture, judged once; the view is kept for the pass (g_p).
void LearnTarget(ID3D11DepthStencilView* dsv) {
  g_p.dsv = dsv, g_p.tex = nullptr, g_p.texBad = kDepthTex;
  ID3D11Resource* o = nullptr;
  dsv->GetResource(&o);
  ID3D11Texture2D* t = nullptr;
  if (o) o->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)), o->Release();
  if (!t) return;
  D3D11_TEXTURE2D_DESC td{};
  t->GetDesc(&td);
  D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
  dsv->GetDesc(&vd);
  g_p.w = static_cast<float>(td.Width), g_p.h = static_cast<float>(td.Height);
  g_p.texBad = JudgeTexture(td, vd);
  g_p.tex = t;
  t->Release();  // the view holds it
}
// The first tree draw of a pass: which view.
void FirstDraw(Ctx* c) {
  g_p.first = false;
  ID3D11DepthStencilView* dsv = nullptr;
  c->OMGetRenderTargets(0, nullptr, &dsv);
  if (dsv) LearnTarget(dsv);
  const void* t = g_p.tex;
  g_p.unknown = true;
  if (!t) return (void)++g_acc.noTarget;
  int k = 0;
  while (k < std::min(g_nf, 4) && g_ftex[k] != t) ++k;
  if (k == 4)
    g_nf = 5;
  else if (k == g_nf)
    g_ftex[g_nf] = t, g_fw[g_nf] = static_cast<uint32_t>(g_p.w), ++g_nf;
  const int v = g_map.Lookup(t);
  g_p.unknown = v >= 4;
  if (v >= 2) return (void)++g_acc.otherPasses;
  g_p.periphery = true, g_p.view = v;
  g_frameTrees = true;
  ++g_acc.v[v].passes;
}
// Everything the lever needs at a draw it would cull, read at that draw. keep: it is about to be culled (g_seen).
uint32_t StateOfDraw(Ctx* c, ID3D11Device* d, bool keep) {
  uint32_t bad = 0;
  ID3D11DeviceContext1* const c1 = keep ? CutCtx() : nullptr;
  keep = c1 != nullptr;
  ID3D11DepthStencilView* dsv = TargetNow(c, d, &bad, keep ? g_seen.rtv : nullptr);
  if (dsv && dsv != g_p.dsv) {  // another view: perhaps of the same texture
    const PassNow was = g_p;
    LearnTarget(dsv), dsv = nullptr;
    ID3D11DepthStencilView* drop = was.dsv;
    if (g_p.tex != was.tex) bad |= kDepthTex, drop = g_p.dsv, g_p = was;  // the first tree's stays the pass's: refused to its end
    Rel(drop);
  } else if (!dsv) {
    bad |= kDepthTex;
  }
  Rel(dsv);
  bad |= g_p.texBad;
  UINT n = 2;  // a second one is enough to refuse
  D3D11_VIEWPORT vp[2] = {};
  c->RSGetViewports(&n, vp);
  bad |= JudgeViewport(n, vp[0], g_p.w, g_p.h);
  if (!keep) {  // for the observer's log only: the packing's scan has looked for a depth output in every tree pixel shader
    ID3D11PixelShader* ps = nullptr;
    c->PSGetShader(&ps, nullptr, nullptr);
    KnownState(g_pss, ps, [&] { return vbsp::Note("tree cull: pixel shader %d at a tree draw", g_pss.n + 1), 0u; });
    Rel(ps);
  }
  ID3D11DepthStencilState* ds = nullptr;
  UINT ref = 0;
  c->OMGetDepthStencilState(&ds, &ref);
  bad |= DepthOf(ds, ref);
  Rel(ds);
  ID3D11RasterizerState* rs = nullptr;
  c->RSGetState(&rs);
  bad |= RasterOf(rs);
  Rel(rs);
  ID3D11BlendState* bs = nullptr;
  FLOAT f[4];
  UINT mask = 0;
  c->OMGetBlendState(&bs, f, &mask);
  bad |= BlendOf(bs);
  Rel(bs);
  ID3D11Predicate* pr = nullptr;
  BOOL pv = FALSE;
  c->GetPredication(&pr, &pv);
  if (pr) bad |= kPredicate, pr->Release();
  ID3D11GeometryShader* gs = nullptr;
  ID3D11HullShader* hs = nullptr;
  ID3D11DomainShader* dom = nullptr;
  c->GSGetShader(&gs, nullptr, nullptr);
  c->HSGetShader(&hs, nullptr, nullptr);
  c->DSGetShader(&dom, nullptr, nullptr);
  if (gs || hs || dom) bad |= kStages;
  Rel(gs), Rel(hs), Rel(dom);
  Seen& s = g_seen;
  auto& t = s.vs;
  auto& b = s.cb;
  GetLists(c, bbpk::g_rt.cullVs, t);
  if (c1) {
    c1->VSGetConstantBuffers1(0, 1, b, s.first, s.num);
    c1->VSGetConstantBuffers1(10, 2, b + 1, s.first + 1, s.num + 1);
  } else {
    c->VSGetConstantBuffers(0, 1, b);
    c->VSGetConstantBuffers(10, 2, b + 1);
  }
  if (!t[0] || !t[1] || !t[2] || !t[3] || !b[0] || !b[1] || !b[2]) bad |= kInputs;
  if (keep && !bad) s.dsv = g_p.dsv, s.dsv->AddRef();  // the bound one: equal, or just learnt
  else DropSeen();
  return bad;
}

// This draw's arguments, bucket and list count copied for a later read. A draw the packing left has no bucket to ask for: its trees
// are counted all the same.
void AskCount(Ctx* c, ID3D11Device* d, int me, int why) {
  Rec& r = g_recs[me];
  const bool packed = why != kUnpacked;
  const auto lost = [&] { Lost(g_deep, packed); };
  ID3D11Predicate* pr = nullptr;  // it could hold the copies back too: an old row would be read
  BOOL pv = FALSE;
  c->GetPredication(&pr, &pv);
  if (pr) return pr->Release(), lost();
  Stage* s = StageNow(d);
  if (!s) return lost();
  if (s->n >= kRows) return g_deep ? Full(packed) : lost();
  const int row = s->n++;
  RowInfo& q = s->r[row];
  q = RowInfo{};
  if (g_deep) {
    if (g_p.deepPass < 0) g_p.deepPass = s->passes++;
    if (g_p.deepPass >= kMaxPasses) return Full(packed);
    q.pass = g_p.deepPass;
  }
  r.asked = g_seq;  // also when it cannot be read: not again every frame
  if (!Copy(c, *s, row, 0, r.args, r.off, 20)) return lost();
  if (why != kUnpacked && !(q.bucket = CopyBucket(c, *s, row))) return lost();
  if (g_deep) {
    q.deep = true;
    if (q.bucket) CopyCounts(c, *s, row, r.bucket, q);
  } else {
    ++g_acc.asks;
  }
  q.rec = me, q.view = g_p.view, q.why = why, q.ni = bbpk::g_rt.ni;
  r.waiting = true;
}

// A large batch whose shader the cull does not know: named in the log, once per shader.
void SayShader() {
  static uint64_t said[8] = {};
  const int i = bbpk::g_rt.cand;
  if (bbpk::g_rt.cullVs || i < 0 || i >= static_cast<int>(bbpk::g_cands.size())) return;
  const bbpk::Cand& c = *bbpk::g_cands[i];
  for (uint64_t& x : said) {
    if (x == c.vsCode) return;
    if (x) continue;
    x = c.vsCode;
    return vbsp::Note("tree cull: large batches stay packed: the cull does not know vertex shader %016llx (candidate #%d, %s)", static_cast<unsigned long long>(c.vsCode), i, c.where.c_str());
  }
}
// What the lever does, or would do, with a draw, and only that (timed).
int Decide(Ctx* c, ID3D11Device* d, ID3D11Buffer* vb, int me, ViewAcc& v, bool cull) {
  if (me < 0 || !g_recs[me].known) return kNew;
  Rec& r = g_recs[me];
  if (r.trees < g_drawTrees) return kFew;
  if (g_viewTrees[g_p.view] < g_floorTrees) return kThin;
  if (r.cards < 0 || r.vb != vb) r.vb = vb, r.cards = bbpk::MeshCards(vb);
  if (r.cards != 1) return kCards;
  if (!bbpk::g_rt.cullVs || bbpk::g_psDepth.load(std::memory_order_relaxed)) return SayShader(), kShader;
  const uint32_t bad = StateOfDraw(c, d, cull);
  for (int k = 0; bad && k < kStates; ++k)
    if (bad & (1u << k)) ++v.state[k];
  return bad ? kBadState : kOk;
}
struct Clock {  // of the timed frames
  uint64_t t0 = g_timed ? __rdtsc() : 0;
  void Stop() {
    if (g_timed) g_frameTicks += static_cast<double>(__rdtsc() - t0) - g_floorTicks;  // the floor is a mean: a short piece may read under it
  }
};
void TreeBody(Ctx* c, ID3D11Device* d, ID3D11Buffer* vb, ID3D11Buffer* args, UINT off, bool packed) {
  Clock k;
  if (g_p.first) FirstDraw(c);
  if (!g_p.periphery || !args) {
    if (g_deep && packed && (g_p.periphery || g_p.unknown)) ++g_acc.unverified;  // it may well have been a periphery view
    return k.Stop();
  }
  ViewAcc& v = g_acc.v[g_p.view];
  ++v.draws, ++g_p.n, ++g_frameDraws;
  int me = -1, why = kUnpacked;
  const int mode = g_mode.load(std::memory_order_relaxed);
  const bool cull = mode == 3 || (mode == 2 && g_gateOpen.load(std::memory_order_relaxed));
  if (packed) me = FindRec(args, off), why = Decide(c, d, vb, me, v, cull);
  if (why == kOk && cull) {
    const uint64_t t0 = g_timed ? __rdtsc() : 0;
    if (Cut(c, d, vb, g_recs[me].trees)) ++v.cut, g_frameCut = true;
    DropSeen();  // what it did not take
    if (g_timed) g_cutNow += static_cast<double>(__rdtsc() - t0) - g_floorTicks;
  }
  // The lever's own question, now and then: how many trees this record has. A deep frame asks at every draw.
  const auto due = [&] { return g_deep || !(g_recs[me].waiting || (g_recs[me].asked && g_seq - g_recs[me].asked <= kAskEvery)); };
  bool ask = false;
  if (me >= 0) g_p.trees += g_recs[me].trees, g_recs[me].seen = g_seq, ask = due();
  k.Stop();
  ++v.why[why];
  // The observer's own: a record for the draws the lever would not touch, and the questions.
  if (!packed && (me = FindRec(args, off)) >= 0) g_recs[me].seen = g_seq, ask = due();
  if (me < 0) return g_deep ? Full(packed) : Lost(false, packed);
  if (!ask) return;
  const uint64_t t0 = __rdtsc();
  AskCount(c, d, me, why);
  if (g_deep) g_acc.readTicks += static_cast<double>(__rdtsc() - t0);
}

// --- called by vb_spread.h (render thread), each behind one relaxed load of g_on ---
void PassBegin() {
  Clock k;
  EndPass();
  k.Stop();
}
void FrameStep(Ctx* c, uint64_t frame) {
  if (frame == g_frame || g_fault.load(std::memory_order_relaxed)) return;
  __try {
    const uint64_t t0 = __rdtsc();
    NewFrame(c, frame);
    if (g_timed) g_frameTicks = std::max(0.0, static_cast<double>(__rdtsc() - t0) - g_readNow);  // the read-back is timed apart
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_fault = true;
  }
}
void OnTree(Ctx* c, ID3D11Device* d, ID3D11Buffer* vb, ID3D11Buffer* args, UINT off, bool packed) {
  if (!d || g_fault.load(std::memory_order_relaxed)) return;
  ID3D11Buffer* const ours = vbsp::g_rt.argsOverride;
  const UINT oursOff = vbsp::g_rt.argsOffset;
  __try {
    TreeBody(c, d, vb, args, off, packed);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_fault = true;
    if (g_cut) CutAbort(c), vbsp::g_rt.argsOverride = ours, vbsp::g_rt.argsOffset = oursOff;  // the packed draw as it was
  }
}

// --- worker ---
// Null, or why it does not start.
const char* Start(int mode = 1) {
  g_mode = mode;
  if (g_floorTicks == 0) g_floorTicks = titem::TimerFloorTicks();
  if (g_floorTicks == 0) return "the timer floor cannot be measured (impossible readings): nothing timed";
  g_swapReq = g_swapDone = false;
  g_restart = true;
  g_on.store(true, std::memory_order_release);
  return nullptr;
}
// What it holds is let go at the next mission reset or with the payload; a later start goes on with it.
void Stop() { g_on.store(false, std::memory_order_release); }

}  // namespace tcull
