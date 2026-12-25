// Constants, the reasons a draw stays stock, which execution is which view
// Part of gb_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Constants, scope, reasons
// ---------------------------------------------------------------------------
constexpr uint32_t kCbOff = 0x90, kCbLen = 0x130, kPsoCb = 0xfc;
constexpr uint32_t kMatrixCb = 0x20, kMatrixLen = 0x40;  // mat+0xb0..0xef = item+0x60..0x9c
constexpr uint32_t kRatioCb = 0x80, kRatioLen = 12;      // mat+0x110..0x11b
constexpr uint32_t kDbgBits = 0x1 | 0x4 | 0x10 | 0x20 | 0x40;  // renderer+0x2120: skips (0x20: no sbPositions set)
constexpr int kSlots = 8;       // slots s < 4: the scope's executions; s + 4: the cockpit execution of slot s's view
constexpr int kScopeSlots = 4;
constexpr int kMaxSegments = 16;          // array size; [Model] GBufferRecorderMaxSegments (default 12) caps a job
constexpr uint32_t kDefaultMaxSeg = 12;
constexpr uint32_t kDefaultIsland = 30;
constexpr size_t kMaxItems = 1 << 15;
constexpr int kThreads = 3;               // per job: the primary worker and up to 2 helpers (stage A and recording)
constexpr uint32_t kTSets = 1 << 15;      // texture sets of the candidate draws, per stage-A thread
constexpr uint32_t kTViews = 1 << 15;     // PS views of the candidate draws, per stage-A thread
constexpr uint32_t kTMisses = 2048, kTRefresh = 1024, kTDedupe = 4096;  // per thread
constexpr uint32_t kPreMatTable = 1 << 12;
constexpr uint32_t kPreChunk = 32;        // items per stage-A chunk
constexpr double kPreWaitUs = 20000.0;    // the primary waits this long for a helper's last chunk
constexpr uint32_t kSplitMinDraws = 192;  // fewer recorded draws: one worker records them all
constexpr int kMaxPieces = kMaxSegments + kThreads;
constexpr uint32_t kMaxTex = 32;           // texture handles per material (mat+0x2d8)
constexpr int kMaxPsTex = 12;              // texture records a key's pass reads
constexpr uint32_t kRecWords = 8;          // 512 texture records per shader
constexpr uint32_t kMaxRecords = 64 * kRecWords;
constexpr uint32_t kMaxAnim = 32;
constexpr uint32_t kMatTable = 1 << 14;    // powers of two
constexpr uint32_t kMaxMats = 1 << 13;
constexpr uint32_t kShaderTable = 1 << 12;
constexpr uint32_t kMaxShaders = 1 << 11;
constexpr uint32_t kDedupe = 1 << 16;
constexpr uint32_t kWantTable = 512;  // power of two
constexpr uint32_t kMeshCache = 1 << 13;
constexpr uint32_t kMaxWants = 64;
constexpr uint32_t kMaxReadWants = 64;
constexpr uint32_t kMaxMisses = 4096;
constexpr uint32_t kMaxRefresh = 4096;
constexpr uint32_t kMaxSegEnts = 1 << 16;
constexpr uint32_t kMaxSegPairs = 1 << 16;
constexpr uint32_t kMaxSegMats = 1 << 14;
constexpr uint32_t kMaxSegPages = 4096;
constexpr uint32_t kMaxRestores = 1 << 15;
constexpr int kProbesPerPass = 64;
constexpr size_t kKeyTable = 4096, kReadsTable = 4096, kMeshTable = 32768;  // powers of two
constexpr UINT kVp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
constexpr UINT kSrvSlots = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
constexpr UINT kSampSlots = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
// DX11StateManager's sampler pool, bound at s5-s15 on every stage (samplers11.hlsl USE_SAMPLERSTATEPOOL)
// [V R19 2.3]. Per execution: read at the front entry, checked at every exec entry, bound in each list's prologue.
constexpr UINT kPoolFirst = 5;
constexpr uint32_t kPoolMask = ((1u << kSampSlots) - 1) & ~((1u << kPoolFirst) - 1);
constexpr UINT kCbSlots = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;
constexpr UINT kRtv = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
constexpr UINT kCtx0 = 6;  // b6 cPerFrame, b7 cPerView, b8 cAmbientMap [V common/context.hlsl, AmbientCube.hlsl]
constexpr uint8_t kNoSeg = 0xff;
shrec::WorkLoad g_load;  // this recorder's worker regions (shadow_rec.h)
shrec::ClassCensus g_census;  // texture classes the table refused (shadow_rec.h)

