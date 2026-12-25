// Pure helpers; the reads table and the key tables with their compaction
// Part of gb_rec.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Pure helpers (offline tested)
// ---------------------------------------------------------------------------
// The pool slots s5-s15 of two sampler arrays are the same objects.
inline bool PoolSame(const void* const* a, const void* const* b) {
  for (UINT q = kPoolFirst; q < kSampSlots; ++q)
    if (a[q] != b[q]) return false;
  return true;
}
// The sampler slots a key binds itself (below the pool): its FX dependencies,
// or every slot when those were not read.
inline uint32_t KeyOwnSamplers(uint32_t deps) { return deps & ~kPoolMask; }

inline void MarkDwords(uint64_t m[2], uint32_t off, uint32_t size) {
  for (uint32_t d = off / 4; d < (off + size + 3) / 4 && d < kCbLen / 4; ++d) m[d >> 6] |= 1ull << (d & 63);
}
// The per-draw writes of 0x16140/0x15e20 (pass 1 opaque) besides the animated ones.
inline void BaseOverrides(uint64_t m[2]) {
  MarkDwords(m, kPsoCb, 4);
  MarkDwords(m, kMatrixCb, kMatrixLen);
  MarkDwords(m, kRatioCb, kRatioLen);
}
inline void AllDwords(uint64_t m[2]) {
  m[0] = ~0ull;
  m[1] = (1ull << (kCbLen / 4 - 64)) - 1;
}

// Runs of recordable items (flag != 0) in vector order; a run is items of
// the same flag value (stage 2's ownship items carry 2, the others 1: the two
// never share a segment). Runs shorter than island are cleared; at most
// maxSeg runs are kept (the longest, the earlier on equal length). Returns
// the runs kept as [first, end) pairs in vector order; out must hold maxSeg
// pairs. Cleared items get the reason (island or segment limit) in why[]
// (1 = island, 2 = limit).
inline int PlanSegments(const uint8_t* flag, size_t n, uint32_t island, int maxSeg, uint32_t (*out)[2],
                        uint8_t* why) {
  struct Run {
    uint32_t a, b;
  };
  std::vector<Run> runs;
  size_t i = 0;
  while (i < n) {
    if (!flag[i]) {
      ++i;
      continue;
    }
    size_t e = i;
    while (e < n && flag[e] == flag[i]) ++e;
    if (e - i >= island) {
      runs.push_back({static_cast<uint32_t>(i), static_cast<uint32_t>(e)});
    } else {
      for (size_t k = i; k < e; ++k) why[k] = 1;
    }
    i = e;
  }
  if (static_cast<int>(runs.size()) > maxSeg) {
    std::vector<size_t> idx(runs.size());
    for (size_t k = 0; k < idx.size(); ++k) idx[k] = k;
    std::stable_sort(idx.begin(), idx.end(),
                     [&](size_t x, size_t y) { return runs[x].b - runs[x].a > runs[y].b - runs[y].a; });
    std::vector<uint8_t> keep(runs.size(), 0);
    for (int k = 0; k < maxSeg; ++k) keep[idx[k]] = 1;
    std::vector<Run> kept;
    for (size_t k = 0; k < runs.size(); ++k) {
      if (keep[k]) {
        kept.push_back(runs[k]);
      } else {
        for (uint32_t q = runs[k].a; q < runs[k].b; ++q) why[q] = 2;
      }
    }
    runs.swap(kept);
  }
  for (size_t k = 0; k < runs.size(); ++k) {
    out[k][0] = runs[k].a;
    out[k][1] = runs[k].b;
  }
  return static_cast<int>(runs.size());
}

// The texture table lives in shadow_rec.h (both recorders).
using shrec::kTexViews;
using shrec::kTeEmpty;
using shrec::kTeLive;
using shrec::kTeTomb;
using shrec::kTmFixed;
using shrec::kTmAreas;
using shrec::TexWhy;
using shrec::kTwOk;
using shrec::kTwClass;
using shrec::kTw678;
using shrec::kTwMipSet;
using shrec::kTwSwap;
using shrec::kTwFault;
using shrec::kTwCount;
using shrec::kTexWhyName;
using shrec::TexEntry;
using shrec::TexTable;
using shrec::TexHash;
using shrec::TexFind;
using shrec::TexReleaseViews;
using shrec::TexInsert;
using shrec::TexBuildRaw;
using shrec::TexBuildGuarded;
using shrec::TexCheckRaw;
using shrec::TexPfAhead;  // small render-thread round, kSrTexPrefetch
using shrec::TexPfStart;
using shrec::TexPick;
using shrec::TexSwapDueNow;
using shrec::TexSwapDueGuarded;
using shrec::TexWipe;
using shrec::TexEvict;
using shrec::AllocTex;
using shrec::FreeTex;
using shrec::ReplayVt18;

