// Constants, the reasons a caster stays stock, the static facts of a key, the key and mesh tables
// Part of shadow_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Constants, scope, reasons
// ---------------------------------------------------------------------------
constexpr uint32_t kCbOff = 0x90, kCbLen = 0x130, kPsoCb = 0xfc;  // def_uniforms in the material [V NGModel 0x13219]
constexpr UINT kB7 = 7;              // per-view buffer (binder, R17 1 step 5)
constexpr uint32_t kPrimTriList = 4;  // draw prim 4: TRIANGLELIST, 3 indices per primitive [V dx11backend 0x14a5e]
// renderer+0x2120 bits that skip a draw or a part of it [V 0x14925, 0x14b83, 0x14c27, 0x1ad38].
constexpr uint32_t kDbgBits = 0x1 | 0x4 | 0x10 | 0x40;
constexpr uint64_t kTexSize = ~0ull;  // Vec2i(-1, -1): the size slot 5 passes [V NGModel 0x177f4]
constexpr int kSlots = 4;             // cascades 0-3, one worker each
constexpr size_t kMaxCasters = 1 << 15;
constexpr uint32_t kMatTable = 1 << 14;  // power of two
constexpr uint32_t kMaxRecMats = 1 << 12;
constexpr uint32_t kMaxPages = 256;
constexpr uint32_t kMaxWants = 64;    // probe requests per job
constexpr uint32_t kWantTable = 512;  // power of two
constexpr uint32_t kMaxTexKeys = 4096;
constexpr uint32_t kTexTable = 8192;  // power of two
constexpr uint32_t kMaxSetRefs = 1 << 17;
constexpr uint32_t kGroupTable = 1 << 15;  // power of two
constexpr int kMaxPsTex = 4;
constexpr int kProbesPerPass = 48;
constexpr DWORD kWaitMs = 4;          // the render thread's wait for keys before a late snapshot (bounded by the budget)
constexpr DWORD kGoWaitMs = 100;  // a worker waits this long for its texture snapshot
constexpr size_t kKeyTable = 4096, kMeshTable = 32768;  // powers of two
constexpr UINT kVp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
constexpr UINT kSrvSlots = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
constexpr UINT kSampSlots = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
// DX11StateManager's sampler pool, bound at s5-s15 on every stage (samplers11.hlsl USE_SAMPLERSTATEPOOL)
// [V R19 2.3]. Per pass: read at the exec entry and compared with the job's, bound in each list's prologue.
constexpr UINT kPoolFirst = 5;
constexpr uint32_t kPoolMask = ((1u << kSampSlots) - 1) & ~((1u << kPoolFirst) - 1);
// The PS pool slots s5-s15 of two sampler arrays are the same objects.
inline bool PoolSame(const void* const* a, const void* const* b) {
  for (UINT q = kPoolFirst; q < kSampSlots; ++q)
    if (a[q] != b[q]) return false;
  return true;
}
// The sampler slots a key binds itself (below the pool): its FX dependencies,
// or every slot when those were not read.
inline uint32_t KeyOwnSamplers(uint32_t deps) { return deps & ~kPoolMask; }
constexpr UINT kCbSlots = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;

