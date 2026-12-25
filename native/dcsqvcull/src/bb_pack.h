// Billboard packing / merge-instancing ("Packed distant trees" on the Engine page; geometry-2026-12-02 K16). [D3D]
// BillboardPack: 0 = nothing installed, nothing changed (the module default); DCS Control writes 272 with the option on
// (K16 in the G-buffer passes and in the flat shadow pass, since 2026-12-06; 16 to a payload without flat packing, see
// kFlatContract) and 0 with it off. It rides on the billboard VB spread (vb_spread.h, "Faster distant trees") and acts only while the
// spread is on ([D3D] BillboardVbSpread > 0): with the spread off the key is not applied (logged once). Live (re-read
// every second), under the kill switch and the engine's fault latch.
//
// Live A/B (2026-12-03, run 20261203-0607, v3, on top of the spread at 256): F-4E ramp G-buffer GPU time per frame
// F1 -0.39 ms, F2 -0.23 ms; low flight F2 -0.30 ms, F1 -0.09 ms; 79-98 % of the candidate billboard draws packed;
// argument checks OK, no anomaly, meshes verified.
//
// Safety (release): every packed draw needs (1) DCS's VS identified by stream-output byte compare on DCS's own draw,
// (2) its packed mesh read back and equal to DCS's bytes, (3) its argument record converted by this pass execution.
// The argument read-back check (the first kArgsChecks packed draws per K, then one every kArgsCheckEvery frames) and
// the anomaly counter (read about once a second) latch packing off for the session on a FAIL / any anomaly (g_off:
// DCS's own draw from then on, the spread unchanged); so does a fault in the build thread or in the draw hook (the
// latter also latches the spread, vb_spread.h). A speedtree pixel shader in the cache that reads SV_PrimitiveID (the
// packed primitive ids differ) refuses packing for the session. The caches are read from every folder DCS loads
// shaders from (CacheDirs, (c) below); a read that found no speedtree shader is repeated at the next mission event,
// which finds one only if DCS compiled one meanwhile (a shader mod): on a stock install the maps' shipped caches hold
// them from the start.
//
// Finding (artifacts\geometry-2026-12-02\bench\K1P.md section 3, RESULTS 20261203-000653, measured on the 5090 with
// DCS's own speedtree5.1 G-buffer VS / PS): after the VB spread (vb_spread.h) the SpeedTree billboard draws still pay a
// per-instance front-end cost (one 10-vertex instance per warp). Drawing K billboards per instance (K copies of the 10
// vertices, 18K indices, ceil(N/K) instances, the VS reading id = SV_InstanceID*K + SV_VertexID/10) is another -40 %
// of the billboard time in the bench at K16 (0.74 against 1.25 ms per frame), byte-identical depth + 6 targets.
//
// What this does, at a billboard draw vb_spread.h identified (IB R32 72 B, VB 720 B stride 72) in a selected pass,
// when [D3D] BillboardPack = K (1, 2, 4, 8, 16 or 32; 8 / 16 are the measured ones):
//  (a) mesh: our VB with K copies of DCS's 10 vertices, each vertex's 72 bytes at (10j + i) x stride (the spread
//      layout: stride = [D3D] BillboardVbSpread when set, else 256), filled by CopySubresourceRegion from DCS's VB
//      (GPU-ordered); our IB with 18K indices, index t of copy j = DCS's index t + 10j (DCS's IB read back once, every
//      index < 10 checked). Keyed by DCS's VB, IB, K and stride (AddRef on DCS's buffers), dropped at a mission event.
//      The packed VB is read back once and compared with DCS's bytes at every slot (verify OK / FAIL).
//  (b) arguments: DCS's 20 argument bytes (GPU-written by its fill chain) are copied into a ring slot of ours, and a
//      one-thread compute shader writes our arguments from them in another ring slot: IndexCountPerInstance 18K,
//      InstanceCount ceil(N/K), StartIndexLocation 0, BaseVertexLocation 0, StartInstanceLocation copied (PackArgs is
//      the same rule on the CPU). DCS arguments the packed draw cannot reproduce (index count other than 18 or 0, a
//      start index or base vertex other than 0) give an empty draw and count an anomaly (read back every window).
//      The first kArgsChecks packed draws read both slots back and compare ours with PackArgs(DCS's) (OK / FAIL).
//  (c) vertex shader: DCS's speedtree VS objects exist before this payload loads (R45: no bytecode in memory), so the
//      candidates come from DCS's shader caches (read-only; every VS blob of a speedtree*.fx file that is not a shadow
//      file, duplicates by DXBC checksum dropped across all folders), *.meta2 in, in this order: Saved Games\DCS\
//      metashaders2 (what DCS compiled itself), <install>\Mods\terrains\<map>\misc\metacache\base (the precompiled
//      caches DCS ships with every map and loads its terrain shaders from, trees included: on a stock install DCS
//      never writes those to Saved Games; before 2026-12-11 only Saved Games was read, so packing engaged only where
//      a shader mod such as ATMOSX made DCS recompile them), and Saved Games\DCS\Mods\terrains\<map>\misc\metacache\
//      base (third-party maps). [D3D] BillboardPackShippedOnly=1 (dev, default 0) skips the first folder: a stock
//      install's view on a PC whose Saved Games cache is full. Every candidate, from any folder, is still only a
//      candidate: it is used only once the byte compare below proves it on DCS's own draw. Each candidate is patched exactly
//      as the bench does (PatchInstanceId: SV_VertexID declared (already in DCS's input signature at v0, unused), one
//      temp r = imad(SV_InstanceID, K, udiv(SV_VertexID, 10)), every read of SV_InstanceID (v1) replaced by r, DXBC
//      checksum recomputed) and created per K. A DCS VS object met at a billboard draw is IDENTIFIED BY OUTPUT on that
//      very draw's state: the draw is replayed for kProbeM instances into stream output twice, once stock (DCS's VS,
//      DCS's VB / IB) and once packed (the candidate's patched VS, our VB / IB, kProbeM / K instances), with a
//      pass-through GS made from the candidate's output signature and no rasterized stream (nothing is drawn). A
//      candidate is DCS's when both wrote 6 x kProbeM triangles and every streamed byte is equal: that is also the
//      proof that the packed draw reproduces DCS's vertices in DCS's primitive order for those instances. Batches of
//      kProbeBatch candidates, one batch in flight, read back without waiting. No candidate equal: that VS stays stock.
//      DCS's cache holds variants that agree on most trees (with and without the sway in the motion vectors: the same
//      for a card, not for a grass mesh), so one draw is not enough: EVERY candidate is compared, those still equal are
//      compared again on other draws, and DCS draws itself until one is left (2026-12-17; until 0.7.6 the first equal
//      candidate in list order was taken). Builds of one source whose instructions are the same (CodeKey: vs_4_1 and
//      vs_5_0) are one candidate here. A candidate that lacks an output DCS's shader is seen to write is out as well:
//      the streams hold a candidate's own outputs only. A draw whose trees are all collapsed proves nothing. DCS draws
//      some lists empty for minutes (its count 0: Iraq's second grass shader on the ramp, 2026-12-17, never had a tree
//      in 64 rounds and stayed DCS's): after a round without a tree the next one is replayed with DCS's count view
//      swapped, for the replay only, for one of DCS's format and size holding kProbeM, so DCS's shader and the
//      candidate both read the first kProbeM entries of DCS's own list (CountsSlot finds the view from the candidate's
//      resource names); then a plain round again. A raised round only drops candidates: the one left is taken after
//      three of DCS's own draws with trees, as before.
//  (d) the draw: DCS's VS, IB and slot-0 VB swapped for ours, DCS's argument buffer / offset replaced by our slot
//      (early_shaders.h E_DrawIdxInd), everything of DCS's put back right after the draw.
//
// Exactness: the instance list, its order and every other input are DCS's; instance j*K + c of the packed draw is
// DCS's instance j*K + c (same vertex bytes, same id); primitives come in the same order (instance by instance, then
// DCS's index order); tail ids (>= N, up to ceil(N/K)K - 1) are collapsed to w = 0 by DCS's VS itself (its compare
// with `counts`, R38R1; the bench verified it), so they never cover a sample. The pixel shader sees the same inputs
// unless it reads SV_PrimitiveID (packed primitive ids run to 6K - 1): the cache scan counts speedtree pixel shaders
// that read it (logged). Image check: HoldPose dumps OFF / ON / OFF (RUNBOOK).
//
// Flat shadows (k16flat, 2026-12-06; artifacts\rt-audit-2026-12-05\K16_FLAT.md; B_TREES_TERRAIN lever L4): [D3D]
// BillboardPack + 256 (kPackFlatBit; 272 = K16 in the G-buffer passes AND in SimpleFlatShadowPass) packs the flat
// shadow pass's billboard draws too. The app's default since 2026-12-06 (272; live A/B flat_ms F-4E Germany cockpit
// -0.165 ms, F-14B cockpit -0.156 ms, 4/4 pairs each, RTX 5090); without the bit nothing below is read, created or
// armed. NVIDIA adapters only (vendor 0x10DE, FlatVendorAllowed): the tail collapse below is proven on WARP and the
// RTX 5090, not on AMD / Intel; elsewhere the bit is refused (logged once, status line) and the G-buffer packing stays.
// Why the G-buffer set excludes the shadow files: their VS draws another pass (and the
// cascades were never measured); nothing in the shadow VS stops the patch. DCS's flat VS (speedtree5.1.shadows.fx,
// a7697f1f on 2.9.31) has the G-buffer VS's layout: SV_VertexID declared in the signature at v0 and never read,
// SV_InstanceID at v1 read twice (the list index and the compare with `counts`). The patch adds two integer
// instructions (udiv, imad) before DCS's first one and renames v1 to the new temp; no float instruction is added,
// removed or reordered. The flat set is a second candidate list (g_fcands), read from the speedtree *shadow* cache files
// only while the bit is wanted, identified by the same stream-output byte compare on DCS's own flat draw, and only
// against flat-pass VS objects (a G-buffer VS never probes a shadow candidate, nor the other way round). The packed draw
// is the same swap; only IMMUTABLE VBs (the spread's rule in the flat pass, REVIEW_R7 #4). A shadow pixel shader that
// reads SV_PrimitiveID refuses the flat set for the session (G-buffer packing unaffected; 2.9.31: none). Tail ids in
// the flat VS: the compare with `counts` zeroes the instance basis, so the vertices of a tail billboard all land on one
// point (the light-facing card's on a NaN point, 0 / 0 of its normalisation): zero-area or discarded triangles, no
// sample covered. WARP proves the flat draw byte-identical (bb_pack_flat_test.h, DCS's own flat VS / PS when this PC
// has the cache); the real GPU's driver compiles the patched VS itself, so QV_BBPK_FLAT_PERF=1 (quiet lock) repeats the
// byte compare on the GPU (PASS on the RTX 5090 up to N 40001, tails included). The argument check has its own budget
// and counters in the flat pass (ArgsCheck.flat; " flat" in its log line), so the flat draws are checked even when the
// G-buffer passes used the shared budget first.
//
// Counters and the summary: appended to vb_spread.h's window line (" | pack K=..."), notes via vbsp::Note.
// Included once from main.cpp (main/features.inc) after dxbc_container.h (uses vbsp, eshd, pep, chainfast, Log, g_dir).
#pragma once

namespace bbpk {

// ===========================================================================
// Pure parts (unit-tested)
// ===========================================================================
constexpr UINT kIdx = 18;          // indices per billboard (cap_ib_1060.bin)
constexpr UINT kVtx = 10;          // vertices per billboard
constexpr UINT kVBytes = 72;       // vertex bytes
constexpr UINT kDefaultStride = 256;  // packed VB stride when [D3D] BillboardVbSpread is 0 (K1P: 256 spreads the fetch)
constexpr UINT kProbeM = 64;       // instances per identification replay (a multiple of every accepted K)
constexpr int kProbeBatch = 32;    // candidates per replay batch (79 on 2.9.31 + ATMOSX: 3 batches)
constexpr int kProofs = 3;           // draws with trees the one left has to match (DCS's own may not be in the cache)
constexpr int kTieRounds = 64;       // rounds at full pace while several candidates are equal; then one per kTieSlow
constexpr uint64_t kTieFrames = 10;  // frames after which a draw may be compared on again
constexpr uint64_t kTieSlow = 60;
constexpr int kSlots = 1024;       // argument ring slots (68 billboard draws per frame in F1)
constexpr int kMaxEnt = 256;       // billboard argument records converted by one dispatch (one pass execution)
constexpr int kMirrors = 4;        // DCS argument buffers one dispatch reads (c_f1: one, InstanceManager2's)
constexpr UINT kMaxMirrorBytes = 1u << 20;  // a larger DCS argument buffer is not mirrored (its draws stay unpacked)
constexpr int kArgsChecks = 8;     // packed draws whose arguments are read back first, per K
constexpr uint64_t kArgsCheckEvery = 300;  // then one packed draw every this many frames

// [D3D] BillboardPack: 0 off; 1, 2, 4, 8, 16, 32 (powers of two: kProbeM stays a multiple); else -1 (refused).
inline int KFromKey(int key) { return vbsp::PackKFromKey(key); }
inline int KIndex(int k) {
  switch (k) {
    case 1: return 0;
    case 2: return 1;
    case 4: return 2;
    case 8: return 3;
    case 16: return 4;
    case 32: return 5;
    default: return -1;
  }
}
constexpr int kKs = 6;
constexpr int kAppK = 16;  // the K DCS Control writes with the option on (measured live: K16; with the flat bit: 272)

// Why packing latched itself off for the session (g_off; status line).
enum OffReason : int { kOffNone = 0, kOffFault = 1, kOffArgs = 2, kOffAnomaly = 3, kOffPrimId = 4 };
// The status line DCS Control's Engine page reads ("billboard pack status: ..."; EngineOptimizations.StatusParts),
// written when it changes. Pure (the tests' reference). wantK: the K configured with the spread on (0: the option off
// or the spread off); disabled: vb_spread.h's fault latch; off: g_off; scanned / cands: the cache scan; meshFail: packed
// meshes whose read-back differed (those draws stay stock).
inline const char* StatusText(int wantK, bool disabled, int off, bool scanned, int cands, uint64_t meshFail) {
  if (wantK <= 0) return "disabled";
  if (disabled || off == kOffFault) return "off (safety: a fault in its draw hook or build thread; DCS draws the trees as usual)";
  if (off == kOffArgs) return "off (safety: an argument check differed from DCS's draw; DCS draws the trees as usual)";
  if (off == kOffAnomaly)
    return "off (safety: DCS drew a tree batch the packed draw cannot reproduce; DCS draws the trees as usual)";
  if (off == kOffPrimId)
    return "off (unknown build: a tree pixel shader in DCS's shader cache reads the primitive id; DCS draws the trees as usual)";
  if (!scanned) return "starting (reading DCS's shader cache)";
  if (cands <= 0)
    return "inactive (no tree shaders in DCS's shader caches, neither in Saved Games nor in the maps' own; trees draw as usual)";
  if (meshFail) return "partial (a packed copy differed from DCS's buffer and is not used; those trees draw as usual)";
  return "on";
}
// The flat shadow pass (BillboardPack + 256, k16flat): only on NVIDIA adapters (REVIEW_R10 #2: the tails' NaN / zero-area
// collapse is proven on WARP and the RTX 5090 only). Pure (the tests' reference).
constexpr UINT kVendorNvidia = 0x10DE;
inline bool FlatVendorAllowed(UINT vendor) { return vendor == kVendorNvidia; }
// Why the flat set packs nothing while the bit is asked and the G-buffer packing is "on" (null: it works or is still
// being made). vendorOk: FlatVendorAllowed; primId: a shadow PS reads SV_PrimitiveID; scanned / cands: the flat cache
// scan; identified / noMatch: flat-pass VS objects identified by output / matched by no flat candidate. Pure.
inline const char* FlatStatusText(bool vendorOk, bool primId, bool scanned, int cands, uint64_t identified, uint64_t noMatch) {
  if (!vendorOk)
    return "on (flat tree shadows not packed: proven on NVIDIA graphics cards only; their shadows draw as usual)";
  if (primId)
    return "on (flat tree shadows not packed: a tree shadow pixel shader in DCS's shader cache reads the primitive id; their "
           "shadows draw as usual)";
  if (scanned && cands <= 0)
    return "on (flat tree shadows not packed: no tree shadow shaders in DCS's shader caches, neither in Saved Games nor in "
           "the maps' own; their shadows draw as usual)";
  if (!identified && noMatch)
    return "on (flat tree shadows not packed: DCS's tree shadow shader is none of its shader cache's; their shadows draw as "
           "usual)";
  return nullptr;
}

// DrawIndexedInstancedIndirect arguments.
struct Args {
  uint32_t idx = 0, inst = 0, startIdx = 0;
  int32_t baseVtx = 0;
  uint32_t startInst = 0;
};
inline bool operator==(const Args& a, const Args& b) {
  return a.idx == b.idx && a.inst == b.inst && a.startIdx == b.startIdx && a.baseVtx == b.baseVtx && a.startInst == b.startInst;
}
// Our arguments from DCS's (the compute shader's rule, kArgsCs). anomaly: DCS's draw is not one the packed draw can
// reproduce (an empty draw is written instead).
inline Args PackArgs(const Args& d, uint32_t K, bool* anomaly = nullptr, uint32_t nIdx = kIdx) {
  if (anomaly) *anomaly = false;
  Args o;
  o.startInst = d.startInst;
  if (d.idx == 0 || d.inst == 0) return o;  // DCS draws nothing: neither do we
  if (d.idx != nIdx || d.startIdx != 0 || d.baseVtx != 0) {
    if (anomaly) *anomaly = true;
    return o;
  }
  o.idx = nIdx * K;
  o.inst = d.inst / K + (d.inst % K ? 1u : 0u);
  return o;
}
// v2 (live 2026-12-03: one dispatch per draw = ~68 graphics/compute switches per frame cost ~3 ms in F1): ONE dispatch
// per G-buffer pass execution converts every billboard argument record the pass drew last frame. DCS's argument
// buffers are mirrored first (whole-buffer copies, raw views t0..t3); ents (t4): [0] = (count, first ring slot), then
// per record (mirror index + 256 x the indices of its mesh, byte offset). Record i goes to ring slot base + i of dst.
constexpr char kArgsCs[] = R"(
ByteAddressBuffer m0 : register(t0);
ByteAddressBuffer m1 : register(t1);
ByteAddressBuffer m2 : register(t2);
ByteAddressBuffer m3 : register(t3);
StructuredBuffer<uint2> ents : register(t4);
RWBuffer<uint> dst : register(u0);
RWBuffer<uint> anom : register(u1);
uint L(uint m, uint a) {
  [branch] switch (m) {
    case 0: return m0.Load(a);
    case 1: return m1.Load(a);
    case 2: return m2.Load(a);
    default: return m3.Load(a);
  }
}
[numthreads(64, 1, 1)] void main(uint3 t : SV_DispatchThreadID) {
  uint2 h = ents[0];
  if (t.x >= h.x) return;
  uint2 e = ents[1 + t.x];
  uint want = e.x >> 8;
  e.x &= 255;
  uint idx = L(e.x, e.y), n = L(e.x, e.y + 4), si = L(e.x, e.y + 8), bv = L(e.x, e.y + 12), sk = L(e.x, e.y + 16);
  uint oi = 0, on = 0, was;
  InterlockedAdd(anom[1], n, was);  // statistics: DCS's billboard instances converted, the largest N
  InterlockedMax(anom[2], n, was);
  if (idx != 0 && n != 0) {
    if (idx != want || si != 0 || bv != 0) {
      InterlockedAdd(anom[0], 1u, was);
    } else {
      oi = want * PACK_K;
      on = n / PACK_K + ((n % PACK_K) != 0 ? 1u : 0u);
    }
  }
  uint o = (h.y + t.x) * 5;
  dst[o] = oi; dst[o + 1] = on; dst[o + 2] = 0; dst[o + 3] = 0; dst[o + 4] = sk;
})";