// ---------------------------------------------------------------------------
// Reads table: the texture records a (shader, technique) pass 0 reads
// ---------------------------------------------------------------------------
struct ReadsEntry {
  std::atomic<void*> shader{nullptr};
  uint64_t tech = 0;
  void* effect = nullptr;
  void* techBegin = nullptr;
  int state = 0;  // 1: mask valid; -1: the pass binds something unmapped or was not analysed
  const char* why = nullptr;
  uint64_t mask[kRecWords] = {};
  uint32_t count = 0;
  mutable std::atomic<uint32_t> lastUse{0};  // render entry of the last job lookup (compaction age)
};

// ---------------------------------------------------------------------------
// Keys: (DX11Shader, technique, renderer flags)
// ---------------------------------------------------------------------------
struct VsStatic {
  const char* why = nullptr;  // nullptr = the VS reads only what the recorder binds
  UINT cbSlot = ~0u, sbSlot = ~0u;
  uint32_t ctxMask = 0;  // bit s: the VS reads a context buffer at b<s> (6..8)
};

// The VS bindings of shadow_inst's (b) G-buffer blob (CompareVariants: equal
// to (a)'s but for qvInstOffsets).
inline const char* AnalyseGbVs(decltype(&D3DReflect) reflect, const void* code, size_t n, const char* cbName,
                               VsStatic& out) {
  out = VsStatic();
  ID3D11ShaderReflection* r = nullptr;
  if (!reflect || !code || !cbName ||
      FAILED(reflect(code, n, __uuidof(ID3D11ShaderReflection), reinterpret_cast<void**>(&r))) || !r)
    return out.why = "D3DReflect failed";
  D3D11_SHADER_DESC d = {};
  r->GetDesc(&d);
  const char* why = nullptr;
  static const char* const kCtxNames[3] = {"cPerFrame", "cPerView", "cAmbientMap"};
  for (UINT i = 0; i < d.BoundResources && !why; ++i) {
    D3D11_SHADER_INPUT_BIND_DESC b = {};
    r->GetResourceBindingDesc(i, &b);
    const bool one = b.BindCount == 1;
    if (b.Type == D3D_SIT_CBUFFER && strcmp(b.Name, cbName) == 0 && one) {
      out.cbSlot = b.BindPoint;
    } else if (b.Type == D3D_SIT_CBUFFER) {
      int k = 0;
      while (k < 3 && strcmp(b.Name, kCtxNames[k]) != 0) ++k;
      if (k == 3 || b.BindPoint != kCtx0 + k || !one) why = "the VS reads another constant buffer";
      else out.ctxMask |= 1u << b.BindPoint;
    } else if (b.Type == D3D_SIT_STRUCTURED && strcmp(b.Name, "sbPositions") == 0 && one) {
      out.sbSlot = b.BindPoint;
    } else if (b.Type == D3D_SIT_STRUCTURED && strcmp(b.Name, "qvInstOffsets") == 0 && b.BindPoint == 127) {
      // (b) only
    } else if (b.Type == D3D_SIT_SAMPLER) {
      // samplers: every slot is copied from DCS's draw
    } else {
      why = "the VS reads a texture or another buffer";
    }
  }
  if (!why && out.cbSlot == ~0u) why = "the VS reads no def_uniforms";
  if (!why && out.sbSlot == ~0u) why = "the VS reads no sbPositions";
  if (!why && out.cbSlot >= kCtx0 && out.cbSlot < kCtx0 + 3) why = "def_uniforms is bound at a context slot";
  r->Release();
  return out.why = why;
}

struct GbKey {
  std::atomic<void*> shader{nullptr};
  uint64_t tech = 0;
  uint32_t flags = 0;
  void* effect = nullptr;
  void* techBegin = nullptr;
  uint32_t scope = 0;         // the execution's collection index (keys are learnt per G-buffer view)
  std::atomic<int> state{0};  // 1 recordable, -1 not, kRetired (state changed; relearnt after the cooldown)
  const char* why = nullptr;
  uint32_t retiredAt = 0;     // render entry + 1
  VsStatic st;
  // From DCS's draw (references held while recordable).
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11DepthStencilState* dss = nullptr;
  UINT stencilRef = 0;
  ID3D11BlendState* bs = nullptr;
  float blendFactor[4] = {};
  UINT sampleMask = 0;
  ID3D11RasterizerState* rs = nullptr;
  ID3D11SamplerState* vsSamp[kSampSlots] = {};
  ID3D11SamplerState* psSamp[kSampSlots] = {};
  uint32_t vsSampDeps = 0xffff, psSampDeps = 0xffff;  // sampler slots FX Apply sets (all when not read)
  uint32_t psCbMask = 0;     // PS slots holding the material's CB (of the slots FX Apply sets)
  uint32_t psCtxMask = 0;    // PS slots 6..8 holding a context buffer (informative: lists bind the front's)
  uint64_t psSbMask[2] = {}; // PS slots holding the page view
  int psTexCount = 0;        // = the reads entry's record count
  int32_t psTexH[kMaxPsTex] = {};
  UINT psTexSlot[kMaxPsTex] = {};
  mutable std::atomic<uint32_t> lastUse{0};  // render entry of the last job lookup (compaction age)
};