// Texture classes a recorder refused (the texture's vtable and its inner
// object's), counted: what the "texture class" residuals are. Names from the
// classes' MSVC RTTI (vtable[-1] -> complete object locator -> type descriptor).
constexpr int kCensus = 16;
struct ClassCensus {
  std::atomic<uintptr_t> vt[kCensus] = {};
  std::atomic<uintptr_t> inner[kCensus] = {};
  std::atomic<uint64_t> n[kCensus] = {};
  std::atomic<uint64_t> other{0};
};
inline void CensusAdd(ClassCensus& c, const void* vt, const void* inner) {
  const uintptr_t v = reinterpret_cast<uintptr_t>(vt), in = reinterpret_cast<uintptr_t>(inner);
  for (int i = 0; i < kCensus; ++i) {
    uintptr_t cur = c.vt[i].load(std::memory_order_acquire);
    if (!cur) {
      if (c.vt[i].compare_exchange_strong(cur, v, std::memory_order_acq_rel)) {
        c.inner[i].store(in, std::memory_order_release);
        c.n[i].fetch_add(1, std::memory_order_relaxed);
        return;
      }
    }
    if (cur == v && c.inner[i].load(std::memory_order_acquire) == in) {
      c.n[i].fetch_add(1, std::memory_order_relaxed);
      return;
    }
  }
  c.other.fetch_add(1, std::memory_order_relaxed);
}
// "module+0xRVA (RTTI name)" for a vtable. Plain part SEH-guarded.
bool RttiNameRaw(const void* vt, char* out, size_t cap) {
  const uint8_t* col = static_cast<const uint8_t* const*>(vt)[-1];
  if (!col || *reinterpret_cast<const uint32_t*>(col) != 1) return false;  // x64 locator signature
  const uint32_t self = *reinterpret_cast<const uint32_t*>(col + 0x14);
  const uint8_t* base = col - self;
  const uint32_t td = *reinterpret_cast<const uint32_t*>(col + 0xc);
  const char* name = reinterpret_cast<const char*>(base + td + 0x10);
  size_t i = 0;
  for (; i + 1 < cap && name[i] && i < 120; ++i) out[i] = name[i];
  out[i] = 0;
  return i > 0;
}
bool RttiNameGuarded(const void* vt, char* out, size_t cap) {
  __try {
    return RttiNameRaw(vt, out, cap);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    out[0] = 0;
    return false;
  }
}
inline std::string ClassName(uintptr_t vt) {
  if (!vt) return "none";
  char buf[200], name[128] = "";
  HMODULE mod = nullptr;
  wchar_t path[MAX_PATH] = L"?";
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(vt), &mod) && mod)
    GetModuleFileNameW(mod, path, MAX_PATH);
  const wchar_t* file = wcsrchr(path, L'\\');
  file = file ? file + 1 : path;
  RttiNameGuarded(reinterpret_cast<const void*>(vt), name, sizeof(name));
  snprintf(buf, sizeof(buf), "%ls+0x%llx%s%s%s", file,
           static_cast<unsigned long long>(mod ? vt - reinterpret_cast<uintptr_t>(mod) : vt), name[0] ? " (" : "",
           name, name[0] ? ")" : "");
  return buf;
}
inline std::string CensusText(const ClassCensus& c) {
  std::string s;
  for (int i = 0; i < kCensus; ++i) {
    const uintptr_t v = c.vt[i].load(std::memory_order_acquire);
    if (!v) break;
    char n[32];
    snprintf(n, sizeof(n), "%llu x ", static_cast<unsigned long long>(c.n[i].load(std::memory_order_relaxed)));
    s += s.empty() ? "" : "; ";
    s += n;
    s += ClassName(v) + " / inner " + ClassName(c.inner[i].load(std::memory_order_acquire));
  }
  if (c.other.load()) s += "; more classes " + std::to_string(c.other.load());
  return s.empty() ? "none" : s;
}
ClassCensus g_census;  // this recorder's refused texture classes (cumulative)
std::atomic<uint64_t> g_classNoSets{0}, g_classRange{0};  // the other "texture class" cases: no set array, record out of range

// Recorder worker load (both recorders): the compute regions (stage A chunks,
// list recording) counted with their wall time, their thread's cycles
// (QueryThreadCycleTime: a share below 100 % of wall x TSC means the thread
// was preempted or stalled) and how many regions of both recorders ran at once.
struct WorkLoad {
  std::atomic<uint64_t> regions{0}, wallNs{0}, cycles{0}, concSum{0}, concPeak{0};
};
std::atomic<int> g_activeRegions{0};  // both recorders
WorkLoad g_load;                      // this recorder's regions
// Payload hygiene (P_EFFICIENCY.md P11; recorder pool only): the load is read by one line only, the yaw profile's
// "drawn stock" lines (view_profile.h RunYawProfile, StockText's "worker regions ..." part). The regions are measured
// (two QueryThreadCycleTime syscalls, two QPC reads, four locked adds each) only while such a profile runs
// (g_loadMeasure > 0, LoadMeasureScope); a region already running when it starts is not counted (its snapshot is
// taken after a 2 s settle anyway).
std::atomic<int> g_loadMeasure{0};
class LoadMeasureScope {
 public:
  LoadMeasureScope() { g_loadMeasure.fetch_add(1, std::memory_order_relaxed); }
  ~LoadMeasureScope() { g_loadMeasure.fetch_sub(1, std::memory_order_relaxed); }
  LoadMeasureScope(const LoadMeasureScope&) = delete;
  LoadMeasureScope& operator=(const LoadMeasureScope&) = delete;
};
class LoadScope {
 public:
  explicit LoadScope(WorkLoad& l) : l_(l), on_(g_loadMeasure.load(std::memory_order_relaxed) > 0) {
    if (!on_) return;
    const uint64_t a = static_cast<uint64_t>(g_activeRegions.fetch_add(1, std::memory_order_relaxed) + 1);
    l_.concSum.fetch_add(a, std::memory_order_relaxed);
    uint64_t cur = l_.concPeak.load(std::memory_order_relaxed);
    while (a > cur && !l_.concPeak.compare_exchange_weak(cur, a, std::memory_order_relaxed)) {
    }
    QueryThreadCycleTime(GetCurrentThread(), &c0_);
    q0_ = defrec::Qpc();
  }
  ~LoadScope() {
    if (!on_) return;
    ULONG64 c1 = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c1);
    l_.wallNs.fetch_add(static_cast<uint64_t>((defrec::Qpc() - q0_) * defrec::QpcToUs() * 1000.0),
                        std::memory_order_relaxed);
    l_.cycles.fetch_add(c1 - c0_, std::memory_order_relaxed);
    l_.regions.fetch_add(1, std::memory_order_relaxed);
    g_activeRegions.fetch_sub(1, std::memory_order_relaxed);
  }
  LoadScope(const LoadScope&) = delete;
  LoadScope& operator=(const LoadScope&) = delete;

 private:
  WorkLoad& l_;
  const bool on_;  // measured (decided at entry, so a region never counts half)
  int64_t q0_ = 0;
  ULONG64 c0_ = 0;
};
struct LoadSnap {
  uint64_t regions = 0, wallNs = 0, cycles = 0, concSum = 0, concPeak = 0;
};
inline LoadSnap TakeLoad(const WorkLoad& l) {
  LoadSnap s;
  s.regions = l.regions.load(std::memory_order_relaxed);
  s.wallNs = l.wallNs.load(std::memory_order_relaxed);
  s.cycles = l.cycles.load(std::memory_order_relaxed);
  s.concSum = l.concSum.load(std::memory_order_relaxed);
  s.concPeak = l.concPeak.load(std::memory_order_relaxed);
  return s;
}
// "regions n/frame, x ms/frame, run share y %, concurrent at entry mean m (peak p since start)". tscHz: the
// TSC rate (0: share not shown).
inline std::string LoadText(const LoadSnap& a, const LoadSnap& b, double frames, double tscHz) {
  const double f = frames > 0 ? frames : 1.0;
  const uint64_t n = b.regions - a.regions;
  const double wallS = (b.wallNs - a.wallNs) * 1e-9;
  char share[32] = "n/a";
  if (tscHz > 0 && wallS > 0) snprintf(share, sizeof(share), "%.0f %%", 100.0 * (b.cycles - a.cycles) / (wallS * tscHz));
  char buf[200];
  snprintf(buf, sizeof(buf), "worker regions %.1f/frame, %.2f ms/frame, run share %s, concurrent at entry mean %.1f "
           "(peak %llu since start)",
           n / f, wallS * 1e3 / f, share, n ? static_cast<double>(b.concSum - a.concSum) / n : 0.0,
           static_cast<unsigned long long>(b.concPeak));
  return buf;
}