// [Model] GBufferRecorderScope: bits 0-15 = executions by ordinal, bit 16 = A2C.
enum : uint32_t { kScopeExec = 0xffff, kScopeA2c = 1u << 16 };
constexpr uint32_t kDefaultScope = (1u << 2) | kScopeA2c;

// The scoped ordinal of slot s (the s-th set bit, at most kScopeSlots), or -1.
inline int OrdinalOfSlot(uint32_t scope, int s) {
  if (s < 0 || s >= kScopeSlots) return -1;
  int k = 0;
  for (int o = 0; o < 16; ++o)
    if (scope & (1u << o)) {
      if (k == s) return o;
      ++k;
    }
  return -1;
}
// The slot of ordinal o under scope, or -1.
inline int SlotOfOrdinal(uint32_t scope, int o) {
  if (o < 0 || o > 15 || !(scope & (1u << o))) return -1;
  int k = 0;
  for (int b = 0; b < o; ++b) k += (scope >> b) & 1;
  return k < kScopeSlots ? k : -1;
}

// ---- Execution identity (R24 2) ----
// GraphicsCore's render graph: per collection k (the item vector [rg+0x438] +
// k * 24, the resource node with word +0x38 = k) one descriptor at
// [rg+0x408] + k * 0x6d8: the shading model (word +0), the scene context
// (+0x10, 0x588 bytes) and the viewport tag (dword +0x690) given to
// addGBufferPass [V 0x56a60 pushes node and descriptor together; 0x40a20
// copies +0 and +0x690; the collection dump 0x50fa4 reads node k, descriptor
// k and vector k together].
constexpr uint32_t kCollDescs = 0x408, kCollStride = 0x6d8, kCollTag = 0x690;
constexpr uint16_t kSmGbuffer = 0, kSmDecal = 3, kSmCockpit = 4;  // SM_GBUFFER_PBR, _DECAL, _COCKPIT [V string table]
struct CollKey {
  uint16_t sm = 0, rank = 0;  // rank: earlier descriptors with the same model and tag
  uint32_t tag = 0;
  bool ok = false;
  const void* vol = nullptr;  // the collection's ClippingVolume (+0x8; not part of the identity)
  uint16_t vrank = 0;         // earlier descriptors with the same model and volume
};
inline bool SameKey(const CollKey& a, const CollKey& b) {
  return a.ok == b.ok && (!a.ok || (a.sm == b.sm && a.tag == b.tag && a.rank == b.rank));
}
inline uint32_t CollHash(const CollKey& k) {
  return k.ok ? (static_cast<uint32_t>(k.sm) << 24 ^ static_cast<uint32_t>(k.rank) << 16 ^ k.tag * 0x9E3779B1u) | 1u
              : 0u;
}
// The key of descriptor idx of an array of count descriptors. Plain.
inline bool CollKeyAt(const uint8_t* descs, size_t count, uint32_t idx, CollKey* out) {
  *out = CollKey();
  if (!descs || idx >= count) return false;
  const uint8_t* d = descs + static_cast<size_t>(idx) * kCollStride;
  out->sm = *reinterpret_cast<const uint16_t*>(d);
  out->tag = *reinterpret_cast<const uint32_t*>(d + kCollTag);
  out->vol = *reinterpret_cast<const void* const*>(d + 8);
  for (uint32_t k = 0; k < idx; ++k) {
    const uint8_t* e = descs + static_cast<size_t>(k) * kCollStride;
    if (*reinterpret_cast<const uint16_t*>(e) != out->sm) continue;
    if (*reinterpret_cast<const uint32_t*>(e + kCollTag) == out->tag) ++out->rank;
    if (*reinterpret_cast<const void* const*>(e + 8) == out->vol) ++out->vrank;
  }
  out->ok = true;
  return true;
}
// Descriptor idx has key `want` (cheap fields first). Plain.
inline bool CollIsAt(const uint8_t* descs, size_t count, uint32_t idx, const CollKey& want) {
  if (!want.ok || !descs || idx >= count) return false;
  const uint8_t* d = descs + static_cast<size_t>(idx) * kCollStride;
  if (*reinterpret_cast<const uint16_t*>(d) != want.sm || *reinterpret_cast<const uint32_t*>(d + kCollTag) != want.tag)
    return false;
  CollKey k;
  return CollKeyAt(descs, count, idx, &k) && k.rank == want.rank;
}
// The index of the descriptor with key `want`, or -1. Plain.
inline int CollFindIn(const uint8_t* descs, size_t count, const CollKey& want) {
  if (!want.ok || !descs) return -1;
  uint32_t rank = 0;
  for (size_t k = 0; k < count && k <= 0xffff; ++k) {
    const uint8_t* e = descs + k * kCollStride;
    if (*reinterpret_cast<const uint16_t*>(e) != want.sm || *reinterpret_cast<const uint32_t*>(e + kCollTag) != want.tag)
      continue;
    if (rank++ == want.rank) return static_cast<int>(k);
  }
  return -1;
}
// The view's collection by (model, ClippingVolume, vrank): the volume is the
// view object's own (`addGBufferPass`'s ClippingVolume& is a member of the
// viewport [V SR 0x3abc3: r12+0x30]), stable across frames while collection
// indexes move when other views add collections (R24 13). Index or -1. Plain.
inline int CollFindVolIn(const uint8_t* descs, size_t count, uint16_t sm, const void* vol, uint16_t vrank) {
  if (!descs || !vol) return -1;
  uint32_t r = 0;
  for (size_t k = 0; k < count && k <= 0xffff; ++k) {
    const uint8_t* e = descs + k * kCollStride;
    if (*reinterpret_cast<const uint16_t*>(e) != sm || *reinterpret_cast<const void* const*>(e + 8) != vol) continue;
    if (r++ == vrank) return static_cast<int>(k);
  }
  return -1;
}

