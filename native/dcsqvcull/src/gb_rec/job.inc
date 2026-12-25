// A job's environment, the job and its build on a worker
// Part of gb_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Environment of a job (DCS's classes and globals; fakes in the tests)
// ---------------------------------------------------------------------------
using Vt1Fn = uint64_t(__fastcall*)(void* self, void* ctx);
using PropFn = uint64_t(__fastcall*)(void* prop, void* span, void* dst);
using EvalAnimFn = void(__fastcall*)(void* mat, const void* span);
using SetResFn = long(__fastcall*)(void* var, void* srv);

struct Env {
  void* srVt = nullptr;      // NGModel SceneRenderable
  void* modelVt = nullptr;   // NGModel ModelMaterialMT
  void* shaderVt = nullptr;  // dx11backend DX11Shader
  uint8_t* const* globals = nullptr;  // &model::globals (GlobalsMT*)
  const void* propVt[gbbatch::kPropClasses] = {};  // ModelDesc animated property classes (pure vt[9])
  uint32_t propBytes[gbbatch::kPropClasses] = {};
  void* setResource = nullptr;  // the FX variables' vt[31] (SetResource)
  EvalAnimFn evalAnim = nullptr;  // NGModel 0xeb60 (render thread, restores)
  bool (*compiled)(void* shader, uint64_t tech) = nullptr;  // shadow_inst has the G-buffer key's compile
  // A2: shadow_inst's pass-0 entry still names the key's VS as DCS's (as the probe required); null = not checked
  bool (*vsCurrent)(void* shader, uint64_t tech, const void* vs) = nullptr;
  bool (*cbUsed)(void* shader, uint64_t tech, uint64_t out[2]) = nullptr;  // def_uniforms dwords pass 0 reads
  int (*blend)(uint8_t* shader) = nullptr;  // BLEND_MODE (gb_rec_count.h codes)
  gbbatch::TexEnv tex;
};

// sbPositions of page `page` [V NGModel 0xc310: [[globals]+0x80] + 0x20 +
// page * 0x30, view at +0x30] (as shadow_rec.h). Plain.
inline uint8_t* PageBuffer(const Env& env, uint32_t page) {
  const uint8_t* g = env.globals ? *env.globals : nullptr;
  if (!g) return nullptr;
  const uint8_t* base = *reinterpret_cast<const uint8_t* const*>(g + 0x80);
  if (!base) return nullptr;
  return *reinterpret_cast<uint8_t* const*>(base + 0x20 + static_cast<size_t>(page) * 0x30);
}
inline ID3D11ShaderResourceView* PageSrv(const Env& env, uint32_t page) {
  const uint8_t* buf = PageBuffer(env, page);
  return buf ? *reinterpret_cast<ID3D11ShaderResourceView* const*>(buf + 0x30) : nullptr;
}
// The FX variable of the shader's parameter record h ([shader+0xc8] + h*0x50, +0x40).
inline uint8_t* VarOf(const uint8_t* shader, int64_t h) {
  return *reinterpret_cast<uint8_t* const*>(*reinterpret_cast<uint8_t* const*>(shader + 0xc8) + h * 0x50 + 0x40);
}
inline int64_t RecordCount(const uint8_t* shader) {
  const uint8_t* b = *reinterpret_cast<uint8_t* const*>(shader + 0xc8);
  const uint8_t* e = *reinterpret_cast<uint8_t* const*>(shader + 0xd0);
  return b && e > b ? (e - b) / 0x50 : 0;
}
// The material's texture entries for this item ([item+0x18] array, base [props+0x26c]).
inline const uint8_t* EntriesOf(const uint8_t* mat, const uint8_t* item) {
  const uint8_t* props = *reinterpret_cast<uint8_t* const*>(mat + 0x28);
  auto* arr = *reinterpret_cast<uint8_t* const* const*>(item + 0x18);
  if (!props || !arr || !*arr) return nullptr;
  return *arr + static_cast<size_t>(*reinterpret_cast<const uint32_t*>(props + 0x26c)) * 0x18;
}

// ---------------------------------------------------------------------------
// Job: built and recorded on a worker
// ---------------------------------------------------------------------------
enum : int { kJobEmpty = 0, kJobBuilt = 1 };
enum : int { kBuildNone = 0, kBuildOk, kBuildNoVector, kBuildOversize, kBuildVarClass, kBuildPreLate, kBuildRecycled };
enum : int { kStartIdle = 0, kStartArmed = 1, kStartRun = 2, kStartAbort = 3 };
enum : int { kGoWait = 0, kGoRun = 1, kGoAbort = 2 };
constexpr DWORD kStartWaitMs = 250;  // an armed job waits this long for its vector to be final
constexpr DWORD kStartLateWaitMs = 100;  // JobMain: a start that raced the timeout publishes vec

struct Item {
  uint32_t mat;      // mats[] or ~0u
  uint32_t shader;   // shaders[] or ~0u
  uint32_t cand;     // cands[] or ~0u
  uint8_t reason;
  uint8_t seg;       // kNoSeg: residual
  uint8_t writer;    // pass-1 opaque non-cockpit model item with a DX11Shader (writes its FX variables)
  uint8_t want;      // probe request
};

struct MatRec {
  uint8_t* mat;
  uint8_t* shader;
  uint64_t tech;
  void* effect;
  void* techBegin;
  const GbKey* key;
  uint32_t shaderIdx;
  int32_t last;       // vector index of its last ModelMaterialMT item
  int8_t why;         // -1: not decided; kRecorded; else the reason of all its items
  bool excluded;      // an item of another pass, transparent
  bool shaderOk;      // a DX11Shader
  bool transparent;
  bool ck;            // its items here are cockpit items (technique [mat+0x1e0]; cockpit jobs only)
  bool mixed;         // cockpit and other items here (cockpit jobs only)
  uint32_t animN;
  uint32_t rec;       // recorded draws
  uint32_t segStamp;  // dedupe per segment
  uint64_t guard[2];  // CB dwords compared at the exec entry
  uint8_t cb[kCbLen]; // def_uniforms at the job's read
};

struct ShaderRec {
  uint8_t* shader;
  uint32_t gen;
  uint8_t unclean;
  uint32_t rec;
};

struct SetRef {  // one texture set of a candidate draw
  const TexEntry* e;
  uint8_t* tex;
  uint64_t size;
  int64_t h;
};

struct Cand {
  const GbKey* key;
  const shrec::MeshEntry* mesh;
  ID3D11ShaderResourceView* page;
  uint32_t item;
  uint32_t pageIdx;
  uint32_t setFirst, viewFirst;  // in the stage-A thread's arrays (tsets/tviews[thread])
  uint16_t setCount;
  uint8_t alive;
  uint8_t thread;
};

struct Seg {
  uint32_t first, end;           // vector indexes
  uint32_t candFirst, candEnd;   // cands[] (alive ones are the draws)
  uint32_t entFirst, entEnd;     // segEnts[]
  uint32_t pairFirst, pairEnd;   // segPairs[] (texture, size): the streaming replay
  uint32_t matFirst, matEnd;     // segMats[]
  uint32_t pageFirst, pageEnd;   // segPages[]
  uint32_t draws;
  uint64_t tris;
  uint32_t pieceFirst, pieceEnd; // pieces[]: its command lists, executed in order by its exec entry
};

// A contiguous range of a segment's draws recorded by one worker into one
// command list (a segment split over workers has several, in order).
// A segment re-recorded during its pass (the slot's idle workers).
struct Job;
struct RedoArg {
  Job* j;
  uint8_t seg, worker;
};
constexpr uint32_t kMaxRedoEnts = 256;
enum : int { kRedoNone = 0, kRedoWant, kRedoRun, kRedoOk, kRedoFail };

struct Piece {
  uint32_t candFirst, candEnd, draws;
  uint8_t seg, role;  // role: 0 the primary, 1.. the helpers in their arrival order
  uint8_t redo;       // 1: a segment re-recorded during its pass (RedoRecord): stops once that pass is over
  ID3D11CommandList* cl;
};

// Stage A's reads per material, per thread (cache).
struct PreMat {
  uint8_t* mat;
  uint32_t gen;
  uint8_t* shader;
  bool shaderOk, transparent;
  uint64_t tech;
  void* effect;
  void* techBegin;
  const ReadsEntry* rd;
  const GbKey* key;
  uint64_t techCk;          // cockpit jobs: [mat+0x1e0] and its reads and key
  const ReadsEntry* rdCk;
  const GbKey* keyCk;
};
inline uint64_t PmTech(const PreMat* pm, bool ck) { return ck ? pm->techCk : pm->tech; }
inline const ReadsEntry* PmReads(const PreMat* pm, bool ck) { return ck ? pm->rdCk : pm->rd; }
inline const GbKey* PmKey(const PreMat* pm, bool ck) { return ck ? pm->keyCk : pm->key; }