// [Model] ShadowRecorderScope: bits 0-3 = cascades, bit 8 = untextured
// ModelMaterialMT casters, bit 9 = textured ones.
enum : uint32_t { kScopeCascades = 0xf, kScopeUntextured = 1u << 8, kScopeTextured = 1u << 9 };
constexpr uint32_t kDefaultScope = kScopeUntextured | 1u;

inline bool InScope(uint32_t scope, int cascade) {
  return cascade >= 0 && cascade < kSlots && (scope & (1u << cascade)) != 0;
}

// Per caster: recorded, or why DCS draws it (residual).
enum CasterReason : int {
  kRecorded = 0,
  kRNotSmr,
  kRNotModel,
  kRMatTable,
  kRTextured,
  kRScope,
  kRNoShader,
  kRNoCompile,
  kRKeyPending,
  kRKeyRejected,
  kRMeshPending,
  kRMeshRejected,
  kRMeshChanged,
  kRPage,
  kRTooMany,
  kRTexMask,
  kRTexClass,
  kRTexNull,
  kRTexMissing,
  kRTexView,
  kRGroup,
  kRKeyCooling,
  kCasterReasons
};
const char* const kCasterReasonName[kCasterReasons] = {
    "recorded",
    "not a ShadowMapRenderable (terrain, other renderables)",
    "not a ModelMaterialMT caster (deck, glass, none)",
    "material table full",
    "textured (scope bit 9 off)",
    "untextured (scope bit 8 off)",
    "no DX11Shader",
    "key not compiled by shadow inst yet",
    "key not probed yet",
    "key not recordable",
    "mesh not probed yet",
    "mesh not recordable",
    "mesh differs from its probe",
    "no sbPositions view for the page",
    "too many recorded materials, pages or textures",
    "no texture-skip mask (skip off or key not compiled)",
    "a texture of an unreplicated class (or no entries)",
    "a read texture set has no texture",
    "the caster's read textures do not match its key's PS textures",
    "a texture's view not predictable or a swap due at the snapshot",
    "its batching group has a residual caster",
    "its key's state varied between draws: relearnt after a cooldown"};

// Per pass of a recorded cascade: executed, or why DCS drew all of it.
enum PassReason : int {
  kPExecuted = 0,
  kPNoJob,
  kPLate,
  kPFailed,
  kPNothing,
  kPIdentity,
  kPOversize,
  kPPage,
  kPGuard,
  kPTarget,
  kPFlags,
  kPB7,
  kPTexture,
  kPPool,
  kPNoCaster,
  kPassReasons
};
const char* const kPassReasonName[kPassReasons] = {
    "executed",
    "no job (cascade or target not learned yet, or no render entry)",
    "job still running at the pass",
    "job failed or faulted",
    "nothing recordable",
    "caster vector changed since render entry",
    "more casters than a job holds",
    "a page's sbPositions view changed",
    "a recorded material's shader-read CB dwords changed",
    "depth target, viewport or scissor differ",
    "renderer flags differ (rasterizer index or debug bits)",
    "per-view b7 missing or of another size",
    "a recorded texture's view changed or a swap is due",
    "the PS sampler pool s5-s15 differs from the learned one",
    "the exec entry did not run"};

