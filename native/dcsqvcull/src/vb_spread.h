// Billboard vertex-buffer spread ("Faster distant trees" on the Engine page; geometry-2026-12-02 K1P). [D3D]
// BillboardVbSpread: 0 = nothing installed, nothing changed (the module default); DCS Control writes 256 with the
// option on and 0 with it off. Live (re-read every second), under the kill switch and the engine's fault latch.
//
// Finding (artifacts\geometry-2026-12-02\bench\K1P.md, measured on the 5090 with DCS's own speedtree5.1 G-buffer VS /
// PS): DCS's SpeedTree billboard draws (DrawIndexedInstancedIndirect in the G-buffer pass; IB R32_UINT of 72 bytes =
// 18 indices; VB slot 0 of 720 bytes = 10 vertices x stride 72; ~1 M instances per frame over the 4 views) are fast or
// slow depending only on the VB's GPU address: all 3.5 M vertex fetches of a view read the same 720 bytes, and when
// those lie inside one 1 KB block (address bit 9 clear over the whole VB) every fetch goes to one L2 slice / memory
// partition (0.84 ms periphery) instead of two (0.47 ms). The same bytes bound with a stride of 256 (each 72-byte
// vertex at k x 256) cover three 1 KB blocks at any address: 0.44 ms, equal to the degenerate-index floor.
// Live A/B (2026-12-03, same session, OFF/ON/OFF/ON): F-4E ramp F1 -0.83 ms of G-buffer GPU time per frame, F2
// -0.35 ms; every copy verified equal; images the same (artifacts\geometry-2026-12-02\vbspread\results.txt).
//
// What this does, per draw, only inside the passes [D3D] BillboardVbSpreadPasses selects (bit 0 G-buffer passes =
// GBufferPass, bit 1 cascade passes = CascadeShadowPassN; default 1, the cascades unmeasured): at a
// DrawIndexedInstancedIndirect on DCS's immediate context whose IA state is exactly the billboard's (Identify below:
// IB R32_UINT, offset 0, ByteWidth 72; VB slot 0 stride 72, offset 0, ByteWidth 720; triangle list), slot 0 is rebound
// to our copy of that VB laid out with the configured stride (vertex k's 72 bytes at k x stride), and DCS's own binding
// (buffer, stride, offset) is put back right after DCS's draw. Index buffer, input layout, arguments, shaders: DCS's,
// untouched.
//
// Exactness by construction: the input assembler reads vertex i at i x stride + element offset; DCS's input layout
// for these meshes reads 8 elements packed in [0, 72) (TEXCOORD0-7: 12+12+4+8+16+4+12+4 bytes; bench.cpp's layout,
// from the VS signature of the meta2 blobs), so every element reads the same bytes as with DCS's VB. Out-of-range
// indices (none: the IB is 0..9) read 0 in both (D3D11 out-of-bounds vertex reads return 0: the copy is exactly
// 10 x stride bytes, so vertex 10 is out of range in both). A one-time read-back per source VB compares the copy
// with DCS's bytes at every stride slot (logged OK / FAIL; a FAIL takes that VB back to DCS's binding for good).
//
// Copies: one DEFAULT vertex buffer of (ByteWidth / 72) x stride bytes per source VB, filled by one
// CopySubresourceRegion of 72 bytes per vertex (GPU-ordered before the draw that binds it). DCS's buffer is AddRef'd
// for as long as it is cached (no address reuse can alias it), the cache is keyed by its pointer and stride and dropped
// at a mission event and Shutdown. An IMMUTABLE source is copied once; any other usage again at its first draw of
// every frame. Anything that fails (a buffer not created, a verify FAIL, the cache full) leaves that draw on DCS's own
// binding: stock, counted, logged once. A fault in the hook or the boundary callback latches the spread off for the
// session (g_disabled; DCS's binding is still put back).
//
// Measurement ([D3D] BillboardVbSpreadTiming, default 0; measure only, dev ini): bit 0 GPU time of the selected
// passes (timestamps at their begin / end on DCS's context, one disjoint query per frame, read back without waiting),
// bit 1 GPU time of each matched billboard draw (timestamps right around DCS's draw). With timing bits set the draw
// hook is armed in those passes also at BillboardVbSpread=0, so OFF and ON blocks differ only in the VB binding, and
// the IA state of the first indirect draws is logged. One summary line every [D3D] BillboardVbSpreadLogSec seconds
// (default 60) and at every change of the keys (the window then starts again: a line never mixes two settings). GPU
// frames recorded under an earlier setting are dropped. [D3D] BillboardVbSpreadBlock: the A/B runner's block tag.
//
// Hook: early_shaders.h's per-pass draw arm (its boundary callback runs first at a pass begin and last at its end, so
// this arm encloses every other feature's per-pass arm), only the DrawIndexedInstancedIndirect entry, re-armed after
// every draw and by four state setters DCS calls before each instancer draw (d3d11's "after flush" table toggles);
// never over another hook of this payload (refused, counted).
//
// Included once from main.cpp (main/features.inc) before early_shaders.h (uses ptiming, plod, Log).
#pragma once

