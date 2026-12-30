// Observed shaders, snapshots, the published variants, a shadow key compiled
// Part of shadow_inst.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Runtime: observed shaders, compile workers, the variant map
// ---------------------------------------------------------------------------

// dx11backend.dll
constexpr uint32_t kShaderVtbl = 0xb43b8;   // .?AVDX11Shader@RenderAPI@@
constexpr uint32_t kEffectVtbl = 0xbe700;   // .?AVCEffect@D3DX11Effects@@
constexpr uint32_t kEffectGetDevice = 0x66a40, kEffectGetDeviceEnd = 0x66a89;
constexpr uint64_t kEffectGetDeviceHash = 0x5b7086e6edd28963ull;
constexpr uint32_t kShaderVarVtbl = 0xbd320;  // .?AUSShaderGlobalVariable@D3DX11Effects@@
constexpr uint32_t kGetVertexShader = 0x5e790, kGetVertexShaderEnd = 0x5e7fa;  // shader variable vt[32]
constexpr uint64_t kGetVertexShaderHash = 0xc13a45cdca71d942ull;
constexpr uint32_t kCtorFields = 0x1c883, kCtorFieldsEnd = 0x1c8d8;  // +0x58, +0x78, +0x98 stores
constexpr uint64_t kCtorFieldsHash = 0xd87db5cfa62bb7b3ull;
constexpr uint32_t kKeyBuilder = 0xa1a60, kKeyBuilderEnd = 0xa1be8;
constexpr uint64_t kKeyBuilderHash = 0xdfc520925718cb4full;
constexpr uint32_t kMacroBuilder = 0xa19d0, kMacroBuilderEnd = 0xa1a55;
constexpr uint64_t kMacroBuilderHash = 0xefaa4847922b6b10ull;
constexpr uint32_t kTechVtbl = 0xb9608;     // .?AUSTechnique@D3DX11Effects@@
constexpr uint32_t kPassVtbl = 0xb96b0;     // .?AUSPassBlock@D3DX11Effects@@
// NGModel.dll
constexpr uint32_t kModelMatVtbl = 0x592f0;  // .?AVModelMaterialMT@model@@

// Where this build has them: the recorded RVAs above, or where reloc.h
// re-found them in another build (0 = not found). Set by VerifyBuild; until
// then the recorded RVAs (the tests' fake modules use those).
struct Addrs {
  uint32_t shader = kShaderVtbl, effect = kEffectVtbl, effectGetDevice = kEffectGetDevice;
  uint32_t shaderVar = kShaderVarVtbl, getVertexShader = kGetVertexShader, tech = kTechVtbl, pass = kPassVtbl;
  uint32_t model = kModelMatVtbl;
};
Addrs g_at;

constexpr int kMaxPasses = 16;  // normal_cockpit*: 9 passes
constexpr int kMaxDefines = 128;
// Compile workers: [Model] ShaderCompileWorkers, by default a quarter of the logical processors, 2 to 6
// (shader_cache_dir.h). They were 2: ~200 keys of two ~1.4 s compiles each took 4.5 to 5 minutes after a start
// without a cache, and that long the instanced / batched / recorded paths were only partly active.
constexpr int kMaxWorkers = qvcachedir::kMaxWorkers;
int g_workerCount = 2;  // threads started by Install

// What a snapshot / key / map entry is for: the shadow casters (R12, techniques
// mat+0x210/0x218) or the main passes (R13, techniques mat+0x1d8 normal* and
// mat+0x1e0 normal_cockpit*, selected by 0x15e20 for model passes 1 and 2).
enum : int { kKindShadow = 0, kKindGb = 1, kKinds = 2 };
constexpr uint32_t kTechOffset[kKinds][2] = {{0x210, 0x218}, {0x1d8, 0x1e0}};

// Raw snapshot of one DX11Shader, taken on the render thread (POD: built
// under SEH, no unwinding objects).
struct Snapshot {
  void* shader;
  void* effect;
  void* techBegin;
  int kind;                  // kKind*, set before the snapshot is taken
  uint64_t tech[2];          // kTechOffset[kind]
  char techName[2][64];
  uint32_t passes[2];        // 0: technique absent (G-buffer cockpit technique only)
  void* dcsVs[2][kMaxPasses];  // FX pass VS objects (not referenced)
  char path[260];
  char key[8192];
  uint32_t defineCount;
  struct {
    char name[0x48];
    char value[0x48];
    uint8_t keyValue;
  } defines[kMaxDefines];
  const char* why;  // set when the snapshot is unusable
  bool dead;        // the DX11Shader was destroyed meanwhile (ForgetShader): its texture reads are not published
  Snapshot* inboxNext;  // R90 H2: link in g_inbox (render thread -> workers, no lock)
};

// Compiled result of one key (shared by every DX11Shader with that key).
struct PassVs {
  std::vector<uint8_t> bytecode;  // (b)
  ID3D11VertexShader* vs = nullptr;
  VariantDiff diff;
  DisasmDiff disasm;  // G-buffer keys (check 4)
};
struct TechVs {
  std::string name;
  std::vector<int> passVs;       // index into KeyResult::vs per pass
  std::vector<PassGate> gates;   // G-buffer keys: per pass, from (a)
};
struct KeyResult {
  std::string key, path, why;  // why empty = OK
  std::string line;            // the logged one-line summary
  int kind = kKindShadow;
  uint32_t index = 0;          // order of completion
  bool ok = false, done = false;
  bool cached = false;         // loaded from the disk cache (no compile ran)
  double msA = 0, msB = 0;
  size_t defines = 0;
  std::vector<PassVs> vs;  // distinct (b) VS blobs
  std::vector<TechVs> techs;
  // Shadow keys, from (a): what each shadow technique binds (shadow_tex.h's
  // read mask) and every variable name of the effect. Empty when (a) did not
  // compile or parse; filled even when (b) fails.
  std::vector<TechReads> reads;
  std::vector<std::string> fxVars;  // sorted
  std::vector<Snapshot*> waiters;  // other DX11Shaders with this key, published when done
};

