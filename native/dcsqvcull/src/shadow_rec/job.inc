// A job's environment and the job
// Part of shadow_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Environment of a job (DCS's classes and globals; fakes in the tests)
// ---------------------------------------------------------------------------
struct Env {
  void* smrVt = nullptr;     // NGModel ShadowMapRenderable
  void* modelVt = nullptr;   // NGModel ModelMaterialMT
  void* shaderVt = nullptr;  // dx11backend DX11Shader
  uint8_t* const* globals = nullptr;          // &model::globals (GlobalsMT*)
  bool (*compiled)(void* shader, uint64_t tech) = nullptr;  // shadow_inst has the key's compile (pass 0)
  // A2: shadow_inst's pass-0 entry still names the key's VS as DCS's (as the probe required); null = not checked
  bool (*vsCurrent)(void* shader, uint64_t tech, const void* vs) = nullptr;
  // The texture-skip mask slot 5 uses for this material's shader now
  // (shadow_tex.h's lock-free cache, only while the skip runs), or nullptr.
  const shadowtex::MaskEntry* (*maskFor)(uint8_t* mat) = nullptr;
  // shadow_inst's instanced variant of a key's VS, or nullptr (InstancedVs; fakes in the tests).
  ID3D11VertexShader* (*instVs)(const KeyEntry& key) = nullptr;
  gbbatch::TexEnv tex;  // texture classes (any thread), getDesc/compat (render thread: PredictView)
};

// sbPositions of page `page`: slot 5 hands vt[27] the buffer object
// [[[globals]+0x80] + 0x20 + page * 0x30] [V NGModel 0x1777d..0x177a2, the
// copy in shadow_tex.h Draw]; its view is at +0x30 [R17 2.1; every key probe
// checks it against the view DCS's draw bound]. Plain (callers hold SEH).
inline ID3D11ShaderResourceView* PageSrv(const Env& env, uint32_t page) {
  const uint8_t* g = env.globals ? *env.globals : nullptr;
  if (!g) return nullptr;
  const uint8_t* base = *reinterpret_cast<const uint8_t* const*>(g + 0x80);
  if (!base) return nullptr;
  const uint8_t* buf = *reinterpret_cast<const uint8_t* const*>(base + 0x20 + static_cast<size_t>(page) * 0x30);
  return buf ? *reinterpret_cast<ID3D11ShaderResourceView* const*>(buf + 0x30) : nullptr;
}

ID3D11ShaderResourceView* PageSrvGuarded(const Env& env, uint32_t page) {
  __try {
    return PageSrv(env, page);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return nullptr;
  }
}