// The render graph's descriptor array. Plain.
inline const uint8_t* CollDescs(const void* rg, size_t* count) {
  const uint8_t* b = *reinterpret_cast<const uint8_t* const*>(static_cast<const uint8_t*>(rg) + kCollDescs);
  const uint8_t* e = *reinterpret_cast<const uint8_t* const*>(static_cast<const uint8_t*>(rg) + kCollDescs + 8);
  *count = b && e > b && (e - b) % kCollStride == 0 ? static_cast<size_t>(e - b) / kCollStride : 0;
  return *count ? b : nullptr;
}

// The scope's executions as identities. A frame's G-buffer executions in
// order: the non-cockpit ones by position (the scope bits' ordinals), the
// cockpit ones apart. A base frame has no more non-cockpit executions than
// the frame before (MFD frames add theirs); its sequence binds the slots once
// two base frames in a row agree.
constexpr int kSeqMax = 16, kSeqCockpit = 8;
struct FrameSeq {
  uint32_t n = 0, nck = 0;  // non-cockpit and cockpit executions (all, beyond the arrays too)
  CollKey id[kSeqMax];
  CollKey ck[kSeqCockpit];
};
inline void SeqAdd(FrameSeq& s, const CollKey& k) {
  if (k.ok && k.sm == kSmCockpit) {
    if (s.nck < static_cast<uint32_t>(kSeqCockpit)) s.ck[s.nck] = k;
    ++s.nck;
    return;
  }
  if (s.n < static_cast<uint32_t>(kSeqMax)) s.id[s.n] = k;
  ++s.n;
}
inline bool SameSeq(const FrameSeq& a, const FrameSeq& b) {
  if (a.n != b.n || a.nck != b.nck) return false;
  for (uint32_t k = 0; k < a.n && k < static_cast<uint32_t>(kSeqMax); ++k)
    if (!SameKey(a.id[k], b.id[k])) return false;
  for (uint32_t k = 0; k < a.nck && k < static_cast<uint32_t>(kSeqCockpit); ++k)
    if (!SameKey(a.ck[k], b.ck[k])) return false;
  return true;
}
struct Binder {
  FrameSeq cur, base;
  uint32_t prevN = 0, stable = 0;
  uint64_t frames = 0, baseFrames = 0, extraFrames = 0, commits = 0;
};
// The frame in b.cur ended. True when b.base is a confirmed base sequence
// (the slots are (re)bound from it). b.cur is cleared.
inline bool EndFrame(Binder& b) {
  bool commit = false;
  if (b.cur.n || b.cur.nck) {
    ++b.frames;
    const bool isBase = b.cur.n > 0 && (b.prevN == 0 || b.cur.n <= b.prevN);
    b.prevN = b.cur.n;
    if (isBase) {
      ++b.baseFrames;
      if (b.stable && SameSeq(b.cur, b.base)) {
        if (b.stable < 0xffff) ++b.stable;
      } else {
        b.base = b.cur;
        b.stable = 1;
      }
      commit = b.stable >= 2;
    } else {
      ++b.extraFrames;
    }
  }
  b.cur = FrameSeq();
  if (commit) ++b.commits;
  return commit;
}
// Identity is ambiguous when two executions of a frame share model and tag
// (the tag is not per view in every scene: a user mission showed all four
// main views with tag 0x1f4, R24 11). Then the scope falls back to plain
// ordinals.
inline bool SeqAmbiguous(const FrameSeq& s) {
  const uint32_t n = s.n < static_cast<uint32_t>(kSeqMax) ? s.n : static_cast<uint32_t>(kSeqMax);
  for (uint32_t a = 0; a < n; ++a)
    for (uint32_t b = a + 1; b < n; ++b)
      if (s.id[a].ok && s.id[b].ok && s.id[a].sm == s.id[b].sm && s.id[a].tag == s.id[b].tag) return true;
  const uint32_t m = s.nck < static_cast<uint32_t>(kSeqCockpit) ? s.nck : static_cast<uint32_t>(kSeqCockpit);
  for (uint32_t a = 0; a < m; ++a)
    for (uint32_t b = a + 1; b < m; ++b)
      if (s.ck[a].ok && s.ck[b].ok && s.ck[a].tag == s.ck[b].tag) return true;
  return false;
}
// The G-buffer graph to follow: a new graph replaces the followed one once
// that one had no render entry for staleTicks (DCS rebuilt its render graph,
// e.g. another mission: the old pointer never renders again, so the frame
// never ended and the ordinal never reset; R24 11). True when it changed.
inline bool FollowGraph(void*& followed, int64_t followedEntry, void* rg, int64_t now, int64_t staleTicks) {
  if (!rg || rg == followed) return false;
  if (followed && now - followedEntry < staleTicks) return false;
  followed = rg;
  return true;
}
// A bound slot whose execution has not run for staleTicks while other G-buffer
// executions did (its identity matches nothing any more).
inline bool SlotStarved(bool bound, int64_t lastPass, int64_t boundAt, int64_t now, int64_t staleTicks,
                        bool executionsRan) {
  if (!bound || !executionsRan) return false;
  const int64_t last = lastPass > boundAt ? lastPass : boundAt;
  return now - last > staleTicks;
}

