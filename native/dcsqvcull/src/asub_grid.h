// Live grid for DCS's addsubobjects culling-chain kernel ("Faster object culling", ChainFast 2, 2026-12-03;
// [ChainFast] AsubGpuGrid, module default 0 = nothing installed, nothing changed; DCS Control writes 1 when its Engine
// page toggle is on, 0 when off). In the release build since 2026-12-03 (live A/B 20261203-0413: frame GPU span
// -0.83 / -1.11 ms on the ramp, -0.44 / -0.39 ms in flight; 18 live verifies OK, 0 FAIL).
//
// Safety in the release build: identification by output on DCS's own device before any substitution (below); a
// dispatch whose bound shader is not the one the bind hook saw, or whose arguments kernel / buffer is missing, runs DCS's
// own Dispatch; a fault in our hooks latches it off for the session (stock from the next dispatch); the engine kill
// switch and fault latch take it to 0 at once (engine.inc SetEngineOff, worker.inc OnPayloadThreadFault); the periodic
// exactness check ([ChainFast] AsubGpuGridVerifySec, default 300 s, plus one ~20 s after each mission event) latches it
// off for the session on any FAIL. "asub grid status: ..." is the line the Engine page reads.
//
// Finding (artifacts\perf-holistic-2026-12-03\chainfast2\CHAINFAST2.md, bench\cf2.cpp, census\asub_model.txt):
// instancemanager2.addsubobjects (DXBC e24f7d0a, numthreads(128,1,1)) runs once per culling chain (4 cascades, the
// height map, 4 views: ~9 per frame in flight) with a grid of ceil(parentsBufferSize / 128) x Y = 469 x 250 (or
// x 128): 117,250 groups, nearly all of which exit at their first compare (idx >= parentsBufferSize or
// idx >= sums[1], sums = t4 "instancer2_sumsBufferReadonly"). 57-59 us per chain, ~0.52 ms per frame in flight; the
// launch of empty groups is almost all of it.
//
// What this does, per dispatch of an identified addsubobjects object on DCS's immediate context (shader_fast.h's
// Dispatch hook, g_extDispatch): instead of Dispatch(X, Y, 1)
//   1. our 1-thread kernel (kArgsHlsl) with DCS's own t4 and b0 still bound writes the DispatchIndirect arguments
//      (min(ceil(min(sums[1], parentsBufferSize) / 128), X), Y, 1) into our buffer (UAV u4, our grid constants b13;
//      DCS's u4 / b13 bindings saved and put back),
//   2. DCS's own shader object is bound again and DispatchIndirect runs it with DCS's own bindings.
// The groups that are no longer launched are exactly the ones whose every thread returns at the first two compares,
// before any load or store (same unsigned compares, same t4 element, same cb0 word). Every output is produced by the
// same program on the same inputs; only the order of the atomic appends (children into u1 / sums[2], previous-frame
// matrices into u2 / u3[0]) may differ, as it already does between two stock runs (exact in the same class as
// calccounters, ChainFast = 7: canonical comparison, sets).
//
// Identification (DCS creates its compute shaders before the payload loads, R34): at a Dispatch on DCS's context
// whose bindings have addsubobjects' exact signature (LooksLikeAddSub: t0 / t2 64-byte structured, t1 76-byte
// structured, t3 typed R32_FLOAT, t4 typed R32_UINT, u0 typed R32_UINT, u1 / u2 64-byte structured, u3 4-byte
// structured, cb0 set, Z = 1), DCS's bound object becomes a candidate. The worker records it on a deferred context of
// DCS's device on synthetic inputs, stock grid and live grid (our arguments kernel + DispatchIndirect) side by side;
// the render thread executes the list (ExecuteCommandList(.., TRUE) restores DCS's state) and reads it back without
// waiting. The object is taken only when the stock grid's output has addsubobjects' integer facts (child and matrix
// counts, the multiset of (subobject id, blend bits, options, has-matrix) per child, cleared low bits of word 1) and the
// live grid's output equals it canonically in every case. That test is the identification and the live grid's self
// test on DCS's own device and driver.
//
// d3d11's table toggle (vb_spread.h's lesson, R32 4.5): Dispatch is one of d3d11's 22 toggled entries; a Flush /
// ExecuteCommandList / waiting Map writes d3d11's "after flush" entries over the hook, and the first call through a
// toggled entry (an UpdateSubresource of a constant buffer between DCS's bind and its dispatch, say) writes the normal
// entries back over a hook re-armed at the bind. So besides the bind (shader_fast.h OnSet), the three CS setters DCS
// calls between bind and dispatch (CSSetShaderResources, CSSetUnorderedAccessViews, CSSetConstantBuffers: none of them
// toggled) put the Dispatch hook back after forwarding while an identified object is bound (never over another hook of
// this payload). A dispatch the hook misses runs stock (exact, only slower): the window line counts binds of the
// identified objects per frame against dispatches seen, so a lost hook shows as seen < binds.
//
// Measurement ([ChainFast] AsubGpuGridTiming, measure only): bit 0 GPU timestamps around every addsubobjects dispatch
// (both arms: the hook takes the dispatch at AsubGpuGrid=0 too, so OFF and ON differ only in the grid) and per frame
// the GPU span from the first top-level pass's begin to the last one's end and the GBufferPass top-level passes (one
// disjoint query per frame, read back without waiting). Parent-count statistic (with the timing bit only): every 8th
// dispatch, 4-byte copies of t4[1] (live parents P), u0[2] before and after (children appended) and the live grid's X,
// read back without waiting. Exactness ([ChainFast] AsubGpuGridVerifySec = N > 0, default 300; 0 = off): every N seconds
// (and once ~20 s after each mission event) one dispatch is also run stock on copies of its pre-dispatch outputs; sums,
// matrix counter, child records (matrix index replaced by the matrix it names) and appended matrices compared as
// multisets on the worker: "asub grid verify: ... OK | FAIL"; a FAIL latches the grid off for the session. At
// AsubGpuGrid=0 with the timing bit the same check compares stock with stock (the A/B's control); with both 0 nothing
// is installed and nothing is checked. Cost per check: one more addsubobjects dispatch (~57 us), copies of its four
// output buffers twice (scratch ~70 MB at DCS's sizes, created for the check and released when its read-back is done,
// so no VRAM is held between checks) and a few staging read-backs, all without waiting; the comparison runs on the
// worker. One window line every [ChainFast] AsubGpuGridLogSec seconds (2..3600, default 60), tagged with
// [ChainFast] AsubGpuGridBlock; a change of any key ends the window (a line never mixes two settings; marked partial).
//
// Included once from main.cpp (main/features.inc) after shader_fast.h and periph_lod.h (uses sfast, chainfast,
// ptiming, plod, d3ds, Log).
#pragma once

namespace asubg {

// ===========================================================================
// Pure parts (every build; unit-tested)
// ===========================================================================
constexpr uint32_t kGroupX = 128;  // addsubobjects' numthreads.x
constexpr uint32_t kNoMatrix = 0xffff;

// The live grid's X: what kArgsHlsl writes (CPU mirror for the tests and the log's statistic).
inline uint32_t LiveGroupsX(uint32_t parents, uint32_t parentsBufferSize, uint32_t stockX) {
  const uint32_t n = parents < parentsBufferSize ? parents : parentsBufferSize;
  const uint32_t x = (n >> 7) + ((n & 127u) != 0 ? 1u : 0u);  // ceil(n / 128) without overflow
  return x < stockX ? x : stockX;
}

// The arguments kernel. t4 / b0 are DCS's own (addsubobjects' sumsBufferReadonly and $Globals); b13 / u4 ours.
// parentsBufferSize is DCS's int, compared unsigned as the stock kernel does (uge idx, cb0[0].x).
const char kArgsHlsl[] = R"(
Buffer<uint> sums : register(t4);
cbuffer Dcs : register(b0) { uint parentsBufferSize; };
cbuffer Grid : register(b13) { uint stockX; uint gridY; uint gridZ; uint pad; };
RWBuffer<uint> args : register(u4);
[numthreads(1, 1, 1)]
void main() {
  uint n = min(sums[1], parentsBufferSize);
  uint x = (n >> 7) + ((n & 127u) != 0 ? 1u : 0u);
  args[0] = min(x, stockX);
  args[1] = gridY;
  args[2] = gridZ;
  args[3] = n;
}
)";
constexpr UINT kOurCbSlot = 13;
constexpr UINT kOurUavSlot = 4;

// The bindings of one dispatch (read from the context, or made up by the tests).
struct ViewSig {
  bool present = false, buffer = false;
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
  UINT stride = 0;  // structured stride, 0 = typed / raw
};
struct BindSig {
  ViewSig srv[5], uav[4];
  bool cb0 = false;
  UINT x = 0, y = 0, z = 0;
};
// addsubobjects' exact resource signature (e24f7d0a's reflection): t0 objects (64-byte struct), t1 sub-object data
// (76), t2 parents (64), t3 seeds (typed float), t4 sums read-only (typed uint); u0 sums (typed uint), u1 children (64),
// u2 previous-frame matrices (64), u3 matrix count (4); cb0 $Globals; one group layer (Z = 1).
inline bool LooksLikeAddSub(const BindSig& b) {
  auto st = [](const ViewSig& v, UINT stride) { return v.present && v.buffer && v.stride == stride; };
  auto ty = [](const ViewSig& v, DXGI_FORMAT f) { return v.present && v.buffer && v.stride == 0 && v.fmt == f; };
  return b.x >= 1 && b.y >= 1 && b.z == 1 && b.cb0 && st(b.srv[0], 64) && st(b.srv[1], 76) && st(b.srv[2], 64) &&
         ty(b.srv[3], DXGI_FORMAT_R32_FLOAT) && ty(b.srv[4], DXGI_FORMAT_R32_UINT) && ty(b.uav[0], DXGI_FORMAT_R32_UINT) &&
         st(b.uav[1], 64) && st(b.uav[2], 64) && st(b.uav[3], 4);
}

// --- canonical form of one dispatch's outputs ---
// Child records are 16 words; word 0 bits 24-31 and word 1 bits 24-31 hold the appended matrix's index (16 bits) or
// 0xffff. Canonical record: the 16 words with those bytes cleared, followed by the 16 words of the matrix the index names
// (all 0xFFFFFFFF for none, 0xEEEEEEEE for an index outside the appended range).
struct Outputs {
  uint32_t sums[8] = {};                 // u0 after
  uint32_t preS2 = 0, preCnt = 0;        // u0[2], u3[0] before
  uint32_t cnt = 0;                      // u3[0] after
  std::vector<uint32_t> ch;              // child records [preS2, sums[2]) (16 words each)
  std::vector<uint32_t> mats;            // matrices [preCnt, cnt) (16 words each)
};
using Rec = std::array<uint32_t, 32>;
using Mat = std::array<uint32_t, 16>;
inline uint32_t MatrixIndex16(const uint32_t* r) { return ((r[0] >> 24) << 8) | (r[1] >> 24); }
inline std::vector<Rec> CanonRecords(const Outputs& o, uint32_t* outside) {
  std::vector<Rec> v;
  if (outside) *outside = 0;
  const size_t n = o.ch.size() / 16, nm = o.mats.size() / 16;
  v.reserve(n);
  for (size_t k = 0; k < n; ++k) {
    const uint32_t* r = o.ch.data() + k * 16;
    Rec c{};
    for (int i = 0; i < 16; ++i) c[i] = r[i];
    c[0] &= 0x00ffffffu;
    c[1] &= 0x00ffffffu;
    const uint32_t i16 = MatrixIndex16(r);
    if (i16 == kNoMatrix) {
      for (int i = 16; i < 32; ++i) c[i] = 0xFFFFFFFFu;
    } else {
      const uint32_t rel = (i16 - o.preCnt) & 0xffffu;  // the appended index whose low 16 bits are i16
      if (rel < nm) {
        for (int i = 0; i < 16; ++i) c[16 + i] = o.mats[rel * 16 + i];
      } else {
        for (int i = 16; i < 32; ++i) c[i] = 0xEEEEEEEEu;
        if (outside) ++*outside;
      }
    }
    v.push_back(c);
  }
  std::sort(v.begin(), v.end());
  return v;
}
inline std::vector<Mat> CanonMats(const Outputs& o) {
  std::vector<Mat> v(o.mats.size() / 16);
  for (size_t k = 0; k < v.size(); ++k)
    for (int i = 0; i < 16; ++i) v[k][i] = o.mats[k * 16 + i];
  std::sort(v.begin(), v.end());
  return v;
}
// Same outputs as sets: sums and counter word for word, children and matrices as multisets (canonical records).
inline bool SameOutputs(const Outputs& a, const Outputs& b, std::string* why) {
  auto fail = [&](const char* w) {
    if (why) *why = w;
    return false;
  };
  if (memcmp(a.sums, b.sums, sizeof(a.sums)) != 0) return fail("sums differ");
  if (a.cnt != b.cnt) return fail("matrix counter differs");
  if (a.ch.size() != b.ch.size()) return fail("child count differs");
  if (a.mats.size() != b.mats.size()) return fail("appended matrix count differs");
  if (CanonMats(a) != CanonMats(b)) return fail("appended matrices differ (as a multiset)");
  uint32_t oa = 0, ob = 0;
  if (CanonRecords(a, &oa) != CanonRecords(b, &ob)) return fail("child records differ (as a multiset)");
  if (oa || ob) return fail("a child names a matrix outside the appended range");
  if (why) why->clear();
  return true;
}