// ---------------------------------------------------------------------------
// Static key facts: reflection of shadow_inst's (b) VS of pass 0
// ---------------------------------------------------------------------------
struct KeyStatic {
  const char* why = nullptr;  // nullptr = the VS reads only what the recorder binds
  UINT cbSlot = ~0u, sbSlot = ~0u, cbBytes = 0, psoOff = 0;
  uint64_t used[2] = {};  // def_uniforms dwords the VS reads, posStructOffset excluded
  char b7Name[32] = {};   // the per-view buffer's name (the pass's read-name check)
};

inline void MarkDwords(uint64_t m[2], uint32_t off, uint32_t size) {
  for (uint32_t d = off / 4; d < (off + size + 3) / 4 && d < 128; ++d) m[d >> 6] |= 1ull << (d & 63);
}

// The bindings and def_uniforms usage of one VS blob. cbName/psoOff: the
// material buffer's name and posStructOffset's offset in it (shadow_inst's
// VariantDiff). The (b) blob also binds qvInstOffsets at t127 and names the
// offset qvPsoBase; both are what CompareVariants allows and are ignored.
inline const char* AnalyseVs(decltype(&D3DReflect) reflect, const void* code, size_t n, const char* cbName,
                             UINT psoOff, KeyStatic& out) {
  out = KeyStatic();
  out.psoOff = psoOff;
  ID3D11ShaderReflection* r = nullptr;
  if (!reflect || !code || !cbName ||
      FAILED(reflect(code, n, __uuidof(ID3D11ShaderReflection), reinterpret_cast<void**>(&r))) || !r)
    return out.why = "D3DReflect failed";
  D3D11_SHADER_DESC d = {};
  r->GetDesc(&d);
  const char* why = nullptr;
  for (UINT i = 0; i < d.BoundResources && !why; ++i) {
    D3D11_SHADER_INPUT_BIND_DESC b = {};
    r->GetResourceBindingDesc(i, &b);
    const bool one = b.BindCount == 1;
    if (b.Type == D3D_SIT_CBUFFER && strcmp(b.Name, cbName) == 0 && one) {
      out.cbSlot = b.BindPoint;
    } else if (b.Type == D3D_SIT_CBUFFER && b.BindPoint == kB7 && one) {
      strncpy_s(out.b7Name, b.Name, _TRUNCATE);  // the per-view buffer: our late copy of DCS's b7
    } else if (b.Type == D3D_SIT_STRUCTURED && strcmp(b.Name, "sbPositions") == 0 && one) {
      out.sbSlot = b.BindPoint;
    } else if (b.Type == D3D_SIT_STRUCTURED && strcmp(b.Name, "qvInstOffsets") == 0 && b.BindPoint == 127) {
      // (b) only
    } else {
      why = b.Type == D3D_SIT_CBUFFER ? "the VS reads another constant buffer"
                                      : "the VS reads a texture, sampler or another buffer";
    }
  }
  if (!why && out.cbSlot == ~0u) why = "the VS reads no def_uniforms";
  if (!why && out.sbSlot == ~0u) why = "the VS reads no sbPositions";
  if (!why && out.cbSlot == kB7) why = "def_uniforms is bound at b7";
  if (!why && psoOff != kPsoCb) why = "posStructOffset is not at def_uniforms +0xfc";
  if (!why) {
    ID3D11ShaderReflectionConstantBuffer* cb = r->GetConstantBufferByName(cbName);
    D3D11_SHADER_BUFFER_DESC bd = {};
    if (!cb || FAILED(cb->GetDesc(&bd))) {
      why = "def_uniforms has no reflection";
    } else {
      out.cbBytes = bd.Size;
      if (bd.Size != kCbLen) why = "def_uniforms is not 0x130 bytes";
      for (UINT v = 0; v < bd.Variables && !why; ++v) {
        D3D11_SHADER_VARIABLE_DESC vd = {};
        if (SUCCEEDED(cb->GetVariableByIndex(v)->GetDesc(&vd)) && (vd.uFlags & D3D_SVF_USED))
          MarkDwords(out.used, vd.StartOffset, vd.Size);
      }
    }
  }
  out.used[(kPsoCb / 4) >> 6] &= ~(1ull << ((kPsoCb / 4) & 63));
  r->Release();
  return out.why = why;
}

// Every def_uniforms dword but posStructOffset: the guard of keys with a PS
// (its reads are not reflected: DCS's live effect keeps no bytecode, and
// shadow_inst keeps only the VS of (b)).
inline void AllCbDwords(uint64_t m[2]) {
  m[0] = m[1] = 0;
  MarkDwords(m, 0, kCbLen);
  m[(kPsoCb / 4) >> 6] &= ~(1ull << ((kPsoCb / 4) & 63));
}