// ---------------------------------------------------------------------------
// Job: built and recorded on workers
// ---------------------------------------------------------------------------
// Stage A (primary worker): the vector is snapshotted and classified, per
// material and per mesh once (cached for the job), per caster only what
// differs (mesh, page, texture sets, posStructOffset). Phase 1: the
// untextured records are grouped and recorded at once. Phase 2, after the
// render thread's texture snapshot: the textured records likewise. With
// splitting on, up to kThreads - 1 helper workers (by the cascade's caster
// count and lateness) read caster chunks in stage A while the primary commits
// the chunks already read in vector order, and take chunks of both phases'
// groups into their own command lists (every list runs at the pass, in
// order); the primary resolves the texture keys while the helpers start on
// the untextured groups.
// Groups: records of one material, mesh, page view and PS texture views draw
// with identical bindings except posStructOffset, so a group of two or more
// is one DrawIndexedInstanced(count, n, 0, 0, 0) with shadow_inst's
// instanced VS (posStructOffset = qvInstOffsets[qvPsoBase + SV_InstanceID],
// qvPsoBase = the group's base in our t127 buffer: CB +0xfc), exactly the
// draw shadow batching's leaders make (shadow_batch.h LeaderRaw), with the
// VS variant shadow_inst built against the key's VS (FindVsEx). Order-free.
enum : int { kJobEmpty = 0, kJobBuilt = 1 };
enum : int { kBuildNone = 0, kBuildOk, kBuildNoVector, kBuildOversize };
enum : int { kGoWait = 0, kGoRun = 1, kGoAbort = 2 };
// Job::recPhase: the group range the helpers may take chunks of (published by the primary).
enum : int { kRpWait = 0, kRpUntex = 1, kRpTex = 2, kRpEnd = 3 };
constexpr double kP1WaitUs = 20000.0;  // the primary waits this long for the helpers' last chunk of a phase
std::atomic<bool> g_testP1Wait{false};  // offline tests only: the helpers take the first shared chunks
enum : int { kStartIdle = 0, kStartArmed = 1, kStartRun = 2, kStartAbort = 3 };
constexpr DWORD kStartWaitMs = 250;  // an armed job waits this long for its vector to be final
constexpr DWORD kStartLateWaitMs = 100;  // JobMain: a start that raced the timeout publishes vec
constexpr int kThreads = 4;           // per job: the primary worker and up to 3 helpers
constexpr uint32_t kChunksPerThread = 6;  // a phase's groups are shared in about this many chunks per thread
constexpr uint32_t kMinChunk = 4;
constexpr double kHelperSpinUs = 40.0;  // a helper spins this long for the next phase before it blocks
constexpr uint32_t kMeshCache = 4096;      // power of two
constexpr uint32_t kGroupHash = 1 << 15;   // power of two
constexpr uint32_t kMaxOffsets = 1 << 16;  // t127 elements per list
constexpr uint32_t kMinSplitGroups = 64;   // textured groups worth a helper list
// Helpers per job from the cascade's last caster count (more casters, more
// helpers), one more after a job finished less than kTightMs before its pass
// or late (for the next kBoostJobs jobs). A helper costs a wake-up and one
// more ExecuteCommandList at the pass (about 8 us) [M]. Pure.
constexpr size_t kOneHelperN = 400, kTwoHelpersN = 1500;
constexpr double kTightMs = 0.25;
constexpr uint32_t kBoostJobs = 240;
inline uint32_t HelpersFor(size_t lastN, bool tight, uint32_t cap) {
  if (cap > static_cast<uint32_t>(kThreads - 1)) cap = kThreads - 1;
  if (!cap) return 0;
  uint32_t want = !lastN ? cap : lastN < kOneHelperN ? 1u : lastN < kTwoHelpersN ? 2u : 3u;  // 0: not measured
  if (tight) ++want;
  return want < cap ? want : cap;
}
// Chunk size for `groups` groups shared by `threads` threads. Pure.
inline uint32_t ChunkFor(uint32_t groups, uint32_t threads) {
  const uint32_t c = groups / (kChunksPerThread * (threads ? threads : 1));
  return c > kMinChunk ? c : kMinChunk;
}

struct Rec {
  const KeyEntry* key;
  const MeshEntry* mesh;
  ID3D11ShaderResourceView* srv;
  uint32_t caster, mat, pso;
  uint32_t setFirst, setCount;  // its texture sets' keys (Job::setKeys)
  uint16_t psKey[kMaxPsTex];    // texture key per key->psTex entry
  ID3D11ShaderResourceView* psView[kMaxPsTex];
  uint8_t tex;    // the material binds textures (phase 2)
  uint8_t alive;  // still recorded
};
struct RecMat {
  uint8_t* mat;
  const KeyEntry* key;
  uint32_t slot;  // matSlots index
  int32_t last;   // vector index of the material's last ModelMaterialMT caster (any reason)
  bool alive;     // a recorded caster still uses it
  uint8_t cb[kCbLen];
};
struct PageRef {
  uint32_t page;
  ID3D11ShaderResourceView* srv;
};
// Per material, decided once per job (its first caster).
struct MatSlot {
  uint8_t* mat;
  uint32_t gen;
  int32_t last, rec;
  int8_t textured;
  int8_t why;  // -1: not decided; kRecorded: per-caster checks follow; else every caster's reason
  uint8_t* shader;
  uint64_t tech;
  void* effect;
  void* techBegin;
  const KeyEntry* key;
  const shadowtex::MaskEntry* mask;
};
struct TexKey {
  uint8_t* tex;
  int64_t aux;
  int32_t type;
  uint8_t read;   // a recorded caster binds its view (else only its streaming request and swap state matter)
  uint8_t ok;     // snapshot: view predicted (read) or class ok and no swap due
  uint8_t used;   // a recorded caster still uses it
  uint8_t held;   // view referenced by the snapshot
  ID3D11ShaderResourceView* view;
  const TexEntry* e;  // texture table (read keys): the entry the view came from, and its version
  uint32_t ver;
  uint32_t id;
};
struct TexMiss {  // a read key without a table entry
  uint8_t* tex;
  int64_t aux;
  int32_t type;
};
struct Group {
  uint32_t first;  // first record (chain: Job::recNext)
  uint32_t last;
  uint32_t count;
  const KeyEntry* key;
  const MeshEntry* mesh;
  ID3D11ShaderResourceView* srv;
  ID3D11VertexShader* instVs;  // shadow_inst's instanced variant (count >= 2), else nullptr: one draw per record
  uint32_t mat;
};