// --- synthetic inputs (the fingerprint on DCS's device and the WARP tests) ---
// Layouts (e24f7d0a reflection): object 16 words (w10 subObjectCount, w11 subObjectStartIndex, w0 lodsMaxFarDistance);
// sub-object 19 words (w0-15 matrix, w16 subobject id, w17 far distance, w18 isTrafficObject); parent 16 words (w0 type =
// object | matrix index high byte << 24, w1 lod | low byte << 24, w12 blendFactor, w13 seed, w15 optionsMask).
struct Synth {
  uint32_t nObj = 0, nSub = 0, cap = 0, y = 0, childCap = 0, prevCap = 0, m0 = 0, nSeeds = 0;
  std::vector<uint32_t> obj, sub, par, prev;
  std::vector<float> seeds;
};
struct SynthRng {
  uint64_t s;
  uint32_t operator()() {
    s = s * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<uint32_t>(s >> 33);
  }
  float f(float a, float b) { return a + (b - a) * static_cast<float>((*this)() % 100000u) / 100000.0f; }
};
inline uint32_t FBits(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  return u;
}
// maxSub sub-objects per object at most (0..maxSub), grid height y (>= maxSub + 1 so some groups exit on the count),
// cap parents, m0 previous-frame matrices already there, ~25 % of the parents name one of them.
inline Synth MakeSynth(uint64_t seed, uint32_t nObj, uint32_t maxSub, uint32_t cap, uint32_t y, uint32_t m0) {
  Synth s;
  SynthRng r{seed * 0x9E3779B97F4A7C15ull + 7};
  s.nObj = nObj;
  s.cap = cap;
  s.y = y;
  s.m0 = m0;
  s.obj.assign(nObj * 16, 0);
  uint32_t total = 0;
  for (uint32_t i = 0; i < nObj; ++i) {
    for (int w = 0; w < 16; ++w) s.obj[i * 16 + w] = FBits(r.f(-1, 1));
    s.obj[i * 16 + 0] = FBits(r.f(0, 1));
    const uint32_t n = r() % (maxSub + 1);
    s.obj[i * 16 + 10] = n;
    s.obj[i * 16 + 11] = total;
    total += n;
  }
  s.nSub = total ? total : 1;
  s.sub.assign(s.nSub * 19, 0);
  for (uint32_t i = 0; i < s.nSub; ++i) {
    for (int w = 0; w < 16; ++w) s.sub[i * 19 + w] = FBits(r.f(-2, 2));
    s.sub[i * 19 + 16] = r() % (1u << 24);
    s.sub[i * 19 + 17] = FBits(r.f(0, 1));
    s.sub[i * 19 + 18] = (r() % 10) < 3 ? 1u : 0u;
  }
  s.par.assign(cap * 16, 0);
  for (uint32_t i = 0; i < cap; ++i) {
    for (int w = 0; w < 16; ++w) s.par[i * 16 + w] = FBits(r.f(-2, 2));
    const uint32_t o = r() % nObj;
    const uint32_t pi = (r() % 4) ? kNoMatrix : r() % (m0 ? m0 : 1);
    s.par[i * 16 + 0] = o | ((pi >> 8) << 24);
    s.par[i * 16 + 1] = (r() % (1u << 24)) | ((pi & 255) << 24);
    s.par[i * 16 + 12] = FBits(r.f(0.5f, 2.f));
    s.par[i * 16 + 13] = FBits(r.f(0, 1));
    s.par[i * 16 + 15] = (r() % 2) ? 4u : 0u;
  }
  s.childCap = cap * (maxSub ? maxSub : 1) + 64;
  s.prevCap = m0 + cap * (maxSub ? maxSub : 1) + 64;
  if (s.prevCap > 65000) s.prevCap = 65000;  // indices stay below 0xffff
  s.prev.assign(static_cast<size_t>(s.prevCap) * 16, 0xABABABABu);
  for (uint32_t i = 0; i < m0 * 16; ++i) s.prev[i] = FBits(r.f(-3, 3));
  s.nSeeds = 1u << 12;
  s.seeds.resize(s.nSeeds);
  for (float& f : s.seeds) f = r.f(0, 1);
  return s;
}
// The integer facts of the stock kernel's output on synthetic inputs with P live parents and grid height y:
// children = every (parent < min(P, cap), level < min(y, subObjectCount)) whose sub-object is not traffic or whose
// parent has options bit 2; per child the tuple (subobject id, parent's blend bits, options, names a matrix); one
// matrix appended per child whose parent names one; word 1's low 24 bits zero; sums words other than [2] untouched.
inline bool IntegerFactsHold(const Synth& s, uint32_t P, uint32_t y, const uint32_t preSums[8], const Outputs& o,
                             std::string* why) {
  auto fail = [&](const char* w) {
    if (why) *why = w;
    return false;
  };
  using Key = std::array<uint32_t, 4>;
  std::vector<Key> want, got;
  const uint32_t n = P < s.cap ? P : s.cap;
  uint32_t appends = 0;
  for (uint32_t p = 0; p < n; ++p) {
    const uint32_t* pr = &s.par[p * 16];
    const uint32_t ob = pr[0] & 0x00ffffffu;
    const uint32_t cnt = s.obj[ob * 16 + 10], start = s.obj[ob * 16 + 11];
    const uint32_t pi = ((pr[0] >> 24) << 8) | (pr[1] >> 24);
    for (uint32_t l = 0; l < y && l < cnt; ++l) {
      const uint32_t* sb = &s.sub[(start + l) * 19];
      if (sb[18] != 0 && (pr[15] & 4u) == 0) continue;
      want.push_back({sb[16], pr[12], pr[15], pi != kNoMatrix ? 1u : 0u});
      appends += pi != kNoMatrix ? 1u : 0u;
    }
  }
  for (int i = 0; i < 8; ++i)
    if (i != 2 && o.sums[i] != preSums[i]) return fail("a sums word other than [2] changed");
  if (o.sums[2] - preSums[2] != want.size() || o.ch.size() / 16 != want.size()) return fail("child count");
  if (o.cnt - o.preCnt != appends || o.mats.size() / 16 != appends) return fail("matrix count");
  for (size_t k = 0; k < o.ch.size() / 16; ++k) {
    const uint32_t* r = &o.ch[k * 16];
    if (r[1] & 0x00ffffffu) return fail("word 1 low bits not zero");
    got.push_back({r[0] & 0x00ffffffu, r[12], r[15], MatrixIndex16(r) != kNoMatrix ? 1u : 0u});
  }
  std::sort(want.begin(), want.end());
  std::sort(got.begin(), got.end());
  if (want != got) return fail("child (subobject, blend, options, matrix) multiset");
  if (why) why->clear();
  return true;
}

// --- keys and the window line ---
constexpr int kVerifySecDefault = 300;  // [ChainFast] AsubGpuGridVerifySec's default (release build)
constexpr int kLogSecDefault = 60;      // [ChainFast] AsubGpuGridLogSec's default
constexpr ULONGLONG kVerifyAfterEventMs = 20000;  // one check this long after a mission event (the scene has settled)
inline int VerifySecFromKey(int k) { return k <= 0 ? 0 : (k > 3600 ? 3600 : k); }
inline int LogSecFromKey(int k) { return k < 2 ? 2 : (k > 3600 ? 3600 : k); }
struct Window {
  double sec = 0;
  int block = 0, on = 0, timing = 0, verifySec = 0;
  bool partial = false;
  uint64_t frames = 0, binds = 0, seen = 0, replaced = 0, stock = 0, failures = 0, mismatch = 0;
  uint64_t y250 = 0, y128 = 0, yOther = 0;
  uint64_t samples = 0;
  uint32_t pMin = 0, pMed = 0, pMax = 0, xMin = 0, xMed = 0, xMax = 0, cMed = 0, cMax = 0;
  uint64_t xSamples = 0;
  uint64_t gpuFrames = 0, gpuDropped = 0, gpuDisjoint = 0, gpuVerify = 0;
  double asubMs = 0, frameMs = 0, gbMs = 0;  // sums over gpuFrames
  uint64_t asubN = 0, frameN = 0, gbN = 0;
  uint64_t verifyOk = 0, verifyFail = 0, verifySkipped = 0;
  uint64_t rearms = 0, setterRearms = 0, setterRefused = 0, objects = 0, candidates = 0, rejected = 0;
};
inline std::string SummaryLine(const Window& w) {
  auto per = [](double v, uint64_t n) { return n ? v / double(n) : 0.0; };
  auto u = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  char b[1500];
  snprintf(b, sizeof(b),
           "asub grid: %.1f s%s block=%d on=%d timing=%d verify=%d | frames=%llu | binds=%llu (%.2f/f) seen=%llu "
           "(%.2f/f) replaced=%llu (%.1f %%) stock=%llu failures=%llu bound-mismatch=%llu | grid y250=%llu y128=%llu "
           "other=%llu | parents n=%llu min=%u med=%u max=%u | children med=%u max=%u | liveX n=%llu min=%u med=%u "
           "max=%u | gpu frames=%llu dropped=%llu disjoint=%llu verify-frames=%llu asub_ms=%.4f (%.2f/f, %.2f us each) "
           "frame_ms=%.4f gbuffer_ms=%.4f (%.2f passes/f) | verify ok=%llu fail=%llu skipped=%llu | rearms=%llu "
           "setter-rearms=%llu setter-refused=%llu | objects=%llu candidates=%llu rejected=%llu",
           w.sec, w.partial ? " (partial: setting changed)" : "", w.block, w.on, w.timing, w.verifySec, u(w.frames),
           u(w.binds), per(double(w.binds), w.frames), u(w.seen), per(double(w.seen), w.frames), u(w.replaced),
           w.seen ? 100.0 * double(w.replaced) / double(w.seen) : 0.0, u(w.stock), u(w.failures), u(w.mismatch),
           u(w.y250), u(w.y128), u(w.yOther), u(w.samples), w.pMin, w.pMed, w.pMax, w.cMed, w.cMax, u(w.xSamples),
           w.xMin, w.xMed, w.xMax, u(w.gpuFrames), u(w.gpuDropped), u(w.gpuDisjoint), u(w.gpuVerify),
           per(w.asubMs, w.gpuFrames), per(double(w.asubN), w.gpuFrames), w.asubN ? 1000.0 * w.asubMs / double(w.asubN) : 0.0,
           per(w.frameMs, w.frameN), per(w.gbMs, w.gpuFrames), per(double(w.gbN), w.gpuFrames), u(w.verifyOk),
           u(w.verifyFail), u(w.verifySkipped), u(w.rearms), u(w.setterRearms), u(w.setterRefused), u(w.objects),
           u(w.candidates), u(w.rejected));
  return b;
}
// One parent-count sample (render thread -> worker).
struct Sample {
  uint32_t parents = 0, preS2 = 0, postS2 = 0, liveX = 0;
  bool on = false;
};
// min / median / max of a list (0s when empty).
inline void Stats3(std::vector<uint32_t> v, uint32_t* mn, uint32_t* med, uint32_t* mx) {
  *mn = *med = *mx = 0;
  if (v.empty()) return;
  std::sort(v.begin(), v.end());
  *mn = v.front();
  *med = v[v.size() / 2];
  *mx = v.back();
}

// The status line DCS Control's Engine page reads ("asub grid status: ..."; EngineOptimizations.StatusParts). Pure
// (the tests' reference): on as applied, the fault / FAIL latch and why.
inline const char* StatusText(bool on, bool disabled, bool verifyFailed, bool known = true) {
  if (verifyFailed) return "off (safety: an exactness check differed from DCS's own grid; DCS's own grid from now on)";
  if (disabled) return "off (safety: a fault in its hooks; DCS's own grid from now on)";
  if (!on) return "disabled";
  if (!known) return "waiting (DCS's shader not identified yet; DCS's own grid until then)";
  return "on";
}

// ===========================================================================
// D3D part
// ===========================================================================
using Ctx = ID3D11DeviceContext;

// --- configuration (worker writes, render thread reads) ---
std::atomic<bool> g_on{false};        // [ChainFast] AsubGpuGrid as applied (0 under the kill switch)
std::atomic<int> g_timing{0};         // [ChainFast] AsubGpuGridTiming (bit 0)
std::atomic<int> g_verifySec{0};      // [ChainFast] AsubGpuGridVerifySec
std::atomic<bool> g_wanted{false};    // any of the three: the hooks take addsubobjects' dispatches
std::atomic<bool> g_disabled{false};  // latched off (a fault in our hooks, the engine's fault latch, a verify FAIL): stock from now on
std::atomic<bool> g_verifyLatched{false};  // g_disabled came from a verify FAIL (the status line says which)
std::atomic<uint32_t> g_window{1};    // GPU frames of another window are dropped
std::atomic<bool> g_resetReq{false};  // a mission event: the render thread drops its read-backs in flight
inline bool Wanted() { return g_wanted.load(std::memory_order_relaxed) && !g_disabled.load(std::memory_order_relaxed); }

// --- identified objects (DCS's addsubobjects shader objects, AddRef) ---
constexpr int kMaxObj = 4;
std::atomic<ID3D11ComputeShader*> g_obj[kMaxObj] = {};
std::atomic<int> g_nObj{0};
std::atomic<bool> g_identOpen{false};  // classify candidates at dispatch time (no object yet, or after a mission event)
std::atomic<bool> g_reopen{false};     // a mission event: open until a known object is dispatched again
std::atomic<void*> g_tried[chainfast::kDiagCap] = {};
inline int IndexOf(ID3D11ComputeShader* s) {
  if (!s) return -1;
  const int n = g_nObj.load(std::memory_order_acquire);
  for (int i = 0; i < n; ++i)
    if (g_obj[i].load(std::memory_order_relaxed) == s) return i;
  return -1;
}

// --- our objects on DCS's device ---
std::vector<uint8_t> g_argsCode;
std::atomic<ID3D11ComputeShader*> g_argsCs{nullptr};
ID3D11Buffer* g_args = nullptr;                          // 4 uints, DRAWINDIRECT_ARGS
std::atomic<ID3D11UnorderedAccessView*> g_argsUav{nullptr};
ID3D11Device* g_argsDev = nullptr;                       // the device they were made on (identity)
std::string g_err;
struct GridCb {
  UINT x = 0, y = 0;
  ID3D11Buffer* b = nullptr;
};
constexpr int kMaxCb = 8;
GridCb g_cb[kMaxCb];  // render thread
int g_nCb = 0;
int g_cbNext = 0;  // full: the slot a new grid size takes (round robin, GridCbFor)

// --- counters (render thread adds, worker takes per window) ---
std::atomic<uint64_t> c_frames{0}, c_binds{0}, c_seen{0}, c_replaced{0}, c_stock{0}, c_fail{0}, c_mismatch{0},
    c_y250{0}, c_y128{0}, c_yOther{0}, c_gpuFrames{0}, c_gpuDropped{0}, c_gpuDisjoint{0}, c_gpuVerify{0}, c_asubNs{0},
    c_asubN{0}, c_frameNs{0}, c_frameN{0}, c_gbNs{0}, c_gbN{0}, c_setterRearms{0}, c_setterRefused{0},
    c_verifySkipped{0};
std::atomic<uint64_t> g_verifyOk{0}, g_verifyFail{0};  // totals (window deltas in the line)
std::atomic<uint64_t> g_candidates{0}, g_rejected{0};

// --- notes from the render thread, logged by the worker ---
std::mutex g_noteMu;
std::vector<std::string> g_notes;
void Note(const char* fmt, ...) {
  char b[512];
  va_list a;
  va_start(a, fmt);
  vsnprintf(b, sizeof(b), fmt, a);
  va_end(a);
  std::lock_guard<std::mutex> lock(g_noteMu);
  if (g_notes.size() < 64) g_notes.emplace_back(b);
}
std::mutex g_sampleMu;
std::vector<Sample> g_samples;  // render thread pushes, worker takes per window