// Variant map: (DX11Shader*, technique handle, pass) -> our VS. Shadow and
// G-buffer entries share it (their technique handles differ). Lock-free
// lookups (for stage 2), inserts under g_mutex; entries are only dropped at
// unload. The fingerprint (effect, technique array) guards against a reused
// DX11Shader address until the destructor hook is wired (stage 2).
// kFlagBlendNone: the shader's BLEND_MODE define evaluates to BM_NONE (absent,
// "BM_NONE" or "0"; no shader source defines BLEND_MODE itself [V grep]), so
// its normal* passes use DISABLE_ALPHA_BLEND + ENABLE_DEPTH_BUFFER
// (shader_macroses.hlsl). kFlagDeferredP0: pass 0 of the normal* (not
// normal_cockpit*) technique, whose PS writes at least 5 render targets (the
// G-buffer, deferred/GBuffer.hlsl target0-4[5]).
enum : uint8_t { kFlagPrevUnused = 1, kFlagPsoVsOnly = 2, kFlagGate = 4, kFlagBlendNone = 8, kFlagDeferredP0 = 16 };
struct MapEntry {
  std::atomic<void*> shader{nullptr};
  uint64_t tech = 0;
  uint32_t pass = 0;
  uint8_t kind = 0;
  uint8_t flags = 0;          // kFlag*: G-buffer reflection gate of this pass
  uint64_t cbUsed[2] = {};    // def_uniforms dwords read by any stage of this pass
  void* effect = nullptr;
  void* techBegin = nullptr;
  void* dcsVs = nullptr;
  std::atomic<ID3D11VertexShader*> vs{nullptr};  // set once created
  // The finished key and this pass's gate (immutable once published; freed
  // only by Shutdown). GbPassReadTextures reads the pass's read set from it.
  const KeyResult* result = nullptr;
  const PassGate* gate = nullptr;
};
constexpr size_t kMapSize = 8192;  // power of two
MapEntry* g_map = nullptr;
// g_mapUsed: bumped by every publish and every forget (shadow_batch.h keys
// its plans on it: any change to the map invalidates them). g_mapOccupied:
// slots that are not empty (live entries and tombstones), the fill cap.
// g_mapUsedKind: live entries per kind.
std::atomic<uint32_t> g_mapUsed{0};
std::atomic<uint32_t> g_mapOccupied{0};
std::atomic<uint32_t> g_mapUsedKind[kKinds] = {};
std::atomic<uint32_t> g_mapForgotten{0};
std::atomic<bool> g_mapCapLogged{false};
// A forgotten entry (ForgetShader). Lookups probe past it; PublishLocked
// reuses it, so destroyed shaders (mission reloads) do not fill the map.
inline void* MapTomb() { return reinterpret_cast<void*>(uintptr_t{1}); }

inline size_t MapHash(const void* s, uint64_t tech, uint32_t pass) {
  uint64_t h = (reinterpret_cast<uintptr_t>(s) >> 4) * 0x9E3779B97F4A7C15ull;
  h ^= (tech * 0xC2B2AE3D27D4EB4Full) ^ (pass * 0x165667B19E3779F9ull);
  return static_cast<size_t>(h ^ (h >> 29)) & (kMapSize - 1);
}

// The published entry of (shader, tech, pass) whose fingerprint matches the
// shader's current effect and technique array; nullptr if none. A stale entry
// of a destroyed shader at the same address is skipped (PublishLocked adds the
// new one further along the probe chain).
const MapEntry* FindEntry(void* shader, uint64_t tech, uint32_t pass) {
  if (!g_map || !shader) return nullptr;
  uint8_t* s = static_cast<uint8_t*>(shader);
  void* effect = *reinterpret_cast<void**>(s + 0x50);
  void* techBegin = *reinterpret_cast<void**>(s + 0xb0);
  size_t i = MapHash(shader, tech, pass);
  for (size_t probe = 0; probe < kMapSize; ++probe, i = (i + 1) & (kMapSize - 1)) {
    void* k = g_map[i].shader.load(std::memory_order_acquire);
    if (!k) return nullptr;
    const MapEntry& e = g_map[i];
    // The re-load: the slot was not forgotten and reused while its fields were read.
    if (k == shader && e.tech == tech && e.pass == pass && e.effect == effect && e.techBegin == techBegin &&
        e.shader.load(std::memory_order_acquire) == k)
      return &e;
  }
  return nullptr;
}

// Stage 2 entry point: our instanced VS for this shader/technique/pass, or
// nullptr (not ready, rejected, or a different effect at that address).
// Works for the shadow techniques and for normal* / normal_cockpit*.
ID3D11VertexShader* FindVsEx(void* shader, uint64_t tech, uint32_t pass, void** dcsVs);
ID3D11VertexShader* FindVs(void* shader, uint64_t tech, uint32_t pass) { return FindVsEx(shader, tech, pass, nullptr); }

// Also returns the DCS VS the variant was built against (stage 2 checks it).
ID3D11VertexShader* FindVsEx(void* shader, uint64_t tech, uint32_t pass, void** dcsVs) {
  const MapEntry* e = FindEntry(shader, tech, pass);
  if (!e) return nullptr;
  if (dcsVs) *dcsVs = e->dcsVs;
  return e->vs.load(std::memory_order_acquire);
}

// R13 gate: true only when reflection of our unmodified (a) compile proves
// that no stage of this technique pass reads prevFrameTransform (CB
// +0x20..+0x5f = mat+0xb0..0xef), so a batching key may leave those bytes
// out. false: used, not analysed, or not published (then key on them).
bool PrevTransformUnused(void* shader, uint64_t tech, uint32_t pass) {
  const MapEntry* e = FindEntry(shader, tech, pass);
  return e && (e->flags & kFlagGate) && (e->flags & kFlagPrevUnused);
}

// def_uniforms dwords read by any stage of this pass (bit i = CB bytes
// 4i..4i+3 = mat+0x90+4i..), for a minimal exact batching key. false when
// the pass was not analysed.
bool CbUsedDwords(void* shader, uint64_t tech, uint32_t pass, uint64_t out[2]) {
  const MapEntry* e = FindEntry(shader, tech, pass);
  if (!e || !(e->flags & kFlagGate)) return false;
  out[0] = e->cbUsed[0];
  out[1] = e->cbUsed[1];
  return true;
}

// kFlag* of the published entry (0 when none). G-buffer stage 2 reads it.
uint8_t EntryFlags(void* shader, uint64_t tech, uint32_t pass) {
  const MapEntry* e = FindEntry(shader, tech, pass);
  return e ? e->flags : 0;
}

// True when the define list leaves BLEND_MODE at BM_NONE (see kFlagBlendNone):
// absent (#if treats an undefined name as 0 == BM_NONE), "BM_NONE" or "0".
inline bool BlendModeNone(const Snapshot& s) {
  for (uint32_t i = 0; i < s.defineCount && i < static_cast<uint32_t>(kMaxDefines); ++i) {
    if (strcmp(s.defines[i].name, "BLEND_MODE") != 0) continue;
    const char* v = s.defines[i].value;
    return strcmp(v, "BM_NONE") == 0 || strcmp(v, "0") == 0;
  }
  return true;
}