// Stage A's reads per item (any thread; the serial commit decides from them).
enum : uint8_t { kPreNone = 0, kPreModel = 1 };
struct Pre {
  uint8_t* item;
  uint8_t* mat;
  uint8_t* mesh;
  const PreMat* pm;
  const GbKey* key;            // the key the mesh and textures were read against (nullptr: not read)
  const shrec::MeshEntry* me;
  ID3D11ShaderResourceView* page;
  uint32_t pageIdx;
  uint32_t setFirst, viewFirst;
  uint16_t setCount;
  uint8_t kind;      // kPreModel: a ModelMaterialMT SceneRenderable
  uint8_t pass1, cockpit;
  uint8_t inherit;   // pass-1 writer: a read record not set by it
  uint8_t pageOk;    // a page buffer (vt[27] sets sbPositions)
  uint8_t meshCode;  // kRecorded or the mesh reason
  uint8_t texCode;   // kRecorded or the texture reason
  uint8_t thread;
};

struct Pair {
  uint8_t* tex;
  uint64_t size;
};
struct PageRef {
  uint32_t page;
  ID3D11ShaderResourceView* srv;
};
struct MatRestore {
  uint32_t mat;
  uint32_t item;
  uint8_t seg;
};
struct VarRestore {
  uint8_t* var;
  void* value;
  uint8_t seg;
  // A texture value is resolved at restore time from its set, not kept as the view picked at build: a re-recorded
  // segment draws with the swapped entry's view (PlanSegRaw puts that entry into the segment's sets), and the build's
  // view may have been released by then (SetResource on freed memory). The set's own entry, not the job's newest for
  // that texture: that one may come from a later segment's re-record.
  const SetRef* set = nullptr;
};
struct Dd {
  uint64_t a, b;
  uint32_t stamp;
};
struct Miss {
  uint8_t* tex;
  int64_t aux;
  int32_t type;
};
struct ReadWant {
  uint8_t* shader;
  uint64_t tech;
};

struct Job {
  // Inputs (render thread, written only while the worker is idle).
  void** vec = nullptr;
  // Frame-heap generation at the start (StartJob); the workers stop reading DCS's
  // renderables once it changes (HeapRecycled), and set `recycled`.
  uint64_t heapGen = 0;
  std::atomic<uint8_t> recycled{0};
  uint32_t scope = 0, flags = 0, island = kDefaultIsland, stride = 0;
  uint32_t splitMin = kSplitMinDraws;  // fewer recorded draws: one worker records them
  uint32_t keyScope = 0;               // keys of this execution's collection (its identity hash, R24)
  bool cockpit = false;                // [Model] GBufferRecorderCockpit: cockpit items are candidates
  bool armById = false;                // the sort observer starts it by armKey (else by armIdx)
  const void* armVol = nullptr;        // by (armSm, armVol, armVrank) when set (before armById, R24 13)
  uint16_t armSm = 0, armVrank = 0;
  CollKey armKey;
  ID3D11RenderTargetView* rtv[kRtv] = {};  // references held by the job
  ID3D11DepthStencilView* dsv = nullptr;
  UINT nvp = 0, nsc = 0;
  D3D11_VIEWPORT vp[kVp] = {};
  D3D11_RECT sc[kVp] = {};
  ID3D11Buffer* ctxBuf[2][3] = {};  // ours (VS, PS b6-b8), bound in the lists; null where DCS binds none
  ID3D11Buffer* ctxRef[2][3] = {};  // Arm's references on ctxBuf (released with the other target references)
  ID3D11SamplerState* pool[2][kSampSlots] = {};  // VS, PS: DCS's s5-s15 at the front entry (references)
  uint8_t ratio[kRatioLen] = {};
  void* ratioFb = nullptr;
  int32_t ratioVp[2] = {};
  void* front = nullptr;
  void* execObj[kMaxSegments] = {};
  const Env* env = nullptr;
  const Tables* tab = nullptr;
  Tables tabSnap;  // the tables as Arm saw them (tab points here in the game; see shadow_rec.h's Job)
  const TexTable* tex = nullptr;
  SRWLOCK* texLock = nullptr;
  uint32_t useGen = 0;
  HANDLE start = nullptr;
  std::atomic<int> startState{kStartIdle};
  void* armRg = nullptr;
  uint32_t armIdx = 0;
  bool startedEarly = false;
  int64_t tStart = 0;
  uint32_t entryGen = 0;
  // Outputs (the worker; readable once it is idle).
  std::atomic<int> phase{kJobEmpty};
  int result = kBuildNone;
  void** begin = nullptr;
  size_t n = 0;
  uint32_t gen = 0, ddStamp = 0;
  uint32_t matCount = 0, shaderCount = 0, candCount = 0, segCount = 0, maxSeg = kDefaultMaxSeg;
  uint32_t entCount = 0, pairCount = 0, segMatCount = 0, pageCount = 0, matRestCount = 0, varRestCount = 0;
  uint32_t wantCount = 0, readWantCount = 0, missCount = 0, refreshCount = 0;
  uint32_t recorded = 0, draws = 0;
  uint32_t reasons[kReasons] = {};
  double buildUs = 0, recordUs = 0, preUs = 0, commitUs = 0;
  uint64_t cbBytes = 0;
  int64_t tDone = 0, tPreDone = 0, tBuilt = 0;
  // Helpers (stage A chunks and recording pieces).
  HANDLE preGo = nullptr;  // manual-reset: stage A may start (or aborted)
  HANDLE recGo = nullptr;  // manual-reset: the pieces are planned (or aborted)
  defrec::EventMark startMark, preGoMark, recGoMark;  // the events' sets and takes (deferred_rec.h)
  std::atomic<int> preState{kGoWait}, recState{kGoWait};
  std::atomic<uint32_t> preNext{0}, preDone{0}, started{0}, ready{0}, recFail{0};
  uint32_t helpers = 0, recWorkers = 1, pieceCount = 0;
  uint32_t preItems[kThreads] = {};
  double recUs[kThreads] = {};
  uint64_t cbBytesT[kThreads] = {};
  int64_t tRecDone[kThreads] = {};
  Piece pieces[kMaxPieces] = {};
  Seg segs[kMaxSegments] = {};
  void* snap[kMaxItems];
  Item items[kMaxItems];
  Cand cands[kMaxItems];
  defrec::CbSlice slices[kMaxItems];
  uint8_t flag[kMaxItems];
  uint8_t segWhy[kMaxItems];
  Pre pre[kMaxItems];
  SetRef tsets[kThreads][kTSets];
  ID3D11ShaderResourceView* tviews[kThreads][kTViews];
  uint32_t tsetCount[kThreads], tviewCount[kThreads];
  PreMat preMats[kThreads][kPreMatTable];
  Miss tmiss[kThreads][kTMisses];
  uint32_t tmissCount[kThreads];
  const TexEntry* trefresh[kThreads][kTRefresh];
  uint32_t trefreshCount[kThreads];
  Dd tdd[kThreads][kTDedupe];
  MatRec mats[kMaxMats];
  uint32_t matIdx[kMatTable];   // mats index + 1
  uint32_t matGen[kMatTable];
  ShaderRec shaders[kMaxShaders];
  uint32_t shIdx[kShaderTable];
  uint32_t shGen[kShaderTable];
  const shrec::MeshEntry* meshKey[kThreads][kMeshCache];
  uint32_t meshGen[kThreads][kMeshCache];
  uint8_t meshOk[kThreads][kMeshCache];
  Dd dd[kDedupe];
  const TexEntry* segEnts[kMaxSegEnts];
  uint32_t segEntVer[kMaxSegEnts];  // the entry's version when the job read it
  uint32_t segEntId[kMaxSegEnts];   // and its id: another one = another texture is in the entry now
  Pair segPairs[kMaxSegPairs];
  uint32_t segMats[kMaxSegMats];
  PageRef segPages[kMaxSegPages];
  MatRestore matRest[kMaxRestores];
  VarRestore varRest[kMaxRestores];
  Miss misses[kMaxMisses];
  const TexEntry* refresh[kMaxRefresh];  // entries found unusable (rebuilt after the pass)
  uint32_t refreshId[kMaxRefresh];       // and their id then (TexSame)
  ReadWant readWants[kMaxReadWants];
  uint64_t wantKey[kWantTable];
  uint32_t wantGen[kWantTable];
  void* swapList[2 * kMaxItems + 4];  // + the ownship's switch entries (at most one pair per residual item)
  uint32_t swapCount = 0;
  ownattach::Group ownGroup;  // exact membership at job start; rechecked before execution
  uint32_t ownItems = 0, ownRuns = 0, ownRecItems = 0;  // ownship items, bracketed runs, items in segments
  bool ownRec = true;  // stage 2: ownship items recorded in segments of their own (g_ownRecSegs at its start)
  uint8_t own[kMaxItems];  // stage 2: the item is the ownship's (any SceneRenderable of the instance, any material)
  // Segments whose textures changed after the job read them (render thread
  // plans at the front and exec entries; the slot's idle workers re-record).
  TexEntry redoEnt[kMaxRedoEnts];  // the job's own entries built from the live textures (views referenced)
  const TexEntry* redoFrom[kMaxRedoEnts];
  uint32_t redoEntCount = 0;
  std::atomic<int> redoState[kMaxSegments];
  ID3D11CommandList* redoCl[kMaxSegments];
  RedoArg redoArg[kMaxSegments];
  // Issue #3: 1 once the job's pass returned (WrapSlot). A re-record still
  // running then is useless (RedoReady gave up on it, the segment was drawn
  // stock) and stops before its next read of a renderable, instead of reading
  // on until the next frame's heap reset. 0 again at Arm (ReleaseRedo).
  std::atomic<int> redoStop{0};
};