// Stage A's reads, split over the primary and (split cascades) the helpers:
// per caster everything Classify needs from DCS memory, so the serial
// commit only touches the job's own tables. Per thread (0 primary, 1..
// helpers). The primary commits each chunk in vector order once it is read
// (Job::chunkGen), and reads chunks itself while the next one is not ready.
constexpr uint32_t kPreMatTable = 1 << 12;  // power of two
constexpr uint32_t kPreChunk = 32;          // casters per chunk
constexpr uint32_t kPreChunks = static_cast<uint32_t>(kMaxCasters / kPreChunk);
constexpr uint32_t kPreSets = kMaxSetRefs;  // texture sets per thread (full: kRTooMany, residual)
constexpr double kPreWaitUs = 20000.0;      // the primary waits this long for a helper's chunk
struct PreMat {  // a material's reads
  uint8_t* mat;
  uint32_t gen;
  int8_t textured;
  bool shaderOk;  // a DX11Shader
  const shadowtex::MaskEntry* mask;
  uint8_t* shader;
  uint64_t tech;
  void* effect;
  void* techBegin;
};
struct PreSet {  // one texture set of a textured caster (slot 5's loop)
  uint8_t* tex;
  int64_t aux;
  int32_t type;
  int32_t h;
  uint8_t read;
};
struct Pre {
  uint8_t* item;
  uint8_t* mat;
  uint8_t* mesh;
  const PreMat* pm;
  const MeshEntry* me;
  ID3D11ShaderResourceView* srv;  // the page's view as read
  uint64_t group;
  uint32_t page, pso, setFirst;
  uint16_t setCount;
  int8_t code;     // a final reason (not a model caster, table full), or -1: the material decides
  int8_t texCode;  // textured: kRecorded (its sets in preSets[thread]) or why not
  uint8_t thread;
  uint8_t meshOk;  // the mesh entry was published and still describes the live mesh
};

// Per recording thread of a job (0 primary, 1.. helpers).
struct ThreadOut {
  uint32_t draws;
  uint64_t cbBytes;
  double recordUs;  // time in its chunks (waits excluded)
  int64_t tDone;    // QPC: helper done (0: not started)
  uint32_t pre;     // casters it read in stage A
  bool drew;        // helper: its list is part of the pass
};