struct Tables {
  GbKey* keys = nullptr;          // kKeyTable
  ReadsEntry* reads = nullptr;    // kReadsTable
  shrec::Tables mesh;             // meshes only (shadow_rec.h's entries and checks)
  uint32_t keysUsed = 0, readsUsed = 0;
};

inline size_t KeyHash(const void* s, uint64_t tech, uint32_t flags) {
  return Mix(reinterpret_cast<uintptr_t>(s) * 0x9E3779B97F4A7C15ull ^ tech * 0xC2B2AE3D27D4EB4Full ^ flags);
}
inline uint32_t ScopedFlags(uint32_t flags, uint32_t scope) { return flags ^ (scope * 0x9E3779B1u); }

constexpr int kRetired = shrec::kRetired;
constexpr uint32_t kKeyCooldown = shrec::kKeyCooldown;

const GbKey* FindKey(const Tables& t, void* shader, uint64_t tech, uint32_t flags, void* effect, void* techBegin,
                     uint32_t scope = 0) {
  if (!t.keys || !shader) return nullptr;
  size_t i = KeyHash(shader, tech, ScopedFlags(flags, scope)) & (kKeyTable - 1);
  for (size_t p = 0; p < kKeyTable; ++p, i = (i + 1) & (kKeyTable - 1)) {
    const GbKey& e = t.keys[i];
    void* k = e.shader.load(std::memory_order_acquire);
    if (!k) return nullptr;
    if (k == shader && e.tech == tech && e.flags == flags && e.scope == scope && e.effect == effect &&
        e.techBegin == techBegin && e.state.load(std::memory_order_acquire) != kRetired)
      return &e;
  }
  return nullptr;
}

// A retired entry of the key exists (anyTime) or was retired less than
// kKeyCooldown render entries before `now`.
bool KeyCooling(const Tables& t, void* shader, uint64_t tech, uint32_t flags, void* effect, void* techBegin,
                uint32_t scope, uint32_t now, bool anyTime) {
  if (!t.keys || !shader) return false;
  size_t i = KeyHash(shader, tech, ScopedFlags(flags, scope)) & (kKeyTable - 1);
  for (size_t p = 0; p < kKeyTable; ++p, i = (i + 1) & (kKeyTable - 1)) {
    const GbKey& e = t.keys[i];
    void* k = e.shader.load(std::memory_order_acquire);
    if (!k) return false;
    if (k == shader && e.tech == tech && e.flags == flags && e.scope == scope && e.effect == effect &&
        e.techBegin == techBegin && e.state.load(std::memory_order_acquire) == kRetired &&
        (anyTime || now + 1 - e.retiredAt < kKeyCooldown))
      return true;
  }
  return false;
}

GbKey* NewKey(Tables& t, void* shader, uint64_t tech, uint32_t flags, uint32_t scope = 0) {
  if (!t.keys || t.keysUsed >= kKeyTable * 3 / 4) return nullptr;
  size_t i = KeyHash(shader, tech, ScopedFlags(flags, scope)) & (kKeyTable - 1);
  for (size_t p = 0; p < kKeyTable; ++p, i = (i + 1) & (kKeyTable - 1))
    if (!t.keys[i].shader.load(std::memory_order_relaxed)) return &t.keys[i];
  return nullptr;
}

void PublishKey(Tables& t, GbKey& e, void* shader) {
  ++t.keysUsed;
  e.shader.store(shader, std::memory_order_release);
}

const ReadsEntry* FindReads(const Tables& t, void* shader, uint64_t tech, void* effect, void* techBegin) {
  if (!t.reads || !shader) return nullptr;
  size_t i = KeyHash(shader, tech, 0) & (kReadsTable - 1);
  for (size_t p = 0; p < kReadsTable; ++p, i = (i + 1) & (kReadsTable - 1)) {
    const ReadsEntry& e = t.reads[i];
    void* k = e.shader.load(std::memory_order_acquire);
    if (!k) return nullptr;
    if (k == shader && e.tech == tech && e.effect == effect && e.techBegin == techBegin) return &e;
  }
  return nullptr;
}