Job* NewJob() {
  void* mem = VirtualAlloc(nullptr, sizeof(Job), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);  // zeroed
  Job* j = mem ? new (mem) Job : nullptr;
  if (j) {
    j->start = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    j->preGo = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    j->recGo = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  }
  if (j && (!j->start || !j->preGo || !j->recGo)) {
    if (j->start) CloseHandle(j->start);
    if (j->preGo) CloseHandle(j->preGo);
    if (j->recGo) CloseHandle(j->recGo);
    j->~Job();
    VirtualFree(j, 0, MEM_RELEASE);
    j = nullptr;
  }
  return j;
}

// The pieces' lists nobody executed, released (workers idle).
void ReleaseSegLists(Job& j) {
  for (Piece& p : j.pieces) SafeRel(p.cl);
  for (auto*& l : j.redoCl) SafeRel(l);
}

// The re-record state of the last pass (workers idle).
void ReleaseRedo(Job& j) {
  for (auto*& l : j.redoCl) SafeRel(l);
  for (uint32_t i = 0; i < j.redoEntCount; ++i) {
    TexReleaseViews(j.redoEnt[i]);
    j.redoEnt[i].usable = 0;
    j.redoEnt[i].slot.store(kTeEmpty, std::memory_order_relaxed);
  }
  j.redoEntCount = 0;
  for (auto& st : j.redoState) st.store(kRedoNone, std::memory_order_relaxed);
  j.redoStop.store(0, std::memory_order_relaxed);
}

void ReleaseTargetRefs(Job& j) {
  for (auto*& p : j.rtv) SafeRel(p);
  SafeRel(j.dsv);
  for (auto& row : j.ctxRef)
    for (auto*& p : row) SafeRel(p);
  for (auto& row : j.pool)
    for (auto*& p : row) SafeRel(p);
}

void FreeJob(Job*& j) {
  if (!j) return;
  ReleaseSegLists(*j);
  ReleaseRedo(*j);
  ReleaseTargetRefs(*j);
  if (j->start) CloseHandle(j->start);
  if (j->preGo) CloseHandle(j->preGo);
  if (j->recGo) CloseHandle(j->recGo);
  j->~Job();
  VirtualFree(j, 0, MEM_RELEASE);
  j = nullptr;
}

// The texture sets and PS views of candidate c (in its stage-A thread's arrays).
inline const SetRef* SetsOf(const Job& j, const Cand& c) { return j.tsets[c.thread] + c.setFirst; }
inline ID3D11ShaderResourceView* const* ViewsOf(const Job& j, const Cand& c) { return j.tviews[c.thread] + c.viewFirst; }

// Gen-stamped dedupe of (a, b) pairs under the current ddStamp: true when new.
// A full table answers "new" (a repeat streaming request or check costs only time).
bool DdInsert(Job& j, uint64_t a, uint64_t b) {
  size_t s = Mix(a * 0x9E3779B97F4A7C15ull ^ b * 0xC2B2AE3D27D4EB4Full) & (kDedupe - 1);
  for (uint32_t p = 0; p < 64; ++p, s = (s + 1) & (kDedupe - 1)) {
    Dd& d = j.dd[s];
    if (d.stamp != j.ddStamp) {
      d = {a, b, j.ddStamp};
      return true;
    }
    if (d.a == a && d.b == b) return false;
  }
  return true;
}
bool DdFind(const Job& j, uint64_t a, uint64_t b) {
  size_t s = Mix(a * 0x9E3779B97F4A7C15ull ^ b * 0xC2B2AE3D27D4EB4Full) & (kDedupe - 1);
  for (uint32_t p = 0; p < 64; ++p, s = (s + 1) & (kDedupe - 1)) {
    const Dd& d = j.dd[s];
    if (d.stamp != j.ddStamp) return false;
    if (d.a == a && d.b == b) return true;
  }
  return false;
}
void NextStamp(Job& j) {
  if (++j.ddStamp == 0) {
    memset(j.dd, 0, sizeof(j.dd));
    j.ddStamp = 1;
  }
}

ShaderRec* ShaderFor(Job& j, uint8_t* sh, uint32_t* idx) {
  size_t i = Mix(reinterpret_cast<uintptr_t>(sh)) & (kShaderTable - 1);
  for (uint32_t p = 0; p < kShaderTable; ++p, i = (i + 1) & (kShaderTable - 1)) {
    if (j.shGen[i] != j.gen) {
      if (j.shaderCount == kMaxShaders) return nullptr;
      j.shGen[i] = j.gen;
      j.shIdx[i] = j.shaderCount + 1;
      ShaderRec& s = j.shaders[j.shaderCount];
      s = {sh, j.gen, 0, 0};
      *idx = j.shaderCount++;
      return &s;
    }
    ShaderRec& s = j.shaders[j.shIdx[i] - 1];
    if (s.shader == sh) {
      *idx = j.shIdx[i] - 1;
      return &s;
    }
  }
  return nullptr;
}

void WantReads(Job& j, uint8_t* sh, uint64_t tech) {
  if (j.readWantCount == kMaxReadWants) return;
  for (uint32_t k = 0; k < j.readWantCount; ++k)
    if (j.readWants[k].shader == sh && j.readWants[k].tech == tech) return;
  j.readWants[j.readWantCount++] = {sh, tech};
}

// One probe request per (shader, technique, mesh): its first item.
void WantProbe(Job& j, size_t i, const void* sh, uint64_t tech, const void* mesh) {
  if (j.wantCount >= kMaxWants) return;
  const uint64_t h = (reinterpret_cast<uintptr_t>(sh) * 0x9E3779B97F4A7C15ull ^ tech * 0xC2B2AE3D27D4EB4Full ^
                      reinterpret_cast<uintptr_t>(mesh) * 0x165667B19E3779F9ull) |
                     1;
  size_t s = Mix(h) & (kWantTable - 1);
  for (uint32_t p = 0; p < kWantTable; ++p, s = (s + 1) & (kWantTable - 1)) {
    if (j.wantGen[s] != j.gen) {
      j.wantGen[s] = j.gen;
      j.wantKey[s] = h;
      j.items[i].want = 1;
      ++j.wantCount;
      return;
    }
    if (j.wantKey[s] == h) return;
  }
}

// Pass 2 runs under one dedupe stamp: misses and rebuild requests once each.
void AddMiss(Job& j, uint8_t* tex, int64_t aux, int32_t type) {
  if (j.missCount == kMaxMisses ||
      !DdInsert(j, reinterpret_cast<uintptr_t>(tex) ^ 0x1111000000000000ull,
                static_cast<uint64_t>(aux) * 0x9E3779B97F4A7C15ull ^ static_cast<uint32_t>(type)))
    return;
  j.misses[j.missCount++] = {tex, aux, type};
}

void AddRefresh(Job& j, const TexEntry* e) {
  if (j.refreshCount == kMaxRefresh || !DdInsert(j, reinterpret_cast<uintptr_t>(e), 0x2222)) return;
  j.refreshId[j.refreshCount] = e->id;
  j.refresh[j.refreshCount++] = e;
}