// The packed IB: index t of copy j = DCS's index t + 10j. False (out empty) unless DCS's 18 indices are all < 10.
// A smaller mesh (vb_spread.h kSmallShapes; nVtx, nIdx) keeps the ten places a copy has, the last ones empty and never indexed:
// the patched vertex shaders, which divide the vertex number by 10, are the same for every shape.
inline bool PackedIndices(const uint32_t* dcs, UINT n, UINT K, std::vector<uint32_t>& out, UINT nVtx = kVtx, UINT nIdx = kIdx) {
  out.clear();
  if (n != nIdx || K == 0 || nVtx > kVtx || nIdx > kIdx) return false;
  for (UINT t = 0; t < n; ++t)
    if (dcs[t] >= nVtx) return false;
  out.resize(static_cast<size_t>(nIdx) * K);
  for (UINT j = 0; j < K; ++j)
    for (UINT t = 0; t < nIdx; ++t) out[j * nIdx + t] = dcs[t] + kVtx * j;
  return true;
}
// The packed VB plan: vertex i of copy j (DCS's bytes [72i, 72i + 72)) at (10j + i) x stride.
struct Box {
  UINT src0, dst;
};
inline std::vector<Box> PackPlan(UINT stride, UINT K, UINT nVtx = kVtx) {
  std::vector<Box> v;
  if (stride < kVBytes || K == 0) return v;
  for (UINT j = 0; j < K; ++j)
    for (UINT i = 0; i < nVtx; ++i) v.push_back({i * kVBytes, (kVtx * j + i) * stride});
  return v;
}
inline UINT PackedVbBytes(UINT stride, UINT K) { return kVtx * K * stride; }
// The read-back check of a packed VB against DCS's 720 bytes. firstBad: the first differing destination byte.
inline bool PackedLayoutEqual(const uint8_t* src720, const uint8_t* dst, UINT dstBytes, UINT stride, UINT K, UINT* firstBad,
                              UINT nVtx = kVtx) {
  if (firstBad) *firstBad = ~0u;
  if (stride < kVBytes || dstBytes < PackedVbBytes(stride, K)) return false;
  for (const Box& b : PackPlan(stride, K, nVtx))
    for (UINT i = 0; i < kVBytes; ++i)
      if (src720[b.src0 + i] != dst[b.dst + i]) {
        if (firstBad) *firstBad = b.dst + i;
        return false;
      }
  return true;
}

// --- DXBC: signatures --------------------------------------------------------------------------------------------
constexpr uint32_t FourCC(char a, char b, char c, char d) {
  return uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 | uint32_t(uint8_t(d)) << 24;
}
struct SigElem {
  std::string name;
  uint32_t index = 0, sysval = 0, compType = 0, reg = 0;
  uint8_t mask = 0, rw = 0;  // rw: input = used components; output = components never written
};
inline bool FindChunk(const uint8_t* b, size_t n, uint32_t fcc, uint32_t* off, uint32_t* size) {
  std::vector<pep::Chunk> ch;
  if (!pep::ParseContainer(b, n, ch)) return false;
  for (const pep::Chunk& c : ch)
    if (c.fourcc == fcc) {
      *off = c.off, *size = c.size;
      return true;
    }
  return false;
}
inline bool ReadSig(const uint8_t* b, size_t n, uint32_t fcc, std::vector<SigElem>& out) {
  out.clear();
  uint32_t o = 0, s = 0;
  if (!FindChunk(b, n, fcc, &o, &s) || s < 8) return false;
  const uint8_t* d = b + o;
  const uint32_t count = pep::Rd32(d);
  if (8 + 24ull * count > s) return false;
  for (uint32_t e = 0; e < count; ++e) {
    const uint8_t* p = d + 8 + 24 * e;
    SigElem x;
    const uint32_t nameOff = pep::Rd32(p);
    if (nameOff >= s) return false;
    const char* nm = reinterpret_cast<const char*>(d + nameOff);
    x.name.assign(nm, strnlen(nm, s - nameOff));
    x.index = pep::Rd32(p + 4), x.sysval = pep::Rd32(p + 8), x.compType = pep::Rd32(p + 12), x.reg = pep::Rd32(p + 16);
    x.mask = p[20], x.rw = p[21];
    out.push_back(std::move(x));
  }
  return true;
}
// 0 pixel, 1 vertex, ... (-1: no code chunk)
inline int ShaderType(const uint8_t* b, size_t n) {
  uint32_t o = 0, s = 0;
  if (!FindChunk(b, n, FourCC('S', 'H', 'E', 'X'), &o, &s) && !FindChunk(b, n, FourCC('S', 'H', 'D', 'R'), &o, &s)) return -1;
  if (s < 8) return -1;
  return static_cast<int>((pep::Rd32(b + o) >> 16) & 0xffff);
}
// A pixel shader that reads SV_PrimitiveID (system value 7): the packed draw would change what it reads.
inline bool PsReadsPrimitiveId(const uint8_t* b, size_t n) {
  std::vector<SigElem> in;
  if (!ReadSig(b, n, FourCC('I', 'S', 'G', 'N'), in)) return false;
  for (const SigElem& e : in)
    if (e.sysval == 7 && e.rw) return true;
  return false;
}
// A pixel shader with a depth output of any kind (or an output signature that cannot be read).
inline bool PsWritesDepth(const uint8_t* b, size_t n) {
  std::vector<SigElem> out;
  if (!ReadSig(b, n, FourCC('O', 'S', 'G', 'N'), out)) return true;
  for (const SigElem& e : out)
    if (!_strnicmp(e.name.c_str(), "SV_Depth", 8)) return true;
  return false;
}
// Whether a streamed triangle list has a tree that is there: a triangle of three different, finite positions with w not
// 0. The instances past DCS's count are collapsed (w 0, or all on one point) whatever the shader does for a tree.
inline bool AnyTree(const uint32_t* x, size_t words, size_t perV, int posAt) {
  if (posAt < 0 || perV < 4) return false;
  for (size_t v = 0; (v + 3) * perV <= words; v += 3) {
    const uint32_t* p[3];
    bool ok = true;
    for (int i = 0; i < 3; ++i) {
      p[i] = x + (v + i) * perV + posAt;
      for (int k = 0; k < 4; ++k) ok = ok && (p[i][k] & 0x7f800000u) != 0x7f800000u;
      ok = ok && (p[i][3] & 0x7fffffffu) != 0;
    }
    if (ok && memcmp(p[0], p[1], 16) && memcmp(p[1], p[2], 16) && memcmp(p[0], p[2], 16)) return true;
  }
  return false;
}
// The VS slot of DCS's list count: the resource named instancer2_countsBuffer, a Buffer<uint> bound once (speedtree5.1
// t5 to t8 by variant, t7 in the Iraq grass shaders; the shader compares SV_InstanceID with it). -1: none, another
// layout, or the name twice. Pure.
inline int CountsSlot(const uint8_t* b, size_t n) {
  uint32_t o = 0, s = 0;
  if (!FindChunk(b, n, FourCC('R', 'D', 'E', 'F'), &o, &s) || s < 28) return -1;
  const uint8_t* d = b + o;
  const uint32_t count = pep::Rd32(d + 8), at = pep::Rd32(d + 12), ver = pep::Rd32(d + 16);
  uint32_t size = ((ver >> 8) & 0xff) > 5 || (((ver >> 8) & 0xff) == 5 && (ver & 0xff) >= 1) ? 40 : 32;
  if (s >= 60 && pep::Rd32(d + 28) == FourCC('R', 'D', '1', '1') && pep::Rd32(d + 40)) size = pep::Rd32(d + 40);
  int slot = -1;
  for (uint32_t i = 0; i < count; ++i) {
    const uint64_t p = at + static_cast<uint64_t>(size) * i;
    if (size < 32 || p + 32 > s) return -1;
    const uint32_t nameOff = pep::Rd32(d + p);
    if (nameOff >= s) return -1;
    const std::string nm(reinterpret_cast<const char*>(d + nameOff), strnlen(reinterpret_cast<const char*>(d + nameOff), s - nameOff));
    if (_stricmp(nm.c_str(), "instancer2_countsBuffer") != 0) continue;
    // D3D_SIT_TEXTURE, D3D_RETURN_TYPE_UINT, D3D_SRV_DIMENSION_BUFFER, one binding
    if (slot >= 0 || pep::Rd32(d + p + 4) != 2 || pep::Rd32(d + p + 8) != 4 || pep::Rd32(d + p + 12) != 1 ||
        pep::Rd32(d + p + 24) != 1)
      return -1;
    slot = static_cast<int>(pep::Rd32(d + p + 20));
  }
  return slot;
}
// The written output components of a shader, bit register * 4 + component.
using OutMask = std::bitset<128>;
inline OutMask OutputsOf(const std::vector<SigElem>& sig) {
  OutMask m;
  for (const SigElem& e : sig)
    for (int k = 0; k < 4 && e.reg < 32; ++k)
      if (e.mask & ~e.rw & 1 << k) m.set(e.reg * 4 + k);
  return m;
}
// Those of them a streamed vertex list shows in use: the value varies (an output DCS's shader does not have reads as
// some constant, whatever the candidate asked for). The list holds them in register order (SoDecl).
inline OutMask OutputsSeen(const uint32_t* x, size_t words, const OutMask& written) {
  OutMask seen;
  const size_t perV = written.count();
  size_t at = 0;
  for (size_t b = 0; b < written.size(); ++b) {
    if (!written[b]) continue;
    for (size_t w = at; w < words && !seen[b]; w += perV) seen[b] = x[w] != x[at];
    ++at;
  }
  return seen;
}
// What a shader computes, as bytes to compare: its signatures and its instructions, without what two builds of one
// source differ in and no instruction reads: the program version, the raw / structured buffer flag, and the resource
// type notes vs_5_0 puts on a load or a sample (the resource declarations, kept, say the same). Empty: not readable.
inline std::vector<uint8_t> CodeKey(const std::vector<uint8_t>& b) {
  std::vector<uint8_t> k;
  const auto put = [&k](uint32_t w) { k.insert(k.end(), reinterpret_cast<uint8_t*>(&w), reinterpret_cast<uint8_t*>(&w) + 4); };
  uint32_t o = 0, s = 0;
  for (uint32_t cc : {FourCC('I', 'S', 'G', 'N'), FourCC('O', 'S', 'G', 'N')}) {
    if (!FindChunk(b.data(), b.size(), cc, &o, &s)) return {};
    put(s);
    k.insert(k.end(), b.begin() + o, b.begin() + o + s);
  }
  if (!FindChunk(b.data(), b.size(), FourCC('S', 'H', 'E', 'X'), &o, &s) &&
      !FindChunk(b.data(), b.size(), FourCC('S', 'H', 'D', 'R'), &o, &s))
    return {};
  std::vector<uint32_t> t(s / 4);
  memcpy(t.data(), b.data() + o, t.size() * 4);
  if (t.size() < 2 || t[1] < 2 || t[1] > t.size()) return {};
  t.resize(t[1]);
  for (size_t p = 2; p < t.size();) {
    const uint32_t op = t[p] & 0x7ff;
    const uint32_t L = op == 53 ? (p + 1 < t.size() ? t[p + 1] : 0) : (t[p] >> 24) & 0x7f;
    if (!L || p + L > t.size()) return {};
    if (op == 53) {  // a constant table: as it is
      for (uint32_t i = 0; i < L; ++i) put(t[p + i]);
    } else {
      put(op == 106 ? t[p] & 0x00ffffff & ~(1u << 14) : t[p] & 0x00ffffff);
      uint32_t i = 1;
      for (bool ext = (t[p] >> 31) != 0; ext && i < L; ++i) {
        ext = (t[p + i] >> 31) != 0;
        const uint32_t kind = t[p + i] & 0x3f;
        if (kind != 2 && kind != 3) put(t[p + i] & 0x7fffffff);  // 2, 3: resource dimension, return type
      }
      put(L - i);
      for (; i < L; ++i) put(t[p + i]);
    }
    p += L;
  }
  return k;
}
// The stream-output declaration of a VS's output signature: every written component, register order, runs of
// contiguous components. Semantic names point into `sig` (keep it alive). stride: bytes per vertex.
// elementRelative: StartComponent counted from the element's first component instead of the register's x (an element
// packed into .z / .w of a register; the runtime's reading of it is tried both ways by AddCand).
inline bool SoDecl(const std::vector<SigElem>& sig, std::vector<D3D11_SO_DECLARATION_ENTRY>& out, UINT* stride,
                   bool elementRelative = false) {
  out.clear();
  UINT comps = 0;
  std::vector<const SigElem*> order;
  for (const SigElem& e : sig) order.push_back(&e);
  std::stable_sort(order.begin(), order.end(), [](const SigElem* a, const SigElem* b) { return a->reg < b->reg; });
  for (const SigElem* e : order) {
    const uint8_t m = static_cast<uint8_t>(e->mask & ~e->rw & 0xf);
    int first = 0;
    while (first < 4 && !(e->mask & (1 << first))) ++first;
    const int base = elementRelative ? first : 0;
    for (int c = 0; c < 4;) {
      if (!(m & (1 << c))) {
        ++c;
        continue;
      }
      int c1 = c;
      while (c1 < 4 && (m & (1 << c1))) ++c1;
      D3D11_SO_DECLARATION_ENTRY d{};
      d.Stream = 0;
      d.SemanticName = e->name.c_str();
      d.SemanticIndex = e->index;
      d.StartComponent = static_cast<BYTE>(c - base);
      d.ComponentCount = static_cast<BYTE>(c1 - c);
      d.OutputSlot = 0;
      out.push_back(d);
      comps += c1 - c;
      c = c1;
    }
  }
  if (stride) *stride = comps * 4;
  return !out.empty() && comps <= 128 && out.size() <= 64;
}

// --- DXBC: the instance-id patch (bench.cpp patchInstanceIdEx PM_VIDDIV, unchanged in effect) ----------------------
struct Opnd {
  uint32_t len = 0, type = 0, dim = 0, rep0 = 0, imm0 = 0;
};
inline bool DecodeOperand(const uint32_t* t, uint32_t n, Opnd& o, int depth = 0) {
  o = Opnd();
  if (!n || depth > 3) return false;
  const uint32_t tok = t[0];
  uint32_t p = 1;
  const uint32_t ncomp = tok & 3;
  o.type = (tok >> 12) & 0xff, o.dim = (tok >> 20) & 3;
  for (bool ext = (tok >> 31) != 0; ext; ++p) {
    if (p >= n) return false;
    ext = (t[p] >> 31) != 0;
  }
  if (o.type == 4 || o.type == 5) {  // immediate32 / immediate64
    uint32_t c = ncomp == 1 ? 1u : ncomp == 2 ? 4u : 0u;
    if (!c) return false;
    if (o.type == 5) c *= 2;
    p += c;
    if (p > n) return false;
    o.len = p;
    return true;
  }
  for (uint32_t d = 0; d < o.dim; ++d) {
    const uint32_t rep = (tok >> (22 + 3 * d)) & 7;
    if (d == 0) o.rep0 = rep, o.imm0 = p;
    if (rep == 0 || rep == 3) p += 1;
    else if (rep == 1 || rep == 4) p += 2;
    if (rep > 4 || p > n) return false;
    if (rep >= 2) {
      Opnd s;
      if (p >= n || !DecodeOperand(t + p, n - p, s, depth + 1)) return false;
      p += s.len;
    }
  }
  if (p > n) return false;
  o.len = p;
  return true;
}
inline bool IsDecl(uint32_t op) { return (op >= 88 && op <= 106) || (op >= 143 && op <= 162) || op == 53; }