// ---------------------------------------------------------------------------
// Key and mesh tables (inserts on the render thread, lock-free lookups on
// the workers; entries are published with a release store of their key and
// never changed in place but for their state and lastUse). Long sessions:
// a compaction (render thread, CompactInto) copies the entries still worth
// keeping into fresh tables, which the jobs armed from then on use; the old
// tables (and every reference their entries hold) are freed once no armed or
// running job snapshot points at them (MaintainTables). A mesh at a reused
// address with another identity supersedes its entry (kStale, relearnt by a
// probe: PublishProbedMesh).
// ---------------------------------------------------------------------------
struct KeyEntry {
  std::atomic<void*> shader{nullptr};
  uint64_t tech = 0;
  uint32_t flags = 0;          // renderer+0xd4 (ApplyPassBlock's rasterizer index [V 0x67f90])
  void* effect = nullptr;      // fingerprint of the DX11Shader ([+0x50], [+0xb0]) at the probe
  void* techBegin = nullptr;
  std::atomic<int> state{0};   // 1 = recordable, -1 = not (why); 1 can later drop to -1
  const char* why = nullptr;
  KeyStatic st;
  uint64_t guard[2] = {};      // CB dwords compared at the pass
  // From DCS's draw (references held while recordable).
  ID3D11VertexShader* vs = nullptr;
  ID3D11DepthStencilState* dss = nullptr;
  UINT stencilRef = 0;
  ID3D11BlendState* bs = nullptr;
  float blendFactor[4] = {};
  UINT sampleMask = 0;
  ID3D11RasterizerState* rs = nullptr;
  // Alpha-tested keys: the PS, its samplers (every bound slot), the PS slots
  // holding the material's CB, and per read texture handle its PS slot.
  ID3D11PixelShader* ps = nullptr;
  ID3D11SamplerState* psSamp[kSampSlots] = {};
  UINT psSampCount = 0;  // highest bound slot + 1
  uint32_t psCbMask = 0;
  int psTexCount = 0;
  int64_t psTexH[kMaxPsTex] = {};
  UINT psTexSlot[kMaxPsTex] = {};
  uint32_t psSampDeps = 0xffff;  // PS sampler slots FX Apply sets (all 16 when the dependencies were not read)
  uint32_t retiredAt = 0;        // render entry + 1 when retired (state kRetired)
  mutable std::atomic<uint32_t> lastUse{0};  // render entry of the last job lookup (compaction age)
};

// A key whose bound state differed between two probes (after the slots the
// shaders do not read were left out): kept for the references, skipped by
// lookups, relearnt by a new probe after kKeyCooldown render entries.
constexpr int kRetired = -2;
constexpr uint32_t kKeyCooldown = 900;

struct MeshEntry {
  std::atomic<void*> mesh{nullptr};
  void* shader = nullptr;
  uint64_t tech = 0;
  void* effect = nullptr;  // the input layout depends on the shader's VS: same fingerprint as KeyEntry
  void* techBegin = nullptr;
  std::atomic<int> state{0};
  const char* why = nullptr;
  uint64_t fp = 0;                  // MeshLive::fp at the probe
  ID3D11InputLayout* il = nullptr;  // reference held
  ID3D11Buffer* vb = nullptr;       // not held: equal to the live mesh's at every use
  UINT stride = 0;
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT ibFormat = DXGI_FORMAT_UNKNOWN;
  UINT indexCount = 0;
  uint32_t staleAt = 0;  // render entry + 1 when superseded (state kStale)
  mutable std::atomic<uint32_t> lastUse{0};  // render entry of the last job lookup (compaction age)
};

// A mesh entry superseded by a newer probe of the same (mesh, shader,
// technique): the object at that address no longer has the probed identity
// (MeshLive::fp: its buffer objects, buffers, index size, stride, elements,
// count), typically DCS freed it and allocated another mesh there (mission
// loads). Kept with its references (a job in flight may hold it), skipped by
// lookups, dropped by the next compaction after kMeshCooldown. While one is
// younger than that, the mesh is not relearnt again (a mesh whose fields
// change every frame stays residual, as before, at no probe cost).
constexpr int kStale = -3;
constexpr uint32_t kMeshCooldown = kKeyCooldown;
// Compaction: entries no job looked up for kEvictAge render entries are not
// copied (relearnt by a probe if they come back). Due when a table reaches
// half its size and has grown by 1/16 since the last compaction, or when an
// insert was refused (table full) and kCompactRetry entries have passed.
constexpr uint32_t kEvictAge = 3600;
constexpr uint32_t kCompactRetry = 600;

inline void Touch(std::atomic<uint32_t>& use, uint32_t gen) {
  if (use.load(std::memory_order_relaxed) != gen) use.store(gen, std::memory_order_relaxed);
}
// `last` within `age` render entries of `now` (a later `last`, as the
// G-buffer jobs' useGen = entry + 1, counts as young).
inline bool Young(uint32_t now, uint32_t last, uint32_t age) {
  return static_cast<int32_t>(now - last) <= static_cast<int32_t>(age);
}