struct Job {
  // Frame-heap generation at the start (StartJob, 0 = not started that way:
  // no check); the workers stop reading DCS's casters once it changes.
  uint64_t heapGen = 0;
  std::atomic<uint8_t> recycled{0};
  // Inputs (render thread, written only while the workers are idle).
  void** vec = nullptr;
  uint32_t flags = 0, scope = 0;
  ID3D11DepthStencilView* dsv = nullptr;  // reference held by the job
  UINT nvp = 0, nsc = 0;
  D3D11_VIEWPORT vp[kVp] = {};
  D3D11_RECT sc[kVp] = {};
  ID3D11Buffer* b7 = nullptr;  // ours (late copy)
  ID3D11SamplerState* pool[kSampSlots] = {};  // DCS's PS s5-s15 when learnt (references)
  // Texture table (null: the render thread's per-job snapshot, offline tests):
  // the workers pick the read keys' views from it under the lock (shared).
  const TexTable* tex = nullptr;
  SRWLOCK* texLock = nullptr;
  uint32_t useGen = 0;   // the render entry it serves (entries' last use)
  bool resolved = false;  // worker: the keys were resolved from the table (no snapshot)
  void* execObj = nullptr;     // first entry of the caster list handed to DCS's loop
  const Env* env = nullptr;
  const Tables* tab = nullptr;
  // The tables as Arm saw them (tab points here in the game): a compaction
  // swaps g_tab's arrays; the old ones live until no armed or running job's
  // snapshot points at them.
  Tables tabSnap;
  ID3D11Buffer* offBuf[kThreads] = {};       // t127 buffers: primary, helper workers
  ID3D11ShaderResourceView* offSrv[kThreads] = {};
  bool splitAllowed = false;   // helper workers share the job (stage A reads, both phases' groups)
  uint32_t helpers = 0;        // helpers queued with the job (1..kThreads-1 when split)
  uint32_t minSplit = kMinSplitGroups;
  bool instancing = true;      // groups of two or more as one instanced draw
  HANDLE start = nullptr;      // auto-reset: the caster vector is final (sort hook, or render entry at the latest)
  HANDLE go = nullptr;         // auto-reset: the texture snapshot is ready (or the job is aborted)
  HANDLE helperGo[kThreads] = {};  // auto-reset, per helper (1..): recPhase moved on
  HANDLE preGo = nullptr;      // manual-reset (reset at Arm): the helpers may read casters (stage A), or aborted
  defrec::EventMark startMark, goMark, helperGoMark[kThreads], preGoMark;  // their sets and takes (deferred_rec.h)
  std::atomic<uint32_t>* snapBell = nullptr;  // render glue: stage A done with textured casters (bit slotBit)
  uint32_t slotBit = 0;
  // Handshake.
  std::atomic<int> startState{kStartIdle};
  void* armRg = nullptr;       // the vector the sort hook watches: [[armRg+0xa18] + armIdx*24]
  uint32_t armIdx = 0;
  bool startedEarly = false;   // started by the sort hook (before RenderGraph::render entry)
  int64_t tStart = 0;
  uint32_t entryGen = 0;       // render thread: the render entry the job serves (0: not yet)
  std::atomic<int> stageA{0};  // primary: casters classified, texture keys final
  std::atomic<int> goState{kGoWait};
  std::atomic<int> preState{kGoWait};
  std::atomic<uint32_t> preNext{0}, preDone{0};  // stage A chunks taken / casters read
  bool needGo = false;         // primary: textured casters wait for the snapshot
  bool snapped = false;        // render thread: snapshot taken for this job
  // A phase's groups [from, texTo) are taken in chunks by the primary and the
  // helpers, whichever is free (depth is order-free: GREATER, no blend). The
  // primary publishes a phase (recPhase, release), closes it (recClosed) and
  // waits until no helper is inside it (recActive) before the next one.
  std::atomic<int> recPhase{kRpWait};
  std::atomic<int> recClosed{kRpWait};
  std::atomic<int> recActive{0};
  std::atomic<uint32_t> joined{0};  // bit t: helper t recorded a chunk (its list is part of the pass)
  std::atomic<uint32_t> nextGroup{0};
  uint32_t texTo = 0, chunk = 0;
  std::atomic<bool> chunkFail{false};  // a chunk could not be recorded: the job is not used
  // QPC timeline: stage A committed (tCommit) and keys resolved (tStageA), untextured recorded (tP1).
  int64_t tCommit = 0, tStageA = 0, tSnap = 0, tDone = 0, tP1 = 0;
  ThreadOut th[kThreads] = {};  // [0]: the primary's reads only (its draws are below)
  // Outputs (workers; readable once they are idle again).
  std::atomic<int> phase{kJobEmpty};
  int result = kBuildNone;
  void** begin = nullptr;
  size_t n = 0;
  uint32_t gen = 0, recCount = 0, matCount = 0, pageCount = 0, wantCount = 0, recorded = 0;
  uint32_t texKeyCount = 0, setCount = 0, vt23Count = 0, swapCount = 0, textured = 0, texRecorded = 0;
  uint32_t groupCount = 0, groupsTex = 0, draws = 0;  // draws: the primary's list
  double buildUs = 0, recordUs = 0, commitUs = 0, resolveUs = 0;  // primary time spent (waits excluded)
  uint64_t cbBytes = 0;
  uint32_t reasons[kCasterReasons] = {};
  void* snap[kMaxCasters];
  uint8_t reason[kMaxCasters];
  uint8_t want[kMaxCasters];  // probe request (one per (shader, technique, mesh))
  uint64_t group[kMaxCasters];  // shadow batching's group class (0: not a model caster)
  Rec recs[kMaxCasters];
  uint32_t recNext[kMaxCasters];  // group chains
  defrec::CbSlice slices[kMaxCasters];  // by the first record of each draw
  Group groups[kMaxCasters];
  uint32_t gHashIdx[kGroupHash];  // groups index + 1
  uint32_t gHashGen[kGroupHash];
  uint32_t offsets[kThreads][kMaxOffsets];  // t127 contents per list (primary, helpers)
  RecMat mats[kMaxRecMats];
  PageRef pages[kMaxPages];
  MatSlot matSlots[kMatTable];
  const MeshEntry* meshKey[kMeshCache];  // mesh validation cache: entry -> live fields still equal
  uint32_t meshGen[kMeshCache];
  uint8_t meshOk[kMeshCache];
  uint64_t wantKey[kWantTable];
  uint32_t wantGen[kWantTable];
  TexKey texKeys[kMaxTexKeys];
  uint32_t texIdx[kTexTable];  // texKeys index + 1
  uint32_t texGen[kTexTable];
  uint16_t setKeys[kMaxSetRefs];
  uint8_t* vt23[kMaxTexKeys];  // unique textures of the recorded casters' sets
  uint64_t groupKey[kGroupTable];
  uint32_t groupGen[kGroupTable];
  void* swapList[kMaxCasters + 1];
  TexMiss misses[kMaxTexKeys];  // read keys without a table entry (built after the pass)
  const TexEntry* refresh[kMaxTexKeys];  // read keys' entries found unusable (rebuilt after the pass)
  uint32_t refreshId[kMaxTexKeys];       // and their id then (TexSame)
  uint32_t missCount = 0, refreshCount = 0;
  Pre pre[kMaxCasters];
  std::atomic<uint32_t> chunkGen[kPreChunks];  // = gen once chunk k's casters are read
  uint32_t preSetCount[kThreads];
  PreSet preSets[kThreads][kPreSets];
  PreMat preMats[kThreads][kPreMatTable];
  const MeshEntry* preMeshKey[kThreads][kMeshCache];
  uint32_t preMeshGen[kThreads][kMeshCache];
  uint8_t preMeshOk[kThreads][kMeshCache];
};