namespace vbsp {

// ===========================================================================
// Pure parts (unit-tested)
// ===========================================================================
constexpr UINT kVertexBytes = 72;                          // the billboard vertex (8 elements, TEXCOORD0-7)
constexpr UINT kVertexCount = 10;                          // cap_draws.csv c_f1: vb_bytes 720
constexpr UINT kSrcBytes = kVertexBytes * kVertexCount;    // 720
constexpr UINT kIndexBytes = 72;                           // 18 R32 indices: 0,1,2 0,2,3 3,2,4 3,4,5 6,7,8 8,9,6
constexpr int kMaxStride = 4096;
constexpr int kAppStride = 256;                            // what DCS Control writes with the option on (K1P)

// The IA state bound at a DrawIndexedInstancedIndirect (read from the context, or made up by the tests).
struct DrawIa {
  bool ib = false;
  DXGI_FORMAT ibFmt = DXGI_FORMAT_UNKNOWN;
  UINT ibOff = 0, ibBytes = 0;
  bool vb = false;
  UINT vbStride = 0, vbOff = 0, vbBytes = 0;
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
};
enum Match : int { kMatch, kNoIb, kIbFormat, kIbSize, kIbOffset, kNoVb, kVbStride, kVbSize, kVbOffset, kTopology };
inline const char* MatchName(Match m) {
  static const char* const n[] = {"match",      "no index buffer", "index format", "index buffer size", "index offset",
                                  "no vertex buffer", "vertex stride", "vertex buffer size", "vertex offset", "topology"};
  return n[m];
}
// The billboard draw, exactly (c_f1 capture: 68 of 964 G-buffer DrawIndexedInstancedIndirect calls, 17 per view,
// 15 distinct VBs; every other draw differs in at least one of these). Pure function of the IA state.
inline Match Identify(const DrawIa& d) {
  if (!d.ib) return kNoIb;
  if (d.ibFmt != DXGI_FORMAT_R32_UINT) return kIbFormat;
  if (d.ibBytes != kIndexBytes) return kIbSize;
  if (d.ibOff != 0) return kIbOffset;
  if (!d.vb) return kNoVb;
  if (d.vbStride != kVertexBytes) return kVbStride;
  if (d.vbBytes != kSrcBytes) return kVbSize;
  if (d.vbOff != 0) return kVbOffset;
  if (d.topo != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST) return kTopology;
  return kMatch;
}
// A billboard-sized IB and VB with another vertex stride (c_f1: 24 draws with 60-byte vertices, classes 205-209):
// not ours to touch (their layout is not proven), only counted.
inline bool NearMiss(const DrawIa& d) {
  return d.ib && d.vb && d.ibFmt == DXGI_FORMAT_R32_UINT && d.ibBytes == kIndexBytes && d.vbBytes == kSrcBytes &&
         d.vbStride != kVertexBytes;
}
// [D3D] BillboardVbSpread: 0 = off; a multiple of 4 from 72 (a same-layout copy at a new address: a control) to 4096;
// anything else is refused (-1: logged, taken as 0).
inline int StrideFromKey(int key) {
  if (key == 0) return 0;
  if (key < static_cast<int>(kVertexBytes) || key > kMaxStride || key % 4 != 0) return -1;
  return key;
}
inline UINT CopyBytes(UINT srcBytes, UINT stride) { return srcBytes / kVertexBytes * stride; }
// One 72-byte box per vertex: source [k x 72, k x 72 + 72) to destination k x stride.
struct Box {
  UINT src0, src1, dst;
};
inline std::vector<Box> CopyPlan(UINT srcBytes, UINT stride) {
  std::vector<Box> v;
  if (stride < kVertexBytes || srcBytes % kVertexBytes) return v;
  for (UINT k = 0; k < srcBytes / kVertexBytes; ++k) v.push_back({k * kVertexBytes, (k + 1) * kVertexBytes, k * stride});
  return v;
}
// The copy's content on the CPU (the tests' reference): the gaps between vertices are zero.
inline std::vector<uint8_t> SpreadOnCpu(const uint8_t* src, UINT srcBytes, UINT stride) {
  std::vector<uint8_t> out(CopyBytes(srcBytes, stride), 0);
  for (const Box& b : CopyPlan(srcBytes, stride)) memcpy(out.data() + b.dst, src + b.src0, kVertexBytes);
  return out;
}
// The read-back check: every vertex of the copy (72 bytes at k x stride) equals DCS's (72 bytes at k x 72). Returns
// true when all equal; firstBad: the first differing source byte (or ~0u when the sizes do not fit).
inline bool LayoutEqual(const uint8_t* src, UINT srcBytes, const uint8_t* dst, UINT dstBytes, UINT stride,
                        UINT* firstBad) {
  if (firstBad) *firstBad = ~0u;
  if (stride < kVertexBytes || srcBytes % kVertexBytes || dstBytes < CopyBytes(srcBytes, stride)) return false;
  for (const Box& b : CopyPlan(srcBytes, stride))
    for (UINT i = 0; i < kVertexBytes; ++i)
      if (src[b.src0 + i] != dst[b.dst + i]) {
        if (firstBad) *firstBad = b.src0 + i;
        return false;
      }
  return true;
}
// The 1 KB blocks a buffer of n bytes at GPU address a touches (K1P: one block = the slow case). Documentation and
// tests only (the module never sees GPU addresses): with stride 256 the 10 vertices span 9 x 256 + 72 = 2376 bytes,
// three blocks at any address.
inline int Blocks1K(uint64_t a, uint64_t n) { return n ? static_cast<int>(((a + n - 1) >> 10) - (a >> 10) + 1) : 0; }
inline uint64_t SpanBytes(UINT vertices, UINT stride) { return vertices ? uint64_t(vertices - 1) * stride + kVertexBytes : 0; }

// Timestamp pairs of one frame, by kind.
enum PairKind : uint8_t { kPairGBuffer = 0, kPairCascade = 1, kPairDraw = 2, kPairKinds = 3 };
struct FrameGpu {
  double ms[kPairKinds] = {};
  uint32_t n[kPairKinds] = {};
};
// Sums the pairs of one frame (ticks at freq Hz). A pair whose end is before its begin is skipped (counted bad).
inline FrameGpu SumPairs(const uint64_t* ts, const uint16_t (*pairs)[2], const uint8_t* kinds, int nPairs, uint64_t freq,
                         int* bad) {
  FrameGpu f;
  if (bad) *bad = 0;
  if (!freq) return f;
  for (int i = 0; i < nPairs; ++i) {
    const uint64_t a = ts[pairs[i][0]], b = ts[pairs[i][1]];
    if (b < a || kinds[i] >= kPairKinds) {
      if (bad) ++*bad;
      continue;
    }
    f.ms[kinds[i]] += double(b - a) * 1000.0 / double(freq);
    f.n[kinds[i]]++;
  }
  return f;
}

// The summary line (worker; pure so the tests and the A/B parser agree on its words).
struct Window {
  double sec = 0;
  int block = 0;  // [D3D] BillboardVbSpreadBlock: the A/B runner's tag of the block (a change starts a new window)
  int stride = 0;
  uint32_t passes = 0;
  int timing = 0;
  bool partial = false;
  uint64_t frames = 0, passesArmed = 0, passesRefused = 0, drawsSeen = 0, drawsSpread = 0, drawsStock = 0, nearMiss = 0;
  uint64_t sources = 0, sourcesMutable = 0, copies = 0, recopies = 0, failures = 0, capped = 0;
  uint64_t verifyOk = 0, verifyFail = 0, verifyPending = 0;
  uint64_t gpuFrames = 0, gpuDropped = 0, gpuDisjoint = 0;
  double gbMs = 0, cascMs = 0, drawMs = 0;  // sums over gpuFrames
  uint64_t gbN = 0, cascN = 0, drawN = 0;
  uint64_t armLost = 0;
  uint64_t indirect = 0;  // DrawIndexedInstancedIndirect calls seen by the arm in the selected passes (all, matched or not)
  uint64_t rpFull = 0, rpPartial = 0, rpRearms = 0, rpHeld = 0;  // re-arm points: passes with all 4 / fewer, entry put back, held by another hook
};
inline std::string SummaryLine(const Window& w) {
  auto per = [](double v, uint64_t n) { return n ? v / double(n) : 0.0; };
  char b[1400];
  snprintf(b, sizeof(b),
           "vb spread: %.1f s%s block=%d stride=%d passes=0x%x timing=%d | frames=%llu | draws seen=%llu (%.1f/f) spread=%llu "
           "stock=%llu near-miss=%llu | source VBs=%llu (non-immutable %llu) copies=%llu recopies=%llu failures=%llu "
           "capped=%llu | verify ok=%llu fail=%llu pending=%llu | gpu frames=%llu dropped=%llu disjoint=%llu "
           "gbuffer_ms=%.4f (%.2f passes/f) billboard_ms=%.4f (%.1f draws/f) cascade_ms=%.4f (%.2f passes/f) | "
           "passes armed=%llu refused=%llu, arms lost=%llu | indirect=%llu (%.1f/f) rearm points full=%llu partial=%llu rearms=%llu held=%llu",
           w.sec, w.partial ? " (partial: setting changed)" : "", w.block, w.stride, w.passes, w.timing,
           static_cast<unsigned long long>(w.frames), static_cast<unsigned long long>(w.drawsSeen),
           per(double(w.drawsSeen), w.frames), static_cast<unsigned long long>(w.drawsSpread),
           static_cast<unsigned long long>(w.drawsStock), static_cast<unsigned long long>(w.nearMiss),
           static_cast<unsigned long long>(w.sources), static_cast<unsigned long long>(w.sourcesMutable),
           static_cast<unsigned long long>(w.copies), static_cast<unsigned long long>(w.recopies),
           static_cast<unsigned long long>(w.failures), static_cast<unsigned long long>(w.capped),
           static_cast<unsigned long long>(w.verifyOk), static_cast<unsigned long long>(w.verifyFail),
           static_cast<unsigned long long>(w.verifyPending), static_cast<unsigned long long>(w.gpuFrames),
           static_cast<unsigned long long>(w.gpuDropped), static_cast<unsigned long long>(w.gpuDisjoint),
           per(w.gbMs, w.gpuFrames), per(double(w.gbN), w.gpuFrames), per(w.drawMs, w.gpuFrames),
           per(double(w.drawN), w.gpuFrames), per(w.cascMs, w.gpuFrames), per(double(w.cascN), w.gpuFrames),
           static_cast<unsigned long long>(w.passesArmed), static_cast<unsigned long long>(w.passesRefused),
           static_cast<unsigned long long>(w.armLost), static_cast<unsigned long long>(w.indirect),
           per(double(w.indirect), w.frames), static_cast<unsigned long long>(w.rpFull),
           static_cast<unsigned long long>(w.rpPartial), static_cast<unsigned long long>(w.rpRearms),
           static_cast<unsigned long long>(w.rpHeld));
  return b;
}

// ===========================================================================
// D3D part
// ===========================================================================
using Ctx = ID3D11DeviceContext;

// --- configuration (worker writes, render thread reads) ---
std::atomic<int> g_stride{0};         // applied stride (0 = no spread)
std::atomic<uint32_t> g_passes{1};    // bit 0 G-buffer passes, bit 1 cascade passes
std::atomic<int> g_timing{0};         // bit 0 pass timing, bit 1 billboard draw timing
std::atomic<uint32_t> g_window{1};    // GPU frames of another window are dropped
std::atomic<bool> g_resetReq{false};  // the cache is dropped by the render thread at its next top-level pass
std::atomic<bool> g_disabled{false};  // latched off (a fault in the module's hooks): DCS's binding from now on
inline bool Wanted() {
  return !g_disabled.load(std::memory_order_relaxed) &&
         (g_stride.load(std::memory_order_relaxed) > 0 || g_timing.load(std::memory_order_relaxed) != 0);
}

// --- counters (render thread adds, worker takes per window) ---
std::atomic<uint64_t> c_frames{0}, c_passesArmed{0}, c_passesRefused{0}, c_drawsSeen{0}, c_drawsSpread{0},
    c_drawsStock{0}, c_nearMiss{0}, c_copies{0}, c_recopies{0}, c_failures{0}, c_capped{0}, c_gpuFrames{0},
    c_gpuDropped{0}, c_gpuDisjoint{0}, c_gbN{0}, c_cascN{0}, c_drawN{0}, c_indirect{0}, c_rpFull{0}, c_rpPartial{0};
// early_shaders.h re-arm point totals (its Tick copies them here; windows take deltas)
std::atomic<uint64_t> g_rpRearmsTotal{0}, g_rpHeldTotal{0};
// The re-arm points a spread pass got (early_shaders.h ArmRearmPoints: 0..4).
inline void NoteRearmPoints(int n) { (n >= 4 ? c_rpFull : c_rpPartial).fetch_add(1, std::memory_order_relaxed); }
std::atomic<uint64_t> c_gbNs{0}, c_cascNs{0}, c_drawNs{0};  // GPU time in ns
std::atomic<uint64_t> g_sources{0}, g_sourcesMutable{0}, g_verifyOk{0}, g_verifyFail{0}, g_verifyPending{0};  // totals

// --- notes from the render thread, logged by the worker ---
std::mutex g_noteMu;
std::vector<std::string> g_notes;
int g_notesQueued = 0;  // render thread (under g_noteMu)
constexpr int kMaxNotes = 128;  // per worker drain (about a second)
void Note(const char* fmt, ...) {
  char b[512];
  va_list a;
  va_start(a, fmt);
  vsnprintf(b, sizeof(b), fmt, a);
  va_end(a);
  std::lock_guard<std::mutex> lock(g_noteMu);
  if (g_notesQueued >= kMaxNotes) return;
  ++g_notesQueued;
  g_notes.emplace_back(b);
}

// --- the copy cache (render thread; ReleaseAll on the worker after the hooks are out) ---
struct Entry {
  ID3D11Buffer* src = nullptr;   // DCS's VB (AddRef)
  ID3D11Buffer* ours = nullptr;  // the spread copy
  UINT stride = 0, srcBytes = 0;
  D3D11_USAGE usage = D3D11_USAGE_DEFAULT;
  uint64_t lastCopyFrame = ~0ull;
  int verify = 0;  // 0 not issued, 1 issued (staging copies in flight), 2 OK, 3 FAIL, 4 not checked (staging failed)
  ID3D11Buffer* stSrc = nullptr;
  ID3D11Buffer* stDst = nullptr;
  ID3D11Buffer* stIb = nullptr;
  UINT ibBytes = 0;
  int verifyTries = 0;
  bool off = false;  // verify FAIL / copy failure: DCS's own binding
};
constexpr size_t kMaxEntries = 256;
std::vector<Entry> g_cache;
bool g_failLogged = false, g_capLogged = false;
int g_madeLogged = 0;    // "source VB" lines (the first 24 of the session)
int g_verifyLogged = 0;  // "verify ... OK" lines (the first 24 of the session; a FAIL is always logged)

void Rel(ID3D11Buffer*& b) {
  if (b) b->Release(), b = nullptr;
}
void ReleaseEntry(Entry& e) {
  Rel(e.ours), Rel(e.stSrc), Rel(e.stDst), Rel(e.stIb), Rel(e.src);
}
int g_iaLogged = 0;  // LogIa below: lines written since the last cache reset
void ReleaseCache() {
  g_iaLogged = 0;
  for (Entry& e : g_cache) ReleaseEntry(e);
  g_cache.clear();
  g_sources = 0, g_sourcesMutable = 0, g_verifyPending = 0;
}

// --- GPU timing ring (render thread) ---
constexpr int kRing = 8;
constexpr int kMaxTs = 512;
struct Slot {
  ID3D11Query* disjoint = nullptr;
  ID3D11Query* ts[kMaxTs] = {};
  uint16_t pairs[kMaxTs / 2][2] = {};
  uint8_t kinds[kMaxTs / 2] = {};
  int nTs = 0, nPairs = 0;
  uint32_t window = 0;
  bool open = false, pending = false, overflow = false;
};
Slot g_ring[kRing];

// --- render-thread state ---
struct Rt {
  uint64_t frame = ~0ull;  // ptiming frame id of the current frame
  int cur = -1;            // ring slot of the current frame (-1: none open)
  bool inPass = false;     // the current top-level pass is selected and its draw entry armed
  bool passOpen = false;   // a top-level pass is selected (timing or spread)
  int passKind = -1;       // kPairGBuffer / kPairCascade
  int passTs = -1;         // its begin timestamp
  int stride = 0;          // latched at the pass begin
  char label[72] = {};     // the selected pass's label (the IA log)
  int passIndirect = 0;    // indirect draws seen in this pass
  int timing = 0;
  // a matched draw in flight (Pre -> Post)
  bool pending = false;
  bool restore = false;
  ID3D11Buffer* dcsVb = nullptr;  // AddRef (IAGetVertexBuffers)
  UINT dcsStride = 0, dcsOff = 0;
  int drawTs = -1;
};
Rt g_rt;

// A timestamp in the current frame's slot; -1 when no slot is open or the slot is full.
int Stamp(Ctx* c, ID3D11Device* d) {
  if (g_rt.cur < 0 || !d) return -1;
  Slot& s = g_ring[g_rt.cur];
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
  Slot& s = g_ring[g_rt.cur];
  if (s.nPairs >= kMaxTs / 2) return;
  s.pairs[s.nPairs][0] = static_cast<uint16_t>(a);
  s.pairs[s.nPairs][1] = static_cast<uint16_t>(b);
  s.kinds[s.nPairs] = static_cast<uint8_t>(kind);
  ++s.nPairs;
}
// Reads back one pending slot without waiting; true when it is done with (read or dropped).
bool PollSlot(Ctx* c, Slot& s) {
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
  if (dj.Disjoint || s.overflow) {
    c_gpuDisjoint.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  int bad = 0;
  const FrameGpu f = SumPairs(ts, s.pairs, s.kinds, s.nPairs, dj.Frequency, &bad);
  c_gpuFrames.fetch_add(1, std::memory_order_relaxed);
  c_gbNs.fetch_add(static_cast<uint64_t>(f.ms[kPairGBuffer] * 1e6), std::memory_order_relaxed);
  c_cascNs.fetch_add(static_cast<uint64_t>(f.ms[kPairCascade] * 1e6), std::memory_order_relaxed);
  c_drawNs.fetch_add(static_cast<uint64_t>(f.ms[kPairDraw] * 1e6), std::memory_order_relaxed);
  c_gbN.fetch_add(f.n[kPairGBuffer], std::memory_order_relaxed);
  c_cascN.fetch_add(f.n[kPairCascade], std::memory_order_relaxed);
  c_drawN.fetch_add(f.n[kPairDraw], std::memory_order_relaxed);
  return true;
}

// The one-time check of a copy (render thread, between passes): DCS's bytes vs ours at every stride slot.
void PollVerify(Ctx* c) {
  for (Entry& e : g_cache) {
    if (e.verify != 1) continue;
    D3D11_MAPPED_SUBRESOURCE ms{}, md{}, mi{};
    HRESULT h = c->Map(e.stSrc, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &ms);
    if (h == DXGI_ERROR_WAS_STILL_DRAWING) {
      if (++e.verifyTries < 600) continue;
    }
    if (FAILED(h)) {
      e.verify = 4;
      g_verifyPending.fetch_sub(1, std::memory_order_relaxed);
      Note("vb spread verify: VB %p not read back (hr 0x%08lx): copy kept, not checked", static_cast<void*>(e.src), h);
      continue;
    }
    h = c->Map(e.stDst, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &md);
    if (FAILED(h)) {
      c->Unmap(e.stSrc, 0);
      if (h == DXGI_ERROR_WAS_STILL_DRAWING && ++e.verifyTries < 600) continue;
      e.verify = 4;
      g_verifyPending.fetch_sub(1, std::memory_order_relaxed);
      continue;
    }
    UINT bad = ~0u;
    const bool ok = LayoutEqual(static_cast<const uint8_t*>(ms.pData), e.srcBytes, static_cast<const uint8_t*>(md.pData),
                                CopyBytes(e.srcBytes, e.stride), e.stride, &bad);
    c->Unmap(e.stDst, 0);
    c->Unmap(e.stSrc, 0);
    uint32_t maxIdx = 0;
    bool ibRead = false;
    if (e.stIb && SUCCEEDED(c->Map(e.stIb, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mi))) {
      const uint32_t* ix = static_cast<const uint32_t*>(mi.pData);
      for (UINT i = 0; i < e.ibBytes / 4; ++i) maxIdx = (std::max)(maxIdx, ix[i]);
      c->Unmap(e.stIb, 0);
      ibRead = true;
    }
    e.verify = ok ? 2 : 3;
    g_verifyPending.fetch_sub(1, std::memory_order_relaxed);
    (ok ? g_verifyOk : g_verifyFail).fetch_add(1, std::memory_order_relaxed);
    if (!ok) e.off = true;  // DCS's own binding for this VB from now on
    char ib[64] = "index buffer not read";
    if (ibRead) snprintf(ib, sizeof(ib), "index buffer max index %u of %u vertices", maxIdx, e.srcBytes / kVertexBytes);
    if (ok) {
      if (g_verifyLogged < 24) {
        ++g_verifyLogged;
        Note("vb spread verify: VB %p OK (%u vertices x %u bytes equal at stride %u; %s)", static_cast<void*>(e.src),
             e.srcBytes / kVertexBytes, kVertexBytes, e.stride, ib);
      }
    } else {
      Note("vb spread verify: VB %p FAIL (first differing source byte %u; %s): DCS's own binding for it from now on",
           static_cast<void*>(e.src), bad, ib);
    }
    Rel(e.stSrc), Rel(e.stDst), Rel(e.stIb);
  }
}

// Every top-level pass begin while nothing of ours is armed (early_shaders.h OnBoundaryBody): cache reset, frame
// bookkeeping, the timing ring's read-back, the copies' check.
void FrameStep(Ctx* c, ID3D11Device* d, uint64_t frame) {
  if (g_resetReq.load(std::memory_order_relaxed) && g_resetReq.exchange(false, std::memory_order_acq_rel)) ReleaseCache();
  const int timing = g_timing.load(std::memory_order_relaxed);
  if (frame != g_rt.frame) {
    g_rt.frame = frame;
    c_frames.fetch_add(1, std::memory_order_relaxed);
    if (g_rt.cur >= 0 && g_ring[g_rt.cur].open) {
      Slot& s = g_ring[g_rt.cur];
      c->End(s.disjoint);
      s.open = false;
      s.pending = true;
    }
    g_rt.cur = -1;
    if (timing && d) {
      static int next = 0;
      Slot& s = g_ring[next];
      if (s.pending) {
        if (!PollSlot(c, s)) c_gpuDropped.fetch_add(1, std::memory_order_relaxed);
        s.pending = false;
      }
      if (!s.disjoint) {
        D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        if (FAILED(d->CreateQuery(&qd, &s.disjoint))) s.disjoint = nullptr;
      }
      if (s.disjoint) {
        c->Begin(s.disjoint);
        s.open = true;
        s.nTs = s.nPairs = 0;
        s.overflow = false;
        s.window = g_window.load(std::memory_order_relaxed);
        g_rt.cur = next;
        next = (next + 1) % kRing;
      }
    }
  }
  for (int i = 0; i < kRing; ++i)
    if (g_ring[i].pending && PollSlot(c, g_ring[i])) g_ring[i].pending = false;
  if (g_verifyPending.load(std::memory_order_relaxed)) PollVerify(c);
}

// A top-level pass begins (after FrameStep): whether it is selected, and its begin timestamp. Returns true when the
// pass wants the DrawIndexedInstancedIndirect arm (a spread or any timing bit).
bool PassBegin(void* pass, const char* label, Ctx* c, ID3D11Device* d) {
  g_rt.inPass = false;
  g_rt.passOpen = false;
  g_rt.passTs = -1;
  if (g_disabled.load(std::memory_order_relaxed)) return false;
  const int stride = g_stride.load(std::memory_order_relaxed);
  const int timing = g_timing.load(std::memory_order_relaxed);
  if (stride <= 0 && !timing) return false;
  const uint32_t passes = g_passes.load(std::memory_order_relaxed);
  const int k = plod::KindRaw(pass);
  int kind = -1;
  if (k == plod::kGBuffer && (passes & 1u)) kind = kPairGBuffer;
  else if (k == plod::kCascade && (passes & 2u)) kind = kPairCascade;
  if (kind < 0) return false;
  g_rt.passOpen = true;
  g_rt.passKind = kind;
  strncpy_s(g_rt.label, label ? label : "?", _TRUNCATE);
  g_rt.passIndirect = 0;
  g_rt.stride = stride;
  g_rt.timing = timing;
  if (timing & 1) g_rt.passTs = Stamp(c, d);
  // With any timing bit the arm is taken at stride 0 too: OFF and ON blocks then differ only in the VB binding.
  return true;
}
void PassArmed(bool wanted, bool armed) {
  if (!wanted) return;
  g_rt.inPass = armed;
  (armed ? c_passesArmed : c_passesRefused).fetch_add(1, std::memory_order_relaxed);
}
// The top-level pass ends (depth 0): its end timestamp.
void PassEnd(Ctx* c, ID3D11Device* d) {
  if (!g_rt.passOpen) return;
  if (g_rt.passTs >= 0) AddPair(g_rt.passTs, Stamp(c, d), g_rt.passKind);
  g_rt.passOpen = false;
  g_rt.inPass = false;
  g_rt.passTs = -1;
}

// Our copy of src at the stride (made, or recopied once per frame for a non-immutable source); null: stock.
Entry* GetCopy(Ctx* c, ID3D11Device* d, ID3D11Buffer* src, UINT stride, ID3D11Buffer* ib) {
  Entry* e = nullptr;
  for (Entry& x : g_cache)
    if (x.src == src && x.stride == stride) {
      e = &x;
      break;
    }
  if (e && e->off) return nullptr;
  if (!e) {
    if (g_cache.size() >= kMaxEntries) {
      c_capped.fetch_add(1, std::memory_order_relaxed);
      if (!g_capLogged) g_capLogged = true, Note("vb spread: copy cache full (%zu source VBs): further VBs stay stock", g_cache.size());
      return nullptr;
    }
    D3D11_BUFFER_DESC sd{};
    src->GetDesc(&sd);
    Entry n;
    n.stride = stride;
    n.srcBytes = sd.ByteWidth;
    n.usage = sd.Usage;
    const UINT bytes = CopyBytes(sd.ByteWidth, stride);
    std::vector<uint8_t> zero(bytes, 0);
    D3D11_BUFFER_DESC od{bytes, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA init{zero.data(), 0, 0};
    const HRESULT hr = d->CreateBuffer(&od, &init, &n.ours);
    if (FAILED(hr) || !n.ours) {
      c_failures.fetch_add(1, std::memory_order_relaxed);
      if (!g_failLogged) {
        g_failLogged = true;
        Note("vb spread: our copy of VB %p (%u bytes at stride %u) not created (hr 0x%08lx): that VB stays stock (logged once)",
             static_cast<void*>(src), bytes, stride, hr);
      }
      n.ours = nullptr;
      n.off = true;
      src->AddRef();
      n.src = src;
      g_cache.push_back(n);
      return nullptr;
    }
    src->AddRef();
    n.src = src;
    g_cache.push_back(n);
    e = &g_cache.back();
    g_sources.fetch_add(1, std::memory_order_relaxed);
    if (e->usage != D3D11_USAGE_IMMUTABLE) g_sourcesMutable.fetch_add(1, std::memory_order_relaxed);
    if (g_madeLogged < 24) {
      ++g_madeLogged;
      Note("vb spread: source VB %p: %u bytes, usage %d (%s), bind 0x%x, cpu 0x%x -> copy of %u bytes at stride %u",
           static_cast<void*>(src), sd.ByteWidth, static_cast<int>(sd.Usage),
           sd.Usage == D3D11_USAGE_IMMUTABLE ? "IMMUTABLE: copied once" : "not immutable: copied again every frame",
           sd.BindFlags, sd.CPUAccessFlags, bytes, stride);
    }
    // the one-time check's staging copies (taken right after the copy below, on the GPU timeline)
    D3D11_BUFFER_DESC st{sd.ByteWidth, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    const bool a = SUCCEEDED(d->CreateBuffer(&st, nullptr, &e->stSrc));
    st.ByteWidth = bytes;
    const bool b = SUCCEEDED(d->CreateBuffer(&st, nullptr, &e->stDst));
    if (ib) {
      D3D11_BUFFER_DESC id{};
      ib->GetDesc(&id);
      st.ByteWidth = id.ByteWidth;
      if (SUCCEEDED(d->CreateBuffer(&st, nullptr, &e->stIb))) e->ibBytes = id.ByteWidth;
    }
    e->verify = a && b ? -1 : 4;  // -1: issue after the copy
    if (!(a && b)) Rel(e->stSrc), Rel(e->stDst), Rel(e->stIb);
  }
  const bool immutable = e->usage == D3D11_USAGE_IMMUTABLE;
  if (e->lastCopyFrame == ~0ull || (!immutable && e->lastCopyFrame != g_rt.frame)) {
    for (const Box& bx : CopyPlan(e->srcBytes, e->stride)) {
      const D3D11_BOX box{bx.src0, 0, 0, bx.src1, 1, 1};
      c->CopySubresourceRegion(e->ours, 0, bx.dst, 0, 0, e->src, 0, &box);
    }
    (e->lastCopyFrame == ~0ull ? c_copies : c_recopies).fetch_add(1, std::memory_order_relaxed);
    e->lastCopyFrame = g_rt.frame;
    if (e->verify == -1) {
      c->CopyResource(e->stSrc, e->src);
      c->CopyResource(e->stDst, e->ours);
      if (e->stIb && ib) c->CopyResource(e->stIb, ib);
      e->verify = 1;
      g_verifyPending.fetch_add(1, std::memory_order_relaxed);
    }
  }
  return e;
}

// Identification on live data (with a timing bit only: a measurement run): the IA state of the first kIaLog indirect
// draws in the selected passes (again after a cache reset: a mission event or Shutdown), to compare with the c_f1
// capture (cap_draws.csv: ib_fmt 42, ib_bytes 72, vb_stride 72, vb_bytes 720 for the billboards). Render thread ->
// notes -> the worker's log.
constexpr int kIaLog = 64;
void LogIa(const DrawIa& ia, Match m) {
  if (!g_rt.timing || g_iaLogged >= kIaLog) return;
  ++g_iaLogged;
  Note("vb spread ia #%d frame %llu pass %s draw %d: ib %s fmt %d off %u bytes %u | vb %s stride %u off %u bytes %u | "
       "topo %d -> %s%s",
       g_iaLogged, static_cast<unsigned long long>(g_rt.frame), g_rt.label, g_rt.passIndirect, ia.ib ? "yes" : "none",
       static_cast<int>(ia.ibFmt), ia.ibOff, ia.ibBytes, ia.vb ? "yes" : "none", ia.vbStride, ia.vbOff, ia.vbBytes,
       static_cast<int>(ia.topo), MatchName(m), NearMiss(ia) ? " (near miss)" : "");
}
// Before DCS's DrawIndexedInstancedIndirect inside a selected, armed pass (early_shaders.h Pre, render thread, under
// its SEH frame). True when Post has work (a binding to put back or a draw timestamp to close).
bool DrawPre(Ctx* c, ID3D11Device* d) {
  g_rt.pending = g_rt.restore = false;
  g_rt.drawTs = -1;
  if (!g_rt.inPass || g_disabled.load(std::memory_order_relaxed)) return false;
  DrawIa ia;
  ID3D11Buffer* ib = nullptr;
  c->IAGetIndexBuffer(&ib, &ia.ibFmt, &ia.ibOff);
  if (ib) {
    D3D11_BUFFER_DESC bd{};
    ib->GetDesc(&bd);
    ia.ib = true;
    ia.ibBytes = bd.ByteWidth;
  }
  ID3D11Buffer* vb = nullptr;
  c->IAGetVertexBuffers(0, 1, &vb, &ia.vbStride, &ia.vbOff);
  if (vb) {
    D3D11_BUFFER_DESC bd{};
    vb->GetDesc(&bd);
    ia.vb = true;
    ia.vbBytes = bd.ByteWidth;
  }
  c->IAGetPrimitiveTopology(&ia.topo);
  const Match m = Identify(ia);
  c_indirect.fetch_add(1, std::memory_order_relaxed);
  ++g_rt.passIndirect;
  LogIa(ia, m);
  if (m != kMatch) {
    if (NearMiss(ia)) c_nearMiss.fetch_add(1, std::memory_order_relaxed);
    if (ib) ib->Release();
    if (vb) vb->Release();
    return false;
  }
  c_drawsSeen.fetch_add(1, std::memory_order_relaxed);
  g_rt.dcsVb = vb;  // the reference IAGetVertexBuffers took: kept until Post
  g_rt.dcsStride = ia.vbStride;
  g_rt.dcsOff = ia.vbOff;
  g_rt.pending = true;
  if (g_rt.stride > 0) {
    Entry* e = GetCopy(c, d, vb, static_cast<UINT>(g_rt.stride), ib);
    if (e && e->ours) {
      ID3D11Buffer* ours = e->ours;
      const UINT s = e->stride, o = 0;
      c->IASetVertexBuffers(0, 1, &ours, &s, &o);
      g_rt.restore = true;
      c_drawsSpread.fetch_add(1, std::memory_order_relaxed);
    } else {
      c_drawsStock.fetch_add(1, std::memory_order_relaxed);
    }
  } else {
    c_drawsStock.fetch_add(1, std::memory_order_relaxed);
  }
  if (ib) ib->Release();
  if (g_rt.timing & 2) g_rt.drawTs = Stamp(c, d);  // last before DCS's draw
  return true;
}
// After DCS's draw (early_shaders.h Post): the draw's end timestamp, DCS's slot-0 binding put back.
void DrawPost(Ctx* c, ID3D11Device* d) {
  if (!g_rt.pending) return;
  g_rt.pending = false;
  if (g_rt.drawTs >= 0) AddPair(g_rt.drawTs, Stamp(c, d), kPairDraw);
  g_rt.drawTs = -1;
  if (g_rt.restore) {
    ID3D11Buffer* b = g_rt.dcsVb;
    const UINT s = g_rt.dcsStride, o = g_rt.dcsOff;
    c->IASetVertexBuffers(0, 1, &b, &s, &o);
    g_rt.restore = false;
  }
  if (g_rt.dcsVb) g_rt.dcsVb->Release();
  g_rt.dcsVb = nullptr;
}

// Shutdown (worker, after early_shaders.h took its hooks and callback out): every object released.
void ReleaseAll() {
  ReleaseCache();
  for (Slot& s : g_ring) {
    if (s.disjoint) s.disjoint->Release(), s.disjoint = nullptr;
    for (ID3D11Query*& q : s.ts)
      if (q) q->Release(), q = nullptr;
    s.open = s.pending = false;
    s.nTs = s.nPairs = 0;
  }
  if (g_rt.dcsVb) g_rt.dcsVb->Release();
  g_rt = Rt{};
}

// --- worker: configuration, notes, the summary line ---
constexpr int kLogSecDefault = 60;
struct WorkerState {
  int stride = 0;
  uint32_t passes = 1;
  int timing = 0;
  int block = 0;
  int logSec = kLogSecDefault;
  int lastKey = 0;
  bool configured = false;
  ULONGLONG windowStart = 0;
  uint64_t armLost0 = 0, rpRearms0 = 0, rpHeld0 = 0;
};
WorkerState g_w;

Window TakeWindow(double sec, bool partial, uint64_t armLost) {
  Window w;
  w.sec = sec;
  w.partial = partial;
  w.stride = g_w.stride;
  w.passes = g_w.passes;
  w.timing = g_w.timing;
  w.block = g_w.block;
  auto take = [](std::atomic<uint64_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
  w.frames = take(c_frames), w.passesArmed = take(c_passesArmed), w.passesRefused = take(c_passesRefused);
  w.drawsSeen = take(c_drawsSeen), w.drawsSpread = take(c_drawsSpread), w.drawsStock = take(c_drawsStock);
  w.nearMiss = take(c_nearMiss), w.copies = take(c_copies), w.recopies = take(c_recopies);
  w.failures = take(c_failures), w.capped = take(c_capped);
  w.gpuFrames = take(c_gpuFrames), w.gpuDropped = take(c_gpuDropped), w.gpuDisjoint = take(c_gpuDisjoint);
  w.gbMs = double(take(c_gbNs)) / 1e6, w.cascMs = double(take(c_cascNs)) / 1e6, w.drawMs = double(take(c_drawNs)) / 1e6;
  w.gbN = take(c_gbN), w.cascN = take(c_cascN), w.drawN = take(c_drawN);
  w.sources = g_sources.load(), w.sourcesMutable = g_sourcesMutable.load();
  w.verifyOk = g_verifyOk.load(), w.verifyFail = g_verifyFail.load(), w.verifyPending = g_verifyPending.load();
  w.armLost = armLost - g_w.armLost0;
  g_w.armLost0 = armLost;
  w.indirect = take(c_indirect), w.rpFull = take(c_rpFull), w.rpPartial = take(c_rpPartial);
  const uint64_t rr = g_rpRearmsTotal.load(), rh = g_rpHeldTotal.load();
  w.rpRearms = rr - g_w.rpRearms0, w.rpHeld = rh - g_w.rpHeld0;
  g_w.rpRearms0 = rr, g_w.rpHeld0 = rh;
  return w;
}

// early_shaders.h's arms-lost total (set by its Tick before WorkerLog; read by Configure for the partial window).
std::atomic<uint64_t> g_armLostTotal{0};
// Every second from the worker (worker.inc TickEngineParts). strideKey: [D3D] BillboardVbSpread as applied (0 under
// the kill switch); block: [D3D] BillboardVbSpreadBlock (a tag the A/B runner writes with each block). A change of
// the stride, passes, timing or block ends the current window first (its line, marked partial, under the old setting).
void Configure(int strideKey, uint32_t passes, int timing, int logSec, int block) {
  int stride = StrideFromKey(strideKey);
  if (stride < 0) {
    if (strideKey != g_w.lastKey)
      Log("vb spread: [D3D] BillboardVbSpread=%d refused (0, or a multiple of 4 from 72 to %d): taken as 0", strideKey,
          kMaxStride);
    stride = 0;
  }
  g_w.lastKey = strideKey;
  g_w.logSec = (std::max)(2, (std::min)(3600, logSec));
  passes &= 3u;
  timing &= 3;
  if (g_disabled.load()) stride = 0, timing = 0;
  const bool changed = !g_w.configured || stride != g_w.stride || passes != g_w.passes || timing != g_w.timing ||
                       block != g_w.block;
  if (!changed) return;
  const bool wasOn = g_w.configured && (g_w.stride > 0 || g_w.timing);
  const ULONGLONG now = GetTickCount64();
  if (wasOn && g_w.windowStart) {  // the old setting's last (partial) window
    const Window w = TakeWindow((now - g_w.windowStart) / 1000.0, true, g_armLostTotal.load());
    if (w.frames || w.drawsSeen) Log("%s", SummaryLine(w).c_str());
  }
  // (the cache is keyed by source and stride: copies at another stride stay until a mission event or Shutdown)
  const bool settingMoved = !g_w.configured || stride != g_w.stride || passes != g_w.passes || timing != g_w.timing;
  g_w.configured = true;
  g_w.stride = stride, g_w.passes = passes, g_w.timing = timing, g_w.block = block;
  g_window.fetch_add(1);  // GPU frames still in flight belong to the old setting: dropped
  g_passes = passes;
  g_timing = timing;
  g_stride = stride;
  TakeWindow(0, false, g_armLostTotal.load());  // what the render thread counted under the old setting
  g_w.windowStart = now;
  if (stride > 0 || timing || wasOn)
    Log("vb spread: block %d: [D3D] BillboardVbSpread=%d (%s), passes 0x%x (%s%s), timing %d (%s%s); a new window starts%s",
        block, stride, stride ? "billboard VB rebound to a spread copy" : "DCS's own binding", passes,
        (passes & 1u) ? "G-buffer" : "", (passes & 2u) ? " cascades" : "", timing, (timing & 1) ? "pass GPU ms" : "",
        (timing & 2) ? " billboard draw GPU ms" : "", settingMoved ? "" : " (same setting, new block)");
}
// The status line DCS Control's Engine page reads ("billboard spread status: ..."; EngineOptimizations.StatusParts),
// written when it changes. Pure (the tests' reference): stride as applied, the fault latch, read-back FAILs so far.
inline const char* StatusText(int stride, bool disabled, uint64_t verifyFail) {
  if (disabled) return "off (safety: a fault in its draw hook; DCS draws the trees as usual)";
  if (stride <= 0) return "disabled";
  if (verifyFail) return "partial (a copy differed from DCS's buffer and is not used; those trees draw as usual)";
  return "on";
}
PartStatus g_status{"billboard spread"};
// The render thread's notes and, every [D3D] BillboardVbSpreadLogSec seconds, the window's line (worker, inside
// early_shaders.h Tick).
void WorkerLog() {
  g_status.Set(StatusText(g_w.stride, g_disabled.load(), g_verifyFail.load()));
  {
    std::vector<std::string> notes;
    {
      std::lock_guard<std::mutex> lock(g_noteMu);
      notes.swap(g_notes);
      g_notesQueued = 0;
    }
    for (const std::string& n : notes) Log("%s", n.c_str());
  }
  static bool offLogged = false;
  if (g_disabled.load() && !offLogged) {
    offLogged = true;
    Log("vb spread: OFF for this session (a fault in the module's draw hook or boundary callback, or the engine's fault "
        "latch): DCS's own VB binding from now on");
  }
  const ULONGLONG now = GetTickCount64();
  const uint64_t lost = g_armLostTotal.load();
  if (!g_w.windowStart) {
    g_w.windowStart = now;
    g_w.armLost0 = lost;
    return;
  }
  if (!(g_w.stride > 0 || g_w.timing)) {
    g_w.windowStart = now;
    TakeWindow(0, false, lost);  // counters of an off window dropped
    return;
  }
  if (now - g_w.windowStart >= static_cast<ULONGLONG>(g_w.logSec) * 1000) {
    const Window w = TakeWindow((now - g_w.windowStart) / 1000.0, false, lost);
    g_w.windowStart = now;
    if (w.frames || w.drawsSeen) Log("%s", SummaryLine(w).c_str());
  }
}

}  // namespace vbsp