struct Tables {
  KeyEntry* keys = nullptr;      // kKeyTable
  MeshEntry* meshes = nullptr;   // kMeshTable
  uint32_t keysUsed = 0, meshesUsed = 0;  // inserting thread
};

inline size_t Mix(uint64_t h) {
  h ^= h >> 31;
  h *= 0xBF58476D1CE4E5B9ull;
  h ^= h >> 29;
  return static_cast<size_t>(h);
}
inline size_t KeyHash(const void* s, uint64_t tech, uint32_t flags) {
  return Mix(reinterpret_cast<uintptr_t>(s) * 0x9E3779B97F4A7C15ull ^ tech * 0xC2B2AE3D27D4EB4Full ^ flags);
}
inline size_t MeshHash(const void* m, const void* s, uint64_t tech) {
  return Mix(reinterpret_cast<uintptr_t>(m) * 0x9E3779B97F4A7C15ull ^ reinterpret_cast<uintptr_t>(s) * 0xC2B2AE3D27D4EB4Full ^
             tech * 0x165667B19E3779F9ull);
}

const KeyEntry* FindKey(const Tables& t, void* shader, uint64_t tech, uint32_t flags, void* effect, void* techBegin) {
  if (!t.keys || !shader) return nullptr;
  size_t i = KeyHash(shader, tech, flags) & (kKeyTable - 1);
  for (size_t p = 0; p < kKeyTable; ++p, i = (i + 1) & (kKeyTable - 1)) {
    const KeyEntry& e = t.keys[i];
    void* k = e.shader.load(std::memory_order_acquire);
    if (!k) return nullptr;
    if (k == shader && e.tech == tech && e.flags == flags && e.effect == effect && e.techBegin == techBegin &&
        e.state.load(std::memory_order_acquire) != kRetired)
      return &e;
  }
  return nullptr;
}

// A retired entry of the key exists (anyTime) or was retired less than
// kKeyCooldown render entries before `now`.
bool KeyCooling(const Tables& t, void* shader, uint64_t tech, uint32_t flags, void* effect, void* techBegin,
                uint32_t now, bool anyTime) {
  if (!t.keys || !shader) return false;
  size_t i = KeyHash(shader, tech, flags) & (kKeyTable - 1);
  for (size_t p = 0; p < kKeyTable; ++p, i = (i + 1) & (kKeyTable - 1)) {
    const KeyEntry& e = t.keys[i];
    void* k = e.shader.load(std::memory_order_acquire);
    if (!k) return false;
    if (k == shader && e.tech == tech && e.flags == flags && e.effect == effect && e.techBegin == techBegin &&
        e.state.load(std::memory_order_acquire) == kRetired && (anyTime || now + 1 - e.retiredAt < kKeyCooldown))
      return true;
  }
  return false;
}

// A free slot on the key's probe chain (fill it, then PublishKey), or nullptr
// when the table is 3/4 full. Inserting thread only.
KeyEntry* NewKey(Tables& t, void* shader, uint64_t tech, uint32_t flags) {
  if (!t.keys || t.keysUsed >= kKeyTable * 3 / 4) return nullptr;
  size_t i = KeyHash(shader, tech, flags) & (kKeyTable - 1);
  for (size_t p = 0; p < kKeyTable; ++p, i = (i + 1) & (kKeyTable - 1))
    if (!t.keys[i].shader.load(std::memory_order_relaxed)) return &t.keys[i];
  return nullptr;
}
void PublishKey(Tables& t, KeyEntry& e, void* shader) {
  ++t.keysUsed;
  e.shader.store(shader, std::memory_order_release);
}

const MeshEntry* FindMesh(const Tables& t, void* mesh, void* shader, uint64_t tech, void* effect, void* techBegin) {
  if (!t.meshes || !mesh) return nullptr;
  size_t i = MeshHash(mesh, shader, tech) & (kMeshTable - 1);
  for (size_t p = 0; p < kMeshTable; ++p, i = (i + 1) & (kMeshTable - 1)) {
    const MeshEntry& e = t.meshes[i];
    void* k = e.mesh.load(std::memory_order_acquire);
    if (!k) return nullptr;
    if (k == mesh && e.shader == shader && e.tech == tech && e.effect == effect && e.techBegin == techBegin &&
        e.state.load(std::memory_order_acquire) != kStale)
      return &e;
  }
  return nullptr;
}
// An entry of the mesh was superseded less than kMeshCooldown render entries
// before `now` (no further relearn yet).
bool MeshCooling(const Tables& t, const void* mesh, const void* shader, uint64_t tech, const void* effect,
                 const void* techBegin, uint32_t now) {
  if (!t.meshes || !mesh) return false;
  size_t i = MeshHash(mesh, shader, tech) & (kMeshTable - 1);
  for (size_t p = 0; p < kMeshTable; ++p, i = (i + 1) & (kMeshTable - 1)) {
    const MeshEntry& e = t.meshes[i];
    void* k = e.mesh.load(std::memory_order_acquire);
    if (!k) return false;
    if (k == mesh && e.shader == shader && e.tech == tech && e.effect == effect && e.techBegin == techBegin &&
        e.state.load(std::memory_order_acquire) == kStale && now + 1 - e.staleAt < kMeshCooldown)
      return true;
  }
  return false;
}
MeshEntry* NewMesh(Tables& t, void* mesh, void* shader, uint64_t tech) {
  if (!t.meshes || t.meshesUsed >= kMeshTable * 3 / 4) return nullptr;
  size_t i = MeshHash(mesh, shader, tech) & (kMeshTable - 1);
  for (size_t p = 0; p < kMeshTable; ++p, i = (i + 1) & (kMeshTable - 1))
    if (!t.meshes[i].mesh.load(std::memory_order_relaxed)) return &t.meshes[i];
  return nullptr;
}
void PublishMesh(Tables& t, MeshEntry& e, void* mesh) {
  ++t.meshesUsed;
  e.mesh.store(mesh, std::memory_order_release);
}