// Stock VS -> packed VS (K billboards per instance). Requires DCS's layout: SV_InstanceID declared as v1.x
// (dcl_input_sgv), SV_VertexID in the input signature at register 0 and nothing else at v0. Declares v0.x vertex_id,
// adds one temp r, computes r.x = imad(v1.x, K, udiv(v0.x, 10)) before the first instruction and replaces every read
// of v1 by r.x. Nothing else changes; the DXBC checksum is recomputed. reads: how many reads were replaced.
inline bool PatchInstanceId(const std::vector<uint8_t>& in, uint32_t K, std::vector<uint8_t>& out, std::string& why,
                            int* reads = nullptr) {
  out.clear();
  if (reads) *reads = 0;
  if (in.size() < 32 || memcmp(in.data(), "DXBC", 4) != 0) return why = "not DXBC", false;
  std::vector<pep::Chunk> chunks;
  if (!pep::ParseContainer(in.data(), in.size(), chunks)) return why = "container", false;
  if (K == 0 || K > 1024) return why = "K", false;
  // input signature: SV_VertexID (6) at register 0, alone there; SV_InstanceID (8) at register 1
  std::vector<SigElem> isg;
  if (!ReadSig(in.data(), in.size(), FourCC('I', 'S', 'G', 'N'), isg)) return why = "no input signature", false;
  bool vid0 = false, iid1 = false, other0 = false;
  for (const SigElem& e : isg) {
    if (e.sysval == 6 && e.reg == 0) vid0 = true;
    else if (e.reg == 0) other0 = true;
    if (e.sysval == 8 && e.reg == 1) iid1 = true;
  }
  if (!vid0 || other0) return why = "SV_VertexID not alone at v0 of the input signature", false;
  if (!iid1) return why = "SV_InstanceID not at v1 of the input signature", false;
  std::vector<pep::ChunkData> ch;
  int code = -1;
  for (const pep::Chunk& c : chunks) {
    pep::ChunkData d;
    d.fourcc = c.fourcc;
    d.data.assign(in.begin() + c.off, in.begin() + c.off + c.size);
    if (c.fourcc == FourCC('S', 'H', 'D', 'R') || c.fourcc == FourCC('S', 'H', 'E', 'X')) code = static_cast<int>(ch.size());
    ch.push_back(std::move(d));
  }
  if (code < 0 || ch[code].data.size() < 8) return why = "no code chunk", false;
  std::vector<uint32_t> t(ch[code].data.size() / 4);
  memcpy(t.data(), ch[code].data.data(), t.size() * 4);
  if (((t[0] >> 16) & 0xffff) != 1) return why = "not a vertex shader", false;
  if (t[1] > t.size() || t[1] < 2) return why = "length", false;
  t.resize(t[1]);
  size_t pos = 2, tempsPos = 0, sgvEnd = 0, firstCode = 0;
  uint32_t temps = 0;
  bool vidDeclared = false;
  std::vector<uint32_t> vidDecl;
  while (pos < t.size()) {
    const uint32_t op = t[pos] & 0x7ff;
    const uint32_t L = op == 53 ? (pos + 1 < t.size() ? t[pos + 1] : 0) : (t[pos] >> 24) & 0x7f;
    if (!L || pos + L > t.size()) return why = "tokens", false;
    if (!IsDecl(op)) {
      firstCode = pos;
      break;
    }
    if (op == 104) tempsPos = pos, temps = t[pos + 1];
    if (op == 96 && L == 4 && ((t[pos + 1] >> 12) & 0xff) == 1 && t[pos + 2] == 1 && t[pos + 3] == 8) {  // dcl_input_sgv v1.x, instance_id
      vidDecl.assign(t.begin() + pos, t.begin() + pos + 4);
      vidDecl[2] = 0, vidDecl[3] = 6;  // v0.x, vertex_id
      sgvEnd = pos + 4;
    }
    if (op == 96 && L == 4 && ((t[pos + 1] >> 12) & 0xff) == 1 && t[pos + 2] == 0) vidDeclared = true;
    pos += L;
  }
  if (!firstCode) return why = "no instruction", false;
  if (!sgvEnd) return why = "no dcl_input_sgv v1.x, instance_id", false;
  if (!tempsPos) return why = "no dcl_temps", false;
  if (vidDeclared) return why = "v0 already declared", false;
  int repl = 0;
  for (pos = firstCode; pos < t.size();) {
    const uint32_t op = t[pos] & 0x7ff;
    const uint32_t L = op == 53 ? t[pos + 1] : (t[pos] >> 24) & 0x7f;
    if (!L || pos + L > t.size()) return why = "tokens", false;
    if (op != 53) {
      uint32_t p = 1;
      for (bool ext = (t[pos] >> 31) != 0; ext; ++p) {
        if (p >= L) return why = "extended opcode", false;
        ext = (t[pos + p] >> 31) != 0;
      }
      while (p < L) {
        Opnd o;
        if (!DecodeOperand(&t[pos + p], L - p, o)) {
          char b[64];
          snprintf(b, sizeof(b), "operand of opcode %u", op);
          return why = b, false;
        }
        if (o.type == 1 && o.dim == 1 && o.rep0 == 0 && t[pos + p + o.imm0] == 1) {
          t[pos + p] &= ~(0xffu << 12);  // input -> temp
          t[pos + p + o.imm0] = temps;   // v1 -> r<temps>
          ++repl;
        }
        p += o.len;
      }
    }
    pos += L;
  }
  if (!repl) return why = "SV_InstanceID never read", false;
  t[tempsPos + 1] = temps + 1;
  const uint32_t dstX = 0x00100012, srcX = 0x0010100A, srcTx = 0x0010000A, imm1 = 0x4001;
  const std::vector<uint32_t> add = {78u | (8u << 24), dstX, temps, 0x0000D000u, srcX, 0, imm1, kVtx,  // udiv r.x, null, v0.x, 10
                                     35u | (9u << 24), dstX, temps, srcX, 1, imm1, K, srcTx, temps};   // imad r.x, v1.x, K, r.x
  std::vector<uint32_t> nt;
  nt.insert(nt.end(), t.begin(), t.begin() + sgvEnd);
  nt.insert(nt.end(), vidDecl.begin(), vidDecl.end());
  nt.insert(nt.end(), t.begin() + sgvEnd, t.begin() + firstCode);
  nt.insert(nt.end(), add.begin(), add.end());
  nt.insert(nt.end(), t.begin() + firstCode, t.end());
  nt[1] = static_cast<uint32_t>(nt.size());
  ch[code].data.resize(nt.size() * 4);
  memcpy(ch[code].data.data(), nt.data(), ch[code].data.size());
  for (pep::ChunkData& c : ch)  // input signature: SV_VertexID read
    if (c.fourcc == FourCC('I', 'S', 'G', 'N') && c.data.size() >= 8) {
      const uint32_t ne = pep::Rd32(c.data.data());
      for (uint32_t e = 0; e < ne && 8 + 24 * (e + 1) <= c.data.size(); ++e)
        if (pep::Rd32(&c.data[8 + 24 * e + 8]) == 6) c.data[8 + 24 * e + 21] = 1;
    }
  out = pep::BuildContainer(ch);
  if (reads) *reads = repl;
  why = "ok";
  return true;
}

// --- DCS's shader cache: the speedtree vertex shaders --------------------------------------------------------------
// The meta2 key ("metashaders/<path>.fx|<transform>|<defines>") of a cache file; empty when there is none.
inline std::string Meta2Key(const uint8_t* b, size_t n) {
  static const char ms[] = "metashaders/";
  const size_t lim = (std::min)(n, size_t{1} << 16);
  const uint8_t* k = std::search(b, b + lim, ms, ms + sizeof(ms) - 1);
  if (k == b + lim || k - b < 4) return {};
  const uint32_t len = pep::Rd32(k - 4);
  if (len == 0 || len > 8192 || static_cast<size_t>(k - b) + len > n) return {};
  return std::string(reinterpret_cast<const char*>(k), len);
}
// A speedtree effect: 0 none, 1 G-buffer (the fx name has "speedtree" and no "shadow"), 2 shadows (speedtree and
// "shadow": speedtree5.1.shadows.fx, its flat and cascade techniques; the flat set, k16flat).
inline int SpeedtreeKind(const std::string& key) {
  std::string fx = key.substr(0, key.find('|'));
  for (char& ch : fx) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
  if (fx.find("speedtree") == std::string::npos) return 0;
  return fx.find("shadow") == std::string::npos ? 1 : 2;
}
// The head of a cache file read to find its key: 16 KB. The key starts at byte 42 in every one of the 2,130 meta2 files
// checked on 2026-12-11 (Saved Games and all 14 maps' shipped caches, 2.9.33) and ends by byte 572; a file whose key
// is not in the first kKeyHead bytes is read again with kKeyHeadMax (Meta2Key's own search limit), so no file is judged
// otherwise than with the 64 KB read before.
constexpr size_t kKeyHead = 16 * 1024;
constexpr size_t kKeyHeadMax = size_t{1} << 16;
// DCS's install folder (with a trailing backslash) from early_shaders.h's ShaderRoot ("<install>\Bazar\shaders\");
// empty when that is empty or has another form. Pure.
inline std::wstring InstallRootFromShaderRoot(const std::wstring& shaderRoot) {
  static const wchar_t tail[] = L"Bazar\\shaders\\";
  const size_t n = sizeof(tail) / sizeof(tail[0]) - 1;
  if (shaderRoot.size() <= n || _wcsicmp(shaderRoot.c_str() + shaderRoot.size() - n, tail) != 0) return {};
  return shaderRoot.substr(0, shaderRoot.size() - n);
}
inline bool SpeedtreeGBufferKey(const std::string& key) { return SpeedtreeKind(key) == 1; }
inline bool SpeedtreeShadowKey(const std::string& key) { return SpeedtreeKind(key) == 2; }
struct ScanStats {
  uint32_t files = 0, unreadable = 0, speedtree = 0, blobs = 0, vs = 0, duplicates = 0, patched = 0, refused = 0, ps = 0,
           psPrimId = 0, psDepth = 0;  // psDepth: pixel shaders that write depth (tree_cull.h wants none)
  uint32_t longHead = 0;  // files whose key was not in the first kKeyHead bytes (read again with kKeyHeadMax)
  // per source (bb_pack.h CacheSrc: Saved Games metashaders2, maps' shipped caches, Saved Games map mods): folders read,
  // cache files, speedtree files of the wanted kind, patchable vertex shaders first met there (new candidates)
  uint32_t srcFolders[3] = {}, srcFiles[3] = {}, srcSpeedtree[3] = {}, srcCands[3] = {};
  std::map<std::string, uint32_t> why;  // refusal reasons
};
struct CandSrc {
  std::vector<uint8_t> blob;
  std::string where;
};
// Every DXBC container of one cache file; vertex shaders that patch go to out (checksum-unique), pixel shaders are
// checked for SV_PrimitiveID.
inline void ScanBytes(const uint8_t* b, size_t n, const std::string& where, std::vector<CandSrc>& out,
                      std::set<std::array<uint8_t, 16>>& seen, ScanStats& st) {
  for (size_t p = 0; p + 32 <= n;) {
    const uint8_t* d = static_cast<const uint8_t*>(memchr(b + p, 'D', n - p));
    if (!d) break;
    const size_t o = static_cast<size_t>(d - b);
    const uint32_t size = pep::ContainerSize(d, n - o);
    if (!size) {
      p = o + 1;
      continue;
    }
    ++st.blobs;
    const int type = ShaderType(d, size);
    if (type == 0) {
      ++st.ps;
      if (PsReadsPrimitiveId(d, size)) ++st.psPrimId;
      if (PsWritesDepth(d, size)) ++st.psDepth;
    } else if (type == 1) {
      ++st.vs;
      std::array<uint8_t, 16> sum;
      memcpy(sum.data(), d + 4, 16);
      if (!seen.insert(sum).second) {
        ++st.duplicates;
      } else {
        std::vector<uint8_t> blob(d, d + size), patched;
        std::string why;
        if (PatchInstanceId(blob, 16, patched, why)) {
          ++st.patched;
          char w[64];
          snprintf(w, sizeof(w), " @%zu", o);
          out.push_back({std::move(blob), where + w});
        } else {
          ++st.refused;
          ++st.why[why];
        }
      }
    }
    p = o + size;
  }
}

// ===========================================================================
// D3D part
// ===========================================================================
using Ctx = ID3D11DeviceContext;

// --- the session latch (render thread or build thread sets; worker and render thread read) ---
std::atomic<int> g_off{kOffNone};
void LatchOff(int why) {
  int none = kOffNone;
  g_off.compare_exchange_strong(none, why);
}
bool Off() { return g_off.load(std::memory_order_relaxed) != kOffNone; }

// --- candidates (built off the render thread, published once; per-K objects published by pointer) ---
struct Cand {
  std::vector<uint8_t> blob;
  std::string where;
  std::vector<SigElem> osgn;
  ID3D11GeometryShader* so = nullptr;  // pass-through GS with stream output of the candidate's outputs
  UINT soStride = 0;
  uint64_t vsCode = 0; // tree_cull.h VsCode
  int kin = 0;          // tree_cull.h CardKin
  tcull::VsSlots cull;  // tree_cull.h: set if the compute cull has bounds for what it does with a tree
  int posAt = -1;             // the dword of a streamed vertex where SV_Position starts (4 components); -1: not found
  OutMask outs;               // OutputsOf
  std::vector<uint8_t> code;  // CodeKey
  int same = 0;               // the first candidate of the set with the same code (itself: none before it)
  int cntSlot = -1;           // CountsSlot: the VS slot of DCS's list count in this shader (-1: not known)
  std::atomic<ID3D11VertexShader*> vs[kKs] = {};  // patched per K
};
std::vector<std::unique_ptr<Cand>> g_cands;  // filled before g_nCands is published, never resized after
std::atomic<int> g_nCands{0};
std::atomic<bool> g_scanned{false};  // the cache scan ran (g_nCands may be 0)
// The widest candidate output (bytes per streamed vertex): written by the build thread (AddCand; the flat scan can run
// after the G-buffer set is published), read by the render thread (ProbeBuffers sizes the replay buffers from it, and
// makes them again, larger, between two probes when it grew). Atomic (REVIEW_R10 #6); it only grows until ReleaseAll.
std::atomic<UINT> g_maxSoStride{0};
std::atomic<ID3D11ComputeShader*> g_cs[kKs] = {};
std::atomic<bool> g_kReady[kKs] = {};  // patched VS + CS of that K built (some candidates may have failed)
ScanStats g_scan;
// g_scan.psDepth published for other threads (the diagnostics worker's tree cull status, the render thread's cull): g_scan is
// assigned whole by the worker's scan, also again at a mission event's rescan.
std::atomic<unsigned> g_psDepth{0};
// The flat set (k16flat, BillboardPack + 256): the speedtree shadow files' VS, read and built only while the bit is
// wanted; same rules as the G-buffer set (filled before g_nFCands is published, never resized after).
std::vector<std::unique_ptr<Cand>> g_fcands;
std::atomic<int> g_nFCands{0};
std::atomic<bool> g_fscanned{false};
std::atomic<bool> g_fkReady[kKs] = {};
std::atomic<bool> g_flatWanted{false};  // the worker's last OnConfigure asked for the flat set
std::atomic<bool> g_flatPrimId{false};  // a shadow speedtree PS reads SV_PrimitiveID: the flat set refused (session)
ScanStats g_fscan;
// The adapter's PCI vendor id (FlatAllowed; worker): -1 not read yet (ReleaseAll forgets it; the tests set it).
std::atomic<int> g_vendor{-1};
std::vector<std::unique_ptr<Cand>>& Cands(bool flat) { return flat ? g_fcands : g_cands; }
int NCands(bool flat) { return (flat ? g_nFCands : g_nCands).load(std::memory_order_acquire); }
// The cache folders (CacheDirs). Tests: g_metaDir set = the Saved Games metashaders2 folder, and then the map caches are
// read only under g_installRoot / g_savedRoot (each "<root>\Mods\terrains\<map>\misc\metacache\base"; empty: none), so a
// test never reads this PC's DCS. Payload (g_metaDir empty): g_dir + ..\..\metashaders2, the install folder from
// DCS.exe (eshd::ShaderRoot), Saved Games\DCS = g_dir + ..\..\.
std::wstring g_metaDir;
std::wstring g_installRoot;
std::wstring g_savedRoot;
// [D3D] BillboardPackShippedOnly (dev, default 0; the worker sets it every tick, the scan reads it when it starts):
// skip Saved Games\DCS\metashaders2, read only the maps' caches (a stock install's view on the pilot's PC).
std::atomic<bool> g_shippedOnly{false};

// --- the argument ring (built with the first K, render thread uses it after g_ringReady) ---
ID3D11Buffer* g_argsOut = nullptr;  // ours, kSlots x 20 bytes (UAV, DRAWINDIRECT_ARGS)
ID3D11UnorderedAccessView* g_uavOut = nullptr;
ID3D11Buffer* g_ents = nullptr;     // the dispatch's record table (structured uint2, 1 + kMaxEnt)
ID3D11ShaderResourceView* g_entsSrv = nullptr;
ID3D11Buffer* g_anom = nullptr;     // anomaly counter (UAV)
ID3D11Buffer* g_anomSt = nullptr;
ID3D11UnorderedAccessView* g_anomUav = nullptr;
std::atomic<bool> g_ringReady{false};

// --- build thread ---
HANDLE g_thread = nullptr;
std::atomic<int> g_buildK{0};      // the K the thread builds
std::atomic<bool> g_building{false};
std::atomic<bool> g_abort{false};
std::mutex g_logMu;
std::vector<std::string> g_workerLines;  // the build thread's lines, logged by the worker
void WLine(const char* fmt, ...) {
  char b[700];
  va_list a;
  va_start(a, fmt);
  vsnprintf(b, sizeof(b), fmt, a);
  va_end(a);
  std::lock_guard<std::mutex> lock(g_logMu);
  if (g_workerLines.size() < 256) g_workerLines.emplace_back(b);
}