// ---- Quad-view executions (R24 12) ----
// The culling hook classifies each collect call's collections (the same
// descriptors as the render graph's) into the quad views' peripheral/focus
// pairs and publishes their ClippingVolumes (every pass of one view shares
// its volume). An execution of another view (an F-4's extra views: 68
// collections and 12 G-buffer executions per frame in the user's scene, or an
// MFD sensor view) is then not counted: scope bit o is the o-th non-cockpit
// execution of a quad view, as in F2 without extra views. Without a
// classification (no quad session) every execution counts, as before.
constexpr int kQuadVols = 16;
struct QuadSet {
  const void* vol[kQuadVols] = {};
  int n = 0;
  bool Has(const void* v) const {
    for (int i = 0; i < n; ++i)
      if (vol[i] == v) return true;
    return false;
  }
};
// An execution counts toward the ordinals: no set, its key unread, or one of the set's volumes.
inline bool CountsAsQuad(const QuadSet& q, const CollKey& k) { return q.n == 0 || !k.ok || q.Has(k.vol); }
// Seqlock-published set (writer: the culling thread; reader: the render thread at its render entry).
std::atomic<uint32_t> g_qvSeq{0};
std::atomic<int64_t> g_qvQpc{0};
QuadSet g_qvPub;
inline void PublishQuadVolumes(const void* const* vols, int n, int64_t qpc) {
  const uint32_t s0 = g_qvSeq.load(std::memory_order_relaxed);
  g_qvSeq.store(s0 + 1, std::memory_order_release);
  std::atomic_thread_fence(std::memory_order_release);
  g_qvPub.n = 0;
  for (int i = 0; i < n && g_qvPub.n < kQuadVols; ++i)
    if (vols[i] && !g_qvPub.Has(vols[i])) g_qvPub.vol[g_qvPub.n++] = vols[i];
  g_qvQpc.store(qpc, std::memory_order_relaxed);
  g_qvSeq.store(s0 + 2, std::memory_order_release);
}
// The published set if it is at most maxAgeTicks old (else empty: count every execution).
inline QuadSet ReadQuadVolumes(int64_t now, int64_t maxAgeTicks) {
  QuadSet q;
  for (int tries = 0; tries < 4; ++tries) {
    const uint32_t s0 = g_qvSeq.load(std::memory_order_acquire);
    if (s0 & 1) continue;
    q = g_qvPub;
    const int64_t at = g_qvQpc.load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acquire);
    if (g_qvSeq.load(std::memory_order_relaxed) != s0) continue;
    if (!at || now - at > maxAgeTicks) q = QuadSet();
    return q;
  }
  return QuadSet();
}