template <class T>
void SafeRel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

bool AllocTables(Tables& t) {
  if (!t.keys) t.keys = new (std::nothrow) KeyEntry[kKeyTable];
  if (!t.meshes) t.meshes = new (std::nothrow) MeshEntry[kMeshTable];
  return t.keys && t.meshes;
}

// Releases every held reference and frees the tables (no reader may run).
void FreeTables(Tables& t) {
  if (t.keys)
    for (size_t i = 0; i < kKeyTable; ++i) {
      KeyEntry& e = t.keys[i];
      SafeRel(e.vs), SafeRel(e.dss), SafeRel(e.bs), SafeRel(e.rs), SafeRel(e.ps);
      for (auto*& s : e.psSamp) SafeRel(s);
    }
  if (t.meshes)
    for (size_t i = 0; i < kMeshTable; ++i) SafeRel(t.meshes[i].il);
  delete[] t.keys;
  delete[] t.meshes;
  t = Tables();
}

// ---------------------------------------------------------------------------
// Mesh fields
// ---------------------------------------------------------------------------
// What DCS's shadow draw reads of a mesh [V NGModel submit 0x13244..0x132e8,
// dx11backend vt[38] 0x1dbc0, setVertexBuffers 0x1ad10, draw 0x14bc4..]:
//   [mesh+0]     index buffer object: ID3D11Buffer at +0x28, index size +0x3c
//                (4: R32_UINT, else R16_UINT); none: DCS uses Draw;
//   [mesh+0x18]  vertex buffer object: ID3D11Buffer +0x130, stride +0x150,
//                element format words +0x2c[k] and +0xac[k];
//   +0x208       element count; element i: shader-table index (dword at
//                +0x58 + 8i) and buffer element k (dword at +0x130 + 8i):
//                the descriptor vt[38] packs, from which 0x43c30 picks the
//                input layout (one vertex buffer: slot 0, offset 0);
//   +0x20c       primitive type, +0x210 primitive count.
// fp hashes every one of them, so an equal fp with equal buffer pointers
// means the probed input layout, buffers and index count still apply.
struct MeshLive {
  void* ibObj = nullptr;
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT ibFormat = DXGI_FORMAT_UNKNOWN;
  void* vbObj = nullptr;
  ID3D11Buffer* vb = nullptr;
  UINT stride = 0;
  uint32_t elems = 0, prim = 0, count = 0;
  uint64_t fp = 0;
};

inline uint64_t Fnv8(uint64_t h, uint64_t v) {
  for (int i = 0; i < 8; ++i) {
    h ^= (v >> (8 * i)) & 0xff;
    h *= 0x100000001b3ull;
  }
  return h;
}