// Material-level facts, at its first item in the job (pass 1 of stage A);
// ck: that item is a cockpit item of a cockpit job (technique [mat+0x1e0]).
MatRec* MatFor(Job& j, uint8_t* mat, uint32_t* idx, bool ck = false) {
  const Env& env = *j.env;
  size_t i = Mix(reinterpret_cast<uintptr_t>(mat)) & (kMatTable - 1);
  for (uint32_t p = 0; p < kMatTable; ++p, i = (i + 1) & (kMatTable - 1)) {
    if (j.matGen[i] != j.gen) {
      if (j.matCount == kMaxMats) return nullptr;
      j.matGen[i] = j.gen;
      j.matIdx[i] = j.matCount + 1;
      MatRec& m = j.mats[j.matCount];
      *idx = j.matCount++;
      m.mat = mat;
      m.key = nullptr;
      m.shaderIdx = ~0u;
      m.last = -1;
      m.why = -1;
      m.excluded = false;
      m.ck = ck;
      m.mixed = false;
      m.animN = 0;
      m.rec = 0;
      m.segStamp = 0;
      m.guard[0] = m.guard[1] = 0;
      const uint8_t* props = *reinterpret_cast<uint8_t* const*>(mat + 0x28);
      m.transparent = props && props[0x33] != 0;
      m.shader = *reinterpret_cast<uint8_t**>(mat + 0x30);
      m.shaderOk = m.shader && *reinterpret_cast<void**>(m.shader) == env.shaderVt;
      m.tech = *reinterpret_cast<uint64_t*>(mat + (ck ? 0x1e0 : 0x1d8));
      m.effect = m.shaderOk ? *reinterpret_cast<void**>(m.shader + 0x50) : nullptr;
      m.techBegin = m.shaderOk ? *reinterpret_cast<void**>(m.shader + 0xb0) : nullptr;
      memcpy(m.cb, mat + kCbOff, kCbLen);
      if (m.shaderOk) ShaderFor(j, m.shader, &m.shaderIdx);
      return &m;
    }
    MatRec& m = j.mats[j.matIdx[i] - 1];
    if (m.mat == mat) {
      *idx = j.matIdx[i] - 1;
      return &m;
    }
  }
  return nullptr;
}

// The animated property list of the material: classes whose vt[9] is pure
// (gb_batch.h notes), destinations inside def_uniforms and off
// posStructOffset. Adds their destinations to the overrides. False: not
// replicable.
bool AnimOk(const Env& env, const uint8_t* mat, uint32_t* count, uint64_t over[2]) {
  const uint8_t* b = *reinterpret_cast<uint8_t* const*>(mat + 8);
  const uint8_t* e = *reinterpret_cast<uint8_t* const*>(mat + 0x10);
  const intptr_t bytes = e - b;
  if (bytes < 0 || bytes % 16 || bytes / 16 > kMaxAnim) return false;
  *count = static_cast<uint32_t>(bytes / 16);
  for (const uint8_t* p = b; p < e; p += 16) {
    const uint8_t* dst = *reinterpret_cast<uint8_t* const*>(p);
    const uint8_t* prop = *reinterpret_cast<uint8_t* const*>(p + 8);
    const void* vt = prop ? *reinterpret_cast<void* const*>(prop) : nullptr;
    int c = 0;
    while (c < gbbatch::kPropClasses && env.propVt[c] != vt) ++c;
    if (!vt || c == gbbatch::kPropClasses) return false;
    const intptr_t off = dst - mat;
    const intptr_t end = off + static_cast<intptr_t>(env.propBytes[c]);
    if (off < static_cast<intptr_t>(kCbOff) || end > static_cast<intptr_t>(kCbOff + kCbLen) ||
        (off < 0x190 && end > 0x18c))
      return false;
    MarkDwords(over, static_cast<uint32_t>(off - kCbOff), env.propBytes[c]);
  }
  return true;
}

// Material-level decision (its first candidate item).
void DecideMat(Job& j, MatRec& m) {
  const Env& env = *j.env;
  const int blend = env.blend ? env.blend(m.shader) : gbreccount::kBmNone;
  if (blend != gbreccount::kBmNone && !(blend == gbreccount::kBmAlphaTest && (j.scope & kScopeA2c))) {
    m.why = kRBlend;
    return;
  }
  uint64_t over[2] = {};
  BaseOverrides(over);
  if (!AnimOk(env, m.mat, &m.animN, over)) {
    m.why = kRAnim;
    return;
  }
  uint64_t used[2];
  if (!env.cbUsed || !env.cbUsed(m.shader, m.tech, used)) AllDwords(used);
  m.guard[0] = used[0] & ~over[0];
  m.guard[1] = used[1] & ~over[1];
  m.key = FindKey(*j.tab, m.shader, m.tech, j.flags, m.effect, m.techBegin, j.keyScope);
  if (m.key) shrec::Touch(m.key->lastUse, j.useGen);
  if (!m.key && KeyCooling(*j.tab, m.shader, m.tech, j.flags, m.effect, m.techBegin, j.keyScope, 0, true))
    m.why = kRKeyCooling;  // probed again once the cooldown ends
  else if (!m.key)
    m.why = static_cast<int8_t>(env.compiled && !env.compiled(m.shader, m.tech) ? kRNoCompile : kRKeyPending);
  else if (m.key->state.load(std::memory_order_acquire) <= 0)
    m.why = kRKeyRejected;
  else if (env.vsCurrent && !env.vsCurrent(m.shader, m.tech, m.key->vs))
    m.why = kRNoCompile;  // A2: shadow_inst's entry no longer names the key's VS
  else
    m.why = kRecorded;
}

// Mesh entry still describes the live mesh (once per entry per job).
bool MeshLiveOk(Job& j, int t, const uint8_t* mesh, const shrec::MeshEntry* me) {
  auto live = [&] {
    shrec::MeshLive l;
    const char* why = shrec::ReadMesh(mesh, l);
    return shrec::MeshSame(l, why, *me);  // a rejected entry: the same identity
  };
  size_t s = Mix(reinterpret_cast<uintptr_t>(me)) & (kMeshCache - 1);
  for (uint32_t p = 0; p < kMeshCache; ++p, s = (s + 1) & (kMeshCache - 1)) {
    if (j.meshGen[t][s] != j.gen) {
      const bool ok = live();
      j.meshGen[t][s] = j.gen;
      j.meshKey[t][s] = me;
      j.meshOk[t][s] = ok ? 1 : 0;
      return ok;
    }
    if (j.meshKey[t][s] == me) return j.meshOk[t][s] != 0;
  }
  return live();
}

// Stage A is split in two (R17 S5's pattern): the reads of DCS memory per
// item (PreOne, any worker, chunks of items, no shared writes but the item's
// own Pre slot and the thread's arrays), then the serial commit in vector
// order (CommitBuild, the primary: materials, shaders, decisions, segments).

// The material's reads for thread t (cached per job); a scratch entry when the cache is full.
const PreMat* PreMatFor(Job& j, int t, uint8_t* mat, PreMat* scratch) {
  const Env& env = *j.env;
  PreMat* tab = j.preMats[t];
  size_t i = Mix(reinterpret_cast<uintptr_t>(mat)) & (kPreMatTable - 1);
  PreMat* s = scratch;
  for (uint32_t p = 0; p < 16; ++p, i = (i + 1) & (kPreMatTable - 1)) {
    if (tab[i].gen == j.gen && tab[i].mat == mat) return &tab[i];
    if (tab[i].gen != j.gen) {
      s = &tab[i];
      break;
    }
  }
  *s = PreMat();
  s->mat = mat;
  s->gen = j.gen;
  const uint8_t* props = *reinterpret_cast<uint8_t* const*>(mat + 0x28);
  s->transparent = props && props[0x33] != 0;
  s->shader = *reinterpret_cast<uint8_t**>(mat + 0x30);
  s->shaderOk = s->shader && *reinterpret_cast<void**>(s->shader) == env.shaderVt;
  s->tech = *reinterpret_cast<uint64_t*>(mat + 0x1d8);
  if (s->shaderOk) {
    s->effect = *reinterpret_cast<void**>(s->shader + 0x50);
    s->techBegin = *reinterpret_cast<void**>(s->shader + 0xb0);
    s->rd = FindReads(*j.tab, s->shader, s->tech, s->effect, s->techBegin);
    s->key = FindKey(*j.tab, s->shader, s->tech, j.flags, s->effect, s->techBegin, j.keyScope);
    if (s->rd) shrec::Touch(s->rd->lastUse, j.useGen);
    if (s->key) shrec::Touch(s->key->lastUse, j.useGen);
    if (j.cockpit) {
      s->techCk = *reinterpret_cast<uint64_t*>(mat + 0x1e0);
      s->rdCk = FindReads(*j.tab, s->shader, s->techCk, s->effect, s->techBegin);
      s->keyCk = FindKey(*j.tab, s->shader, s->techCk, j.flags, s->effect, s->techBegin, j.keyScope);
      if (s->rdCk) shrec::Touch(s->rdCk->lastUse, j.useGen);
      if (s->keyCk) shrec::Touch(s->keyCk->lastUse, j.useGen);
    }
  }
  return s;
}