void Rel(IUnknown* p) {
  if (p) p->Release();
}
template <class T>
void RelP(T*& p) {
  if (p) p->Release(), p = nullptr;
}

// Offset in bytes of element e of a buffer view (FirstElement * element size).
inline UINT SrvElemBytes(ID3D11ShaderResourceView* v, UINT e, UINT elemBytes, ID3D11Buffer** res) {
  D3D11_SHADER_RESOURCE_VIEW_DESC d{};
  v->GetDesc(&d);
  ID3D11Resource* r = nullptr;
  v->GetResource(&r);
  *res = static_cast<ID3D11Buffer*>(r);  // AddRef'd: caller releases
  return (d.Buffer.FirstElement + e) * elemBytes;
}
inline UINT UavElemBytes(ID3D11UnorderedAccessView* v, UINT e, UINT elemBytes, ID3D11Buffer** res) {
  D3D11_UNORDERED_ACCESS_VIEW_DESC d{};
  v->GetDesc(&d);
  ID3D11Resource* r = nullptr;
  v->GetResource(&r);
  *res = static_cast<ID3D11Buffer*>(r);
  return (d.Buffer.FirstElement + e) * elemBytes;
}
inline ID3D11Buffer* Staging(ID3D11Device* d, UINT bytes) {
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = bytes;  // exact: CopyResource needs the same size
  bd.Usage = D3D11_USAGE_STAGING;
  bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Buffer* b = nullptr;
  d->CreateBuffer(&bd, nullptr, &b);
  return b;
}
inline void CopyBytes(Ctx* c, ID3D11Buffer* dst, UINT dstOff, ID3D11Buffer* src, UINT srcOff, UINT bytes) {
  const D3D11_BOX box{srcOff, 0, 0, srcOff + bytes, 1, 1};
  c->CopySubresourceRegion(dst, 0, dstOff, 0, 0, src, 0, &box);
}
inline UINT BufBytes(ID3D11Buffer* b) {
  D3D11_BUFFER_DESC d{};
  b->GetDesc(&d);
  return d.ByteWidth;
}