std::atomic<int> g_state{0};  // 0 = not tried, 1 = ready, -1 = unavailable, -2 = unloaded (final)
std::atomic<bool> g_on{false};          // [Model] ShadowInstancing (stage 1: compile + log)
std::atomic<bool> g_collect{false};     // observer queues new shaders (g_on or the suite phase)
std::atomic<bool> g_collectGb{false};   // G-buffer observer queues new shaders ([Suite] GBufferInstCompile)
std::atomic<bool> g_onGb{false};        // [Model] GBufferBatching wants the G-buffer keys collected
std::atomic<bool> g_gbInstalled{false};  // G-buffer observer registered on gb_count.h's hook
std::atomic<bool> g_stop{false};
std::atomic<int> g_inObserver{0};
uint8_t* g_dx = nullptr;
uint8_t* g_ng = nullptr;
void* g_shaderVtbl = nullptr;
void* g_modelVtbl = nullptr;
std::wstring g_root;  // ...\Bazar\shaders\ .
Compiler g_compiler;
std::mutex g_mutex;  // queue, results, device
std::condition_variable g_cv;
std::vector<Snapshot*> g_queue;
std::unordered_map<std::string, KeyResult*> g_results;  // by key
std::vector<std::pair<Snapshot*, KeyResult*>> g_pendingCreate;  // single-threaded device: created on the render thread
// R90 H2: new snapshots from the render thread (ObserveBody), a lock-free push-only stack. Moved into g_queue (in
// arrival order) under g_mutex by whoever holds it next: the pushing thread when try_lock succeeds, a worker
// before it waits (workers re-check every 100 ms), ForgetShader, Snap, Shutdown. Before, the render thread
// took g_mutex for every new shader, behind a worker holding it while the driver created VS objects.
std::atomic<Snapshot*> g_inbox{nullptr};
std::atomic<uint32_t> g_inboxCount{0};
std::atomic<uint32_t> g_pendingCount{0};
HANDLE g_workers[kMaxWorkers] = {};
int g_busy = 0;  // workers inside a compile
// Written under g_mutex, read without it by the worker and the render thread: atomic, the flag stored first.
struct DevicePtr : std::atomic<ID3D11Device*> {
  using std::atomic<ID3D11Device*>::atomic;
  using std::atomic<ID3D11Device*>::operator=;
  ID3D11Device* operator->() const { return load(); }
};
DevicePtr g_device{nullptr};
// The d3d11 device under g_device while that is ReShade's wrapper (d3d_proxy.h BehindReShadeWhy); a reference is held.
DevicePtr g_underDevice{nullptr};
// The device the recorders make their deferred contexts on and whose immediate context runs their lists: d3d11's own,
// never a wrapper (d3d_proxy.h). Null: none known, or g_device is a wrapper with no known device under it.
ID3D11Device* RecorderDevice() {
  if (ID3D11Device* under = g_underDevice) return under;
  ID3D11Device* dev = g_device;
  return dev && d3dproxy::Classify(dev).kind != d3dproxy::kProxy ? dev : nullptr;
}
// Where the compile workers create their VS objects: under ReShade's wrapper, so that no add-on is called on them (the batchers' offset
// buffers too).
ID3D11Device* CreatingDevice() {
  ID3D11Device* under = g_underDevice;
  return under ? under : g_device.load();
}
std::atomic<bool> g_deviceSingleThreaded{false};
std::atomic<bool> g_deviceChecked{false};
std::atomic<uint32_t> g_seenShaders{0}, g_rejectedSnapshots{0}, g_keysDone{0}, g_keysOk{0}, g_vsCreated{0};
std::atomic<uint32_t> g_seenGb{0}, g_rejectedGb{0}, g_keysDoneGb{0}, g_keysOkGb{0};  // G-buffer kind
std::atomic<uint32_t> g_vsCreatedKind[kKinds] = {};
std::atomic<uint32_t> g_logIndex{0};
std::vector<std::string> g_rejectLog;  // under g_mutex: why snapshots were unusable (first few)

// Seen-shader sets (lock-free, insert-only), one per kind: a shader already
// queued for its shadow techniques is queued again for its G-buffer ones.
constexpr size_t kSeenSize = 4096;
std::atomic<void*> g_seen[kSeenSize];
std::atomic<void*> g_seenSetGb[kSeenSize];
// Shaders snapshotted again from a cockpit material (ObserveCockpit): the G-buffer set holds a shader from its
// first material, and a shader first seen on a material without a cockpit technique (mat+0x1e0 out of range: an
// external model) never published normal_cockpit*, so the G-buffer recorder's read set for it stayed pending.
std::atomic<void*> g_seenSetGbCk[kSeenSize];
std::atomic<uint64_t> g_ckResnaps{0};  // cockpit re-snapshots taken
// Its keys: shader + technique handle (handles are 1-based and small; a DX11Shader object is far larger than that,
// so two shaders never share a key).
constexpr uint64_t kCkTechMax = 127;  // below the DX11Shader object size (fields up to +0xd8): no overlap
inline void* CkSeenKey(void* shader, uint64_t tech) {
  return reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(shader) + static_cast<uintptr_t>(tech));
}

// Set when a whole scan found neither the shader nor a free or forgotten slot;
// cleared by ForgetShader. Observe runs for every caster of every frame:
// without it a full set cost a 4096-slot scan per caster on the render thread.
std::atomic<bool> g_seenFull[3] = {};  // shadow, G-buffer, G-buffer cockpit