// Per-thread dedupe (stamp = the job's gen): true when new.
bool DdInsertT(Job& j, int t, uint64_t a, uint64_t b) {
  size_t s = Mix(a * 0x9E3779B97F4A7C15ull ^ b * 0xC2B2AE3D27D4EB4Full) & (kTDedupe - 1);
  for (uint32_t p = 0; p < 32; ++p, s = (s + 1) & (kTDedupe - 1)) {
    Dd& d = j.tdd[t][s];
    if (d.stamp != j.gen) {
      d = {a, b, j.gen};
      return true;
    }
    if (d.a == a && d.b == b) return false;
  }
  return true;
}

void AddMissT(Job& j, int t, uint8_t* tex, int64_t aux, int32_t type) {
  if (j.tmissCount[t] == kTMisses ||
      !DdInsertT(j, t, reinterpret_cast<uintptr_t>(tex) ^ 0x1111000000000000ull,
                 static_cast<uint64_t>(aux) * 0x9E3779B97F4A7C15ull ^ static_cast<uint32_t>(type)))
    return;
  j.tmiss[t][j.tmissCount[t]++] = {tex, aux, type};
}

void AddRefreshT(Job& j, int t, const TexEntry* e) {
  if (j.trefreshCount[t] == kTRefresh || !DdInsertT(j, t, reinterpret_cast<uintptr_t>(e), 0x2222)) return;
  j.trefresh[t][j.trefreshCount[t]++] = e;
}