// Helper totals (the lists that joined the pass).
inline uint32_t HelperDraws(const Job& j) {
  uint32_t n = 0;
  for (int t = 1; t < kThreads; ++t) n += j.th[t].drew ? j.th[t].draws : 0;
  return n;
}
inline uint64_t HelperCbBytes(const Job& j) {
  uint64_t n = 0;
  for (int t = 1; t < kThreads; ++t) n += j.th[t].drew ? j.th[t].cbBytes : 0;
  return n;
}
inline uint32_t HelperReads(const Job& j) {
  uint32_t n = 0;
  for (int t = 1; t < kThreads; ++t) n += j.th[t].pre;
  return n;
}
inline int64_t HelpersDone(const Job& j) {  // the last joined helper's end (0: none joined)
  int64_t d = 0;
  const uint32_t m = j.joined.load(std::memory_order_acquire);
  for (int t = 1; t < kThreads; ++t)
    if (((m >> t) & 1) && j.th[t].tDone > d) d = j.th[t].tDone;
  return d;
}

Job* NewJob() {
  void* mem = VirtualAlloc(nullptr, sizeof(Job), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);  // zeroed
  Job* j = mem ? new (mem) Job : nullptr;
  if (j) {
    j->start = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    j->go = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    j->preGo = CreateEventW(nullptr, TRUE, FALSE, nullptr);  // manual-reset: every helper wakes
    for (int t = 1; t < kThreads; ++t) j->helperGo[t] = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  }
  bool events = j && j->start && j->go && j->preGo;
  for (int t = 1; events && t < kThreads; ++t) events = j->helperGo[t] != nullptr;
  if (j && !events) {
    if (j->preGo) CloseHandle(j->preGo);
    if (j->start) CloseHandle(j->start);
    if (j->go) CloseHandle(j->go);
    for (HANDLE h : j->helperGo)
      if (h) CloseHandle(h);
    j->~Job();
    VirtualFree(j, 0, MEM_RELEASE);
    j = nullptr;
  }
  return j;
}