// ---------------------------------------------------------------------------
// GPU timing ring (render thread)
// ---------------------------------------------------------------------------
enum PairKind : uint8_t { kPairAsub = 0, kPairFrame = 1, kPairGb = 2, kPairKinds = 3 };
constexpr int kRing = 8, kMaxTs = 160;
struct TSlot {
  ID3D11Query* disjoint = nullptr;
  ID3D11Query* ts[kMaxTs] = {};
  uint16_t pairs[kMaxTs / 2][2] = {};
  uint8_t kinds[kMaxTs / 2] = {};
  int nTs = 0, nPairs = 0;
  uint32_t window = 0;
  bool open = false, pending = false, overflow = false, verify = false, endIssued = false;
};
TSlot g_ring[kRing];
struct Rt {
  uint64_t frame = ~0ull;
  int cur = -1;      // ring slot of the current frame
  int gbTs = -1;     // a top-level GBufferPass's begin
  int nextSlot = 0;
  uint64_t dispatches = 0;  // sampling counter
};
Rt g_rt;
// Timestamp index 0 of a slot = the frame's first top-level pass begin, index 1 = the last top-level pass end (End
// issued again at every top-level end: the latest one counts).
int Stamp(Ctx* c, ID3D11Device* d) {
  if (g_rt.cur < 0 || !d) return -1;
  TSlot& s = g_ring[g_rt.cur];
  if (!s.open) return -1;
  if (s.nTs >= kMaxTs) {
    s.overflow = true;
    return -1;
  }
  ID3D11Query*& q = s.ts[s.nTs];
  if (!q) {
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP, 0};
    if (FAILED(d->CreateQuery(&qd, &q))) {
      q = nullptr;
      return -1;
    }
  }
  c->End(q);
  return s.nTs++;
}
void AddPair(int a, int b, int kind) {
  if (a < 0 || b < 0 || g_rt.cur < 0) return;
  TSlot& s = g_ring[g_rt.cur];
  if (s.nPairs >= kMaxTs / 2) return;
  s.pairs[s.nPairs][0] = static_cast<uint16_t>(a);
  s.pairs[s.nPairs][1] = static_cast<uint16_t>(b);
  s.kinds[s.nPairs] = static_cast<uint8_t>(kind);
  ++s.nPairs;
}
bool PollSlot(Ctx* c, TSlot& s) {
  D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
  const HRESULT hr = c->GetData(s.disjoint, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH);
  if (hr == S_FALSE) return false;
  if (FAILED(hr)) return true;
  uint64_t ts[kMaxTs];
  for (int i = 0; i < s.nTs; ++i) {
    const HRESULT h = c->GetData(s.ts[i], &ts[i], sizeof(uint64_t), D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if (h == S_FALSE) return false;
    if (FAILED(h)) return true;
  }
  if (s.window != g_window.load(std::memory_order_relaxed)) return true;  // another setting's frame: dropped
  if (s.verify) {
    c_gpuVerify.fetch_add(1, std::memory_order_relaxed);  // a frame with a verify re-run: not timed
    return true;
  }
  if (dj.Disjoint || s.overflow || !dj.Frequency) {
    c_gpuDisjoint.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  double ms[kPairKinds] = {};
  uint32_t n[kPairKinds] = {};
  for (int i = 0; i < s.nPairs; ++i) {
    const uint64_t a = ts[s.pairs[i][0]], b = ts[s.pairs[i][1]];
    if (b < a || s.kinds[i] >= kPairKinds) continue;
    ms[s.kinds[i]] += double(b - a) * 1000.0 / double(dj.Frequency);
    n[s.kinds[i]]++;
  }
  c_gpuFrames.fetch_add(1, std::memory_order_relaxed);
  c_asubNs.fetch_add(static_cast<uint64_t>(ms[kPairAsub] * 1e6), std::memory_order_relaxed);
  c_asubN.fetch_add(n[kPairAsub], std::memory_order_relaxed);
  c_frameNs.fetch_add(static_cast<uint64_t>(ms[kPairFrame] * 1e6), std::memory_order_relaxed);
  c_frameN.fetch_add(n[kPairFrame], std::memory_order_relaxed);
  c_gbNs.fetch_add(static_cast<uint64_t>(ms[kPairGb] * 1e6), std::memory_order_relaxed);
  c_gbN.fetch_add(n[kPairGb], std::memory_order_relaxed);
  return true;
}
void CloseFrameSlot(Ctx* c) {
  if (g_rt.cur < 0) return;
  TSlot& s = g_ring[g_rt.cur];
  if (s.open) {
    if (s.endIssued) AddPair(0, 1, kPairFrame);
    c->End(s.disjoint);
    s.open = false;
    s.pending = true;
  }
  g_rt.cur = -1;
  g_rt.gbTs = -1;
}
void OpenFrameSlot(Ctx* c, ID3D11Device* d) {
  TSlot& s = g_ring[g_rt.nextSlot];
  if (s.pending) {
    if (!PollSlot(c, s)) c_gpuDropped.fetch_add(1, std::memory_order_relaxed);
    s.pending = false;
  }
  if (!s.disjoint) {
    D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    if (FAILED(d->CreateQuery(&qd, &s.disjoint))) s.disjoint = nullptr;
  }
  if (!s.disjoint) return;
  c->Begin(s.disjoint);
  s.open = true;
  s.nTs = s.nPairs = 0;
  s.overflow = s.verify = s.endIssued = false;
  s.window = g_window.load(std::memory_order_relaxed);
  g_rt.cur = g_rt.nextSlot;
  g_rt.nextSlot = (g_rt.nextSlot + 1) % kRing;
  Stamp(c, d);  // index 0: the frame's begin
  Stamp(c, d);  // index 1: reserved for the last top-level end (issued again at each end)
}

// ---------------------------------------------------------------------------
// Parent-count samples (render thread)
// ---------------------------------------------------------------------------
constexpr int kSampleSlots = 32;
constexpr uint64_t kSampleEvery = 8;
struct SSlot {
  ID3D11Buffer* st = nullptr;  // 16 bytes: t4[1], u0[2] before, u0[2] after, live X
  bool live = false, on = false;
  int tries = 0;
};
SSlot g_ss[kSampleSlots];
int g_ssNext = 0;
void PollSamples(Ctx* c) {
  for (SSlot& s : g_ss) {
    if (!s.live) continue;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(s.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
      if (++s.tries < 2000) continue;
      s.live = false;
      continue;
    }
    s.live = false;
    if (FAILED(hr)) continue;
    const uint32_t* p = static_cast<const uint32_t*>(m.pData);
    Sample x{p[0], p[1], p[2], p[3], s.on};
    c->Unmap(s.st, 0);
    std::lock_guard<std::mutex> lock(g_sampleMu);
    if (g_samples.size() < 4096) g_samples.push_back(x);
  }
}

// ---------------------------------------------------------------------------
// Live exactness check (render thread; compared on the worker)
// ---------------------------------------------------------------------------
constexpr uint32_t kMaxVerifyRecs = 65536;
struct Scratch {
  ID3D11Buffer* b = nullptr;
  ID3D11UnorderedAccessView* u = nullptr;
  UINT bytes = 0;
  ID3D11Resource* src = nullptr;  // identity (DCS's resource it mirrors)
};
Scratch g_S[4], g_O[4];  // stock re-run outputs, our arm's outputs (copies of DCS's after its dispatch)
ID3D11Buffer* g_vSmall = nullptr;  // 4 x 48 bytes: pre (u0 8 words + u3), S, O
struct VJob {
  int block = 0;
  bool on = false;
  Outputs s, o;
};
struct VState {
  int phase = 0;  // 0 idle, 1 small read-back pending, 2 ranges pending
  ULONGLONG next = 0;
  int tries = 0;
  bool on = false;
  UINT u1Off = 0, u1Elems = 0, u2Off = 0, u2Elems = 0;  // view offsets (bytes) and element counts
  uint32_t preS2 = 0, preCnt = 0;
  Outputs s, o;
  ID3D11Buffer* big[4] = {};  // S children, O children, S matrices, O matrices
  UINT bigBytes[4] = {};
  bool got[4] = {};
};
VState g_v;
std::mutex g_vjMu;
std::vector<VJob> g_vjobs;  // worker compares
std::atomic<int> g_block{0};

bool MakeScratch(ID3D11Device* d, ID3D11UnorderedAccessView* v, Scratch& s) {
  ID3D11Resource* r = nullptr;
  v->GetResource(&r);
  if (!r) return false;
  r->Release();  // DCS keeps it alive while bound
  D3D11_BUFFER_DESC bd{};
  static_cast<ID3D11Buffer*>(r)->GetDesc(&bd);
  D3D11_UNORDERED_ACCESS_VIEW_DESC vd{};
  v->GetDesc(&vd);
  if (vd.ViewDimension != D3D11_UAV_DIMENSION_BUFFER) return false;
  if (s.b && s.src == r && s.bytes == bd.ByteWidth) {
    D3D11_UNORDERED_ACCESS_VIEW_DESC od{};
    s.u->GetDesc(&od);
    if (!memcmp(&od, &vd, sizeof(vd))) return true;
  }
  RelP(s.u);
  RelP(s.b);
  bd.Usage = D3D11_USAGE_DEFAULT;
  bd.CPUAccessFlags = 0;
  bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
  bd.MiscFlags &= D3D11_RESOURCE_MISC_BUFFER_STRUCTURED | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
  if (FAILED(d->CreateBuffer(&bd, nullptr, &s.b))) return false;
  if (FAILED(d->CreateUnorderedAccessView(s.b, &vd, &s.u))) {
    RelP(s.b);
    return false;
  }
  s.bytes = bd.ByteWidth;
  s.src = r;
  return true;
}
// The check's large buffers (scratch copies of DCS's four outputs, the record read-backs): released when a check ends,
// so no VRAM is held between two checks (render thread).
void ReleaseScratch() {
  for (Scratch* set : {g_S, g_O})
    for (int i = 0; i < 4; ++i) {
      RelP(set[i].u);
      RelP(set[i].b);
      set[i] = Scratch{};
    }
  for (int i = 0; i < 4; ++i) {
    RelP(g_v.big[i]);
    g_v.bigBytes[i] = 0;
  }
}
inline bool ScratchHeld() {
  for (int i = 0; i < 4; ++i)
    if (g_S[i].b || g_O[i].b || g_v.big[i]) return true;
  return false;
}
void ReleaseVerify() {
  ReleaseScratch();
  RelP(g_vSmall);
  g_v = VState{};
}
// Before DCS's dispatch: scratch copies of u0, u2, u3 (u1 only needs a buffer: stock appends into it), and the
// pre-dispatch sums / counter. False: no check this time.
struct VPre {
  ID3D11UnorderedAccessView* u[4] = {};  // DCS's (AddRef)
};
// What a hooked dispatch has rebound at this moment, for DispatchSeh's fault restore (REVIEW_R1 #12). Only our arm
// (RunLive: the arguments kernel, b13, u4) and the check (VerifyEnd: the scratch u0..u3) rebind DCS's state, and both
// already hold DCS's bindings they put back (AddRef'd): those are noted while rebound, so a dispatch without a fault
// reads and releases nothing more (REVIEW_R2 #9). Lives in DispatchSeh's frame.
struct FaultNote {
  ID3D11Buffer* cb = nullptr;               // RunLive: DCS's b13 ...
  ID3D11UnorderedAccessView* u4 = nullptr;  // ... and u4, while the arguments kernel is bound
  bool arm = false;
  ID3D11UnorderedAccessView* vu[4] = {};  // VerifyEnd: DCS's u0..u3, while the scratch copies are bound
  bool check = false;
};
bool VerifyBegin(Ctx* c, ID3D11Device* d, VPre& p) {
  const int sec = g_verifySec.load(std::memory_order_relaxed);
  if (!sec || g_v.phase != 0 || !d) return false;
  const ULONGLONG now = GetTickCount64();
  if (now < g_v.next) return false;
  c->CSGetUnorderedAccessViews(0, 4, p.u);
  bool ok = p.u[0] && p.u[1] && p.u[2] && p.u[3];
  for (int i = 0; i < 4 && ok; ++i) ok = MakeScratch(d, p.u[i], g_S[i]) && MakeScratch(d, p.u[i], g_O[i]);
  if (ok && !g_vSmall) ok = (g_vSmall = Staging(d, 4 * 48)) != nullptr;
  if (!ok) {
    for (auto*& v : p.u) RelP(v);
    ReleaseScratch();
    c_verifySkipped.fetch_add(1, std::memory_order_relaxed);
    g_v.next = now + 1000ull * sec;
    return false;
  }
  for (int i : {0, 2, 3}) {
    ID3D11Resource* r = nullptr;
    p.u[i]->GetResource(&r);
    c->CopyResource(g_S[i].b, r);
    r->Release();
  }
  // pre: u0 words 0..7 at [0, 32), u3 word 0 at [32, 36)
  ID3D11Buffer* r = nullptr;
  UINT off = UavElemBytes(p.u[0], 0, 4, &r);
  CopyBytes(c, g_vSmall, 0, r, off, 32);
  r->Release();
  off = UavElemBytes(p.u[3], 0, 4, &r);
  CopyBytes(c, g_vSmall, 32, r, off, 4);
  r->Release();
  return true;
}
// After DCS's dispatch (its object bound again): our arm's outputs copied, stock re-run on the pre-dispatch copies,
// the small read-backs queued.
void VerifyEnd(Ctx* c, ID3D11Device* d, UINT x, UINT y, UINT z, sfast::DispFn next, VPre& p, bool on,
               FaultNote& fn) {
  for (int i = 0; i < 4; ++i) {
    ID3D11Resource* r = nullptr;
    p.u[i]->GetResource(&r);
    c->CopyResource(g_O[i].b, r);
    r->Release();
  }
  ID3D11UnorderedAccessView* su[4] = {g_S[0].u, g_S[1].u, g_S[2].u, g_S[3].u};
  UINT keep[4] = {~0u, ~0u, ~0u, ~0u};
  for (int i = 0; i < 4; ++i) fn.vu[i] = p.u[i];
  fn.check = true;
  c->CSSetUnorderedAccessViews(0, 4, su, keep);
  sfast::t_inside = true;
  next(c, x, y, z);
  sfast::t_inside = false;
  c->CSSetUnorderedAccessViews(0, 4, p.u, keep);
  fn.check = false;
  // S: u0 words at [48, 80), u3 at [80, 84); O: u0 at [96, 128), u3 at [128, 132)
  UINT off0 = 0, off3 = 0;
  {
    ID3D11Buffer* r = nullptr;
    off0 = UavElemBytes(p.u[0], 0, 4, &r);
    r->Release();
    off3 = UavElemBytes(p.u[3], 0, 4, &r);
    r->Release();
  }
  CopyBytes(c, g_vSmall, 48, g_S[0].b, off0, 32);
  CopyBytes(c, g_vSmall, 80, g_S[3].b, off3, 4);
  CopyBytes(c, g_vSmall, 96, g_O[0].b, off0, 32);
  CopyBytes(c, g_vSmall, 128, g_O[3].b, off3, 4);
  D3D11_UNORDERED_ACCESS_VIEW_DESC d1{}, d2{};
  p.u[1]->GetDesc(&d1);
  p.u[2]->GetDesc(&d2);
  g_v.u1Off = d1.Buffer.FirstElement * 64;
  g_v.u1Elems = d1.Buffer.NumElements;
  g_v.u2Off = d2.Buffer.FirstElement * 64;
  g_v.u2Elems = d2.Buffer.NumElements;
  g_v.on = on;
  g_v.phase = 1;
  g_v.tries = 0;
  for (auto*& v : p.u) RelP(v);
  (void)d;
}
void VerifyDone(bool skipped) {
  if (skipped) c_verifySkipped.fetch_add(1, std::memory_order_relaxed);
  ReleaseScratch();  // the outputs are on the CPU (or the check was dropped): no VRAM held until the next check
  g_v.phase = 0;
  g_v.next = GetTickCount64() + 1000ull * (std::max)(1, g_verifySec.load());
}
bool EnsureBig(ID3D11Device* d, int i, UINT bytes) {
  if (g_v.big[i] && g_v.bigBytes[i] >= bytes) return true;
  RelP(g_v.big[i]);
  g_v.big[i] = Staging(d, bytes);
  g_v.bigBytes[i] = g_v.big[i] ? bytes : 0;
  return g_v.big[i] != nullptr;
}
void PollVerify(Ctx* c, ID3D11Device* d) {
  if (g_v.phase == 1) {
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(g_vSmall, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
      if (++g_v.tries > 4000) VerifyDone(true);
      return;
    }
    if (FAILED(hr)) return VerifyDone(true);
    const uint32_t* w = static_cast<const uint32_t*>(m.pData);
    g_v.s = Outputs{};
    g_v.o = Outputs{};
    g_v.preS2 = w[2];
    g_v.preCnt = w[8];
    memcpy(g_v.s.sums, w + 12, 32);
    g_v.s.cnt = w[20];
    memcpy(g_v.o.sums, w + 24, 32);
    g_v.o.cnt = w[32];
    c->Unmap(g_vSmall, 0);
    g_v.s.preS2 = g_v.o.preS2 = g_v.preS2;
    g_v.s.preCnt = g_v.o.preCnt = g_v.preCnt;
    // Sums or counter already differ: the verdict needs no records.
    if (memcmp(g_v.s.sums, g_v.o.sums, 32) != 0 || g_v.s.cnt != g_v.o.cnt) {
      VJob j;
      j.block = g_block.load();
      j.on = g_v.on;
      j.s = std::move(g_v.s);
      j.o = std::move(g_v.o);
      {
        std::lock_guard<std::mutex> lock(g_vjMu);
        g_vjobs.push_back(std::move(j));
      }
      return VerifyDone(false);
    }
    const uint32_t c0 = g_v.preS2, c1 = g_v.s.sums[2], m0 = g_v.preCnt, m1 = g_v.s.cnt;
    if (c1 < c0 || m1 < m0 || c1 - c0 > kMaxVerifyRecs || m1 - m0 > kMaxVerifyRecs || c1 > g_v.u1Elems ||
        m1 > g_v.u2Elems) {
      Note("asub grid verify: skipped (children [%u, %u) of %u, matrices [%u, %u) of %u: out of the checked range)", c0,
           c1, g_v.u1Elems, m0, m1, g_v.u2Elems);
      return VerifyDone(true);
    }
    const UINT cb = (c1 - c0) * 64, mb = (m1 - m0) * 64;
    if ((cb && (!EnsureBig(d, 0, cb) || !EnsureBig(d, 1, cb))) || (mb && (!EnsureBig(d, 2, mb) || !EnsureBig(d, 3, mb))))
      return VerifyDone(true);
    if (cb) {
      CopyBytes(c, g_v.big[0], 0, g_S[1].b, g_v.u1Off + c0 * 64, cb);
      CopyBytes(c, g_v.big[1], 0, g_O[1].b, g_v.u1Off + c0 * 64, cb);
    }
    if (mb) {
      CopyBytes(c, g_v.big[2], 0, g_S[2].b, g_v.u2Off + m0 * 64, mb);
      CopyBytes(c, g_v.big[3], 0, g_O[2].b, g_v.u2Off + m0 * 64, mb);
    }
    g_v.s.ch.resize(cb / 4);
    g_v.o.ch.resize(cb / 4);
    g_v.s.mats.resize(mb / 4);
    g_v.o.mats.resize(mb / 4);
    for (bool& g : g_v.got) g = false;
    g_v.phase = 2;
    g_v.tries = 0;
    return;
  }
  if (g_v.phase == 2) {
    std::vector<uint32_t>* dst[4] = {&g_v.s.ch, &g_v.o.ch, &g_v.s.mats, &g_v.o.mats};
    for (int i = 0; i < 4; ++i) {
      if (dst[i]->empty() || g_v.got[i]) continue;
      D3D11_MAPPED_SUBRESOURCE m{};
      const HRESULT hr = c->Map(g_v.big[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
      if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
        if (++g_v.tries > 4000) VerifyDone(true);
        return;
      }
      if (FAILED(hr)) return VerifyDone(true);
      memcpy(dst[i]->data(), m.pData, dst[i]->size() * 4);
      c->Unmap(g_v.big[i], 0);
      g_v.got[i] = true;
    }
    VJob j;
    j.block = g_block.load();
    j.on = g_v.on;
    j.s = std::move(g_v.s);
    j.o = std::move(g_v.o);
    {
      std::lock_guard<std::mutex> lock(g_vjMu);
      g_vjobs.push_back(std::move(j));
    }
    VerifyDone(false);
  }
}

// ---------------------------------------------------------------------------
// Identification at dispatch time, by output (render thread: classify, execute; worker: record, evaluate)
// ---------------------------------------------------------------------------
struct Cand {
  ID3D11ComputeShader* cs;  // AddRef
};
std::mutex g_candMu;
std::vector<Cand> g_cands;
inline ViewSig SigOf(ID3D11ShaderResourceView* v) {
  ViewSig s;
  if (!v) return s;
  s.present = true;
  D3D11_SHADER_RESOURCE_VIEW_DESC d{};
  v->GetDesc(&d);
  s.buffer = d.ViewDimension == D3D11_SRV_DIMENSION_BUFFER || d.ViewDimension == D3D11_SRV_DIMENSION_BUFFEREX;
  s.fmt = d.Format;
  s.stride = s.buffer ? chainfast::BufStride(v) : 0;
  return s;
}
inline ViewSig SigOf(ID3D11UnorderedAccessView* v) {
  ViewSig s;
  if (!v) return s;
  s.present = true;
  D3D11_UNORDERED_ACCESS_VIEW_DESC d{};
  v->GetDesc(&d);
  s.buffer = d.ViewDimension == D3D11_UAV_DIMENSION_BUFFER;
  s.fmt = d.Format;
  s.stride = s.buffer ? chainfast::BufStride(v) : 0;
  return s;
}
void Classify(Ctx* c, ID3D11ComputeShader* cs, UINT x, UINT y, UINT z) {
  if (chainfast::DiagHas(g_tried, cs)) return;
  BindSig b;
  b.x = x, b.y = y, b.z = z;
  ID3D11ShaderResourceView* sr[5] = {};
  ID3D11UnorderedAccessView* u[4] = {};
  ID3D11Buffer* cb = nullptr;
  c->CSGetShaderResources(0, 5, sr);
  c->CSGetUnorderedAccessViews(0, 4, u);
  c->CSGetConstantBuffers(0, 1, &cb);
  for (int i = 0; i < 5; ++i) b.srv[i] = SigOf(sr[i]);
  for (int i = 0; i < 4; ++i) b.uav[i] = SigOf(u[i]);
  b.cb0 = cb != nullptr;
  for (auto* v : sr) Rel(v);
  for (auto* v : u) Rel(v);
  Rel(cb);
  if (!chainfast::DiagInsert(g_tried, cs)) return;
  if (!LooksLikeAddSub(b)) return;
  cs->AddRef();
  g_candidates.fetch_add(1, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(g_candMu);
  g_cands.push_back(Cand{cs});
}

// Fingerprint cases: (live parents P) on one synthetic scene; the second is the non-trivial one, the third has more
// live parents than the buffer holds.
struct FpCase {
  uint32_t P;
};
constexpr uint32_t kFpCap = 1024, kFpY = 6, kFpMaxSub = 5, kFpObj = 64, kFpM0 = 256;
const FpCase kFpCases[] = {{0}, {700}, {1500}};
constexpr int kFpN = 3;
struct FpOut {
  ID3D11Buffer* st = nullptr;
  UINT bytes = 0;
  std::vector<uint32_t> data;
};
struct FpJob {
  Cand cand{};
  ID3D11CommandList* cl = nullptr;
  std::vector<FpOut> outs;  // per case, per arm: u0, u3, u1, u2
  size_t mapped = 0;
  std::atomic<int> state{0};  // 1 recorded, 2 executed, 3 read back, -1 failed
  ULONGLONG t0 = 0;
  // The render thread is inside FpOnRender with this job (REVIEW_R1 #10): the worker takes the job back (g_fpJob null)
  // and frees its command list and staging buffers only once this is false (FpRetire).
  std::atomic<bool> inUse{false};
  void ReleaseGpu() {
    for (FpOut& o : outs) RelP(o.st);
    RelP(cl);
  }
};
std::atomic<FpJob*> g_fpJob{nullptr};
std::atomic<bool> g_fpLive{false};
std::vector<FpJob*> g_fpDone;

// A buffer with an optional SRV / UAV (stride 0: typed with fmt), flags extra misc flags.
struct GBuf {
  ID3D11Buffer* b = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  ID3D11UnorderedAccessView* uav = nullptr;
  UINT bytes = 0;
  void Release() {
    RelP(srv);
    RelP(uav);
    RelP(b);
  }
};
inline bool MakeGBuf(ID3D11Device* d, UINT elems, UINT stride, DXGI_FORMAT fmt, const void* init, bool srv, bool uav,
                     UINT misc, GBuf& r) {
  const UINT es = stride ? stride : 4;
  r.bytes = elems * es;
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = r.bytes;
  bd.Usage = D3D11_USAGE_DEFAULT;
  bd.BindFlags = (srv ? D3D11_BIND_SHADER_RESOURCE : 0) | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
  bd.MiscFlags = (stride ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0) | misc;
  bd.StructureByteStride = stride;
  D3D11_SUBRESOURCE_DATA sd{init, 0, 0};
  if (FAILED(d->CreateBuffer(&bd, init ? &sd : nullptr, &r.b))) return false;
  if (srv) {
    D3D11_SHADER_RESOURCE_VIEW_DESC v{};
    v.Format = stride ? DXGI_FORMAT_UNKNOWN : fmt;
    v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    v.Buffer.NumElements = elems;
    if (FAILED(d->CreateShaderResourceView(r.b, &v, &r.srv))) return false;
  }
  if (uav) {
    D3D11_UNORDERED_ACCESS_VIEW_DESC v{};
    v.Format = stride ? DXGI_FORMAT_UNKNOWN : fmt;
    v.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    v.Buffer.NumElements = elems;
    if (FAILED(d->CreateUnorderedAccessView(r.b, &v, &r.uav))) return false;
  }
  return true;
}
inline ID3D11Buffer* MakeImmCb(ID3D11Device* d, const uint32_t* w, UINT words) {
  D3D11_BUFFER_DESC bd{};
  bd.ByteWidth = ((words * 4) + 15) & ~15u;
  bd.Usage = D3D11_USAGE_IMMUTABLE;
  bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
  std::vector<uint32_t> t(bd.ByteWidth / 4, 0);
  memcpy(t.data(), w, words * 4);
  D3D11_SUBRESOURCE_DATA sd{t.data(), 0, 0};
  ID3D11Buffer* b = nullptr;
  d->CreateBuffer(&bd, &sd, &b);
  return b;
}

// One synthetic scene bound like DCS binds addsubobjects; both arms recorded on `dc` (any context of `d`). outs gets,
// per case and arm, staging copies of u0, u3, u1, u2 (in that order). args / argsUav / argsCs: the live grid's objects
// on that device. Used by the fingerprint (DCS's device, deferred) and the tests (WARP, immediate).
struct Scene {
  Synth s;
  GBuf obj, sub, par, seeds, sumsR;
  ID3D11Buffer* cb0 = nullptr;
  void Release() {
    obj.Release(), sub.Release(), par.Release(), seeds.Release(), sumsR.Release();
    RelP(cb0);
  }
};
inline bool MakeScene(ID3D11Device* d, Scene& sc, uint64_t seed, uint32_t nObj, uint32_t maxSub, uint32_t cap, uint32_t y,
                      uint32_t m0) {
  sc.s = MakeSynth(seed, nObj, maxSub, cap, y, m0);
  const Synth& s = sc.s;
  const uint32_t g[4] = {s.cap, s.childCap, 0, 0};
  sc.cb0 = MakeImmCb(d, g, 4);
  return sc.cb0 && MakeGBuf(d, s.nObj, 64, DXGI_FORMAT_UNKNOWN, s.obj.data(), true, false, 0, sc.obj) &&
         MakeGBuf(d, s.nSub, 76, DXGI_FORMAT_UNKNOWN, s.sub.data(), true, false, 0, sc.sub) &&
         MakeGBuf(d, s.cap, 64, DXGI_FORMAT_UNKNOWN, s.par.data(), true, false, 0, sc.par) &&
         MakeGBuf(d, s.nSeeds, 0, DXGI_FORMAT_R32_FLOAT, s.seeds.data(), true, false, 0, sc.seeds) &&
         MakeGBuf(d, 8, 0, DXGI_FORMAT_R32_UINT, nullptr, true, false, 0, sc.sumsR);
}
// The outputs of one run (fresh buffers from the scene's initial state): u0 sums (8, [2] = preS2), u1 children, u2
// matrices (m0 already there), u3 counter.
struct RunBufs {
  GBuf u0, u1, u2, u3;
  void Release() { u0.Release(), u1.Release(), u2.Release(), u3.Release(); }
};
constexpr uint32_t kPreS2 = 5;  // the children's start in the synthetic runs (a non-zero sums[2] before)
inline bool MakeRun(ID3D11Device* d, const Synth& s, RunBufs& r) {
  const uint32_t sums[8] = {11, 22, kPreS2, 33, 44, 55, 66, 77};
  std::vector<uint32_t> ch(static_cast<size_t>(s.childCap) * 16, 0xCDCDCDCDu);
  const uint32_t cnt = s.m0;
  return MakeGBuf(d, 8, 0, DXGI_FORMAT_R32_UINT, sums, false, true, 0, r.u0) &&
         MakeGBuf(d, s.childCap, 64, DXGI_FORMAT_UNKNOWN, ch.data(), false, true, 0, r.u1) &&
         MakeGBuf(d, s.prevCap, 64, DXGI_FORMAT_UNKNOWN, s.prev.data(), false, true, 0, r.u2) &&
         MakeGBuf(d, 1, 4, DXGI_FORMAT_UNKNOWN, &cnt, false, true, 0, r.u3);
}
inline void BindStock(Ctx* c, ID3D11ComputeShader* cs, Scene& sc, RunBufs& r) {
  ID3D11ShaderResourceView* sr[5] = {sc.obj.srv, sc.sub.srv, sc.par.srv, sc.seeds.srv, sc.sumsR.srv};
  ID3D11UnorderedAccessView* uu[4] = {r.u0.uav, r.u1.uav, r.u2.uav, r.u3.uav};
  c->CSSetShader(cs, nullptr, 0);
  c->CSSetConstantBuffers(0, 1, &sc.cb0);
  c->CSSetShaderResources(0, 5, sr);
  c->CSSetUnorderedAccessViews(0, 4, uu, nullptr);
}
inline void Unbind(Ctx* c) {
  ID3D11ShaderResourceView* ns[5] = {};
  ID3D11UnorderedAccessView* nu[8] = {};
  ID3D11Buffer* nb = nullptr;
  c->CSSetShaderResources(0, 5, ns);
  c->CSSetUnorderedAccessViews(0, 8, nu, nullptr);
  c->CSSetConstantBuffers(0, 1, &nb);
  c->CSSetConstantBuffers(kOurCbSlot, 1, &nb);
  c->CSSetShader(nullptr, nullptr, 0);
}
// The live arm on a plain context (no hooks): our arguments kernel with the bound t4 / b0, then DispatchIndirect.
inline void LiveArm(Ctx* c, ID3D11ComputeShader* stock, ID3D11ComputeShader* argsCs, ID3D11Buffer* gridCb,
                    ID3D11Buffer* args, ID3D11UnorderedAccessView* argsUav, UINT x, UINT y) {
  (void)x, (void)y;
  c->CSSetShader(argsCs, nullptr, 0);
  c->CSSetConstantBuffers(kOurCbSlot, 1, &gridCb);
  c->CSSetUnorderedAccessViews(kOurUavSlot, 1, &argsUav, nullptr);
  c->Dispatch(1, 1, 1);
  ID3D11UnorderedAccessView* nu = nullptr;
  c->CSSetUnorderedAccessViews(kOurUavSlot, 1, &nu, nullptr);
  c->CSSetShader(stock, nullptr, 0);
  c->DispatchIndirect(args, 0);
}
// Parse one arm's staged outputs (u0 8 words, u3 1 word, u1 records, u2 matrices) into Outputs.
inline bool ParseRun(const std::vector<uint32_t>& u0, const std::vector<uint32_t>& u3, const std::vector<uint32_t>& u1,
                     const std::vector<uint32_t>& u2, uint32_t preS2, uint32_t preCnt, Outputs& o) {
  if (u0.size() < 8 || u3.empty()) return false;
  memcpy(o.sums, u0.data(), 32);
  o.cnt = u3[0];
  o.preS2 = preS2;
  o.preCnt = preCnt;
  const uint32_t c0 = preS2, c1 = o.sums[2], m0 = preCnt, m1 = o.cnt;
  if (c1 < c0 || m1 < m0 || size_t(c1) * 16 > u1.size() || size_t(m1) * 16 > u2.size()) return false;
  o.ch.assign(u1.begin() + size_t(c0) * 16, u1.begin() + size_t(c1) * 16);
  o.mats.assign(u2.begin() + size_t(m0) * 16, u2.begin() + size_t(m1) * 16);
  return true;
}

// Worker: record DCS's object on the fingerprint cases, both arms, on a deferred context of DCS's device.
bool FpBuild(FpJob& j, ID3D11Device* d) {
  ID3D11ComputeShader* argsCs = g_argsCs.load();
  if (!argsCs) return false;
  ID3D11DeviceContext* dc = nullptr;
  if (FAILED(d->CreateDeferredContext(0, &dc)) || !dc) return false;
  Scene sc;
  bool ok = MakeScene(d, sc, 0xA5B0ull, kFpObj, kFpMaxSub, kFpCap, kFpY, kFpM0);
  GBuf args;
  ok = ok && MakeGBuf(d, 4, 0, DXGI_FORMAT_R32_UINT, nullptr, false, true, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, args);
  const UINT X = (kFpCap + kGroupX - 1) / kGroupX;
  const uint32_t gw[4] = {X, kFpY, 1, 0};
  ID3D11Buffer* gcb = ok ? MakeImmCb(d, gw, 4) : nullptr;
  ok = ok && gcb;
  std::vector<RunBufs> keep;
  auto stage = [&](const GBuf& b) {
    FpOut o;
    o.bytes = b.bytes;
    o.st = Staging(d, b.bytes);
    if (!o.st) {
      ok = false;
      return;
    }
    dc->CopyResource(o.st, b.b);
    j.outs.push_back(std::move(o));
  };
  for (int k = 0; k < kFpN && ok; ++k) {
    const uint32_t sums[8] = {0, kFpCases[k].P, 0, 0, 0, 0, 0, 0};
    dc->UpdateSubresource(sc.sumsR.b, 0, nullptr, sums, 0, 0);
    for (int arm = 0; arm < 2 && ok; ++arm) {
      RunBufs r;
      ok = MakeRun(d, sc.s, r);
      if (ok) {
        BindStock(dc, j.cand.cs, sc, r);
        if (arm == 0)
          dc->Dispatch(X, kFpY, 1);
        else
          LiveArm(dc, j.cand.cs, argsCs, gcb, args.b, args.uav, X, kFpY);
        Unbind(dc);
        stage(r.u0), stage(r.u3), stage(r.u1), stage(r.u2);
      }
      keep.push_back(r);
    }
  }
  if (ok) ok = SUCCEEDED(dc->FinishCommandList(FALSE, &j.cl)) && j.cl;
  dc->Release();
  for (RunBufs& r : keep) r.Release();
  args.Release();
  RelP(gcb);
  sc.Release();
  return ok;
}
// Worker: every case's stock arm has the integer facts, the live arm equals it canonically, and the scene is not
// trivial (children and matrices in case 2).
bool FpEvaluate(const FpJob& j, std::string* why) {
  if (j.outs.size() != static_cast<size_t>(kFpN) * 2 * 4) {
    *why = "outputs missing";
    return false;
  }
  const Synth s = MakeSynth(0xA5B0ull, kFpObj, kFpMaxSub, kFpCap, kFpY, kFpM0);
  const uint32_t pre[8] = {11, 22, kPreS2, 33, 44, 55, 66, 77};
  bool nontrivial = false;
  for (int k = 0; k < kFpN; ++k) {
    Outputs o[2];
    for (int arm = 0; arm < 2; ++arm) {
      const FpOut* f = &j.outs[(k * 2 + arm) * 4];
      if (!ParseRun(f[0].data, f[1].data, f[2].data, f[3].data, kPreS2, kFpM0, o[arm])) {
        char b[200];
        snprintf(b, sizeof(b), "case %d arm %d output not parsable: sums[2] %u (from %u), matrix count %u (from %u), "
                 "%zu / %zu words", k, arm, f[0].data.size() > 2 ? f[0].data[2] : 0u, kPreS2,
                 f[1].data.empty() ? 0u : f[1].data[0], kFpM0, f[2].data.size(), f[3].data.size());
        *why = b;
        return false;
      }
    }
    std::string w;
    if (!IntegerFactsHold(s, kFpCases[k].P, kFpY, pre, o[0], &w)) {
      *why = "stock grid: " + w;
      return false;
    }
    if (!SameOutputs(o[0], o[1], &w)) {
      *why = "live grid != stock grid: " + w;
      return false;
    }
    nontrivial |= !o[0].ch.empty() && !o[0].mats.empty();
  }
  if (!nontrivial) *why = "no children in any case";
  return nontrivial;
}
// Render thread (from the bind notice): execute the recorded test, then read it back without waiting.
void FpOnRenderJob(Ctx* c, FpJob* j) {
  const int st = j->state.load(std::memory_order_acquire);
  if (st == 1) {
    j->state.store(2, std::memory_order_release);
    c->ExecuteCommandList(j->cl, TRUE);  // DCS's state comes back afterwards
    return;
  }
  if (st != 2) return;
  while (j->mapped < j->outs.size()) {
    FpOut& o = j->outs[j->mapped];
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = c->Map(o.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return;
    if (FAILED(hr)) {
      j->state.store(-1, std::memory_order_release);
      return;
    }
    o.data.resize(o.bytes / 4);
    memcpy(o.data.data(), m.pData, o.bytes);
    c->Unmap(o.st, 0);
    ++j->mapped;
  }
  j->state.store(3, std::memory_order_release);
}
// The job is marked in use before it is read, and read only while it is still the published one: the worker, which
// unpublishes it first and then waits for inUse to clear (FpRetire), never frees what this thread is using (both
// sides sequentially consistent: one of them sees the other's store).
void FpOnRender(Ctx* c) {
  FpJob* j = g_fpJob.load();
  if (!j) return;
  j->inUse.store(true);
  if (g_fpJob.load() == j) FpOnRenderJob(c, j);
  j->inUse.store(false, std::memory_order_release);
}
// Worker: the job taken back from the render thread. True when its GPU objects may be released: the render thread is
// not inside FpOnRender with it (waited for up to 2 s; a fault there leaves inUse set: then they are leaked, never freed
// under it).
bool FpRetire(FpJob* j) {
  g_fpJob.store(nullptr);
  for (int i = 0; i < 2000 && j->inUse.load(); ++i) Sleep(1);
  return !j->inUse.load();
}
// Worker, every second: one fingerprint job at a time.
void IdentTick() {
  const ULONGLONG now = GetTickCount64();
  if (FpJob* j = g_fpJob.load()) {
    const int st = j->state.load();
    if (st != 3 && st != -1 && now - j->t0 <= 20000) return;
    g_fpLive = false;
    const bool freeable = FpRetire(j);  // (timed out: the render thread may still be in FpOnRender with it)
    std::string why;
    const bool pass = st == 3 && FpEvaluate(*j, &why);
    if (freeable) j->ReleaseGpu();
    const int n = g_nObj.load();
    if (pass && n < kMaxObj) {
      g_obj[n].store(j->cand.cs);  // keeps the probe's reference
      g_nObj.store(n + 1, std::memory_order_release);
      Log("asub grid: DCS's shader %p is addsubobjects: %d of %d synthetic cases with the stock integer facts, live grid "
          "(our arguments kernel + DispatchIndirect) equal to the stock grid as sets, on DCS's device",
          static_cast<void*>(j->cand.cs), kFpN, kFpN);
    } else if (st != 3 && st != -1) {  // DCS drew nothing for so long (a loading step), or the key was off: no verdict
      static int said = 0;
      if (said++ < 3) Log("asub grid: candidate %p: not run in 20 s: tested again", static_cast<void*>(j->cand.cs));
      std::lock_guard<std::mutex> lock(g_candMu);
      g_cands.push_back(j->cand);  // with its reference
    } else {
      g_rejected.fetch_add(1);
      if (g_rejected.load() <= 10)
        Log("asub grid: candidate %p rejected (%s)", static_cast<void*>(j->cand.cs),
            st == 3 ? why.c_str() : "read back failed");
      j->cand.cs->Release();
    }
    j->cand.cs = nullptr;
    g_fpDone.push_back(j);
    return;
  }
  ID3D11Device* d = chainfast::g_dcsDev;
  if (!d || !g_argsCs.load() || g_benchRunningFlag.load()) return;
  Cand c{nullptr};
  {
    std::lock_guard<std::mutex> lock(g_candMu);
    if (!g_cands.empty()) {
      c = g_cands.front();
      g_cands.erase(g_cands.begin());
    }
  }
  if (!c.cs) return;
  if (IndexOf(c.cs) >= 0 || g_nObj.load() >= kMaxObj) {
    c.cs->Release();
    return;
  }
  FpJob* j = new FpJob;
  j->cand = c;
  j->t0 = now;
  if (!FpBuild(*j, d)) {
    Log("asub grid: candidate %p: test not recordable", static_cast<void*>(c.cs));
    j->ReleaseGpu();
    c.cs->Release();
    j->cand.cs = nullptr;
    g_fpDone.push_back(j);
    return;
  }
  j->state = 1;
  g_fpJob = j;
  g_fpLive = true;
}

// Worker: the arguments kernel and buffer on DCS's device.
bool PrepareArgs() {
  ID3D11Device* d = chainfast::g_dcsDev;
  if (!d) return false;
  if (g_argsCs.load() && g_argsDev == d) return true;
  static bool failed = false;
  if (failed) return false;
  if (g_argsCode.empty() && !chainfast::Compile(kArgsHlsl, "qv_asub_args", g_argsCode, &g_err)) {
    failed = true;
    Log("asub grid: arguments kernel does not compile (stays stock): %s", g_err.c_str());
    return false;
  }
  ID3D11ComputeShader* cs = nullptr;
  GBuf a;
  if (FAILED(d->CreateComputeShader(g_argsCode.data(), g_argsCode.size(), nullptr, &cs)) || !cs ||
      !MakeGBuf(d, 4, 0, DXGI_FORMAT_R32_UINT, nullptr, false, true, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, a)) {
    failed = true;
    Rel(cs);
    a.Release();
    Log("asub grid: arguments kernel or buffer not creatable on DCS's device (stays stock)");
    return false;
  }
  g_args = a.b;
  g_argsUav.store(a.uav);
  g_argsDev = d;
  g_argsCs.store(cs, std::memory_order_release);
  Log("asub grid: arguments kernel ready on DCS's device (%zu bytes)", g_argsCode.size());
  return true;
}

// ---------------------------------------------------------------------------
// Hooks (render thread)
// ---------------------------------------------------------------------------
thread_local bool t_own = false;  // our own CS setter calls: the setter hooks only forward
ID3D11Buffer* GridCbFor(ID3D11Device* d, UINT x, UINT y) {
  for (int i = 0; i < g_nCb; ++i)
    if (g_cb[i].x == x && g_cb[i].y == y) return g_cb[i].b;
  if (!d) return nullptr;
  const uint32_t w[4] = {x, y, 1, 0};
  ID3D11Buffer* b = MakeImmCb(d, w, 4);
  if (!b) return nullptr;
  if (g_nCb < kMaxCb) {
    g_cb[g_nCb++] = GridCb{x, y, b};
    return b;
  }
  // Full (REVIEW_R1 #18: more than kMaxCb grid sizes in a session): the oldest size's buffer is replaced, not the new
  // size left stock. Nothing keeps it bound (RunLive puts DCS's b13 back) and D3D11 holds it for work in flight.
  GridCb& slot = g_cb[g_cbNext];
  g_cbNext = (g_cbNext + 1) % kMaxCb;
  RelP(slot.b);
  slot = GridCb{x, y, b};
  return b;
}
// Our arm: arguments kernel, then DCS's object with DispatchIndirect. DCS's b13 / u4 put back. False: not run (stock).
bool RunLive(Ctx* c, ID3D11Device* d, ID3D11ComputeShader* cur, UINT x, UINT y, sfast::DispFn next, FaultNote& fn) {
  ID3D11ComputeShader* argsCs = g_argsCs.load(std::memory_order_acquire);
  ID3D11UnorderedAccessView* argsUav = g_argsUav.load(std::memory_order_acquire);
  ID3D11Buffer* gcb = GridCbFor(d, x, y);
  if (!argsCs || !argsUav || !g_args || !gcb || !chainfast::g_setOrig) return false;
  ID3D11Buffer* oldCb = nullptr;
  ID3D11UnorderedAccessView* oldU = nullptr;
  t_own = true;
  c->CSGetConstantBuffers(kOurCbSlot, 1, &oldCb);
  c->CSGetUnorderedAccessViews(kOurUavSlot, 1, &oldU);
  fn.cb = oldCb;
  fn.u4 = oldU;
  fn.arm = true;
  chainfast::g_setOrig(c, argsCs, nullptr, 0);
  c->CSSetConstantBuffers(kOurCbSlot, 1, &gcb);
  c->CSSetUnorderedAccessViews(kOurUavSlot, 1, &argsUav, nullptr);
  sfast::t_inside = true;
  next(c, 1, 1, 1);
  sfast::t_inside = false;
  UINT keep = ~0u;
  c->CSSetUnorderedAccessViews(kOurUavSlot, 1, &oldU, &keep);
  c->CSSetConstantBuffers(kOurCbSlot, 1, &oldCb);
  chainfast::g_setOrig(c, cur, nullptr, 0);
  fn.arm = false;
  t_own = false;
  Rel(oldCb);
  Rel(oldU);
  sfast::t_inside = true;
  c->DispatchIndirect(g_args, 0);
  sfast::t_inside = false;
  return true;
}
// A sampled dispatch: t4[1] / t4's view and u0[2] before.
SSlot* SampleBegin(Ctx* c, ID3D11Device* d) {
  SSlot* s = &g_ss[g_ssNext];
  if (s->live) return nullptr;
  if (!s->st && !(s->st = Staging(d, 16))) return nullptr;
  ID3D11ShaderResourceView* t4 = nullptr;
  ID3D11UnorderedAccessView* u0 = nullptr;
  c->CSGetShaderResources(4, 1, &t4);
  c->CSGetUnorderedAccessViews(0, 1, &u0);
  bool ok = t4 && u0;
  if (ok) {
    ID3D11Buffer* r = nullptr;
    UINT off = SrvElemBytes(t4, 1, 4, &r);
    CopyBytes(c, s->st, 0, r, off, 4);
    r->Release();
    off = UavElemBytes(u0, 2, 4, &r);
    CopyBytes(c, s->st, 4, r, off, 4);
    r->Release();
  }
  Rel(t4);
  Rel(u0);
  if (!ok) return nullptr;
  g_ssNext = (g_ssNext + 1) % kSampleSlots;
  return s;
}
void SampleEnd(Ctx* c, SSlot* s, bool ran) {
  ID3D11UnorderedAccessView* u0 = nullptr;
  c->CSGetUnorderedAccessViews(0, 1, &u0);
  if (u0) {
    ID3D11Buffer* r = nullptr;
    const UINT off = UavElemBytes(u0, 2, 4, &r);
    CopyBytes(c, s->st, 8, r, off, 4);
    r->Release();
    u0->Release();
  }
  if (ran) CopyBytes(c, s->st, 12, g_args, 0, 4);
  s->on = ran;
  s->live = true;
  s->tries = 0;
}

// Not inlined into DispatchSeh: the FaultNote it fills lives in DispatchSeh's frame, so each note is in memory before
// the D3D11 call it covers (an inlined body could keep it in a register the __except block never sees).
__declspec(noinline) void DispatchBody(Ctx* c, ID3D11ComputeShader* cur, UINT x, UINT y, UINT z, sfast::DispFn next,
                                       bool* dispatched, FaultNote& fn) {
  ID3D11ComputeShader* bound = nullptr;
  c->CSGetShader(&bound, nullptr, nullptr);
  Rel(bound);
  if (bound != cur) {  // the CSSetShader hook missed a bind: not ours to touch
    c_mismatch.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  c_seen.fetch_add(1, std::memory_order_relaxed);
  (y == 250 ? c_y250 : y == 128 ? c_y128 : c_yOther).fetch_add(1, std::memory_order_relaxed);
  g_reopen.store(false, std::memory_order_relaxed);
  ID3D11Device* d = chainfast::g_dcsDev;
  const bool on = g_on.load(std::memory_order_relaxed) && z == 1;
  const bool timing = (g_timing.load(std::memory_order_relaxed) & 1) != 0;
  SSlot* sm = timing && (g_rt.dispatches++ % kSampleEvery) == 0 && d ? SampleBegin(c, d) : nullptr;  // measure only
  VPre vp;
  const bool ver = VerifyBegin(c, d, vp);
  if (ver && g_rt.cur >= 0) g_ring[g_rt.cur].verify = true;
  const int t0 = timing ? Stamp(c, d) : -1;
  bool ran = on && RunLive(c, d, cur, x, y, next, fn);
  if (!ran) {
    sfast::t_inside = true;
    next(c, x, y, z);
    sfast::t_inside = false;
  }
  *dispatched = true;
  (ran ? c_replaced : on ? c_fail : c_stock).fetch_add(1, std::memory_order_relaxed);
  if (t0 >= 0) AddPair(t0, Stamp(c, d), kPairAsub);
  if (sm) SampleEnd(c, sm, ran);
  if (ver) VerifyEnd(c, d, x, y, z, next, vp, ran, fn);
}
int FaultFilter(EXCEPTION_POINTERS* ep) {
  (void)ep;
  return EXCEPTION_EXECUTE_HANDLER;
}
// After a fault inside DispatchBody (REVIEW_R1 #12): DCS's compute state as it was at the dispatch, which our arm
// (RunLive: the arguments kernel, b13, u4) or the check (VerifyEnd: the scratch u0..u3) may have left rebound, so the
// stock dispatch that follows (shader_fast.h, dispatched false) or DCS's next one runs on DCS's own bindings. The
// shader always; b13 / u4 and u0..u3 when the note says they were rebound at the fault (the others are DCS's as they
// were). The noted references are not released: after a fault their state is not known (a small leak, once).
void FaultRestore(Ctx* c, ID3D11ComputeShader* cur, const FaultNote& fn) {
  __try {
    t_own = true;
    if (chainfast::g_setOrig) chainfast::g_setOrig(c, cur, nullptr, 0);
    else c->CSSetShader(cur, nullptr, 0);
    UINT keep[4] = {~0u, ~0u, ~0u, ~0u};  // the append counters as they are
    if (fn.arm) {
      ID3D11Buffer* cb = fn.cb;
      ID3D11UnorderedAccessView* u4 = fn.u4;
      c->CSSetConstantBuffers(kOurCbSlot, 1, &cb);
      c->CSSetUnorderedAccessViews(kOurUavSlot, 1, &u4, keep);
    }
    if (fn.check) {
      ID3D11UnorderedAccessView* vu[4] = {fn.vu[0], fn.vu[1], fn.vu[2], fn.vu[3]};
      c->CSSetUnorderedAccessViews(0, 4, vu, keep);
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
  t_own = false;
}
bool DispatchSeh(Ctx* c, ID3D11ComputeShader* cur, UINT x, UINT y, UINT z, sfast::DispFn next) {
  bool dispatched = false;
  FaultNote fn;  // filled by RunLive / VerifyEnd while they hold DCS's bindings rebound
  __try {
    DispatchBody(c, cur, x, y, z, next, &dispatched, fn);
  } __except (FaultFilter(GetExceptionInformation())) {
    g_disabled = true;
    sfast::t_inside = false;
    t_own = false;
    FaultRestore(c, cur, fn);
  }
  return dispatched;
}
// shader_fast.h's TryDispatch, for DCS's bound shader.
bool ExtDispatch(Ctx* c, ID3D11ComputeShader* cur, UINT x, UINT y, UINT z, sfast::DispFn next) {
  if (!Wanted() || !cur) return false;
  if (IndexOf(cur) < 0) {
    if (g_identOpen.load(std::memory_order_relaxed) && z == 1 && x >= 1 && y >= 1) Classify(c, cur, x, y, z);
    return false;
  }
  return DispatchSeh(c, cur, x, y, z, next);
}

// The three CS setters: forward, then (an identified object bound) the Dispatch hook back in.
enum Setter : int { kSetSrv = 0, kSetUav = 1, kSetCb = 2, kSetters = 3 };
const char* const kSetterName[kSetters] = {"CSSetShaderResources", "CSSetUnorderedAccessViews", "CSSetConstantBuffers"};
int g_setSlot[kSetters] = {-1, -1, -1};
void* volatile g_setOrig[kSetters] = {};
void* g_setSeen[kSetters] = {};  // F1: each slot's entry at the first arm
void** g_setVt = nullptr;
using SrvFn = void(STDMETHODCALLTYPE*)(Ctx*, UINT, UINT, ID3D11ShaderResourceView* const*);
using UavFn = void(STDMETHODCALLTYPE*)(Ctx*, UINT, UINT, ID3D11UnorderedAccessView* const*, const UINT*);
using CbFn = void(STDMETHODCALLTYPE*)(Ctx*, UINT, UINT, ID3D11Buffer* const*);
// rt_measure.h's [RtMeasure] EmptyOracle (empty_live.h, measure only): true for a bound object whose dispatches it
// observes; the setter hooks then put the Dispatch hook back for it too (else a d3d11 table toggle between bind and
// dispatch hides the dispatch from the observer). It is asked about the object actually bound (CSGetShader), not
// chain_fast.h's pointer: when d3d11's table toggle hides DCS's bind, that pointer still names the previous kernel, and
// for DCS's main Parse (S14, bound right after two "other" kernels) the observer then never saw a dispatch (oracle
// flight 20261206-0852: chains=0).
std::atomic<bool (*)(ID3D11ComputeShader*)> g_obsWants{nullptr};
std::atomic<void (*)(ID3D11DeviceContext*)> g_obsSetter{nullptr};  // EmptyOracle's live sequence dump (measure only)
// Statistics of the hooks below. One writer (the render thread: DCS's immediate context only), so a plain load and store: a locked add straight
// after an upload waits until the bytes the driver wrote have left the processor (about 60 ns, artifacts/research-2026-12-22/H/lockbench.cpp),
// thousands of times a frame. The log reads them and never writes: a plain store would bring back what an exchange(0) had taken.
// Without a key, as in 0.8.
inline void Bump(std::atomic<uint64_t>& c) { c.store(c.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }
std::atomic<uint64_t> g_setterCalls{0};  // CS setter calls seen (empty_live.h: a dispatch observed twice has none between)

// EmptyOracle's toggle points (measure only, only while the observer wants the bound object). d3d11 toggles its table
// on Flush, GetData or a waiting Map (ExecuteCommandList too: the split filter's, not hooked here); the first call
// through a toggled entry then writes the normal entries back over the Dispatch hook. Between DCS's last CS setter and
// its dispatch nothing of ours would run, and DCS's constant uploads there go through toggled entries: the Parse is
// hidden (test empty_oracle_test.h "toggles", orders A/B). After each of these calls the table is put back to normal by
// one private 16-byte upload (as fixation_depth.h / early_shaders.h Normalize do) and the Dispatch hook re-armed.
// Armed at a setter or bind of a wanted object, withdrawn at the first setter or bind of any other object and at
// every top-level pass begin (empty_live.h FrameStep): only inside DCS's culling chains, never over another hook of
// this payload (refused, counted), so the graphics passes' own toggle-point arms (fixation_depth.h) never meet it.
// UpdateSubresource too (2026-12-06, the toggle replay with a Flush toggle): an upload through a toggled entry makes
// d3d11 write its normal entries back over the Dispatch hook the setters had just re-armed on the toggled table.
enum Tp : int { kTpMap = 0, kTpFlush = 1, kTpGetData = 2, kTpUpdate = 3, kTps = 4 };
const char* const kTpName[kTps] = {"Map", "Flush", "GetData", "UpdateSubresource"};
int g_tpSlot[kTps] = {-1, -1, -1, -1};
void* volatile g_tpOrig[kTps] = {};
void* g_tpSeen[kTps] = {};  // F1: each slot's entry at the first arm
void** g_tpVt = nullptr;
bool g_tpIn = false;  // render thread
ID3D11Buffer* g_tpTiny = nullptr;
std::atomic<uint64_t> c_tpRepairs{0}, c_tpRefused{0};
using MapFn = HRESULT(STDMETHODCALLTYPE*)(Ctx*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
using FlushFn = void(STDMETHODCALLTYPE*)(Ctx*);
using GetDataFn = HRESULT(STDMETHODCALLTYPE*)(Ctx*, ID3D11Asynchronous*, void*, UINT, UINT);
using UpdFn = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);
thread_local bool t_inTp = false;
bool g_upWanted = false;  // render thread: EmptyOracle's upload capture wants the UpdateSubresource entry (ArmUpload)
void ArmUpload(Ctx* c);  // the repair's own upload comes back through H_TpUpdate: not repaired again
void AfterTogglePoint(Ctx* c) {
  if (c != chainfast::g_ctx || t_inTp) return;
  void** vt = sfast::g_vt;
  if (!vt || sfast::g_slot < 0 || *reinterpret_cast<void***>(c) != vt) return;
  if (vt[sfast::g_slot] == reinterpret_cast<void*>(&sfast::H_Dispatch)) return;  // nothing toggled
  if (!g_tpTiny) {
    ID3D11Device* d = nullptr;
    c->GetDevice(&d);
    D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (d && FAILED(d->CreateBuffer(&bd, nullptr, &g_tpTiny))) g_tpTiny = nullptr;
    if (d) d->Release();
  }
  static const uint32_t zero[4] = {};
  t_inTp = true;
  if (g_tpTiny) c->UpdateSubresource(g_tpTiny, 0, nullptr, zero, 0, 0);  // through d3d11's current entry: normal again
  t_inTp = false;
  if (g_upWanted) ArmUpload(c);  // the normal entries replaced the upload capture too
  sfast::Rearm(c);
  if (vt[sfast::g_slot] == reinterpret_cast<void*>(&sfast::H_Dispatch)) Bump(c_tpRepairs);
}
void* TpOnward(Ctx* c, int i) { return g_tpVt ? d3ds::Onward(c, &g_tpVt[g_tpSlot[i]], &g_tpOrig[i]) : g_tpOrig[i]; }  // #62
HRESULT STDMETHODCALLTYPE H_TpMap(Ctx* c, ID3D11Resource* r, UINT s, D3D11_MAP t, UINT f, D3D11_MAPPED_SUBRESOURCE* m) {
  void* const to = TpOnward(c, kTpMap);
  if (!to) return E_FAIL;
  const HRESULT hr = reinterpret_cast<MapFn>(to)(c, r, s, t, f, m);
  AfterTogglePoint(c);
  return hr;
}
void STDMETHODCALLTYPE H_TpFlush(Ctx* c) {
  if (void* const to = TpOnward(c, kTpFlush)) reinterpret_cast<FlushFn>(to)(c);
  AfterTogglePoint(c);
}
HRESULT STDMETHODCALLTYPE H_TpGetData(Ctx* c, ID3D11Asynchronous* a, void* p, UINT n, UINT f) {
  void* const to = TpOnward(c, kTpGetData);
  if (!to) return E_FAIL;
  const HRESULT hr = reinterpret_cast<GetDataFn>(to)(c, a, p, n, f);
  AfterTogglePoint(c);
  return hr;
}
// EmptyOracle's upload capture (levers audit E10, measure only): the same UpdateSubresource entry also hands DCS's
// uploads to the observer. Armed at every top-level pass begin while the oracle is on (ArmUpload), so it stays in across
// the binds of the chain's other kernels (WithdrawTp leaves it); a d3d11 toggle takes it out until the next arm point.
std::atomic<void (*)(Ctx*, ID3D11Resource*, const D3D11_BOX*, const void*)> g_obsUpload{nullptr};
std::atomic<uint64_t> c_upArms{0}, c_upRefused{0};
void STDMETHODCALLTYPE H_TpUpdate(Ctx* c, ID3D11Resource* r, UINT s, const D3D11_BOX* b, const void* p, UINT rp, UINT dp) {
  if (void* const to = TpOnward(c, kTpUpdate)) reinterpret_cast<UpdFn>(to)(c, r, s, b, p, rp, dp);
  if (c == chainfast::g_ctx && s == 0 && !t_inTp)
    if (auto f = g_obsUpload.load(std::memory_order_acquire)) f(c, r, b, p);
  if (g_tpIn) AfterTogglePoint(c);
  // armed over a toggled table, the call above went through d3d11's "after flush" entry, which wrote the normal
  // entries back over this one: in again at once (the normal entry is now the one forwarded to)
  if (g_upWanted && g_tpVt && g_tpVt[g_tpSlot[kTpUpdate]] != reinterpret_cast<void*>(&H_TpUpdate) &&
      c == chainfast::g_ctx && !t_inTp) {
    // Fixation depth's upload hook holds the entry and forwards here: ArmUpload would find a hook of ours and leave it (c_upRefused), every time.
    if (HookLean(kHlChain) && g_tpVt[g_tpSlot[kTpUpdate]] == reinterpret_cast<void*>(&fixdepth::UsHook)) return;
    ArmUpload(c);
  }
}
void* const kTpHooks[kTps] = {reinterpret_cast<void*>(&H_TpMap), reinterpret_cast<void*>(&H_TpFlush),
                              reinterpret_cast<void*>(&H_TpGetData), reinterpret_cast<void*>(&H_TpUpdate)};
const bool g_upCaptureNamed = (d3ds::g_upCaptureHook = reinterpret_cast<void*>(&H_TpUpdate), true);
const bool g_upCaptureOverNamed = (d3ds::g_upCaptureOver = [](void* cur) {
  if (d3ds::InPayload(cur) || !d3ds::AdoptOnArm(cur, g_tpSeen[kTpUpdate], &g_tpVt[g_tpSlot[kTpUpdate]])) return false;
  g_tpOrig[kTpUpdate] = cur;
  return true;
}, true);
void ArmTp(Ctx* c) {
  void** vt = *reinterpret_cast<void***>(c);
  if (g_tpSlot[0] < 0)
    for (int i = 0; i < kTps; ++i) g_tpSlot[i] = DcsQv_ContextSlot(kTpName[i]);
  if (g_tpVt && g_tpVt != vt) return;  // DCS's immediate context only
  g_tpVt = vt;
  for (int i = 0; i < kTps; ++i) {
    if (g_tpSlot[i] < 0) continue;
    void* cur = vt[g_tpSlot[i]];
    if (cur == kTpHooks[i]) continue;
    if (d3ds::InPayload(cur) || !d3ds::AdoptOnArm(cur, g_tpSeen[i], &vt[g_tpSlot[i]])) {  // F1: nor another program's hook after ours
      Bump(c_tpRefused);
      continue;
    }
    g_tpOrig[i] = cur;
    d3ds::WriteTablePointer(&vt[g_tpSlot[i]], kTpHooks[i]);
    g_tpIn = true;
  }
}
void WithdrawTp() {
  if (!g_tpVt || !g_tpIn) return;
  for (int i = 0; i < kTps; ++i) {
    if (i == kTpUpdate && g_upWanted) continue;  // the upload capture keeps it
    if (g_tpSlot[i] >= 0 && g_tpVt[g_tpSlot[i]] == kTpHooks[i]) {
      d3ds::WriteTablePointer(&g_tpVt[g_tpSlot[i]], g_tpOrig[i]);
      g_tpSeen[i] = g_tpOrig[i];
    }
  }
  g_tpIn = false;
}
void ArmUpload(Ctx* c) {
  g_upWanted = true;
  void** vt = *reinterpret_cast<void***>(c);
  if (g_tpSlot[0] < 0)
    for (int i = 0; i < kTps; ++i) g_tpSlot[i] = DcsQv_ContextSlot(kTpName[i]);
  if ((g_tpVt && g_tpVt != vt) || g_tpSlot[kTpUpdate] < 0) return;
  g_tpVt = vt;
  void* cur = vt[g_tpSlot[kTpUpdate]];
  if (cur == kTpHooks[kTpUpdate]) return;
  if (d3ds::InPayload(cur) || !d3ds::AdoptOnArm(cur, g_tpSeen[kTpUpdate], &vt[g_tpSlot[kTpUpdate]])) {  // F1
    Bump(c_upRefused);
    return;
  }
  g_tpOrig[kTpUpdate] = cur;
  d3ds::WriteTablePointer(&vt[g_tpSlot[kTpUpdate]], kTpHooks[kTpUpdate]);
  Bump(c_upArms);
}
void WithdrawUpload() {
  g_upWanted = false;
  if (!g_tpVt || g_tpIn || g_tpSlot[kTpUpdate] < 0) return;
  if (g_tpVt[g_tpSlot[kTpUpdate]] == kTpHooks[kTpUpdate]) {
    d3ds::WriteTablePointer(&g_tpVt[g_tpSlot[kTpUpdate]], g_tpOrig[kTpUpdate]);
    g_tpSeen[kTpUpdate] = g_tpOrig[kTpUpdate];
  }
}

void AfterSetter(Ctx* c) {
  if (t_own || c != chainfast::g_ctx) return;
  // Only while EmptyOracle / EmptySkip observe (review 3: no per-setter atomic for AsubGpuGrid users otherwise).
  if (auto f = g_obsSetter.load(std::memory_order_relaxed)) {
    Bump(g_setterCalls);
    f(c);
  }
  bool want = Wanted() && IndexOf(chainfast::g_curCs) >= 0;
  if (!want)
    if (auto f = g_obsWants.load(std::memory_order_acquire)) {
      ID3D11ComputeShader* bound = nullptr;
      c->CSGetShader(&bound, nullptr, nullptr);
      if (bound) bound->Release();  // a key only
      want = f(bound);
      want ? ArmTp(c) : WithdrawTp();  // EmptyOracle's toggle points: only while a wanted object is bound
    }
  if (!want) return;
  void** vt = sfast::g_vt;
  if (!vt || sfast::g_slot < 0 || *reinterpret_cast<void***>(c) != vt) return;
  void* const before = vt[sfast::g_slot];
  if (before == reinterpret_cast<void*>(&sfast::H_Dispatch)) return;
  sfast::Rearm(c);
  if (vt[sfast::g_slot] != before) c_setterRearms.fetch_add(1, std::memory_order_relaxed);
}
void* SetOnward(Ctx* c, int i) { return g_setVt ? d3ds::Onward(c, &g_setVt[g_setSlot[i]], &g_setOrig[i]) : g_setOrig[i]; }  // #62
void STDMETHODCALLTYPE H_SetSrv(Ctx* c, UINT s, UINT n, ID3D11ShaderResourceView* const* v) {
  if (void* const to = SetOnward(c, kSetSrv)) reinterpret_cast<SrvFn>(to)(c, s, n, v);
  AfterSetter(c);
}
void STDMETHODCALLTYPE H_SetUav(Ctx* c, UINT s, UINT n, ID3D11UnorderedAccessView* const* v, const UINT* ic) {
  if (void* const to = SetOnward(c, kSetUav)) reinterpret_cast<UavFn>(to)(c, s, n, v, ic);
  d3ds::OmTouched(HookLean(kHlLocks) && GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed));  // d3d11 unbinds an output-merger view of the same resource with no OM call (fixation_depth.h MaskKeep)
  AfterSetter(c);
}
const bool g_csUavHookNamed = (d3ds::g_csUavHook = reinterpret_cast<void*>(&H_SetUav), true);
void STDMETHODCALLTYPE H_SetCb(Ctx* c, UINT s, UINT n, ID3D11Buffer* const* b) {
  if (void* const to = SetOnward(c, kSetCb)) reinterpret_cast<CbFn>(to)(c, s, n, b);
  AfterSetter(c);
}
void* const kSetHooks[kSetters] = {reinterpret_cast<void*>(&H_SetSrv), reinterpret_cast<void*>(&H_SetUav),
                                   reinterpret_cast<void*>(&H_SetCb)};
// At a bind of an identified object: the setter hooks in where d3d11's entries are (never over another hook of ours).
void ArmSetters(Ctx* c) {
  void** vt = *reinterpret_cast<void***>(c);
  if (g_setSlot[0] < 0)
    for (int i = 0; i < kSetters; ++i) g_setSlot[i] = DcsQv_ContextSlot(kSetterName[i]);
  if (g_setVt && g_setVt != vt) return;  // one context table (DCS's immediate context)
  g_setVt = vt;
  for (int i = 0; i < kSetters; ++i) {
    if (g_setSlot[i] < 0) continue;
    void* cur = vt[g_setSlot[i]];
    if (cur == kSetHooks[i]) continue;
    if (d3ds::InPayload(cur) || !d3ds::AdoptOnArm(cur, g_setSeen[i], &vt[g_setSlot[i]])) {  // F1: nor another program's hook after ours
      c_setterRefused.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    g_setOrig[i] = cur;
    d3ds::WriteTablePointer(&vt[g_setSlot[i]], kSetHooks[i]);
  }
}
void WithdrawSetters() {
  if (!g_setVt) return;
  for (int i = 0; i < kSetters; ++i)
    if (g_setSlot[i] >= 0 && g_setVt[g_setSlot[i]] == kSetHooks[i]) {
      d3ds::WriteTablePointer(&g_setVt[g_setSlot[i]], g_setOrig[i]);
      g_setSeen[i] = g_setOrig[i];
    }
}
// shader_fast.h's OnSet (every bind on DCS's context, before it): for an identified object the bind count and the
// setter hooks. True: re-arm the Dispatch hook (also while identifying: every dispatch is then classified).
bool ExtOnSet(Ctx* c, ID3D11ComputeShader* s) {
  if (!Wanted()) return false;
  if (IndexOf(s) >= 0) {
    c_binds.fetch_add(1, std::memory_order_relaxed);
    ArmSetters(c);
    return true;
  }
  return g_identOpen.load(std::memory_order_relaxed);
}

// Between two top-level passes (nothing of any feature's per-pass arms in the table; the tests call it directly): the
// fingerprint's command list (ExecuteCommandList toggles d3d11's table: never inside a pass) and its read-back.
void BetweenPasses(Ctx* c) {
  if (g_fpLive.load(std::memory_order_relaxed)) FpOnRender(c);
}
// Once per frame (also called by the tests without the pass hook): read-backs, cache reset.
void RenderPoll(Ctx* c, ID3D11Device* d) {
  if (g_resetReq.load(std::memory_order_relaxed) && g_resetReq.exchange(false)) {
    for (SSlot& s : g_ss) s.live = false;
    g_v.phase = 0;
    ReleaseScratch();  // recreated at the next check (sizes may change with the scene)
    g_v.next = GetTickCount64() + kVerifyAfterEventMs;  // one check once the new scene has settled
  }
  for (TSlot& s : g_ring)
    if (s.pending && PollSlot(c, s)) s.pending = false;
  PollSamples(c);
  if (g_v.phase) PollVerify(c, d);
}
// The pass execute hook's boundary callback: frames, frame / G-buffer timestamps, read-backs.
void BoundaryBody(void* pass, bool begin, int depth) {
  if (depth != 0) return;
  Ctx* c = chainfast::g_ctx;
  ID3D11Device* d = chainfast::g_dcsDev;
  if (!c || !d) return;
  const bool timing = (g_timing.load(std::memory_order_relaxed) & 1) != 0;
  if (begin) {
    BetweenPasses(c);
    const uint64_t f = ptiming::g_execFrame.load(std::memory_order_relaxed);
    if (f != g_rt.frame) {
      g_rt.frame = f;
      c_frames.fetch_add(1, std::memory_order_relaxed);
      CloseFrameSlot(c);
      if (timing) OpenFrameSlot(c, d);
      RenderPoll(c, d);
    }
    if (timing && g_rt.cur >= 0 && plod::KindRaw(pass) == plod::kGBuffer) g_rt.gbTs = Stamp(c, d);
  } else if (g_rt.cur >= 0) {
    TSlot& s = g_ring[g_rt.cur];
    if (s.open && s.ts[1]) {
      c->End(s.ts[1]);
      s.endIssued = true;
    }
    if (g_rt.gbTs >= 0) AddPair(g_rt.gbTs, Stamp(c, d), kPairGb);
    g_rt.gbTs = -1;
  }
}
void OnBoundary(void* pass, bool begin, int depth) {
  if (g_disabled.load(std::memory_order_relaxed)) return;
  __try {
    BoundaryBody(pass, begin, depth);
  } __except (FaultFilter(GetExceptionInformation())) {
    g_disabled = true;
  }
}

// ---------------------------------------------------------------------------
// Worker: configuration, identification, the window line, verify verdicts
// ---------------------------------------------------------------------------
struct WorkerState {
  bool configured = false;
  int on = 0, timing = 0, verifySec = 0, logSec = kLogSecDefault, block = 0;
  ULONGLONG windowStart = 0;
  uint64_t verifyOk0 = 0, verifyFail0 = 0, rearms0 = 0, cand0 = 0, rej0 = 0;
  bool hooked = false;
};
WorkerState g_w;
Window TakeWindow(double sec, bool partial) {
  Window w;
  w.sec = sec;
  w.partial = partial;
  w.block = g_w.block, w.on = g_w.on, w.timing = g_w.timing, w.verifySec = g_w.verifySec;
  auto take = [](std::atomic<uint64_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
  w.frames = take(c_frames), w.binds = take(c_binds), w.seen = take(c_seen), w.replaced = take(c_replaced);
  w.stock = take(c_stock), w.failures = take(c_fail), w.mismatch = take(c_mismatch);
  w.y250 = take(c_y250), w.y128 = take(c_y128), w.yOther = take(c_yOther);
  w.gpuFrames = take(c_gpuFrames), w.gpuDropped = take(c_gpuDropped), w.gpuDisjoint = take(c_gpuDisjoint);
  w.gpuVerify = take(c_gpuVerify);
  w.asubMs = double(take(c_asubNs)) / 1e6, w.asubN = take(c_asubN);
  w.frameMs = double(take(c_frameNs)) / 1e6, w.frameN = take(c_frameN);
  w.gbMs = double(take(c_gbNs)) / 1e6, w.gbN = take(c_gbN);
  w.setterRearms = take(c_setterRearms), w.setterRefused = take(c_setterRefused);
  w.verifySkipped = take(c_verifySkipped);
  const uint64_t ok = g_verifyOk.load(), fail = g_verifyFail.load(), re = sfast::g_rearms.load();
  const uint64_t ca = g_candidates.load(), rj = g_rejected.load();
  w.verifyOk = ok - g_w.verifyOk0, w.verifyFail = fail - g_w.verifyFail0, w.rearms = re - g_w.rearms0;
  w.candidates = ca - g_w.cand0, w.rejected = rj - g_w.rej0;
  g_w.verifyOk0 = ok, g_w.verifyFail0 = fail, g_w.rearms0 = re, g_w.cand0 = ca, g_w.rej0 = rj;
  w.objects = static_cast<uint64_t>(g_nObj.load());
  std::vector<Sample> sm;
  {
    std::lock_guard<std::mutex> lock(g_sampleMu);
    sm.swap(g_samples);
  }
  std::vector<uint32_t> p, x, ch;
  for (const Sample& s : sm) {
    p.push_back(s.parents);
    ch.push_back(s.postS2 - s.preS2);
    if (s.on) x.push_back(s.liveX);
  }
  w.samples = p.size(), w.xSamples = x.size();
  uint32_t dummy = 0;
  Stats3(p, &w.pMin, &w.pMed, &w.pMax);
  Stats3(x, &w.xMin, &w.xMed, &w.xMax);
  Stats3(ch, &dummy, &w.cMed, &w.cMax);
  return w;
}
// The worker's verdicts on the queued same-frame checks.
void CompareJobs() {
  std::vector<VJob> jobs;
  {
    std::lock_guard<std::mutex> lock(g_vjMu);
    jobs.swap(g_vjobs);
  }
  for (const VJob& j : jobs) {
    std::string why;
    const bool ok = SameOutputs(j.s, j.o, &why);
    (ok ? g_verifyOk : g_verifyFail).fetch_add(1);
    Log("asub grid verify: block %d, %s vs stock re-run on the pre-dispatch copies: children %zu (from %u), matrices "
        "%zu (from %u), sums[1] %u: %s%s%s",
        j.block, j.on ? "live grid" : "stock (control)", j.s.ch.size() / 16, j.s.preS2, j.s.mats.size() / 16,
        j.s.preCnt, j.s.sums[1], ok ? "OK" : "FAIL", ok ? "" : " (", ok ? "" : (why + ")").c_str());
    // A FAIL (live grid, or the stock control: then the comparison itself cannot vouch for the grid) latches the grid
    // off for the session: DCS's own grid from the next dispatch on.
    if (!ok && !g_disabled.exchange(true)) g_verifyLatched = true;
  }
}
void ReleaseObjects();
PartStatus g_status{"asub grid"};
// Every second from the worker (worker.inc TickEngineParts). on / timing: the keys as applied (0 under the kill
// switch); verifySec: the check's period (it runs only while the hooks are in, i.e. on or timing); block: the A/B
// runner's tag (a change starts a new window). With on and timing both 0 nothing is installed.
void Configure(int on, int timing, int verifySec, int logSec, int block) {
  on = on ? 1 : 0;
  timing &= 1;
  verifySec = VerifySecFromKey(verifySec);
  logSec = LogSecFromKey(logSec);
  if (g_disabled.load()) on = 0, timing = 0;
  if (!on && !timing) verifySec = 0;
  const bool wanted = on || timing;
  g_status.Set(StatusText(on != 0, g_disabled.load(), g_verifyLatched.load(), g_nObj.load() > 0));
  // drift: the kill switch turned g_on off directly (engine.inc SetEngineOff) and back on within one worker tick: the
  // keys as applied did not change, the live flag did; written again (REVIEW_R1 #11).
  const bool drift = g_w.configured && g_on.load() != (g_w.on != 0);
  const bool changed = !g_w.configured || drift || on != g_w.on || timing != g_w.timing || verifySec != g_w.verifySec ||
                       block != g_w.block;
  g_w.logSec = logSec;
  if (changed) {
    const bool wasOn = g_w.configured && (g_w.on || g_w.timing || g_w.verifySec);
    const ULONGLONG now = GetTickCount64();
    if (wasOn && g_w.windowStart) {
      const Window w = TakeWindow((now - g_w.windowStart) / 1000.0, true);
      if (w.frames || w.seen) Log("%s", SummaryLine(w).c_str());
    }
    g_w.configured = true;
    g_w.on = on, g_w.timing = timing, g_w.verifySec = verifySec, g_w.block = block;
    g_window.fetch_add(1);
    g_block = block;
    g_timing = timing;
    g_verifySec = verifySec;
    g_on = on != 0;
    TakeWindow(0, false);  // what the render thread counted under the old setting
    g_w.windowStart = now;
    if (wanted || wasOn)
      Log("asub grid: block %d: [ChainFast] AsubGpuGrid=%d (%s), timing %d, verify every %d s; a new window starts", block,
          on, on ? "addsubobjects dispatched with the live grid" : "DCS's own grid", timing, verifySec);
  }
  g_wanted = wanted;
  sfast::g_extLive = wanted;
  if (wanted && !g_w.hooked) {
    sfast::g_extDispatch = &ExtDispatch;
    sfast::g_extOnSet = &ExtOnSet;
    ptiming::Install();
    ptiming::g_asubBoundary = &OnBoundary;
    g_w.hooked = true;
  }
  if (!wanted) {
    g_identOpen = false;
    return;
  }
  PrepareArgs();
  IdentTick();
  g_identOpen = g_argsCs.load() != nullptr && (g_nObj.load() == 0 || g_reopen.load());
}
// The render thread's notes, the verdicts and, every [ChainFast] AsubGpuGridLogSec seconds, the window line.
void WorkerLog() {
  {
    std::vector<std::string> notes;
    {
      std::lock_guard<std::mutex> lock(g_noteMu);
      notes.swap(g_notes);
    }
    for (const std::string& n : notes) Log("%s", n.c_str());
  }
  CompareJobs();
  static bool offLogged = false;
  if (g_disabled.load() && !offLogged) {
    offLogged = true;
    Log("asub grid: OFF for this session (%s): DCS's own grid from now on",
        g_verifyLatched.load() ? "an exactness check FAILed" : "a fault in its hooks, or the engine's fault latch");
  }
  if (g_disabled.load()) g_status.Set(StatusText(false, true, g_verifyLatched.load()));
  const ULONGLONG now = GetTickCount64();
  if (!g_w.windowStart) {
    g_w.windowStart = now;
    return;
  }
  if (!(g_w.on || g_w.timing || g_w.verifySec)) {
    g_w.windowStart = now;
    TakeWindow(0, false);
    return;
  }
  if (now - g_w.windowStart >= static_cast<ULONGLONG>(g_w.logSec) * 1000) {
    const Window w = TakeWindow((now - g_w.windowStart) / 1000.0, false);
    g_w.windowStart = now;
    if (w.frames || w.seen) Log("%s", SummaryLine(w).c_str());
  }
}
// A mission ends, loads or the player changes slot (any thread): read-backs in flight dropped, identification open
// again until a known object is dispatched (DCS may create new effect objects).
void NoteMissionEvent() {
  g_resetReq = true;
  g_reopen = true;
}
void ReleaseObjects() {
  for (int i = 0; i < g_nObj.load(); ++i)
    if (ID3D11ComputeShader* s = g_obj[i].exchange(nullptr)) s->Release();
  g_nObj = 0;
  if (ID3D11ComputeShader* s = g_argsCs.exchange(nullptr)) s->Release();
  if (ID3D11UnorderedAccessView* u = g_argsUav.exchange(nullptr)) u->Release();
  RelP(g_args);
  g_argsDev = nullptr;
  for (int i = 0; i < g_nCb; ++i) RelP(g_cb[i].b);
  g_nCb = 0;
  g_cbNext = 0;
  for (TSlot& s : g_ring) {
    RelP(s.disjoint);
    for (ID3D11Query*& q : s.ts) RelP(q);
    s = TSlot{};
  }
  for (SSlot& s : g_ss) {
    RelP(s.st);
    s = SSlot{};
  }
  ReleaseVerify();
  if (FpJob* j = g_fpJob.exchange(nullptr)) {
    j->ReleaseGpu();
    if (j->cand.cs) j->cand.cs->Release();
    g_fpDone.push_back(j);
  }
  for (FpJob* j : g_fpDone) delete j;
  g_fpDone.clear();
  {
    std::lock_guard<std::mutex> lock(g_candMu);
    for (Cand& c : g_cands) c.cs->Release();
    g_cands.clear();
  }
  for (auto& a : g_tried) a = nullptr;
  g_rt = Rt{};
}
// Before shader_fast.h's Shutdown (main/exports.inc): callbacks and setter hooks out, objects released.
void Shutdown() {
  g_wanted = false;
  g_on = false;
  g_identOpen = false;
  g_fpLive = false;
  sfast::g_extLive = false;
  sfast::ExtDispFn me = &ExtDispatch;
  sfast::g_extDispatch.compare_exchange_strong(me, nullptr);
  sfast::ExtSetFn ms = &ExtOnSet;
  sfast::g_extOnSet.compare_exchange_strong(ms, nullptr);
  ptiming::BoundaryFn mb = &OnBoundary;
  ptiming::g_asubBoundary.compare_exchange_strong(mb, nullptr);
  WithdrawSetters();
  WithdrawTp();
  WithdrawUpload();
  Sleep(50);  // a dispatch / pass boundary already inside our code finishes
  ReleaseObjects();
  g_setVt = nullptr;
  g_w = WorkerState{};
}

}  // namespace asubg