// The identity of each slot under scope from a base sequence: s < 4 the
// scope's ordinals; s + 4 (cockpit on) the cockpit execution with the same
// tag and rank as slot s's SM_GBUFFER_PBR one.
inline void BindSlots(uint32_t scope, bool cockpit, const FrameSeq& base, CollKey out[kSlots]) {
  for (int s = 0; s < kSlots; ++s) out[s] = CollKey();
  for (int s = 0; s < kScopeSlots; ++s) {
    const int o = OrdinalOfSlot(scope, s);
    if (o < 0 || o >= kSeqMax || static_cast<uint32_t>(o) >= base.n) continue;
    out[s] = base.id[o];
    if (!cockpit || !out[s].ok || out[s].sm != kSmGbuffer) continue;
    for (uint32_t k = 0; k < base.nck && k < static_cast<uint32_t>(kSeqCockpit); ++k)
      if (base.ck[k].ok && base.ck[k].tag == out[s].tag && base.ck[k].rank == out[s].rank) out[s + kScopeSlots] = base.ck[k];
  }
}

// Cockpit slots by view volume (plain ordinals). DCS 2.9.32 gives every world
// G-buffer execution viewport tag 0 and every cockpit execution tag 600 (F-4E
// ramp, 2026-12-03: "executions share a viewport tag: 8 non-cockpit, first tag
// 0x0"; cockpit_ipd.h: tagOther 0), so the identity binding above is always
// dropped in F1 and its cockpit pairing (same tag as the view's world pass)
// never matches. With the quad views known the ordinals skip cockpit
// executions, which then ran stock: 0 cockpit executions recorded. Every pass
// of one view shares its ClippingVolume (R24 12), so the cockpit execution of
// view V goes to cockpit slot s + 4 when scoped slot s last ran an
// SM_GBUFFER_PBR execution on V. The cockpit pass runs before its view's world
// pass, so the volume compared is the slot's from the previous frame (the
// viewport object's own, stable). -1: no such slot. Plain (offline tests).
inline int CockpitSlotByVolume(uint32_t scope, const void* const lvol[kScopeSlots], const uint16_t lsm[kScopeSlots],
                               const void* vol) {
  if (!vol) return -1;
  for (int s = 0; s < kScopeSlots; ++s)
    if (OrdinalOfSlot(scope, s) >= 0 && lvol[s] == vol && lsm[s] == kSmGbuffer) return s + kScopeSlots;
  return -1;
}