bool MarkSeen(void* shader, int kind = kKindShadow, bool cockpit = false) {
  std::atomic<void*>* set = cockpit ? g_seenSetGbCk : kind == kKindGb ? g_seenSetGb : g_seen;
  std::atomic<bool>& full = g_seenFull[cockpit ? 2 : kind == kKindGb ? 1 : 0];
  if (full.load(std::memory_order_relaxed)) return false;
  // Forgotten shaders (ForgetShader's tombstone, 1) are skipped by the
  // search and their slots reused by inserts: before, they were never
  // reused, so destroyed shaders (mission reloads) filled the set for good.
  void* const tomb = reinterpret_cast<void*>(uintptr_t{1});
  std::atomic<void*>* reuse = nullptr;
  size_t i = (reinterpret_cast<uintptr_t>(shader) >> 4) * 0x9E3779B97F4A7C15ull >> 52 & (kSeenSize - 1);
  for (size_t probe = 0; probe < kSeenSize; ++probe, i = (i + 1) & (kSeenSize - 1)) {
    void* k = set[i].load(std::memory_order_relaxed);
    if (k == shader) return false;
    if (k == tomb) {
      if (!reuse) reuse = &set[i];
      continue;
    }
    if (!k) {
      std::atomic<void*>* slot = reuse ? reuse : &set[i];
      void* expected = reuse ? tomb : nullptr;
      if (slot->compare_exchange_strong(expected, shader)) return true;
      if (expected == shader) return false;
      if (reuse) {  // the tombstone went meanwhile: retry with the free slot
        reuse = nullptr;
        expected = nullptr;
        if (set[i].compare_exchange_strong(expected, shader)) return true;
        if (expected == shader) return false;
      }
    }
  }
  if (reuse) {
    void* expected = tomb;
    if (reuse->compare_exchange_strong(expected, shader)) return true;
    if (expected == shader) return false;
  }
  full.store(true, std::memory_order_relaxed);
  return false;  // full: ignore
}

// Result-map key: the DCS key, prefixed for the G-buffer kind.
// The G-buffer kind adds the snapshot's technique names: def_material.fx has each technique twice (TECHNIQUE_POSTFIX
// _cf and _cf_db, depth bias), a key's compile analyses only the snapshot's two techniques, and a material on the
// same key with the other pair (cockpit panels with normal_cockpit_cf_db, 2026-12-03) found the key's result
// without its technique: nothing published, the recorder's read set pending for good. The disk cache identity
// (WriteIdentity) already holds the names.
std::string ResultKey(const Snapshot& s) {
  if (s.kind != kKindGb) return std::string(s.key);
  std::string k = "gb|" + std::string(s.key);
  for (int t = 0; t < 2; ++t) k += std::string("|") + (s.passes[t] ? s.techName[t] : "");
  return k;
}

// MSVC std::string at p: copies at most cap-1 chars; false if implausible.
bool CopyStdString(const uint8_t* p, char* out, size_t cap) {
  const uint64_t size = *reinterpret_cast<const uint64_t*>(p + 0x10);
  const uint64_t res = *reinterpret_cast<const uint64_t*>(p + 0x18);
  if (res < 15 || size > res || size >= cap) return false;
  const char* s = res > 15 ? *reinterpret_cast<const char* const*>(p) : reinterpret_cast<const char*>(p);
  memcpy(out, s, size);
  out[size] = 0;
  return strlen(out) == size;
}

bool CopyCString(const uint8_t* p, size_t max, char* out) {
  const void* z = memchr(p, 0, max);
  if (!z) return false;
  const size_t n = static_cast<const uint8_t*>(z) - p;
  memcpy(out, p, n + 1);
  return true;
}

template <typename F>
F VSlot(void* obj, int slot) {
  return reinterpret_cast<F>((*static_cast<void***>(obj))[slot]);
}

// Reads one DX11Shader (render thread). Plain C: runs under __try.
const char* SnapshotRaw(uint8_t* mat, uint8_t* sh, Snapshot& s) {
  s.shader = sh;
  s.effect = *reinterpret_cast<void**>(sh + 0x50);
  s.techBegin = *reinterpret_cast<void**>(sh + 0xb0);
  if (!s.effect || *static_cast<void**>(s.effect) != g_dx + g_at.effect) return "effect at +0x50 is not a CEffect";
  if (!CopyStdString(sh + 0x58, s.path, sizeof(s.path))) return "+0x58 is not a plausible std::string";
  if (!CopyStdString(sh + 0x78, s.key, sizeof(s.key))) return "+0x78 is not a plausible std::string";
  const size_t pl = strlen(s.path);
  if (pl < 4 || !strchr(s.path, '.')) return "+0x58 does not name a shader file";
  if (strncmp(s.key, s.path, pl) != 0) return "+0x78 does not start with +0x58";
  uint8_t* db = *reinterpret_cast<uint8_t**>(sh + 0x98);
  uint8_t* de = *reinterpret_cast<uint8_t**>(sh + 0xa0);
  uint8_t* dc = *reinterpret_cast<uint8_t**>(sh + 0xa8);
  if (de < db || dc < de || (de - db) % 0xa0 != 0 || (de - db) / 0xa0 > kMaxDefines)
    return "+0x98 is not a plausible vector of 0xa0-byte defines";
  s.defineCount = static_cast<uint32_t>((de - db) / 0xa0);
  for (uint32_t i = 0; i < s.defineCount; ++i) {
    uint8_t* e = db + i * 0xa0;
    if (!CopyCString(e + 8, 0x48, s.defines[i].name) || !s.defines[i].name[0]) return "define name not terminated";
    if (!CopyCString(e + 0x58, 0x48, s.defines[i].value)) return "define value not terminated";
    s.defines[i].keyValue = *reinterpret_cast<uint64_t*>(e + 0x50) != 0;
  }
  // Techniques: records of 0x50 bytes at +0xb0, handles 1-based, name =
  // std::string at the record, object at +0x20 [V shadow_tex.h].
  uint8_t* techEnd = *reinterpret_cast<uint8_t**>(sh + 0xb8);
  const uint64_t techCount = (techEnd - static_cast<uint8_t*>(s.techBegin)) / 0x50;
  const int kind = s.kind == kKindGb ? kKindGb : kKindShadow;
  for (int t = 0; t < 2; ++t) {
    s.tech[t] = *reinterpret_cast<uint64_t*>(mat + kTechOffset[kind][t]);
    if (kind == kKindGb && t == 1 && (s.tech[t] < 1 || s.tech[t] > techCount)) {
      s.passes[t] = 0;  // no cockpit technique: only normal* is compiled
      continue;
    }
    if (s.tech[t] < 1 || s.tech[t] > techCount) return "technique handle out of range";
    uint8_t* rec = static_cast<uint8_t*>(s.techBegin) + (s.tech[t] - 1) * 0x50;
    if (!CopyStdString(rec, s.techName[t], sizeof(s.techName[t]))) return "technique name unreadable";
    void* tech = *reinterpret_cast<void**>(rec + 0x20);
    if (!tech || *static_cast<void**>(tech) != g_dx + g_at.tech) return "technique is not an FX technique";
    struct {
      const char* name;
      uint32_t passes, annotations;
    } td = {};
    if (VSlot<long(__fastcall*)(void*, void*)>(tech, 4)(tech, &td) < 0) return "technique GetDesc failed";
    if (td.passes == 0 || td.passes > kMaxPasses) return "unexpected pass count";
    s.passes[t] = td.passes;
    for (uint32_t p = 0; p < td.passes; ++p) {
      s.dcsVs[t][p] = nullptr;
      void* pass = VSlot<void*(__fastcall*)(void*, uint32_t)>(tech, 7)(tech, p);
      if (!pass || *static_cast<void**>(pass) != g_dx + g_at.pass) return "pass is not an FX pass block";
      struct {
        void* var;
        uint32_t index;
      } pd = {};
      if (VSlot<long(__fastcall*)(void*, void*)>(pass, 5)(pass, &pd) < 0 || !pd.var) return "pass VS desc failed";
      if (*static_cast<void**>(pd.var) != g_dx + g_at.shaderVar) continue;  // not a global shader variable
      ID3D11VertexShader* vs = nullptr;
      if (VSlot<long(__fastcall*)(void*, uint32_t, ID3D11VertexShader**)>(pd.var, 32)(pd.var, pd.index, &vs) >= 0 &&
          vs) {
        s.dcsVs[t][p] = vs;
        vs->Release();  // the effect keeps its own reference
      }
    }
  }
  return nullptr;
}