// Releases the snapshot's view references (render thread; workers idle).
void ReleaseSnapshot(Job& j) {
  for (uint32_t k = 0; k < j.texKeyCount; ++k) {
    TexKey& t = j.texKeys[k];
    if (t.held && t.view) t.view->Release();
    t.held = 0;
  }
}

void ReleasePool(ID3D11SamplerState** pool) {
  for (UINT q = 0; q < kSampSlots; ++q) SafeRel(pool[q]);
}

void FreeJob(Job*& j) {
  if (!j) return;
  ReleaseSnapshot(*j);
  SafeRel(j->dsv);
  ReleasePool(j->pool);
  if (j->start) CloseHandle(j->start);
  if (j->go) CloseHandle(j->go);
  for (HANDLE h : j->helperGo)
    if (h) CloseHandle(h);
  if (j->preGo) CloseHandle(j->preGo);
  j->~Job();
  VirtualFree(j, 0, MEM_RELEASE);
  j = nullptr;
}

// Every handshake event unsignalled (Arm, the job's workers idle).
void ResetEvents(Job& j) {
  defrec::ResetAtArm(j.start, j.startMark);
  defrec::ResetAtArm(j.go, j.goMark);
  defrec::ResetAtArm(j.preGo, j.preGoMark);
  for (int t = 1; t < kThreads; ++t) defrec::ResetAtArm(j.helperGo[t], j.helperGoMark[t]);
}

// A t127 offsets buffer (dynamic structured uint) and its view, one per worker.
bool CreateOffsets(ID3D11Device* dev, ID3D11Buffer** buf, ID3D11ShaderResourceView** srv) {
  return shadowbatch::CreateOffsetBuffer(dev, kMaxOffsets, buf, srv);
}

MatSlot* MatSlotFor(Job& j, uint8_t* mat) {
  size_t i = Mix(reinterpret_cast<uintptr_t>(mat)) & (kMatTable - 1);
  for (uint32_t p = 0; p < kMatTable; ++p, i = (i + 1) & (kMatTable - 1)) {
    MatSlot& s = j.matSlots[i];
    if (s.gen != j.gen) {
      s = MatSlot();
      s.mat = mat;
      s.gen = j.gen;
      s.last = s.rec = -1;
      s.textured = s.why = -1;
      return &s;
    }
    if (s.mat == mat) return &s;
  }
  return nullptr;
}