enum ItemReason : int {
  kRecorded = 0,
  kRNotModel,
  kRPass,
  kRTransparent,
  kRCockpit,
  kRNoShader,
  kRBlend,
  kRMatExcluded,
  kRAnim,
  kRUnclean,
  kRNoCompile,
  kRKeyPending,
  kRKeyRejected,
  kRKeyCooling,
  kRMeshPending,
  kRMeshRejected,
  kRMeshChanged,
  kRPage,
  kRTexMiss,
  kRTexUnusable,
  kRTexSlot,
  kRTooMany,
  kRForced,
  kRIsland,
  kRSegments,
  kRCockpitMix,
  kROwnship,
  kReasons
};
const char* const kReasonName[kReasons] = {
    "recorded",
    "not a ModelMaterialMT SceneRenderable (terrain, shells, other materials)",
    "model pass number is not 1",
    "transparent material",
    "cockpit technique",
    "no DX11Shader",
    "blend mode not in scope",
    "its material has an item of another pass in this vector",
    "an animated property not replicable",
    "its DX11Shader has an item here that inherits an FX variable, or one not analysed yet",
    "key not compiled by shadow inst yet",
    "key not probed yet",
    "key not recordable",
    "its key's state varied between draws: relearnt after a cooldown",
    "mesh not probed yet",
    "mesh not recordable",
    "mesh differs from its probe",
    "no sbPositions view for the page",
    "a texture not in the texture table yet",
    "a texture not usable (class, swap due, mip-set shape)",
    "a read texture without a PS slot in its key",
    "a job table is full",
    "forced residual (verify stride)",
    "in a run shorter than the island",
    "beyond the segment limit",
    "its material is drawn both in and out of the cockpit here",
    "the ownship (stage 2: DCS draws it between the lists, at the true eye)"
};

// Per execution: every segment executed, or why the whole execution was stock.
enum PassReason : int {
  kPExecuted = 0,
  kPNoJob,
  kPLate,
  kPFailed,
  kPNothing,
  kPIdentity,
  kPTarget,
  kPFlags,
  kPCtx,
  kPRatio,
  kPPool,
  kPNoEntry,
  kPVerifyAa,
  kPVerifyCapture,
  kPOwnship,
  kPassReasons
};
const char* const kPassReasonName[kPassReasons] = {
    "executed",
    "no job (execution or target not learned yet, or no render entry)",
    "job still running at the pass",
    "job failed or faulted",
    "nothing recordable",
    "item vector changed since the job read it",
    "render targets, depth target, viewports or scissors differ",
    "renderer flags differ (rasterizer index or debug bits)",
    "context buffers b6-b8 missing or of another size",
    "frame-buffer or viewport size differs from the learned ratios",
    "the sampler pool s5-s15 differs from the learned one",
    "the front entry did not run",
    "verify: stock vs stock run",
    "verify: targets not captured",
    "ownship stage 2: the job was not built for the locked instance (stage 1 for this execution)"};

// Per segment of an execution that passed the front checks.
enum SegReason : int {
  kSExecuted = 0,
  kSTexture,
  kSGuard,
  kSPage,
  kSCtx,
  kSPool,
  kSFlags,
  kSRedo,
  kSFault,
  kSRtBound,
  kSegReasons
};
const char* const kSegReasonName[kSegReasons] = {
    "executed", "a texture's view changed or a swap is due", "a material's shader-read CB dwords changed",
    "a page's sbPositions view changed", "a context buffer changed", "the sampler pool s5-s15 changed",
    "renderer flags (rasterizer index or debug bits) changed",
    "a texture changed and the re-recorded list was not ready", "fault in the checks",
    "a render-target texture of the segment is a target of the pass"};