ReadsEntry* NewReads(Tables& t, void* shader, uint64_t tech) {
  if (!t.reads || t.readsUsed >= kReadsTable * 3 / 4) return nullptr;
  size_t i = KeyHash(shader, tech, 0) & (kReadsTable - 1);
  for (size_t p = 0; p < kReadsTable; ++p, i = (i + 1) & (kReadsTable - 1))
    if (!t.reads[i].shader.load(std::memory_order_relaxed)) return &t.reads[i];
  return nullptr;
}

void PublishReads(Tables& t, ReadsEntry& e, void* shader) {
  ++t.readsUsed;
  e.shader.store(shader, std::memory_order_release);
}

bool AllocTables(Tables& t) {
  if (!t.keys) t.keys = new (std::nothrow) GbKey[kKeyTable];
  if (!t.reads) t.reads = new (std::nothrow) ReadsEntry[kReadsTable];
  if (!t.mesh.meshes) t.mesh.meshes = new (std::nothrow) shrec::MeshEntry[shrec::kMeshTable];
  return t.keys && t.reads && t.mesh.meshes;
}

void FreeTables(Tables& t) {
  if (t.keys)
    for (size_t i = 0; i < kKeyTable; ++i) {
      GbKey& e = t.keys[i];
      SafeRel(e.vs), SafeRel(e.ps), SafeRel(e.dss), SafeRel(e.bs), SafeRel(e.rs);
      for (auto*& s : e.vsSamp) SafeRel(s);
      for (auto*& s : e.psSamp) SafeRel(s);
    }
  delete[] t.keys;
  delete[] t.reads;
  t.keys = nullptr;
  t.reads = nullptr;
  shrec::FreeTables(t.mesh);
  t.keysUsed = t.readsUsed = 0;
}

// Long sessions (render thread): the keys, read sets and meshes worth keeping
// of `from`, into `to` (allocated, empty), as shrec::CompactInto: looked up in
// the last `age` render entries; retired keys while they cool down; meshes
// superseded within shrec::kMeshCooldown.
void CompactInto(const Tables& from, Tables& to, uint32_t now, uint32_t age, shrec::CompactStats& cs) {
  if (from.keys)
    for (size_t i = 0; i < kKeyTable; ++i) {
      const GbKey& e = from.keys[i];
      void* key = e.shader.load(std::memory_order_acquire);
      if (!key) continue;
      ++cs.keysIn;
      if (e.state.load(std::memory_order_acquire) == kRetired) {
        if (now + 1 - e.retiredAt >= kKeyCooldown) {
          ++cs.retired;
          continue;
        }
      } else if (!shrec::Young(now, e.lastUse.load(std::memory_order_relaxed), age)) {
        ++cs.aged;
        continue;
      }
      GbKey* d = NewKey(to, key, e.tech, e.flags, e.scope);
      if (!d) {
        ++cs.aged;
        continue;
      }
      shrec::CopyEntry(*d, e);
      shrec::AddRefIf(d->vs), shrec::AddRefIf(d->ps), shrec::AddRefIf(d->dss), shrec::AddRefIf(d->bs);
      shrec::AddRefIf(d->rs);
      for (ID3D11SamplerState* q : d->vsSamp) shrec::AddRefIf(q);
      for (ID3D11SamplerState* q : d->psSamp) shrec::AddRefIf(q);
      PublishKey(to, *d, key);
      ++cs.keysOut;
    }
  if (from.reads)
    for (size_t i = 0; i < kReadsTable; ++i) {
      const ReadsEntry& e = from.reads[i];
      void* key = e.shader.load(std::memory_order_acquire);
      if (!key) continue;
      ++cs.readsIn;
      if (!shrec::Young(now, e.lastUse.load(std::memory_order_relaxed), age)) {
        ++cs.aged;
        continue;
      }
      ReadsEntry* d = NewReads(to, key, e.tech);
      if (!d) {
        ++cs.aged;
        continue;
      }
      shrec::CopyEntry(*d, e);  // no references
      PublishReads(to, *d, key);
      ++cs.readsOut;
    }
  shrec::CompactMeshes(from.mesh, to.mesh, now, age, cs);
}

// A job snapshot `a` still points at one of `old`'s arrays.
inline bool SharesArrays(const Tables& a, const Tables& old) {
  return (old.keys && a.keys == old.keys) || (old.reads && a.reads == old.reads) ||
         shrec::SharesArrays(a.mesh, old.mesh);
}