// Adds a candidate (its stream-output GS created) to the G-buffer set, or the flat set; false when the GS cannot be made.
bool AddCand(ID3D11Device* d, std::vector<uint8_t> blob, std::string where, std::string* why, bool flat = false) {
  std::unique_ptr<Cand> c(new Cand);
  c->blob = std::move(blob);
  c->where = std::move(where);
  c->vsCode = tcull::VsCode(c->blob.data(), c->blob.size()), c->cull = tcull::SlotsOfVs(c->vsCode), c->kin = tcull::CardKin(c->vsCode);
  if (!ReadSig(c->blob.data(), c->blob.size(), FourCC('O', 'S', 'G', 'N'), c->osgn)) return *why = "no output signature", false;
  std::vector<D3D11_SO_DECLARATION_ENTRY> decl;
  HRESULT hr = E_FAIL;
  for (bool rel : {false, true}) {  // register-relative start components first, then element-relative
    if (!SoDecl(c->osgn, decl, &c->soStride, rel)) return *why = "stream output declaration", false;
    UINT stride = c->soStride;
    hr = d->CreateGeometryShaderWithStreamOutput(c->blob.data(), c->blob.size(), decl.data(), static_cast<UINT>(decl.size()),
                                                 &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &c->so);
    if (SUCCEEDED(hr) && c->so) break;
  }
  if (FAILED(hr) || !c->so) {
    char b[64];
    snprintf(b, sizeof(b), "stream-output GS not created (hr 0x%08lx)", hr);
    static int detailed = 0;
    if (detailed++ < 3) {
      std::string els;
      for (const SigElem& e : c->osgn) {
        char x[96];
        snprintf(x, sizeof(x), " %s%u r%u m%x nw%x sv%u", e.name.c_str(), e.index, e.reg, e.mask, e.rw, e.sysval);
        els += x;
      }
      WLine("bb pack: %s, %s, outputs:%s", c->where.c_str(), b, els.c_str());
    }
    return *why = b, false;
  }
  for (UINT cur = g_maxSoStride.load(); c->soStride > cur && !g_maxSoStride.compare_exchange_weak(cur, c->soStride);) {
  }
  int at = 0;
  for (const D3D11_SO_DECLARATION_ENTRY& e : decl) {
    if (e.SemanticName && !_stricmp(e.SemanticName, "SV_Position") && e.ComponentCount == 4) c->posAt = at;
    at += e.ComponentCount;
  }
  std::vector<std::unique_ptr<Cand>>& set = Cands(flat);
  c->outs = OutputsOf(c->osgn);
  c->cntSlot = CountsSlot(c->blob.data(), c->blob.size());
  c->code = CodeKey(c->blob);
  c->same = static_cast<int>(set.size());
  for (size_t i = 0; i < set.size() && !c->code.empty(); ++i)
    if (set[i]->code == c->code) {
      c->same = set[i]->same;
      break;
    }
  set.push_back(std::move(c));
  return true;
}
// The patched VS of every candidate of one set for K: made, failed.
void PatchSet(ID3D11Device* d, int K, bool flat, int* made, int* failed) {
  const int ki = KIndex(K);
  const int n = NCands(flat);
  for (int i = 0; i < n && !g_abort.load(); ++i) {
    Cand& c = *Cands(flat)[i];
    if (c.vs[ki].load()) {
      ++*made;
      continue;
    }
    std::vector<uint8_t> p;
    std::string why;
    ID3D11VertexShader* vs = nullptr;
    if (PatchInstanceId(c.blob, static_cast<uint32_t>(K), p, why) &&
        SUCCEEDED(d->CreateVertexShader(p.data(), p.size(), nullptr, &vs)) && vs) {
      c.vs[ki].store(vs);
      ++*made;
    } else {
      ++*failed;
    }
  }
}
// The patched VS of every candidate and the argument CS for K (build thread or tests); the flat set's when it was read.
void BuildK(ID3D11Device* d, int K) {
  const int ki = KIndex(K);
  if (ki < 0) return;
  if (g_fscanned.load() && !g_fkReady[ki].load()) {  // k16flat: the flat set (read only with BillboardPack + 256)
    int fm = 0, ff = 0;
    PatchSet(d, K, true, &fm, &ff);
    g_fkReady[ki] = true;
    WLine("bb pack flat: K=%d built: %d of %d flat candidates have a patched vertex shader (%d failed)", K, fm,
          g_nFCands.load(), ff);
  }
  if (g_kReady[ki].load()) return;
  const int n = g_nCands.load();
  int made = 0, failed = 0;
  PatchSet(d, K, false, &made, &failed);
  if (!g_cs[ki].load() && chainfast::LoadCompiler()) {
    char def[8];
    snprintf(def, sizeof(def), "%d", K);
    const D3D_SHADER_MACRO m[2] = {{"PACK_K", def}, {nullptr, nullptr}};
    ID3DBlob *b = nullptr, *e = nullptr;
    if (SUCCEEDED(chainfast::g_compile(kArgsCs, strlen(kArgsCs), "bbpk_args", m, nullptr, "main", "cs_5_0", 0, 0, &b, &e)) && b) {
      ID3D11ComputeShader* cs = nullptr;
      if (SUCCEEDED(d->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &cs))) g_cs[ki].store(cs);
    }
    if (b) b->Release();
    if (e) e->Release();
  }
  if (!g_ringReady.load()) {
    D3D11_BUFFER_DESC bd{kSlots * 20, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, 0,  // read by tree_cull.h
                         D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
    bool ok = SUCCEEDED(d->CreateBuffer(&bd, nullptr, &g_argsOut));
    D3D11_UNORDERED_ACCESS_VIEW_DESC uv{};
    uv.Format = DXGI_FORMAT_R32_UINT, uv.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    uv.Buffer.FirstElement = 0, uv.Buffer.NumElements = kSlots * 5;
    ok = ok && SUCCEEDED(d->CreateUnorderedAccessView(g_argsOut, &uv, &g_uavOut));
    D3D11_BUFFER_DESC ed{(1 + kMaxEnt) * 8, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0,
                         D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 8};
    ok = ok && SUCCEEDED(d->CreateBuffer(&ed, nullptr, &g_ents));
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_UNKNOWN, sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    sv.Buffer.FirstElement = 0, sv.Buffer.NumElements = 1 + kMaxEnt;
    ok = ok && SUCCEEDED(d->CreateShaderResourceView(g_ents, &sv, &g_entsSrv));
    D3D11_BUFFER_DESC ad{16, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0, 0};
    const uint32_t zero[4] = {};
    D3D11_SUBRESOURCE_DATA z{zero, 0, 0};
    ok = ok && SUCCEEDED(d->CreateBuffer(&ad, &z, &g_anom));
    ad.Usage = D3D11_USAGE_STAGING, ad.BindFlags = 0, ad.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ok = ok && SUCCEEDED(d->CreateBuffer(&ad, nullptr, &g_anomSt));
    if (ok) {
      uv.Buffer.NumElements = 4;
      ok = SUCCEEDED(d->CreateUnorderedAccessView(g_anom, &uv, &g_anomUav));
    }
    if (ok) g_ringReady = true;
    else WLine("bb pack: argument ring not created: no packed draw");
  }
  g_kReady[ki] = true;
  WLine("bb pack: K=%d built: %d of %d candidates have a patched vertex shader (%d failed), argument CS %s", K, made, n,
        failed, g_cs[ki].load() ? "ready" : "NOT compiled (no packed draw at this K)");
}
// --- the cache folders (CacheDirs) ---
// The sources, in the order they are read (a VS met again in a later folder is a duplicate by checksum).
enum CacheSrc : int { kSrcSaved = 0, kSrcShipped = 1, kSrcSavedMods = 2, kSrcCount = 3 };
inline const char* CacheSrcName(int s) {
  return s == kSrcSaved ? "Saved Games metashaders2" : s == kSrcShipped ? "maps' shipped caches" : "Saved Games map mods";
}
struct CacheDir {
  std::wstring path;  // the folder (*.meta2 in it)
  int src = kSrcSaved;
  std::string tag;  // the map's folder name ("" for metashaders2): candidates' "where"
};
std::wstring FullPath(const std::wstring& p) {
  wchar_t b[MAX_PATH * 2];
  const DWORD n = GetFullPathNameW(p.c_str(), MAX_PATH * 2, b, nullptr);
  return n && n < MAX_PATH * 2 ? std::wstring(b, n) : p;
}
std::string Utf8(const std::wstring& w) {
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(n > 0 ? n : 0, '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
  return s;
}
// Every "<root>Mods\terrains\<map>\misc\metacache\base" that exists, maps in the file system's order (root ends with a
// backslash).
void AddMapCaches(const std::wstring& root, int src, std::vector<CacheDir>& out) {
  if (root.empty()) return;
  const std::wstring terrains = root + L"Mods\\terrains\\";
  WIN32_FIND_DATAW fd;
  const HANDLE h = FindFirstFileW((terrains + L"*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
      continue;
    const std::wstring dir = terrains + fd.cFileName + L"\\misc\\metacache\\base";
    const DWORD a = GetFileAttributesW(dir.c_str());
    if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) out.push_back({dir, src, Utf8(fd.cFileName)});
  } while (FindNextFileW(h, &fd));
  FindClose(h);
}
// The folders the scan reads, in order: Saved Games\DCS\metashaders2 (skipped with g_shippedOnly), the install's map
// caches, Saved Games\DCS\Mods\terrains' map caches (see g_metaDir for the tests' roots).
std::vector<CacheDir> CacheDirs(bool shippedOnly) {
  const bool test = !g_metaDir.empty();
  std::vector<CacheDir> v;
  if (!shippedOnly) v.push_back({test ? g_metaDir : FullPath(g_dir + L"..\\..\\metashaders2"), kSrcSaved, ""});
  std::wstring inst = test ? g_installRoot : InstallRootFromShaderRoot(eshd::ShaderRoot());
  std::wstring saved = test ? g_savedRoot : FullPath(g_dir + L"..\\..\\");
  for (std::wstring* r : {&inst, &saved})
    if (!r->empty() && r->back() != L'\\') *r += L'\\';
  AddMapCaches(inst, kSrcShipped, v);
  AddMapCaches(saved, kSrcSavedMods, v);
  return v;
}
// One folder's *.meta2 files of the wanted kind (flat: speedtree shadow files; else speedtree G-buffer files) into src.
void ScanFolder(const CacheDir& cd, bool flat, std::vector<CandSrc>& src, std::set<std::array<uint8_t, 16>>& seen,
                ScanStats& st) {
  WIN32_FIND_DATAW fd;
  const HANDLE h = FindFirstFileW((cd.path + L"\\*.meta2").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  std::vector<uint8_t> bytes;
  do {
    if (g_abort.load()) break;
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    ++st.files;
    ++st.srcFiles[cd.src];
    const std::wstring path = cd.path + L"\\" + fd.cFileName;
    // the key from the file's head first (most cache files are not speedtree: not read whole); kKeyHead, else the
    // longer head Meta2Key searches
    DWORD got = 0;
    bool readOk = false;
    const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
      bytes.resize(kKeyHead);
      readOk = ReadFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr) != 0;
      if (readOk && got == kKeyHead && Meta2Key(bytes.data(), got).empty()) {
        bytes.resize(kKeyHeadMax);
        DWORD more = 0;
        readOk = ReadFile(f, bytes.data() + got, static_cast<DWORD>(kKeyHeadMax - got), &more, nullptr) != 0;
        got += more;
        ++st.longHead;
      }
      CloseHandle(f);
    }
    if (!readOk) {
      ++st.unreadable;
      continue;
    }
    if (SpeedtreeKind(Meta2Key(bytes.data(), got)) != (flat ? 2 : 1)) continue;
    if (!pep::ReadFileBytes(path, bytes, 64ull << 20)) {
      ++st.unreadable;
      continue;
    }
    ++st.speedtree;
    ++st.srcSpeedtree[cd.src];
    const std::string nm = (cd.tag.empty() ? "" : cd.tag + "\\") + Utf8(fd.cFileName);
    const uint32_t before = st.patched;
    ScanBytes(bytes.data(), bytes.size(), nm, src, seen, st);
    st.srcCands[cd.src] += st.patched - before;
  } while (FindNextFileW(h, &fd));
  FindClose(h);
}
// The cache scan (build thread, once per set): the G-buffer set (speedtree files without "shadow"), or with flat the
// flat set (k16flat: the speedtree shadow files), from every folder of CacheDirs.
void Scan(ID3D11Device* d, bool flat = false) {
  const bool shippedOnly = g_shippedOnly.load();
  const std::vector<CacheDir> dirs = CacheDirs(shippedOnly);
  std::vector<CandSrc> src;
  std::set<std::array<uint8_t, 16>> seen;
  ScanStats st;
  const ULONGLONG t0 = GetTickCount64();
  for (const CacheDir& cd : dirs) {
    if (g_abort.load()) break;
    ++st.srcFolders[cd.src];
    ScanFolder(cd, flat, src, seen, st);
  }
  // the folders and what each source gave (a VS already met in an earlier source counts as a duplicate there)
  const char* const set = flat ? "bb pack flat" : "bb pack";
  if (!flat) {  // the folders once (the flat set reads the same ones)
    if (shippedOnly)
      WLine("bb pack: [D3D] BillboardPackShippedOnly=1: Saved Games metashaders2 not read (a stock install's view)");
    for (const CacheDir& cd : dirs)
      if (cd.src == kSrcSaved) WLine("bb pack: cache folder %s", Utf8(cd.path).c_str());
    for (int s = kSrcShipped; s < kSrcCount; ++s) {
      std::string maps, root;
      for (const CacheDir& cd : dirs)
        if (cd.src == s) {
          maps += (maps.empty() ? "" : ", ") + cd.tag;
          if (root.empty()) {  // <root>\Mods\terrains
            root = Utf8(cd.path.substr(0, cd.path.rfind(L"\\misc\\metacache\\base")));
            if (const size_t m = root.rfind('\\'); m != std::string::npos) root.resize(m);
          }
        }
      if (!maps.empty())
        WLine("bb pack: %s: %u map folders in %s (%s)", CacheSrcName(s), st.srcFolders[s], root.c_str(), maps.c_str());
    }
  }
  for (int s = 0; s < kSrcCount; ++s)
    if (st.srcFolders[s])
      WLine("%s: %s: %u cache files, %u speedtree %s files, %u new vertex shader candidates", set, CacheSrcName(s),
            st.srcFiles[s], st.srcSpeedtree[s], flat ? "shadow" : "G-buffer", st.srcCands[s]);
  if (!flat && !st.srcFolders[kSrcShipped])
    WLine("bb pack: no map shader caches found in DCS's install folder (Mods\\terrains\\<map>\\misc\\metacache\\base)");
  int made = 0;
  std::map<std::string, int> soWhy;
  if (flat) {  // k16flat: the flat set; a shadow PS reading SV_PrimitiveID refuses it alone (G-buffer packing stays)
    if (st.psPrimId) {
      src.clear();
      g_flatPrimId = true;
    }
    for (CandSrc& c : src) {
      if (g_abort.load()) break;
      std::string why;
      if (AddCand(d, std::move(c.blob), std::move(c.where), &why, true)) ++made;
      else ++soWhy[why];
    }
    g_fscan = st;
    g_nFCands.store(static_cast<int>(g_fcands.size()), std::memory_order_release);
    g_fscanned = true;
    WLine("bb pack flat: shader cache scan (%llu ms): %u cache files (%u unreadable), %u speedtree shadow files, %u shader "
          "blobs, %u vertex shaders (%u duplicates), %u patchable, %u refused; %d flat candidates with a stream-output probe",
          static_cast<unsigned long long>(GetTickCount64() - t0), st.files, st.unreadable, st.speedtree, st.blobs, st.vs,
          st.duplicates, st.patched, st.refused, made);
    for (const auto& w : st.why) WLine("bb pack flat: vertex shaders not patchable, %s: %u", w.first.c_str(), w.second);
    for (const auto& w : soWhy) WLine("bb pack flat: candidates dropped, %s: %d", w.first.c_str(), w.second);
    WLine("bb pack flat: speedtree shadow pixel shaders in the caches: %u, reading SV_PrimitiveID: %u%s", st.ps, st.psPrimId,
          st.psPrimId ? " (packed primitive ids differ: the flat shadow pass is not packed this session; G-buffer packing "
                        "unaffected)" : "");
    return;
  }
  // A speedtree pixel shader that reads SV_PrimitiveID would see other primitive ids in a packed draw (6K - 1 instead
  // of 5): no candidate at all, packing latched off for the session (live 2.9.31 + ATMOSX: none of 326 read it).
  if (st.psPrimId) {
    src.clear();
    LatchOff(kOffPrimId);
  }
  for (CandSrc& c : src) {
    if (g_abort.load()) break;
    std::string why;
    if (AddCand(d, std::move(c.blob), std::move(c.where), &why)) ++made;
    else ++soWhy[why];
  }
  g_scan = st;
  g_psDepth.store(st.psDepth);
  g_nCands.store(static_cast<int>(g_cands.size()));
  g_scanned = true;
  WLine("bb pack: shader cache scan (%llu ms): %u cache files (%u unreadable), %u speedtree G-buffer files, %u shader "
        "blobs, %u vertex shaders (%u duplicates), %u patchable, %u refused; %d candidates with a stream-output probe",
        static_cast<unsigned long long>(GetTickCount64() - t0), st.files, st.unreadable, st.speedtree, st.blobs, st.vs,
        st.duplicates, st.patched, st.refused, made);
  for (const auto& w : st.why) WLine("bb pack: vertex shaders not patchable, %s: %u", w.first.c_str(), w.second);
  for (const auto& w : soWhy) WLine("bb pack: candidates dropped, %s: %d", w.first.c_str(), w.second);
  WLine("bb pack: speedtree pixel shaders in the caches: %u, reading SV_PrimitiveID: %u%s", st.ps, st.psPrimId,
        st.psPrimId ? " (packed primitive ids differ: packing refused for this session, trees draw as usual)" : "");
  if (st.longHead) WLine("bb pack: %u cache files had no key in their first %zu bytes (read again with %zu)", st.longHead,
                         kKeyHead, kKeyHeadMax);
  if (!st.files)
    WLine("bb pack: no shader cache files in any cache folder: no candidate, nothing packed (read again at the next "
          "mission event)");
  else if (!g_nCands.load() && !st.psPrimId)
    WLine("bb pack: no candidate in DCS's shader caches: nothing packed (read again at the next mission event)");
}
DWORD WINAPI BuildThread(void*) {
  ID3D11Device* d = eshd::g_dev;
  if (!d) {
    g_building = false;
    return 0;
  }
  __try {
    if (!g_scanned.load()) Scan(d);
    if (g_flatWanted.load() && !g_fscanned.load() && !g_abort.load()) Scan(d, true);  // k16flat
    for (;;) {
      const int k = g_buildK.load();
      const int ki = KIndex(k);
      if (ki < 0 || g_abort.load() || (g_kReady[ki].load() && (!g_fscanned.load() || g_fkReady[ki].load()))) break;
      BuildK(d, k);
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    WLine("bb pack: fault in the build thread: nothing packed this session (the spread is not affected)");
    LatchOff(kOffFault);
  }
  g_building = false;
  return 0;
}
// Tests: candidates from blobs, built for the given K at once on this thread (flat: the flat set, k16flat).
bool InjectCandidates(ID3D11Device* d, const std::vector<std::vector<uint8_t>>& blobs, std::initializer_list<int> ks,
                      bool flat = false) {
  if ((flat ? g_fscanned : g_scanned).load()) return false;
  for (const std::vector<uint8_t>& b : blobs) {
    std::string why;
    if (!AddCand(d, b, flat ? "test flat" : "test", &why, flat)) return false;
  }
  if (flat) {
    g_nFCands.store(static_cast<int>(g_fcands.size()));
    g_fscanned = true;
  } else {
    g_nCands.store(static_cast<int>(g_cands.size()));
    g_scanned = true;
  }
  for (int k : ks) BuildK(d, k);
  return true;
}

// --- counters (render thread adds; vb_spread.h's TakeWindow takes them) ---
std::atomic<uint64_t> c_packed{0}, c_stockVs{0}, c_stockMesh{0}, c_stockState{0}, c_stockCands{0}, c_probes{0},
    c_stockArgs{0}, c_converts{0}, c_convRecords{0}, c_inst{0}, c_stockNoMatch{0}, c_psRecycled{0}, c_psFull{0};
// the flat shadow pass (k16flat): packed draws and draws the packer left stock there (any reason), kept apart so the
// G-buffer pack tail reads as before
std::atomic<uint64_t> c_packedFlat{0}, c_stockFlat{0};
std::atomic<uint64_t> g_vsIdentFlat{0}, g_vsNoMatchFlat{0};
// the flat pass's argument checks (their own budget, REVIEW_R10 #1; the G-buffer's g_argsOk / g_argsFail as before)
std::atomic<uint64_t> g_argsOkFlat{0}, g_argsFailFlat{0};
// A draw left stock: its reason's counter in a G-buffer pass, the flat pass's one counter there.
void Stock(std::atomic<uint64_t>& reason, bool flat) { (flat ? c_stockFlat : reason).fetch_add(1, std::memory_order_relaxed); }
std::atomic<uint32_t> g_maxN{0};
std::atomic<uint64_t> g_vsSeen{0}, g_vsIdent{0}, g_vsNoMatch{0}, g_vsRefused{0}, g_meshes{0}, g_meshOk{0}, g_meshFail{0},
    g_argsOk{0}, g_argsFail{0}, g_anomalies{0};
std::atomic<uint64_t> g_meshFailSession{0};  // packed meshes whose read-back differed, this session (status "partial")

// --- DCS VS objects met at billboard draws (render thread; kept across missions, AddRef) ---
struct VsEntry {
  ID3D11VertexShader* dcs = nullptr;
  bool flat = false;  // met in the flat shadow pass: probed against the flat set only (k16flat)
  int state = 0;  // 0 unknown, 1 probing, 2 identified, 3 no candidate equal, 4 refused (GS / SO bound by DCS)
  int cand = -1;
  // The candidates are compared in rounds: `todo` still to compare in this one, `left` equal so far in it. A round over:
  // `left` is the next round's `todo`, on other draws, until one is left.
  bool begun = false;
  std::vector<int> todo, left;
  bool proven = true;  // this round: every equal candidate was read and had a tree that is not collapsed
  int rounds = 0;      // rounds finished
  int proofs = 0;      // of them proven, with one left or several
  bool cardsOnly = false;  // state 2 by CardKin: packed for meshes of cards only, where every candidate left does the same
  bool dropped = false;  // a candidate could not be compared (no patched shader for this K): it may be DCS's
  OutMask writes;      // the outputs DCS's shader was seen to write: a candidate without one of them is not it
  std::vector<std::pair<const void*, UINT>> used;  // the draws compared so far (DCS's argument record)
  uint64_t again = 0;                              // from this frame on a draw may be used again (the view has moved)
  // A round without a tree (DCS's draws of it held no instance: Iraq's second grass shader, 2026-12-17, never had one
  // in 64 rounds) is followed by one compared on DCS's own list with its count raised to kProbeM (the probe only: the
  // same raised count for DCS's shader and the candidate, nothing drawn), then by a plain one again. Such a round only
  // drops candidates: the kProofs that commit to packing come from DCS's own draws with trees (review 2026-12-21: with
  // DCS's shader not in the cache, raised rounds alone could have taken a near one on no draw of DCS's).
  bool fill = false;       // this round is to be such a one
  bool filled = false;     // a batch of this round was compared so
  bool fillNoted = false;  // its note logged
  bool oneNoted = false;   // "one left, waiting for DCS's draws" logged
  int fillRounds = 0, fillProofs = 0;  // rounds compared so, of them with a tree (not proofs)
  int emptyDraws = 0, liveDraws = 0;   // draws compared whose instance count in DCS's indirect arguments was 0 / not 0
  int cntSlot = -1;                    // the count slot its raised rounds used: every later one must use the same
  // diagnostics of the probes (a VS no candidate reproduces): how the candidates failed
  int linked = 0, unlinkedRef = 0, unlinkedCand = 0;  // both streamed 6 x kProbeM triangles / DCS's VS did not / the candidate did not
  int best = -1;                                      // linked candidate with the fewest differing dwords
  uint64_t bestDiff = ~0ull, bestTotal = 0, bestFirst = 0;
  std::string ctx;                                    // DCS's VS bindings at the first probe
  uint64_t lastFrame = 0;                             // the last frame a draw used it (eviction, final audit E13)
};
std::vector<VsEntry> g_vs;
std::atomic<uint64_t> c_vsEvicted{0};

// --- meshes (render thread; dropped at a mission event) ---
struct Mesh {
  ID3D11Buffer *vb = nullptr, *ib = nullptr;  // DCS's (AddRef)
  int K = 0;
  UINT stride = 0;
  D3D11_USAGE usage = D3D11_USAGE_DEFAULT;
  ID3D11Buffer *pvb = nullptr, *pib = nullptr;
  ID3D11Buffer *stIb = nullptr, *stVb = nullptr, *stPvb = nullptr;
  int state = 0;  // 0 read-back pending, 1 ready, 2 off
  UINT nv = kVtx, ni = kIdx;  // DCS's vertices and indices
  int cards = -1;  // tree_cull.h BoxOfMesh of DCS's bytes; -1 not read yet
  float box[16] = {};  // its bounds (cards 1)
  int tries = 0;
  uint64_t lastCopy = ~0ull;
};
std::vector<Mesh> g_meshes_;
constexpr size_t kMaxMeshes = 512;
void Rel(IUnknown* p) {
  if (p) p->Release();
}
template <class T>
void RelP(T*& p) {
  if (p) p->Release(), p = nullptr;
}
void ReleaseMesh(Mesh& m) {
  RelP(m.vb), RelP(m.ib), RelP(m.pvb), RelP(m.pib), RelP(m.stIb), RelP(m.stVb), RelP(m.stPvb);
}

// --- one probe batch in flight ---
struct Probe {
  bool live = false;
  int vs = -1;
  int n = 0;
  int cand[kProbeBatch] = {};
  int tries = 0;
  bool fill = false;  // compared with DCS's list count raised (VsEntry::fill)
  bool args = false;  // DCS's argument record copied (g_probeArgsSt)
  UINT tris = kIdx / 3;  // of the mesh it was drawn with
};
Probe g_probe;
std::atomic<bool> g_fillOn{true};  // the raised count of VsEntry::fill (tests turn it off: the 2026-12-17 case)
// The table is full (64): the entry unused longest, if unused for 600 frames, not probing and not the probe's, is
// released and its slot reused (DCS may create its shaders again per mission: without this, packing stopped after
// ~10 loads). -1: none can go. An evicted VS met again is simply probed again.
int EvictVs(uint64_t frame) {
  int best = -1;
  for (size_t i = 0; i < g_vs.size(); ++i) {
    const VsEntry& v = g_vs[i];
    if (v.state == 1 || (g_probe.live && g_probe.vs == static_cast<int>(i)) || frame < v.lastFrame + 600) continue;
    if (best < 0 || v.lastFrame < g_vs[best].lastFrame) best = static_cast<int>(i);
  }
  if (best < 0) return -1;
  if (g_vs[best].dcs) g_vs[best].dcs->Release();
  g_vs[best] = VsEntry{};
  c_vsEvicted.fetch_add(1, std::memory_order_relaxed);
  if (c_vsEvicted.load(std::memory_order_relaxed) <= 8)  // rare: the first ones are logged (render thread, once each)
    Log("bb pack: VS table full (64): entry %d (unused for 600+ frames) released at frame %llu for a new shader (evictions %llu)", best,
        static_cast<unsigned long long>(frame), static_cast<unsigned long long>(c_vsEvicted.load()));
  return best;
}
ID3D11Buffer* g_soRef[kProbeBatch] = {};
ID3D11Buffer* g_soCand[kProbeBatch] = {};
ID3D11Buffer* g_stRef[kProbeBatch] = {};
ID3D11Buffer* g_stCand[kProbeBatch] = {};
ID3D11Query* g_qRef[kProbeBatch] = {};
ID3D11Query* g_qCand[kProbeBatch] = {};
UINT g_soBytes = 0;
ID3D11Buffer* g_probeArgsSt = nullptr;  // DCS's 20-byte argument record at the probed draw (its instance count)
// The raised list count (VsEntry::fill): a typed buffer of kProbeM in every element, as large as DCS's count view.
ID3D11Buffer* g_fillBuf = nullptr;
ID3D11ShaderResourceView* g_fillSrv = nullptr;
UINT g_fillElems = 0;
DXGI_FORMAT g_fillFmt = DXGI_FORMAT_UNKNOWN;
// DCS's state during a replay (no references taken: DCS's own bindings are alive for the draw; cntSrv: DCS's count view
// at cntSlot while the raised one is bound, one reference held until it is bound again)
struct ProbeRestore {
  bool active;
  ID3D11VertexShader* vs;
  ID3D11Buffer* vb;
  UINT stride, off;
  ID3D11Buffer* ib;
  DXGI_FORMAT fmt;
  UINT ibOff;
  int cntSlot = -1;
  ID3D11ShaderResourceView* cntSrv = nullptr;  // owned from VSGetShaderResources on (released by RestoreCounts)
  bool cntBound = false;                       // the raised view is bound at cntSlot
};
ProbeRestore g_probeRestore{};
// DCS's count view back at its slot if ours is bound (after the replay, or Abort's), its reference released.
void RestoreCounts(Ctx* c, ProbeRestore& r) {
  if (r.cntBound && r.cntSlot >= 0 && c) c->VSSetShaderResources(static_cast<UINT>(r.cntSlot), 1, &r.cntSrv);
  if (r.cntSrv) r.cntSrv->Release();
  r.cntSrv = nullptr, r.cntSlot = -1, r.cntBound = false;
}

// --- the one-time argument check ---
struct ArgsCheck {
  ID3D11Buffer* st = nullptr;  // 40 bytes: DCS's 20 at the draw, ours
  int K = 0;
  int tries = 0;
  UINT ni = kIdx;     // the mesh's indices
  bool flat = false;  // a draw of the flat shadow pass (k16flat): its own budget, counters and " flat" in the log line
};
std::vector<ArgsCheck> g_argChecks;
// Per pass kind ([0] G-buffer, [1] the flat shadow pass, REVIEW_R10 #1): the first kArgsChecks packed draws per K, then
// one every kArgsCheckEvery frames. Shared, the G-buffer passes (earlier in the frame) used the whole budget.
int g_argsChecked[2][kKs] = {};
uint64_t g_lastCheckFrame[2] = {};
// R2: the periodic check rotates over the pass's records (the record checked: g_checkSeq % records; a due check that
// has not met its record within another kArgsCheckEvery frames takes the next packed draw). Last record checked: tests.
uint64_t g_checkSeq[2] = {};
int g_lastCheckedRec[2] = {-1, -1};
int g_ringNext = 0;

// --- DCS argument buffers mirrored for the batched conversion (render thread; AddRef: the pointers stay valid) ---
struct Mirror {
  ID3D11Buffer* src = nullptr;  // DCS's (AddRef)
  ID3D11Buffer* copy = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  bool off = false;  // not mirrorable (size, creation): its draws stay unpacked
};
std::vector<Mirror> g_mirrors;
constexpr size_t kMaxMirrors = 16;
// One pass execution (pass object x its occurrence in the frame): the billboard argument records it drew last frame
// (converted by one dispatch at its first billboard draw this frame) and the ones it draws this frame.
struct Ent {
  ID3D11Buffer* buf;
  UINT off, ni = kIdx;
};
struct PassSt {
  void* pass = nullptr;
  int occ = 0;
  std::vector<Ent> last, cur, conv;
  int base = 0;
  bool tried = false;   // the conversion ran (or had nothing to do) in this execution
  int other = -1;       // -1 not checked; 0 / 1: a GS / HS / DS / SO bound at its first billboard draw
  uint64_t lastFrame = 0;  // v3: an entry unused for kPsStale frames is recycled (DCS makes new pass objects over time)
};
constexpr size_t kMaxPs = 256;
constexpr uint64_t kPsStale = 4;
std::vector<PassSt> g_ps;
std::atomic<size_t> g_psLive{0};  // g_ps.size() for the worker's summary line
int g_curPs = -1;
uint64_t g_psFrame = ~0ull;
std::vector<std::pair<void*, int>> g_occ;
bool g_anomPending = false;
uint64_t g_anomFrame = 0;

// --- the packed draw in flight (Pre -> Post) ---
struct Rt {
  bool active = false;
  ID3D11VertexShader* dcsVs = nullptr;  // AddRef
  ID3D11Buffer* dcsIb = nullptr;        // AddRef
  DXGI_FORMAT ibFmt = DXGI_FORMAT_UNKNOWN;
  UINT ibOff = 0;
  bool vsSwapped = false, ibSwapped = false;
  tcull::VsSlots cullVs;  // the packed draw's candidate: Cand::cull
  int cand = -1;          // ... and which it is
  UINT ni = kIdx;         // the mesh's indices
};
Rt g_rt;

int FindVs(ID3D11VertexShader* v, bool flat = false) {
  for (size_t i = 0; i < g_vs.size(); ++i)
    if (g_vs[i].dcs == v && g_vs[i].flat == flat) return static_cast<int>(i);
  return -1;
}
Mesh* FindMesh(ID3D11Buffer* vb, ID3D11Buffer* ib, int K, UINT stride) {
  for (Mesh& m : g_meshes_)
    if (m.vb == vb && m.ib == ib && m.K == K && m.stride == stride) return &m;
  return nullptr;
}
void CopyPacked(Ctx* c, Mesh& m) {
  for (const Box& b : PackPlan(m.stride, static_cast<UINT>(m.K), m.nv)) {
    const D3D11_BOX box{b.src0, 0, 0, b.src0 + kVBytes, 1, 1};
    c->CopySubresourceRegion(m.pvb, 0, b.dst, 0, 0, m.vb, 0, &box);
  }
}
// Whether the tree mesh in DCS's vertex buffer is one the compute cull has bounds for (-1: not read yet).
int MeshCards(const void* vb) {
  for (const Mesh& m : g_meshes_)
    if (m.vb == vb) return m.usage == D3D11_USAGE_IMMUTABLE ? m.cards : 0;
  return -1;
}
// Its bounds (tree_cull.h Box), null: none.
const float* MeshBox(const void* vb) {
  for (const Mesh& m : g_meshes_)
    if (m.vb == vb && m.usage == D3D11_USAGE_IMMUTABLE && m.cards == 1) return m.box;
  return nullptr;
}
// The mesh of this draw (made on first sight; its IB read back before it is used). Null: not ready / off.
Mesh* GetMesh(Ctx* c, ID3D11Device* d, ID3D11Buffer* vb, ID3D11Buffer* ib, int K, UINT stride, uint64_t frame, UINT nVtx, UINT nIdx) {
  Mesh* m = FindMesh(vb, ib, K, stride);
  if (!m) {
    if (g_meshes_.size() >= kMaxMeshes) return nullptr;
    Mesh n;
    n.K = K, n.stride = stride, n.nv = nVtx, n.ni = nIdx;
    D3D11_BUFFER_DESC sd{};
    vb->GetDesc(&sd);
    n.usage = sd.Usage;
    const UINT bytes = PackedVbBytes(stride, static_cast<UINT>(K));
    std::vector<uint8_t> zero(bytes, 0);
    D3D11_BUFFER_DESC od{bytes, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA init{zero.data(), 0, 0};
    D3D11_BUFFER_DESC st{nIdx * 4, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    bool ok = SUCCEEDED(d->CreateBuffer(&od, &init, &n.pvb));
    ok = ok && SUCCEEDED(d->CreateBuffer(&st, nullptr, &n.stIb));
    st.ByteWidth = nVtx * kVBytes;
    ok = ok && SUCCEEDED(d->CreateBuffer(&st, nullptr, &n.stVb));
    st.ByteWidth = bytes;
    ok = ok && SUCCEEDED(d->CreateBuffer(&st, nullptr, &n.stPvb));
    vb->AddRef(), ib->AddRef();
    n.vb = vb, n.ib = ib;
    if (!ok) {
      n.state = 2;
      RelP(n.pvb), RelP(n.stIb), RelP(n.stVb), RelP(n.stPvb);
      vbsp::Note("bb pack: mesh VB %p IB %p: buffers not created: stays unpacked", static_cast<void*>(vb), static_cast<void*>(ib));
      g_meshes_.push_back(n);
      return nullptr;
    }
    g_meshes_.push_back(n);
    m = &g_meshes_.back();
    g_meshes.fetch_add(1, std::memory_order_relaxed);
    CopyPacked(c, *m);
    m->lastCopy = frame;
    const D3D11_BOX ibox{0, 0, 0, nIdx * 4, 1, 1};
    c->CopySubresourceRegion(m->stIb, 0, 0, 0, 0, ib, 0, &ibox);
    c->CopyResource(m->stVb, vb);
    c->CopyResource(m->stPvb, m->pvb);
    return nullptr;  // ready after the read-back
  }
  if (m->state != 1) return nullptr;
  if (m->usage != D3D11_USAGE_IMMUTABLE && m->lastCopy != frame) {
    CopyPacked(c, *m);
    m->lastCopy = frame;
  }
  return m;
}
void PollMeshes(Ctx* c, ID3D11Device* d) {
  for (Mesh& m : g_meshes_) {
    if (m.state != 0) continue;
    // never a waiting Map (it toggles d3d11's table, vb_spread.h): all three or try again at a later boundary
    D3D11_MAPPED_SUBRESOURCE mi{}, mv{}, mp{};
    const HRESULT h1 = c->Map(m.stIb, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mi);
    const HRESULT h2 = SUCCEEDED(h1) ? c->Map(m.stVb, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mv) : h1;
    const HRESULT h3 = SUCCEEDED(h2) ? c->Map(m.stPvb, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mp) : h2;
    if (FAILED(h3)) {
      if (SUCCEEDED(h2)) c->Unmap(m.stVb, 0);
      if (SUCCEEDED(h1)) c->Unmap(m.stIb, 0);
      if (h3 == DXGI_ERROR_WAS_STILL_DRAWING && ++m.tries < 600) continue;
      m.state = 2;
      g_meshFail.fetch_add(1, std::memory_order_relaxed);
      g_meshFailSession.fetch_add(1, std::memory_order_relaxed);
      vbsp::Note("bb pack: mesh VB %p IB %p not read back (hr 0x%08lx): stays unpacked", static_cast<void*>(m.vb),
                 static_cast<void*>(m.ib), h3);
      RelP(m.stIb), RelP(m.stVb), RelP(m.stPvb);
      continue;
    }
    uint32_t idx[kIdx] = {};
    memcpy(idx, mi.pData, m.ni * 4);
    UINT bad = ~0u;
    const bool vOk = PackedLayoutEqual(static_cast<const uint8_t*>(mv.pData), static_cast<const uint8_t*>(mp.pData),
                                       PackedVbBytes(m.stride, static_cast<UINT>(m.K)), m.stride, static_cast<UINT>(m.K), &bad, m.nv);
    m.cards = tcull::BoxOfMesh(static_cast<const uint8_t*>(mv.pData), m.box, m.nv, m.ni) ? 1 : 0;
    c->Unmap(m.stPvb, 0);
    c->Unmap(m.stVb, 0);
    c->Unmap(m.stIb, 0);
    std::vector<uint32_t> pi;
    const bool iOk = PackedIndices(idx, m.ni, static_cast<UINT>(m.K), pi, m.nv, m.ni);
    if (vOk && iOk) {
      D3D11_BUFFER_DESC bd{static_cast<UINT>(pi.size() * 4), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0};
      D3D11_SUBRESOURCE_DATA sd{pi.data(), 0, 0};
      if (FAILED(d->CreateBuffer(&bd, &sd, &m.pib))) m.pib = nullptr;
    }
    m.state = vOk && iOk && m.pib ? 1 : 2;
    (m.state == 1 ? g_meshOk : g_meshFail).fetch_add(1, std::memory_order_relaxed);
    if (m.state != 1) g_meshFailSession.fetch_add(1, std::memory_order_relaxed);
    static int logged = 0;
    if (m.state == 1 && logged < 32) {
      ++logged;
      vbsp::Note("bb pack: mesh VB %p IB %p K=%d stride %u: packed VB %u bytes verified (%u vertices equal), IB of %u "
                 "indices (DCS's %u %u %u %u %u %u ...), usage %d%s",
                 static_cast<void*>(m.vb), static_cast<void*>(m.ib), m.K, m.stride, PackedVbBytes(m.stride, m.K),
                 m.nv * m.K, m.ni * m.K, idx[0], idx[1], idx[2], idx[3], idx[4], idx[5], static_cast<int>(m.usage),
                 m.usage == D3D11_USAGE_IMMUTABLE ? " (immutable: copied once)" : " (copied again every frame)");
    } else if (m.state == 2) {
      vbsp::Note("bb pack: mesh VB %p IB %p K=%d: %s: stays unpacked", static_cast<void*>(m.vb), static_cast<void*>(m.ib), m.K,
                 !vOk ? "packed VB read-back differs from DCS's bytes (FAIL)" : !iOk ? "DCS's IB has an index past its vertices" : "IB not created");
    }
    RelP(m.stIb), RelP(m.stVb), RelP(m.stPvb);
  }
}

// The probe's buffers (render thread, first probe; made again, larger, when a set read later has wider outputs: only
// between probes, IssueProbe runs with none in flight).
void ReleaseProbeBuffers() {
  for (int i = 0; i < kProbeBatch; ++i) {
    RelP(g_soRef[i]), RelP(g_soCand[i]), RelP(g_stRef[i]), RelP(g_stCand[i]);
    RelP(g_qRef[i]), RelP(g_qCand[i]);
  }
  g_soBytes = 0;
  RelP(g_probeArgsSt), RelP(g_fillSrv), RelP(g_fillBuf);
  g_fillElems = 0, g_fillFmt = DXGI_FORMAT_UNKNOWN;
}
bool ProbeBuffers(ID3D11Device* d) {
  const UINT bytes = kProbeM * kIdx * (std::max)(g_maxSoStride.load(std::memory_order_acquire), 16u);
  if (g_soBytes >= bytes) return true;
  if (g_soBytes) ReleaseProbeBuffers();
  D3D11_BUFFER_DESC ad{20, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
  if (!g_probeArgsSt && FAILED(d->CreateBuffer(&ad, nullptr, &g_probeArgsSt))) g_probeArgsSt = nullptr;  // optional
  for (int i = 0; i < kProbeBatch; ++i) {
    D3D11_BUFFER_DESC bd{bytes, D3D11_USAGE_DEFAULT, D3D11_BIND_STREAM_OUTPUT, 0, 0, 0};
    D3D11_BUFFER_DESC sd{bytes, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    D3D11_QUERY_DESC qd{D3D11_QUERY_SO_STATISTICS, 0};
    if (FAILED(d->CreateBuffer(&bd, nullptr, &g_soRef[i])) || FAILED(d->CreateBuffer(&bd, nullptr, &g_soCand[i])) ||
        FAILED(d->CreateBuffer(&sd, nullptr, &g_stRef[i])) || FAILED(d->CreateBuffer(&sd, nullptr, &g_stCand[i])) ||
        FAILED(d->CreateQuery(&qd, &g_qRef[i])) || FAILED(d->CreateQuery(&qd, &g_qCand[i]))) {
      for (int k = 0; k <= i; ++k) {  // what this attempt made (a later one would overwrite the pointers: REVIEW_R1 #16)
        RelP(g_soRef[k]), RelP(g_soCand[k]), RelP(g_stRef[k]), RelP(g_stCand[k]);
        RelP(g_qRef[k]), RelP(g_qCand[k]);
      }
      return false;
    }
  }
  g_soBytes = bytes;
  return true;
}
// No candidate streams DCS's vertices: the VS stays unpacked, and why.
void NoMatch(VsEntry& v, int n) {
  std::vector<std::unique_ptr<Cand>>& cands = Cands(v.flat);
  v.state = 3;
  g_vsNoMatch.fetch_add(1, std::memory_order_relaxed);
  if (v.flat) g_vsNoMatchFlat.fetch_add(1, std::memory_order_relaxed);
  vbsp::Note("bb pack%s: DCS VS %p: none of %d candidates streams DCS's vertices: its draws stay unpacked "
             "(a shader not in the cache or not a billboard shader: live 2.9.31 these were varyhouse5.1.decomposed "
             "buildings, vertices fetched by SV_VertexID, drawn with a billboard-shaped IA state left bound)",
             v.flat ? " flat" : "", static_cast<void*>(v.dcs), n);
  // why: the stream output linked (same output signature) for `linked` candidates; DCS's own replay wrote nothing
  // for `unlinkedRef` (its outputs do not match that candidate's signature); the patched candidate wrote nothing for
  // `unlinkedCand`. The closest linked candidate: how many output dwords differ and where the first one is.
  char where[200] = "no candidate linked: DCS's output signature is none of the cache's (variant not in the cache)";
  if (v.best >= 0) {
    Cand& bc = *cands[v.best];
    std::vector<D3D11_SO_DECLARATION_ENTRY> decl;
    UINT stride = 0;
    SoDecl(bc.osgn, decl, &stride);
    const UINT perV = bc.soStride / 4;
    const UINT inV = perV ? static_cast<UINT>(v.bestFirst % perV) : 0;
    const char* el = "?";
    UINT at = 0;
    for (const D3D11_SO_DECLARATION_ENTRY& e : decl) {
      if (inV < at + e.ComponentCount) {
        el = e.SemanticName;
        break;
      }
      at += e.ComponentCount;
    }
    snprintf(where, sizeof(where), "closest #%d (%s): %llu of %llu dwords differ, first at vertex %llu dword %u (%s)",
             v.best, bc.where.c_str(), static_cast<unsigned long long>(v.bestDiff),
             static_cast<unsigned long long>(v.bestTotal), static_cast<unsigned long long>(perV ? v.bestFirst / perV : 0),
             inV, el);
  }
  vbsp::Note("bb pack: DCS VS %p why: %d candidates linked and differ, DCS's replay wrote nothing with %d, the patched "
             "candidate wrote nothing with %d; %s", static_cast<void*>(v.dcs), v.linked, v.unlinkedRef, v.unlinkedCand, where);
  vbsp::Note("bb pack: DCS VS %p bindings at its billboard draw: %s", static_cast<void*>(v.dcs), v.ctx.c_str());
}
// Whether this draw is one to compare on: any in the first round, then one not used yet (its trees may tell apart what
// the others could not), or any again after kTieFrames (kTieSlow from round kTieRounds on). Notes it as used.
bool FreshDraw(VsEntry& v, const void* args, UINT argsOff, uint64_t frame) {
  const std::pair<const void*, UINT> key{args, argsOff};
  if (frame >= v.again || v.used.size() >= 256) {
    v.used.clear();
  } else if (v.rounds >= kTieRounds || (v.rounds && std::find(v.used.begin(), v.used.end(), key) != v.used.end())) {
    return false;
  }
  if (v.used.empty()) v.again = frame + (v.rounds >= kTieRounds ? kTieSlow : kTieFrames);
  v.used.push_back(key);
  return true;
}
// A round's last batch is in: one candidate left (or several builds of the same code): DCS's. None: stays unpacked.
// Several: compared again on other draws, never chosen by their order; DCS draws itself meanwhile.
void EndRound(VsEntry& v) {
  std::vector<std::unique_ptr<Cand>>& cands = Cands(v.flat);
  const int n = NCands(v.flat);
  v.left.erase(std::remove_if(v.left.begin(), v.left.end(), [&](int i) { return (v.writes & ~cands[i]->outs).any(); }), v.left.end());
  if (v.left.empty()) {
    NoMatch(v, n);
    return;
  }
  ++v.rounds;
  int codes = 1;
  for (size_t i = 1; i < v.left.size(); ++i) {
    bool seen = false;
    for (size_t k = 0; k < i; ++k) seen = seen || cands[v.left[k]]->same == cands[v.left[i]]->same;
    codes += !seen;
  }
  v.proofs += v.proven && !v.filled;  // the three that commit come from DCS's own draws with trees only
  v.fillRounds += v.filled;
  v.fillProofs += v.filled && v.proven;
  if (codes == 1 && v.dropped) {
    v.state = 3;
    g_vsNoMatch.fetch_add(1, std::memory_order_relaxed);
    if (v.flat) g_vsNoMatchFlat.fetch_add(1, std::memory_order_relaxed);
    vbsp::Note("bb pack%s: DCS VS %p: candidate #%d is the only one left, but another has no patched shader and was not "
               "compared: its draws stay unpacked", v.flat ? " flat" : "", static_cast<void*>(v.dcs), v.left[0]);
    return;
  }
  if (codes == 1 && v.proofs >= kProofs) {
    v.cand = v.left[0];
    v.state = 2;
    (v.flat ? g_vsIdentFlat : g_vsIdent).fetch_add(1, std::memory_order_relaxed);
    char more[256] = "";
    if (v.left.size() > 1) snprintf(more, sizeof(more), "; %zu builds of the same code", v.left.size());
    if (v.fillRounds)
      snprintf(more + strlen(more), sizeof(more) - strlen(more),
               "; %d round(s) on its own list with the count raised to %u, %d with trees (its draws compared: %d with an "
               "instance count, %d with 0, in DCS's indirect arguments)", v.fillRounds, kProbeM, v.fillProofs, v.liveDraws,
               v.emptyDraws);
    vbsp::Note("bb pack%s: DCS VS %p identified by output: candidate #%d (%s, %u-byte outputs) streams the same %u "
               "triangles x 3 vertices stock and packed, the only one left of %d after %d round(s)%s", v.flat ? " flat" : "",
               static_cast<void*>(v.dcs), v.cand, cands[v.cand]->where.c_str(), cands[v.cand]->soStride, 6 * kProbeM, n,
               v.rounds, more);
    return;
  }
  // Several, but shaders that do the same with a card (CardKin; 4.1 as Caucasus has it and as Nevada and the Persian Gulf do): no
  // draw of cards can tell them apart, so the choice does not matter there, and for any other mesh it is not made.
  if (codes > 1 && !v.dropped && v.proofs >= kProofs && cands[v.left[0]]->kin &&
      std::all_of(v.left.begin(), v.left.end(), [&](int i) { return cands[i]->kin == cands[v.left[0]]->kin; })) {
    v.cand = v.left[0], v.state = 2, v.cardsOnly = true;
    (v.flat ? g_vsIdentFlat : g_vsIdent).fetch_add(1, std::memory_order_relaxed);
    vbsp::Note("bb pack%s: DCS VS %p: %zu candidates (%d different codes) stream the same after %d round(s) and move a card alike: "
               "candidate #%d (%s) for card meshes only", v.flat ? " flat" : "", static_cast<void*>(v.dcs), v.left.size(), codes, v.rounds,
               v.cand, cands[v.cand]->where.c_str());
    return;
  }
  if (codes == 1 && v.fillRounds && !v.oneNoted) {
    v.oneNoted = true;
    vbsp::Note("bb pack%s: DCS VS %p: candidate #%d is the only one left after %d round(s) with the count raised; taken "
               "after %d of DCS's own draws with trees (%d so far)", v.flat ? " flat" : "", static_cast<void*>(v.dcs),
               v.left[0], v.fillRounds, kProofs, v.proofs);
  }
  if ((codes > 1 && v.rounds == 1) || v.rounds == kTieRounds) {
    std::string list;
    for (size_t i = 0; i < v.left.size() && i < 8; ++i) list += (i ? " #" : "#") + std::to_string(v.left[i]);
    vbsp::Note("bb pack%s: DCS VS %p: %d candidates of different code (%s%s)%s after %d round(s): DCS draws these trees itself, "
               "compared again on other draws (its draws compared: %d with an instance count, %d with 0, in DCS's indirect "
               "arguments; %d round(s) with the count raised)", v.flat ? " flat" : "", static_cast<void*>(v.dcs), codes, list.c_str(),
               v.left.size() > 8 ? " ..." : "", v.proven ? " still equal" : " not settled, a draw without trees or not read,",
               v.rounds, v.liveDraws, v.emptyDraws, v.fillRounds);
  }
  v.todo.swap(v.left);
  v.left.clear();
  // a plain round without a tree: the next one on DCS's own list with the count raised; after such a one, a plain one
  v.fill = !v.filled && !v.proven;
  v.filled = false;
  v.proven = true;
  v.state = 0;
}
// The raised list count bound at DCS's count slot for one replay (VsEntry::fill): our view has DCS's element count and
// format (a typed 32-bit uint buffer) and kProbeM in every element, so DCS's shader and the candidate read the first
// kProbeM entries of DCS's own list for this draw (its instance records, DCS's VB, constants and textures as bound).
// DCS's view is put back by RestoreCounts. False, nothing changed: another view, or our buffer not made.
bool BindFillCounts(Ctx* c, ID3D11Device* d, int slot) {
  if (slot < 0 || slot >= D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT) return false;
  ProbeRestore& r = g_probeRestore;
  r.cntSlot = slot;
  c->VSGetShaderResources(static_cast<UINT>(slot), 1, &r.cntSrv);  // owned here: a fault from now on releases it
  if (!r.cntSrv) return RestoreCounts(c, r), false;
  D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
  r.cntSrv->GetDesc(&sd);
  const UINT elems = sd.ViewDimension == D3D11_SRV_DIMENSION_BUFFER ? sd.Buffer.NumElements : 0;
  if (sd.Format != DXGI_FORMAT_R32_UINT || !elems || elems > (1u << 20)) return RestoreCounts(c, r), false;
  if (!g_fillSrv || g_fillElems != elems || g_fillFmt != sd.Format) {
    RelP(g_fillSrv), RelP(g_fillBuf);
    g_fillElems = 0;
    const std::vector<uint32_t> fill(elems, kProbeM);
    D3D11_BUFFER_DESC bd{elems * 4, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA init{fill.data(), 0, 0};
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
    vd.Format = sd.Format, vd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER, vd.Buffer.FirstElement = 0, vd.Buffer.NumElements = elems;
    if (FAILED(d->CreateBuffer(&bd, &init, &g_fillBuf)) || FAILED(d->CreateShaderResourceView(g_fillBuf, &vd, &g_fillSrv))) {
      RelP(g_fillSrv), RelP(g_fillBuf);
      return RestoreCounts(c, r), false;
    }
    g_fillElems = elems, g_fillFmt = sd.Format;
  }
  r.cntBound = true;
  c->VSSetShaderResources(static_cast<UINT>(slot), 1, &g_fillSrv);
  return true;
}
// One batch of candidates replayed on this draw's state into stream output (nothing rasterized); DCS's binding back.
// vb / stride / off: DCS's slot-0 binding; ib / fmt / ibOff: DCS's index buffer; args / argsOff: DCS's argument record
// (its instance count is read back with the batch, a diagnostic).
void IssueProbe(Ctx* c, ID3D11Device* d, int vsIdx, int ki, Mesh& m, ID3D11Buffer* vb, UINT stride, UINT off,
                ID3D11Buffer* ib, DXGI_FORMAT fmt, UINT ibOff, ID3D11Buffer* args, UINT argsOff) {
  VsEntry& v = g_vs[vsIdx];
  std::vector<std::unique_ptr<Cand>>& cands = Cands(v.flat);
  const int n = NCands(v.flat);
  if (!ProbeBuffers(d)) {
    v.state = 3;
    vbsp::Note("bb pack: probe buffers not created: DCS VS %p stays unpacked", static_cast<void*>(v.dcs));
    return;
  }
  Probe& p = g_probe;
  p = Probe();
  p.vs = vsIdx, p.tris = m.ni / 3;
  if (!v.begun) {
    v.begun = true;
    for (int ci = 0; ci < n; ++ci) v.todo.push_back(ci);
  }
  while (p.n < kProbeBatch && !v.todo.empty()) {
    const int ci = v.todo.front();
    v.todo.erase(v.todo.begin());
    if (cands[ci]->vs[ki].load()) p.cand[p.n++] = ci;
    else v.dropped = true;
  }
  if (!p.n) {  // none of the rest has a vertex shader for this K
    EndRound(v);
    return;
  }
  v.state = 1;
  if (v.ctx.empty()) {  // DCS's VS bindings at this draw (diagnostics of a VS no candidate reproduces)
    char b[160];
    std::string x = "cb bytes";
    ID3D11Buffer* cb[14] = {};
    c->VSGetConstantBuffers(0, 14, cb);
    for (int k = 0; k < 14; ++k)
      if (cb[k]) {
        D3D11_BUFFER_DESC bd{};
        cb[k]->GetDesc(&bd);
        snprintf(b, sizeof(b), " b%d:%u", k, bd.ByteWidth);
        x += b;
        cb[k]->Release();
      }
    x += ", srv";
    ID3D11ShaderResourceView* sr[16] = {};
    c->VSGetShaderResources(0, 16, sr);
    for (int k = 0; k < 16; ++k)
      if (sr[k]) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sr[k]->GetDesc(&sd);
        snprintf(b, sizeof(b), " t%d:dim%d/fmt%d", k, static_cast<int>(sd.ViewDimension), static_cast<int>(sd.Format));
        x += b;
        sr[k]->Release();
      }
    x += ", vb slots 1-3";
    ID3D11Buffer* vbs[3] = {};
    UINT st[3] = {}, of[3] = {};
    c->IAGetVertexBuffers(1, 3, vbs, st, of);
    bool any = false;
    for (int k = 0; k < 3; ++k)
      if (vbs[k]) {
        D3D11_BUFFER_DESC bd{};
        vbs[k]->GetDesc(&bd);
        snprintf(b, sizeof(b), " %d:%u B stride %u (per-instance data would not pack)", k + 1, bd.ByteWidth, st[k]);
        x += b, any = true;
        vbs[k]->Release();
      }
    if (!any) x += " none";
    v.ctx = x;
  }
  const UINT zero = 0, K = static_cast<UINT>(m.K);
  // what Abort puts back should a fault hit between here and the end of the replay (DCS had no GS / SO bound: the
  // pass execution's check before this)
  g_probeRestore = {true, v.dcs, vb, stride, off, ib, fmt, ibOff, -1, nullptr};
  // VsEntry::fill: every candidate of the batch has DCS's count at the same slot (a candidate with another layout is
  // not DCS's shader: it stays plain then, and is told apart on DCS's draws)
  if (v.fill && g_fillOn.load(std::memory_order_relaxed)) {
    const int slot = cands[p.cand[0]]->cntSlot;
    bool same = slot >= 0 && (v.cntSlot < 0 || v.cntSlot == slot);
    for (int i = 1; i < p.n && same; ++i) same = cands[p.cand[i]]->cntSlot == slot;
    p.fill = same && BindFillCounts(c, d, slot);
    if (p.fill) v.cntSlot = slot;
    if (p.fill && !v.fillNoted) {
      v.fillNoted = true;
      vbsp::Note("bb pack%s: DCS VS %p: no tree on its draws compared so far (%d with an instance count, %d with 0, in "
                 "DCS's indirect arguments): compared on its own list with the count raised to %u every other round (the "
                 "probe only, nothing drawn; it can only drop candidates)",
                 v.flat ? " flat" : "", static_cast<void*>(v.dcs), v.liveDraws, v.emptyDraws, kProbeM);
    }
  }
  for (int i = 0; i < p.n; ++i) {
    Cand& cd = *cands[p.cand[i]];
    c->GSSetShader(cd.so, nullptr, 0);
    c->SOSetTargets(1, &g_soRef[i], &zero);
    c->Begin(g_qRef[i]);
    c->DrawIndexedInstanced(m.ni, kProbeM, 0, 0, 0);  // DCS's VS, VB, IB
    c->End(g_qRef[i]);
    c->VSSetShader(cd.vs[ki].load(), nullptr, 0);
    const UINT ps = m.stride, po = 0;
    c->IASetVertexBuffers(0, 1, &m.pvb, &ps, &po);
    c->IASetIndexBuffer(m.pib, DXGI_FORMAT_R32_UINT, 0);
    c->SOSetTargets(1, &g_soCand[i], &zero);
    c->Begin(g_qCand[i]);
    c->DrawIndexedInstanced(m.ni * K, kProbeM / K, 0, 0, 0);  // the packed draw
    c->End(g_qCand[i]);
    c->VSSetShader(v.dcs, nullptr, 0);
    c->IASetVertexBuffers(0, 1, &vb, &stride, &off);
    c->IASetIndexBuffer(ib, fmt, ibOff);
  }
  c->SOSetTargets(0, nullptr, nullptr);
  c->GSSetShader(nullptr, nullptr, 0);
  RestoreCounts(c, g_probeRestore);
  g_probeRestore.active = false;
  for (int i = 0; i < p.n; ++i) {
    c->CopyResource(g_stRef[i], g_soRef[i]);
    c->CopyResource(g_stCand[i], g_soCand[i]);
  }
  if (g_probeArgsSt && args) {
    D3D11_BUFFER_DESC ad{};
    args->GetDesc(&ad);
    if (argsOff + 20 <= ad.ByteWidth) {
      const D3D11_BOX box{argsOff, 0, 0, argsOff + 20, 1, 1};
      c->CopySubresourceRegion(g_probeArgsSt, 0, 0, 0, 0, args, 0, &box);
      p.args = true;
    }
  }
  p.live = true;
  c_probes.fetch_add(1, std::memory_order_relaxed);
}
void PollProbe(Ctx* c) {
  Probe& p = g_probe;
  if (!p.live) return;
  D3D11_QUERY_DATA_SO_STATISTICS qr[kProbeBatch] = {}, qc[kProbeBatch] = {};
  bool read[kProbeBatch] = {};  // both counts read: a candidate that could not be compared is not "different"
  for (int i = 0; i < p.n; ++i) {
    const HRESULT a = c->GetData(g_qRef[i], &qr[i], sizeof(qr[i]), D3D11_ASYNC_GETDATA_DONOTFLUSH);
    const HRESULT b = c->GetData(g_qCand[i], &qc[i], sizeof(qc[i]), D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if (a == S_FALSE || b == S_FALSE) {
      if (++p.tries < 2000) return;
    }
    read[i] = a == S_OK && b == S_OK;
  }
  VsEntry& v = g_vs[p.vs];
  std::vector<std::unique_ptr<Cand>>& cands = Cands(v.flat);
  const UINT64 want = static_cast<UINT64>(p.tris) * kProbeM;
  // the staging copies: all mappable without waiting, or try again at a later boundary
  for (int i = 0; i < p.n; ++i) {
    D3D11_MAPPED_SUBRESOURCE a{}, b{};
    const HRESULT ha = c->Map(g_stRef[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &a);
    if (SUCCEEDED(ha)) c->Unmap(g_stRef[i], 0);
    const HRESULT hb = c->Map(g_stCand[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &b);
    if (SUCCEEDED(hb)) c->Unmap(g_stCand[i], 0);
    if ((ha == DXGI_ERROR_WAS_STILL_DRAWING || hb == DXGI_ERROR_WAS_STILL_DRAWING) && ++p.tries < 2000) return;
  }
  if (p.args && g_probeArgsSt) {  // DCS's instance count at the probed draw (copied after the batch: in when the batch is)
    D3D11_MAPPED_SUBRESOURCE a{};
    const HRESULT h = c->Map(g_probeArgsSt, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &a);
    if (h == DXGI_ERROR_WAS_STILL_DRAWING && ++p.tries < 2000) return;
    if (SUCCEEDED(h)) {
      const uint32_t inst = static_cast<const uint32_t*>(a.pData)[1];
      c->Unmap(g_probeArgsSt, 0);
      ++(inst ? v.liveDraws : v.emptyDraws);
    }
  }
  v.filled = v.filled || p.fill;
  for (int i = 0; i < p.n; ++i) {
    Cand& cd = *cands[p.cand[i]];
    const bool refOk = qr[i].NumPrimitivesWritten == want, candOk = qc[i].NumPrimitivesWritten == want;
    bool same = refOk && candOk;
    if (!read[i]) {
      v.left.push_back(p.cand[i]), v.proven = false;
      continue;
    }
    if (!refOk) ++v.unlinkedRef;
    else if (!candOk) ++v.unlinkedCand;
    else ++v.linked;
    if (same) {
      D3D11_MAPPED_SUBRESOURCE a{}, b{};
      bool compared = false, tree = false;
      if (SUCCEEDED(c->Map(g_stRef[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &a))) {
        if (SUCCEEDED(c->Map(g_stCand[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &b))) {
          const size_t words = static_cast<size_t>(want) * 3 * cd.soStride / 4;
          const uint32_t* x = static_cast<const uint32_t*>(a.pData);
          const uint32_t* y = static_cast<const uint32_t*>(b.pData);
          uint64_t diff = 0, firstDiff = 0;
          for (size_t w = 0; w < words; ++w)
            if (x[w] != y[w]) {
              if (!diff) firstDiff = w;
              ++diff;
            }
          same = diff == 0, compared = true;
          if (same) tree = AnyTree(x, words, cd.soStride / 4, cd.posAt), v.writes |= OutputsSeen(x, words, cd.outs);
          if (diff && diff < v.bestDiff) v.bestDiff = diff, v.bestTotal = words, v.bestFirst = firstDiff, v.best = p.cand[i];
          c->Unmap(g_stCand[i], 0);
        }
        c->Unmap(g_stRef[i], 0);
      }
      if (same) {
        v.left.push_back(p.cand[i]);
        v.proven = v.proven && compared && tree;
      }
    }
  }
  p.live = false;
  if (v.todo.empty()) EndRound(v);
  else v.state = 0;  // the next batch at a later draw of this VS
}
void PollArgs(Ctx* c) {
  for (size_t i = 0; i < g_argChecks.size();) {
    ArgsCheck& a = g_argChecks[i];
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT h = c->Map(a.st, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (h == DXGI_ERROR_WAS_STILL_DRAWING && ++a.tries < 600) {
      ++i;
      continue;
    }
    if (SUCCEEDED(h)) {
      uint32_t w[10];
      memcpy(w, m.pData, sizeof(w));
      c->Unmap(a.st, 0);
      Args dcs{w[0], w[1], w[2], static_cast<int32_t>(w[3]), w[4]}, ours{w[5], w[6], w[7], static_cast<int32_t>(w[8]), w[9]};
      bool anom = false;
      const Args want = PackArgs(dcs, static_cast<uint32_t>(a.K), &anom, a.ni);
      const bool ok = want == ours;
      if (a.flat) (ok ? g_argsOkFlat : g_argsFailFlat).fetch_add(1, std::memory_order_relaxed);
      else (ok ? g_argsOk : g_argsFail).fetch_add(1, std::memory_order_relaxed);
      // every FAIL and anomaly is logged; the OKs of the first checks only, per pass kind (then one every
      // kArgsCheckEvery frames would fill the log over a long session)
      static int okLogged[2] = {};
      if (!ok || anom || okLogged[a.flat] < 2 * kArgsChecks) {
        if (ok && !anom) ++okLogged[a.flat];
        vbsp::Note("bb pack args check K=%d%s: DCS (%u, %u, %u, %d, %u) -> ours (%u, %u, %u, %d, %u): %s%s", a.K,
                   a.flat ? " flat" : "", dcs.idx, dcs.inst, dcs.startIdx, dcs.baseVtx, dcs.startInst, ours.idx, ours.inst,
                   ours.startIdx, ours.baseVtx, ours.startInst, ok ? "OK" : "FAIL",
                   anom ? " (DCS's arguments are an anomaly: empty draw)" : "");
      }
      if (!ok || anom) LatchOff(ok ? kOffAnomaly : kOffArgs);  // the worker logs "OFF for this session" (WorkerStatus)
    }
    RelP(a.st);
    g_argChecks.erase(g_argChecks.begin() + i);
  }
}
// The anomaly counter, read back about once a second (every 90 frames).
void PollAnomalies(Ctx* c, uint64_t frame) {
  if (!g_ringReady.load(std::memory_order_relaxed) || !g_anomSt) return;
  if (g_anomPending) {
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT h = c->Map(g_anomSt, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (h == DXGI_ERROR_WAS_STILL_DRAWING) return;
    if (SUCCEEDED(h)) {
      uint32_t v[3] = {};
      memcpy(v, m.pData, 12);
      c->Unmap(g_anomSt, 0);
      g_anomalies.store(v[0], std::memory_order_relaxed);
      if (v[0] && g_off.load(std::memory_order_relaxed) == kOffNone) {
        LatchOff(kOffAnomaly);
        vbsp::Note("bb pack: anomalies: %u argument records were not a billboard draw the packed draw reproduces (index "
                   "count other than the mesh's, a start index or a base vertex)", v[0]);
      }
      static uint32_t lastInst = 0;
      c_inst.fetch_add(static_cast<uint32_t>(v[1] - lastInst), std::memory_order_relaxed);  // 32-bit wrap safe
      lastInst = v[1];
      g_maxN.store(v[2], std::memory_order_relaxed);
    }
    g_anomPending = false;
    g_anomFrame = frame;
    return;
  }
  if (frame - g_anomFrame >= 90 && c_converts.load(std::memory_order_relaxed)) {
    c->CopyResource(g_anomSt, g_anom);
    g_anomPending = true;
  }
}

int MirrorOf(ID3D11Device* d, ID3D11Buffer* b) {
  for (size_t i = 0; i < g_mirrors.size(); ++i)
    if (g_mirrors[i].src == b) return g_mirrors[i].off ? -1 : static_cast<int>(i);
  if (g_mirrors.size() >= kMaxMirrors) return -1;
  Mirror m;
  b->AddRef();
  m.src = b;
  D3D11_BUFFER_DESC bd{};
  b->GetDesc(&bd);
  D3D11_BUFFER_DESC md{bd.ByteWidth, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0,
                       D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
  if (bd.ByteWidth == 0 || bd.ByteWidth > kMaxMirrorBytes || bd.ByteWidth % 4 || FAILED(d->CreateBuffer(&md, nullptr, &m.copy))) {
    m.off = true;
  } else {
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_R32_TYPELESS, sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    sv.BufferEx.FirstElement = 0, sv.BufferEx.NumElements = bd.ByteWidth / 4, sv.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    if (FAILED(d->CreateShaderResourceView(m.copy, &sv, &m.srv))) m.off = true;
  }
  vbsp::Note("bb pack: DCS argument buffer %p: %u bytes, usage %d, bind 0x%x, misc 0x%x -> %s", static_cast<void*>(b),
             bd.ByteWidth, static_cast<int>(bd.Usage), bd.BindFlags, bd.MiscFlags,
             m.off ? "NOT mirrored (its billboard draws stay unpacked)" : "mirrored for the batched conversion");
  g_mirrors.push_back(m);
  return m.off ? -1 : static_cast<int>(g_mirrors.size()) - 1;
}
// A selected G-buffer pass begins (vb_spread.h PassBegin, render thread): which execution it is; last frame's records
// become the ones to convert.
void PassBegin(void* pass, uint64_t frame) {
  if (frame != g_psFrame) g_psFrame = frame, g_occ.clear();
  int occ = 0;
  bool found = false;
  for (auto& o : g_occ)
    if (o.first == pass) occ = ++o.second, found = true;
  if (!found) g_occ.emplace_back(pass, 0);
  g_curPs = -1;
  for (size_t i = 0; i < g_ps.size(); ++i)
    if (g_ps[i].pass == pass && g_ps[i].occ == occ) g_curPs = static_cast<int>(i);
  if (g_curPs < 0) {
    // v3 (live v2: a view switch made new pass objects; with the table full at 64 and nothing recycled, every
    // billboard draw of the new view stayed unpacked): reuse an entry no execution used for kPsStale frames
    for (size_t i = 0; i < g_ps.size() && g_curPs < 0; ++i)
      if (g_ps[i].lastFrame + kPsStale < frame) {
        g_ps[i] = PassSt();
        g_curPs = static_cast<int>(i);
        c_psRecycled.fetch_add(1, std::memory_order_relaxed);
      }
    if (g_curPs < 0) {
      if (g_ps.size() >= kMaxPs) {
        c_psFull.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      g_ps.push_back(PassSt());
      g_psLive.store(g_ps.size(), std::memory_order_relaxed);
      g_curPs = static_cast<int>(g_ps.size()) - 1;
    }
    g_ps[g_curPs].pass = pass, g_ps[g_curPs].occ = occ;
  }
  PassSt& ps = g_ps[g_curPs];
  ps.lastFrame = frame;
  if (!ps.cur.empty()) ps.last.swap(ps.cur);
  ps.cur.clear();
  ps.conv.clear();
  ps.tried = false;
  ps.other = -1;
}
// The batched conversion (render thread, at the first billboard draw of a pass execution): DCS's argument buffers
// mirrored, the record table uploaded, ONE dispatch writes our arguments for every record of last frame's execution.
// flat: a flat shadow pass execution (its GPU ms go to flat_prep_ms, the G-buffer's to prep_ms).
void Convert(Ctx* c, ID3D11Device* d, PassSt& ps, int ki, bool flat) {
  ps.tried = true;
  if (ps.last.empty()) return;
  int local[kMirrors];
  int nm = 0;
  std::vector<uint32_t> table(2, 0);
  for (const Ent& e : ps.last) {
    if (static_cast<int>(ps.conv.size()) >= kMaxEnt) break;
    const int m = MirrorOf(d, e.buf);
    if (m < 0) continue;
    int l = -1;
    for (int k = 0; k < nm; ++k)
      if (local[k] == m) l = k;
    if (l < 0) {
      if (nm >= kMirrors) continue;
      local[nm] = m, l = nm++;
    }
    table.push_back(static_cast<uint32_t>(l) | e.ni << 8);
    table.push_back(e.off);
    ps.conv.push_back(e);
  }
  if (ps.conv.empty()) return;
  const int n = static_cast<int>(ps.conv.size());
  if (g_ringNext + n > kSlots) g_ringNext = 0;
  ps.base = g_ringNext;
  g_ringNext += n;
  table[0] = static_cast<uint32_t>(n), table[1] = static_cast<uint32_t>(ps.base);
  const int ts0 = (vbsp::g_rt.timing & 1) ? vbsp::Stamp(c, d) : -1;
  for (int k = 0; k < nm; ++k) c->CopySubresourceRegion(g_mirrors[local[k]].copy, 0, 0, 0, 0, g_mirrors[local[k]].src, 0, nullptr);
  const D3D11_BOX tb{0, 0, 0, static_cast<UINT>(table.size() * 4), 1, 1};
  c->UpdateSubresource(g_ents, 0, &tb, table.data(), 0, 0);
  ID3D11ComputeShader* dcsCs = nullptr;
  ID3D11ShaderResourceView* dcsSrv[5] = {};
  ID3D11UnorderedAccessView* dcsUav[2] = {};
  c->CSGetShader(&dcsCs, nullptr, nullptr);
  c->CSGetShaderResources(0, 5, dcsSrv);
  c->CSGetUnorderedAccessViews(0, 2, dcsUav);
  ID3D11ShaderResourceView* srv[5] = {};
  for (int k = 0; k < nm; ++k) srv[k] = g_mirrors[local[k]].srv;
  srv[4] = g_entsSrv;
  ID3D11UnorderedAccessView* u[2] = {g_uavOut, g_anomUav};
  c->CSSetShader(g_cs[ki].load(), nullptr, 0);
  c->CSSetShaderResources(0, 5, srv);
  c->CSSetUnorderedAccessViews(0, 2, u, nullptr);
  c->Dispatch(static_cast<UINT>((n + 63) / 64), 1, 1);
  const UINT keep[2] = {~0u, ~0u};
  c->CSSetUnorderedAccessViews(0, 2, dcsUav, keep);
  c->CSSetShaderResources(0, 5, dcsSrv);
  c->CSSetShader(dcsCs, nullptr, 0);
  Rel(dcsCs), Rel(dcsUav[0]), Rel(dcsUav[1]);
  for (ID3D11ShaderResourceView* v : dcsSrv) Rel(v);
  if (ts0 >= 0) vbsp::AddPair(ts0, vbsp::Stamp(c, d), flat ? vbsp::kPairPrepFlat : vbsp::kPairPrep);  // REVIEW_R10 #5
  c_converts.fetch_add(1, std::memory_order_relaxed);
  c_convRecords.fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
}

// Between top-level passes (vb_spread.h FrameStep, render thread): the read-backs.
void FrameStep(Ctx* c, ID3D11Device* d, uint64_t frame) {
  PollMeshes(c, d);
  PollProbe(c);
  if (!g_argChecks.empty()) PollArgs(c);
  PollAnomalies(c, frame);
}

// At a billboard draw (vb_spread.h DrawPre, after Identify, render thread, under early_shaders.h's SEH frame).
// vb / vbStride / vbOff: DCS's slot-0 binding; ib, ibFmt, ibOff: DCS's IB; args / argsOff: DCS's argument buffer.
// flat: the draw is in the flat shadow pass (k16flat: the flat set, its own counters).
// True: the draw is packed (VS, IB, VB swapped, *argsOut / *argsOutOff = our slot); DrawPost puts DCS's back.
bool DrawPre(Ctx* c, ID3D11Device* d, int K, UINT stride, uint64_t frame, ID3D11Buffer* vb, UINT vbStride, UINT vbOff,
             ID3D11Buffer* ib, DXGI_FORMAT ibFmt, UINT ibOff, ID3D11Buffer* args, UINT argsOff, ID3D11Buffer** argsOut,
             UINT* argsOutOff, bool flat, UINT nVtx, UINT nIdx) {
  g_rt.active = g_rt.vsSwapped = g_rt.ibSwapped = false;
  const int ki = KIndex(K);
  if (ki < 0 || !args || g_off.load(std::memory_order_relaxed) != kOffNone) return false;
  // No candidate (a scan of a cache DCS had not filled yet, read again after the next mission event): the draw stays
  // stock and its VS is not probed, so no VS is marked "no match" (state 3) and no probe buffer is sized before the
  // rescan's candidates are known (REVIEW_R1 #8). The flat pass: the flat set the same way (not read yet, being built,
  // empty, or refused for a shadow PS reading SV_PrimitiveID).
  const bool setReady = flat ? g_fscanned.load(std::memory_order_acquire) && g_nFCands.load(std::memory_order_acquire) > 0 &&
                                   g_fkReady[ki].load(std::memory_order_acquire) && !g_flatPrimId.load(std::memory_order_relaxed)
                             : g_scanned.load(std::memory_order_acquire) && g_nCands.load(std::memory_order_acquire) > 0 &&
                                   g_kReady[ki].load(std::memory_order_acquire);
  if (!setReady || !g_ringReady.load(std::memory_order_acquire) || !g_cs[ki].load(std::memory_order_relaxed)) {
    Stock(c_stockCands, flat);
    return false;
  }
  ID3D11VertexShader* vs = nullptr;
  c->VSGetShader(&vs, nullptr, nullptr);
  if (!vs) {
    Stock(c_stockState, flat);
    return false;
  }
  int vi = FindVs(vs, flat);
  if (vi < 0) {
    const int slot = g_vs.size() >= 64 ? EvictVs(frame) : -1;
    if (g_vs.size() >= 64 && slot < 0) {
      vs->Release();
      Stock(c_stockVs, flat);
      return false;
    }
    VsEntry e;
    vs->AddRef();
    e.dcs = vs;
    e.flat = flat;
    if (slot >= 0) {
      g_vs[slot] = e;
      vi = slot;
    } else {
      g_vs.push_back(e);
      vi = static_cast<int>(g_vs.size()) - 1;
    }
    g_vsSeen.fetch_add(1, std::memory_order_relaxed);
  }
  g_vs[vi].lastFrame = frame;
  if (g_curPs < 0) {  // the pass-execution table is full (kMaxPs live entries): not tracked
    vs->Release();
    Stock(c_stockState, flat);
    return false;
  }
  if (g_vs[vi].state == 3) {  // no candidate reproduces this VS (live: varyhouse5.1.decomposed buildings, vertices
    vs->Release();            // fetched by SV_VertexID, with a billboard-shaped IA state left bound): not a billboard
    Stock(c_stockNoMatch, flat);
    return false;
  }
  PassSt& ps = g_ps[g_curPs];
  // DCS's other stages (once per pass execution): a GS / HS / DS or stream output at the billboard draw is not the case
  // the patch was proven on
  if (ps.other < 0) {
    ID3D11GeometryShader* gs = nullptr;
    ID3D11HullShader* hs = nullptr;
    ID3D11DomainShader* ds = nullptr;
    c->GSGetShader(&gs, nullptr, nullptr);
    c->HSGetShader(&hs, nullptr, nullptr);
    c->DSGetShader(&ds, nullptr, nullptr);
    ID3D11Buffer* so[4] = {};
    c->SOGetTargets(4, so);
    ps.other = gs || hs || ds || so[0] || so[1] || so[2] || so[3] ? 1 : 0;
    Rel(gs), Rel(hs), Rel(ds);
    for (ID3D11Buffer* b : so) Rel(b);
  }
  if (ps.other == 1) {
    if (g_vs[vi].state != 4) {
      g_vs[vi].state = 4;
      g_vsRefused.fetch_add(1, std::memory_order_relaxed);
      vbsp::Note("bb pack: DCS VS %p: a GS / HS / DS or stream output is bound at its billboard draw: stays unpacked",
                 static_cast<void*>(vs));
    }
    vs->Release();
    Stock(c_stockState, flat);
    return false;
  }
  // (b) the arguments: one batched conversion at the first billboard draw of this pass execution (last frame's
  // records); this draw's record kept for the next frame
  if (!ps.tried) Convert(c, d, ps, ki, flat);
  int rec = -1;
  for (size_t i = 0; i < ps.conv.size(); ++i)
    if (ps.conv[i].buf == args && ps.conv[i].off == argsOff && ps.conv[i].ni == nIdx) rec = static_cast<int>(i);
  bool kept = false;
  for (const Ent& e : ps.cur) kept = kept || (e.buf == args && e.off == argsOff && e.ni == nIdx);
  // A smaller mesh's record only once its shader is known as a tree's: another mesh of that size with other arguments would count as an
  // anomaly and turn the packing off.
  if (!kept && (nIdx == kIdx || g_vs[vi].state == 2) && ps.cur.size() < static_cast<size_t>(kMaxEnt) && MirrorOf(d, args) >= 0) ps.cur.push_back({args, argsOff, nIdx});
  VsEntry& v = g_vs[vi];
  Mesh* m = GetMesh(c, d, vb, ib, K, stride, frame, nVtx, nIdx);
  if (!m) {
    vs->Release();
    Stock(c_stockMesh, flat);
    return false;
  }
  if (v.state == 0 && !g_probe.live && FreshDraw(v, args, argsOff, frame))
    IssueProbe(c, d, vi, ki, *m, vb, vbStride, vbOff, ib, ibFmt, ibOff, args, argsOff);
  ID3D11VertexShader* ours = v.state == 2 && v.cand >= 0 ? Cands(v.flat)[v.cand]->vs[ki].load() : nullptr;
  if (!ours) {
    vs->Release();
    Stock(c_stockVs, flat);
    return false;
  }
  if (v.cardsOnly && MeshCards(vb) != 1) {
    vs->Release();
    Stock(c_stockVs, flat);
    return false;
  }
  if (rec < 0) {  // a record last frame's execution did not have: converted from the next frame on
    vs->Release();
    Stock(c_stockArgs, flat);
    return false;
  }
  const int s = ps.base + rec;
  // the argument check: DCS's 20 bytes AT THIS DRAW against ours (converted at the pass's first billboard draw):
  // proves DCS's arguments were final then. The first kArgsChecks per K, then one every kArgsCheckEvery frames, for the
  // G-buffer passes and the flat shadow pass apart (REVIEW_R10 #1).
  const bool initialCheck = g_argsChecked[flat][ki] < kArgsChecks;
  const uint64_t sinceCheck = frame - g_lastCheckFrame[flat];
  if (initialCheck ||
      (sinceCheck >= kArgsCheckEvery && (rec == static_cast<int>(g_checkSeq[flat] % ps.conv.size()) ||
                                         sinceCheck >= 2 * kArgsCheckEvery))) {
    if (!initialCheck) ++g_checkSeq[flat];
    ++g_argsChecked[flat][ki];
    g_lastCheckFrame[flat] = frame;
    g_lastCheckedRec[flat] = rec;
    ArgsCheck a;
    a.K = K, a.ni = nIdx;
    a.flat = flat;
    D3D11_BUFFER_DESC sd{40, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    if (SUCCEEDED(d->CreateBuffer(&sd, nullptr, &a.st))) {
      const D3D11_BOX db{argsOff, 0, 0, argsOff + 20, 1, 1};
      c->CopySubresourceRegion(a.st, 0, 0, 0, 0, args, 0, &db);
      const D3D11_BOX ob{static_cast<UINT>(s * 20), 0, 0, static_cast<UINT>(s * 20 + 20), 1, 1};
      c->CopySubresourceRegion(a.st, 0, 20, 0, 0, g_argsOut, 0, &ob);
      g_argChecks.push_back(a);
    }
  }
  // (c, d) DCS's VS, IB and VB swapped; DrawPost puts them back
  g_rt.dcsVs = vs;  // the reference VSGetShader took
  ib->AddRef();
  g_rt.dcsIb = ib, g_rt.ibFmt = ibFmt, g_rt.ibOff = ibOff;
  g_rt.cullVs = Cands(v.flat)[v.cand]->cull, g_rt.cand = v.cand, g_rt.ni = nIdx;
  g_rt.active = true;
  c->VSSetShader(ours, nullptr, 0);
  g_rt.vsSwapped = true;
  c->IASetIndexBuffer(m->pib, DXGI_FORMAT_R32_UINT, 0);
  g_rt.ibSwapped = true;
  const UINT vstr = m->stride, po = 0;
  c->IASetVertexBuffers(0, 1, &m->pvb, &vstr, &po);
  *argsOut = g_argsOut;
  *argsOutOff = static_cast<UINT>(s * 20);
  (flat ? c_packedFlat : c_packed).fetch_add(1, std::memory_order_relaxed);
  return true;
}
// After DCS's draw (vb_spread.h DrawPost, before it puts the VB back).
void DrawPost(Ctx* c) {
  if (!g_rt.active) return;
  // active cleared only after both are back: a fault in between (vb_spread.h PostAbort -> Abort) puts them back again
  if (g_rt.vsSwapped) c->VSSetShader(g_rt.dcsVs, nullptr, 0);
  if (g_rt.ibSwapped) c->IASetIndexBuffer(g_rt.dcsIb, g_rt.ibFmt, g_rt.ibOff);
  g_rt.vsSwapped = g_rt.ibSwapped = false;
  g_rt.active = false;
  RelP(g_rt.dcsVs), RelP(g_rt.dcsIb);
}
// A fault inside DrawPre (early_shaders.h Pre's handler, its own SEH frame, before DCS's draw): DCS's state back so
// that the draw about to run is DCS's own (a replay's GS / SO / VS / IA, or a packed draw's VS / IB), and packing
// latched off. vb_spread.h puts its slot-0 binding back and drops our argument slot.
void Abort(Ctx* c) {
  LatchOff(kOffFault);
  if (g_probeRestore.active) {
    const ProbeRestore& r = g_probeRestore;
    c->SOSetTargets(0, nullptr, nullptr);
    c->GSSetShader(nullptr, nullptr, 0);
    c->VSSetShader(r.vs, nullptr, 0);
    c->IASetVertexBuffers(0, 1, &r.vb, &r.stride, &r.off);
    c->IASetIndexBuffer(r.ib, r.fmt, r.ibOff);
    RestoreCounts(c, g_probeRestore);
    g_probeRestore.active = false;
  }
  DrawPost(c);
}

// A mission event / a cache reset (vb_spread.h ReleaseCache, render thread or worker after the hooks are out).
std::atomic<bool> g_rescan{false};  // the scan found no candidate: read DCS's cache again (worker, OnConfigure)
std::atomic<bool> g_frescan{false};  // the same for the flat set (k16flat)
void ReleaseMeshes() {
  for (Mesh& m : g_meshes_) ReleaseMesh(m);
  g_meshes_.clear();
  g_ps.clear(), g_occ.clear();  // pass objects and argument buffers are rebuilt at a mission event
  g_psLive = 0;
  g_curPs = -1;
  for (Mirror& m : g_mirrors) RelP(m.src), RelP(m.copy), RelP(m.srv);
  g_mirrors.clear();
  g_meshes = 0, g_meshOk = 0, g_meshFail = 0;
  // A scan without candidates (a cache DCS had not filled yet): the VS entries it marked "no match" are forgotten, the
  // replay buffers (sized for no candidate) released, and the worker reads the cache again (none of this while a
  // replay is in flight: there is none without candidates).
  if (g_scanned.load() && g_nCands.load() == 0 && !g_probe.live && !g_building.load() &&
      g_off.load() == kOffNone) {
    for (VsEntry& v : g_vs) RelP(v.dcs);
    g_vs.clear();
    ReleaseProbeBuffers();
    g_rescan = true;
  }
  // The flat set read without candidates (k16flat): read again at the next OnConfigure with the bit (no flat VS entry
  // was made meanwhile: DrawPre keeps the flat draws stock before asking for one).
  if (g_fscanned.load() && g_nFCands.load() == 0 && !g_flatPrimId.load() && !g_building.load() && g_off.load() == kOffNone)
    g_frescan = true;
}
// Shutdown (worker, hooks out): everything.
void ReleaseAll() {
  g_abort = true;
  if (g_thread) {
    WaitForSingleObject(g_thread, 30000);
    CloseHandle(g_thread);
    g_thread = nullptr;
  }
  g_abort = false;
  g_building = false;
  ReleaseMeshes();
  for (VsEntry& v : g_vs) RelP(v.dcs);
  g_vs.clear();
  for (ArgsCheck& a : g_argChecks) RelP(a.st);
  g_argChecks.clear();
  ReleaseProbeBuffers();
  g_probe = Probe();
  if (g_rt.active) g_rt.active = false;
  RelP(g_rt.dcsVs), RelP(g_rt.dcsIb);
  g_rt.cullVs = {}, g_rt.cand = -1;  // the candidates go: no draw's slots of them stay
  g_psDepth = 0;
  g_nCands = 0;
  for (std::unique_ptr<Cand>& c : g_cands) {
    for (auto& v : c->vs)
      if (ID3D11VertexShader* p = v.exchange(nullptr)) p->Release();
    RelP(c->so);
  }
  g_cands.clear();
  g_nFCands = 0;
  for (std::unique_ptr<Cand>& c : g_fcands) {
    for (auto& v : c->vs)
      if (ID3D11VertexShader* p = v.exchange(nullptr)) p->Release();
    RelP(c->so);
  }
  g_fcands.clear();
  g_fscanned = false;
  g_flatWanted = false;
  g_flatPrimId = false;
  g_frescan = false;
  g_maxSoStride = 0;
  g_scanned = false;
  for (int k = 0; k < kKs; ++k) {
    if (ID3D11ComputeShader* p = g_cs[k].exchange(nullptr)) p->Release();
    g_kReady[k] = false;
    g_fkReady[k] = false;
    g_argsChecked[0][k] = 0;
    g_argsChecked[1][k] = 0;
  }
  g_lastCheckFrame[0] = g_lastCheckFrame[1] = 0;
  g_vendor = -1;
  g_ringReady = false;
  RelP(g_uavOut), RelP(g_entsSrv), RelP(g_ents), RelP(g_anomUav), RelP(g_argsOut), RelP(g_anom), RelP(g_anomSt);
  for (Mirror& m : g_mirrors) RelP(m.src), RelP(m.copy), RelP(m.srv);
  g_mirrors.clear();
  g_ps.clear(), g_occ.clear();
  g_psLive = 0;
  g_meshFailSession = 0;
  g_curPs = -1, g_psFrame = ~0ull;
  g_anomPending = false;
  g_anomFrame = 0;
  g_ringNext = 0;
  g_vsSeen = 0, g_vsIdent = 0, g_vsNoMatch = 0, g_vsRefused = 0, g_argsOk = 0, g_argsFail = 0, g_anomalies = 0;
  g_vsIdentFlat = 0, g_vsNoMatchFlat = 0, g_argsOkFlat = 0, g_argsFailFlat = 0;
  RestoreCounts(nullptr, g_probeRestore);  // a reference a fault left (nothing to bind: DCS's state is not ours here)
  g_probeRestore = ProbeRestore{};
  g_rescan = false;
  g_off = kOffNone;  // Shutdown: the session's latch ends with it
}

// Worker: K applied (vb_spread.h Configure). A K not built yet starts the build thread (the cache scan first); a scan
// that found no candidate is run again after the next mission event (ReleaseMeshes). flat: BillboardPack + 256 (k16flat):
// the flat set is read (once) and built for K too; without it nothing of the flat set is read or made.
void OnConfigure(int K, bool flat = false) {
  const int ki = KIndex(K);
  g_flatWanted = flat;
  if (ki < 0 || g_building.load() || !eshd::g_dev || g_off.load() != kOffNone) return;
  if (g_rescan.load()) {
    g_rescan = false;
    g_scanned = false;
    for (int k = 0; k < kKs; ++k) g_kReady[k] = false;
    Log("bb pack: reading DCS's shader caches again (the last read found no tree shader)");
  }
  if (flat && g_frescan.load()) {
    g_frescan = false;
    g_fscanned = false;
    for (int k = 0; k < kKs; ++k) g_fkReady[k] = false;
    Log("bb pack flat: reading DCS's shader caches again (the last read found no speedtree shadow shader)");
  }
  const bool flatNeeded = flat && !g_flatPrimId.load() && (!g_fscanned.load() || !g_fkReady[ki].load());
  if (g_kReady[ki].load() && !flatNeeded) return;
  if (g_thread) {
    WaitForSingleObject(g_thread, 0);
    CloseHandle(g_thread);
    g_thread = nullptr;
  }
  g_buildK = K;
  g_building = true;
  g_thread = CreateThread(nullptr, 0, &BuildThread, nullptr, 0, nullptr);
  if (!g_thread) {
    g_building = false;
    Log("bb pack: build thread not started: nothing packed");
  } else {
    SetThreadPriority(g_thread, THREAD_PRIORITY_BELOW_NORMAL);
    Log("bb pack: K=%d: building the candidates%s%s%s (DCS's shader caches, read-only) off the render thread", K,
        flatNeeded ? " (and the flat shadow pass's, " : "", flatNeeded ? vbsp::kFlatContract : "", flatNeeded ? ")" : "");
  }
}
// Whether BillboardPack + 256 may act on this adapter (worker, vb_spread.h Configure, every tick the key asks for it):
// NVIDIA only (FlatVendorAllowed, REVIEW_R10 #2); elsewhere the flat set is never read or armed, the G-buffer packing
// is not affected, and the refusal is logged once and said on the status line. The vendor is read once from DCS's
// device (unknown without a device: refused).
bool FlatAllowed() {
  int v = g_vendor.load();
  if (v < 0 && eshd::g_dev) {
    v = 0;
    IDXGIDevice* xd = nullptr;
    if (SUCCEEDED(eshd::g_dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&xd))) && xd) {
      IDXGIAdapter* ad = nullptr;
      DXGI_ADAPTER_DESC desc{};
      if (SUCCEEDED(xd->GetAdapter(&ad)) && ad && SUCCEEDED(ad->GetDesc(&desc))) v = static_cast<int>(desc.VendorId);
      if (ad) ad->Release();
      xd->Release();
    }
    g_vendor = v;
  }
  const bool ok = v >= 0 && FlatVendorAllowed(static_cast<UINT>(v));
  static int logged = -2;
  if (!ok && v >= 0 && logged != v) {  // no device yet: not a refusal worth logging (final audit A7)
    logged = v;
    Log("bb pack flat: BillboardPack + 256 refused on this graphics card (vendor 0x%04x): the flat shadow pass is packed on "
        "NVIDIA (0x%04x) only, where its tail draws were proven; the tree shadows draw as usual, the G-buffer packing is "
        "not affected", v < 0 ? 0 : v, kVendorNvidia);
  }
  return ok;
}
void WorkerLog() {
  std::vector<std::string> lines;
  {
    std::lock_guard<std::mutex> lock(g_logMu);
    lines.swap(g_workerLines);
  }
  for (const std::string& l : lines) Log("%s", l.c_str());
}
// The window's pack fields (vb_spread.h TakeWindow).
void TakeWindow(vbsp::Window& w) {
  auto take = [](std::atomic<uint64_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
  w.packed = take(c_packed), w.pkStockVs = take(c_stockVs), w.pkStockMesh = take(c_stockMesh);
  w.pkStockState = take(c_stockState), w.pkStockCands = take(c_stockCands), w.pkProbes = take(c_probes);
  w.pkVsSeen = g_vsSeen.load(), w.pkVsIdent = g_vsIdent.load(), w.pkVsNoMatch = g_vsNoMatch.load();
  w.pkVsRefused = g_vsRefused.load(), w.pkCands = static_cast<uint64_t>(g_nCands.load());
  w.pkMeshes = g_meshes.load(), w.pkMeshOk = g_meshOk.load(), w.pkMeshFail = g_meshFail.load();
  w.pkArgsOk = g_argsOk.load(), w.pkArgsFail = g_argsFail.load(), w.pkAnom = g_anomalies.load();
  w.pkStockArgs = take(c_stockArgs), w.pkConverts = take(c_converts), w.pkConvRecords = take(c_convRecords);
  w.pkInst = take(c_inst), w.pkMaxN = g_maxN.load();
  w.pkNoMatch = take(c_stockNoMatch), w.pkPsRecycled = take(c_psRecycled), w.pkPsFull = take(c_psFull);
  w.pkPsLive = g_psLive.load(std::memory_order_relaxed);
  w.flatPacked = take(c_packedFlat), w.flatPkStock = take(c_stockFlat);
  w.flatCands = static_cast<uint64_t>(g_nFCands.load()), w.flatIdent = g_vsIdentFlat.load();
  w.flatArgsOk = g_argsOkFlat.load(), w.flatArgsFail = g_argsFailFlat.load();
}
// The status line and the latch's log line (worker, vb_spread.h WorkerLog). wantK: the K configured with the spread on;
// flatWant: the key asks for the flat shadow pass too (+ 256) with that K. With the G-buffer packing on, a flat set
// that packs nothing (refused on this adapter or for a shadow PS, empty, no flat VS identified) is said in brackets
// (REVIEW_R10 #5): "on (flat tree shadows not packed: ...)".
PartStatus g_status{"billboard pack"};
void WorkerStatus(int wantK, bool flatWant, bool wrapped) {
  WorkerLog();
  const int off = g_off.load();
  static int offLogged = kOffNone;
  if (off != kOffNone && off != offLogged) {
    offLogged = off;
    Log("bb pack: OFF for this session (%s): DCS's own tree draws from now on; the spread is not affected",
        off == kOffFault ? "a fault in its draw hook or build thread"
        : off == kOffArgs ? "an argument check differed"
        : off == kOffAnomaly ? "an argument record the packed draw cannot reproduce"
                             : "a speedtree pixel shader reads SV_PrimitiveID");
  }
  const char* s = StatusText(wantK, vbsp::g_disabled.load(), off, g_scanned.load(), g_nCands.load(), g_meshFailSession.load());
  if (flatWant && wantK > 0 && strcmp(s, "on") == 0) {
    const int v = g_vendor.load();
    // (the vendor not read yet: Configure reads it at its tick, before the next status)
    if (const char* f = FlatStatusText(v < 0 || FlatVendorAllowed(static_cast<UINT>(v)), g_flatPrimId.load(), g_fscanned.load(),
                                       g_nFCands.load(), g_vsIdentFlat.load(), g_vsNoMatchFlat.load()))
      s = f;
  }
  if (wrapped && strncmp(s, "on", 2) == 0) s = vbsp::kWrappedText;
  g_status.Set(s);
}

}  // namespace bbpk