void Want(Job& j, size_t i, const void* shader, uint64_t tech, const void* mesh) {
  if (j.wantCount >= kMaxWants) return;
  const uint64_t h = (reinterpret_cast<uintptr_t>(shader) * 0x9E3779B97F4A7C15ull ^ tech * 0xC2B2AE3D27D4EB4Full ^
                      reinterpret_cast<uintptr_t>(mesh) * 0x165667B19E3779F9ull) |
                     1;
  size_t s = Mix(h) & (kWantTable - 1);
  for (uint32_t p = 0; p < kWantTable; ++p, s = (s + 1) & (kWantTable - 1)) {
    if (j.wantGen[s] != j.gen) {
      j.wantGen[s] = j.gen;
      j.wantKey[s] = h;
      j.want[i] = 1;
      ++j.wantCount;
      return;
    }
    if (j.wantKey[s] == h) return;
  }
}

// The page's view for the job: the first caster's read wins (the pass
// compares it with the live one).
ID3D11ShaderResourceView* PageFor(Job& j, uint32_t page, ID3D11ShaderResourceView* read, bool* full) {
  for (uint32_t k = 0; k < j.pageCount; ++k)
    if (j.pages[k].page == page) return j.pages[k].srv;
  if (j.pageCount == kMaxPages) {
    *full = true;
    return nullptr;
  }
  if (read) j.pages[j.pageCount++] = {page, read};
  return read;
}

// The texture key (texture, aux, type) of one set; -1 when the table is full.
int32_t TexKeyFor(Job& j, uint8_t* tex, int64_t aux, int32_t type, bool read) {
  const uint64_t h = reinterpret_cast<uintptr_t>(tex) * 0x9E3779B97F4A7C15ull ^ static_cast<uint64_t>(aux) * 0xC2B2AE3D27D4EB4Full ^
                     static_cast<uint64_t>(static_cast<uint32_t>(type));
  size_t s = Mix(h) & (kTexTable - 1);
  for (uint32_t p = 0; p < kTexTable; ++p, s = (s + 1) & (kTexTable - 1)) {
    if (j.texGen[s] != j.gen) {
      if (j.texKeyCount == kMaxTexKeys) return -1;
      j.texGen[s] = j.gen;
      j.texIdx[s] = j.texKeyCount + 1;
      j.texKeys[j.texKeyCount] = {tex, aux, type, static_cast<uint8_t>(read), 0, 0, 0, nullptr};
      return static_cast<int32_t>(j.texKeyCount++);
    }
    TexKey& t = j.texKeys[j.texIdx[s] - 1];
    if (t.tex == tex && t.aux == aux && t.type == type) {
      t.read |= static_cast<uint8_t>(read);
      return static_cast<int32_t>(j.texIdx[s] - 1);
    }
  }
  return -1;
}

// Shadow batching's group of a caster (shadow_batch.h BuildCore: material,
// mesh, page, and for textured materials the read-set key with a mask, every
// entry without), as one hash. Batching's groups never span two classes.
uint64_t GroupOf(uint8_t* mat, uint8_t* item, bool textured, const shadowtex::MaskEntry* mask) {
  void* mesh = *reinterpret_cast<void**>(item + 0xc0);
  const uint32_t page = *reinterpret_cast<uint32_t*>(item + 0xd0);
  const uint64_t tex = !textured ? 0 : mask ? shadowbatch::MaskedTextureKey(mat, item, *mask)
                                            : instcount::TextureEntriesKey(mat, item);
  const uint64_t h = reinterpret_cast<uint64_t>(mat) * 0x9E3779B97F4A7C15ull ^
                     reinterpret_cast<uint64_t>(mesh) * 0xC2B2AE3D27D4EB4Full ^ (page + tex) * 0x165667B19E3779F9ull;
  return h | 1;
}

bool GroupMarked(Job& j, uint64_t g, bool mark) {
  size_t s = Mix(g) & (kGroupTable - 1);
  for (uint32_t p = 0; p < kGroupTable; ++p, s = (s + 1) & (kGroupTable - 1)) {
    if (j.groupGen[s] != j.gen) {
      if (!mark) return false;
      j.groupGen[s] = j.gen;
      j.groupKey[s] = g;
      return true;
    }
    if (j.groupKey[s] == g) return true;
  }
  return mark;  // table full: every lookup "marked" (residual), the safe side
}