// nullptr, or why DCS's draw of this mesh is not recordable. Plain (callers
// hold SEH).
inline const char* ReadMesh(const uint8_t* mesh, MeshLive& m) {
  m = MeshLive();
  if (!mesh) return "no mesh";
  m.ibObj = *reinterpret_cast<void* const*>(mesh);
  m.vbObj = *reinterpret_cast<void* const*>(mesh + 0x18);
  m.elems = *reinterpret_cast<const uint32_t*>(mesh + 0x208);
  m.prim = *reinterpret_cast<const uint32_t*>(mesh + 0x20c);
  m.count = *reinterpret_cast<const uint32_t*>(mesh + 0x210);
  if (!m.ibObj) return "not indexed";
  if (!m.vbObj) return "no vertex buffer object";
  const auto* ib = static_cast<const uint8_t*>(m.ibObj);
  const auto* vb = static_cast<const uint8_t*>(m.vbObj);
  m.ib = *reinterpret_cast<ID3D11Buffer* const*>(ib + 0x28);
  const uint32_t isz = *reinterpret_cast<const uint32_t*>(ib + 0x3c);
  m.ibFormat = isz == 4 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
  m.vb = *reinterpret_cast<ID3D11Buffer* const*>(vb + 0x130);
  m.stride = *reinterpret_cast<const UINT*>(vb + 0x150);
  if (!m.ib || !m.vb) return "no index or vertex buffer";
  if (m.prim != kPrimTriList) return "not a triangle list";
  if (m.count == 0 || m.count > 0x15555555u) return "primitive count out of range";
  // The two element arrays (stride 8) end where +0x208 begins: 27 elements.
  if (m.elems == 0 || m.elems > 27) return "vertex element count out of range";
  uint64_t h = 0xcbf29ce484222325ull;
  h = Fnv8(h, reinterpret_cast<uintptr_t>(m.ibObj));
  h = Fnv8(h, reinterpret_cast<uintptr_t>(m.ib));
  h = Fnv8(h, isz);
  h = Fnv8(h, reinterpret_cast<uintptr_t>(m.vbObj));
  h = Fnv8(h, reinterpret_cast<uintptr_t>(m.vb));
  h = Fnv8(h, m.stride | static_cast<uint64_t>(m.elems) << 32);
  h = Fnv8(h, m.prim | static_cast<uint64_t>(m.count) << 32);
  for (uint32_t i = 0; i < m.elems; ++i) {
    const uint32_t a = *reinterpret_cast<const uint32_t*>(mesh + 0x58 + 8 * i);
    const int32_t k = *reinterpret_cast<const int32_t*>(mesh + 0x130 + 8 * i);
    if (k < 0 || k >= 32) return "vertex element index out of range";
    h = Fnv8(h, a | static_cast<uint64_t>(static_cast<uint32_t>(k)) << 32);
    h = Fnv8(h, *reinterpret_cast<const uint32_t*>(vb + 0x2c + 4 * k) |
                    static_cast<uint64_t>(*reinterpret_cast<const uint32_t*>(vb + 0xac + 4 * k)) << 32);
  }
  m.fp = h;
  return nullptr;
}

const char* ReadMeshGuarded(const uint8_t* mesh, MeshLive& m) {
  __try {
    return ReadMesh(mesh, m);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return "mesh not readable";
  }
}

// The live mesh (read: `why` from ReadMesh) still is the object the entry
// was probed from. Recordable entries: everything the recorded draw binds
// (fp, buffers, stride, index format). Rejected entries: the same identity
// (fp; 0 for both when ReadMesh refused it the same early way), so a new,
// recordable mesh at the address of a refused one is probed again.
inline bool MeshSame(const MeshLive& l, const char* why, const MeshEntry& e) {
  if (e.state.load(std::memory_order_acquire) <= 0) return l.fp == e.fp;
  return !why && l.fp == e.fp && l.vb == e.vb && l.ib == e.ib && l.stride == e.stride && l.ibFormat == e.ibFormat;
}
bool LiveMeshSameGuarded(const uint8_t* mesh, const MeshEntry& e) {
  MeshLive l;
  const char* why = ReadMeshGuarded(mesh, l);
  return MeshSame(l, why, e);
}

// What publishing a probed mesh did.
enum : int { kPmKnown = 0, kPmCooling, kPmFull, kPmNew, kPmRelearnt };

// Publishes the mesh a probe drew (inserting thread; both recorders): `live`
// and `liveWhy` are the probe's ReadMesh of it before the draw, `why` the
// probe's verdict (CheckMesh), `il` the input layout the draw bound. An entry
// of the same (mesh, shader, technique, fingerprint) with the same identity
// means nothing new (kPmKnown); one with another identity (a new mesh at a
// reused address) is superseded by the new entry (kPmRelearnt), unless an
// entry of it was superseded less than kMeshCooldown ago (kPmCooling: nothing
// learnt). Lookups between the old entry's kStale store and the new entry's
// publication find neither (pending: residual, as for an unknown mesh).
int PublishProbedMesh(Tables& t, void* mesh, void* shader, uint64_t tech, void* effect, void* techBegin,
                      const MeshLive& live, const char* liveWhy, const char* why, ID3D11InputLayout* il,
                      uint32_t now) {
  MeshEntry* old = const_cast<MeshEntry*>(FindMesh(t, mesh, shader, tech, effect, techBegin));
  if (old && MeshSame(live, liveWhy, *old)) return kPmKnown;
  if (old && MeshCooling(t, mesh, shader, tech, effect, techBegin, now)) return kPmCooling;
  MeshEntry* m = NewMesh(t, mesh, shader, tech);
  if (!m) return kPmFull;
  m->shader = shader;
  m->tech = tech;
  m->effect = effect;
  m->techBegin = techBegin;
  m->why = why;
  m->fp = live.fp;  // rejected entries too: their identity (MeshSame)
  if (!why) {
    if ((m->il = il)) m->il->AddRef();
    m->vb = live.vb;
    m->stride = live.stride;
    m->ib = live.ib;
    m->ibFormat = live.ibFormat;
    m->indexCount = 3 * live.count;
  }
  m->lastUse.store(now, std::memory_order_relaxed);
  m->state.store(why ? -1 : 1, std::memory_order_relaxed);
  if (old) {
    old->staleAt = now + 1;
    old->state.store(kStale, std::memory_order_release);
  }
  PublishMesh(t, *m, mesh);
  return old ? kPmRelearnt : kPmNew;
}