const char* SnapshotGuarded(uint8_t* mat, uint8_t* sh, Snapshot& s) {
  __try {
    return SnapshotRaw(mat, sh, s);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return "access violation while reading the shader";
  }
}

// DCS's device, from the first usable shader (render thread).
long GetDeviceGuarded(void* effect, ID3D11Device** dev) {
  __try {
    return VSlot<long(__fastcall*)(void*, ID3D11Device**)>(effect, 4)(effect, dev);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return E_FAIL;
  }
}

void CheckDevice(const Snapshot& s) {
  if (g_deviceChecked.exchange(true)) return;
  ID3D11Device* dev = nullptr;
  if (GetDeviceGuarded(s.effect, &dev) < 0 || !dev) {
    Log("shadow inst: CEffect::GetDevice failed; no VS objects will be created");
    return;
  }
  // Same device as DCS's own VS of this pass?
  ID3D11Device* vsDev = nullptr;
  void* dcsVs = s.dcsVs[0][0] ? s.dcsVs[0][0] : s.dcsVs[1][0];
  if (!dcsVs && d3dproxy::Classify(dev).kind == d3dproxy::kProxy) {  // the device under it is known by a VS: the next snapshot
    dev->Release();
    g_deviceChecked = false;
    return;
  }
  if (dcsVs) static_cast<ID3D11VertexShader*>(dcsVs)->GetDevice(&vsDev);
  const UINT flags = dev->GetCreationFlags();
  const D3D_FEATURE_LEVEL fl = dev->GetFeatureLevel();
  const bool match = !dcsVs || vsDev == dev;
  Log("shadow inst: device %p from CEffect::GetDevice (feature level %x, creation flags 0x%x%s); DCS's shadow VS "
      "belongs to %s",
      dev, static_cast<unsigned>(fl), flags, (flags & D3D11_CREATE_DEVICE_SINGLETHREADED) ? " SINGLETHREADED" : "",
      !dcsVs ? "(no global VS variable to check)" : match ? "the same device" : "ANOTHER device");
  const char* refused = nullptr;
  if (!match) {
    d3dproxy::NoteDevice(dev);  // R146: a device proxy (ReShade) hands DCS a wrapper device
    refused = d3dproxy::BehindReShadeWhy(dev, vsDev);
  }
  if (!refused && fl < D3D_FEATURE_LEVEL_11_0) refused = "its feature level is below 11.0";
  if (refused) {
    if (vsDev) vsDev->Release();
    dev->Release();
    Log("shadow inst: device rejected (%s); no VS objects will be created", refused);
    return;
  }
  if (!match) {
    Log("shadow inst: ReShade's device taken, as DCS does; the recorders work on d3d11's own device %p under it", vsDev);
    g_underDevice = vsDev;  // the reference goes with it
  } else if (vsDev) {
    vsDev->Release();
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_device == dev) {  // AdoptDevice had it already
    dev->Release();
    return;
  }
  // (An adopted device this one replaces keeps its reference: a reader may be between the load and its AddRef.)
  g_deviceSingleThreaded = (flags & D3D11_CREATE_DEVICE_SINGLETHREADED) != 0;
  g_device = dev;
}

// DCS's device learnt elsewhere (perception_device.h) while neither shadow instancing nor the split filter finds it: the
// other features take it from g_device and must not need either of them. Takes over the caller's reference. Worker.
bool AdoptDevice(ID3D11Device* dev) {
  if (!dev) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_device || dev->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
    dev->Release();
    return false;
  }
  g_deviceSingleThreaded = (dev->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) != 0;
  g_device = dev;
  return true;
}

// Creates the missing VS objects of one key on dev. R90 H2: a worker calls it without g_mutex for a key it is
// still compiling (r is that worker's alone until it marks it done, and the device is free threaded); the
// single-threaded device path calls it through CreateVsLocked.
void CreateVsOn(ID3D11Device* dev, KeyResult& r) {
  if (!r.ok || !dev) return;
  for (PassVs& p : r.vs) {
    if (p.vs) continue;
    if (SUCCEEDED(dev->CreateVertexShader(p.bytecode.data(), p.bytecode.size(), nullptr, &p.vs))) {
      g_vsCreated.fetch_add(1);
      g_vsCreatedKind[r.kind == kKindGb ? kKindGb : kKindShadow].fetch_add(1);
    }
  }
}
// Caller holds g_mutex; runs on a worker, or on the render thread for a single-threaded device.
void CreateVsLocked(KeyResult& r) { CreateVsOn(CreatingDevice(), r); }

// R90 H2: g_inbox into g_queue, oldest first. Caller holds g_mutex.
void DrainInboxLocked() {
  Snapshot* h = g_inbox.exchange(nullptr, std::memory_order_acquire);
  Snapshot* fifo = nullptr;
  while (h) {  // the stack is newest first
    Snapshot* n = h->inboxNext;
    h->inboxNext = fifo;
    fifo = h;
    h = n;
  }
  while (fifo) {
    Snapshot* n = fifo->inboxNext;
    fifo->inboxNext = nullptr;
    g_queue.push_back(fifo);
    g_inboxCount.fetch_sub(1, std::memory_order_relaxed);
    fifo = n;
  }
}

