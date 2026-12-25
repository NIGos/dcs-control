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
// GBufferPass, bit 1 cascade passes = CascadeShadowPassN, bit 2 the flat shadow pass = SimpleFlatShadowPass; default
// 5 = G-buffer and flat shadows, the cascades off until measured where it matters): at a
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
// the IA state of the first indirect draws is logged. Bit 5, with bit 1: a billboard draw's time also takes in what the trees' cull
// ([D3D] TreeCull, tree_cull.h) adds around it, its dispatches before and its second draw after; the same places with the cull off. One summary line every [D3D] BillboardVbSpreadLogSec seconds
// (default 60) and at every change of the keys (the window then starts again: a line never mixes two settings). GPU
// frames recorded under an earlier setting are dropped. [D3D] BillboardVbSpreadBlock: the A/B runner's block tag.
//
// Hook: early_shaders.h's per-pass draw arm (its boundary callback runs first at a pass begin and last at its end, so
// this arm encloses every other feature's per-pass arm), only the DrawIndexedInstancedIndirect entry, re-armed after
// every draw and by four state setters DCS calls before each instancer draw (d3d11's "after flush" table toggles);
// never over another hook of this payload (refused, counted).
//
// Flat shadows (bit 2 of BillboardVbSpreadPasses, on by default since 0.7.5): the flat shadow pass
// (SimplePassData:SimpleFlatShadowPass, picked by its label) draws the same 720-byte billboard VB (~26 draws per frame
// on the F-4E ramp, 136 in the F-14B cockpit; artifacts\perf-ground-2026-12-03\GROUND.md G1); the same identification,
// copy, verify and put-back as above, nothing else. Measured with the 2026-12-03 research payload (the same mechanism):
// F-14B Afghanistan cockpit F1 flat pass 0.87 -> 0.61 ms (artifacts\perf-audit-2026-12-03\LIVE_CHECKS.md 5a), F-4E
// Germany external 0.35 -> 0.39 ms (artifacts\fable-audit-2026-12-05\CLOSURES.md item 2); live A/B with this payload
// (artifacts\live-round-2026-12-05-RESULTS.md 6): F-14B Afghanistan cockpit -0.27 ms, F-4E Germany cockpit -0.37 ms of
// GPU time per frame, so bit 2 is in the default (5). Only an IMMUTABLE source VB is spread in the flat pass
// (FlatSpreadAllowed, REVIEW_R7 #4): the copy of any other VB is made once per frame at its first spread draw, and DCS
// could update that VB between the flat pass and another pass of the same frame, so in the flat pass such a VB stays on
// DCS's own binding (exact; counted stock, logged once). [D3D] BillboardVbSpreadTimePasses (measure only, dev ini): passes armed for timing and
// counting while the spread stays off in them, so an A/B of one pass bit keeps that pass timed in its OFF blocks too.
// The flat pass has its own counters and GPU ms in the line's " | flat ..." tail (only when the window selects it).
//
// Billboard packing ("Packed distant trees", [D3D] BillboardPack, bb_pack.h) rides on this hook, in the G-buffer passes
// and only while the spread is on: at a matched draw bb_pack.h is asked first; a packed draw swaps VS, IB, VB and the
// argument buffer (put back in DrawPost), else the spread / stock path below runs. Its counters are appended to the
// window line (" | pack K=..."). BillboardPack + 256 (kPackFlatBit, k16flat; the app writes 272 since 2026-12-06: live A/B
// flat_ms F-4E Germany -0.165 ms, F-14B -0.156 ms, cockpit, RTX 5090; NVIDIA adapters only, bbpk::FlatAllowed) packs the
// flat shadow pass's billboard draws too, where the spread is on there (bit 2); their packed count, argument checks and
// conversion GPU ms are in the flat tail (" packed=...", only in a window with the bit).
//
// Included once from main.cpp (main/features.inc) before early_shaders.h (uses ptiming, plod, Log).
#pragma once

namespace vbsp {
struct Window;
}
namespace bbpk {  // bb_pack.h (included after dxbc_container.h)
bool DrawPre(ID3D11DeviceContext* c, ID3D11Device* d, int K, UINT stride, uint64_t frame, ID3D11Buffer* vb, UINT vbStride,
             UINT vbOff, ID3D11Buffer* ib, DXGI_FORMAT ibFmt, UINT ibOff, ID3D11Buffer* args, UINT argsOff,
             ID3D11Buffer** argsOut, UINT* argsOutOff, bool flat, UINT nVtx = 10, UINT nIdx = 18);
void DrawPost(ID3D11DeviceContext* c);
void Abort(ID3D11DeviceContext* c);
void FrameStep(ID3D11DeviceContext* c, ID3D11Device* d, uint64_t frame);
void ReleaseMeshes();
void ReleaseAll();
void OnConfigure(int K, bool flat);
void WorkerStatus(int wantK, bool flatWant, bool wrapped = false);
bool FlatAllowed();
void TakeWindow(vbsp::Window& w);
void PassBegin(void* pass, uint64_t frame);
bool Off();
int MeshCards(const void* vb);
}  // namespace bbpk
namespace tcull {  // tree_cull_observe.h, tree_cull.h ([D3D] TreeCull; included after terrain_items.h)
extern std::atomic<bool> g_on;
void PassBegin();
void FrameStep(ID3D11DeviceContext* c, uint64_t frame);
void OnTree(ID3D11DeviceContext* c, ID3D11Device* d, ID3D11Buffer* vb, ID3D11Buffer* args, UINT off, bool packed);
extern bool g_cut;
void DrawPost(ID3D11DeviceContext* c);
void CutAbort(ID3D11DeviceContext* c);
void Trip(int at);  // tests: a planted fault
void Reset();
void ReleaseAll();
// Where a tree vertex shader reads its records, ids, offsets (one after the other) and counts. records < 0: no bounds for that shader.
struct VsSlots {
  int records = -1, counts = -1;
  bool st4 = false;  // a shader of speedtree4.1.fx: its bucket, camera and card motion are its own (tree_cull_hlsl.h, ST4)
  explicit operator bool() const { return records >= 0; }
};
uint64_t VsCode(const uint8_t* blob, size_t n);
VsSlots SlotsOfVs(uint64_t code);
int CardKin(uint64_t code);
bool BoxOfMesh(const uint8_t* v, float* out, unsigned nVtx = 10, unsigned nIdx = 18);
}  // namespace tcull