// Stage A reads of item i on thread t: class, material (cached), the stock
// inheritance facts of a pass-1 writer, and for a recordable key the mesh,
// page and texture sets (PS views in the key's slot order). Plain.
// R30 live crash (2026-10-11 20:09:55, AV in RecordRange -> BuildWindow on
// [item+0xd4]): a job whose pass did not come in its frame (stale, late, an
// execution that skipped this frame) kept its workers reading the frame's
// renderables after DCS reset the frame heap for the next frame; the
// renderable's item pointer was another allocation's bytes by then. The
// workers now check the generation before every read phase and stop (the
// job fails: DCS draws that pass stock, as for any failed job); a fault that
// still slips between the check and the read is contained per job when the
// heap was recycled (RecycledFilter), and still latches the recorder off
// otherwise (a real bug).
std::atomic<uint64_t> g_recycledJobs{0}, g_recycledFaults{0}, g_recycledAtPass{0};
std::atomic<uint64_t> g_redoFaultsContained{0};  // issue #3: of g_recycledFaults, in RedoMain
// heapGen 0 = not started through StartJob (offline tests driving a job directly): no check.
inline bool HeapRecycled(const Job& j) {
  return j.heapGen && g_frameHeapGen.load(std::memory_order_acquire) != j.heapGen;
}
// A fault near a scene change (slot change, new render graph): shadow_rec.h SceneChanging.
inline int RecycledFilter(unsigned long code, const Job& j) {
  if (code == EXCEPTION_ACCESS_VIOLATION && (HeapRecycled(j) || shrec::SceneChanging(j.tStart))) {
    g_recycledFaults.fetch_add(1, std::memory_order_relaxed);
    return EXCEPTION_EXECUTE_HANDLER;
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

// R73 (shadow_rec.h R61, second layer): a renderable, item or material pointer
// that is not a plausible heap object (shrec::PlausiblePtr: 8-aligned, at or
// above 64 KB, below 0x800000000000) means the vector names recycled memory.
// The job is dropped like one on a recycled heap: JobMain does not commit it
// (kBuildRecycled), DCS draws the pass stock. Steady state: DCS's objects are
// heap allocations (16-aligned), so this never fires there.
std::atomic<uint64_t> g_implausible{0};  // items whose pointers were not plausible (their jobs dropped)

// Cockpit items (normal_cockpit* candidates in cockpit jobs) that made their DX11Shader DCS's ("unclean"), by
// cause, and the cockpit items left residual because their shader was unclean (live 2026-12-03: 0 % of the cockpit
// executions drawn from lists, ~80 % of their items "inherits an FX variable, or one not analysed yet").
enum CkUnclean : int { kCkNoReads = 0, kCkReadsRejected, kCkInherit, kCkPage, kCkMixed, kCkPassOrTransp, kCkUncleanN };
std::atomic<uint64_t> g_ckUnclean[kCkUncleanN] = {};
std::atomic<uint64_t> g_ckItems{0}, g_ckResidualUnclean{0};
std::atomic<const char*> g_ckReadsWhy{nullptr};  // the last rejected cockpit read set's reason (static strings)
std::atomic<int> g_ckInheritRec{-1};             // one parameter record a cockpit item inherited (-1: none)
// Audit 2026-12-08 (overhead 11): CommitBuild counts a cockpit job's items and unclean causes in locals and adds them to
// the globals once, when it returns (the totals equal one atomic add per item).
struct CkTally {
  uint64_t items = 0;
  uint64_t unclean[kCkUncleanN] = {};
  ~CkTally() {
    if (items) g_ckItems.fetch_add(items, std::memory_order_relaxed);
    for (int k = 0; k < kCkUncleanN; ++k)
      if (unclean[k]) g_ckUnclean[k].fetch_add(unclean[k], std::memory_order_relaxed);
  }
};
inline void Implausible(Job& j, Pre& p) {
  g_implausible.fetch_add(1, std::memory_order_relaxed);
  j.recycled.store(1, std::memory_order_relaxed);
  p.kind = kPreNone;
}

void PreOne(Job& j, int t, size_t i) {
  const Env& env = *j.env;
  Pre& p = j.pre[i];
  p.kind = kPreNone;
  p.thread = static_cast<uint8_t>(t);
  p.pm = nullptr;
  p.key = nullptr;
  p.me = nullptr;
  p.page = nullptr;
  p.setCount = 0;
  p.inherit = p.pageOk = 0;
  p.meshCode = kRMeshPending;
  p.texCode = kRTexUnusable;
  auto* r = static_cast<uint8_t*>(j.snap[i]);
  if (r && !shrec::PlausiblePtr(r)) return Implausible(j, p);
  if (!r || *reinterpret_cast<void**>(r) != env.srVt) return;
  auto* item = *reinterpret_cast<uint8_t**>(r + 0x10);
  if (item && !shrec::PlausiblePtr(item)) return Implausible(j, p);
  auto* mat = item ? *reinterpret_cast<uint8_t**>(item + 0x10) : nullptr;
  if (mat && !shrec::PlausiblePtr(mat)) return Implausible(j, p);
  if (!mat || *reinterpret_cast<void**>(mat) != env.modelVt) return;
  p.kind = kPreModel;
  p.item = item;
  p.mat = mat;
  p.mesh = *reinterpret_cast<uint8_t**>(item + 0xc0);
  p.pass1 = *reinterpret_cast<uint32_t*>(r + 0x60) == 1 ? 1 : 0;
  p.cockpit = r[0x64] ? 1 : 0;
  PreMat scratch;
  const PreMat* pm = PreMatFor(j, t, mat, &scratch);
  if (pm == &scratch) return;  // the cache is full: the commit sees no reads (residual)
  p.pm = pm;
  if (!p.pass1 || (p.cockpit && !j.cockpit) || pm->transparent || !pm->shaderOk) return;
  const bool ck = p.cockpit != 0;
  const uint32_t page = *reinterpret_cast<uint32_t*>(item + 0xd0);
  p.pageIdx = page;
  p.pageOk = PageBuffer(env, page) ? 1 : 0;
  const ReadsEntry* rd = PmReads(pm, ck);
  const uint32_t ntex = ngb::TexN(mat);
  const uint8_t* en = ntex ? EntriesOf(mat, item) : nullptr;
  if (rd && rd->state > 0) {
    uint64_t set[kRecWords] = {};
    for (uint32_t k = 0; k < ntex && k < kMaxTex && en; ++k) {
      const int64_t h = ngb::Tex(mat)[k];
      if (h < 0 || h >= static_cast<int64_t>(kMaxRecords)) continue;
      if (*reinterpret_cast<void* const*>(en + k * 0x18 + 8)) set[h >> 6] |= 1ull << (h & 63);
    }
    for (uint32_t w = 0; w < kRecWords; ++w)
      if (rd->mask[w] & ~set[w]) {
        p.inherit = 1;
        if (ck) {  // diagnostics: one inherited record of a cockpit item (its parameter record index)
          unsigned long b = 0;
          _BitScanForward64(&b, rd->mask[w] & ~set[w]);
          g_ckInheritRec.store(static_cast<int>(w * 64 + b), std::memory_order_relaxed);
        }
      }
  }
  const GbKey* key = PmKey(pm, ck);
  if (!key || key->state.load(std::memory_order_acquire) <= 0 || !rd || rd->state <= 0 || p.inherit || !p.pageOk)
    return;  // the commit gives the reason
  p.key = key;
  const shrec::MeshEntry* me =
      shrec::FindMesh(j.tab->mesh, p.mesh, pm->shader, PmTech(pm, ck), pm->effect, pm->techBegin);
  if (!me) return;  // kRMeshPending
  shrec::Touch(me->lastUse, j.useGen);
  if (!MeshLiveOk(j, t, p.mesh, me)) {
    p.meshCode = kRMeshChanged;  // another object at the address: probed again (the commit asks)
    return;
  }
  if (me->state.load(std::memory_order_acquire) <= 0) {
    p.meshCode = kRMeshRejected;
    return;
  }
  p.meshCode = kRecorded;
  p.me = me;
  p.page = PageSrv(env, page);
  if (!p.page) return;
  if (ntex > kMaxTex || j.tsetCount[t] + ntex > kTSets ||
      j.tviewCount[t] + static_cast<uint32_t>(key->psTexCount) > kTViews) {
    p.texCode = kRTooMany;
    return;
  }
  const uint8_t* recs = *reinterpret_cast<uint8_t* const*>(pm->shader + 0xc8);
  const int64_t nrec = RecordCount(pm->shader);
  const uint64_t size = *reinterpret_cast<uint64_t*>(r + 0x6c);
  p.setFirst = j.tsetCount[t];
  p.viewFirst = j.tviewCount[t];
  SetRef* sets = j.tsets[t] + p.setFirst;
  ID3D11ShaderResourceView** views = j.tviews[t] + p.viewFirst;
  uint32_t found = 0;
  int why = kRecorded;
  for (uint32_t k = 0; k < ntex && en; ++k) {
    const int64_t h = ngb::Tex(mat)[k];
    if (h == -1) continue;
    auto* tex = *reinterpret_cast<uint8_t* const*>(en + k * 0x18 + 8);
    if (!tex) continue;  // slot 26 returns at once: nothing set (an unread record: the inheritance check covers the read ones)
    if (h < 0 || h >= nrec) {
      why = kRTexUnusable;
      break;
    }
    const int64_t aux = *reinterpret_cast<const int64_t*>(en + k * 0x18);
    const int32_t type = *reinterpret_cast<const int32_t*>(recs + h * 0x50 + 0xc);
    const TexEntry* e = TexFind(*j.tex, tex, aux, type);
    if (!e) {
      AddMissT(j, t, tex, aux, type);
      if (why == kRecorded) why = kRTexMiss;
      continue;  // every miss of the draw is requested
    }
    ID3D11ShaderResourceView* v = nullptr;
    if (!e->usable || e->dirty.load(std::memory_order_relaxed) || !TexPick(*e, size, &v) || TexSwapDueGuarded(*e)) {
      // A class, 0x678 or mip-set refusal stays until the texture changes; the rest is retried.
      if (e->usable || e->why == kTwSwap || e->why == kTwFault || e->dirty.load(std::memory_order_relaxed))
        AddRefreshT(j, t, e);
      if (why == kRecorded) why = kRTexUnusable;
      continue;
    }
    if (why != kRecorded) continue;
    sets[p.setCount++] = {e, tex, size, h};
    int q = 0;
    while (q < key->psTexCount && key->psTexH[q] != h) ++q;
    if (q < key->psTexCount) {
      views[q] = v;  // a repeated record: the last set wins, as stock
      found |= 1u << q;
    }
  }
  if (why == kRecorded && found != (1u << key->psTexCount) - 1) why = kRTexSlot;
  p.texCode = static_cast<uint8_t>(why);
  if (why != kRecorded) {
    p.setCount = 0;
    return;
  }
  j.tsetCount[t] += p.setCount;
  j.tviewCount[t] += static_cast<uint32_t>(key->psTexCount);
}

// Reads chunks of items until none is left (t: 0 primary, 1.. helpers).
void PreChunks(Job& j, int t) {
  shrec::LoadScope load(g_load);
  const uint32_t n = static_cast<uint32_t>(j.n);
  for (;;) {
    const uint32_t from = j.preNext.fetch_add(kPreChunk, std::memory_order_relaxed);
    if (from >= n) return;
    const uint32_t to = from + kPreChunk < n ? from + kPreChunk : n;
    // Recycled frame heap (the job's frame is over): the chunk counts as read
    // without touching DCS's renderables; the primary then drops the job.
    if (HeapRecycled(j))
      j.recycled.store(1, std::memory_order_relaxed);
    else
      for (uint32_t i = from; i < to; ++i) PreOne(j, t, i);
    j.preItems[t] += to - from;
    j.preDone.fetch_add(to - from, std::memory_order_release);
  }
}

// Primary: every chunk read (the helpers' last ones included). False after
// kPreWaitUs (a helper stalled: the job is not built). True at once when the
// job is recycled: a helper whose stage-A read faulted (contained) never
// counts its chunk, and the job is dropped anyway (the caller sees recycled);
// before, the primary waited the full kPreWaitUs holding the texture lock.
// Helpers still reading keep the slot busy (SlotBusy), as after a timeout.
bool WaitPre(Job& j) {
  const int64_t t0 = defrec::Qpc();
  const double k = defrec::QpcToUs();
  for (uint32_t spin = 0; j.preDone.load(std::memory_order_acquire) < j.n; ++spin) {
    if (j.recycled.load(std::memory_order_relaxed)) return true;
    if ((defrec::Qpc() - t0) * k > kPreWaitUs) return false;
    // Yield after a short spin (as ClosePhase): on 2-4 core CPUs a pure spin
    // can hold the core the helper it waits for needs, so the job ran late.
    if (spin < 4096)
      _mm_pause();
    else
      SwitchToThread();
  }
  return true;
}

// Commit, pass 2 for one candidate: the material's decision, then the
// item's reads. kRecorded or why not.
int Pass2Commit(Job& j, size_t i) {
  Item& it = j.items[i];
  MatRec& m = j.mats[it.mat];
  const Pre& p = j.pre[i];
  if (m.excluded) return m.mixed ? kRCockpitMix : kRMatExcluded;
  if (j.shaders[it.shader].unclean) return kRUnclean;
  if (m.why < 0) DecideMat(j, m);
  if (m.why != kRecorded) {
    if (m.why == kRKeyPending || m.why == kRKeyCooling) WantProbe(j, i, m.shader, m.tech, p.mesh);
    return m.why;
  }
  if (!p.key || p.key != m.key || !p.pm || p.pm->shader != m.shader || PmTech(p.pm, m.ck) != m.tech)
    return kRKeyPending;  // read against another key state (published meanwhile)
  if (p.meshCode != kRecorded) {
    // A changed mesh is probed again unless an entry of it was superseded lately.
    if (p.meshCode == kRMeshPending ||
        (p.meshCode == kRMeshChanged &&
         !shrec::MeshCooling(j.tab->mesh, p.mesh, m.shader, m.tech, m.effect, m.techBegin, j.useGen)))
      WantProbe(j, i, m.shader, m.tech, p.mesh);
    return p.meshCode;
  }
  if (!p.page) return kRPage;
  if (p.texCode != kRecorded) return p.texCode;
  Cand& c = j.cands[j.candCount];
  c.key = m.key;
  c.mesh = p.me;
  c.page = p.page;
  c.item = static_cast<uint32_t>(i);
  c.pageIdx = p.pageIdx;
  c.setFirst = p.setFirst;
  c.viewFirst = p.viewFirst;
  c.setCount = p.setCount;
  c.thread = p.thread;
  c.alive = 1;
  it.cand = j.candCount++;
  return kRecorded;
}

int FinishBuild(Job& j);

// The serial commit (primary, in vector order, from the Pre slots): texture
// requests, materials and shaders (pass 1: stock inheritance per shader),
// the decisions (pass 2), the verify stride, the island rule and the
// segment limit, then FinishBuild. Plain.
int CommitBuild(Job& j) {
  CkTally tally;  // audit 2026-12-08 (overhead 11): added to g_ckItems / g_ckUnclean once, when this returns
  NextStamp(j);
  j.ownItems = j.ownRuns = j.ownRecItems = 0;
  for (int t = 0; t < kThreads; ++t) {
    for (uint32_t k = 0; k < j.tmissCount[t]; ++k) AddMiss(j, j.tmiss[t][k].tex, j.tmiss[t][k].aux, j.tmiss[t][k].type);
    for (uint32_t k = 0; k < j.trefreshCount[t]; ++k) AddRefresh(j, j.trefresh[t][k]);
  }
  for (size_t i = 0; i < j.n; ++i) {
    Item& it = j.items[i];
    it = {~0u, ~0u, ~0u, static_cast<uint8_t>(kRNotModel), kNoSeg, 0, 0};
    const Pre& p = j.pre[i];
    // Stage 2: every SceneRenderable of the ownship instance (stage 1's test: any material, so also the ones the
    // recorder never records) is bracketed in the handed list; the recordable ones go to segments of their own (or stay
    // residual, kROwnship, with g_ownRecSegs off).
    j.own[i] = 0;
    if (j.ownGroup.root) {
      const auto* r = static_cast<const uint8_t*>(j.snap[i]);
      if (r && *reinterpret_cast<void* const*>(r) == j.env->srVt) {
        const auto* item = *reinterpret_cast<const uint8_t* const*>(r + 0x10);
        if (item && j.ownGroup.Contains(*reinterpret_cast<void* const*>(item + 0x18))) {
          j.own[i] = 1;
          ++j.ownItems;
        }
      }
    }
    if (p.kind != kPreModel) continue;
    uint32_t mi = 0;
    const bool ck = j.cockpit && p.cockpit;  // a cockpit candidate (cockpit jobs)
    MatRec* m = MatFor(j, p.mat, &mi, ck);
    if (!m) return j.result = kBuildOversize;  // a material untracked: its end state could not be restored
    it.mat = mi;
    it.shader = m->shaderIdx;
    m->last = static_cast<int32_t>(i);
    ShaderRec* sh = m->shaderIdx != ~0u ? &j.shaders[m->shaderIdx] : nullptr;
    if (ck) ++tally.items;
    if (!p.pass1 || m->transparent) {
      m->excluded = true;  // another route writes other material bytes
      if (sh && ck && !sh->unclean) ++tally.unclean[kCkPassOrTransp];
      if (sh) sh->unclean = 1;
      it.reason = static_cast<uint8_t>(!p.pass1 ? kRPass : kRTransparent);
      continue;
    }
    if (p.cockpit && !j.cockpit) {
      if (sh) sh->unclean = 1;  // normal_cockpit*: its pass index and reads are not analysed here
      it.reason = kRCockpit;
      continue;
    }
    if (j.cockpit && m->ck != ck) {  // one material, two techniques in this vector: DCS draws it
      m->excluded = m->mixed = true;
      if (sh && !sh->unclean) ++tally.unclean[kCkMixed];
      if (sh) sh->unclean = 1;
      it.reason = kRCockpitMix;
      continue;
    }
    if (!m->shaderOk) {
      it.reason = kRNoShader;
      continue;
    }
    if (!sh) return j.result = kBuildOversize;
    it.writer = 1;
    // The ownship's items: recorded in segments of their own (g_ownRecSegs), else residual. Residual, they are
    // still a writer and a reader of its shader's FX variables, so its shader is DCS's entirely when one of them
    // inherits a variable (a residual draw after a recorded writer would read the stale value: live 2026-10-14,
    // AH-64D, verify found the ownship's geometry off in 1 of 25 compares).
    it.reason = static_cast<uint8_t>(j.own[i] && !j.ownRec ? kROwnship : kRecorded);  // candidate so far
    if (sh->unclean) continue;
    const ReadsEntry* rd =
        p.pm && p.pm->shader == m->shader && PmTech(p.pm, ck) == m->tech ? PmReads(p.pm, ck) : nullptr;
    if (!rd) {
      WantReads(j, m->shader, m->tech);
      if (ck) ++tally.unclean[kCkNoReads];
      sh->unclean = 1;
      continue;
    }
    if (ck) {  // the first cause only (as the shader turns unclean)
      if (rd->state <= 0) {
        ++tally.unclean[kCkReadsRejected];
        if (rd->why) g_ckReadsWhy.store(rd->why, std::memory_order_relaxed);
      } else if (p.inherit) {
        ++tally.unclean[kCkInherit];
      } else if (!p.pageOk) {
        ++tally.unclean[kCkPage];
      }
    }
    if (rd->state <= 0 || p.inherit || !p.pageOk) sh->unclean = 1;
  }
  if (j.cockpit)
    for (size_t i = 0; i < j.n; ++i)
      if (j.items[i].reason == kRecorded && j.pre[i].kind == kPreModel && j.pre[i].cockpit &&
          j.items[i].shader != ~0u && j.shaders[j.items[i].shader].unclean)
        g_ckResidualUnclean.fetch_add(1, std::memory_order_relaxed);
  uint32_t candSeen = 0;
  for (size_t i = 0; i < j.n; ++i) {
    Item& it = j.items[i];
    if (it.reason != kRecorded) continue;
    int why = Pass2Commit(j, i);
    if (why == kRecorded && j.stride > 1 && (candSeen++ % j.stride) == j.stride - 1) {
      why = kRForced;
      j.cands[it.cand].alive = 0;
      it.cand = ~0u;
    }
    it.reason = static_cast<uint8_t>(why);
  }
  for (size_t i = 0; i < j.n; ++i) {
    j.flag[i] = j.items[i].reason == kRecorded ? (j.own[i] ? 2 : 1) : 0;  // 2: an ownship segment's
    j.segWhy[i] = 0;
  }
  uint32_t runs[kMaxSegments][2];
  const uint32_t island = j.stride > 1 ? (std::min)(j.island, j.stride - 1) : j.island;
  const int maxSeg = static_cast<int>(j.maxSeg < 1 ? 1 : j.maxSeg > kMaxSegments ? kMaxSegments : j.maxSeg);
  const int nseg = PlanSegments(j.flag, j.n, island ? island : 1, maxSeg, runs, j.segWhy);
  for (size_t i = 0; i < j.n; ++i) {
    if (!j.segWhy[i]) continue;
    Item& it = j.items[i];
    it.reason = static_cast<uint8_t>(j.segWhy[i] == 1 ? kRIsland : kRSegments);
    if (it.cand != ~0u) j.cands[it.cand].alive = 0;
    it.cand = ~0u;
  }
  j.segCount = static_cast<uint32_t>(nseg);
  for (int k = 0; k < nseg; ++k) {
    Seg& s = j.segs[k];
    s.first = runs[k][0];
    s.end = runs[k][1];
    s.candFirst = j.items[s.first].cand;
    s.candEnd = j.items[s.end - 1].cand + 1;
    for (uint32_t i = s.first; i < s.end; ++i) j.items[i].seg = static_cast<uint8_t>(k);
  }
  for (size_t i = 0; i < j.n; ++i) ++j.reasons[j.items[i].reason];
  return FinishBuild(j);
}

// Stage A. CPU only: DCS memory is read, never written; no D3D call; texture
// views come from the table (the caller holds its lock shared). Plain (the
// pool runs it under SEH).
int BeginBuild(Job& j) {
  j.matCount = j.shaderCount = j.candCount = j.segCount = j.pieceCount = 0;
  for (int t = 0; t < kThreads; ++t) {
    j.tsetCount[t] = j.tviewCount[t] = j.tmissCount[t] = j.trefreshCount[t] = j.preItems[t] = 0;
    j.recUs[t] = 0;
    j.cbBytesT[t] = 0;
    j.tRecDone[t] = 0;
  }
  j.preNext.store(0, std::memory_order_relaxed);
  j.preDone.store(0, std::memory_order_relaxed);
  j.preUs = j.commitUs = 0;
  j.tPreDone = j.tBuilt = 0;
  j.entCount = j.pairCount = j.segMatCount = j.pageCount = j.matRestCount = j.varRestCount = 0;
  j.wantCount = j.readWantCount = j.missCount = j.refreshCount = 0;
  j.recorded = j.draws = 0;
  j.cbBytes = 0;
  j.buildUs = j.recordUs = 0;
  j.swapCount = 0;
  memset(j.reasons, 0, sizeof(j.reasons));
  for (Seg& s : j.segs) s = Seg();
  for (Piece& p : j.pieces) {
    SafeRel(p.cl);
    p = Piece();
  }
  j.n = 0;
  j.begin = nullptr;
  j.result = kBuildNone;
  auto** begin = static_cast<void**>(j.vec[0]);
  auto** end = static_cast<void**>(j.vec[1]);
  j.begin = begin;
  if (!begin || end < begin) return j.result = kBuildNoVector;
  const size_t n = static_cast<size_t>(end - begin);
  if (n > kMaxItems) return j.result = kBuildOversize;
  memcpy(j.snap, begin, n * sizeof(void*));
  j.n = n;
  if (++j.gen == 0) {
    memset(j.matGen, 0, sizeof(j.matGen));
    memset(j.shGen, 0, sizeof(j.shGen));
    memset(j.meshGen, 0, sizeof(j.meshGen));
    memset(j.wantGen, 0, sizeof(j.wantGen));
    memset(j.preMats, 0, sizeof(j.preMats));
    memset(j.tdd, 0, sizeof(j.tdd));
    j.gen = 1;
  }
  return kBuildOk;
}

// The per-segment unique lists, the restore lists and the caster list.
int FinishBuild(Job& j) {
  const Env& env = *j.env;
  for (Seg& s : j.segs) s.draws = 0;
  for (uint32_t k = 0; k < j.segCount; ++k) {
    Seg& s = j.segs[k];
    s.entFirst = j.entCount;
    s.pairFirst = j.pairCount;
    s.matFirst = j.segMatCount;
    s.pageFirst = j.pageCount;
    s.tris = 0;
    NextStamp(j);
    for (uint32_t c = s.candFirst; c < s.candEnd; ++c) {
      Cand& cd = j.cands[c];
      if (!cd.alive) continue;
      ++s.draws;
      Item& it = j.items[cd.item];
      MatRec& m = j.mats[it.mat];
      ++m.rec;
      ++j.shaders[it.shader].rec;
      s.tris += *reinterpret_cast<uint64_t*>(static_cast<uint8_t*>(j.snap[cd.item]) + 0x78);
      if (m.segStamp != j.ddStamp) {
        m.segStamp = j.ddStamp;
        if (j.segMatCount == kMaxSegMats) return j.result = kBuildOversize;
        j.segMats[j.segMatCount++] = it.mat;
      }
      if (DdInsert(j, reinterpret_cast<uintptr_t>(cd.page), 3)) {
        if (j.pageCount == kMaxSegPages) return j.result = kBuildOversize;
        j.segPages[j.pageCount++] = {cd.pageIdx, cd.page};
      }
      for (uint32_t q = 0; q < cd.setCount; ++q) {
        const SetRef& sr = SetsOf(j, cd)[q];
        if (DdInsert(j, reinterpret_cast<uintptr_t>(sr.e), 1)) {
          if (j.entCount == kMaxSegEnts) return j.result = kBuildOversize;
          j.segEntVer[j.entCount] = sr.e->version.load(std::memory_order_relaxed);
          j.segEntId[j.entCount] = sr.e->id;
          j.segEnts[j.entCount++] = sr.e;
          const_cast<TexEntry*>(sr.e)->lastUse.store(j.useGen, std::memory_order_relaxed);
        }
        if (DdInsert(j, reinterpret_cast<uintptr_t>(sr.tex), sr.size ^ 0x5a5a000000000000ull)) {
          if (j.pairCount == kMaxSegPairs) return j.result = kBuildOversize;
          j.segPairs[j.pairCount++] = {sr.tex, sr.size};
        }
      }
    }
    s.entEnd = j.entCount;
    s.pairEnd = j.pairCount;
    s.matEnd = j.segMatCount;
    s.pageEnd = j.pageCount;
    j.draws += s.draws;
  }
  j.recorded = j.draws;
  // Materials whose last item here is recorded: their end state after the pass.
  for (uint32_t mi = 0; mi < j.matCount; ++mi) {
    const MatRec& m = j.mats[mi];
    if (!m.rec || m.last < 0) continue;
    const Item& it = j.items[m.last];
    if (it.seg == kNoSeg) continue;
    if (j.matRestCount == kMaxRestores) return j.result = kBuildOversize;
    j.matRest[j.matRestCount++] = {mi, static_cast<uint32_t>(m.last), it.seg};
  }
  // FX variables whose last writer here is recorded (reverse scan over the
  // writers of the shaders with recorded draws: the first sight is the last
  // writer in vector order).
  NextStamp(j);
  for (size_t i = j.n; i-- > 0;) {
    const Item& it = j.items[i];
    if (!it.writer || it.shader == ~0u || !j.shaders[it.shader].rec) continue;
    const MatRec& m = j.mats[it.mat];
    auto* r = static_cast<uint8_t*>(j.snap[i]);
    auto* item = *reinterpret_cast<uint8_t**>(r + 0x10);
    const bool recorded = it.seg != kNoSeg;
    const Cand* cd = recorded ? &j.cands[it.cand] : nullptr;
    auto note = [&](uint8_t* var, void* value, const SetRef* set = nullptr) -> bool {
      if (!var) return true;
      if (*reinterpret_cast<void**>(var) == nullptr ||
          (*reinterpret_cast<void***>(var))[31] != env.setResource)
        return false;
      if (!DdInsert(j, reinterpret_cast<uintptr_t>(var), 7)) return true;
      if (!recorded) return true;
      if (j.varRestCount == kMaxRestores) return false;
      j.varRest[j.varRestCount++] = {var, value, it.seg, set};
      return true;
    };
    const uint32_t page = *reinterpret_cast<uint32_t*>(item + 0xd0);
    if (PageBuffer(env, page)) {
      const int64_t hsb = *reinterpret_cast<int64_t*>(m.mat + 0x68);
      if (!note(VarOf(m.shader, hsb), recorded ? static_cast<void*>(cd->page) : nullptr))
        return j.result = kBuildVarClass;
    }
    const uint32_t ntex = ngb::TexN(m.mat);
    const uint8_t* en = ntex ? EntriesOf(m.mat, item) : nullptr;
    for (uint32_t k = 0; k < ntex && k < kMaxTex && en; ++k) {
      const int64_t h = ngb::Tex(m.mat)[k];
      if (h == -1 || !*reinterpret_cast<void* const*>(en + k * 0x18 + 8)) continue;
      void* value = nullptr;
      const SetRef* set = nullptr;
      if (recorded) {
        // The set's entry (Pass2One kept every set with a texture, in handle order).
        for (uint32_t q = 0; q < cd->setCount; ++q) {
          const SetRef& sr = SetsOf(j, *cd)[q];
          if (sr.h == h) {
            ID3D11ShaderResourceView* v = nullptr;
            TexPick(*sr.e, sr.size, &v);
            value = v;  // the last set of h wins
            set = &sr;
          }
        }
      }
      if (!note(VarOf(m.shader, h), value, set)) return j.result = kBuildVarClass;
    }
  }
  // DCS's loop: [front, residual items and one exec entry per segment, in order].
  // Stage 2: each run of ownship items bracketed by the switch entries (an exec entry or another residual item
  // closes the run).
  j.swapCount = 0;
  j.ownRuns = 0;
  j.ownRecItems = 0;
  j.swapList[j.swapCount++] = j.front;
  const bool wrap = j.ownItems && g_ownInE && g_ownOutE;
  bool open = false;
  for (size_t i = 0; i < j.n; ++i) {
    const uint8_t s = j.items[i].seg;
    const bool own = wrap && j.own[i];
    if (own && s != kNoSeg) ++j.ownRecItems;
    if (s != kNoSeg && i != j.segs[s].first) continue;
    if (own != open) {
      j.swapList[j.swapCount++] = own ? g_ownInE : g_ownOutE;
      open = own;
      if (own) ++j.ownRuns;
    }
    j.swapList[j.swapCount++] = s == kNoSeg ? j.snap[i] : j.execObj[s];
  }
  if (open) j.swapList[j.swapCount++] = g_ownOutE;
  return j.result = kBuildOk;
}

// Stage A on one thread (the offline tests; workers split PreChunks).
int BuildJob(Job& j) {
  if (BeginBuild(j) != kBuildOk) return j.result;
  PreChunks(j, 0);
  return CommitBuild(j);
}