// R90 H2: the render thread's queue push; never waits for g_mutex.
void InboxPush(Snapshot* s) {
  Snapshot* h = g_inbox.load(std::memory_order_relaxed);
  do {
    s->inboxNext = h;
  } while (!g_inbox.compare_exchange_weak(h, s, std::memory_order_release, std::memory_order_relaxed));
  g_inboxCount.fetch_add(1, std::memory_order_relaxed);
  std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);
  if (!lock.owns_lock()) return;  // a worker takes it within 100 ms
  DrainInboxLocked();
  g_cv.notify_all();
}

// Creates the key's VS objects if needed and publishes the shader's map
// entries. Caller holds g_mutex.
void PublishLocked(const Snapshot& s, KeyResult& r) {
  if (!r.ok || !g_map) return;
  CreateVsLocked(r);
  if (s.dead) return;  // destroyed meanwhile (ForgetShader already ran): its entries would never match or be reclaimed
  for (int t = 0; t < 2; ++t) {
    const TechVs* tv = nullptr;
    for (const TechVs& x : r.techs)
      if (x.name == s.techName[t]) tv = &x;
    if (!tv) continue;
    for (uint32_t p = 0; p < s.passes[t] && p < tv->passVs.size(); ++p) {
      size_t i = MapHash(s.shader, s.tech[t], p);
      MapEntry* slot = nullptr;  // the first tombstone on the chain, else the empty slot that ends it
      for (size_t probe = 0; probe < kMapSize; ++probe, i = (i + 1) & (kMapSize - 1)) {
        MapEntry& e = g_map[i];
        void* k = e.shader.load(std::memory_order_relaxed);
        if (k == s.shader && e.tech == s.tech[t] && e.pass == p) {
          if (e.effect == s.effect && e.techBegin == s.techBegin) {  // already published
            slot = nullptr;
            break;
          }
          continue;  // stale entry of a destroyed shader at the same address: keep probing
        }
        if (k == MapTomb()) {
          if (!slot) slot = &e;
          continue;
        }
        if (k) continue;
        if (!slot) {
          if (g_mapOccupied.load() >= kMapSize * 3 / 4) {
            if (!g_mapCapLogged.exchange(true))
              Log("shadow inst: instancing map full (%u entries); shaders published later get no instanced VS",
                  g_mapOccupied.load());
            break;
          }
          slot = &e;
          g_mapOccupied.fetch_add(1);
        }
        break;
      }
      if (slot) {
        MapEntry& e = *slot;  // empty or a tombstone: lookups never match it while it is filled
        e.tech = s.tech[t];
        e.pass = p;
        e.effect = s.effect;
        e.techBegin = s.techBegin;
        e.dcsVs = s.dcsVs[t][p];
        e.kind = static_cast<uint8_t>(r.kind);
        e.flags = 0;
        e.cbUsed[0] = e.cbUsed[1] = 0;
        e.result = &r;
        e.gate = p < tv->gates.size() ? &tv->gates[p] : nullptr;
        bool useVs = true;
        if (p < tv->gates.size()) {
          const PassGate& g = tv->gates[p];
          if (g.ok) {
            const bool deferredP0 = r.kind == kKindGb && t == 0 && p == 0 && tv->name.compare(0, 6, "normal") == 0 &&
                                    tv->name.compare(0, 14, "normal_cockpit") != 0 && g.psTargets >= 5;
            e.flags = static_cast<uint8_t>(kFlagGate | (g.prevUnused ? kFlagPrevUnused : 0) |
                                           (g.psoVsOnly ? kFlagPsoVsOnly : 0) |
                                           (r.kind == kKindGb && BlendModeNone(s) ? kFlagBlendNone : 0) |
                                           (deferredP0 ? kFlagDeferredP0 : 0));
            e.cbUsed[0] = g.used[0];
            e.cbUsed[1] = g.used[1];
          }
          // Another stage reading posStructOffset would see the group base in
          // an instanced draw: no VS for that pass.
          useVs = g.ok && g.psoVsOnly;
        }
        e.vs.store(useVs ? r.vs[tv->passVs[p]].vs : nullptr, std::memory_order_release);
        e.shader.store(s.shader, std::memory_order_release);
        g_mapUsed.fetch_add(1);
        g_mapUsedKind[r.kind == kKindGb ? kKindGb : kKindShadow].fetch_add(1);
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Texture-read map for shadow_tex.h: (DX11Shader*, shadow technique handle) ->
// the finished KeyResult and its TechReads. Published under g_mutex when a key
// finishes (whatever (b) did), lock-free lookups on the render thread. The
// DX11Shader destructor hook of shadow_tex.h calls ForgetShader, so a new
// shader at a reused address is snapshotted and published again.
// ---------------------------------------------------------------------------

struct TexEntry {
  std::atomic<void*> shader{nullptr};  // nullptr = empty, kTexTomb = forgotten
  uint64_t tech = 0;
  void* effect = nullptr;
  void* techBegin = nullptr;
  const KeyResult* r = nullptr;
  int reads = -1;  // index into r->reads; -1 = the key failed before (a) was analysed
};
constexpr size_t kTexMapSize = 4096;  // power of two
inline void* TexTomb() { return reinterpret_cast<void*>(uintptr_t{1}); }
TexEntry* g_texMap = nullptr;
std::atomic<uint32_t> g_texMapUsed{0}, g_texForgotten{0};  // used: slots not empty (live and tombstones)
std::atomic<bool> g_texMapCapLogged{false};
std::atomic<bool> g_onTex{false};  // [Model] ShadowTextureSkip wants the shadow keys collected
std::atomic<bool> g_onRec{false};  // [Model] ShadowRecorder wants them (it draws with the compiled keys)
bool ShadowKeysWanted() { return g_on.load() || g_onTex.load() || g_onRec.load(); }
Snapshot* g_compiling[kMaxWorkers] = {};  // under g_mutex: snapshots a worker is compiling

inline size_t TexHash(const void* s, uint64_t tech) {
  uint64_t h = (reinterpret_cast<uintptr_t>(s) >> 4) * 0x9E3779B97F4A7C15ull ^ tech * 0xC2B2AE3D27D4EB4Full;
  return static_cast<size_t>(h ^ (h >> 31)) & (kTexMapSize - 1);
}

const TexEntry* FindTex(void* shader, uint64_t tech) {
  if (!g_texMap || !shader) return nullptr;
  uint8_t* s = static_cast<uint8_t*>(shader);
  void* effect = *reinterpret_cast<void**>(s + 0x50);
  void* techBegin = *reinterpret_cast<void**>(s + 0xb0);
  size_t i = TexHash(shader, tech);
  for (size_t probe = 0; probe < kTexMapSize; ++probe, i = (i + 1) & (kTexMapSize - 1)) {
    void* k = g_texMap[i].shader.load(std::memory_order_acquire);
    if (!k) return nullptr;
    const TexEntry& e = g_texMap[i];
    // The re-load: the slot was not forgotten and reused while its fields were read.
    if (k == shader && e.tech == tech && e.effect == effect && e.techBegin == techBegin &&
        e.shader.load(std::memory_order_acquire) == k)
      return &e;
  }
  return nullptr;
}

// Caller holds g_mutex; r is done (immutable from here on but for its VS objects).
void PublishTexLocked(const Snapshot& s, const KeyResult& r) {
  if (!g_texMap || s.dead || s.kind != kKindShadow) return;
  for (int t = 0; t < 2; ++t) {
    int idx = -1;
    for (size_t i = 0; i < r.reads.size(); ++i)
      if (r.reads[i].name == s.techName[t]) idx = static_cast<int>(i);
    size_t i = TexHash(s.shader, s.tech[t]);
    // The first tombstone on the chain is reused (lock-free readers probing
    // past it see another key, or the tombstone, never a half-written match:
    // FindTex re-loads the key after reading the fields); else the empty slot.
    TexEntry* slot = nullptr;
    for (size_t probe = 0; probe < kTexMapSize; ++probe, i = (i + 1) & (kTexMapSize - 1)) {
      TexEntry& e = g_texMap[i];
      void* k = e.shader.load(std::memory_order_relaxed);
      if (k == s.shader && e.tech == s.tech[t] && e.effect == s.effect && e.techBegin == s.techBegin) {
        slot = nullptr;  // already published
        break;
      }
      if (k == TexTomb()) {
        if (!slot) slot = &e;
        continue;
      }
      if (k) continue;
      if (!slot) {
        if (g_texMapUsed.load() >= kTexMapSize * 3 / 4) {
          if (!g_texMapCapLogged.exchange(true))
            Log("shadow inst: texture-read map full (%u entries); shaders published later keep every texture set",
                g_texMapUsed.load());
          break;
        }
        slot = &e;
        g_texMapUsed.fetch_add(1);
      }
      break;
    }
    if (slot) {
      TexEntry& e = *slot;
      e.tech = s.tech[t];
      e.effect = s.effect;
      e.techBegin = s.techBegin;
      e.r = &r;
      e.reads = idx;
      e.shader.store(s.shader, std::memory_order_release);
    }
  }
}

// Render thread (shadow_tex.h, first sight of a shader). The resources bound
// by any stage of any pass of technique tech in our (a) compile of the
// shader's key, and (vars, optional) every variable name of that effect.
// shadowtex::kReadsPending: not compiled yet (or shadow_inst not running);
// kReadsFailed: compiled, but not usable (why says why); kReadsReady.
int ShadowReadTextures(void* shader, uint64_t tech, std::vector<std::string>* bound, std::vector<std::string>* vars,
                       std::string* why, std::string* key) {
  g_inObserver.fetch_add(1);  // seq_cst: Shutdown sets g_stop, then waits for 0
  int st = shadowtex::kReadsPending;
  if (!g_stop.load() && g_state.load() == 1) {
    if (const TexEntry* e = FindTex(shader, tech)) {
      const KeyResult& r = *e->r;
      if (key) *key = r.key;
      if (e->reads < 0) {
        st = shadowtex::kReadsFailed;
        if (why) *why = "shadow inst: " + (r.why.empty() ? std::string("technique not analysed") : r.why);
      } else if (!r.reads[e->reads].ok) {
        st = shadowtex::kReadsFailed;
        if (why) *why = "shadow inst: " + r.reads[e->reads].name + ": " + r.reads[e->reads].why;
      } else {
        st = shadowtex::kReadsReady;
        if (bound) *bound = r.reads[e->reads].bound;
        if (vars) *vars = r.fxVars;
      }
    }
  }
  g_inObserver.fetch_sub(1);
  return st;
}

// G-buffer counterpart (R14 lead 3 counter): the resources bound by any stage
// of pass `pass` of technique handle `tech` in our (a) compile of the
// shader's G-buffer key (PassGate::reads), and (vars, optional) every
// variable name of that effect. kReadsPending: no published map entry (key
// not compiled yet, failed, or never collected); kReadsFailed: the pass's
// read set is not usable (why says why); kReadsReady.
int GbPassReadTextures(void* shader, uint64_t tech, uint32_t pass, std::vector<std::string>* bound,
                       std::vector<std::string>* vars, std::string* why, std::string* key) {
  g_inObserver.fetch_add(1);  // seq_cst: Shutdown sets g_stop, then waits for 0
  int st = shadowtex::kReadsPending;
  if (!g_stop.load() && g_state.load() == 1) {
    const MapEntry* e = FindEntry(shader, tech, pass);
    if (e && e->kind == kKindGb && e->result) {
      if (key) *key = e->result->key;
      if (!e->gate) {
        st = shadowtex::kReadsFailed;
        if (why) *why = "gbuffer inst: pass not analysed";
      } else if (!e->gate->readsOk) {
        st = shadowtex::kReadsFailed;
        if (why) *why = "gbuffer inst: " + e->gate->readsWhy;
      } else {
        st = shadowtex::kReadsReady;
        if (bound) *bound = e->gate->reads;
        if (vars) *vars = e->result->fxVars;
      }
    }
  }
  g_inObserver.fetch_sub(1);
  return st;
}

// Linear-probing tombstones at the end of a cluster (the next slot empty)
// become empty again, walking back over the cluster's trailing tombstones:
// every key of the cluster lies before them, so no lookup needs to probe
// past them (lock-free lookups give the same answer either way). Returns the
// slots freed. Caller holds g_mutex (no insert meanwhile).
template <class E>
uint32_t TrimTombs(E* map, size_t size, void* tomb) {
  uint32_t freed = 0;
  for (size_t i = 0; i < size; ++i) {
    if (map[i].shader.load(std::memory_order_relaxed) != tomb ||
        map[(i + 1) & (size - 1)].shader.load(std::memory_order_relaxed) != nullptr)
      continue;
    for (size_t k = i; map[k].shader.load(std::memory_order_relaxed) == tomb; k = (k - 1) & (size - 1)) {
      map[k].shader.store(nullptr, std::memory_order_release);
      ++freed;
    }
  }
  return freed;
}

// The DX11Shader is being destroyed (shadow_tex.h's destructor hook): forget
// its texture-read and instancing entries and its seen mark, and keep queued
// or in-flight snapshots of it from publishing. Forgotten slots are reused by
// later publishes (tombstones on a probe chain) or emptied (TrimTombs), so
// destroyed shaders (mission reloads, slot changes) do not fill the maps:
// before, both maps stopped publishing for good at 3/4 full.
void ForgetShader(void* shader) {
  if (g_state.load() != 1 || !shader) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_texMap) {
    bool any = false;
    for (size_t i = 0; i < kTexMapSize; ++i)
      if (g_texMap[i].shader.load(std::memory_order_relaxed) == shader) {
        g_texMap[i].shader.store(TexTomb(), std::memory_order_release);
        g_texForgotten.fetch_add(1);
        any = true;
      }
    if (any) g_texMapUsed.fetch_sub(TrimTombs(g_texMap, kTexMapSize, TexTomb()));
  }
  // Its instancing entries (their VS objects stay with the KeyResult).
  if (g_map) {
    bool any = false;
    for (size_t i = 0; i < kMapSize; ++i)
      if (g_map[i].shader.load(std::memory_order_relaxed) == shader) {
        g_map[i].shader.store(MapTomb(), std::memory_order_release);
        g_mapUsedKind[g_map[i].kind == kKindGb ? kKindGb : kKindShadow].fetch_sub(1);
        g_mapForgotten.fetch_add(1);
        any = true;
      }
    if (any) {
      g_mapOccupied.fetch_sub(TrimTombs(g_map, kMapSize, MapTomb()));
      g_mapUsed.fetch_add(1);  // shadow_batch.h plans keyed on the map are rebuilt
    }
  }
  for (size_t i = 0; i < kSeenSize; ++i) {
    if (g_seen[i].load(std::memory_order_relaxed) == shader) g_seen[i].store(TexTomb());
    // The G-buffer set too: a new shader at this address is collected again.
    if (g_seenSetGb[i].load(std::memory_order_relaxed) == shader) g_seenSetGb[i].store(TexTomb());
    {  // (shader, technique) keys: shader + handle
      const uintptr_t v = reinterpret_cast<uintptr_t>(g_seenSetGbCk[i].load(std::memory_order_relaxed));
      const uintptr_t b = reinterpret_cast<uintptr_t>(shader);
      if (v > b && v - b <= kCkTechMax) g_seenSetGbCk[i].store(TexTomb());
    }
  }
  g_seenFull[0].store(false, std::memory_order_relaxed);
  g_seenFull[1].store(false, std::memory_order_relaxed);
  g_seenFull[2].store(false, std::memory_order_relaxed);
  auto kill = [&](Snapshot* s) {
    if (s && s->shader == shader) s->dead = true;
  };
  DrainInboxLocked();  // R90 H2
  for (Snapshot* s : g_queue) kill(s);
  for (Snapshot* s : g_compiling) kill(s);
  for (auto& pc : g_pendingCreate) kill(pc.first);
  for (auto& kv : g_results)
    for (Snapshot* w : kv.second->waiters) kill(w);
}

void CompileGbKey(const Snapshot& s, KeyResult& r);

// Compiles a and b for one snapshot's key and fills r (worker thread).
void CompileKey(const Snapshot& s, KeyResult& r) {
  if (s.kind == kKindGb) {
    CompileGbKey(s, r);
    return;
  }
  SourceKey k;
  k.path = s.path;
  k.key = s.key;
  r.key = s.key;
  r.path = s.path;
  for (uint32_t i = 0; i < s.defineCount; ++i)
    k.defines.push_back({s.defines[i].name, s.defines[i].value, s.defines[i].keyValue != 0});
  r.defines = k.defines.size();
  if (BuildKey(k.path, k.defines) != k.key) {
    r.why = "defines at +0x98 do not reproduce the key at +0x78";
    return;
  }
  for (int t = 0; t < 2; ++t)
    if (strcmp(s.techName[t], "lockon_shadows") != 0 && strcmp(s.techName[t], "lockon_shadows_transparent") != 0) {
      r.why = std::string("technique ") + s.techName[t] + " is not a shadow technique";
      return;
    }
  std::vector<uint8_t> fxA, fxB;
  std::string err;
  if (!CompileEffect(g_compiler, g_root, k, false, kVarRef, fxA, err, &r.msA)) {
    r.why = "(a) " + err;
    return;
  }
  FxEffect ea, eb;
  if (!ParseFx5(fxA.data(), fxA.size(), ea, err)) {
    r.why = "effect parse: " + err;
    return;
  }
  // The texture skip's read sets come from (a) alone.
  const char* techs[2] = {s.techName[0], s.techName[1]};
  AnalyseShadowReads(ea, techs, s.passes, r.reads, r.fxVars);
  if (g_stop.load()) return;
  if (!CompileEffect(g_compiler, g_root, k, true, kVarShadow, fxB, err, &r.msB)) {
    r.why = "(b) " + err;
    return;
  }
  if (!ParseFx5(fxB.data(), fxB.size(), eb, err)) {
    r.why = "effect parse: " + err;
    return;
  }
  for (int t = 0; t < 2; ++t) {
    bool dup = false;
    for (const TechVs& x : r.techs) dup |= x.name == s.techName[t];
    if (dup) continue;
    std::vector<FxBlob> va, vb;
    if (!TechniqueVs(ea, s.techName[t], va, err) || !TechniqueVs(eb, s.techName[t], vb, err)) {
      r.why = err;
      return;
    }
    if (va.size() != vb.size() || va.size() != s.passes[t]) {
      r.why = std::string(s.techName[t]) + ": pass count differs from DCS's live effect";
      return;
    }
    TechVs tv;
    tv.name = s.techName[t];
    for (size_t p = 0; p < vb.size(); ++p) {
      VariantDiff d;
      std::string detail;
      if (const char* why = CompareVariants(g_compiler, va[p], vb[p], d, detail)) {
        r.why = std::string(s.techName[t]) + " pass " + std::to_string(p) + ": " + why +
                (detail.empty() ? "" : " (" + detail + ")");
        return;
      }
      int idx = -1;
      for (size_t i = 0; i < r.vs.size(); ++i)
        if (r.vs[i].bytecode.size() == vb[p].n && memcmp(r.vs[i].bytecode.data(), vb[p].p, vb[p].n) == 0)
          idx = static_cast<int>(i);
      if (idx < 0) {
        PassVs pv;
        pv.bytecode.assign(vb[p].p, vb[p].p + vb[p].n);
        pv.diff = d;
        r.vs.push_back(std::move(pv));
        idx = static_cast<int>(r.vs.size() - 1);
      }
      tv.passVs.push_back(idx);
    }
    r.techs.push_back(std::move(tv));
  }
  r.ok = true;
}