namespace vbsp {

// ===========================================================================
// Pure parts (unit-tested)
// ===========================================================================
constexpr UINT kVertexBytes = 72;                          // the billboard vertex (8 elements, TEXCOORD0-7)
constexpr UINT kVertexCount = 10;                          // cap_draws.csv c_f1: vb_bytes 720
constexpr UINT kSrcBytes = kVertexBytes * kVertexCount;    // 720
constexpr UINT kIndexBytes = 72;                           // 18 R32 indices: 0,1,2 0,2,3 3,2,4 3,4,5 6,7,8 8,9,6
// [D3D] BillboardSmallMeshes (default 0): the other far meshes of DCS's trees, all with the same 72-byte vertex. 8 vertices, 12
// indices: both cards, most of Sinai's trees and a few elsewhere. 6 and 12, 4 and 6: one card each, the two draws of every distant
// tree of speedtree4.1 (Caucasus, Persian Gulf). G-buffer passes only.
struct CardShape {
  UINT vtx, idx;
};
constexpr CardShape kSmallShapes[] = {{8, 12}, {6, 12}, {4, 6}};
std::atomic<bool> g_small{false};
inline bool SmallShape(UINT ibBytes, UINT vbBytes) {
  for (const CardShape& s : kSmallShapes)
    if (ibBytes == s.idx * 4 && vbBytes == s.vtx * kVertexBytes) return true;
  return false;
}
// For the prefilter, which knows one buffer at a time: a size that no billboard has.
inline bool IbSizeBad(UINT n) {
  return n && n != kIndexBytes && !(g_small.load(std::memory_order_relaxed) && (n == 48 || n == 24));
}
inline bool VbSizeBad(UINT n) {
  return n && n != kSrcBytes && !(g_small.load(std::memory_order_relaxed) && (n == 576 || n == 432 || n == 288));
}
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
// smallToo: the shapes of kSmallShapes too.
inline Match Identify(const DrawIa& d, bool smallToo = false) {
  smallToo = smallToo && SmallShape(d.ibBytes, d.vbBytes);
  if (!d.ib) return kNoIb;
  if (d.ibFmt != DXGI_FORMAT_R32_UINT) return kIbFormat;
  if (d.ibBytes != kIndexBytes && !smallToo) return kIbSize;
  if (d.ibOff != 0) return kIbOffset;
  if (!d.vb) return kNoVb;
  if (d.vbStride != kVertexBytes) return kVbStride;
  if (d.vbBytes != kSrcBytes && !smallToo) return kVbSize;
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
// [D3D] BillboardPack (bb_pack.h): 0 = off; K = 1, 2, 4, 8, 16 or 32 billboards per instance (16 measured live; 1 = the
// packed pipeline with the patch only, a control); K + kPackFlatBit (256): the same K also in the flat shadow pass
// (k16flat; GPU byte check PASS on the RTX 5090, live A/B -0.165 / -0.156 ms flat_ms; NVIDIA adapters only). The app
// writes 272 (K16 + flat) with the option on since 2026-12-06, 16 to a payload without kFlatContract, 0 off; anything
// else (256 alone too) is refused (-1: logged, taken as 0).
constexpr int kPackFlatBit = 256;
// The text DCS Control looks for in an installed payload before it writes 272 live (LiveSettings.FlatPackInstalled,
// REVIEW_R10 #7): a payload before this one refuses 272 whole (no packing at all, the G-buffer's too), so to one without
// it the app writes 16. A later contract keeps the text and raises the number. Logged by bbpk::OnConfigure.
constexpr char kFlatContract[] = "DCSC-BBPK-FLAT/1";
inline int PackKFromKey(int key) {
  if (key == 0) return 0;
  const int k = key & ~kPackFlatBit;
  for (int v : {1, 2, 4, 8, 16, 32})
    if (k == v) return v;
  return -1;
}
// Whether the key asks for packing in the flat shadow pass too (a valid K with bit 256).
inline bool PackFlatFromKey(int key) { return (key & kPackFlatBit) != 0 && PackKFromKey(key) > 0; }
// The K applied: packing acts only with the spread on (stride > 0); a refused key, the spread off or the fault latch: 0.
inline int PackKApplied(int packKey, int stride, bool disabled) {
  const int k = PackKFromKey(packKey);
  return k > 0 && stride > 0 && !disabled ? k : 0;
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
// kPairPrep: bb_pack.h's batched argument conversion (mirror copies + one dispatch per G-buffer pass execution)
// kPairFlat / kPairFlatDraw: the flat shadow pass and its billboard draws (bit 2)
// kPairPrepFlat: the same conversion in a flat shadow pass execution (BillboardPack + 256; flat_prep_ms, inside flat_ms)
enum PairKind : uint8_t { kPairGBuffer = 0, kPairCascade = 1, kPairDraw = 2, kPairPrep = 3, kPairFlat = 4, kPairFlatDraw = 5,
                          kPairPrepFlat = 6, kPairKinds = 7 };
// Pass bits of BillboardVbSpreadPasses / TimePasses: 1 G-buffer, 2 cascades, 4 the flat shadow pass.
constexpr uint32_t kPassMask = 7u;
inline bool IsFlatShadowLabel(const char* label) { return label && strstr(label, "SimpleFlatShadowPass") != nullptr; }
// Whether a matched billboard draw may use the spread copy in a pass of this kind (pure; the tests' reference). The copy
// of a non-IMMUTABLE VB is refreshed only at its first spread draw of the frame (GetCopy), so a pass that may run after
// DCS updated that VB in the same frame would draw stale vertices (the 4 G-buffer executions and the cascades of a
// frame too, REVIEW_R8 #1). Every pass therefore spreads IMMUTABLE VBs only and leaves any other VB on DCS's own binding
// (REVIEW_R7 #4 for the flat pass, R8 #1 for all; every billboard VB seen in the December flights is IMMUTABLE).
inline bool FlatSpreadAllowed(int passKind, D3D11_USAGE usage) {
  (void)passKind;
  return usage == D3D11_USAGE_IMMUTABLE;
}
// Which pair kind a top-level pass gets and the stride its billboard draws use there (pure; the tests' reference).
// plodKind: pass_kind.h's kind of the pass; flat: its label names the flat shadow pass. A pass is selected by the spread
// mask, or by the timing mask while a timing bit is set; the stride applies only where the spread mask selects it.
struct PassSel {
  int kind = -1;   // kPairGBuffer / kPairCascade / kPairFlat, -1 not selected
  int stride = 0;  // the spread stride in this pass (0: counted / timed only)
};
inline PassSel SelectPass(bool gbuffer, bool cascade, bool flat, uint32_t passes, uint32_t timePasses, int timing, int stride) {
  PassSel r;
  passes &= kPassMask;
  timePasses &= kPassMask;
  const uint32_t sel = passes | (timing ? timePasses : 0u);
  uint32_t bit = 0;
  if (gbuffer && (sel & 1u)) r.kind = kPairGBuffer, bit = 1u;
  else if (cascade && (sel & 2u)) r.kind = kPairCascade, bit = 2u;
  else if (flat && (sel & 4u)) r.kind = kPairFlat, bit = 4u;
  if (r.kind >= 0) r.stride = (passes & bit) && stride > 0 ? stride : 0;
  return r;
}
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
  // billboard packing (bb_pack.h): per window, then totals
  int packK = 0;
  uint64_t packed = 0, pkStockVs = 0, pkStockMesh = 0, pkStockState = 0, pkStockCands = 0, pkProbes = 0;
  uint64_t pkVsSeen = 0, pkVsIdent = 0, pkVsNoMatch = 0, pkVsRefused = 0, pkCands = 0, pkMeshes = 0, pkMeshOk = 0,
           pkMeshFail = 0, pkArgsOk = 0, pkArgsFail = 0, pkAnom = 0;
  uint64_t pkStockArgs = 0, pkConverts = 0, pkConvRecords = 0;  // draws whose record was new, dispatches, records
  uint64_t pkInst = 0, pkMaxN = 0;  // DCS's billboard instances in the converted records (read back ~1/s), largest N
  uint64_t pkNoMatch = 0, pkPsRecycled = 0, pkPsFull = 0, pkPsLive = 0;  // draws of a VS no candidate reproduces, pass table
  double prepMs = 0;  // GPU ms of the G-buffer passes' conversions (sum over gpuFrames; timing bit 0)
  uint64_t prepN = 0;
  // the flat shadow pass (bit 2): passes selected, billboard draws seen / spread / stock there,
  // indirect draws there, GPU ms of the pass and of its billboard draws (sums over gpuFrames)
  uint32_t timePasses = 0;
  uint64_t flatPasses = 0, flatSeen = 0, flatSpread = 0, flatStock = 0, flatIndirect = 0;
  double flatMs = 0, flatDrawMs = 0;
  uint64_t flatN = 0, flatDrawN = 0;
  // packing in the flat pass (BillboardPack + 256, bb_pack.h): packed draws, draws left stock by the packer there, the
  // flat candidate set and the flat-pass VS objects identified (totals)
  bool packFlat = false;
  uint64_t flatPacked = 0, flatPkStock = 0, flatCands = 0, flatIdent = 0;
  uint64_t flatArgsOk = 0, flatArgsFail = 0;  // the flat pass's argument checks (totals; their own budget)
  double prepFlatMs = 0;  // GPU ms of the flat pass's conversions (sum over gpuFrames; part of flatMs)
  uint64_t prepFlatN = 0;
};
// The flat shadow tail of the summary line (SummaryLine appends it when the window selects the flat pass).
inline std::string FlatTail(const Window& w) {
  auto u = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  auto per = [](double v, uint64_t n) { return n ? v / double(n) : 0.0; };
  char b[400];
  snprintf(b, sizeof(b),
           " | flat time-passes=0x%x passes=%llu (%.2f/f) draws seen=%llu (%.1f/f) spread=%llu stock=%llu indirect=%llu "
           "(%.1f/f) flat_ms=%.4f (%.2f passes/f) flat_billboard_ms=%.4f (%.1f draws/f)",
           w.timePasses, u(w.flatPasses), per(double(w.flatPasses), w.frames), u(w.flatSeen),
           per(double(w.flatSeen), w.frames), u(w.flatSpread), u(w.flatStock), u(w.flatIndirect),
           per(double(w.flatIndirect), w.frames), per(w.flatMs, w.gpuFrames), per(double(w.flatN), w.gpuFrames),
           per(w.flatDrawMs, w.gpuFrames), per(double(w.flatDrawN), w.gpuFrames));
  std::string t(b);
  if (w.packFlat) {  // only with BillboardPack + 256: the tail is otherwise the one it always was (parse-flat.ps1)
    char p[300];
    snprintf(p, sizeof(p),
             " packed=%llu (%.1f/f) pack-stock=%llu flat-candidates=%llu flat-identified=%llu flat-args ok=%llu fail=%llu "
             "flat_prep_ms=%.4f",
             u(w.flatPacked), per(double(w.flatPacked), w.frames), u(w.flatPkStock), u(w.flatCands), u(w.flatIdent),
             u(w.flatArgsOk), u(w.flatArgsFail), per(w.prepFlatMs, w.gpuFrames));
    t += p;
  }
  return t;
}
// The pack tail of the summary line (always there: " | pack K=0 ..." in a window without packing).
inline std::string PackTail(const Window& w) {
  auto u = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  char b[1100];
  snprintf(b, sizeof(b),
           " | pack K=%d packed=%llu (%.1f/f, %.1f %% of seen) stock: vs=%llu mesh=%llu state=%llu not-built=%llu probes=%llu | "
           "vs seen=%llu identified=%llu no-match=%llu refused=%llu candidates=%llu | meshes=%llu ok=%llu fail=%llu | "
           "args check ok=%llu fail=%llu anomalies=%llu | args-new=%llu converts=%llu (%.2f/f, %.1f records each) "
           "prep_ms=%.4f | instances=%llu (%.0f/f) max-N=%llu | not-candidate=%llu (%.1f/f) packed of candidate draws=%.1f %% "
           "| pass table live=%llu recycled=%llu full=%llu",
           w.packK, u(w.packed), w.frames ? double(w.packed) / double(w.frames) : 0.0,
           w.drawsSeen ? 100.0 * double(w.packed) / double(w.drawsSeen) : 0.0, u(w.pkStockVs), u(w.pkStockMesh),
           u(w.pkStockState), u(w.pkStockCands), u(w.pkProbes), u(w.pkVsSeen), u(w.pkVsIdent), u(w.pkVsNoMatch),
           u(w.pkVsRefused), u(w.pkCands), u(w.pkMeshes), u(w.pkMeshOk), u(w.pkMeshFail), u(w.pkArgsOk), u(w.pkArgsFail),
           u(w.pkAnom), u(w.pkStockArgs), u(w.pkConverts), w.frames ? double(w.pkConverts) / double(w.frames) : 0.0,
           w.pkConverts ? double(w.pkConvRecords) / double(w.pkConverts) : 0.0, w.gpuFrames ? w.prepMs / double(w.gpuFrames) : 0.0,
           u(w.pkInst), w.frames ? double(w.pkInst) / double(w.frames) : 0.0, u(w.pkMaxN), u(w.pkNoMatch),
           w.frames ? double(w.pkNoMatch) / double(w.frames) : 0.0,
           w.drawsSeen > w.pkNoMatch ? 100.0 * double(w.packed) / double(w.drawsSeen - w.pkNoMatch) : 0.0, u(w.pkPsLive),
           u(w.pkPsRecycled), u(w.pkPsFull));
  return b;
}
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
  // the flat shadow tail only in a window that selects the flat pass (spread or time-only): the line is otherwise the
  // one it always was
  return std::string(b) + PackTail(w) + (((w.passes | w.timePasses) & 4u) ? FlatTail(w) : std::string());
}

// ===========================================================================
// D3D part
// ===========================================================================
using Ctx = ID3D11DeviceContext;

// --- configuration (worker writes, render thread reads) ---
std::atomic<int> g_stride{0};         // applied stride (0 = no spread)
std::atomic<uint32_t> g_passes{5};    // bit 0 G-buffer passes, bit 1 cascade passes, bit 2 the flat shadow pass
std::atomic<uint32_t> g_timePasses{0};  // [D3D] BillboardVbSpreadTimePasses: passes timed / counted, no spread (measure only)
std::atomic<int> g_timing{0};         // bit 0 pass timing, bit 1 billboard draw timing
std::atomic<uint32_t> g_window{1};    // GPU frames of another window are dropped
std::atomic<bool> g_resetReq{false};  // the cache is dropped by the render thread at its next top-level pass
std::atomic<bool> g_disabled{false};  // latched off (a fault in the module's hooks): DCS's binding from now on
std::atomic<int> g_packK{0};          // [D3D] BillboardPack as applied (bb_pack.h; 0 = no packing; never > 0 without the spread)
std::atomic<bool> g_packFlat{false};  // BillboardPack + 256 as applied: g_packK also in the flat shadow pass (k16flat)
// IA prefilter (final audit A2, 2026-12-06: the draw hook cost +0.76 ms render thread per frame on the F-4E Germany ramp,
// ~3,100-3,900 indirect draws per frame read back through IAGet* / GetDesc for ~68 billboards). The IA setters armed as re-arm
// points (early_shaders.h R_IaVb / R_IaIb) note what DCS binds; a draw whose noted IB format / offset or slot-0 VB stride /
// offset cannot be a billboard is passed on without any read. Only rejects: a noted state that is stale (ClearState,
// ExecuteCommandList) can only leave a billboard on DCS's own binding (stock, exact), never spread another draw; every
// accepted draw is identified from d3d11's own state as before. A noted buffer whose size was read earlier (the size cache
// below, one-way the same way) and is not the billboard's is rejected too. [D3D] BillboardVbSpreadTiming bit 2 = the old
// path (A/B), bit 4 = the size cache off (A/B),
// bit 3 = DrawPre's CPU time counted (QPC, measure only; a QPC costs about as much as a prefiltered draw: compare arms by
// render-thread time, not by this). Prefiltered draws are not counted as near misses and not in the IA log. The notes
// are plain render-thread fields: only DCS's immediate context on the render thread writes and reads them (c == g_ctx).
std::atomic<bool> g_prefilterOff{false};
std::atomic<bool> g_sizeCacheOff{false};  // [D3D] BillboardVbSpreadTiming bit 4: the prefilter's size cache off (A/B)
std::atomic<bool> g_sizeCacheLeanOff{false};  // [D3D] RtLeanOff bit 32768 (perception_tick.inc): the same, frame A/B-able
std::atomic<bool> g_cpuCost{false};
inline bool SizeCacheOn() {
  return !g_sizeCacheOff.load(std::memory_order_relaxed) && !g_sizeCacheLeanOff.load(std::memory_order_relaxed);
}
// [D3D] BillboardFastReject (audit 2026-12-14 O2; default 1, live, flown GO 2026-12-14): a draw the prefilter rejects
// never enters the draw hook. In a pass armed for the spread alone (no census, SSAO, heat, timing or count arm) a noted
// state the prefilter rejects puts d3d11's own DrawIndexedInstancedIndirect entry back in the slot ("parked"), so DCS's
// next draws go to d3d11 directly; a state it passes on puts the hook back (early_shaders.h ParkIndirect /
// RearmIndirect). The decision is the prefilter's, on the same notes, so a parked draw is one the hook would have
// rejected without a D3D call; every other draw takes the hook as before. Its line: "vb spread fast reject: ..."
// (LogPrefilter).
// What it costs (flight 20261214-1315: ~3,800 rejected draws, but ~19,700 setter calls per frame, each asking for a
// verdict; -0.196 ms [-0.610, +0.219], not resolved), so the verdict is asked only where it can change (FastRejects):
//   - its inputs are the two IA notes, the size table and the keys. The keys are latched for the pass. The size table
//     changes between passes and inside our own draw hook (NoteSize), whose Post asks again. So while parked only the
//     IASetVertexBuffers / IASetIndexBuffer notes can end it, and the two SRV setters leave the table with the indirect
//     entry (d3d11's own entries, no hook: half of the setter calls) and come back with it;
//   - a note first compares its own form (format, stride, offset, null), kept per buffer: a bad form on either side
//     answers without the size table; the sizes are looked up once both forms are a billboard's, once per pointer;
//   - parked and still rejected: nothing else runs (no slot read, no SEH frame, no second verdict).
// One-way like the prefilter itself: a key toggled by the worker inside a parking pass acts from the next pass; until
// then a draw rejected under the old keys stays on DCS's own binding (stock, the same image).
std::atomic<bool> g_fastReject{false};
inline bool Wanted() {
  return !g_disabled.load(std::memory_order_relaxed) &&
         (g_stride.load(std::memory_order_relaxed) > 0 || g_timing.load(std::memory_order_relaxed) != 0 ||
          rtm::indempty::On() || eiskip::g_quiet.load(std::memory_order_relaxed) || terrcount::g_liveOn.load(std::memory_order_relaxed));  // rt_measure.h (measure only)
}

// --- counters (render thread adds, worker takes per window) ---
std::atomic<uint64_t> c_frames{0}, c_passesArmed{0}, c_passesRefused{0}, c_drawsSeen{0}, c_drawsSpread{0},
    c_drawsStock{0}, c_nearMiss{0}, c_copies{0}, c_recopies{0}, c_failures{0}, c_capped{0}, c_gpuFrames{0},
    c_gpuDropped{0}, c_gpuDisjoint{0}, c_gbN{0}, c_cascN{0}, c_drawN{0}, c_indirect{0}, c_rpFull{0}, c_rpPartial{0};
// early_shaders.h re-arm point totals (its Tick copies them here; windows take deltas)
std::atomic<uint64_t> g_rpRearmsTotal{0}, g_rpHeldTotal{0};
// The re-arm points a spread pass got (early_shaders.h ArmRearmPoints: 0..4).
inline void NoteRearmPoints(int n) { (n >= 4 ? c_rpFull : c_rpPartial).fetch_add(1, std::memory_order_relaxed); }
std::atomic<uint64_t> c_gbNs{0}, c_cascNs{0}, c_drawNs{0}, c_prepNs{0}, c_prepN{0}, c_prepFlatNs{0}, c_prepFlatN{0};  // GPU time in ns
// the flat shadow pass (bit 2)
std::atomic<uint64_t> c_flatPasses{0}, c_flatSeen{0}, c_flatSpread{0}, c_flatStock{0}, c_flatIndirect{0}, c_flatNs{0},
    c_flatN{0}, c_flatDrawNs{0}, c_flatDrawN{0};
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
bool g_failLogged = false, g_capLogged = false, g_flatMutableLogged = false;
int g_madeLogged = 0;    // "source VB" lines (the first 24 of the session)
int g_verifyLogged = 0;  // "verify ... OK" lines (the first 24 of the session; a FAIL is always logged)

void Rel(ID3D11Buffer*& b) {
  if (b) b->Release(), b = nullptr;
}
void ReleaseEntry(Entry& e) {
  Rel(e.ours), Rel(e.stSrc), Rel(e.stDst), Rel(e.stIb), Rel(e.src);
}
// The prefilter's size cache (render thread only): buffer pointer -> ByteWidth, written only right after the GetDesc of
// a buffer IAGet* returned (alive, bound), read by PrefilterRejects with the NOTED pointer, which is never dereferenced.
// One-way: a stale entry (the address reused by a buffer of another size) can only reject a real billboard, which then
// draws DCS's own way (stock: the image is the same); an accept still goes through IAGet* + GetDesc + Identify.
// Entries expire after kSizeTtl selected passes (~17 per frame: ~10 s; passes, not frames, because the frame counter
// only moves with quad views), so a rejected buffer is read again (one IAGet* draw) and a wrong entry heals.
constexpr int kSizeSlots = 512;
constexpr uint64_t kSizeTtl = 10000;
uint64_t g_sizePass = 0;  // selected top-level passes begun (render thread): the size cache's clock
// BillboardFastReject: moves at every change of what KnownSize can answer (a size written, the tables cleared, the
// clock above moved), so the sizes FastSizeRejects remembers are dropped with it (render thread).
uint64_t g_sizeGen = 0;
struct SizeSlot {
  const void* p = nullptr;
  UINT bytes = 0;
  uint64_t frame = 0;
};
SizeSlot g_sizes[kSizeSlots];
inline int SizeIndex(const void* p) {
  const uintptr_t v = reinterpret_cast<uintptr_t>(p);
  return static_cast<int>(((v >> 6) ^ (v >> 15)) & (kSizeSlots - 1));
}
// R2 (fable audit 2026-12-07): [D3D] BillboardPrefilterCache=1 puts the same entries in a 4-way set-associative table
// of 4096 slots (1024 sets; a new pointer takes its own, a free or an expired way, else the way written longest ago)
// instead of the 512 direct-mapped slots, so terrain and other buffers evict each other's sizes less. Same one-way
// rules: an entry is written only after the GetDesc of a live, bound buffer; a stale one can only reject a real
// billboard (drawn DCS's own way: the same image); entries expire after kSizeTtl passes. Default 0 (direct-mapped).
constexpr int kAssocSets = 1024, kAssocWays = 4;
SizeSlot g_sizes4[kAssocSets][kAssocWays];
std::atomic<bool> g_sizeAssocWant{false};  // the key (worker)
bool g_sizeAssoc = false;                  // applied (render thread, FrameStep): both tables cleared on a change
inline int AssocSet(const void* p) {
  const uintptr_t v = reinterpret_cast<uintptr_t>(p);
  return static_cast<int>(((v >> 6) ^ (v >> 16) ^ (v >> 26)) & (kAssocSets - 1));
}
inline void NoteSizeAssoc(const void* p, UINT bytes, uint64_t frame) {
  SizeSlot* set = g_sizes4[AssocSet(p)];
  SizeSlot* pick = &set[0];
  for (int w = 0; w < kAssocWays; ++w) {
    SizeSlot& e = set[w];
    if (e.p == p || !e.p || frame - e.frame >= kSizeTtl) {
      pick = &e;
      break;
    }
    if (e.frame < pick->frame) pick = &e;
  }
  pick->p = p, pick->bytes = bytes, pick->frame = frame;
}
inline UINT KnownSizeAssoc(const void* p, uint64_t frame) {
  const SizeSlot* set = g_sizes4[AssocSet(p)];
  for (int w = 0; w < kAssocWays; ++w)
    if (set[w].p == p) return frame - set[w].frame < kSizeTtl ? set[w].bytes : 0;
  return 0;
}
inline void NoteSize(const void* p, UINT bytes, uint64_t frame) {
  ++g_sizeGen;
  if (g_sizeAssoc) return NoteSizeAssoc(p, bytes, frame);
  SizeSlot& e = g_sizes[SizeIndex(p)];
  e.p = p, e.bytes = bytes, e.frame = frame;
}
// The known size of p, or 0 (unknown or expired).
inline UINT KnownSize(const void* p, uint64_t frame) {
  if (g_sizeAssoc) return p ? KnownSizeAssoc(p, frame) : 0;
  const SizeSlot& e = g_sizes[SizeIndex(p)];
  return e.p == p && frame - e.frame < kSizeTtl ? e.bytes : 0;
}
inline void ClearSizes() {
  ++g_sizeGen;
  for (SizeSlot& e : g_sizes) e = SizeSlot{};
  for (auto& set : g_sizes4)
    for (SizeSlot& e : set) e = SizeSlot{};
}
int g_iaLogged = 0;  // LogIa below: lines written since the last cache reset
void ReleaseCache() {
  g_iaLogged = 0;
  ClearSizes();  // a mission event or Shutdown: the old scene's buffers are gone
  for (Entry& e : g_cache) ReleaseEntry(e);
  g_cache.clear();
  g_sources = 0, g_sourcesMutable = 0, g_verifyPending = 0;
  tcull::Reset();
  bbpk::ReleaseMeshes();  // the packed copies of the old scene's meshes (the VS identities stay)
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
  int packK = 0;           // latched at the pass begin (G-buffer passes with the spread on; the flat pass with + 256)
  char label[72] = {};     // the selected pass's label (the IA log)
  int passIndirect = 0;    // indirect draws seen in this pass
  int timing = 0;
  // the IA state DCS set in this pass, noted by the re-arm setters (known = set since the pass began)
  bool ibKnown = false, vbKnown = false;
  ID3D11Buffer* ibSet = nullptr;  // pointer only, never dereferenced
  DXGI_FORMAT ibFmtSet = DXGI_FORMAT_UNKNOWN;
  UINT ibOffSet = 0;
  ID3D11Buffer* vbSet = nullptr;  // pointer only, never dereferenced
  UINT vbStrideSet = 0, vbOffSet = 0;
  // BillboardFastReject. fast = this pass may park the entry, fastSize = its size cache is on (both latched at the pass
  // begin; early_shaders.h adds its own conditions). parked = the last verdict was a reject and neither our indirect hook
  // nor the SRV re-arm points are in the table (early_shaders.h ParkIndirect). ibBad / vbBad = the noted form alone
  // refuses the draw (FastNoteIb / FastNoteVb). fastIb / fastVb = the pointers whose size verdict is known at the size
  // generation fastGen. fastSample = a spread-alone pass of a frame left unparked to count its hooked rejects.
  bool fast = false, fastSize = false, parked = false, fastSample = false;
  bool ibBad = false, vbBad = false, fastIbBad = false, fastVbBad = false;
  const void *fastIb = nullptr, *fastVb = nullptr;
  uint64_t fastGen = 0;
  uint64_t fastChecks = 0, fastLookups = 0;  // since the pass began (plain: added to the counters at its end)
  uint64_t fastSampleFrame = ~0ull;          // the last frame counted as left unparked
  // rt_measure.h ([RtMeasure] EmptyIndirect, measure only): the counted pass's index (-1: not counted) and whether the
  // pass is armed for the count alone (the spread does not select it: no spread, no timing, no spread counters)
  int countPass = -1;
  bool countOnly = false;
  // a matched draw in flight (Pre -> Post)
  bool pending = false;
  bool restore = false;
  ID3D11Buffer* dcsVb = nullptr;  // AddRef (IAGetVertexBuffers)
  UINT dcsStride = 0, dcsOff = 0;
  int drawTs = -1;
  // DrawIndexedInstancedIndirect's arguments (early_shaders.h E_DrawIdxInd sets them before Pre) and the packed
  // draw's replacement (bb_pack.h; E_DrawIdxInd passes it to d3d11 instead; cleared in DrawPost / DrawAbort)
  ID3D11Buffer* dcsArgs = nullptr;
  UINT dcsArgsOff = 0;
  ID3D11Buffer* argsOverride = nullptr;
  UINT argsOffset = 0;
  // Small RT 2 (config.inc kSr2VbCount), latched at the pass begin: DrawPre's per-draw counters as one load and one
  // store (this thread is their only writer) instead of a locked add.
  bool oneWriter = false;
};
Rt g_rt;
// A per-draw counter of DrawPre / DrawPreBody (render thread only). The worker never writes these (TakeRt).
inline void CountRt(std::atomic<uint64_t>& c, uint64_t n = 1) {
  if (g_rt.oneWriter)
    c.store(c.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
  else
    c.fetch_add(n, std::memory_order_relaxed);
}
// The worker's side: the counter's growth since the value it last read (base), never a reset (an exchange or a store
// of 0 would race a plain load and store on the render thread).
inline uint64_t TakeRt(const std::atomic<uint64_t>& c, uint64_t& base) {
  const uint64_t v = c.load(std::memory_order_relaxed);
  const uint64_t d = v - base;
  base = v;
  return d;
}
// BillboardFastReject's counters (CountRt / TakeRt); the pass's plain ones are added at its end.
std::atomic<uint64_t> c_fastChecks{0}, c_fastLookups{0}, c_fastParks{0}, c_fastUnparks{0}, c_fastPasses{0},
    c_fastHooked{0}, c_fastSampleFrames{0}, c_fastSampled{0};
inline void FastFlush() {
  if (!g_rt.fastChecks) return;
  CountRt(c_fastChecks, g_rt.fastChecks), CountRt(c_fastLookups, g_rt.fastLookups);
  g_rt.fastChecks = g_rt.fastLookups = 0;
}
// A selected pass begins (PassBegin; the tests): no note yet, the size cache's clock one pass on, every remembered
// size verdict dropped.
inline void NewPassNotes() {
  g_rt.ibKnown = g_rt.vbKnown = false;
  g_rt.ibBad = g_rt.vbBad = false;
  ++g_sizePass;
  ++g_sizeGen;
}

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
  c_prepNs.fetch_add(static_cast<uint64_t>(f.ms[kPairPrep] * 1e6), std::memory_order_relaxed);
  c_prepN.fetch_add(f.n[kPairPrep], std::memory_order_relaxed);
  c_prepFlatNs.fetch_add(static_cast<uint64_t>(f.ms[kPairPrepFlat] * 1e6), std::memory_order_relaxed);
  c_prepFlatN.fetch_add(f.n[kPairPrepFlat], std::memory_order_relaxed);
  c_flatNs.fetch_add(static_cast<uint64_t>(f.ms[kPairFlat] * 1e6), std::memory_order_relaxed);
  c_flatN.fetch_add(f.n[kPairFlat], std::memory_order_relaxed);
  c_flatDrawNs.fetch_add(static_cast<uint64_t>(f.ms[kPairFlatDraw] * 1e6), std::memory_order_relaxed);
  c_flatDrawN.fetch_add(f.n[kPairFlatDraw], std::memory_order_relaxed);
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
  rtm::indempty::FrameStep(c, frame);  // measure only: frame bookkeeping and read-back of the empty-indirect counter
  if (g_resetReq.load(std::memory_order_relaxed) && g_resetReq.exchange(false, std::memory_order_acq_rel)) ReleaseCache();
  if (g_sizeAssocWant.load(std::memory_order_relaxed) != g_sizeAssoc) {  // R2: the size table switched (render thread)
    ClearSizes();
    g_sizeAssoc = !g_sizeAssoc;
    Log("vb spread prefilter: size cache %s ([D3D] BillboardPrefilterCache=%d)",
        g_sizeAssoc ? "4-way, 4096 slots" : "direct-mapped, 512 slots", g_sizeAssoc ? 1 : 0);
  }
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
  if (tcull::g_on.load(std::memory_order_relaxed)) tcull::FrameStep(c, frame);
  bbpk::FrameStep(c, d, frame);  // packing: mesh / replay / argument / anomaly read-backs
}

// A top-level pass begins (after FrameStep): whether it is selected, and its begin timestamp. Returns true when the
// pass wants the DrawIndexedInstancedIndirect arm (a spread or any timing bit).
bool PassBegin(void* pass, const char* label, Ctx* c, ID3D11Device* d) {
  g_rt.inPass = false;
  g_rt.fast = g_rt.parked = g_rt.fastSample = false;
  g_rt.passOpen = false;
  g_rt.passTs = -1;
  g_rt.oneWriter = SmallRt(kSr2VbCount);  // small RT 2: live, per pass
  g_rt.countPass = -1;
  g_rt.countOnly = false;
  // rt_measure.h (measure only): the top-level pass the terrain render calls belong to ([RtMeasure] TerrainRt)
  if (terrcount::g_liveOn.load(std::memory_order_relaxed)) {
    const int tk = plod::KindRaw(pass);
    terrcount::g_passTag.store(rtm::PassOf(label, tk == plod::kGBuffer, tk == plod::kCascade), std::memory_order_relaxed);
  }
  if (eskiplive::g_on.load(std::memory_order_relaxed)) {  // [RtMeasure] EmptySkip: the cascade the chains belong to
    const int tk = plod::KindRaw(pass);
    // (and no chain armed: a chain belongs to the pass its Parse was dispatched in)
    eskiplive::OnPassBegin(rtm::PassOf(label, tk == plod::kGBuffer, tk == plod::kCascade));
  }
  if (eiskip::g_quiet.load(std::memory_order_relaxed)) {  // [RtMeasure] EmptyItemsSkip: whose terrain calls these are
    const int tk = plod::KindRaw(pass);
    eiskip::g_passIx.store(rtm::PassOf(label, tk == plod::kGBuffer, tk == plod::kCascade), std::memory_order_relaxed);
  }
  if (g_disabled.load(std::memory_order_relaxed)) return false;
  const int stride = g_stride.load(std::memory_order_relaxed);
  const int timing = g_timing.load(std::memory_order_relaxed);
  const bool count = rtm::indempty::On();
  if (stride <= 0 && !timing && !count) return false;
  const uint32_t passes = g_passes.load(std::memory_order_relaxed);
  const uint32_t timePasses = g_timePasses.load(std::memory_order_relaxed);
  const int k = plod::KindRaw(pass);
  if (count) g_rt.countPass = rtm::PassOf(label, k == plod::kGBuffer, k == plod::kCascade);
  const bool flat = ((passes | timePasses) & 4u) && IsFlatShadowLabel(label);
  // (the spread's own selection exactly as without the counter: nothing selected at stride 0 without timing)
  const PassSel ps = stride > 0 || timing
                         ? SelectPass(k == plod::kGBuffer, k == plod::kCascade, flat, passes, timePasses, timing, stride)
                         : PassSel{};
  const int kind = ps.kind;
  if (kind < 0) {
    if (g_rt.countPass < 0) return false;
    // armed for the empty-indirect count alone (rt_measure.h): DCS's binding, no timestamp, no spread counter
    g_rt.passOpen = true;
    g_rt.countOnly = true;
    g_rt.passKind = -1;
    g_rt.stride = 0;
    g_rt.packK = 0;
    g_rt.timing = 0;
    g_rt.passIndirect = 0;
    strncpy_s(g_rt.label, label ? label : "?", _TRUNCATE);
    rtm::indempty::PassBegin(g_rt.countPass);
    return true;
  }
  if (g_rt.countPass >= 0) rtm::indempty::PassBegin(g_rt.countPass);
  if (kind == kPairFlat) c_flatPasses.fetch_add(1, std::memory_order_relaxed);
  g_rt.passOpen = true;
  g_rt.passKind = kind;
  strncpy_s(g_rt.label, label ? label : "?", _TRUNCATE);
  g_rt.passIndirect = 0;
  NewPassNotes();  // nothing noted yet in this pass: the first draws read d3d11's state; the size clock moves
  // BillboardFastReject: only where the hook's reject path does nothing but count (no timing, no count arm, no CPU
  // scope); early_shaders.h adds the arm's own conditions (spread alone, every re-arm point).
  g_rt.fast = g_fastReject.load(std::memory_order_relaxed) && !timing && g_rt.countPass < 0 &&
              !g_prefilterOff.load(std::memory_order_relaxed) && !g_cpuCost.load(std::memory_order_relaxed) &&
              !srt2::Timing();
  g_rt.fastSize = SizeCacheOn();
  g_rt.stride = ps.stride;  // 0 in a pass selected for timing only
  g_rt.timing = timing;
  // packing: G-buffer passes (the cascades were never measured), the flat shadow pass with BillboardPack + 256 (k16flat),
  // only with the spread on in that pass
  const int packK = g_packK.load(std::memory_order_relaxed);
  const bool packPass = kind == kPairGBuffer || (kind == kPairFlat && g_packFlat.load(std::memory_order_relaxed));
  g_rt.packK = packPass && ps.stride > 0 && packK > 0 && !bbpk::Off() ? packK : 0;
  if (g_rt.packK > 0) bbpk::PassBegin(pass, g_rt.frame);  // the pass execution's argument records
  if (kind == kPairGBuffer && tcull::g_on.load(std::memory_order_relaxed)) tcull::PassBegin();
  if (timing & 1) g_rt.passTs = Stamp(c, d);
  // With any timing bit the arm is taken at stride 0 too: OFF and ON blocks then differ only in the VB binding.
  return true;
}
void PassArmed(bool wanted, bool armed) {
  if (!wanted) return;
  g_rt.inPass = armed;
  if (g_rt.countPass >= 0) rtm::indempty::PassArmed(armed);
  if (g_rt.countOnly) return;  // a pass armed for the count alone: not a spread pass
  (armed ? c_passesArmed : c_passesRefused).fetch_add(1, std::memory_order_relaxed);
}
// The top-level pass ends (depth 0): its end timestamp.
void PassEnd(Ctx* c, ID3D11Device* d) {
  if (terrcount::g_liveOn.load(std::memory_order_relaxed)) terrcount::g_passTag.store(-1, std::memory_order_relaxed);
  if (!g_rt.passOpen) return;
  if (g_rt.passTs >= 0) AddPair(g_rt.passTs, Stamp(c, d), g_rt.passKind);
  g_rt.passOpen = false;
  g_rt.inPass = false;
  g_rt.fast = g_rt.fastSample = false;
  FastFlush();
  g_rt.passTs = -1;
  g_rt.countPass = -1;
  g_rt.countOnly = false;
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
// The IA prefilter's notes (early_shaders.h re-arm setters, render thread, DCS's context, outside our own hooks).
inline void NoteIb(ID3D11Buffer* b, DXGI_FORMAT f, UINT o) {
  g_rt.ibSet = b, g_rt.ibFmtSet = f, g_rt.ibOffSet = o, g_rt.ibKnown = true;
}
inline void NoteVb(UINT start, UINT n, ID3D11Buffer* const* b, const UINT* st, const UINT* o) {
  if (start > 0 || n == 0) return;  // slot 0 untouched
  if (!b || !st || !o) { g_rt.vbKnown = false; return; }
  g_rt.vbSet = b[0], g_rt.vbStrideSet = st[0], g_rt.vbOffSet = o[0], g_rt.vbKnown = true;
}
// True when the noted state proves the draw is not a billboard (Identify would refuse it).
std::atomic<uint64_t> c_prefiltered{0}, c_prefilteredSize{0};
// R2 (fable audit 2026-12-07, measure only): why a draw the prefilter passed on reaches IAGet* + GetDesc: a note
// missing (IB or VB slot 0 not set through the hooks since the pass began), a size not in the cache (unknown, expired or
// evicted by a colliding pointer), or both noted buffers known with the billboard's shape and size (a real candidate).
// Counted only with [D3D] BillboardPrefilterCache=1 (review 3: with the key at 0 nothing of R2 runs per draw).
std::atomic<uint64_t> c_passNoNote{0}, c_passNoSize{0}, c_passMatch{0};
inline bool PassedOn(bool sizeCache) {
  if (!g_rt.ibKnown || !g_rt.vbKnown) return CountRt(c_passNoNote), false;
  if (!sizeCache || !KnownSize(g_rt.ibSet, g_sizePass) || !KnownSize(g_rt.vbSet, g_sizePass)) return CountRt(c_passNoSize), false;
  return CountRt(c_passMatch), false;
}
// The prefilter's verdict on the notes, nothing counted (PrefilterRejects counts it; FastRejects is the same verdict
// asked piece by piece):
// kPfPass, or rejected by the noted form (format, stride, offset, no buffer) or by the size cache. sizeCache: the size
// cache is on (neither A/B key sets it off). Called with the prefilter on (BillboardVbSpreadTiming bit 2 clear).
enum PfVerdict : int { kPfPass = 0, kPfForm = 1, kPfSize = 2 };
inline int PrefilterVerdict(bool sizeCache) {
  if (g_rt.ibKnown && (!g_rt.ibSet || g_rt.ibFmtSet != DXGI_FORMAT_R32_UINT || g_rt.ibOffSet != 0)) return kPfForm;
  if (g_rt.vbKnown && (!g_rt.vbSet || g_rt.vbStrideSet != kVertexBytes || g_rt.vbOffSet != 0)) return kPfForm;
  // the size cache (one-way, above): a noted buffer whose last read size is not the billboard's
  if (sizeCache) {
    if (g_rt.ibKnown) {
      const UINT n = KnownSize(g_rt.ibSet, g_sizePass);
      if (IbSizeBad(n)) return kPfSize;
    }
    if (g_rt.vbKnown) {
      const UINT n = KnownSize(g_rt.vbSet, g_sizePass);
      if (VbSizeBad(n)) return kPfSize;
    }
  }
  return kPfPass;
}
inline bool PrefilterRejects() {
  if (g_prefilterOff.load(std::memory_order_relaxed)) return false;
  const bool sizeCache = SizeCacheOn();
  const int v = PrefilterVerdict(sizeCache);
  if (v == kPfSize) CountRt(c_prefilteredSize);
  if (v != kPfPass) return true;
  if (g_sizeAssoc) PassedOn(sizeCache);  // R2's reasons: key 1 only
  return false;
}
// BillboardFastReject (render thread, a parking pass): the same verdict as PrefilterVerdict(g_rt.fastSize) on the
// current notes, asked piece by piece. FastNoteIb / FastNoteVb run right after NoteIb / NoteVb and keep each buffer's
// form verdict; FastRejects answers from the two forms, and only when both are a billboard's from the size table.
inline void FastNoteIb() {
  g_rt.ibBad = g_rt.ibKnown && (!g_rt.ibSet || g_rt.ibFmtSet != DXGI_FORMAT_R32_UINT || g_rt.ibOffSet != 0);
}
inline void FastNoteVb() {
  g_rt.vbBad = g_rt.vbKnown && (!g_rt.vbSet || g_rt.vbStrideSet != kVertexBytes || g_rt.vbOffSet != 0);
}
// Both forms pass (a known note's pointer is not null): the sizes, looked up once per pointer and size generation.
inline bool FastSizeRejects() {
  if (g_rt.fastGen != g_sizeGen) g_rt.fastIb = g_rt.fastVb = nullptr, g_rt.fastGen = g_sizeGen;
  if (g_rt.ibKnown) {
    if (g_rt.fastIb != g_rt.ibSet) {
      const UINT n = KnownSize(g_rt.ibSet, g_sizePass);
      g_rt.fastIb = g_rt.ibSet, g_rt.fastIbBad = IbSizeBad(n);
      ++g_rt.fastLookups;
    }
    if (g_rt.fastIbBad) return true;
  }
  if (g_rt.vbKnown) {
    if (g_rt.fastVb != g_rt.vbSet) {
      const UINT n = KnownSize(g_rt.vbSet, g_sizePass);
      g_rt.fastVb = g_rt.vbSet, g_rt.fastVbBad = VbSizeBad(n);
      ++g_rt.fastLookups;
    }
    if (g_rt.fastVbBad) return true;
  }
  return false;
}
inline bool FastRejects() {
  ++g_rt.fastChecks;
  if (g_rt.ibBad || g_rt.vbBad) return true;
  return g_rt.fastSize && FastSizeRejects();
}
// What a parking pass saves cannot be seen while it parks (the draws go to d3d11 without us): every kFastSampleEvery-th
// frame its passes are left unparked and the draws the prefilter rejects in the hook are counted.
constexpr uint64_t kFastSampleEvery = 128;
inline bool FastSampleFrame(uint64_t frame) { return frame % kFastSampleEvery == 0; }
inline void FastSamplePass() {
  g_rt.fastSample = true;
  if (g_rt.fastSampleFrame != g_rt.frame) {
    g_rt.fastSampleFrame = g_rt.frame;
    CountRt(c_fastSampleFrames);
  }
}
std::atomic<uint64_t> c_preTicks{0}, c_preCalls{0};
// The worker's bases of the render thread's per-draw counters (TakeRt; small RT 2).
struct RtBases {
  uint64_t passNoNote = 0, passNoSize = 0, passMatch = 0;
  uint64_t prefiltered = 0, prefilteredSize = 0, preTicks = 0, preCalls = 0, drawsSeen = 0, drawsSpread = 0, drawsStock = 0, nearMiss = 0,
           flatSeen = 0, flatSpread = 0, flatStock = 0, flatIndirect = 0, indirect = 0;
  uint64_t fastChecks = 0, fastLookups = 0, fastParks = 0, fastUnparks = 0, fastPasses = 0, fastHooked = 0,
           fastSampleFrames = 0, fastSampled = 0;  // BillboardFastReject
};
RtBases g_rtBase;
// The prefilter line's counters dropped (a new window): their bases moved to their current values.
inline void DropPrefilter() {
  TakeRt(c_passNoNote, g_rtBase.passNoNote), TakeRt(c_passNoSize, g_rtBase.passNoSize), TakeRt(c_passMatch, g_rtBase.passMatch);
  TakeRt(c_prefiltered, g_rtBase.prefiltered), TakeRt(c_prefilteredSize, g_rtBase.prefilteredSize), TakeRt(c_preTicks, g_rtBase.preTicks), TakeRt(c_preCalls, g_rtBase.preCalls);
  TakeRt(c_fastChecks, g_rtBase.fastChecks), TakeRt(c_fastLookups, g_rtBase.fastLookups), TakeRt(c_fastParks, g_rtBase.fastParks);
  TakeRt(c_fastUnparks, g_rtBase.fastUnparks), TakeRt(c_fastPasses, g_rtBase.fastPasses), TakeRt(c_fastHooked, g_rtBase.fastHooked);
  TakeRt(c_fastSampleFrames, g_rtBase.fastSampleFrames), TakeRt(c_fastSampled, g_rtBase.fastSampled);
}
// BillboardFastReject's window line (pure: the tests). The cost side: draws the prefilter still rejected inside the draw
// hook (prefiltered; key 0: every rejected draw) and the verdicts asked outside it, of which size table lookups. The
// gain side: the hooked rejects avoided per frame, counted on the frames left unparked (FastSampleFrame; their draws are
// also in "negative checks in the hook"). Parked draws are not seen, so a key-1 window's indirect / prefiltered counts
// are only the draws that still took the hook.
struct FastCounts {
  uint64_t passes = 0, prefiltered = 0, hooked = 0, checks = 0, lookups = 0, parks = 0, unparks = 0, sampleFrames = 0, sampled = 0;
};
inline std::string FastRejectLine(int block, bool key, uint64_t frames, const FastCounts& n) {
  const double f = frames ? double(frames) : 1.0;
  char avoided[96] = "not counted (no frame left unparked)";
  if (n.sampleFrames)
    snprintf(avoided, sizeof(avoided), "%.1f/f (counted on %llu frames left unparked)",
             double(n.sampled) / double(n.sampleFrames), static_cast<unsigned long long>(n.sampleFrames));
  char b[640];
  snprintf(b, sizeof(b),
           "vb spread fast reject: block=%d [D3D] BillboardFastReject=%d | passes parking %.2f/f | negative checks in the "
           "hook %.1f/f (of which in parking passes %.1f/f) | checks outside it %.1f/f, size lookups %.1f/f | entry "
           "parked %.1f/f, hook back %.1f/f | hooked rejects avoided %s",
           block, key ? 1 : 0, double(n.passes) / f, double(n.prefiltered) / f, double(n.hooked) / f, double(n.checks) / f,
           double(n.lookups) / f, double(n.parks) / f, double(n.unparks) / f, avoided);
  return b;
}
bool DrawPreBody(Ctx* c, ID3D11Device* d);
// One line per window with the summary (worker): draws the prefilter passed on, DrawPre's CPU time (bit 3 only).
inline void LogPrefilter(uint64_t frames, int block) {
  const uint64_t pf = TakeRt(c_prefiltered, g_rtBase.prefiltered),
                 pfs = TakeRt(c_prefilteredSize, g_rtBase.prefilteredSize), tk = TakeRt(c_preTicks, g_rtBase.preTicks),
                 n = TakeRt(c_preCalls, g_rtBase.preCalls);
  const uint64_t nn = TakeRt(c_passNoNote, g_rtBase.passNoNote), ns = TakeRt(c_passNoSize, g_rtBase.passNoSize),
                 nm = TakeRt(c_passMatch, g_rtBase.passMatch);
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  const double us = f.QuadPart ? double(tk) * 1e6 / double(f.QuadPart) : 0.0;
  Log("vb spread prefilter: block=%d %s | prefiltered=%llu (%.1f/f) of which by size %llu (%.1f/f, cache %s) | DrawPre cpu %s us/f=%.1f (calls %llu)", block,
      g_prefilterOff.load() ? "OFF (old path)" : "on", static_cast<unsigned long long>(pf),
      frames ? double(pf) / double(frames) : 0.0, static_cast<unsigned long long>(pfs),
      frames ? double(pfs) / double(frames) : 0.0, g_sizeCacheOff.load() || g_sizeCacheLeanOff.load() ? "off" : "on", g_cpuCost.load() ? "measured" : "not measured",
      frames ? us / double(frames) : 0.0, static_cast<unsigned long long>(n));
  const double fr = frames ? double(frames) : 1.0;
  Log("vb spread prefilter passed on: block=%d | no note %.1f/f, size not cached %.1f/f, billboard shape and size %.1f/f "
      "(size cache %s)",
      block, double(nn) / fr, double(ns) / fr, double(nm) / fr,
      g_sizeAssoc ? "4-way" : "direct-mapped; reasons not counted with BillboardPrefilterCache=0");
  RtBases& rb = g_rtBase;
  FastCounts fc;
  fc.prefiltered = pf;
  fc.checks = TakeRt(c_fastChecks, rb.fastChecks), fc.lookups = TakeRt(c_fastLookups, rb.fastLookups);
  fc.parks = TakeRt(c_fastParks, rb.fastParks), fc.unparks = TakeRt(c_fastUnparks, rb.fastUnparks);
  fc.passes = TakeRt(c_fastPasses, rb.fastPasses), fc.hooked = TakeRt(c_fastHooked, rb.fastHooked);
  fc.sampleFrames = TakeRt(c_fastSampleFrames, rb.fastSampleFrames), fc.sampled = TakeRt(c_fastSampled, rb.fastSampled);
  const bool key = g_fastReject.load(std::memory_order_relaxed);
  if (key || fc.passes || fc.checks || fc.parks || fc.sampleFrames) Log("%s", FastRejectLine(block, key, frames, fc).c_str());
}
bool DrawPreTimed(Ctx* c, ID3D11Device* d);
bool DrawPre(Ctx* c, ID3D11Device* d) {
  if (srt2::Timing()) return DrawPreTimed(c, d);  // [D3D] SmallRt2Timing (measure only)
  if (!g_cpuCost.load(std::memory_order_relaxed)) return DrawPreBody(c, d);
  LARGE_INTEGER a, b;
  QueryPerformanceCounter(&a);
  const bool r = DrawPreBody(c, d);
  QueryPerformanceCounter(&b);
  CountRt(c_preTicks, static_cast<uint64_t>(b.QuadPart - a.QuadPart));
  CountRt(c_preCalls);
  return r;
}
// Small RT 2's scope (render thread): DrawPre's TSC ticks and calls, around the same body.
bool DrawPreTimed(Ctx* c, ID3D11Device* d) {
  const uint64_t t0 = __rdtsc();
  bool r;
  if (!g_cpuCost.load(std::memory_order_relaxed)) {
    r = DrawPreBody(c, d);
  } else {
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    r = DrawPreBody(c, d);
    QueryPerformanceCounter(&b);
    CountRt(c_preTicks, static_cast<uint64_t>(b.QuadPart - a.QuadPart));
    CountRt(c_preCalls);
  }
  srt2::Bump(srt2::g_vbTicks, __rdtsc() - t0);
  srt2::Bump(srt2::g_vbCalls);
  return r;
}
bool DrawPreBody(Ctx* c, ID3D11Device* d) {
  g_rt.pending = g_rt.restore = false;
  g_rt.drawTs = -1;
  if (!g_rt.inPass || g_disabled.load(std::memory_order_relaxed)) return false;
  // rt_measure.h (measure only): the draw counted, its InstanceCount copied on sampled frames; DCS's state untouched
  if (g_rt.countPass >= 0) rtm::indempty::OnDraw(c, d, g_rt.dcsArgs, g_rt.dcsArgsOff, g_rt.countPass);
  if (g_rt.countOnly) return false;
  if (PrefilterRejects()) {
    CountRt(g_rt.passKind == kPairFlat ? c_flatIndirect : c_indirect);
    ++g_rt.passIndirect;
    CountRt(c_prefiltered);
    if (g_rt.fast) CountRt(c_fastHooked);  // BillboardFastReject: a reject that still took the hook
    if (g_rt.fastSample) CountRt(c_fastSampled);  // ... one of a frame left unparked: what parking avoids
    return false;
  }
  DrawIa ia;
  ID3D11Buffer* ib = nullptr;
  c->IAGetIndexBuffer(&ib, &ia.ibFmt, &ia.ibOff);
  if (ib) {
    D3D11_BUFFER_DESC bd{};
    ib->GetDesc(&bd);
    ia.ib = true;
    ia.ibBytes = bd.ByteWidth;
    NoteSize(ib, bd.ByteWidth, g_sizePass);
  }
  ID3D11Buffer* vb = nullptr;
  D3D11_USAGE vbUsage = D3D11_USAGE_DEFAULT;
  c->IAGetVertexBuffers(0, 1, &vb, &ia.vbStride, &ia.vbOff);
  if (vb) {
    D3D11_BUFFER_DESC bd{};
    vb->GetDesc(&bd);
    ia.vb = true;
    ia.vbBytes = bd.ByteWidth;
    NoteSize(vb, bd.ByteWidth, g_sizePass);
    vbUsage = bd.Usage;
  }
  c->IAGetPrimitiveTopology(&ia.topo);
  const Match m = Identify(ia, g_rt.passKind == kPairGBuffer && g_small.load(std::memory_order_relaxed));
  const bool flatPass = g_rt.passKind == kPairFlat;
  CountRt(flatPass ? c_flatIndirect : c_indirect);
  ++g_rt.passIndirect;
  LogIa(ia, m);
  if (m != kMatch) {
    if (NearMiss(ia)) CountRt(c_nearMiss);
    if (ib) ib->Release();
    if (vb) vb->Release();
    return false;
  }
  CountRt(flatPass ? c_flatSeen : c_drawsSeen);
  g_rt.dcsVb = vb;  // the reference IAGetVertexBuffers took: kept until Post
  g_rt.dcsStride = ia.vbStride;
  g_rt.dcsOff = ia.vbOff;
  g_rt.pending = true;
  g_rt.argsOverride = nullptr;
  // packing first (bb_pack.h): its VB is laid out at the spread stride. restore is set before it is asked, so that a
  // fault inside it still puts DCS's slot-0 binding back (DrawAbort / Post).
  g_rt.restore = g_rt.packK > 0;
  if (g_rt.packK > 0 && g_rt.stride > 0 && vbUsage == D3D11_USAGE_IMMUTABLE &&  // R8 #1: packed copies come from the VB too
      bbpk::DrawPre(c, d, g_rt.packK, static_cast<UINT>(g_rt.stride), g_rt.frame, vb, ia.vbStride, ia.vbOff, ib, ia.ibFmt,
                    ia.ibOff, g_rt.dcsArgs, g_rt.dcsArgsOff, &g_rt.argsOverride, &g_rt.argsOffset, flatPass, ia.vbBytes / kVertexBytes,
                    ia.ibBytes / 4)) {
    // packed: DCS's slot-0 binding back in Post (bb_pack.h's DrawPost puts VS and IB back first)
  } else if (g_rt.stride > 0 && !FlatSpreadAllowed(g_rt.passKind, vbUsage)) {
    // a VB DCS may update within the frame: DCS's own binding, no copy made or refreshed (REVIEW_R7 #4, R8 #1)
    g_rt.restore = false;
    CountRt(flatPass ? c_flatStock : c_drawsStock);  // R9 #3: the counters add up
    if (!g_flatMutableLogged) {
      g_flatMutableLogged = true;
      Note("vb spread: billboard VB %p has usage %d (not IMMUTABLE): left on DCS's own binding (logged once)",
           static_cast<void*>(vb), static_cast<int>(vbUsage));
    }
  } else if (g_rt.stride > 0) {
    g_rt.restore = false;
    Entry* e = GetCopy(c, d, vb, static_cast<UINT>(g_rt.stride), ib);
    if (e && e->ours) {
      ID3D11Buffer* ours = e->ours;
      const UINT s = e->stride, o = 0;
      c->IASetVertexBuffers(0, 1, &ours, &s, &o);
      g_rt.restore = true;
      CountRt(flatPass ? c_flatSpread : c_drawsSpread);
    } else {
      CountRt(flatPass ? c_flatStock : c_drawsStock);
    }
  } else {
    g_rt.restore = false;
    CountRt(flatPass ? c_flatStock : c_drawsStock);
  }
  if (ib) ib->Release();
  if ((g_rt.timing & 34) == 34) g_rt.drawTs = Stamp(c, d);
  if (g_rt.passKind == kPairGBuffer && tcull::g_on.load(std::memory_order_relaxed))  // the observer sets no state, the lever our lists and arguments
    tcull::OnTree(c, d, vb, g_rt.dcsArgs, g_rt.dcsArgsOff, g_rt.argsOverride != nullptr && g_rt.packK == 16);
  if ((g_rt.timing & 34) == 2) g_rt.drawTs = Stamp(c, d);  // last before DCS's draw
  return true;
}
// After DCS's draw (early_shaders.h Post): the draw's end timestamp, DCS's slot-0 binding put back.
void DrawPost(Ctx* c, ID3D11Device* d) {
  if (!g_rt.pending) return;
  g_rt.pending = false;
  if (tcull::g_cut) tcull::Trip(5);
  const bool around = (g_rt.timing & 32) != 0;
  const auto end = [&] {
    if (g_rt.drawTs >= 0) AddPair(g_rt.drawTs, Stamp(c, d), g_rt.passKind == kPairFlat ? kPairFlatDraw : kPairDraw);
    g_rt.drawTs = -1;
  };
  if (!around) end();
  g_rt.argsOverride = nullptr;
  if (tcull::g_cut) tcull::DrawPost(c);  // a culled draw: DCS's lists back
  if (around) end();
  bbpk::DrawPost(c);  // a packed draw: DCS's VS and IB back
  if (g_rt.restore) {
    ID3D11Buffer* b = g_rt.dcsVb;
    const UINT s = g_rt.dcsStride, o = g_rt.dcsOff;
    c->IASetVertexBuffers(0, 1, &b, &s, &o);
    g_rt.restore = false;
  }
  if (g_rt.dcsVb) g_rt.dcsVb->Release();
  g_rt.dcsVb = nullptr;
}

// A fault in DrawPre (early_shaders.h Pre's handler, its own SEH frame, before DCS's draw): DCS's own state for the
// draw about to run (bb_pack.h's replay or swap undone, DCS's slot-0 binding, DCS's argument buffer), nothing pending.
void DrawAbort(Ctx* c) {
  g_rt.argsOverride = nullptr;
  if (tcull::g_cut) tcull::CutAbort(c);
  bbpk::Abort(c);
  if (g_rt.restore && g_rt.dcsVb) {
    ID3D11Buffer* b = g_rt.dcsVb;
    const UINT s = g_rt.dcsStride, o = g_rt.dcsOff;
    c->IASetVertexBuffers(0, 1, &b, &s, &o);
  }
  g_rt.restore = false;
  g_rt.pending = false;
  g_rt.drawTs = -1;
  if (g_rt.dcsVb) g_rt.dcsVb->Release();
  g_rt.dcsVb = nullptr;
}

// A fault in DrawPost: what it had not put back yet, the culled batch's second draw with it.
void PostAbort(Ctx* c) {
  if (tcull::g_cut) tcull::DrawPost(c);
  DrawAbort(c);
}

// Shutdown (worker, after early_shaders.h took its hooks and callback out): every object released.
void ReleaseAll() {
  ReleaseCache();
  bbpk::ReleaseAll();
  tcull::ReleaseAll();
  rtm::indempty::ReleaseAll();
  eolive::ReleaseAll();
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
  uint32_t timePasses = 0;
  int timing = 0;
  int timingHi = 0;  // BillboardVbSpreadTiming bits 2-4 (prefilter A/B, CPU cost, size cache A/B)
  int block = 0;
  int logSec = kLogSecDefault;
  int lastKey = 0;
  int packK = 0;        // as applied
  bool packFlat = false;  // BillboardPack + 256 as applied (k16flat)
  int packWant = 0;     // the key's K with the spread key on (the status line; 0 = the option off or the spread off)
  bool packFlatWant = false;  // the key asks for the flat pass too (+ 256) with packWant > 0 (the status line)
  int lastPackKey = 0;
  bool packNoSpreadLogged = false;
  bool fastReject = false;  // [D3D] BillboardFastReject as applied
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
  w.timePasses = g_w.timePasses;
  w.timing = g_w.timing;
  w.block = g_w.block;
  w.packK = g_w.packK;
  w.packFlat = g_w.packFlat;
  bbpk::TakeWindow(w);
  auto take = [](std::atomic<uint64_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
  w.frames = take(c_frames), w.passesArmed = take(c_passesArmed), w.passesRefused = take(c_passesRefused);
  // small RT 2: the render thread's per-draw counters as differences (TakeRt), the others taken as before
  RtBases& rb = g_rtBase;
  w.drawsSeen = TakeRt(c_drawsSeen, rb.drawsSeen), w.drawsSpread = TakeRt(c_drawsSpread, rb.drawsSpread);
  w.drawsStock = TakeRt(c_drawsStock, rb.drawsStock);
  w.nearMiss = TakeRt(c_nearMiss, rb.nearMiss), w.copies = take(c_copies), w.recopies = take(c_recopies);
  w.failures = take(c_failures), w.capped = take(c_capped);
  w.gpuFrames = take(c_gpuFrames), w.gpuDropped = take(c_gpuDropped), w.gpuDisjoint = take(c_gpuDisjoint);
  w.gbMs = double(take(c_gbNs)) / 1e6, w.cascMs = double(take(c_cascNs)) / 1e6, w.drawMs = double(take(c_drawNs)) / 1e6;
  w.gbN = take(c_gbN), w.cascN = take(c_cascN), w.drawN = take(c_drawN);
  w.prepMs = double(take(c_prepNs)) / 1e6, w.prepN = take(c_prepN);
  w.prepFlatMs = double(take(c_prepFlatNs)) / 1e6, w.prepFlatN = take(c_prepFlatN);
  w.flatPasses = take(c_flatPasses), w.flatSeen = TakeRt(c_flatSeen, rb.flatSeen);
  w.flatSpread = TakeRt(c_flatSpread, rb.flatSpread);
  w.flatStock = TakeRt(c_flatStock, rb.flatStock), w.flatIndirect = TakeRt(c_flatIndirect, rb.flatIndirect);
  w.flatMs = double(take(c_flatNs)) / 1e6, w.flatN = take(c_flatN);
  w.flatDrawMs = double(take(c_flatDrawNs)) / 1e6, w.flatDrawN = take(c_flatDrawN);
  w.sources = g_sources.load(), w.sourcesMutable = g_sourcesMutable.load();
  w.verifyOk = g_verifyOk.load(), w.verifyFail = g_verifyFail.load(), w.verifyPending = g_verifyPending.load();
  w.armLost = armLost - g_w.armLost0;
  g_w.armLost0 = armLost;
  w.indirect = TakeRt(c_indirect, rb.indirect), w.rpFull = take(c_rpFull), w.rpPartial = take(c_rpPartial);
  const uint64_t rr = g_rpRearmsTotal.load(), rh = g_rpHeldTotal.load();
  w.rpRearms = rr - g_w.rpRearms0, w.rpHeld = rh - g_w.rpHeld0;
  g_w.rpRearms0 = rr, g_w.rpHeld0 = rh;
  return w;
}

// early_shaders.h's arms-lost total (set by its Tick before WorkerLog; read by Configure for the partial window).
std::atomic<uint64_t> g_armLostTotal{0};
// Every second from the worker (worker.inc TickEngineParts). strideKey: [D3D] BillboardVbSpread as applied (0 under
// the kill switch); block: [D3D] BillboardVbSpreadBlock (a tag the A/B runner writes with each block); packKey: [D3D]
// BillboardPack as applied (0 under the kill switch; bb_pack.h; acts only with the spread on). A change of the stride,
// passes, timing, packing or block ends the current window first (its line, marked partial, under the old setting).
// timePasses: [D3D] BillboardVbSpreadTimePasses (measure only, acts with a timing bit).
// fastReject: [D3D] BillboardFastReject as applied (false under the kill switch); a change ends the window too.
void Configure(int strideKey, uint32_t passes, int timing, int logSec, int block, int packKey = 0, uint32_t timePasses = 0,
               bool fastReject = false) {
  if (PackKFromKey(packKey) < 0 && packKey != g_w.lastPackKey)
    Log("bb pack: [D3D] BillboardPack=%d refused (0, or 1, 2, 4, 8, 16, 32, each + 256 for the flat shadow pass too): taken "
        "as 0", packKey);
  g_w.lastPackKey = packKey;
  int stride = StrideFromKey(strideKey);
  if (stride < 0) {
    if (strideKey != g_w.lastKey)
      Log("vb spread: [D3D] BillboardVbSpread=%d refused (0, or a multiple of 4 from 72 to %d): taken as 0", strideKey,
          kMaxStride);
    stride = 0;
  }
  g_w.lastKey = strideKey;
  g_w.logSec = (std::max)(2, (std::min)(3600, logSec));
  passes &= kPassMask;
  timePasses &= kPassMask;
  const int timingHi = timing & 28;
  timing &= (timing & 2) ? 35 : 3;  // bit 5 says what bit 1 takes in
  // packing: only with the spread on (the stride as applied), never latched off; the K's candidates are built once
  // off the render thread (bb_pack.h OnConfigure: nothing when built)
  const int packWant = PackKFromKey(packKey) > 0 && stride > 0 ? PackKFromKey(packKey) : 0;
  if (PackKFromKey(packKey) > 0 && stride <= 0 && !g_w.packNoSpreadLogged) {
    g_w.packNoSpreadLogged = true;
    Log("bb pack: [D3D] BillboardPack=%d not applied: it needs [D3D] BillboardVbSpread (Faster distant trees) on", packKey);
  }
  if (stride > 0) g_w.packNoSpreadLogged = false;
  g_w.packWant = packWant;
  int packK = PackKApplied(packKey, stride, g_disabled.load() || bbpk::Off());
  if (g_disabled.load()) stride = 0, timing = 0, packK = 0;
  // k16flat: the flat set is read and built only with the bit, and only on an adapter it was proven on (NVIDIA,
  // bbpk::FlatAllowed: refused elsewhere, logged once; REVIEW_R10 #2)
  g_w.packFlatWant = packWant > 0 && PackFlatFromKey(packKey);
  const bool packFlat = packK > 0 && PackFlatFromKey(packKey) && bbpk::FlatAllowed();
  if (packK > 0) bbpk::OnConfigure(packK, packFlat);
  // drift: the kill switch zeroed g_stride / g_packK directly (engine.inc SetEngineOff) and was turned back on within
  // one worker tick: the applied keys did not change, the live values did; written again (REVIEW_R1 #11).
  const bool drift = g_w.configured && (g_stride.load() != g_w.stride || g_packK.load() != g_w.packK);
  const bool changed = !g_w.configured || drift || stride != g_w.stride || passes != g_w.passes || timing != g_w.timing ||
                       block != g_w.block || packK != g_w.packK || timePasses != g_w.timePasses || packFlat != g_w.packFlat ||
                       timingHi != g_w.timingHi || fastReject != g_w.fastReject;
  if (!changed) return;
  const bool wasOn = g_w.configured && (g_w.stride > 0 || g_w.timing || g_w.packK > 0);
  const ULONGLONG now = GetTickCount64();
  if (wasOn && g_w.windowStart) {  // the old setting's last (partial) window
    const Window w = TakeWindow((now - g_w.windowStart) / 1000.0, true, g_armLostTotal.load());
    if (w.frames || w.drawsSeen) Log("%s", SummaryLine(w).c_str()), LogPrefilter(w.frames, w.block);
  }
  // (the cache is keyed by source and stride: copies at another stride stay until a mission event or Shutdown)
  const bool settingMoved = !g_w.configured || stride != g_w.stride || passes != g_w.passes || timing != g_w.timing ||
                            packK != g_w.packK || timePasses != g_w.timePasses || packFlat != g_w.packFlat;
  g_w.configured = true;
  g_w.stride = stride, g_w.passes = passes, g_w.timing = timing, g_w.block = block, g_w.packK = packK;
  g_w.timingHi = timingHi;
  g_prefilterOff = (timingHi & 4) != 0;  // after the old window's lines
  g_sizeCacheOff = (timingHi & 16) != 0;
  g_cpuCost = (timingHi & 8) != 0;
  if (fastReject != g_w.fastReject || fastReject != g_fastReject.load())
    Log("vb spread fast reject: [D3D] BillboardFastReject=%d (%s); a new window starts", fastReject ? 1 : 0,
        fastReject ? "draws the prefilter rejects go to d3d11 without the draw hook, in passes armed for the spread alone"
                   : "every indirect draw of a selected pass takes the draw hook");
  g_w.fastReject = fastReject;
  g_fastReject = fastReject;
  g_w.timePasses = timePasses;
  g_w.packFlat = packFlat;
  g_window.fetch_add(1);  // GPU frames still in flight belong to the old setting: dropped
  g_passes = passes;
  g_timePasses = timePasses;
  g_timing = timing;
  g_packFlat = packFlat;
  g_packK = packK;
  g_stride = stride;
  TakeWindow(0, false, g_armLostTotal.load());  // what the render thread counted under the old setting
  DropPrefilter();
  g_w.windowStart = now;
  if (stride > 0 || timing || wasOn)
  {
    char timeOnly[48] = "";  // only when set: the line is otherwise the one it always was
    if (timePasses) snprintf(timeOnly, sizeof(timeOnly), ", time-only passes 0x%x", timePasses);
    Log("vb spread: block %d: [D3D] BillboardVbSpread=%d (%s), BillboardPack=%d (%s), passes 0x%x (%s%s%s)%s, timing %d "
        "(%s%s); a new window starts%s",
        block, stride, stride ? "billboard VB rebound to a spread copy" : "DCS's own binding", packK,
        packK ? (packFlat ? "K billboards per instance in the G-buffer passes and the flat shadow pass where the VS is identified"
                          : "K billboards per instance in the G-buffer passes where the VS is identified")
              : "no packing", passes,
        (passes & 1u) ? "G-buffer" : "", (passes & 2u) ? " cascades" : "", (passes & 4u) ? " flat shadows" : "",
        timeOnly, timing, (timing & 1) ? "pass GPU ms" : "", (timing & 32) ? " billboard draw GPU ms, the trees' cull in it" : (timing & 2) ? " billboard draw GPU ms" : "",
        settingMoved ? "" : " (same setting, new block)");
  }
}
constexpr char kWrappedText[] = "partial (another program wraps DCS's graphics; trees draw as usual)";
// The status line DCS Control's Engine page reads ("billboard spread status: ..."; EngineOptimizations.StatusParts),
// written when it changes. Pure (the tests' reference): stride as applied, the fault latch, read-back FAILs so far.
inline const char* StatusText(int stride, bool disabled, uint64_t verifyFail, bool wrapped = false) {
  if (disabled) return "off (safety: a fault in its draw hook; DCS draws the trees as usual)";
  if (stride <= 0) return "disabled";
  if (wrapped) return kWrappedText;
  if (verifyFail) return "partial (a copy differed from DCS's buffer and is not used; those trees draw as usual)";
  return "on";
}
PartStatus g_status{"billboard spread"};
// The render thread's notes and, every [D3D] BillboardVbSpreadLogSec seconds, the window's line (worker, inside
// early_shaders.h Tick).
void WorkerLog() {
  static bool wrapped = false;  // the last window with passes: every one refused (a D3D wrapper's context, ReShade)
  g_status.Set(StatusText(g_w.stride, g_disabled.load(), g_verifyFail.load(), wrapped));
  bbpk::WorkerStatus(g_w.packWant, g_w.packFlatWant, wrapped);  // the pack build thread's lines, its latch and status line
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
  if (!(g_w.stride > 0 || g_w.timing || g_w.packK > 0)) {
    g_w.windowStart = now;
    TakeWindow(0, false, lost);  // counters of an off window dropped
    DropPrefilter();
    return;
  }
  if (now - g_w.windowStart >= static_cast<ULONGLONG>(g_w.logSec) * 1000) {
    const Window w = TakeWindow((now - g_w.windowStart) / 1000.0, false, lost);
    g_w.windowStart = now;
    if (w.passesArmed || w.passesRefused) wrapped = !w.passesArmed;
    if (w.frames || w.drawsSeen) Log("%s", SummaryLine(w).c_str()), LogPrefilter(w.frames, w.block);
  }
}

}  // namespace vbsp
