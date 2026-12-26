// Offline tests for gb_rec.h (R18 S1-S3):
//  - scope ordinals, the island and segment-limit plan, CB override masks;
//  - the texture table: entries built from fake DX11Textures (fixed view, aux,
//    +0x190, mip set not ready, area thresholds), the pick equal to gb_batch's
//    getSRV model for every size, the exec check against every field that can
//    change, references held and released (eviction, wipe), versions;
//  - the VS reflection rules and the key checks (CheckKey);
//  - jobs from fake DCS memory (CPU only): per-item reasons (unclean shaders,
//    a material with an item of another pass, blend scope, missing reads,
//    keys, meshes and textures, islands, the segment limit, the verify
//    stride), the caster list, the CB window equal to the bytes DCS's own
//    writes upload (pso, animated property, matrix, ratios), the exec checks
//    (guard, textures, versions, pages), the after-pass restore equal to the
//    stock end state (materials, FX variables, triangle counter), the stock
//    fallback order of a segment;
//  - on a real device (hardware, else WARP), the S1 harness: 6 render targets
//    and a depth-stencil target with stencil refs; DCS's draws emulated on the
//    immediate context, keys and meshes learnt by probes read back after them;
//    jobs built and recorded by the worker pool into segment lists; the
//    lists executed with ExecuteCommandList(TRUE) between DCS's residual
//    draws (blended ones included) in vector order; every target compared bit
//    for bit with the stock run, the immediate state equal before and after
//    each Execute; a control (segments executed after the residual draws)
//    differs; the verify-stride plan (many segments) still exact.
// QV_GBREC_ONLY=1: only these tests.
#pragma once

namespace grtest {
using namespace gbrec;

using srtest::FakeView;

// ---------------------------------------------------------------------------
// Fakes of the DCS code the recorder reaches
// ---------------------------------------------------------------------------
// FX variable: [0] vtable (slot 31 SetResource), [8] -> storage of the view.
struct FakeVar {
  void** vt;
  void** store;
  void* value;
};
void* g_varVt[40];
std::vector<std::pair<void*, void*>> g_setRes;
long __fastcall FakeSetRes(void* var, void* v) {
  static_cast<FakeVar*>(var)->value = v;
  g_setRes.push_back({var, v});
  return 0;
}
// Animated property: vt[9](prop, span, dst) = args[[prop+0x18]] * 0.5 + 1 (a float).
void* g_propVt[12];
uint64_t __fastcall FakeProp(void* prop, void* span, void* dst) {
  const uint32_t* args = *static_cast<const uint32_t* const*>(span);
  const uint32_t idx = *reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(prop) + 0x18);
  const float v = static_cast<float>(args[idx]) * 0.5f + 1.0f;
  memcpy(dst, &v, 4);
  return 0;
}
// NGModel 0xeb60: per {dst, prop} pair, vt[9] with a fresh copy of the span.
void __fastcall FakeEvalAnim(void* mat, const void* span) {
  auto* m = static_cast<uint8_t*>(mat);
  const uint8_t* b = *reinterpret_cast<uint8_t**>(m + 8);
  const uint8_t* e = *reinterpret_cast<uint8_t**>(m + 0x10);
  for (const uint8_t* p = b; p < e; p += 16) {
    alignas(16) uint8_t copy[16];
    memcpy(copy, span, 16);
    void* prop = *reinterpret_cast<void* const*>(p + 8);
    (*reinterpret_cast<PropFn**>(prop))[9](prop, copy, *reinterpret_cast<void* const*>(p));
  }
}
std::map<std::pair<void*, uint64_t>, int> g_vt23;
uint64_t __fastcall FakeVt23(void* tex, uint64_t size) {
  ++g_vt23[{tex, size}];
  return 0;
}
alignas(16) uint8_t g_desc[0x40];
const uint8_t* __fastcall FakeGetDesc(void*) { return g_desc; }
bool g_compat = true;
bool __fastcall FakeCompat(int32_t, int32_t) { return g_compat; }
std::vector<void*> g_vt1Calls;
uint64_t __fastcall FakeVt1(void* self, void*) {
  g_vt1Calls.push_back(self);
  return 0;
}

// ---------------------------------------------------------------------------
// Fake DCS memory
// ---------------------------------------------------------------------------
constexpr int kShaders = 4;  // 0: opaque; 1, 2: drawn by DCS (unclean); 3: A2C
constexpr int kMats = 10;    // 0-3 shader 0; 4, 5 shader 1; 6, 7 shader 2; 8, 9 shader 3
constexpr int kMeshes = 4, kPages = 2, kTex = 6, kRecs = 4, kN = 300, kPerPage = 128;
constexpr int kHandles = 3;  // Diffuse (record 0, read), Normal (1, read), Specular (2, not read)
constexpr int kSbRec = 3;    // sbPositions' record
constexpr int kOtherEvery = 64, kOtherAt = 40, kDecalAt = 50;
constexpr int kUncleanItem = 70;   // shader 2: no Diffuse texture (inherits)
constexpr int kPass2Item = 66;     // material 5 drawn with model pass 2
constexpr int32_t kRecType = 7;
const float kRatio[3] = {1.0f, 0.5f, 0.25f};

int g_blendOf[kShaders] = {gbreccount::kBmNone, gbreccount::kBmNone, gbreccount::kBmNone, gbreccount::kBmAlphaTest};
uint8_t* g_shaderBase = nullptr;
int FakeBlend(uint8_t* sh) { return g_blendOf[(sh - g_shaderBase) / 0x200]; }
bool FakeCompiled(void*, uint64_t) { return true; }
bool FakeCbUsed(void*, uint64_t, uint64_t out[2]) {
  AllDwords(out);
  return true;
}

struct World {
  void* srVt[4] = {};
  void* otherVt[4] = {};
  void* decalVt[4] = {};
  void* modelVt[8] = {};
  void* shaderVt[40] = {};
  void* texVt[30] = {};
  void* innerVt[12] = {};
  uint8_t shader[kShaders][0x200] = {};
  uint8_t recs[kShaders][kRecs * 0x50] = {};
  FakeVar vars[kShaders][kRecs] = {};
  uint8_t tex[kTex][0x700] = {};
  uint8_t inner[kTex][0x20] = {};
  uint8_t texViews[kTex][0x40] = {};  // aux 0: the view at +0x10
  uint8_t mat[kMats][0x300] = {};
  uint8_t props[kMats][0x300] = {};
  uint8_t prop[kMats][0x40] = {};
  uint8_t animList[kMats][16] = {};
  uint8_t item[kN][0x100] = {};
  uint8_t rend[kN][0x80] = {};
  uint64_t entries[kN][3 * kHandles] = {};
  uint8_t* arrPtr[kN] = {};
  uint32_t args[kN][4] = {};
  uint8_t mesh[kMeshes][0x220] = {};
  uint8_t ibObj[kMeshes][0x40] = {};
  uint8_t vbObj[kMeshes][0x160] = {};
  uint32_t tris[kMeshes] = {};
  uint8_t globalsObj[0x200] = {};
  uint8_t* globalsPtr = nullptr;
  uint8_t pageArr[0x20 + kPages * 0x30] = {};
  uint8_t gpuBuf[kPages][0x40] = {};
  int kind[kN] = {};  // 0 model, 1 other renderable, 2 decal (another class, blended)
  std::vector<void*> vec;
  void* desc[3] = {};
  Env env;
  uint8_t matInit[kMats][0x300] = {};

  static int ShaderOfMat(int m) { return m < 4 ? 0 : m < 6 ? 1 : m < 8 ? 2 : 3; }
  int MatOf(int i) const { return static_cast<int>((*reinterpret_cast<uint8_t* const*>(item[i] + 0x10) - mat[0]) / 0x300); }
  static int MeshOf(int i) { return (i / 5) % kMeshes; }
  static int PageOf(int i) { return (i / 7) % kPages; }
  static int DiffuseOf(int i) { return (i / 3) % 3; }
  static int NormalOf(int i) { return 3 + (i % 2); }
  static int PlanMat(int i) {
    const int b = (i / 20) % 4;
    return b < 2 ? i % 4 : b == 2 ? 8 + (i % 2) : 4 + (i % 4);
  }
  void SetPageSrv(int p, void* srv) { *reinterpret_cast<void**>(gpuBuf[p] + 0x30) = srv; }
  void SetView(int t, void* v) { *reinterpret_cast<void**>(texViews[t] + 0x10) = v; }
  void SetMeshBuffers(int k, void* ib, void* vb) {
    *reinterpret_cast<void**>(ibObj[k] + 0x28) = ib;
    *reinterpret_cast<void**>(vbObj[k] + 0x130) = vb;
  }

  void Init() {
    uint32_t rng = 0x13579bd;
    auto rnd = [&]() {
      rng = rng * 1664525u + 1013904223u;
      return rng;
    };
    g_shaderBase = shader[0];
    for (auto*& p : g_varVt) p = nullptr;
    g_varVt[31] = reinterpret_cast<void*>(&FakeSetRes);
    for (auto*& p : g_propVt) p = nullptr;
    g_propVt[9] = reinterpret_cast<void*>(&FakeProp);
    srVt[1] = reinterpret_cast<void*>(&FakeVt1);
    for (int s = 0; s < kShaders; ++s) {
      *reinterpret_cast<void**>(shader[s]) = shaderVt;
      *reinterpret_cast<uintptr_t*>(shader[s] + 0x50) = 0xeff0 + s;
      *reinterpret_cast<uintptr_t*>(shader[s] + 0xb0) = 0x7ec0 + s;
      *reinterpret_cast<uint8_t**>(shader[s] + 0xc8) = recs[s];
      *reinterpret_cast<uint8_t**>(shader[s] + 0xd0) = recs[s] + sizeof(recs[s]);
      for (int h = 0; h < kRecs; ++h) {
        *reinterpret_cast<int32_t*>(recs[s] + h * 0x50 + 0xc) = kRecType;
        FakeVar& v = vars[s][h];
        v.vt = g_varVt;
        v.store = &v.value;
        v.value = nullptr;
        *reinterpret_cast<FakeVar**>(recs[s] + h * 0x50 + 0x40) = &v;
      }
    }
    texVt[23] = reinterpret_cast<void*>(&FakeVt23);
    for (int t = 0; t < kTex; ++t) {
      *reinterpret_cast<void**>(tex[t]) = texVt;
      *reinterpret_cast<uint8_t**>(tex[t] + 0x10) = inner[t];
      *reinterpret_cast<void**>(inner[t]) = innerVt;
      *reinterpret_cast<uint8_t**>(tex[t] + 0x90) = texViews[t];
    }
    *reinterpret_cast<int32_t*>(g_desc + 0x20) = 28;
    for (int m = 0; m < kMats; ++m) {
      uint8_t* mt = mat[m];
      *reinterpret_cast<void**>(mt) = modelVt;
      *reinterpret_cast<uint8_t**>(mt + 0x28) = props[m];
      *reinterpret_cast<uint8_t**>(mt + 0x30) = shader[ShaderOfMat(m)];
      *reinterpret_cast<int64_t*>(mt + 0x68) = kSbRec;
      *reinterpret_cast<uint64_t*>(mt + 0x1d8) = 1;
      for (uint32_t b = 0; b < kCbLen; b += 4) *reinterpret_cast<uint32_t*>(mt + kCbOff + b) = rnd() & 0x3f7fffff;
      *reinterpret_cast<uint32_t*>(mt + 0x2d8 + ngb::TextureFieldShift()) = kHandles;
      for (int k = 0; k < kHandles; ++k) ngb::Tex(mt)[k] = k;
      *reinterpret_cast<uint32_t*>(props[m] + 0x26c) = 0;
      // One animated property: CB +0xc0 (mat+0x150) = args[1] * 0.5 + 1.
      *reinterpret_cast<void**>(prop[m]) = g_propVt;
      *reinterpret_cast<uint32_t*>(prop[m] + 0x18) = 1;
      *reinterpret_cast<uint8_t**>(animList[m]) = mt + 0x150;
      *reinterpret_cast<uint8_t**>(animList[m] + 8) = prop[m];
      *reinterpret_cast<uint8_t**>(mt + 8) = animList[m];
      *reinterpret_cast<uint8_t**>(mt + 0x10) = animList[m] + 16;
    }
    for (int k = 0; k < kMeshes; ++k) {
      uint8_t* me = mesh[k];
      *reinterpret_cast<uint8_t**>(me) = ibObj[k];
      *reinterpret_cast<uint8_t**>(me + 0x18) = vbObj[k];
      *reinterpret_cast<uint32_t*>(ibObj[k] + 0x3c) = (k & 1) ? 4 : 2;
      *reinterpret_cast<uint32_t*>(vbObj[k] + 0x150) = 12;
      *reinterpret_cast<uint32_t*>(vbObj[k] + 0x2c) = 6;
      *reinterpret_cast<uint32_t*>(me + 0x58) = 1;
      *reinterpret_cast<uint32_t*>(me + 0x130) = 0;
      *reinterpret_cast<uint32_t*>(me + 0x208) = 1;
      *reinterpret_cast<uint32_t*>(me + 0x20c) = shrec::kPrimTriList;
      tris[k] = 2 + k;
      *reinterpret_cast<uint32_t*>(me + 0x210) = tris[k];
      SetMeshBuffers(k, reinterpret_cast<void*>(uintptr_t{0x1000} + k * 0x10),
                     reinterpret_cast<void*>(uintptr_t{0x2000} + k * 0x10));
    }
    globalsPtr = globalsObj;
    *reinterpret_cast<uint8_t**>(globalsObj + 0x80) = pageArr;
    for (int p = 0; p < kPages; ++p) {
      *reinterpret_cast<uint8_t**>(pageArr + 0x20 + p * 0x30) = gpuBuf[p];
      SetPageSrv(p, reinterpret_cast<void*>(uintptr_t{0x3000} + p * 0x10));
    }
    vec.clear();
    for (int i = 0; i < kN; ++i) {
      uint8_t* it = item[i];
      uint8_t* r = rend[i];
      kind[i] = i % kOtherEvery == kOtherAt ? 1 : i % kOtherEvery == kDecalAt ? 2 : 0;
      *reinterpret_cast<void**>(r) = kind[i] == 1 ? static_cast<void*>(otherVt)
                                     : kind[i] == 2 ? static_cast<void*>(decalVt)
                                                    : static_cast<void*>(srVt);
      *reinterpret_cast<uint8_t**>(r + 0x10) = it;
      *reinterpret_cast<uint32_t*>(r + 0x60) = i == kPass2Item ? 2 : 1;
      *reinterpret_cast<uint64_t*>(r + 0x6c) = (static_cast<uint64_t>(16 + i % 40) << 32) | (8 + i % 24);
      *reinterpret_cast<uint64_t*>(r + 0x78) = 10 + i;
      int m = PlanMat(i);
      if (i == kPass2Item) m = 5;
      if (i == kUncleanItem) m = 6;
      for (int a = 0; a < 4; ++a) args[i][a] = static_cast<uint32_t>(i * 3 + a);
      *reinterpret_cast<uint32_t**>(it) = args[i];
      *reinterpret_cast<uint64_t*>(it + 8) = 4;
      *reinterpret_cast<uint8_t**>(it + 0x10) = mat[m];
      for (uint32_t b = 0x60; b < 0xa0; b += 4) *reinterpret_cast<uint32_t*>(it + b) = rnd() & 0x3f7fffff;
      *reinterpret_cast<uint8_t**>(it + 0xc0) = mesh[MeshOf(i)];
      *reinterpret_cast<uint32_t*>(it + 0xd0) = static_cast<uint32_t>(PageOf(i));
      *reinterpret_cast<uint32_t*>(it + 0xd4) = static_cast<uint32_t>((i * 7) % kPerPage);
      entries[i][0] = 0;
      entries[i][1] = i == kUncleanItem ? 0 : reinterpret_cast<uint64_t>(tex[DiffuseOf(i)]);
      entries[i][3] = 0;
      entries[i][4] = reinterpret_cast<uint64_t>(tex[NormalOf(i)]);
      entries[i][6] = 0;
      entries[i][7] = reinterpret_cast<uint64_t>(tex[5]);
      arrPtr[i] = reinterpret_cast<uint8_t*>(entries[i]);
      *reinterpret_cast<uint8_t***>(it + 0x18) = &arrPtr[i];
      vec.push_back(r);
    }
    desc[0] = vec.data();
    desc[1] = vec.data() + vec.size();
    desc[2] = desc[1];
    memcpy(matInit, mat, sizeof(mat));
    env = Env();
    env.srVt = srVt;
    env.modelVt = modelVt;
    env.shaderVt = shaderVt;
    env.globals = &globalsPtr;
    env.propVt[0] = g_propVt;
    env.propBytes[0] = 4;
    env.setResource = reinterpret_cast<void*>(&FakeSetRes);
    env.evalAnim = &FakeEvalAnim;
    env.compiled = &FakeCompiled;
    env.cbUsed = &FakeCbUsed;
    env.blend = &FakeBlend;
    env.tex.texVtbl = texVt;
    env.tex.inner[0] = env.tex.inner[1] = env.tex.inner[2] = innerVt;
    env.tex.getDesc = &FakeGetDesc;
    env.tex.compat = &FakeCompat;
  }

  // DCS's per-draw material writes of item i (0x16140 / 0x15e20, pass 1
  // opaque) and its FX variable sets (vt[27], slot 26); the uploaded bytes.
  void DcsWrites(int i, uint8_t out[kCbLen], const TexTable* tt) {
    uint8_t* it = item[i];
    uint8_t* mt = *reinterpret_cast<uint8_t**>(it + 0x10);
    uint8_t* sh = *reinterpret_cast<uint8_t**>(mt + 0x30);
    *reinterpret_cast<uint32_t*>(mt + 0x18c) = *reinterpret_cast<uint32_t*>(it + 0xd4);
    alignas(16) uint8_t span[16];
    memcpy(span, it, 16);
    FakeEvalAnim(mt, span);
    memcpy(mt + 0xb0, it + 0x60, 0x40);
    memcpy(mt + 0x110, kRatio, 12);
    memcpy(out, mt + kCbOff, kCbLen);
    // FX variables: sbPositions (page view), each handle's texture view.
    const int s = static_cast<int>((sh - shader[0]) / 0x200);
    vars[s][kSbRec].value = *reinterpret_cast<void**>(gpuBuf[PageOf(i)] + 0x30);
    for (int k = 0; k < kHandles; ++k) {
      auto* tx = reinterpret_cast<uint8_t*>(entries[i][3 * k + 1]);
      if (!tx) continue;  // slot 26 returns: the variable keeps an earlier draw's view
      ID3D11ShaderResourceView* v = *reinterpret_cast<ID3D11ShaderResourceView**>(texViews[(tx - tex[0]) / 0x700] + 0x10);
      if (tt) {
        const TexEntry* e = TexFind(*tt, tx, 0, kRecType);
        if (e) TexPick(*e, *reinterpret_cast<uint64_t*>(rend[i] + 0x6c), &v);
      }
      vars[s][k].value = v;
    }
  }
};

// Keys, reads and meshes as the probes and the reads resolution publish them.
GbKey* PubKey(Tables& t, World& w, int s, int state = 1) {
  GbKey* k = NewKey(t, w.shader[s], 1, 0);
  k->tech = 1;
  k->flags = 0;
  k->effect = *reinterpret_cast<void**>(w.shader[s] + 0x50);
  k->techBegin = *reinterpret_cast<void**>(w.shader[s] + 0xb0);
  k->st.cbSlot = 2;
  k->st.sbSlot = 3;
  k->st.ctxMask = 1u << 7;
  k->psCbMask = 1u << 2;
  k->psTexCount = 2;
  k->psTexH[0] = 0;
  k->psTexSlot[0] = 0;
  k->psTexH[1] = 1;
  k->psTexSlot[1] = 1;
  k->state.store(state);
  PublishKey(t, *k, w.shader[s]);
  return k;
}
void PubReads(Tables& t, World& w, int s, int state = 1) {
  ReadsEntry* e = NewReads(t, w.shader[s], 1);
  e->tech = 1;
  e->effect = *reinterpret_cast<void**>(w.shader[s] + 0x50);
  e->techBegin = *reinterpret_cast<void**>(w.shader[s] + 0xb0);
  e->state = state;
  e->mask[0] = 0x3;  // Diffuse, Normal
  e->count = 2;
  PublishReads(t, *e, w.shader[s]);
}
void PubMesh(Tables& t, World& w, int s, int m) {
  shrec::MeshLive live;
  shrec::ReadMesh(w.mesh[m], live);
  shrec::MeshEntry* e = shrec::NewMesh(t.mesh, w.mesh[m], w.shader[s], 1);
  e->shader = w.shader[s];
  e->tech = 1;
  e->effect = *reinterpret_cast<void**>(w.shader[s] + 0x50);
  e->techBegin = *reinterpret_cast<void**>(w.shader[s] + 0xb0);
  e->fp = live.fp;
  e->vb = live.vb;
  e->stride = live.stride;
  e->ib = live.ib;
  e->ibFormat = live.ibFormat;
  e->indexCount = 3 * live.count;
  e->state.store(1);
  shrec::PublishMesh(t.mesh, *e, w.mesh[m]);
}
void PubAll(Tables& t, World& w) {
  for (int s = 0; s < kShaders; ++s) {
    PubKey(t, w, s);
    PubReads(t, w, s);
    for (int m = 0; m < kMeshes; ++m) PubMesh(t, w, s, m);
  }
}
void FillTex(TexTable& tt, World& w, int skip = -1) {
  for (int k = 0; k < kTex; ++k) {
    if (k == skip) continue;
    bool fresh = false;
    TexEntry* e = TexInsert(tt, w.tex[k], 0, kRecType, &fresh);
    if (e) TexBuildRaw(w.env.tex, *e);
    if (e) e->dirty.store(0);
  }
}

LoopObj g_front = {nullptr, 0, -1};
LoopObj g_exec[kMaxSegments];

void InitJob(Job& j, World& w, const Tables& t, const TexTable& tt) {
  j.vec = w.desc;
  j.env = &w.env;
  j.tab = &t;
  j.tex = &tt;
  j.texLock = nullptr;
  j.flags = 0;
  j.scope = kDefaultScope;
  j.island = kDefaultIsland;
  j.maxSeg = kDefaultMaxSeg;
  j.splitMin = kSplitMinDraws;
  j.stride = 0;
  j.front = &g_front;
  for (int k = 0; k < kMaxSegments; ++k) {
    g_exec[k] = {nullptr, 0, k};
    j.execObj[k] = &g_exec[k];
  }
  memcpy(j.ratio, kRatio, kRatioLen);
  j.useGen = 1;
}

// ---------------------------------------------------------------------------
// Pure tests
// ---------------------------------------------------------------------------
void PureTests() {
  Check(OrdinalOfSlot(0x10004, 0) == 2 && OrdinalOfSlot(0x10004, 1) < 0 && SlotOfOrdinal(0x10004, 2) == 0 &&
            SlotOfOrdinal(0x10004, 0) < 0 && SlotOfOrdinal(0x10004, 16) < 0 && OrdinalOfSlot(0x50a, 2) == 8 &&
            SlotOfOrdinal(0x50a, 10) == 3 && SlotOfOrdinal(0x1f, 4) < 0,
        "gbuffer rec: scope bits map executions by ordinal to at most 4 slots (bit 16 is A2C)");
  // Island rule and segment limit.
  {
    // runs: [0,5) [6,40) [41,45) [46,100) [101,131)
    std::vector<uint8_t> f(131, 1);
    f[5] = f[40] = f[45] = f[100] = 0;
    std::vector<uint8_t> why(131, 0);
    uint32_t runs[kMaxSegments][2];
    const int n = PlanSegments(f.data(), f.size(), 30, 8, runs, why.data());
    bool ok = n == 3 && runs[0][0] == 6 && runs[0][1] == 40 && runs[1][0] == 46 && runs[1][1] == 100 &&
              runs[2][0] == 101 && runs[2][1] == 131;
    for (int i = 0; i < 5; ++i) ok = ok && why[i] == 1;
    for (int i = 41; i < 45; ++i) ok = ok && why[i] == 1;
    ok = ok && why[6] == 0 && why[130] == 0;
    Check(ok, "gbuffer rec: runs shorter than the island stay residual");
    // 12 runs of length 1 + k: the 8 longest are kept, in vector order.
    std::vector<uint8_t> g;
    for (int k = 0; k < 12; ++k) {
      for (int q = 0; q <= k; ++q) g.push_back(1);
      g.push_back(0);
    }
    std::vector<uint8_t> why2(g.size(), 0);
    const int n2 = PlanSegments(g.data(), g.size(), 1, 8, runs, why2.data());
    bool ok2 = n2 == 8;
    for (int k = 0; ok2 && k < n2; ++k) ok2 = runs[k][1] - runs[k][0] == static_cast<uint32_t>(k + 5);
    for (int k = 1; ok2 && k < n2; ++k) ok2 = runs[k][0] > runs[k - 1][0];
    ok2 = ok2 && why2[0] == 2 && why2[2] == 2;  // the shortest runs: beyond the limit
    Check(ok2, "gbuffer rec: at most 8 segments, the longest kept in vector order");
    // Stage 2's ownship items (flag 2) never share a segment with the others (flag 1): runs split where the value
    // changes, each run judged by the island on its own.
    std::vector<uint8_t> h;
    for (int q = 0; q < 40; ++q) h.push_back(1);
    for (int q = 0; q < 35; ++q) h.push_back(2);
    for (int q = 0; q < 5; ++q) h.push_back(1);
    for (int q = 0; q < 3; ++q) h.push_back(2);
    std::vector<uint8_t> why3(h.size(), 0);
    const int n3 = PlanSegments(h.data(), h.size(), 30, 12, runs, why3.data());
    bool ok3 = n3 == 2 && runs[0][0] == 0 && runs[0][1] == 40 && runs[1][0] == 40 && runs[1][1] == 75;
    for (size_t i = 75; i < h.size(); ++i) ok3 = ok3 && why3[i] == 1;
    ok3 = ok3 && why3[0] == 0 && why3[40] == 0;
    Check(ok3, "gbuffer rec: a run splits where the flag value changes (ownship 2 / other 1), each part against the "
               "island");
  }
  uint64_t m[2] = {};
  BaseOverrides(m);
  auto bit = [&](uint32_t off) { return (m[(off / 4) >> 6] >> ((off / 4) & 63) & 1) != 0; };
  uint64_t all[2];
  AllDwords(all);
  Check(bit(0xfc) && bit(0x20) && bit(0x5c) && !bit(0x60) && bit(0x80) && bit(0x88) && !bit(0x8c) && !bit(0x1c) &&
            all[1] == (1ull << (0x130 / 4 - 64)) - 1,
        "gbuffer rec: per-draw overrides are posStructOffset, the matrix and the ratio block");
}

// ---------------------------------------------------------------------------
// Texture table
// ---------------------------------------------------------------------------
// A fake DX11Texture whose getSRV state the test controls.
struct FakeTex {
  alignas(16) uint8_t t[0x700] = {};
  alignas(16) uint8_t inner[0x20] = {};
  alignas(16) uint8_t S[0x50] = {};
  alignas(16) uint8_t P[0x50] = {};
  alignas(16) uint8_t aux[0x40] = {};
  void* views[6] = {};
  int32_t thr[6] = {};
  void Init(World& w) {
    *reinterpret_cast<void**>(t) = w.texVt;
    *reinterpret_cast<uint8_t**>(t + 0x10) = inner;
    *reinterpret_cast<void**>(inner) = w.innerVt;
    *reinterpret_cast<uint8_t**>(t + 0x198) = S;
    *reinterpret_cast<uint8_t**>(t + 0x1a0) = P;
    *reinterpret_cast<uint8_t**>(t + 0x90) = aux;
    SetReady(S, false);
    SetReady(P, false);
  }
  static void SetReady(uint8_t* set, bool ready) {
    *reinterpret_cast<int32_t*>(set + 0x40) = ready ? 5 : 3;
    *reinterpret_cast<void**>(set + 0x20) = ready ? set : nullptr;
  }
  void SetAreas(int nv, int nt) {
    *reinterpret_cast<void**>(S + 8) = views;
    *reinterpret_cast<void**>(S + 0x10) = views + nv;
    *reinterpret_cast<void**>(S + 0x28) = thr;
    *reinterpret_cast<void**>(S + 0x30) = thr + nt;
  }
};

// getSRV's swap for the swap-ahead test: the back set becomes the front one.
FakeTex* g_swapTex = nullptr;
int g_swapCalls = 0;
void* __fastcall FakeGetSrv(void* tex, void*, const uint64_t*) {
  ++g_swapCalls;
  if (g_swapTex && tex == g_swapTex->t) {
    FakeTex::SetReady(g_swapTex->P, false);
    FakeTex::SetReady(g_swapTex->S, true);
  }
  return nullptr;
}

void TexTableTests() {
  NgBuildPin pin;  // fake materials laid out for 2.9.31 (no real-install build leaks in)
  World* w = new World;
  w->Init();
  FakeView fv[8];
  FakeTex* ft = new FakeTex;
  ft->Init(*w);
  for (int k = 0; k < 6; ++k) ft->views[k] = &fv[k];
  const int32_t thr[4] = {4096, 1024, 256, 0};
  memcpy(ft->thr, thr, sizeof(thr));
  ft->SetAreas(4, 4);
  *reinterpret_cast<void**>(ft->t + 0x1b8) = &fv[6];
  *reinterpret_cast<void**>(ft->t + 0x80) = &fv[7];
  TexTable tt;
  AllocTex(tt, 64);
  bool fresh = false;
  TexEntry* e = TexInsert(tt, ft->t, -1, kRecType, &fresh);
  bool ok = e && fresh && TexFind(tt, ft->t, -1, kRecType) == e && !TexFind(tt, ft->t, 0, kRecType);
  // S not ready: the fallback view (+0x1b8, else +0x80).
  ok = ok && TexBuildRaw(w->env.tex, *e) == kTwOk && e->usable && e->mode == kTmFixed && static_cast<void*>(e->views[0]) == &fv[6] &&
       fv[6].refs == 2;
  // S ready: area thresholds; every size picks what gb_batch's getSRV model picks.
  FakeTex::SetReady(ft->S, true);
  ok = ok && TexBuildRaw(w->env.tex, *e) == kTwOk && e->mode == kTmAreas && e->nviews == 4 && fv[6].refs == 1 &&
       fv[0].refs == 2 && fv[3].refs == 2;
  bool pick = true;
  for (uint32_t x = 0; x < 80; x += 7)
    for (uint32_t y = 0; y < 80; y += 9) {
      const uint64_t size = (static_cast<uint64_t>(y) << 32) | x;
      void* want = nullptr;
      ID3D11ShaderResourceView* got = nullptr;
      pick = pick && gbbatch::PredictSrv(ft->t, -1, size, &want) == gbbatch::kOk && TexPick(*e, size, &got) &&
             static_cast<void*>(got) == want;
    }
  Check(ok && pick, "gbuffer rec texture table: entries built from the texture, the pick equals getSRV's for every size");
  // The exec check sees every change that alters getSRV's answer.
  bool chk = TexCheckRaw(w->env.tex, *e);
  ft->views[2] = &fv[5];
  chk = chk && !TexCheckRaw(w->env.tex, *e);
  ft->views[2] = &fv[2];
  ft->thr[1] = 1000;
  chk = chk && !TexCheckRaw(w->env.tex, *e);
  ft->thr[1] = 1024;
  FakeTex::SetReady(ft->P, true);  // a swap is due
  chk = chk && !TexCheckRaw(w->env.tex, *e) && TexSwapDueNow(*e);
  FakeTex::SetReady(ft->P, false);
  *reinterpret_cast<void**>(ft->t + 0x190) = &fv[4];
  chk = chk && !TexCheckRaw(w->env.tex, *e);
  *reinterpret_cast<void**>(ft->t + 0x190) = nullptr;
  *reinterpret_cast<uint64_t*>(ft->t + 0x678) = 1;
  chk = chk && !TexCheckRaw(w->env.tex, *e);
  *reinterpret_cast<uint64_t*>(ft->t + 0x678) = 0;
  ft->SetAreas(3, 4);
  chk = chk && !TexCheckRaw(w->env.tex, *e);
  ft->SetAreas(4, 4);
  chk = chk && TexCheckRaw(w->env.tex, *e);
  Check(chk, "gbuffer rec texture table: the exec check catches view, threshold, swap-due, +0x190, +0x678 and vector changes");
  // Swap due at build: unusable; +0x678 with another type: unusable; aux path; compat false: a null view.
  FakeTex::SetReady(ft->P, true);
  bool u = TexBuildRaw(w->env.tex, *e) == kTwSwap && !e->usable && fv[0].refs == 1;
  FakeTex::SetReady(ft->P, false);
  *reinterpret_cast<uint64_t*>(ft->t + 0x678) = 1;
  u = u && TexBuildRaw(w->env.tex, *e) == kTw678;
  *reinterpret_cast<uint64_t*>(ft->t + 0x678) = 0;
  TexEntry* ea = TexInsert(tt, ft->t, 1, kRecType, &fresh);
  *reinterpret_cast<void**>(ft->aux + 24 + 0x10) = &fv[5];
  ID3D11ShaderResourceView* va = nullptr;
  u = u && ea && TexBuildRaw(w->env.tex, *ea) == kTwOk && TexPick(*ea, 0, &va) && va == static_cast<void*>(&fv[5]) &&
      TexCheckRaw(w->env.tex, *ea);
  *reinterpret_cast<void**>(ft->aux + 24 + 0x10) = &fv[4];
  u = u && !TexCheckRaw(w->env.tex, *ea);
  g_compat = false;
  TexEntry* ec = TexInsert(tt, ft->t, -1, 99, &fresh);
  u = u && ec && TexBuildRaw(w->env.tex, *ec) == kTwOk && ec->compatNull && TexPick(*ec, 12345, &va) && !va;
  g_compat = true;
  Check(u, "gbuffer rec texture table: swap due and the 0x678 path refused; aux views and compat-null views replicated");
  // Re-recording: a swap due makes the table's entry stale; the job's own
  // entry is built after doing the swap (getSRV) only when swaps ahead are on.
  {
    Job* j = NewJob();
    j->env = &w->env;
    Stat st;
    FakeTex::SetReady(ft->S, false);
    TexBuildRaw(w->env.tex, *e);
    FakeTex::SetReady(ft->P, true);
    g_swapTex = ft;
    g_swapCalls = 0;
    shadowtex::GetSrvFn was = shadowtex::g_getSrv;
    shadowtex::g_getSrv = &FakeGetSrv;
    const bool stale = EntryStaleRaw(w->env.tex, *e, e->version.load());
    const TexEntry* none = RedoEntryRaw(*j, *e, false, st);
    const TexEntry* r = RedoEntryRaw(*j, *e, true, st);
    const bool sw = stale && !none && g_swapCalls == 1 && st.swapsAhead.load() == 1 && r && r->usable &&
                    r->mode == kTmAreas && RedoOf(*j, e) == r && IsRedoEnt(*j, r) && !IsRedoEnt(*j, e) &&
                    e->dirty.load() == 1 && j->refreshCount >= 1 && !EntryStaleRaw(w->env.tex, *r, r->version.load()) &&
                    RedoEntryRaw(*j, *e, true, st) == r && g_swapCalls == 1;
    shadowtex::g_getSrv = was;
    g_swapTex = nullptr;
    ReleaseRedo(*j);
    FreeJob(j);
    e->dirty.store(0);
    Check(sw, "gbuffer rec re-record: a due swap is done ahead (getSRV) only when on; the job's own entry gets the new "
              "views and the table's entry is queued for its rebuild");
  }
  // Versions, eviction and wipe release every reference.
  const uint32_t v0 = e->version.load();
  TexBuildRaw(w->env.tex, *e);
  bool life = e->version.load() != v0 && fv[0].refs == 2;
  e->lastUse.store(1);
  ea->lastUse.store(1000);
  ec->lastUse.store(1000);
  TexEvict(tt, 1000, 100, 64);
  life = life && fv[0].refs == 1 && tt.live == 2 && tt.tomb == 1 && !TexFind(tt, ft->t, -1, kRecType);
  TexEntry* again = TexInsert(tt, ft->t, -1, kRecType, &fresh);  // reuses the tombstone
  life = life && again && fresh && tt.tomb == 0 && tt.live == 3;
  FreeTex(tt);
  bool zero = true;
  for (int k = 0; k < 8; ++k) zero = zero && fv[k].refs == 1;
  Check(life && zero, "gbuffer rec texture table: rebuilds bump the version; eviction and teardown release the views");
  delete ft;
  delete w;
}

// The upkeep after a pass and a texture DCS has freed. A job found its texture's entry unusable and asked for a rebuild;
// another view's upkeep wiped the table and put its own texture T into that entry; T is freed before this job's upkeep.
// GBREC_FAULT(3) is the code before the fix: it built T again. Both recorders' upkeep, three states of the freed object:
//   gone    the page is not there any more
//   pool    as DCS leaves it: ed::BlockPool::free writes its link over the vtable, the rest is stale
//   dying   another thread is in the destructor: the vtable is still DX11Texture's, the views are already released
struct DeadView : IUnknown {  // a view that counts every use after its last Release
  ULONG refs = 1, afterDeath = 0;
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { return *out = nullptr, E_NOINTERFACE; }
  ULONG STDMETHODCALLTYPE AddRef() override { return afterDeath += !refs, ++refs; }
  ULONG STDMETHODCALLTYPE Release() override { return --refs; }
};

void FreedTexTests() {
  NgBuildPin pin;
  World* w = new World;
  w->Init();
  enum { kGone, kPool, kDying, kOwn };  // kOwn: no wipe, the job's own texture, alive
  static const char* const kState[] = {"page gone", "back in DCS's pool", "caught in its destructor"};
  struct R {
    bool ok, touched;
    uint64_t faults;
    uint32_t dead;
    uint8_t why;
  };
  auto run = [&](bool shadow, int state, int plant, bool rearmed = false) {
    g_gbrecPlant = plant;
    R r{};
    uint8_t* const mem = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    FakeTex* own = new FakeTex;  // the job's texture
    FakeTex* t = new FakeTex;    // T: its object lives at `page`, a page of its own
    FakeView fv;
    DeadView dv;
    own->Init(*w), t->Init(*w);
    *reinterpret_cast<void**>(own->t + 0x1b8) = &fv;
    *reinterpret_cast<void**>(t->t + 0x1b8) = &dv;
    TexTable local;
    TexTable& tt = shadow ? shrec::g_tex : local;
    const shrec::TexTable keep = shrec::g_tex;
    if (shadow) shrec::g_tex = shrec::TexTable();
    const auto envWas = shrec::g_env.tex;
    shrec::g_env.tex = w->env.tex;
    AllocTex(tt, 4);
    uint8_t* page = mem;  // T gets the job's entry
    while (mem && page + 0x710 < mem + 0x1000 && (TexHash(page, -1, kRecType) ^ TexHash(own->t, -1, kRecType)) & 3) page += 16;
    if (!mem) return r;
    memcpy(page, t->t, 0x700);
    bool fresh = false;
    TexEntry* e = TexInsert(tt, own->t, -1, kRecType, &fresh);
    r.ok = e && TexBuildGuarded(w->env.tex, *e) == kTwOk;
    e->dirty.store(1);  // both find it unusable and ask for it, as in a frame
    Job* j = NewJob();
    shrec::Job* sj = shadow ? shrec::NewJob() : nullptr;
    if (shadow) {
      shrec::g_pendStaleCount = shrec::g_pendMissCount = 0, shrec::g_pendEvict = false;
      sj->tex = &tt;
      sj->env = &shrec::g_env;
      sj->missCount = sj->refreshCount = 0;
      sj->texKeyCount = 1;
      sj->texKeys[0] = {own->t, -1, kRecType, 1};
      shrec::ResolveTexKeys(*sj);
      r.ok = r.ok && sj->refreshCount == 1;
    } else {
      NextStamp(*j);
      AddRefresh(*j, e);
      r.ok = r.ok && j->refreshCount == 1;
    }
    if (rearmed) shadow ? shrec::ClearRequests(*sj) : ClearRequests(*j);
    if (shadow) shrec::QueueMaint(*sj);
    if (state != kOwn) TexWipe(tt);
    if (state != kOwn) r.ok = r.ok && TexInsert(tt, page, -1, kRecType, &fresh) == e && TexBuildGuarded(w->env.tex, *e) == kTwOk && dv.refs == 2;
    DWORD old = 0;
    if (state == kGone) VirtualProtect(mem, 0x1000, PAGE_NOACCESS, &old);
    if (state == kPool) *reinterpret_cast<void**>(page) = mem + 8;
    dv.Release();  // DCS's own reference: the entry's is the last one now
    const uint32_t v0 = e->version.load();
    uint64_t* const whys = shadow ? shrec::g_texWhy : g_texWhy;
    const uint64_t f0 = whys[kTwFault];
    if (shadow) shrec::TryMaintain();
    else MaintainTex(tt, w->env.tex, *j, 9);
    g_gbrecPlant = 0;
    r.touched = e->version.load() != v0;
    r.faults = whys[kTwFault] - f0;
    r.why = e->why;
    r.dead = dv.afterDeath;
    if (shadow) r.ok = r.ok && shrec::g_pendStaleCount == 0;
    if (state == kGone) VirtualProtect(mem, 0x1000, PAGE_READWRITE, &old);
    FreeTex(tt);
    r.ok = r.ok && fv.refs == 1;
    if (shadow) shrec::g_tex = keep;
    shrec::g_env.tex = envWas;
    FreeJob(j);
    if (sj) shrec::FreeJob(sj);
    shrec::g_pendEvict = false;
    VirtualFree(mem, 0, MEM_RELEASE);
    delete own;
    delete t;
    return r;
  };
  for (int sh = 0; sh < 2; ++sh)
    for (int s = 0; s < 3; ++s) {
      const R was = run(sh != 0, s, 3), now = run(sh != 0, s, 0);
      printf("     %s upkeep, freed texture %s: before the fix touched %d, faults caught %llu, result '%s', dead view used %u; now touched %d, faults %llu, dead view used %u\n",
             sh ? "shadow" : "gbuffer", kState[s], was.touched, static_cast<unsigned long long>(was.faults), kTexWhyName[was.why], was.dead, now.touched,
             static_cast<unsigned long long>(now.faults), now.dead);
      const bool shown = s == kGone ? was.faults == 1 && !was.dead : s == kPool ? was.why == kTwClass && !was.faults && !was.dead : was.dead > 0;
      char msg[200];
      snprintf(msg, sizeof(msg), "%s freed texture: (planted) %s: %s", sh ? "shadow rec" : "gbuffer rec", kState[s],
               s == kGone ? "read, the fault is caught" : s == kPool ? "refused by its vtable, no view used" : "a released view is used");
      Check(was.ok && was.touched && shown, msg);
      snprintf(msg, sizeof(msg), "%s freed texture: %s: the upkeep leaves another job's texture alone", sh ? "shadow rec" : "gbuffer rec", kState[s]);
      Check(now.ok && !now.touched && !now.faults && !now.dead, msg);
    }
  for (int sh = 0; sh < 2; ++sh) {
    const R own = run(sh != 0, kOwn, 0), late = run(sh != 0, kOwn, 4, true), armed = run(sh != 0, kOwn, 0, true);
    Check(own.ok && own.touched && own.why == kTwOk, sh ? "shadow rec freed texture: the job's own texture is rebuilt" : "gbuffer rec freed texture: the job's own texture is rebuilt");
    Check(late.ok && late.touched && armed.ok && !armed.touched, sh ? "shadow rec freed texture: a job armed again has no requests of the last frame (planted: it has)" : "gbuffer rec freed texture: a job armed again has no requests of the last frame (planted: it has)");
  }
  delete w;
}

// Review 2026-12-22, engine-recorders-shadow #1 and #2.
void TexUpkeepTests() {
  NgBuildPin pin;
  World* w = new World;
  w->Init();
  FakeTex* ft = new FakeTex;
  ft->Init(*w);
  FakeView fv;
  *reinterpret_cast<void**>(ft->t + 0x1b8) = &fv;
  // An entry used by a job with a later number than the upkeep's (armed at the render entry; the G-buffer's entry + 1)
  // is new, not 4 billion entries old. The same across the wrap of the number.
  bool newer = true, inAge = true, old = true;
  for (const uint32_t gen : {1000u, 0xffffffffu, 0u, 50u}) {
    TexTable tt;
    AllocTex(tt, 64);
    bool fresh = false;
    TexEntry* e = TexInsert(tt, ft->t, -1, kRecType, &fresh);
    TexBuildRaw(w->env.tex, *e);
    const uint32_t v0 = e->version.load();
    e->lastUse.store(gen - 100);
    TexEvict(tt, gen, 100, 64);
    inAge = inAge && tt.live == 1 && e->version.load() == v0;
    e->lastUse.store(gen - 101);
    TexEvict(tt, gen, 100, 64);
    old = old && tt.live == 0 && tt.evicted == 1 && fv.refs == 1;
    e = TexInsert(tt, ft->t, -1, kRecType, &fresh);
    TexBuildRaw(w->env.tex, *e);
    const uint32_t v1 = e->version.load();
    e->lastUse.store(gen + 1);
    TexEvict(tt, gen, 100, 64);
    newer = newer && tt.live == 1 && tt.evicted == 1 && e->version.load() == v1;
    FreeTex(tt);
  }
  Check(newer, "rec texture table: an entry used by a job with a later number than the upkeep's stays");
  Check(inAge && old, "rec texture table: an entry within its age stays, one past it goes, also across the number's wrap");

  // A late job's request for an entry another job's upkeep has rebuilt since: nothing is left to do.
  const shrec::TexTable keep = shrec::g_tex;
  const auto envWas = shrec::g_env.tex;
  shrec::g_tex = shrec::TexTable();
  shrec::g_env.tex = w->env.tex;
  shrec::g_pendStaleCount = shrec::g_pendMissCount = 0, shrec::g_pendEvict = false;
  AllocTex(shrec::g_tex, 64);
  bool fresh = false;
  TexEntry* e = TexInsert(shrec::g_tex, ft->t, -1, kRecType, &fresh);
  TexBuildRaw(w->env.tex, *e);
  shrec::Job* sj = shrec::NewJob();
  sj->refreshCount = 1, sj->refresh[0] = e, sj->refreshId[0] = e->id;
  uint32_t v = e->version.load();
  const auto upkeep = [&] {  // true: the entry was rebuilt
    shrec::QueueMaint(*sj);
    shrec::TryMaintain();
    const bool redone = e->version.load() != v;
    v = e->version.load();
    return redone;
  };
  e->dirty.store(1);
  const bool first = upkeep(), again = upkeep();
  FakeTex::SetReady(ft->P, true);  // a mip swap is due: the entry no longer describes the texture
  const bool swap = upkeep();
  FakeTex::SetReady(ft->P, false);
  const bool afterSwap = upkeep();  // the swap was done: the entry said "swap" and is built again
  FakeView other;
  *reinterpret_cast<void**>(ft->t + 0x1b8) = &other;
  const bool changed = upkeep(), changedAgain = upkeep();
  Check(first && swap && afterSwap && changed && e->usable && static_cast<void*>(e->views[0]) == &other,
        "shadow rec upkeep: a request for an entry that is dirty, unusable or no longer fits its texture rebuilds it");
  Check(!again && !changedAgain, "shadow rec upkeep: a late request for an entry that is good again leaves it (its version stays)");
  shrec::FreeJob(sj);
  FreeTex(shrec::g_tex);
  shrec::g_tex = keep;
  shrec::g_env.tex = envWas;
  shrec::g_pendEvict = false;
  delete ft;
  delete w;
}
// The texture tables' upkeep, a group of its own: no device, so it also runs where the GPU groups are left out.
void RunTexUpkeep() {
  FreedTexTests();
  TexUpkeepTests();
}

// ---------------------------------------------------------------------------
// Reflection and key checks
// ---------------------------------------------------------------------------
const char kGbHlsl[] = R"(
cbuffer cPerView : register(b7) { float4 gScale; };
#ifdef PERFRAME_AT_9
cbuffer cPerFrame : register(b9) { float4 gTime; };
#else
cbuffer cPerFrame : register(b6) { float4 gTime; };
#endif
cbuffer def_uniforms : register(b2) { float4 c[19]; };
StructuredBuffer<float4> sbPositions : register(t3);
#ifdef EXTRA_CB
cbuffer extra : register(b4) { float4 e; };
#endif
#ifdef VS_TEX
Texture2D vsTex : register(t0);
SamplerState vsSamp : register(s0);
#endif
Texture2D Diffuse : register(t0);
Texture2D Normal : register(t1);
SamplerState gLinear : register(s0);
SamplerState gPool : register(s5);  // DCS's sampler pool (bound per pass, not by FX)
struct VOut { float4 pos : SV_Position; float4 col : COLOR0; float2 uv : TEXCOORD0; };
VOut vs(float3 p : POSITION) {
  const uint pso = asuint(c[15].w);
  const float4 o = sbPositions[pso];
  VOut v;
  v.pos = float4(p.xy * o.w * gScale.x + o.xy, saturate(o.z + p.z * 0.1), 1);
  v.col = c[2] + c[8] + c[12] + gTime * 0.001;
#ifdef EXTRA_CB
  v.col += e;
#endif
#ifdef VS_TEX
  v.col += vsTex.SampleLevel(vsSamp, p.xy, 0);
#endif
  v.uv = p.xy * 3 + 0.5;
  return v;
}
struct PSOut { float4 t0 : SV_Target0; float4 t1 : SV_Target1; float4 t2 : SV_Target2;
               float4 t3 : SV_Target3; float4 t4 : SV_Target4; float4 t5 : SV_Target5; };
PSOut ps(VOut v) {
  PSOut o;
  const float4 d = Diffuse.Sample(gLinear, v.uv);
  const float4 n = Normal.Sample(gLinear, v.uv);
  o.t0 = d;
  o.t1 = n;
  o.t2 = frac(v.col);
  o.t3 = c[0] * gScale.y + Diffuse.Sample(gPool, v.uv * 1.7) * 0.25;
  o.t4 = d * n + c[1];
  o.t5 = float4(v.pos.z, d.a, frac(c[12].x), 1);
  return o;
}
PSOut psA2c(VOut v) {
  PSOut o = ps(v);
  o.t0.a = frac(v.col.x * 3.7);
  return o;
}
float4 psDecal(VOut v) : SV_Target0 { return float4(frac(v.col.rgb * 1.7), 0.5); }
float4 vsOther(float3 p : POSITION) : SV_Position { return float4(p.xy * 2.5, 0.45, 1); }
// The decals' VS writes every input psDecal reads (vsOther left COLOR0 undefined: WARP read leftovers there).
VOut vsDecal(float3 p : POSITION) {
  VOut v;
  v.pos = float4(p.xy * 2.5, 0.45, 1);
  v.col = float4(p * 0.37 + 0.2, 1);
  v.uv = p.xy;
  return v;
}
PSOut psOther(float4 pos : SV_Position) {
  PSOut o;
  o.t0 = o.t1 = o.t2 = o.t3 = o.t4 = float4(0.2, 0.3, 0.4, 1);
  o.t5 = float4(0.45, 0, 0, 1);
  return o;
}
)";

void AnalyseTests(srtest::Compiler& c) {
  struct Case {
    const char* define;
    bool ok;
    uint32_t ctx;
    const char* what;
  } cases[] = {{nullptr, true, (1u << 6) | (1u << 7), "def_uniforms + sbPositions + cPerFrame b6 + cPerView b7"},
               {"PERFRAME_AT_9", false, 0, "a context buffer at another register"},
               {"EXTRA_CB", false, 0, "another constant buffer"},
               {"VS_TEX", false, 0, "a texture in the VS"}};
  bool all = true;
  for (const Case& k : cases) {
    const D3D_SHADER_MACRO defs[] = {{k.define, "1"}, {nullptr, nullptr}};
    ID3DBlob* b = c.Build(kGbHlsl, sizeof(kGbHlsl) - 1, "vs", "vs_5_0", k.define ? defs : nullptr);
    if (!b) {
      all = false;
      continue;
    }
    VsStatic st;
    const char* why = AnalyseGbVs(c.reflect, b->GetBufferPointer(), b->GetBufferSize(), "def_uniforms", st);
    b->Release();
    const bool good = (why == nullptr) == k.ok && (!k.ok || (st.cbSlot == 2 && st.sbSlot == 3 && st.ctxMask == k.ctx));
    if (!good) printf("     VS case \"%s\": %s\n", k.what, why ? why : "accepted");
    all = all && good;
  }
  Check(all, "gbuffer rec: the VS reflection allows only def_uniforms, sbPositions, b6-b8 at their registers, samplers");
}

// Probe lean (rt-audit 2026-12-05 lever 1, RtLeanOff 4): StaticFor through shadow_inst's real map with published
// G-buffer KeyResults (the four VS cases above). For every case the memo's answer (a miss, then a hit) equals a fresh
// AnalyseGbVs of the bytecode and StaticFor with the memo off, field for field; a hit costs no reflection. Two shaders
// sharing one KeyResult share the entry. A shader address reused by another effect with another compile (a mission
// reload) gets the new compile's answer, not the old memo entry (the memo is keyed on the KeyResult, not the shader).
void ProbeLeanMemoTests(srtest::Compiler& c) {
  namespace si = ::shadowinst;
  si::MapEntry* const savedMap = si::g_map;
  ID3D11Device* const savedDev = si::g_device;
  const auto savedReflect = si::g_compiler.reflect;
  const uint32_t savedUsed = si::g_mapUsed.load(), savedOcc = si::g_mapOccupied.load();
  uint32_t savedKind[si::kKinds];
  for (int k = 0; k < si::kKinds; ++k) savedKind[k] = si::g_mapUsedKind[k].load();
  const uint32_t off0 = g_probeLeanOff.load();
  si::g_map = new si::MapEntry[si::kMapSize];
  si::g_device = nullptr;  // no VS objects: only the bytecode is read
  si::g_compiler.reflect = c.reflect;
  ResetProbeLean();
  const char* defs[] = {nullptr, "PERFRAME_AT_9", "EXTRA_CB", "VS_TEX"};
  constexpr int kCases = 4;
  struct FakeSh {
    alignas(16) uint8_t sh[0x200] = {};
    alignas(16) uint8_t techs[0x50] = {};
    int effect = 0;
  };
  auto* sh = new FakeSh[kCases + 2];
  auto* res = new si::KeyResult[kCases];
  std::vector<si::Snapshot*> snaps;
  auto publish = [&](FakeSh& f, si::KeyResult& r) {
    memcpy(f.techs, "normal", 7);
    *reinterpret_cast<uint64_t*>(f.techs + 0x18) = 6;  // short string: inline
    *reinterpret_cast<void**>(f.sh + 0x50) = &f.effect;
    *reinterpret_cast<void**>(f.sh + 0xb0) = f.techs;
    auto* s = new si::Snapshot;
    memset(s, 0, sizeof(*s));
    s->kind = si::kKindGb;
    s->shader = f.sh;
    s->effect = &f.effect;
    s->techBegin = f.techs;
    strcpy_s(s->techName[0], "normal");
    s->tech[0] = 1;
    s->passes[0] = 1;
    snaps.push_back(s);
    std::lock_guard<std::mutex> lock(si::g_mutex);
    si::PublishLocked(*s, r);
  };
  bool built = true;
  for (int k = 0; k < kCases; ++k) {
    const D3D_SHADER_MACRO m[] = {{defs[k], "1"}, {nullptr, nullptr}};
    ID3DBlob* b = c.Build(kGbHlsl, sizeof(kGbHlsl) - 1, "vs", "vs_5_0", defs[k] ? m : nullptr);
    if (!b) {
      built = false;
      continue;
    }
    si::KeyResult& r = res[k];
    r.ok = r.done = true;
    r.kind = si::kKindGb;
    r.vs.resize(1);
    r.vs[0].bytecode.assign(static_cast<const uint8_t*>(b->GetBufferPointer()),
                            static_cast<const uint8_t*>(b->GetBufferPointer()) + b->GetBufferSize());
    r.vs[0].diff.cbName = "def_uniforms";
    si::TechVs tv;
    tv.name = "normal";
    tv.passVs = {0};
    r.techs.push_back(tv);
    b->Release();
    publish(sh[k], r);
  }
  auto same = [](const VsStatic& a, const VsStatic& b, const char* wa, const char* wb) {
    return wa == wb && a.why == b.why && a.cbSlot == b.cbSlot && a.sbSlot == b.sbSlot && a.ctxMask == b.ctxMask;
  };
  bool ok = built;
  uint64_t reflOff = 0, reflOn = 0, hits = 0;
  for (int k = 0; k < kCases && built; ++k) {
    const std::vector<uint8_t>& code = res[k].vs[0].bytecode;
    VsStatic fresh, off, on1, on2;
    const char* wf = AnalyseGbVs(c.reflect, code.data(), code.size(), "def_uniforms", fresh);
    g_probeLeanOff = kLeanVsMemo;
    uint64_t r0 = g_vsReflects.load();
    const char* wo = StaticFor(sh[k].sh, 1, off);
    reflOff += g_vsReflects.load() - r0;
    g_probeLeanOff = 0;
    r0 = g_vsReflects.load();
    uint64_t h0 = g_vsMemoHits.load();
    const char* w1 = StaticFor(sh[k].sh, 1, on1);  // miss: reflected, kept
    const char* w2 = StaticFor(sh[k].sh, 1, on2);  // hit
    reflOn += g_vsReflects.load() - r0;
    hits += g_vsMemoHits.load() - h0;
    const bool eq = same(fresh, off, wf, wo) && same(fresh, on1, wf, w1) && same(fresh, on2, wf, w2);
    if (!eq) printf("     memo case %d: fresh \"%s\", off \"%s\", miss \"%s\", hit \"%s\"\n", k, wf ? wf : "ok",
                    wo ? wo : "ok", w1 ? w1 : "ok", w2 ? w2 : "ok");
    ok = ok && eq;
  }
  ok = ok && reflOff == kCases && reflOn == kCases && hits == kCases;
  // Another shader with case 0's compile: a hit, no reflection.
  publish(sh[kCases], res[0]);
  VsStatic shared, ref0;
  uint64_t r0 = g_vsReflects.load();
  const char* ws = StaticFor(sh[kCases].sh, 1, shared);
  const char* w0 = StaticFor(sh[0].sh, 1, ref0);
  const bool sharedOk = g_vsReflects.load() == r0 && same(shared, ref0, ws, w0);
  // Case 0's shader address reused by another effect with case 2's compile (EXTRA_CB: rejected): the new answer.
  static int otherEffect = 0;
  VsStatic before, reused, fresh2;
  const char* wb = StaticFor(sh[0].sh, 1, before);
  *reinterpret_cast<void**>(sh[0].sh + 0x50) = &otherEffect;
  {
    auto* s = new si::Snapshot;
    memset(s, 0, sizeof(*s));
    s->kind = si::kKindGb;
    s->shader = sh[0].sh;
    s->effect = &otherEffect;
    s->techBegin = sh[0].techs;
    strcpy_s(s->techName[0], "normal");
    s->tech[0] = 1;
    s->passes[0] = 1;
    snaps.push_back(s);
    std::lock_guard<std::mutex> lock(si::g_mutex);
    si::PublishLocked(*s, res[2]);
  }
  const char* wr = StaticFor(sh[0].sh, 1, reused);
  const char* w2f = AnalyseGbVs(c.reflect, res[2].vs[0].bytecode.data(), res[2].vs[0].bytecode.size(), "def_uniforms", fresh2);
  const bool reuseOk = wb == nullptr && wr != nullptr && same(reused, fresh2, wr, w2f);
  printf("     probe lean memo: %d cases, reflections memo off %llu, memo on %llu (hits %llu); shared compile %s; "
         "reused address \"%s\" -> \"%s\"\n",
         kCases, static_cast<unsigned long long>(reflOff), static_cast<unsigned long long>(reflOn),
         static_cast<unsigned long long>(hits), sharedOk ? "a hit" : "NOT a hit", wb ? wb : "recordable",
         wr ? wr : "recordable");
  Check(ok && sharedOk && reuseOk,
        "gbuffer rec probe lean (RtLeanOff 4): StaticFor's memo answers field for field as a fresh reflection and as "
        "the memo off, a hit reflects nothing, a shared compile shares the entry, a reused shader address with "
        "another compile gets that compile's answer");
  g_probeLeanOff = off0;
  ResetProbeLean();
  for (si::Snapshot* s : snaps) delete s;
  delete[] si::g_map;
  si::g_map = savedMap;
  si::g_device = savedDev;
  si::g_compiler.reflect = savedReflect;
  si::g_mapUsed = savedUsed;
  si::g_mapOccupied = savedOcc;
  for (int k = 0; k < si::kKinds; ++k) si::g_mapUsedKind[k] = savedKind[k];
  delete[] res;
  delete[] sh;
}

// Probe lean (RtLeanOff 8), the schedule alone: a key whose probes never learn is probed ~once per kBackoffMax render
// entries (4 executions per entry, as the F-14B cockpit) instead of 4 times per entry; two failures in a row are
// retried at once (a transient learns as before); a key that becomes conclusive at any entry is learnt within
// kBackoffMax entries; periodic patterns (conclusive 1 entry in P) are learnt; a learn ends the back-off; a full table
// is emptied (probing again, never stuck).
void ProbeBackoffTests() {
  const uint32_t off0 = g_probeLeanOff.load();
  g_probeLeanOff = 0;
  static uint8_t fakeSh[8], fakeEff[8], fakeTb[8];
  auto mk = [](uintptr_t n) {
    ProbeIn in;
    in.shader = fakeSh + (n & 7);
    in.tech = 1 + n;
    in.effect = fakeEff;
    in.techBegin = fakeTb;
    return in;
  };
  bool ok = true;
  // 1. Never conclusive, 4 executions per entry.
  ResetProbeLean();
  const ProbeIn k1 = mk(1);
  uint64_t late = 0, all = 0;
  for (uint32_t g = 0; g < 20000; ++g)
    for (int e = 0; e < 4; ++e)
      if (!BackoffWaiting(k1, 0, g)) {
        ++all;
        late += g >= 19000;
        BackoffNote(k1, 0, g, false);
      }
  const bool steady = late <= 1000 / kBackoffMax + 2 && g_backoffKeys.load() == 1;
  printf("     probe back-off: never conclusive: %llu probes in 20000 entries (old 80000), %llu in the last 1000 (old "
         "4000)\n",
         static_cast<unsigned long long>(all), static_cast<unsigned long long>(late));
  ok = ok && steady;
  // 2. A transient (2 failures): probed at entries 0, 1, 2 and learnt at 2, as the old code.
  ResetProbeLean();
  const ProbeIn k2 = mk(2);
  uint32_t at = ~0u;
  for (uint32_t g = 0; g < 10 && at == ~0u; ++g)
    if (!BackoffWaiting(k2, 0, g)) {
      const bool learnt = g >= 2;
      BackoffNote(k2, 0, g, learnt);
      if (learnt) at = g;
    }
  ok = ok && at == 2 && g_backoffKeys.load() == 0;
  // 3. Conclusive from entry E on: learnt within kBackoffMax entries; the gauge back to 0.
  uint32_t worst = 0;
  for (uint32_t e : {3u, 4u, 10u, 100u, 257u, 1000u, 5000u, 12345u}) {
    ResetProbeLean();
    const ProbeIn k3 = mk(3);
    uint32_t learntAt = ~0u;
    for (uint32_t g = 0; g < e + 2 * kBackoffMax && learntAt == ~0u; ++g)
      if (!BackoffWaiting(k3, 0, g)) {
        const bool learnt = g >= e;
        BackoffNote(k3, 0, g, learnt);
        if (learnt) learntAt = g;
      }
    worst = (std::max)(worst, learntAt - e);
    ok = ok && learntAt != ~0u && learntAt - e < kBackoffMax && g_backoffKeys.load() == 0;
  }
  // 4. Conclusive at one phase of a period P (draw-history patterns), every phase, two starts: learnt within
  //    (P + 2) * kBackoffMax entries (2^n + 1 waits, 257 prime; powers of two missed P = 4 / 16 for ever).
  std::string periodic;
  uint32_t periodicFail = 0;
  for (uint32_t p : {2u, 3u, 4u, 5u, 7u, 16u, 64u}) {
    uint32_t worstP = 0;
    for (uint32_t start : {0u, 1u})
      for (uint32_t r = 0; r < p; ++r) {
        ResetProbeLean();
        const ProbeIn k4 = mk(4);
        uint32_t learntAt = ~0u;
        const uint32_t bound = (p + 2) * kBackoffMax;
        for (uint32_t g = start; g < start + bound + 1 && learntAt == ~0u; ++g)
          if (!BackoffWaiting(k4, 0, g)) {
            const bool learnt = g % p == r;
            BackoffNote(k4, 0, g, learnt);
            if (learnt) learntAt = g;
          }
        if (learntAt == ~0u) ++periodicFail;
        else worstP = (std::max)(worstP, learntAt - start);
      }
    char b[48];
    snprintf(b, sizeof(b), "%s1 in %u: <= %u", periodic.empty() ? "" : ", ", p, worstP);
    periodic += b;
  }
  ok = ok && periodicFail == 0;
  // 5. Many keys (more than the table holds): never stuck, each probed at least once per kBackoffMax + 1 entries.
  ResetProbeLean();
  std::vector<uint32_t> last(1500, 0);
  uint32_t maxGap = 0;
  for (uint32_t g = 0; g < 3000; ++g)
    for (uint32_t n = 0; n < last.size(); ++n) {
      const ProbeIn kn = mk(100 + n);
      if (!BackoffWaiting(kn, 0, g)) {
        if (g > 1000) maxGap = (std::max)(maxGap, g - last[n]);
        last[n] = g;
        BackoffNote(kn, 0, g, false);
      }
    }
  ok = ok && maxGap <= kBackoffMax;
  // 6. REVIEW_R7 #5: a mission event empties the back-off table (render entry): a key that waits in the old mission
  //    is probed at once in the new one; no event, nothing emptied.
  {
    ResetProbeLean();
    BackoffMissionStep();  // in step with the event count
    const ProbeIn k6 = mk(6);
    for (uint32_t g = 0; g < 4; ++g) BackoffNote(k6, 0, g, false);  // 4 failures: waits from entry 3 on
    const bool waits = BackoffWaiting(k6, 0, 4) && g_backoffKeys.load() == 1;
    const bool noEvent = !BackoffMissionStep() && BackoffWaiting(k6, 0, 4);
    const bool texInStep = g_texIdle.seen == g_texIdle.eventGen.load();
    NoteMissionEvent();
    if (texInStep) g_texIdle.seen = g_texIdle.eventGen.load();  // the texture table's own step is not under test here
    const bool emptied = BackoffMissionStep() && !BackoffWaiting(k6, 0, 4) && g_backoffKeys.load() == 0 && g_backoffUsed == 0;
    const bool once = !BackoffMissionStep();
    printf("     probe back-off at a mission event: waiting before %d, kept without an event %d, emptied %d, once %d\n",
           waits ? 1 : 0, noEvent ? 1 : 0, emptied ? 1 : 0, once ? 1 : 0);
    Check(waits && noEvent && emptied && once,
          "gbuffer rec probe back-off: emptied at a mission event (REVIEW_R7 #5), kept without one");
    ResetProbeLean();
  }
  // 7. The bit off (the old code): TryProbe neither asks nor notes (ProbeLean false).
  g_probeLeanOff = kLeanBackoff;
  ok = ok && !ProbeLean(kLeanBackoff) && ProbeLean(kLeanVsMemo);
  printf("     probe back-off: worst delay after becoming conclusive %u entries; periodic (worst entry) %s, missed %u; "
         "1500 keys max gap %u\n",
         worst, periodic.c_str(), periodicFail, maxGap);
  Check(ok, "gbuffer rec probe lean (RtLeanOff 8): a never-conclusive key is probed ~1 per kBackoffMax entries "
            "(~0 per frame); transients learn at once; a key conclusive later is learnt within kBackoffMax entries; "
            "periodic patterns are learnt; a full table never sticks");
  g_probeLeanOff = off0;
  ResetProbeLean();
}

void KeyCheckTests() {
  auto P = [](uintptr_t v) { return reinterpret_cast<void*>(v); };
  shrec::Capture c;
  c.vs = static_cast<ID3D11VertexShader*>(P(0x10));
  c.ps = static_cast<ID3D11PixelShader*>(P(0x11));
  c.cb = static_cast<ID3D11Buffer*>(P(0x30));
  c.sb = static_cast<ID3D11ShaderResourceView*>(P(0x40));
  c.psCb[2] = c.cb;
  c.psCb[5] = c.cb;  // a leftover of the same buffer: bound too (harmless)
  c.psCb[7] = static_cast<ID3D11Buffer*>(P(0x27));
  c.psSrv[0] = static_cast<ID3D11ShaderResourceView*>(P(0x50));
  c.psSrv[1] = static_cast<ID3D11ShaderResourceView*>(P(0x51));
  c.psSrv[9] = c.sb;
  Extra x;
  x.vsCtx[1] = static_cast<ID3D11Buffer*>(P(0x27));
  VsStatic st;
  st.cbSlot = 2;
  st.sbSlot = 3;
  st.ctxMask = 1u << 7;
  ReadsEntry rd;
  rd.state = 1;
  rd.mask[0] = 0x3;
  rd.count = 2;
  Facts f;
  f.dcsVs = P(0x10);
  f.pageSrv = c.sb;
  f.passCtx[0][1] = f.passCtx[1][1] = static_cast<ID3D11Buffer*>(P(0x27));
  f.reads = &rd;
  f.readCount = 2;
  f.readH[0] = 1;
  f.readView[0] = P(0x51);
  f.readH[1] = 0;
  f.readView[1] = P(0x50);
  PsMap ps;
  bool ok = CheckKey(c, x, st, f, &ps) == nullptr && ps.count == 2 && ps.h[0] == 1 && ps.slot[0] == 1 &&
            ps.h[1] == 0 && ps.slot[0] == 1 && ps.slot[1] == 0 && ps.cbMask == ((1u << 2) | (1u << 5)) &&
            ps.ctxMask == (1u << 7) && ps.sbMask[0] == (1ull << 9);
  Facts g = f;
  g.passCtx[0][1] = static_cast<ID3D11Buffer*>(P(0x99));
  ok = ok && CheckKey(c, x, st, g, &ps) != nullptr && CheckKey(c, x, st, g, &ps) != kInconclusive;
  g = f;
  g.readView[1] = P(0x51);  // two records with the same view: another draw maps them
  ok = ok && CheckKey(c, x, st, g, &ps) == kInconclusive;
  g = f;
  g.readOk = false;
  ok = ok && CheckKey(c, x, st, g, &ps) == kInconclusive;
  g = f;
  g.readView[0] = P(0x77);  // a read view at no PS slot
  ok = ok && CheckKey(c, x, st, g, &ps) != nullptr && CheckKey(c, x, st, g, &ps) != kInconclusive;
  shrec::Capture c2 = c;
  c2.psSrv[4] = static_cast<ID3D11ShaderResourceView*>(P(0x50));  // the Diffuse view twice
  ok = ok && CheckKey(c2, x, st, f, &ps) == kInconclusive;
  c2 = c;
  c2.psCb[6] = static_cast<ID3D11Buffer*>(P(0x26));  // a PS context buffer the front did not see
  ok = ok && CheckKey(c2, x, st, f, &ps) != nullptr;
  c2 = c;
  c2.gs = static_cast<ID3D11GeometryShader*>(P(0x12));
  ok = ok && CheckKey(c2, x, st, f, &ps) != nullptr;
  c2 = c;
  c2.ps = nullptr;
  ok = ok && CheckKey(c2, x, st, f, &ps) != nullptr;
  // Reads unknown or failed: never recordable from this draw.
  g = f;
  g.reads = nullptr;
  ok = ok && CheckKey(c, x, st, g, &ps) != nullptr && CheckKey(c, x, st, g, &ps) != kInconclusive;
  Check(ok, "gbuffer rec: key checks (VS, context buffers, PS slots of the read textures, inconclusive cases)");
}

// ---------------------------------------------------------------------------
// Jobs from fake DCS memory
// ---------------------------------------------------------------------------
bool IsCandShader(World& w, int i) {
  if (w.kind[i] != 0 || i == kPass2Item) return false;
  const int s = World::ShaderOfMat(w.MatOf(i));
  return s == 0 || s == 3;
}

void JobTests() {
  NgBuildPin pin;  // fake materials laid out for 2.9.31 (no real-install build leaks in)
  World* w = new World;
  w->Init();
  Tables t;
  AllocTables(t);
  TexTable tt;
  AllocTex(tt, 256);
  FakeView views[kTex], pages[kPages];
  for (int k = 0; k < kTex; ++k) w->SetView(k, &views[k]);
  for (int p = 0; p < kPages; ++p) w->SetPageSrv(p, &pages[p]);
  PubAll(t, *w);
  FillTex(tt, *w);
  Job* j = NewJob();
  InitJob(*j, *w, t, tt);
  bool built = BuildJob(*j) == kBuildOk;
  // Reasons: shaders 1 and 2 are drawn by DCS (a pass-2 item, an item that
  // inherits Diffuse); material 5 has the pass-2 item; foreign renderables;
  // runs below the island.
  bool reasons = built && j->n == kN;
  uint32_t sum = 0;
  for (int r = 0; r < kReasons; ++r) sum += j->reasons[r];
  reasons = reasons && sum == kN;
  for (int i = 0; i < kN && reasons; ++i) {
    const Item& it = j->items[i];
    if (w->kind[i]) {
      reasons = it.reason == kRNotModel;
      continue;
    }
    const int m = w->MatOf(i), s = World::ShaderOfMat(m);
    if (i == kPass2Item)
      reasons = it.reason == kRPass;
    else if (m == 5)
      reasons = it.reason == kRMatExcluded;
    else if (s == 1 || s == 2)
      reasons = it.reason == kRUnclean;
    else
      reasons = it.reason == kRecorded || it.reason == kRIsland || it.reason == kRSegments;
    if (!reasons) printf("     item %d (material %d): reason %d\n", i, m, it.reason);
  }
  bool runs = j->segCount > 0 && j->segCount <= kMaxSegments;
  uint32_t rec = 0;
  for (uint32_t k = 0; k < j->segCount && runs; ++k) {
    const Seg& s = j->segs[k];
    runs = s.end - s.first >= kDefaultIsland && s.draws == s.end - s.first;
    for (uint32_t i = s.first; i < s.end && runs; ++i) runs = j->items[i].seg == k && IsCandShader(*w, static_cast<int>(i));
    rec += s.draws;
  }
  runs = runs && rec == j->reasons[kRecorded] && rec == j->recorded;
  Check(reasons && runs, "gbuffer rec job: per-item reasons (unclean shaders, other-pass material, islands) and segments");
  // DCS's loop: [front, residual items in order, one exec entry at each segment's first item].
  bool list = j->swapList[0] == &g_front;
  size_t p = 1;
  for (int i = 0; i < kN && list; ++i) {
    const Item& it = j->items[i];
    if (it.seg == kNoSeg)
      list = j->swapList[p++] == w->rend[i];
    else if (static_cast<uint32_t>(i) == j->segs[it.seg].first)
      list = j->swapList[p++] == &g_exec[it.seg];
  }
  Check(list && p == j->swapCount, "gbuffer rec job: the caster list keeps the vector order around the exec entries");
  // CB windows equal what DCS's own writes upload, draw by draw in stock order.
  bool win = true;
  for (int i = 0; i < kN && win; ++i) {
    if (w->kind[i]) continue;
    uint8_t dcs[kCbLen];
    w->DcsWrites(i, dcs, &tt);
    const Item& it = j->items[i];
    if (it.seg == kNoSeg) continue;
    alignas(16) uint8_t ours[kCbLen];
    BuildWindow(*j, j->cands[it.cand], ours);
    win = memcmp(ours, dcs, kCbLen) == 0;
    if (!win) printf("     item %d: CB window differs\n", i);
  }
  Check(win, "gbuffer rec job: each CB window equals the bytes DCS uploads (pso, animated property, matrix, ratios)");
  // Stock end state (every draw by DCS, done above) vs our run: residual
  // draws by DCS, then the restore for the executed segments.
  uint8_t stockMat[kMats][0x300];
  memcpy(stockMat, w->mat, sizeof(stockMat));
  void* stockVar[kShaders][kRecs];
  for (int s = 0; s < kShaders; ++s)
    for (int h = 0; h < kRecs; ++h) stockVar[s][h] = w->vars[s][h].value;
  memcpy(w->mat, w->matInit, sizeof(w->mat));
  for (auto& row : w->vars)
    for (FakeVar& v : row) v.value = nullptr;
  for (int i = 0; i < kN; ++i) {
    if (w->kind[i] || j->items[i].seg != kNoSeg) continue;
    uint8_t dcs[kCbLen];
    w->DcsWrites(i, dcs, &tt);
  }
  *reinterpret_cast<uint64_t*>(w->globalsObj + 0x1e8) = 0;
  uint8_t executed[kMaxSegments];
  memset(executed, 1, sizeof(executed));
  g_setRes.clear();
  const bool restored = RestoreGuarded(*j, executed);
  bool end = restored && memcmp(stockMat, w->mat, sizeof(stockMat)) == 0;
  for (int s = 0; s < kShaders && end; ++s)
    for (int h = 0; h < kRecs && end; ++h) end = w->vars[s][h].value == stockVar[s][h];
  uint64_t tris = 0;
  for (int i = 0; i < kN; ++i)
    if (j->items[i].seg != kNoSeg) tris += *reinterpret_cast<uint64_t*>(w->rend[i] + 0x78);
  end = end && *reinterpret_cast<uint64_t*>(w->globalsObj + 0x1e8) == tris && !g_setRes.empty();
  Check(end, "gbuffer rec job: residual draws + restore leave the materials, FX variables and triangle count as stock");
  // segs[0] exists only when the job built a segment: a job that recorded nothing (the per-item check above
  // failed) must fail here, not read a stale segment.
  if (j->segCount == 0) {
    Check(false, "gbuffer rec job: exec checks, streaming replay and stock fallback need a segment (none built)");
  } else {
    // Exec checks: overrides may differ, a guarded dword may not; textures,
    // versions and pages are compared.
    const Seg& s0 = j->segs[0];
    bool chk = CheckSegmentRaw(*j, s0) == kSExecuted;
    uint8_t* m0 = j->mats[j->segMats[s0.matFirst]].mat;
    m0[kCbOff + kMatrixCb] ^= 1;  // an override
    chk = chk && CheckSegmentRaw(*j, s0) == kSExecuted;
    m0[kCbOff + kMatrixCb] ^= 1;
    m0[kCbOff + 0x10] ^= 1;  // a resident dword the key reads
    chk = chk && CheckSegmentRaw(*j, s0) == kSGuard;
    m0[kCbOff + 0x10] ^= 1;
    const TexEntry* e0 = j->segEnts[s0.entFirst];
    const_cast<TexEntry*>(e0)->version.fetch_add(1);
    chk = chk && CheckSegmentRaw(*j, s0) == kSTexture;
    const_cast<TexEntry*>(e0)->version.fetch_sub(1);
    FakeView other;
    void* vsave = *reinterpret_cast<void**>(w->texViews[(e0->tex - w->tex[0]) / 0x700] + 0x10);
    w->SetView(static_cast<int>((e0->tex - w->tex[0]) / 0x700), &other);
    chk = chk && CheckSegmentRaw(*j, s0) == kSTexture && e0->dirty.load() == 1;
    w->SetView(static_cast<int>((e0->tex - w->tex[0]) / 0x700), vsave);
    const_cast<TexEntry*>(e0)->dirty.store(0);
    chk = chk && CheckSegmentRaw(*j, s0) == kSExecuted;
    void* psave = *reinterpret_cast<void**>(w->gpuBuf[j->segPages[s0.pageFirst].page] + 0x30);
    w->SetPageSrv(static_cast<int>(j->segPages[s0.pageFirst].page), &other);
    chk = chk && CheckSegmentRaw(*j, s0) == kSPage;
    w->SetPageSrv(static_cast<int>(j->segPages[s0.pageFirst].page), psave);
    Check(chk, "gbuffer rec job: exec checks (overrides ignored; guard, texture, version and page changes caught)");
    // Streaming replay: one request per (texture, size) of the segment's draws.
    g_vt23.clear();
    uint32_t replays = 0;
    ReplayAndCheckGuarded(*j, s0, &replays);
    std::set<std::pair<void*, uint64_t>> want;
    for (uint32_t c = s0.candFirst; c < s0.candEnd; ++c) {
      const Cand& cd = j->cands[c];
      for (uint32_t q = 0; q < cd.setCount; ++q) want.insert({SetsOf(*j, cd)[q].tex, SetsOf(*j, cd)[q].size});
    }
    bool rep = replays == want.size() && g_vt23.size() == want.size();
    for (auto& kv : g_vt23) rep = rep && kv.second == 1 && want.count(kv.first);
    Check(rep, "gbuffer rec job: the streaming replay makes one request per (texture, size), unread textures included");
    // Stock fallback of a segment: DCS's vt[1] of its items, in order.
    g_vt1Calls.clear();
    DrawSegmentStock(*j, 0, nullptr);
    bool order = g_vt1Calls.size() == s0.draws;
    for (size_t k = 0; k < g_vt1Calls.size() && order; ++k) order = g_vt1Calls[k] == w->rend[s0.first + k];
    Check(order, "gbuffer rec job: a segment drawn stock calls its items' vt[1] in vector order");
  }
  // Missing pieces: reads, key, mesh, texture; blend scope; verify stride; island 1.
  {
    Tables t2;
    AllocTables(t2);
    PubKey(t2, *w, 0);
    PubKey(t2, *w, 3);
    PubReads(t2, *w, 0);  // shader 3's reads unknown
    for (int m = 0; m < kMeshes; ++m)
      if (m != 2) PubMesh(t2, *w, 0, m);  // mesh 2 of shader 0 not probed
    TexTable t3;
    AllocTex(t3, 256);
    FillTex(t3, *w, 4);  // texture 4 (a Normal) not in the table
    InitJob(*j, *w, t2, t3);
    BuildJob(*j);
    bool miss = j->missCount == 1 && j->misses[0].tex == w->tex[4];
    bool readWant = false;
    for (uint32_t k = 0; k < j->readWantCount; ++k) readWant |= j->readWants[k].shader == w->shader[3];
    bool ok = miss && readWant && j->wantCount > 0;
    int wanted = 0;
    for (int i = 0; i < kN && ok; ++i) {
      if (!IsCandShader(*w, i)) continue;
      const int s = World::ShaderOfMat(w->MatOf(i));
      const uint8_t r = j->items[i].reason;
      if (s == 3)
        ok = r == kRUnclean;
      else if (World::MeshOf(i) == 2)
        ok = r == kRMeshPending;
      else if (World::NormalOf(i) == 4)
        ok = r == kRTexMiss;
      wanted += j->items[i].want;
    }
    ok = ok && wanted == 1;  // one probe request for (shader 0, mesh 2)
    Check(ok, "gbuffer rec job: unknown reads (shader unclean, reads requested), unprobed mesh (one probe request), "
              "texture miss (requested once)");
    // The miss is built after the pass (maintenance), then found.
    MaintainTex(t3, w->env.tex, *j, 5);
    Check(TexFind(t3, w->tex[4], 0, kRecType) && TexFind(t3, w->tex[4], 0, kRecType)->usable,
          "gbuffer rec job: the render thread builds the missed texture entries after the pass");
    FreeTex(t3);
    FreeTables(t2);
    // A2C out of scope; the verify stride; island 1 and the segment limit.
    InitJob(*j, *w, t, tt);
    j->scope = 1u << 2;
    BuildJob(*j);
    bool a2c = true;
    for (int i = 0; i < kN && a2c; ++i)
      if (IsCandShader(*w, i) && World::ShaderOfMat(w->MatOf(i)) == 3) a2c = j->items[i].reason == kRBlend;
    Check(a2c, "gbuffer rec job: A2C draws are residual without scope bit 16");
    InitJob(*j, *w, t, tt);
    j->stride = 7;
    BuildJob(*j);
    uint32_t forced = j->reasons[kRForced];
    bool strideOk = forced > 0 && j->segCount == j->maxSeg && j->maxSeg == kDefaultMaxSeg;
    for (uint32_t k = 0; k < j->segCount && strideOk; ++k) strideOk = j->segs[k].end - j->segs[k].first >= 6;
    Check(strideOk, "gbuffer rec job: the verify stride forces every 7th draw residual (island 6, at most 12 segments)");
  }
  // Stage 2 ownship (cockpit_ipd.h, CockpitTrueIpdOwnship=2): a job started with the locked instance's key leaves
  // its items residual (kROwnship) and brackets each run of them in the handed list with the switch entries; every
  // other item keeps its decision unless its run got split below the island; no key: the list is today's.
  {
    InitJob(*j, *w, t, tt);
    j->ownGroup = {nullptr};
    BuildJob(*j);
    std::vector<uint8_t> base(j->n);
    for (size_t i = 0; i < j->n; ++i) base[i] = j->items[i].reason;
    std::vector<void*> baseList(j->swapList, j->swapList + j->swapCount);
    const Seg s0 = j->segs[0];
    // The instance identity is the item's +0x18 (its texture entries' array, one per instance in DCS; one per item
    // in this fixture): the recorded group has the airframe and a separately keyed mounted model.
    const int ownIdx = static_cast<int>(s0.first + 12);
    std::vector<int> own = {ownIdx - 1, ownIdx};
    void* const ownTag = *reinterpret_cast<void**>(w->item[ownIdx] + 0x18);
    static int inE = 0, outE = 0;
    void* const inE0 = g_ownInE;
    void* const outE0 = g_ownOutE;
    g_ownInE = &inE;
    g_ownOutE = &outE;
    InitJob(*j, *w, t, tt);
    j->ownGroup = {ownTag, {*reinterpret_cast<void**>(w->item[ownIdx - 1] + 0x18)}, 1};
    j->ownRec = false;  // 0.5.9: ownship items residual
    const bool built2 = BuildJob(*j) == kBuildOk;
    bool ok = built2 && j->ownItems == own.size() && j->ownRuns == 1;
    std::vector<bool> isOwn(j->n, false);
    for (int i : own) isOwn[i] = true;
    for (size_t i = 0; i < j->n && ok; ++i) {
      const uint8_t r = j->items[i].reason;
      if (isOwn[i])
        ok = r == kROwnship && j->items[i].seg == kNoSeg;
      else
        ok = r == base[i] || r == kRIsland || r == kRSegments || (base[i] == kRIsland && r == kRecorded) ||
             (base[i] == kRSegments && r == kRecorded);
      if (!ok) printf("     (ownship job: item %zu reason %u, before %u, own %d)\n", i, r, base[i], (int)isOwn[i]);
    }
    // The list: between in and out only ownship items; every ownship item between them; balanced.
    bool inside = false;
    int ins = 0, outs = 0;
    size_t ownSeen = 0;
    for (uint32_t k = 0; k < j->swapCount && ok; ++k) {
      void* e = j->swapList[k];
      if (e == &inE) {
        ok = !inside;
        inside = true;
        ++ins;
      } else if (e == &outE) {
        ok = inside;
        inside = false;
        ++outs;
      } else {
        int idx = -1;
        for (int i = 0; i < kN; ++i)
          if (e == w->rend[i]) idx = i;
        const bool o = idx >= 0 && isOwn[idx];
        ok = o == inside;
        ownSeen += o;
      }
    }
    const bool listOk = ok;
    ok = ok && !inside && ins == 1 && outs == 1 && ownSeen == own.size();
    if (!ok)
      printf("     (ownship job: built %d, items %u (want %zu), runs %u, list ok %d, in %d out %d, own seen %zu, "
             "segment 0 %u..%u)\n",
             built2, j->ownItems, own.size(), j->ownRuns, listOk, ins, outs, ownSeen, s0.first, s0.end);
    static int otherTag = 0;
    InitJob(*j, *w, t, tt);
    j->ownGroup = {&otherTag};  // a key with no item of it here: today's list
    j->ownRec = true;
    BuildJob(*j);
    const bool noneSame = j->ownItems == 0 && j->ownRuns == 0 && j->ownRecItems == 0 &&
                          std::vector<void*>(j->swapList, j->swapList + j->swapCount) == baseList;
    Check(ok && noneSame,
          "gbuffer rec job, ownship stage 2 (ownship items residual, 0.5.9): the locked instance's items residual "
          "(kROwnship), each run bracketed by the switch entries in the handed list (balanced, nothing else inside), "
          "the other items' decisions kept (but a run split below the island); with no item of the key here the list "
          "is today's");
    // Recorded ownship segments (the default): a single ownship item is a run below the island: residual (island),
    // still bracketed; nothing else changes from the 0.5.9 build.
    InitJob(*j, *w, t, tt);
    j->ownGroup = {ownTag};
    j->ownRec = true;
    bool oneOk = BuildJob(*j) == kBuildOk && j->ownItems == 1 && j->ownRuns == 1 && j->ownRecItems == 0 &&
                 j->items[ownIdx].reason == kRIsland && j->items[ownIdx].seg == kNoSeg;
    // An ownship run of island + 4 items inside the longest recorded segment: recorded as a segment of its own,
    // bracketed by exactly one switch-in / switch-out around its exec entry; the items before it (5) fall below the
    // island; the rest of the old segment stays recorded when long enough.
    uint32_t longest = 0;
    InitJob(*j, *w, t, tt);
    j->ownGroup = {nullptr};
    BuildJob(*j);
    for (uint32_t k = 1; k < j->segCount; ++k)
      if (j->segs[k].end - j->segs[k].first > j->segs[longest].end - j->segs[longest].first) longest = k;
    const Seg sl = j->segs[longest];
    const uint32_t runN = kDefaultIsland + 4;
    bool segOk = sl.end - sl.first >= runN + 5;
    const uint32_t a = sl.first + 5, b = a + runN;
    std::vector<void*> tag0(j->n);
    for (size_t i = 0; i < j->n; ++i) tag0[i] = *reinterpret_cast<void**>(w->item[i] + 0x18);
    void* const runTag = tag0[a];
    if (segOk)
      for (uint32_t i = a; i < b; ++i) *reinterpret_cast<void**>(w->item[i] + 0x18) = runTag;
    InitJob(*j, *w, t, tt);
    j->ownGroup = {runTag};
    j->ownRec = true;
    segOk = segOk && BuildJob(*j) == kBuildOk && j->ownItems == runN && j->ownRecItems == runN && j->ownRuns == 1;
    const uint8_t ownSeg = segOk ? j->items[a].seg : kNoSeg;
    segOk = segOk && ownSeg != kNoSeg && j->segs[ownSeg].first == a && j->segs[ownSeg].end == b;
    for (uint32_t i = a; i < b && segOk; ++i) segOk = j->items[i].reason == kRecorded && j->items[i].seg == ownSeg;
    for (uint32_t i = sl.first; i < a && segOk; ++i) segOk = j->items[i].reason == kRIsland;
    const bool restRec = sl.end - b >= kDefaultIsland;
    for (uint32_t i = b; i < sl.end && segOk; ++i)
      segOk = restRec ? (j->items[i].reason == kRecorded && j->items[i].seg != ownSeg) : j->items[i].reason == kRIsland;
    int ins2 = 0, outs2 = 0, inside2 = 0;
    bool inner = segOk;
    for (uint32_t k = 0; k < j->swapCount && inner; ++k) {
      void* e = j->swapList[k];
      if (e == &inE) {
        ++ins2;
        inner = !inside2;
        inside2 = 1;
      } else if (e == &outE) {
        ++outs2;
        inner = inside2 == 1 || inside2 == 2;
        inside2 = 0;
      } else if (inside2) {
        inner = inside2 == 1 && e == j->execObj[ownSeg];  // only the ownship segment's exec entry inside
        inside2 = 2;
      }
    }
    segOk = segOk && inner && ins2 == 1 && outs2 == 1 && !inside2;
    if (!segOk || !oneOk)
      printf("     (ownship segment: one-item ok %d; longest segment %u..%u, run %u..%u, seg %u, items %u rec %u runs %u, "
             "in %d out %d)\n",
             oneOk, sl.first, sl.end, a, b, ownSeg, j->ownItems, j->ownRecItems, j->ownRuns, ins2, outs2);
    for (size_t i = 0; i < j->n; ++i) *reinterpret_cast<void**>(w->item[i] + 0x18) = tag0[i];
    j->ownGroup = {nullptr};
    g_ownInE = inE0;
    g_ownOutE = outE0;
    Check(oneOk && segOk,
          "gbuffer rec job, ownship stage 2: the locked instance's run recorded as a segment of its own (exactly its "
          "items), its exec entry alone between one switch-in and one switch-out; the neighbours judged by the island "
          "on their own; a single ownship item below the island stays residual and bracketed");
  }
  // Stage 2's fallback: the request consumed once, the vector handed to the stage-1 swap.
  {
    static int calls = 0;
    calls = 0;
    auto* const fn0 = g_ownSwapFn;
    g_ownSwapFn = [](void** v) -> bool {
      ++calls;
      return v != nullptr;
    };
    void* vec[2] = {nullptr, nullptr};
    const uint64_t f0 = g_own2Fallback.load();
    const uint64_t w0 = g_own2FbWhy[kOwnFbScope].load(), w1 = g_own2FbWhy[kOwnFbStock].load(),
                   w2 = g_own2FbWhy[kOwnFbKey].load();
    t_own2 = true;
    Own2Fallback(vec);
    Own2Fallback(vec);
    const bool fb = calls == 1 && !t_own2 && g_own2Fallback.load() == f0 + 1;
    t_own2 = false;
    Own2Fallback(vec);
    t_own2 = true;
    Own2Fallback(vec, kOwnFbStock);
    t_own2 = true;
    Own2Fallback(vec, kOwnFbKey);
    const bool whyOk = g_own2FbWhy[kOwnFbScope].load() == w0 + 1 && g_own2FbWhy[kOwnFbStock].load() == w1 + 1 &&
                       g_own2FbWhy[kOwnFbKey].load() == w2 + 1 && g_own2Fallback.load() == f0 + 3 && calls == 3;
    g_ownSwapFn = fn0;
    Check(fb && whyOk, "gbuffer rec, ownship stage 2: the fallback hands the vector to stage 1 once per request, "
                       "never without one, counted by cause (outside the recorder's executions, stock anyway, a job "
                       "for another instance)");
  }
  FreeJob(j);
  FreeTex(tt);
  FreeTables(t);
  delete w;
}

// ---------------------------------------------------------------------------
// Device test: the S1 harness and S3 end to end
// ---------------------------------------------------------------------------
constexpr UINT kSize = 64;
constexpr int kTargets = 6;

struct Dev {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* imm = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11VertexShader* vsOther = nullptr;
  ID3D11VertexShader* vsDecal = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11PixelShader* psA2c = nullptr;
  ID3D11PixelShader* psDecal = nullptr;
  ID3D11PixelShader* psOther = nullptr;
  ID3D11InputLayout* il = nullptr;
  ID3D11DepthStencilState* dss[3] = {};  // stencil refs 3 (shader 0), 5 (shader 3), 7 (shaders 1, 2)
  ID3D11DepthStencilState* dssDecal = nullptr;
  ID3D11BlendState* bsNone = nullptr;
  ID3D11BlendState* bsA2c = nullptr;
  ID3D11BlendState* bsDecal = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  ID3D11SamplerState* samp = nullptr;
  ID3D11SamplerState* pool = nullptr;  // the pass's pool sampler at s5
  ID3D11Buffer* b6 = nullptr;
  ID3D11Buffer* b7 = nullptr;
  ID3D11Buffer* ours[2][2] = {};  // VS/PS copies of b6, b7
  ID3D11Buffer* matCb[kMats] = {};
  ID3D11Buffer* page[kPages] = {};
  ID3D11ShaderResourceView* pageSrv[kPages] = {};
  ID3D11Buffer* vb[kMeshes] = {};
  ID3D11Buffer* ib[kMeshes] = {};
  ID3D11Buffer* otherVb = nullptr;
  ID3D11Texture2D* texRes[kTex] = {};
  ID3D11ShaderResourceView* texSrv[kTex] = {};
  ID3D11Texture2D* rt = nullptr;
  ID3D11RenderTargetView* rtv[kTargets] = {};
  ID3D11Texture2D* depth = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11Texture2D* rtStage = nullptr;
  ID3D11Texture2D* dsStage = nullptr;
  VsStatic st;
};

template <class T>
void Rel(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

void Destroy(Dev& d) {
  Rel(d.vs), Rel(d.vsOther), Rel(d.vsDecal), Rel(d.ps), Rel(d.psA2c), Rel(d.psDecal), Rel(d.psOther), Rel(d.il);
  for (auto*& p : d.dss) Rel(p);
  Rel(d.dssDecal), Rel(d.bsNone), Rel(d.bsA2c), Rel(d.bsDecal), Rel(d.rs), Rel(d.samp), Rel(d.pool), Rel(d.b6), Rel(d.b7);
  for (auto& row : d.ours)
    for (auto*& p : row) Rel(p);
  for (auto*& p : d.matCb) Rel(p);
  for (auto*& p : d.page) Rel(p);
  for (auto*& p : d.pageSrv) Rel(p);
  for (auto*& p : d.vb) Rel(p);
  for (auto*& p : d.ib) Rel(p);
  Rel(d.otherVb);
  for (auto*& p : d.texRes) Rel(p);
  for (auto*& p : d.texSrv) Rel(p);
  Rel(d.rt);
  for (auto*& p : d.rtv) Rel(p);
  Rel(d.depth), Rel(d.dsv), Rel(d.rtStage), Rel(d.dsStage);
  Rel(d.imm), Rel(d.dev);
}

ID3D11Buffer* MakeBuffer(ID3D11Device* dev, UINT bytes, UINT bind, D3D11_USAGE usage, const void* init, UINT misc = 0,
                         UINT stride = 0) {
  return srtest::MakeBuffer(dev, bytes, bind, usage, init, misc, stride);
}

bool CreateDev(Dev& d, srtest::Compiler& c, World& w, bool* warp) {
  const D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
  *warp = false;
  if (srtest::g_forceWarp || FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, want, 2,
                                                      D3D11_SDK_VERSION, &d.dev, nullptr, &d.imm))) {
    *warp = true;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, want, 2, D3D11_SDK_VERSION, &d.dev, nullptr,
                                 &d.imm)))
      return false;
  }
  auto build = [&](const char* entry, const char* target) { return c.Build(kGbHlsl, sizeof(kGbHlsl) - 1, entry, target, nullptr); };
  ID3DBlob* b = build("vs", "vs_5_0");
  if (!b) return false;
  d.dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &d.vs);
  const D3D11_INPUT_ELEMENT_DESC el[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}};
  d.dev->CreateInputLayout(el, 1, b->GetBufferPointer(), b->GetBufferSize(), &d.il);
  const char* why = AnalyseGbVs(c.reflect, b->GetBufferPointer(), b->GetBufferSize(), "def_uniforms", d.st);
  b->Release();
  if (why) return false;
  struct {
    const char* e;
    ID3D11PixelShader** out;
  } pss[] = {{"ps", &d.ps}, {"psA2c", &d.psA2c}, {"psDecal", &d.psDecal}, {"psOther", &d.psOther}};
  for (auto& p : pss) {
    if (!(b = build(p.e, "ps_5_0"))) return false;
    d.dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, p.out);
    b->Release();
  }
  if (!(b = build("vsOther", "vs_5_0"))) return false;
  d.dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &d.vsOther);
  b->Release();
  if (!(b = build("vsDecal", "vs_5_0"))) return false;
  d.dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &d.vsDecal);
  b->Release();
  D3D11_DEPTH_STENCIL_DESC dd = {};
  dd.DepthEnable = TRUE;
  dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
  dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
  dd.StencilEnable = TRUE;
  dd.StencilReadMask = dd.StencilWriteMask = 0xff;
  dd.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
  dd.BackFace = dd.FrontFace;
  for (auto*& p : d.dss) d.dev->CreateDepthStencilState(&dd, &p);
  dd.DepthEnable = FALSE;  // decals blend wherever they cover: their order against the model draws matters
  dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
  dd.StencilEnable = FALSE;
  d.dev->CreateDepthStencilState(&dd, &d.dssDecal);
  D3D11_BLEND_DESC bd = {};
  bd.IndependentBlendEnable = TRUE;
  for (int k = 0; k < kTargets; ++k) bd.RenderTarget[k].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
  d.dev->CreateBlendState(&bd, &d.bsNone);
  bd.AlphaToCoverageEnable = TRUE;
  d.dev->CreateBlendState(&bd, &d.bsA2c);
  D3D11_BLEND_DESC bdec = {};
  bdec.IndependentBlendEnable = TRUE;
  bdec.RenderTarget[0] = {TRUE,
                          D3D11_BLEND_SRC_ALPHA,
                          D3D11_BLEND_INV_SRC_ALPHA,
                          D3D11_BLEND_OP_ADD,
                          D3D11_BLEND_ONE,
                          D3D11_BLEND_ZERO,
                          D3D11_BLEND_OP_ADD,
                          D3D11_COLOR_WRITE_ENABLE_ALL};
  d.dev->CreateBlendState(&bdec, &d.bsDecal);
  D3D11_RASTERIZER_DESC rd = {};
  rd.FillMode = D3D11_FILL_SOLID;
  rd.CullMode = D3D11_CULL_NONE;
  rd.DepthClipEnable = TRUE;
  d.dev->CreateRasterizerState(&rd, &d.rs);
  D3D11_SAMPLER_DESC sdsc = {};
  sdsc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
  sdsc.AddressU = sdsc.AddressV = sdsc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
  sdsc.MaxLOD = D3D11_FLOAT32_MAX;
  d.dev->CreateSamplerState(&sdsc, &d.samp);
  sdsc.AddressU = sdsc.AddressV = sdsc.AddressW = D3D11_TEXTURE_ADDRESS_MIRROR;
  d.dev->CreateSamplerState(&sdsc, &d.pool);
  const float b6[64] = {0.25f, 0.5f, 0.75f, 1.0f};
  const float b7[64] = {0.9f, 1.3f, 0, 0};
  d.b6 = MakeBuffer(d.dev, sizeof(b6), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DEFAULT, b6);
  d.b7 = MakeBuffer(d.dev, sizeof(b7), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DEFAULT, b7);
  for (auto& row : d.ours)
    for (auto*& p : row) p = MakeBuffer(d.dev, sizeof(b6), D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DEFAULT, nullptr);
  for (auto*& p : d.matCb) p = MakeBuffer(d.dev, kCbLen, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, nullptr);
  uint32_t rng = 99;
  auto rnd = [&](float a, float bb) {
    rng = rng * 1664525u + 1013904223u;
    return a + (bb - a) * static_cast<float>(rng >> 8) / 16777216.0f;
  };
  for (int p = 0; p < kPages; ++p) {
    std::vector<float> pos(kPerPage * 4);
    for (int k = 0; k < kPerPage; ++k) {
      pos[k * 4 + 0] = rnd(-0.8f, 0.8f);
      pos[k * 4 + 1] = rnd(-0.8f, 0.8f);
      pos[k * 4 + 2] = rnd(0.2f, 0.8f);
      pos[k * 4 + 3] = rnd(0.6f, 1.6f);
    }
    d.page[p] = MakeBuffer(d.dev, kPerPage * 16, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_DEFAULT, pos.data(),
                           D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = DXGI_FORMAT_UNKNOWN;
    sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    sd.Buffer.NumElements = kPerPage;
    if (d.page[p]) d.dev->CreateShaderResourceView(d.page[p], &sd, &d.pageSrv[p]);
    w.SetPageSrv(p, d.pageSrv[p]);
  }
  for (int m = 0; m < kMeshes; ++m) {
    const int verts = 12;
    std::vector<float> v(verts * 3);
    for (float& x : v) x = rnd(-0.25f, 0.25f);
    d.vb[m] = MakeBuffer(d.dev, verts * 12, D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_DEFAULT, v.data());
    const uint32_t n = 3 * w.tris[m];
    std::vector<uint32_t> i32(n);
    std::vector<uint16_t> i16(n);
    for (uint32_t k = 0; k < n; ++k) i32[k] = i16[k] = static_cast<uint16_t>(rnd(0, verts - 0.01f));
    const bool r32 = (m & 1) != 0;
    d.ib[m] = MakeBuffer(d.dev, n * (r32 ? 4 : 2), D3D11_BIND_INDEX_BUFFER, D3D11_USAGE_DEFAULT,
                         r32 ? static_cast<const void*>(i32.data()) : static_cast<const void*>(i16.data()));
    w.SetMeshBuffers(m, d.ib[m], d.vb[m]);
  }
  const float quad[] = {-0.5f, -0.5f, 0, 0.5f, -0.5f, 0, -0.5f, 0.5f, 0, 0.5f, -0.5f, 0, 0.5f, 0.5f, 0, -0.5f, 0.5f, 0};
  d.otherVb = MakeBuffer(d.dev, sizeof(quad), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_DEFAULT, quad);
  for (int t = 0; t < kTex; ++t) {
    uint32_t px[8 * 8];
    for (uint32_t& v : px) v = static_cast<uint32_t>(rnd(0, 1) * 0xffffff) | (static_cast<uint32_t>(rnd(0, 255)) << 24);
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = td.Height = 8;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = {px, 8 * 4, 0};
    d.dev->CreateTexture2D(&td, &sd, &d.texRes[t]);
    if (d.texRes[t]) d.dev->CreateShaderResourceView(d.texRes[t], nullptr, &d.texSrv[t]);
    w.SetView(t, d.texSrv[t]);
  }
  D3D11_TEXTURE2D_DESC td = {};
  td.Width = td.Height = kSize;
  td.MipLevels = 1;
  td.ArraySize = kTargets;
  td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_DEFAULT;
  td.BindFlags = D3D11_BIND_RENDER_TARGET;
  d.dev->CreateTexture2D(&td, nullptr, &d.rt);
  for (int k = 0; k < kTargets && d.rt; ++k) {
    D3D11_RENDER_TARGET_VIEW_DESC rv = {};
    rv.Format = td.Format;
    rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
    rv.Texture2DArray.FirstArraySlice = k;
    rv.Texture2DArray.ArraySize = 1;
    d.dev->CreateRenderTargetView(d.rt, &rv, &d.rtv[k]);
  }
  td.Usage = D3D11_USAGE_STAGING;
  td.BindFlags = 0;
  td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  d.dev->CreateTexture2D(&td, nullptr, &d.rtStage);
  D3D11_TEXTURE2D_DESC dsd = {};
  dsd.Width = dsd.Height = kSize;
  dsd.MipLevels = dsd.ArraySize = 1;
  dsd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
  dsd.SampleDesc.Count = 1;
  dsd.Usage = D3D11_USAGE_DEFAULT;
  dsd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
  d.dev->CreateTexture2D(&dsd, nullptr, &d.depth);
  if (d.depth) d.dev->CreateDepthStencilView(d.depth, nullptr, &d.dsv);
  dsd.Usage = D3D11_USAGE_STAGING;
  dsd.BindFlags = 0;
  dsd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  d.dev->CreateTexture2D(&dsd, nullptr, &d.dsStage);
  bool ok = d.vs && d.vsOther && d.vsDecal && d.ps && d.psA2c && d.psDecal && d.psOther && d.il && d.dssDecal && d.bsNone &&
            d.bsA2c && d.bsDecal && d.rs && d.samp && d.b6 && d.b7 && d.otherVb && d.rt && d.dsv && d.rtStage &&
            d.dsStage;
  for (auto* p : d.dss) ok = ok && p;
  for (auto* p : d.rtv) ok = ok && p;
  for (auto* p : d.texSrv) ok = ok && p;
  for (auto* p : d.pageSrv) ok = ok && p;
  for (auto* p : d.matCb) ok = ok && p;
  for (int m = 0; m < kMeshes; ++m) ok = ok && d.vb[m] && d.ib[m];
  return ok;
}

const D3D11_VIEWPORT kVpFull = {0, 0, static_cast<float>(kSize), static_cast<float>(kSize), 0, 1};

// DCS's G-buffer pass setup: frame buffer (6 RTVs + DSV, viewport), clears,
// the context buffers b6 and b7 on both stages.
void PassSetup(Dev& d) {
  ID3D11DeviceContext* c = d.imm;
  c->ClearState();
  c->OMSetRenderTargets(kTargets, d.rtv, d.dsv);
  c->RSSetViewports(1, &kVpFull);
  const float clr[4] = {0.1f, 0.2f, 0.3f, 0.4f};
  for (auto* r : d.rtv) c->ClearRenderTargetView(r, clr);
  c->ClearDepthStencilView(d.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.0f, 0);
  ID3D11Buffer* ctx[2] = {d.b6, d.b7};
  c->VSSetConstantBuffers(6, 2, ctx);
  c->PSSetConstantBuffers(6, 2, ctx);
  c->VSSetSamplers(5, 1, &d.pool);
  c->PSSetSamplers(5, 1, &d.pool);
}

// What DCS's draw leaves bound for model item i, and the draw.
void DrawDcs(Dev& d, World& w, int i, const TexTable& tt) {
  ID3D11DeviceContext* c = d.imm;
  const int m = w.MatOf(i), s = World::ShaderOfMat(m), k = World::MeshOf(i), p = World::PageOf(i);
  uint8_t bytes[kCbLen];
  w.DcsWrites(i, bytes, &tt);  // the material writes and the FX variable sets
  D3D11_MAPPED_SUBRESOURCE ms;
  if (SUCCEEDED(c->Map(d.matCb[m], 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
    memcpy(ms.pData, bytes, kCbLen);
    c->Unmap(d.matCb[m], 0);
  }
  // Apply: what the variables hold (an unset record keeps an earlier view).
  ID3D11ShaderResourceView* tv[2] = {static_cast<ID3D11ShaderResourceView*>(w.vars[s][0].value),
                                     static_cast<ID3D11ShaderResourceView*>(w.vars[s][1].value)};
  c->PSSetShaderResources(0, 2, tv);
  c->PSSetSamplers(0, 1, &d.samp);
  c->VSSetShader(d.vs, nullptr, 0);
  c->PSSetShader(s == 3 ? d.psA2c : d.ps, nullptr, 0);
  // A cockpit item (gb_rec_cockpit_test.h): normal_cockpit*'s stencil ref 40 (STENCIL_COMPOSITION_COCKPIT).
  c->OMSetDepthStencilState(d.dss[s == 0 ? 0 : s == 3 ? 1 : 2], w.rend[i][0x64] ? 40 : s == 0 ? 3 : s == 3 ? 5 : 7);
  c->OMSetBlendState(s == 3 ? d.bsA2c : d.bsNone, nullptr, 0xffffffff);
  c->RSSetState(d.rs);
  c->IASetInputLayout(d.il);
  const UINT stride = 12, zero = 0;
  c->IASetVertexBuffers(0, 1, &d.vb[k], &stride, &zero);
  c->IASetIndexBuffer(d.ib[k], (k & 1) ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, 0);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  c->VSSetConstantBuffers(2, 1, &d.matCb[m]);
  c->PSSetConstantBuffers(2, 1, &d.matCb[m]);
  ID3D11ShaderResourceView* sb = static_cast<ID3D11ShaderResourceView*>(w.vars[s][kSbRec].value);
  c->VSSetShaderResources(3, 1, &sb);
  (void)p;
  c->DrawIndexed(3 * w.tris[k], 0, 0);
}

// Other renderables (terrain-like, opaque) and decals (blended over what is there).
void DrawOtherKind(Dev& d, int kind) {
  ID3D11DeviceContext* c = d.imm;
  c->VSSetShader(kind == 1 ? d.vsOther : d.vsDecal, nullptr, 0);
  c->PSSetShader(kind == 1 ? d.psOther : d.psDecal, nullptr, 0);
  c->OMSetDepthStencilState(kind == 1 ? d.dss[2] : d.dssDecal, 9);
  c->OMSetBlendState(kind == 1 ? d.bsNone : d.bsDecal, nullptr, 0xffffffff);
  c->RSSetState(d.rs);
  c->IASetInputLayout(d.il);
  const UINT stride = 12, zero = 0;
  c->IASetVertexBuffers(0, 1, &d.otherVb, &stride, &zero);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  c->Draw(6, 0);
}

void DrawItem(Dev& d, World& w, int i, const TexTable& tt) {
  if (w.kind[i])
    DrawOtherKind(d, w.kind[i]);
  else
    DrawDcs(d, w, i, tt);
}

std::vector<uint8_t> ReadTargets(Dev& d) {
  std::vector<uint8_t> out;
  d.imm->CopyResource(d.rtStage, d.rt);
  d.imm->CopyResource(d.dsStage, d.depth);
  for (int k = 0; k <= kTargets; ++k) {
    ID3D11Texture2D* st = k < kTargets ? d.rtStage : d.dsStage;
    const UINT sub = k < kTargets ? static_cast<UINT>(k) : 0;
    const UINT bpp = k < kTargets ? 8 : 4;
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(d.imm->Map(st, sub, D3D11_MAP_READ, 0, &m))) return Check(false, "gb_rec readback: Map"), std::vector<uint8_t>();
    for (UINT y = 0; y < kSize; ++y) {
      const uint8_t* row = static_cast<uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch;
      out.insert(out.end(), row, row + kSize * bpp);
    }
    d.imm->Unmap(st, sub);
  }
  return out;
}

// The probe as the render thread makes it: DCS's draw, the read-back, the
// read sets from the FX variables, the checks and the publish. inconclusive: a read record without a view (another
// draw's history, CheckKey's kInconclusive). Returns ProcessProbe's answer (false: learnt nothing).
bool ProbeOn(Dev& d, World& w, Tables& t, int i, const TexTable& tt, bool inconclusive = false) {
  DrawDcs(d, w, i, tt);
  shrec::Capture c;
  Extra x;
  shrec::CaptureState(d.imm, d.st.cbSlot, d.st.sbSlot, c);
  CaptureExtra(d.imm, x);
  c.draws = 1;
  c.prim = static_cast<int>(shrec::kPrimTriList);
  c.a5 = static_cast<int>(w.tris[World::MeshOf(i)]);
  c.rendererOk = true;
  ProbeIn in;
  in.r = w.rend[i];
  in.item = w.item[i];
  in.mat = w.mat[w.MatOf(i)];
  in.shader = *reinterpret_cast<uint8_t**>(in.mat + 0x30);
  in.tech = w.rend[i][0x64] ? 2 : 1;  // a cockpit item: [mat+0x1e0] (gb_rec_cockpit_test.h)
  in.mesh = w.mesh[World::MeshOf(i)];
  in.page = static_cast<uint32_t>(World::PageOf(i));
  in.effect = *reinterpret_cast<void**>(in.shader + 0x50);
  in.techBegin = *reinterpret_cast<void**>(in.shader + 0xb0);
  Facts f;
  f.dcsVs = d.vs;
  f.pageSrv = PageSrv(w.env, in.page);
  f.meshWhy = shrec::ReadMesh(in.mesh, f.mesh);
  f.passCtx[0][0] = f.passCtx[1][0] = d.b6;
  f.passCtx[0][1] = f.passCtx[1][1] = d.b7;
  f.reads = FindReads(t, in.shader, in.tech, in.effect, in.techBegin);
  if (f.reads) ReadSetsRaw(in, *f.reads, f);
  if (inconclusive) f.readOk = false;
  static void* list[1];
  list[0] = f.mesh.vbObj;
  *reinterpret_cast<void***>(in.shader + 0x1a8) = list;
  *reinterpret_cast<uint64_t*>(in.shader + 0x1b0) = 1;
  *reinterpret_cast<uint32_t*>(in.shader + 0x110) = f.mesh.elems;
  for (uint32_t e = 0; e < f.mesh.elems; ++e)
    *reinterpret_cast<uint32_t*>(in.shader + 0x114 + 4 * e) = srtest::PackDesc(6, 0, 1 + e, 0, false);
  shrec::ReadStreams(in.shader, c);
  const bool learnt = ProcessProbe(t, in, d.st, f, c, x);
  shrec::ReleaseCapture(c);
  ReleaseExtra(x);
  return learnt;
}

// Records job j on the pool's workers 0-2 (lists by piece). parallelRoles:
// stage A on this thread, then the pieces for 3 workers recorded by RecordRole
// on workers 0, 1, 2 at once (deterministic split); else the production path
// (JobMain with HelperMain<1>, HelperMain<2>: the split depends on timing).
struct RoleArg {
  Job* j;
  int role;
  bool ok;
};
bool RoleFn(defrec::Worker& w, void* u) {
  auto* a = static_cast<RoleArg*>(u);
  a->ok = RecordRole(w, *a->j, a->role);
  return false;  // every piece is finished by RecordRole
}
bool RecordOnPool(defrec::Pool& pool, Job& j, std::vector<ID3D11CommandList*>& cls, bool parallelRoles) {
  cls.clear();
  if (parallelRoles) {
    if (BuildJob(j) != kBuildOk || !j.segCount) return false;
    PlanPieces(j, kThreads);
    RoleArg args[kThreads];
    for (int r = 0; r < kThreads; ++r) {
      args[r] = {&j, r, false};
      if (!pool.Submit(r, &RoleFn, &args[r], nullptr)) return false;
    }
    pool.Wait(60000);
    for (int r = 0; r < kThreads; ++r)
      if (!args[r].ok) return false;
  } else {
    j.startState.store(kStartArmed);
    ResetEvent(j.start);
    ResetEvent(j.preGo);
    ResetEvent(j.recGo);
    j.preState.store(kGoWait);
    j.recState.store(kGoWait);
    j.started.store(0);
    j.ready.store(0);
    j.recFail.store(0);
    j.recWorkers = 1;
    j.pieceCount = 0;
    j.helpers = 2;  // as Arm: final before the primary is queued (it signals them only when there are some)
    if (!pool.Submit(1, &HelperMain<1>, &j, nullptr) || !pool.Submit(2, &HelperMain<2>, &j, nullptr) ||
        !pool.Submit(0, &JobMain, &j, nullptr))
      return false;
    if (!StartJob(j, j.vec, false)) return false;
    pool.Wait(60000);
    for (int w = 0; w < 3; ++w)
      if (pool.Busy(w)) return false;
    if (j.result != kBuildOk || !j.segCount || j.recFail.load()) return false;
  }
  for (uint32_t q = 0; q < j.pieceCount; ++q) {
    cls.push_back(j.pieces[q].cl);
    j.pieces[q].cl = nullptr;
  }
  for (auto* l : cls)
    if (!l) return false;
  return !cls.empty();
}

// Stage 2's ownship switch in the device harness: DCS's bound b7 (d.b7) holds the "true eye" bytes while in.
const float kB7Dcs[64] = {0.9f, 1.3f, 0, 0};
const float kB7True[64] = {0.83f, 1.45f, 0, 0};
void OwnSwitchB7(Dev& d, bool in) { d.imm->UpdateSubresource(d.b7, 0, nullptr, in ? kB7True : kB7Dcs, 0, 0); }

// Our pass: DCS's loop over the caster list; each exec entry copies DCS's
// bound b6/b7 into ours and executes its segment (state compared around it);
// stage 2's switch entries (g_ownInE / g_ownOutE) switch DCS's b7.
// late: every segment executed after the whole list (the order control).
bool RunRecorded(Dev& d, World& w, Job& j, const std::vector<ID3D11CommandList*>& cls, const TexTable& tt, bool late,
                 bool* stateSame) {
  PassSetup(d);
  *stateSame = true;
  auto exec = [&](uint32_t k) {
    ID3D11Buffer* now[2][3] = {};
    d.imm->VSGetConstantBuffers(6, 3, now[0]);
    d.imm->PSGetConstantBuffers(6, 3, now[1]);
    for (int s = 0; s < 2; ++s)
      for (int q = 0; q < 2; ++q)
        if (j.ctxBuf[s][q] && now[s][q]) d.imm->CopyResource(j.ctxBuf[s][q], now[s][q]);
    for (auto& row : now)
      for (auto*& p : row) Rel(p);
    defrec::PassState before = {}, after = {};
    defrec::Capture(d.imm, &before);
    if (j.redoState[k].load() == kRedoOk && j.redoCl[k])  // re-recorded during the pass
      d.imm->ExecuteCommandList(j.redoCl[k], TRUE);
    else
      for (uint32_t q = j.segs[k].pieceFirst; q < j.segs[k].pieceEnd; ++q) d.imm->ExecuteCommandList(cls[q], TRUE);
    defrec::Capture(d.imm, &after);
    *stateSame = *stateSame && defrec::Equal(before, after);
    defrec::Release(before);
    defrec::Release(after);
  };
  for (uint32_t e = 1; e < j.swapCount; ++e) {
    void* p = j.swapList[e];
    if (p && (p == g_ownInE || p == g_ownOutE)) {
      OwnSwitchB7(d, p == g_ownInE);
      continue;
    }
    bool isExec = false;
    for (uint32_t k = 0; k < j.segCount; ++k)
      if (p == j.execObj[k]) {
        isExec = true;
        if (!late) exec(k);
      }
    if (isExec) continue;
    int i = 0;
    while (i < kN && w.rend[i] != p) ++i;
    if (i == kN) return false;
    DrawItem(d, w, i, tt);
  }
  if (late)
    for (uint32_t k = 0; k < j.segCount; ++k) exec(k);
  return true;
}

void ResetDcsState(World& w) {
  memcpy(w.mat, w.matInit, sizeof(w.mat));
  for (auto& row : w.vars)
    for (FakeVar& v : row) v.value = nullptr;
}

// [D3D] PayloadLean kPlOneCheck: SegmentEntry itself, with the recorder's own pool, real lists and DCS's drawing as the
// reference. Texture 0's view changes at one moment of the pass; the images must be those of stock drawing with the view
// changed at that segment's first item. With one check a change after the front sends the segment to DCS; kGone: the texture
// cannot be rebuilt either.
enum When { kNever, kFront, kBetween, kReplay, kGone, kWhens };
std::function<void()> g_onReplay;  // run once, by the next streaming request
uint64_t __fastcall ChangingVt23(void* tex, uint64_t size) {
  if (g_onReplay) std::exchange(g_onReplay, nullptr)();
  return FakeVt23(tex, size);
}
template <class Setup>
void OneCheck(Dev& d, World& w, Job& j, defrec::Pool& pool, TexTable& tt, std::vector<ID3D11CommandList*>& cls, const Setup& setup) {
  defrec::PoolConfig pc;
  pc.workers = 3;
  pc.cb.mode = srtest::TestCbMode(d.dev);
  pc.name = "gbuffer rec one check";
  const int slots = std::exchange(g_poolSlots, 1), threads = std::exchange(g_threads, 3);
  ID3D11DeviceContext* const ctx = std::exchange(g_ctx, d.imm);
  static uint8_t renderer[0x2200] = {};
  auto* const rend = std::exchange(shadowbatch::g_rendererObj, reinterpret_cast<std::remove_reference_t<decltype(shadowbatch::g_rendererObj)>>(renderer));
  const uint32_t lean = g_payloadLean.load();
  w.texVt[23] = reinterpret_cast<void*>(&ChangingVt23);
  const bool started = g_pool.Start(d.dev, pc);
  Check(started, "gbuffer rec one check: the recorder's own pool starts");
  TexTable live;
  struct Out {
    std::vector<uint8_t> img;
    uint32_t lists = 0, redone = 0, stock = 0;
    uint64_t streamed = 0;
    bool ok = false;
  };
  uint32_t seg = 1;  // the segment in question: the second one that shows texture 0
  auto change = [&](When when) {
    w.SetView(0, d.texSrv[1]);
    if (when == kGone) *reinterpret_cast<void**>(w.tex[0] + 0x678) = renderer;  // TexBuildRaw: kTw678
  };
  auto run = [&](bool one, When when) {
    Out o;
    setup(0);
    j.splitMin = 16;
    ResetDcsState(w);
    o.ok = RecordOnPool(pool, j, cls, false) && j.segCount > 2;
    if (!o.ok) return o;
    SetPayloadLean(one ? kPlOneCheck : 0);
    PassCtx p;
    p.slot = 0, p.job = &j;
    g_vt23.clear();
    ResetDcsState(w);
    PassSetup(d);
    if (when == kFront) change(when);
    PlanRedo(p, 0, j.segCount);
    for (uint32_t e = 1; e < j.swapCount; ++e) {
      uint32_t k = 0;
      while (k < j.segCount && j.swapList[e] != j.execObj[k]) ++k;
      if (k == j.segCount) {
        int i = 0;
        while (i < kN && w.rend[i] != j.swapList[e]) ++i;
        if (i < kN) DrawItem(d, w, i, live);
        continue;
      }
      if (k == seg && (when == kBetween || when == kGone)) change(when);
      if (k == seg && when == kReplay) g_onReplay = [&] { change(when); };
      const int why = SegmentEntry(p, k);
      g_onReplay = nullptr;
      if (why) {
        ++o.stock;
        for (uint32_t c = j.segs[k].candFirst; c < j.segs[k].candEnd; ++c)
          for (int i = 0; j.cands[c].alive && i < kN; ++i)
            if (w.rend[i] == j.snap[j.cands[c].item]) DrawItem(d, w, i, live);
        continue;
      }
      ID3D11Buffer* now[2][3] = {};
      d.imm->VSGetConstantBuffers(6, 3, now[0]), d.imm->PSGetConstantBuffers(6, 3, now[1]);
      for (int s = 0; s < 2; ++s)
        for (int q = 0; q < 3; ++q) {
          if (j.ctxBuf[s][q] && now[s][q]) d.imm->CopyResource(j.ctxBuf[s][q], now[s][q]);
          Rel(now[s][q]);
        }
      if (j.redoState[k].load() == kRedoOk && j.redoCl[k]) ++o.redone, d.imm->ExecuteCommandList(j.redoCl[k], TRUE);
      else
        for (uint32_t q = j.segs[k].pieceFirst; q < j.segs[k].pieceEnd; ++q) d.imm->ExecuteCommandList(cls[q], TRUE);
      ++o.lists;
    }
    o.img = ReadTargets(d);
    for (const auto& x : g_vt23) o.streamed += static_cast<uint64_t>(x.second);
    g_pool.Wait(60000);
    *reinterpret_cast<void**>(w.tex[0] + 0x678) = nullptr;
    w.SetView(0, d.texSrv[0]);
    for (auto*& l : cls) Rel(l);
    ReleaseSegLists(j);
    ReleaseRedo(j);
    for (auto& st : j.redoState) st.store(kRedoNone);
    FillTex(tt, w);
    return o;
  };
  auto stock = [&](When when) {
    const int at = when == kNever ? -1 : when == kFront ? 0 : seg < j.segCount ? static_cast<int>(j.cands[j.segs[seg].candFirst].item) : -1;
    ResetDcsState(w);
    PassSetup(d);
    for (int i = 0; i < kN; ++i) {
      if (i == at) w.SetView(0, d.texSrv[1]);
      DrawItem(d, w, i, live);
    }
    w.SetView(0, d.texSrv[0]);
    return ReadTargets(d);
  };
  if (started) {
    const Out first = run(false, kNever);
    const std::vector<uint8_t> still = stock(kNever);
    Check(first.ok && first.stock == 0 && first.img == still, "gbuffer rec one check: nothing changes: every segment from its list, as stock");
    const char* const name[kWhens] = {"nothing changes", "before the front", "between two segments", "during the segment's replay", "between two segments, not to be rebuilt"};
    for (int at = 0; at < kWhens; ++at) {
      const When when = static_cast<When>(at);
      const std::vector<uint8_t> ref = stock(when);
      // A worker may miss the wait (2 us a draw): that segment is drawn stock. The picture must be right every time, and one run
      // must have had its lists in time.
      const Out a = run(false, when);
      Out b = run(true, when);
      for (int t = 0; t < 30 && when == kFront && b.stock && b.ok && b.img == ref; ++t) b = run(true, when);
      printf("     one check, %s: lists %u / %u, re-recorded %u / %u, stock %u / %u, streaming requests %llu / %llu\n", name[at], a.lists, b.lists, a.redone, b.redone,
             a.stock, b.stock, a.streamed, b.streamed);
      const bool seen = when == kNever ? ref == still : ref != still;
      const bool path = when == kNever || when == kFront ? b.stock == 0 : b.stock > 0 && b.redone == 0;
      Check(a.ok && b.ok && seen && a.img == ref && b.img == ref && path, (std::string("gbuffer rec one check: a texture changes: ") + name[at] + ": both ways as stock").c_str());
    }
    for (const When when : {kBetween, kReplay}) {  // planted: the only check left is ignored
      const std::vector<uint8_t> ref = stock(when);
      g_gbrecPlant = 5;
      const Out b = run(true, when);
      g_gbrecPlant = 0;
      Check(b.ok && !b.img.empty() && b.img != ref, (std::string("gbuffer rec one check: (planted) its only check ignored, ") + name[when] + ": another picture").c_str());
    }
    g_pool.Stop();
  }
  SetPayloadLean(lean);
  w.texVt[23] = reinterpret_cast<void*>(&FakeVt23);
  shadowbatch::g_rendererObj = rend, g_ctx = ctx, g_poolSlots = slots, g_threads = threads;
}

// Two ways a re-record could leave the pass with another texture than stock. GBREC_FAULT(1) and (2) are the code before the
// fix.
//   1. Between a job and its pass another view's upkeep (MaintainTex itself) wipes the texture table and one of its own
//      textures lands in an entry the job points into. The re-record built that entry's texture.
//   2. A texture changes after segment A was drawn and a later segment B is re-recorded. The variable A wrote last was
//      restored with B's view.
template <class Setup>
void StaleRedo(Dev& d, World& w, Job& j, defrec::Pool& pool, TexTable& tt, std::vector<ID3D11CommandList*>& cls, const Setup& setup) {
  TexTable live;
  auto record = [&] {
    for (auto*& l : cls) Rel(l);
    ReleaseSegLists(j);
    ReleaseRedo(j);
    for (auto& st : j.redoState) st.store(kRedoNone);
    TexWipe(tt);
    FillTex(tt, w);
    setup(0);
    j.splitMin = 16;
    ResetDcsState(w);
    return RecordOnPool(pool, j, cls, false) && j.segCount > 1;
  };
  auto redo = [&] {  // every queued segment, as PumpRedo does it
    uint32_t done = 0;
    for (uint32_t k = 0; k < j.segCount; ++k) {
      if (j.redoState[k].load() != kRedoWant) continue;
      j.redoArg[k] = {&j, static_cast<uint8_t>(k), 0};
      j.redoState[k].store(kRedoRun);
      for (int t = 0; t < 6000 && !pool.Submit(0, &RedoMain, &j.redoArg[k], nullptr); ++t) Sleep(10);
      pool.Wait(60000);
      done += j.redoState[k].load() == kRedoOk && j.redoCl[k];
    }
    return done;
  };
  // The pass with the recorder's own last check: its list, or DCS's draws.
  auto pass = [&](uint32_t* lists) {
    *lists = 0;
    ResetDcsState(w);
    PassSetup(d);
    for (uint32_t e = 1; e < j.swapCount; ++e) {
      uint32_t k = 0;
      while (k < j.segCount && j.swapList[e] != j.execObj[k]) ++k;
      if (k == j.segCount) {
        for (int i = 0; i < kN; ++i)
          if (w.rend[i] == j.swapList[e]) DrawItem(d, w, i, live);
        continue;
      }
      uint32_t n = 0;
      if (ReplayAndCheckGuarded(j, j.segs[k], &n)) {
        for (uint32_t c = j.segs[k].candFirst; c < j.segs[k].candEnd; ++c)
          for (int i = 0; j.cands[c].alive && i < kN; ++i)
            if (w.rend[i] == j.snap[j.cands[c].item]) DrawItem(d, w, i, live);
        continue;
      }
      ++*lists;
      ID3D11Buffer* now[2][3] = {};
      d.imm->VSGetConstantBuffers(6, 3, now[0]), d.imm->PSGetConstantBuffers(6, 3, now[1]);
      for (int s = 0; s < 2; ++s)
        for (int q = 0; q < 3; ++q) {
          if (j.ctxBuf[s][q] && now[s][q]) d.imm->CopyResource(j.ctxBuf[s][q], now[s][q]);
          Rel(now[s][q]);
        }
      if (j.redoState[k].load() == kRedoOk && j.redoCl[k]) d.imm->ExecuteCommandList(j.redoCl[k], TRUE);
      else
        for (uint32_t q = j.segs[k].pieceFirst; q < j.segs[k].pieceEnd; ++q) d.imm->ExecuteCommandList(cls[q], TRUE);
    }
    return ReadTargets(d);
  };
  ResetDcsState(w);
  PassSetup(d);
  for (int i = 0; i < kN; ++i) DrawItem(d, w, i, live);
  const std::vector<uint8_t> ref = ReadTargets(d);

  // 1. Another view's new texture: texture 1's look, at an address whose place in the table is texture 0's (or nobody's).
  const size_t kBlobs = 8192;
  std::vector<uint8_t> blobs(kBlobs * 0x700);
  Job* other = NewJob();
  struct R {
    bool ok;
    uint32_t redone, lists;
    std::vector<uint8_t> img;
  };
  auto wiped = [&](bool onto, int plant) {
    R r{};
    if (!record()) return r;
    const TexEntry* const e0 = TexFind(tt, w.tex[0], 0, kRecType);
    const size_t at = static_cast<size_t>(e0 - tt.e);
    uint8_t* q = nullptr;
    for (size_t b = 0; b < kBlobs && !q; ++b) {
      const size_t h = TexHash(&blobs[b * 0x700], 0, kRecType) & (tt.size - 1);
      if (onto ? h == at : tt.e[h].slot.load() == kTeEmpty) q = &blobs[b * 0x700];
    }
    if (!q) return r;
    memcpy(q, w.tex[1], 0x700);
    other->missCount = 1, other->refreshCount = other->entCount = 0;
    other->misses[0] = {q, 0, kRecType};
    tt.tomb = tt.size * 3 / 4;  // a long session's evictions
    const uint64_t wipes = tt.wipes;
    MaintainTex(tt, w.env.tex, *other, 9);
    r.ok = tt.wipes == wipes + 1 && (e0->tex == q) == onto;
    Stat st;
    g_gbrecPlant = plant;
    r.ok = PlanSegsGuarded(j, 0, j.segCount, false, st) && r.ok;
    g_gbrecPlant = 0;
    r.redone = redo();
    r.img = pass(&r.lists);
    return r;
  };
  const R old = wiped(true, 1), now = wiped(true, 0), free = wiped(false, 0);
  size_t wrong = 0;
  for (size_t k = 0; k < old.img.size() && k < ref.size(); ++k) wrong += old.img[k] != ref[k];
  printf("     table wiped, entry taken: before the fix %u segments re-recorded, %u lists pass the last check, %zu bytes differ; now %u / %u; entry free: %u / %u\n", old.redone, old.lists,
         wrong, now.redone, now.lists, free.redone, free.lists);
  Check(old.ok && old.redone > 0 && old.lists > 0 && wrong > 0, "gbuffer rec stale redo: (planted) the table wiped, another texture in the entry: the re-record draws that one and the last check passes");
  Check(now.ok && now.img == ref, "gbuffer rec stale redo: the table wiped, another texture in the entry: as stock");
  Check(free.ok && free.redone > 0 && free.lists > 0 && free.img == ref, "gbuffer rec stale redo: the table wiped, the entry free: still re-recorded, as stock");
  FreeJob(other);

  // 2. The variables after the pass. A's are drawn and written before the change. The A2C shader's last items get an opaque
  // material, so that its last writer is in an earlier segment.
  bool found = false;
  std::vector<std::pair<int, uint8_t*>> was;
  for (int i = 220; i < kN; ++i)
    if (World::ShaderOfMat(w.MatOf(i)) == 3) {
      auto*& m = *reinterpret_cast<uint8_t**>(w.item[i] + 0x10);
      was.push_back({i, m}), m = w.mat[0];
    }
  for (int t = 0; t < kTex && !found; ++t) {
    if (!record()) break;
    uint8_t executed[kMaxSegments];
    memset(executed, 1, sizeof(executed));
    auto values = [&] {
      std::vector<void*> v;
      RestoreGuarded(j, executed);
      for (uint32_t k = 0; k < j.varRestCount; ++k) v.push_back(reinterpret_cast<FakeVar*>(j.varRest[k].var)->value);
      return v;
    };
    const std::vector<void*> v0 = values();
    auto uses = [&](uint32_t k) {
      for (uint32_t q = j.segs[k].entFirst; q < j.segs[k].entEnd; ++q)
        if (j.segEnts[q]->tex == w.tex[t]) return true;
      return false;
    };
    uint32_t b = 0;
    for (uint32_t k = 0; k < j.varRestCount; ++k)
      if (j.varRest[k].set && j.varRest[k].set->tex == w.tex[t])
        for (uint32_t s = j.varRest[k].seg + 1u; s < j.segCount && !b; ++s)
          if (uses(s)) b = s;
    if (!b) continue;
    found = true;
    w.SetView(t, d.texSrv[(t + 1) % kTex]);
    Stat st;
    const bool planned = PlanSegsGuarded(j, b, j.segCount, false, st) && j.redoState[b].load() == kRedoWant;
    g_gbrecPlant = 2;
    const std::vector<void*> vOld = values();
    g_gbrecPlant = 0;
    const std::vector<void*> vNow = values();
    Stat st2;
    PlanSegsGuarded(j, 0, b, false, st2);  // the earlier ones re-recorded too: now theirs are the new view
    const std::vector<void*> vAll = values();
    size_t oldBad = 0, nowBad = 0, fresh = 0, freshOk = 0;
    for (uint32_t k = 0; k < j.varRestCount; ++k) {
      const VarRestore& vr = j.varRest[k];
      if (vr.seg < b) oldBad += vOld[k] != v0[k], nowBad += vNow[k] != v0[k];
      if (vr.set && vr.set->tex == w.tex[t]) ++fresh, freshOk += vAll[k] == d.texSrv[(t + 1) % kTex];
    }
    printf("     texture %d changes before segment %u of %u: variables of earlier segments wrong before the fix %zu, now %zu; of re-recorded ones %zu of %zu new\n", t, b, j.segCount, oldBad, nowBad,
           freshOk, fresh);
    Check(planned && oldBad > 0, "gbuffer rec stale redo: (planted) an earlier segment's variable restored with a later segment's new view");
    Check(nowBad == 0 && fresh > 0 && freshOk == fresh, "gbuffer rec stale redo: each variable gets the view its own segment drew with");
    w.SetView(t, d.texSrv[t]);
  }
  for (auto& [i, m] : was) *reinterpret_cast<uint8_t**>(w.item[i] + 0x10) = m;
  Check(found, "gbuffer rec stale redo: a texture shared by a variable's last segment and a later one");
  for (auto*& l : cls) Rel(l);
  ReleaseSegLists(j);
  ReleaseRedo(j);
  for (auto& st : j.redoState) st.store(kRedoNone);
  TexWipe(tt);
  FillTex(tt, w);
}

// Issue #3 replay: the first access violation while armed bumps the frame-heap generation before the frame-based
// handlers run (DCS's reset_memory landing between RecordRange's check and its read).
std::atomic<int> g_raceResetArmed{0};
LONG CALLBACK RaceResetVeh(EXCEPTION_POINTERS* ep) {
  if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && g_raceResetArmed.exchange(0))
    g_frameHeapGen.fetch_add(1);
  return EXCEPTION_CONTINUE_SEARCH;
}

void DeviceTests(srtest::Compiler& comp) {
  NgBuildPin pin;  // fake materials laid out for 2.9.31 (no real-install build leaks in)
  World* w = new World;
  w->Init();
  Dev d;
  bool warp = false;
  if (!CreateDev(d, comp, *w, &warp)) {
    Check(false, "gbuffer rec device: test objects");
    Destroy(d);
    delete w;
    return;
  }
  printf("     gbuffer rec device test on %s\n", warp ? "WARP" : "the hardware device");
  Tables t;
  AllocTables(t);
  TexTable tt;
  AllocTex(tt, 256);
  FillTex(tt, *w);
  for (int s = 0; s < kShaders; ++s) PubReads(t, *w, s);
  // Stock: DCS draws every item in vector order.
  ResetDcsState(*w);
  PassSetup(d);
  for (int i = 0; i < kN; ++i) DrawItem(d, *w, i, tt);
  const std::vector<uint8_t> ref = ReadTargets(d);
  // Probes: the first item of every (shader, mesh), in a pass of their own.
  ResetDcsState(*w);
  PassSetup(d);
  std::set<std::pair<int, int>> probed;
  for (int i = 0; i < kN; ++i)
    if (IsCandShader(*w, i) && probed.insert({World::ShaderOfMat(w->MatOf(i)), World::MeshOf(i)}).second)
      ProbeOn(d, *w, t, i, tt);
  const GbKey* k0 = FindKey(t, w->shader[0], 1, 0, *reinterpret_cast<void**>(w->shader[0] + 0x50),
                            *reinterpret_cast<void**>(w->shader[0] + 0xb0));
  const GbKey* k3 = FindKey(t, w->shader[3], 1, 0, *reinterpret_cast<void**>(w->shader[3] + 0x50),
                            *reinterpret_cast<void**>(w->shader[3] + 0xb0));
  Check(k0 && k3 && k0->state.load() > 0 && k3->state.load() > 0 && k0->vs == d.vs && k0->ps == d.ps &&
            k3->ps == d.psA2c && k0->stencilRef == 3 && k3->stencilRef == 5 && k3->bs == d.bsA2c &&
            k0->psTexCount == 2 && k0->psCbMask == (1u << 2) && k0->psCtxMask == ((1u << 6) | (1u << 7)) &&
            t.mesh.meshesUsed == 2u * kMeshes,
        "gbuffer rec device: probes publish both keys (states, stencil refs, PS slots, context slots) and every mesh");
  defrec::Pool pool;
  defrec::PoolConfig pc;
  pc.workers = kThreads;
  pc.cb.mode = srtest::TestCbMode(d.dev);
  pc.name = "gbuffer rec test";
  Job* j = NewJob();
  if (!pool.Start(d.dev, pc) || pool.At(0).ring.Mode() != pc.cb.mode || !j) {
    QvSkip("gbuffer rec device: no worker with constant-buffer offsets on this device\n");
  } else {
    auto setup = [&](uint32_t stride) {
      InitJob(*j, *w, t, tt);
      j->stride = stride;
      ReleaseTargetRefs(*j);
      for (int k = 0; k < kTargets; ++k) {
        j->rtv[k] = d.rtv[k];
        j->rtv[k]->AddRef();
      }
      j->dsv = d.dsv;
      j->dsv->AddRef();
      j->nvp = 1;
      j->vp[0] = kVpFull;
      j->nsc = 0;
      j->ctxBuf[0][0] = d.ours[0][0];
      j->ctxBuf[0][1] = d.ours[0][1];
      j->ctxBuf[1][0] = d.ours[1][0];
      j->ctxBuf[1][1] = d.ours[1][1];
      for (int st = 0; st < 2; ++st) {
        j->pool[st][5] = d.pool;
        d.pool->AddRef();
      }
    };
    std::vector<ID3D11CommandList*> cls;
    auto runExact = [&](bool* stateSame) {
      ResetDcsState(*w);
      bool ok = RunRecorded(d, *w, *j, cls, tt, false, stateSame);
      const std::vector<uint8_t> got = ReadTargets(d);
      size_t diff = ref.size() == got.size() ? 0 : SIZE_MAX;
      for (size_t k = 0; diff != SIZE_MAX && k < ref.size(); ++k) diff += ref[k] != got[k];
      printf("     6 targets + depth-stencil: %zu bytes, %zu differ\n", ref.size(), diff);
      if (diff && diff != SIZE_MAX) {  // which target (6 RTs of 8 bytes per texel, then depth-stencil)
        const size_t per = static_cast<size_t>(kSize) * kSize * 8;
        for (int t2 = 0; t2 <= kTargets; ++t2) {
          size_t n = 0;
          const size_t b0 = t2 * per, b1 = t2 < kTargets ? b0 + per : ref.size();
          for (size_t k = b0; k < b1; ++k) n += ref[k] != got[k];
          if (n) printf("       target %d: %zu bytes differ\n", t2, n);
        }
      }
      return ok && diff == 0;
    };
    // 1. The production path: JobMain with two helpers (split by arrival).
    setup(0);
    j->splitMin = 16;
    ResetDcsState(*w);  // the job reads the materials before the pass
    const bool rec = RecordOnPool(pool, *j, cls, false);
    printf("     %u of %d items recorded in %u segment(s), %u draws; %u recording worker(s), %u lists; stage A read %u + "
           "%u + %u items\n",
           j->recorded, kN, j->segCount, j->draws, j->recWorkers, j->pieceCount, j->preItems[0], j->preItems[1],
           j->preItems[2]);
    bool stateSame = false;
    const bool same = rec && runExact(&stateSame);
    Check(rec && j->segCount >= 1 && j->recorded > 60 && same && stateSame &&
              j->preItems[0] + j->preItems[1] + j->preItems[2] == static_cast<uint32_t>(kN),
          "gbuffer rec device: JobMain + helpers: segment lists between DCS's residual draws equal the stock pass bit "
          "for bit (6 RTs, depth, stencil); immediate state unchanged by each Execute");
    // Control: the lists executed after every residual draw (order lost) differ.
    if (rec) {
      ResetDcsState(*w);
      bool ss = false;
      RunRecorded(d, *w, *j, cls, tt, true, &ss);
      const std::vector<uint8_t> got = ReadTargets(d);
      size_t diff = 0;
      for (size_t k = 0; k < ref.size() && k < got.size(); ++k) diff += ref[k] != got[k];
      Check(diff > 0, "gbuffer rec device: (control) the same lists out of order differ: the harness sees order");
    }
    for (auto*& l : cls) Rel(l);
    // Stage 2's ownship recorded (live 2026-10-14: 0.5.9 left its items residual, so an execution showing mostly
    // the ownship went stock). A run of island + 6 items of one instance inside the longest segment: recorded as a
    // segment of its own between a switch-in and a switch-out of DCS's b7; the pass equals stock drawn with the
    // ownship's b7 switched around the same items, bit for bit; the same lists without the switch differ (control).
    {
      setup(0);
      ResetDcsState(*w);
      BuildJob(*j);
      uint32_t longest = 0;
      for (uint32_t k = 1; k < j->segCount; ++k)
        if (j->segs[k].end - j->segs[k].first > j->segs[longest].end - j->segs[longest].first) longest = k;
      const uint32_t f0 = j->segs[longest].first, e0 = j->segs[longest].end;
      const uint32_t runN = kDefaultIsland + 6, a = f0 + 3, b = a + runN;
      bool ownOk = j->segCount > 0 && e0 - f0 >= runN + 3;
      std::vector<void*> tag0(kN);
      for (int i = 0; i < kN; ++i) tag0[i] = *reinterpret_cast<void**>(w->item[i] + 0x18);
      void* const runTag = tag0[a];
      // (the fixture's instance key is the texture entries' array: the run's items share item a's entries, in the
      // stock draws too)
      std::vector<std::vector<uint64_t>> ent0(kN, std::vector<uint64_t>(3 * kHandles));
      for (int i = 0; i < kN; ++i) memcpy(ent0[i].data(), w->entries[i], sizeof(w->entries[i]));
      if (ownOk)
        for (uint32_t i = a; i < b; ++i) {
          *reinterpret_cast<void**>(w->item[i] + 0x18) = runTag;
          memcpy(w->entries[i], w->entries[a], sizeof(w->entries[i]));
        }
      // The stock reference: DCS's loop with the switch around the ownship's items.
      ResetDcsState(*w);
      PassSetup(d);
      OwnSwitchB7(d, false);
      for (int i = 0; i < kN; ++i) {
        if (i == static_cast<int>(a)) OwnSwitchB7(d, true);
        DrawItem(d, *w, i, tt);
        if (i == static_cast<int>(b) - 1) OwnSwitchB7(d, false);
      }
      const std::vector<uint8_t> refOwn = ReadTargets(d);
      ResetDcsState(*w);
      PassSetup(d);
      for (int i = 0; i < kN; ++i) DrawItem(d, *w, i, tt);
      const std::vector<uint8_t> refNoSw = ReadTargets(d);
      size_t diffRef = 0;
      for (size_t k = 0; k < refNoSw.size() && k < refOwn.size(); ++k) diffRef += refNoSw[k] != refOwn[k];
      static int inMark = 0, outMark = 0;
      void* const in0 = g_ownInE;
      void* const out0 = g_ownOutE;
      g_ownInE = &inMark;
      g_ownOutE = &outMark;
      setup(0);
      j->splitMin = 16;
      j->ownGroup = {runTag};
      j->ownRec = true;
      ResetDcsState(*w);
      // RecordOnPool's StartJob reads g_ownKey: published for the run's instance like cockpit_ipd.h does.
      const void* pub0 = g_ownKey.load();
      g_ownKey = runTag;
      const bool recO = ownOk && RecordOnPool(pool, *j, cls, false);
      g_ownKey = pub0;
      const uint8_t ownSeg = recO ? j->items[a].seg : kNoSeg;
      ownOk = recO && ownSeg != kNoSeg && j->segs[ownSeg].first == a && j->segs[ownSeg].end == b &&
              j->ownRecItems == runN && j->ownRuns == 1;
      bool ssO = false;
      ResetDcsState(*w);
      const bool runO = ownOk && RunRecorded(d, *w, *j, cls, tt, false, &ssO);
      std::vector<uint8_t> gotO = ReadTargets(d);
      size_t diffO = refOwn.size() == gotO.size() ? 0 : SIZE_MAX;
      for (size_t k = 0; diffO != SIZE_MAX && k < refOwn.size(); ++k) diffO += refOwn[k] != gotO[k];
      // Control: the same lists with the switch entries ignored (the ownship at DCS's b7) differ from refOwn.
      g_ownInE = nullptr;
      g_ownOutE = nullptr;
      size_t diffC = 0;
      if (runO) {
        bool ssC = false;
        ResetDcsState(*w);
        // (the switch entries are now unknown objects to the harness: run the lists by hand, skipping them)
        PassSetup(d);
        for (uint32_t e = 1; e < j->swapCount; ++e) {
          void* q = j->swapList[e];
          if (q == &inMark || q == &outMark) continue;
          bool isExec = false;
          for (uint32_t k = 0; k < j->segCount; ++k)
            if (q == j->execObj[k]) {
              isExec = true;
              ID3D11Buffer* now[2][3] = {};
              d.imm->VSGetConstantBuffers(6, 3, now[0]);
              d.imm->PSGetConstantBuffers(6, 3, now[1]);
              for (int st = 0; st < 2; ++st)
                for (int qq = 0; qq < 2; ++qq)
                  if (j->ctxBuf[st][qq] && now[st][qq]) d.imm->CopyResource(j->ctxBuf[st][qq], now[st][qq]);
              for (auto& row : now)
                for (auto*& pp : row) Rel(pp);
              for (uint32_t pc2 = j->segs[k].pieceFirst; pc2 < j->segs[k].pieceEnd; ++pc2)
                d.imm->ExecuteCommandList(cls[pc2], TRUE);
            }
          if (isExec) continue;
          int i = 0;
          while (i < kN && w->rend[i] != q) ++i;
          if (i < kN) DrawItem(d, *w, i, tt);
        }
        (void)ssC;
        const std::vector<uint8_t> gotC = ReadTargets(d);
        for (size_t k = 0; k < refOwn.size() && k < gotC.size(); ++k) diffC += refOwn[k] != gotC[k];
      }
      g_ownInE = in0;
      g_ownOutE = out0;
      j->ownGroup = {nullptr};
      for (int i = 0; i < kN; ++i) {
        *reinterpret_cast<void**>(w->item[i] + 0x18) = tag0[i];
        memcpy(w->entries[i], ent0[i].data(), sizeof(w->entries[i]));
      }
      OwnSwitchB7(d, false);
      printf("     ownship segment %u (%u..%u) of %u: %zu bytes differ from stock with the switch, control %zu, "
             "switch effect on stock %zu\n",
             ownSeg, a, b, j->segCount, diffO, diffC, diffRef);
      Check(ownOk && runO && ssO && diffO == 0 && diffC > 0 && diffRef > 0,
            "gbuffer rec device, ownship stage 2: the locked instance's run recorded as a segment of its own reads the "
            "switched b7 at its exec entry: the pass equals stock with the switch bit for bit (6 RTs, depth, "
            "stencil); without the switch entries the lists differ");
      for (auto*& l : cls) Rel(l);
    }
    // A texture's view changes after the job read it (another pass swapped its
    // mip sets): the segments using it are re-recorded with the new view on the
    // workers, and the pass equals stock drawn with the new view.
    setup(0);
    j->splitMin = 16;
    ResetDcsState(*w);
    const bool recR = RecordOnPool(pool, *j, cls, false);
    w->SetView(0, d.texSrv[1]);
    TexTable live;  // DCS's draws read the live texture (the harness's stock otherwise picks from tt)
    ResetDcsState(*w);
    PassSetup(d);
    for (int i = 0; i < kN; ++i) DrawItem(d, *w, i, live);
    const std::vector<uint8_t> ref2 = ReadTargets(d);
    Stat rst;
    const bool planned = PlanSegsGuarded(*j, 0, j->segCount, false, rst);
    uint32_t want = 0, done = 0, redoRefused = 0;
    for (uint32_t k = 0; k < j->segCount; ++k) {
      if (j->redoState[k].load() != kRedoWant) continue;
      ++want;
      j->redoArg[k] = {j, static_cast<uint8_t>(k), 0};
      j->redoState[k].store(kRedoRun);
      // R107 (R106 F10): Submit refuses while the worker still runs an earlier job (a timed-out one): the
      // unchecked call left done < want (2 of 3, 1 in 108 runs). Retried for up to 2 s; refusals are counted.
      bool submitted = false;
      for (int tr = 0; tr < 200 && !(submitted = pool.Submit(0, &RedoMain, &j->redoArg[k], nullptr)); ++tr) {
        ++redoRefused;
        Sleep(10);
      }
      if (submitted) pool.Wait(60000);
      done += j->redoState[k].load() == kRedoOk && j->redoCl[k];
    }
    if (done != want || redoRefused) {
      printf("     view changed: %u submit refusal(s); redoState per segment:", redoRefused);
      for (uint32_t k = 0; k < j->segCount; ++k) printf(" %d", static_cast<int>(j->redoState[k].load()));
      printf("\n");
    }
    bool ssR = false;
    ResetDcsState(*w);
    bool runR = RunRecorded(d, *w, *j, cls, live, false, &ssR);
    std::vector<uint8_t> gotR = ReadTargets(d);
    size_t diffR = ref2.size() == gotR.size() ? 0 : SIZE_MAX;
    for (size_t k = 0; diffR != SIZE_MAX && k < ref2.size(); ++k) diffR += ref2[k] != gotR[k];
    printf("     view changed: %u of %u segments re-recorded (%llu planned), %zu bytes differ\n", done, j->segCount,
           static_cast<unsigned long long>(rst.redoPlanned.load()), diffR);
    // Control: the original lists (old view) differ from that stock pass.
    for (auto& st : j->redoState) st.store(kRedoNone);
    ResetDcsState(*w);
    bool ssO = false;
    RunRecorded(d, *w, *j, cls, live, false, &ssO);
    gotR = ReadTargets(d);
    size_t diffO = 0;
    for (size_t k = 0; k < ref2.size() && k < gotR.size(); ++k) diffO += ref2[k] != gotR[k];
    Check(recR && planned && want > 0 && done == want && runR && ssR && diffR == 0 && diffO > 0,
          "gbuffer rec device: segments whose texture view changed after the job are re-recorded with the new view, "
          "bit-exact to stock; the old lists differ");
    // Issue #3 replay (0.5.8 field fault: RecordRange <- RedoMain <- Pool::RunGuarded, data address -1): a
    // re-record passes the heap-generation check, DCS resets its frame heap, the renderable's item pointer is then
    // another allocation's bytes (non-canonical). Before the fix the pool latched the whole recorder off; now the
    // fault is contained per job like JobMain's and the helpers'.
    {
      uint32_t rk = 0, rc = UINT32_MAX;
      for (uint32_t k = 0; k < j->segCount && rc == UINT32_MAX; ++k)
        for (uint32_t c = j->segs[k].candFirst; c < j->segs[k].candEnd; ++c)
          if (j->cands[c].alive) {
            rk = k;
            rc = c;
            break;
          }
      if (rc == UINT32_MAX) {
        Check(false, "gbuffer rec redo race: a recorded candidate");
      } else {
        alignas(16) static uint8_t recycled[0x200];
        memset(recycled, 0xcd, sizeof(recycled));
        *reinterpret_cast<uint64_t*>(recycled + 0x10) = 0xdead00000000beefull;  // non-canonical, as in the log
        void* const keep = j->snap[j->cands[rc].item];
        j->snap[j->cands[rc].item] = recycled;
        for (auto& st : j->redoState) st.store(kRedoNone);
        j->heapGen = g_frameHeapGen.load();  // started this frame: the check before the read passes
        j->redoStop = 0;
        j->tStart = 0;                       // no scene change near it
        const uint64_t contained0 = g_redoFaultsContained.load();
        g_raceResetArmed = 1;  // the first access violation stands for "DCS reset the heap right after the check"
        PVOID veh = AddVectoredExceptionHandler(1, &RaceResetVeh);
        Rel(j->redoCl[rk]);  // the list of the view-change re-record above
        j->redoArg[rk] = {j, static_cast<uint8_t>(rk), 0};
        j->redoState[rk].store(kRedoRun);
        const bool sub = pool.Submit(0, &RedoMain, &j->redoArg[rk], nullptr);
        if (sub) pool.Wait(60000);
        RemoveVectoredExceptionHandler(veh);
        g_raceResetArmed = 0;
        const bool failed = j->redoState[rk].load() == kRedoFail && !j->redoCl[rk];
        const bool poolOn = !pool.Disabled() && pool.Status(0) != defrec::kFaulted;
        printf("     redo race: fault %s, segment %u %s, pool %s\n",
               g_redoFaultsContained.load() == contained0 + 1 ? "contained" : "NOT contained", rk,
               failed ? "drawn stock" : "?", poolOn ? "on" : "LATCHED OFF");
        Check(sub && failed && poolOn && g_redoFaultsContained.load() == contained0 + 1,
              "gbuffer rec redo race (issue #3): a re-record that reads a renderable recycled after its generation "
              "check is contained per job (segment stock, pool and recorder stay on)");
        j->snap[j->cands[rc].item] = keep;
        j->heapGen = 0;
        for (auto& st : j->redoState) st.store(kRedoNone);
        g_recycledFaults = 0;
        g_redoFaultsContained = 0;
      }
    }
    w->SetView(0, d.texSrv[0]);
    ReleaseSegLists(*j);
    ReleaseRedo(*j);
    FillTex(tt, *w);  // the table's entry rebuilt (the re-record marked it for that)
    for (auto*& l : cls) Rel(l);
    StaleRedo(d, *w, *j, pool, tt, cls, setup);
    cls.clear();
    OneCheck(d, *w, *j, pool, tt, cls, setup);
    // Control: lists recorded without the pass's sampler pool differ (the PS reads s5).
    setup(0);
    for (auto& row : j->pool)
      for (auto*& p : row) Rel(p);
    ResetDcsState(*w);
    const bool recNp = RecordOnPool(pool, *j, cls, false);
    bool ssNp = false;
    const bool sameNp = recNp && runExact(&ssNp);
    Check(recNp && !sameNp, "gbuffer rec device: (control) lists without the sampler pool in their prologue differ");
    for (auto*& l : cls) Rel(l);
    // 2. Three workers record pieces at once (segments cut across workers).
    setup(0);
    ResetDcsState(*w);
    const bool rec3 = RecordOnPool(pool, *j, cls, true);
    bool roles[kThreads] = {}, cut = false;
    for (uint32_t q = 0; q < j->pieceCount; ++q) roles[j->pieces[q].role] = true;
    for (uint32_t k = 0; k < j->segCount; ++k) cut |= j->segs[k].pieceEnd - j->segs[k].pieceFirst > 1;
    printf("     3 workers: %u lists for %u segment(s)\n", j->pieceCount, j->segCount);
    bool ss3 = false;
    const bool same3 = rec3 && runExact(&ss3);
    Check(rec3 && roles[0] && roles[1] && roles[2] && cut && j->pieceCount == j->segCount + 2 && same3 && ss3,
          "gbuffer rec device: a segment split over 3 workers' lists, executed in order, stays bit-exact");
    for (auto*& l : cls) Rel(l);
    // 3. The verify stride: the segment limit of short segments, still exact.
    setup(5);
    j->splitMin = 16;
    ResetDcsState(*w);
    const bool rec2 = RecordOnPool(pool, *j, cls, true);
    bool ss2 = false;
    const bool same2 = rec2 && runExact(&ss2);
    Check(rec2 && j->segCount == kDefaultMaxSeg && same2 && ss2,
          "gbuffer rec device: 12 segments interleaved with forced residual draws (verify stride), split over 3 "
          "workers, stay bit-exact");
    for (auto*& l : cls) Rel(l);
    // 4. Probe lean (rt-audit 2026-12-05 lever 1, RtLeanOff 8): the same render entries of probes, gated as TryProbe
    // gates them, with the back-off off (the old code: every wanted (shader, mesh) probed at every entry) and on.
    // Shader 0's key is inconclusive for its first 300 entries, shader 3's for its first 200 and then at 4 entries
    // of 5 (a draw-history pattern). Both arms learn the same keys (every field) and meshes; the job recorded from
    // either arm's tables records the same items in the same segments and replays bit for bit like stock and like
    // the other arm (6 RTs, depth, stencil).
    {
      constexpr uint32_t kEntries = 3000;
      const uint32_t off0 = g_probeLeanOff.load();
      Tables armTab[2];
      uint64_t armProbes[2] = {};
      uint32_t learntAt[2][2] = {{~0u, ~0u}, {~0u, ~0u}};
      for (int arm = 0; arm < 2; ++arm) {
        g_probeLeanOff = arm ? 0u : (kLeanVsMemo | kLeanBackoff);
        ResetProbeLean();
        Tables& ta = armTab[arm];
        AllocTables(ta);
        for (int s = 0; s < kShaders; ++s) PubReads(ta, *w, s);
        for (uint32_t g = 0; g < kEntries; ++g) {
          bool passOpen = false;
          std::set<std::pair<int, int>> seen;
          for (int i = 0; i < kN; ++i) {
            if (!IsCandShader(*w, i)) continue;
            const int s = World::ShaderOfMat(w->MatOf(i));
            if (!seen.insert({s, World::MeshOf(i)}).second) continue;
            ProbeIn in;
            in.shader = w->shader[s];
            in.tech = w->rend[i][0x64] ? 2 : 1;
            in.mesh = w->mesh[World::MeshOf(i)];
            in.effect = *reinterpret_cast<void**>(in.shader + 0x50);
            in.techBegin = *reinterpret_cast<void**>(in.shader + 0xb0);
            const GbKey* k = FindKey(ta, in.shader, in.tech, 0, in.effect, in.techBegin);
            if (k && k->state.load() <= 0) continue;
            if (k && shrec::FindMesh(ta.mesh, in.mesh, in.shader, in.tech, in.effect, in.techBegin)) continue;
            const bool backoff = !k && ProbeLean(kLeanBackoff);
            if (backoff && BackoffWaiting(in, 0, g)) continue;
            const bool inc = s == 0 ? g < 300 : (g < 200 || g % 5 != 0);
            if (!passOpen) {
              ResetDcsState(*w);
              PassSetup(d);
              passOpen = true;
            }
            const bool learnt = ProbeOn(d, *w, ta, i, tt, inc);
            ++armProbes[arm];
            if (!k && backoff) BackoffNote(in, 0, g, learnt);
            if (!k && FindKey(ta, in.shader, in.tech, 0, in.effect, in.techBegin)) learntAt[arm][s == 0 ? 0 : 1] = g;
          }
        }
      }
      g_probeLeanOff = off0;
      ResetProbeLean();
      // The two arms' tables: every key field and the meshes.
      bool keysSame = armTab[0].mesh.meshesUsed == armTab[1].mesh.meshesUsed && armTab[0].keysUsed == armTab[1].keysUsed;
      for (int s : {0, 3}) {
        void* eff = *reinterpret_cast<void**>(w->shader[s] + 0x50);
        void* tb = *reinterpret_cast<void**>(w->shader[s] + 0xb0);
        const GbKey* a = FindKey(armTab[0], w->shader[s], 1, 0, eff, tb);
        const GbKey* b = FindKey(armTab[1], w->shader[s], 1, 0, eff, tb);
        bool same = a && b && a->state.load() == b->state.load() && a->why == b->why && a->vs == b->vs &&
                    a->ps == b->ps && a->dss == b->dss && a->stencilRef == b->stencilRef && a->bs == b->bs &&
                    memcmp(a->blendFactor, b->blendFactor, sizeof(a->blendFactor)) == 0 &&
                    a->sampleMask == b->sampleMask && a->rs == b->rs &&
                    memcmp(a->vsSamp, b->vsSamp, sizeof(a->vsSamp)) == 0 &&
                    memcmp(a->psSamp, b->psSamp, sizeof(a->psSamp)) == 0 && a->vsSampDeps == b->vsSampDeps &&
                    a->psSampDeps == b->psSampDeps && a->psCbMask == b->psCbMask && a->psCtxMask == b->psCtxMask &&
                    a->psSbMask[0] == b->psSbMask[0] && a->psSbMask[1] == b->psSbMask[1] &&
                    a->psTexCount == b->psTexCount && memcmp(a->psTexH, b->psTexH, sizeof(a->psTexH)) == 0 &&
                    memcmp(a->psTexSlot, b->psTexSlot, sizeof(a->psTexSlot)) == 0 && a->st.why == b->st.why &&
                    a->st.cbSlot == b->st.cbSlot && a->st.sbSlot == b->st.sbSlot && a->st.ctxMask == b->st.ctxMask;
        keysSame = keysSame && same;
      }
      // The job recorded from each arm's tables.
      std::vector<uint8_t> armGot[2];
      std::vector<uint8_t> armSeg[2];
      bool armOk[2] = {};
      uint32_t armRecorded[2] = {}, armSegs[2] = {};
      const Tables saved = t;
      for (int arm = 0; arm < 2; ++arm) {
        t = armTab[arm];  // setup() reads t
        setup(0);
        j->splitMin = 16;
        ResetDcsState(*w);
        const bool recA = RecordOnPool(pool, *j, cls, false);
        bool ssA = false;
        const bool sameA = recA && runExact(&ssA);
        armGot[arm] = ReadTargets(d);
        armRecorded[arm] = j->recorded;
        armSegs[arm] = j->segCount;
        for (int i = 0; i < kN; ++i) armSeg[arm].push_back(j->items[i].seg);
        armOk[arm] = recA && sameA && ssA;
        for (auto*& l : cls) Rel(l);
        ReleaseSegLists(*j);
        ReleaseRedo(*j);
      }
      t = saved;
      FreeTables(armTab[0]);
      FreeTables(armTab[1]);
      printf("     probe lean: probes old %llu, back-off %llu; keys learnt at entry (shader 0, 3) old %u %u, back-off "
             "%u %u; items recorded %u / %u in %u / %u segments\n",
             static_cast<unsigned long long>(armProbes[0]), static_cast<unsigned long long>(armProbes[1]),
             learntAt[0][0], learntAt[0][1], learntAt[1][0], learntAt[1][1], armRecorded[0], armRecorded[1], armSegs[0],
             armSegs[1]);
      Check(keysSame && learntAt[1][0] != ~0u && learntAt[1][1] != ~0u && learntAt[1][0] - 300 < kBackoffMax &&
                armProbes[1] * 10 < armProbes[0],
            "gbuffer rec device, probe lean: with the back-off the same keys (every field) and meshes are learnt, "
            "a key conclusive again is learnt within kBackoffMax entries, and probes drop more than tenfold");
      Check(armOk[0] && armOk[1] && armGot[0] == armGot[1] && armRecorded[0] == armRecorded[1] &&
                armSegs[0] == armSegs[1] && armSeg[0] == armSeg[1] && armRecorded[0] > 60,
            "gbuffer rec device, probe lean: the job from either arm's tables records the same items in the same "
            "segments and replays bit for bit like stock and like the other arm (6 RTs, depth, stencil)");
    }
  }
  pool.Stop();
  FreeJob(j);
  FreeTex(tt);
  FreeTables(t);
  Destroy(d);
  delete w;
}

// ---------------------------------------------------------------------------
// Key state variants: FX dependencies, leftover slots, retire and relearn
// ---------------------------------------------------------------------------
// A fake effect: technique 1 of `shader` has a pass whose PS block binds a
// CB at slot 2 and samplers at slots 0-1 (dx11backend's layout).
struct FakeFx {
  alignas(16) uint8_t shader[0x100] = {};
  alignas(16) uint8_t techs[0x50] = {};
  alignas(16) uint8_t techObj[0x20] = {};
  alignas(16) uint8_t pass[0x100] = {};
  alignas(16) uint8_t psBlock[0x80] = {};
  alignas(16) uint8_t vsBlock[0x80] = {};
  alignas(16) uint8_t cbDeps[0x20] = {};
  alignas(16) uint8_t sampDeps[0x20] = {};
  ID3D11SamplerState* sampObjs[2] = {};
  void* techVt[8] = {};
};
FakeFx* g_fx = nullptr;
uint8_t* __fastcall FakeGetPass(void*, uint32_t) { return g_fx->pass; }
void InitFx(FakeFx& x, void* ps, void* vs, ID3D11SamplerState* s0, ID3D11SamplerState* s1) {
  g_fx = &x;
  x.techVt[7] = reinterpret_cast<void*>(&FakeGetPass);
  *reinterpret_cast<void**>(x.techObj) = x.techVt;
  *reinterpret_cast<uint8_t**>(x.techs + 0x20) = x.techObj;
  *reinterpret_cast<uint8_t**>(x.shader + 0xb0) = x.techs;
  *reinterpret_cast<uint8_t**>(x.shader + 0xb8) = x.techs + 0x50;
  *reinterpret_cast<uint8_t**>(x.pass + 0xc0) = x.vsBlock;
  *reinterpret_cast<uint8_t**>(x.pass + 0xc8) = x.psBlock;
  *reinterpret_cast<void**>(x.vsBlock + 0x18) = vs;
  *reinterpret_cast<void**>(x.psBlock + 0x18) = ps;
  *reinterpret_cast<uint32_t*>(x.psBlock + 0x20) = 1;
  *reinterpret_cast<uint8_t**>(x.psBlock + 0x28) = x.cbDeps;
  *reinterpret_cast<uint32_t*>(x.psBlock + 0x30) = 1;
  *reinterpret_cast<uint8_t**>(x.psBlock + 0x38) = x.sampDeps;
  *reinterpret_cast<uint32_t*>(x.cbDeps) = 2;
  *reinterpret_cast<uint32_t*>(x.cbDeps + 4) = 1;
  x.sampObjs[0] = s0;
  x.sampObjs[1] = s1;
  *reinterpret_cast<uint32_t*>(x.sampDeps) = 0;
  *reinterpret_cast<uint32_t*>(x.sampDeps + 4) = 2;
  *reinterpret_cast<ID3D11SamplerState***>(x.sampDeps + 0x10) = x.sampObjs;
}

void KeyVariantTests() {
  auto P = [](uintptr_t v) { return reinterpret_cast<void*>(v); };
  auto S = [&](uintptr_t v) { return static_cast<ID3D11SamplerState*>(P(v)); };
  FakeFx* fx = new FakeFx;
  InitFx(*fx, P(0x11), P(0x10), S(0xa0), S(0xa1));
  ID3D11SamplerState* bound[16] = {S(0xa0), S(0xa1), S(0xb2), S(0xb3)};
  shrec::FxDeps d = shrec::FxStageDepsGuarded(fx->shader, 1, 1, P(0x11), bound);
  bool ok = d.ok && d.samp == 0x3 && d.cb == (1u << 2);
  ok = ok && !shrec::FxStageDepsGuarded(fx->shader, 1, 1, P(0x12), bound).ok;  // another PS bound
  bound[1] = S(0xc1);
  ok = ok && !shrec::FxStageDepsGuarded(fx->shader, 1, 1, P(0x11), bound).ok;  // a sampler not the one Apply set
  bound[1] = S(0xa1);
  ok = ok && !shrec::FxStageDepsGuarded(fx->shader, 2, 1, P(0x11), bound).ok;  // no technique 2
  Check(ok, "gbuffer rec: FX dependencies of the pass's PS (CB and sampler slots), checked against the bound objects");
  // Objects the keys hold references to: counted fakes.
  FakeView fo[10];
  auto Q = [&](uintptr_t v) -> void* {
    static const uintptr_t kIds[10] = {0x10, 0x11, 0xa0, 0xa1, 0xb5, 0xc5, 0xd1, 0xb7, 0xc7, 0xd0};
    for (int i = 0; i < 10; ++i)
      if (kIds[i] == v) return static_cast<void*>(&fo[i]);
    return nullptr;
  };
  auto SQ = [&](uintptr_t v) { return static_cast<ID3D11SamplerState*>(Q(v)); };
  // G-buffer key: a leftover sampler at a slot the PS does not read does not
  // matter; one it reads retires the key; relearnt after the cooldown; keys per collection.
  Tables t;
  AllocTables(t);
  shrec::Capture c;
  c.vs = static_cast<ID3D11VertexShader*>(Q(0x10));
  c.ps = static_cast<ID3D11PixelShader*>(Q(0x11));
  c.cb = static_cast<ID3D11Buffer*>(P(0x30));
  c.sb = static_cast<ID3D11ShaderResourceView*>(P(0x40));
  c.psCb[2] = c.cb;
  c.psSrv[0] = static_cast<ID3D11ShaderResourceView*>(P(0x50));
  c.psSamp[0] = SQ(0xa0);
  c.psSamp[1] = SQ(0xa1);
  c.psSamp[5] = SQ(0xb5);  // leftover
  c.draws = 1;
  Extra x;
  VsStatic st;
  st.cbSlot = 2;
  st.sbSlot = 3;
  ReadsEntry rd;
  rd.state = 1;
  rd.mask[0] = 1;
  rd.count = 1;
  Facts f;
  f.dcsVs = Q(0x10);
  f.pageSrv = c.sb;
  f.reads = &rd;
  f.readCount = 1;
  f.readH[0] = 0;
  f.readView[0] = P(0x50);
  f.psDepsOk = true;
  f.psSampDeps = 0x3;
  f.psCbDeps = 1u << 2;
  ProbeIn in;
  in.shader = fx->shader;
  in.tech = 1;
  in.mesh = static_cast<uint8_t*>(P(0x7000));
  in.scope = 4;
  const uint64_t down0 = g_keyDowngrades.load();
  ProcessProbe(t, in, st, f, c, x, 100);
  const GbKey* k = FindKey(t, in.shader, 1, 0, nullptr, nullptr, 4);
  bool v = k && k->state.load() > 0 && k->psSampDeps == 0x3 && !FindKey(t, in.shader, 1, 0, nullptr, nullptr, 5);
  c.psSamp[5] = SQ(0xc5);  // another leftover at slot 5 (unread)
  c.psCb[9] = c.cb;       // the material CB left at a slot the PS does not read
  ProcessProbe(t, in, st, f, c, x, 110);
  v = v && FindKey(t, in.shader, 1, 0, nullptr, nullptr, 4) == k && k->state.load() > 0 &&
      g_keyDowngrades.load() == down0;
  // Another collection learns its own key, whatever this one holds.
  in.scope = 5;
  c.psSamp[1] = SQ(0xd1);
  ProcessProbe(t, in, st, f, c, x, 111);
  const GbKey* k5 = FindKey(t, in.shader, 1, 0, nullptr, nullptr, 5);
  v = v && k5 && k5 != k && k5->psSamp[1] == SQ(0xd1) && k->state.load() > 0;
  // A sampler the PS reads differs in collection 4: retired, not dropped.
  in.scope = 4;
  ProcessProbe(t, in, st, f, c, x, 120);
  v = v && !FindKey(t, in.shader, 1, 0, nullptr, nullptr, 4) && k->state.load() == kRetired &&
      g_keyDowngrades.load() == down0 + 1 && KeyCooling(t, in.shader, 1, 0, nullptr, nullptr, 4, 121, false);
  ProcessProbe(t, in, st, f, c, x, 121);  // within the cooldown: nothing learnt
  v = v && !FindKey(t, in.shader, 1, 0, nullptr, nullptr, 4);
  const uint64_t re0 = g_keyRelearnt.load();
  ProcessProbe(t, in, st, f, c, x, 120 + kKeyCooldown + 1);
  const GbKey* kr = FindKey(t, in.shader, 1, 0, nullptr, nullptr, 4);
  v = v && kr && kr != k && kr->state.load() > 0 && kr->psSamp[1] == SQ(0xd1) && g_keyRelearnt.load() == re0 + 1;
  Check(v, "gbuffer rec: keys per collection; unread leftover slots ignored; a read slot's change retires the key, "
           "which is relearnt after the cooldown");
  FreeTables(t);
  // The shadow recorder: the same rules for its PS keys.
  shrec::Tables st2;
  shrec::AllocTables(st2);
  shrec::Capture sc;
  sc.vs = static_cast<ID3D11VertexShader*>(Q(0x10));
  sc.ps = static_cast<ID3D11PixelShader*>(Q(0x11));
  sc.b7 = static_cast<ID3D11Buffer*>(P(0x27));
  sc.cb = static_cast<ID3D11Buffer*>(P(0x30));
  sc.sb = static_cast<ID3D11ShaderResourceView*>(P(0x40));
  sc.psCb[2] = sc.cb;
  sc.psSrv[0] = static_cast<ID3D11ShaderResourceView*>(P(0x50));
  sc.psSamp[0] = SQ(0xa0);
  sc.psSamp[1] = SQ(0xa1);
  sc.psSamp[7] = SQ(0xb7);
  shrec::ProbeFacts sf;
  sf.dcsVs = Q(0x10);
  sf.passB7 = sc.b7;
  sf.pageSrv = sc.sb;
  sf.readCount = 1;
  sf.readH[0] = 0;
  sf.readView[0] = P(0x50);
  sf.depsOk = true;
  sf.psSampDeps = 0x3;
  sf.psCbDeps = 1u << 2;
  shrec::ProbeIn si;
  si.shader = fx->shader;
  si.tech = 1;
  si.mesh = static_cast<uint8_t*>(P(0x7100));
  shrec::KeyStatic kst;
  const uint64_t sd0 = shrec::g_keyDowngrades.load();
  shrec::ProcessProbe(st2, si, kst, sf, sc, 50);
  const shrec::KeyEntry* sk = shrec::FindKey(st2, si.shader, 1, 0, nullptr, nullptr);
  bool sv = sk && sk->state.load() > 0 && sk->psSampDeps == 0x3;
  sc.psSamp[7] = SQ(0xc7);  // a leftover
  shrec::ProcessProbe(st2, si, kst, sf, sc, 60);
  sv = sv && shrec::FindKey(st2, si.shader, 1, 0, nullptr, nullptr) == sk && shrec::g_keyDowngrades.load() == sd0;
  sc.psSamp[0] = SQ(0xd0);  // a read slot
  shrec::ProcessProbe(st2, si, kst, sf, sc, 70);
  sv = sv && !shrec::FindKey(st2, si.shader, 1, 0, nullptr, nullptr) && sk->state.load() == shrec::kRetired &&
       shrec::KeyCooling(st2, si.shader, 1, 0, nullptr, nullptr, 71, false);
  shrec::ProcessProbe(st2, si, kst, sf, sc, 70 + shrec::kKeyCooldown + 1);
  const shrec::KeyEntry* sr = shrec::FindKey(st2, si.shader, 1, 0, nullptr, nullptr);
  sv = sv && sr && sr != sk && sr->psSamp[0] == SQ(0xd0);
  Check(sv, "shadow rec: unread leftover PS samplers ignored; a read slot's change retires the key, relearnt after "
            "the cooldown");
  shrec::FreeTables(st2);
  delete fx;
}

// ---------------------------------------------------------------------------
// Sampler pool and the state dump
// ---------------------------------------------------------------------------
void PoolAndDumpTests() {
  auto P = [](uintptr_t v) { return reinterpret_cast<void*>(v); };
  void* a[kSampSlots] = {};
  void* b[kSampSlots] = {};
  for (UINT q = 0; q < kSampSlots; ++q) a[q] = b[q] = P(0x100 + q);
  bool ok = PoolSame(a, b);
  b[3] = P(0x999);  // below the pool: leftovers do not count
  ok = ok && PoolSame(a, b);
  b[kPoolFirst] = P(0x998);
  ok = ok && !PoolSame(a, b);
  b[kPoolFirst] = a[kPoolFirst];
  b[kSampSlots - 1] = nullptr;
  ok = ok && !PoolSame(a, b);
  ok = ok && kPoolMask == 0xffe0u && KeyOwnSamplers(0xffff) == 0x1f && KeyOwnSamplers(0x23) == 0x3;
  Check(ok, "gbuffer rec: sampler pool s5-s15 compared alone; keys bind only their own slots below it");
  // The dump line: D3D11's defaults equal fx_states.py's (blend_desc, dss_desc, rs_desc).
  const float f0[4] = {0, 0, 0, 0};
  const std::string def = StateJson("model\\def_material.fx:A=\"1\";", "normal_cf", 0, 5, nullptr, f0, 0xffffffffu,
                                    nullptr, 0, nullptr);
  std::string rt;
  for (int i = 0; i < 8; ++i) rt += i ? ",[0,2,1,1,2,1,1,15]" : "[0,2,1,1,2,1,1,15]";
  const std::string want =
      "{\"key\":\"model\\\\def_material.fx:A=\\\"1\\\";\",\"tech\":\"normal_cf\",\"pass\":0,\"flags\":5,"
      "\"blend\":{\"a2c\":0,\"ind\":0,\"rt\":[" + rt + "]},\"factor\":[0,0,0,0],\"mask\":4294967295,"
      "\"dss\":{\"de\":1,\"dwm\":1,\"df\":2,\"se\":0,\"srm\":255,\"swm\":255,\"ff\":[1,1,1,8],\"bf\":[1,1,1,8]},"
      "\"ref\":0,\"rs\":{\"fill\":3,\"cull\":3,\"fcc\":0,\"db\":0,\"dbc\":0,\"ssdb\":0,\"dce\":1,\"se\":0,\"ms\":0,"
      "\"aal\":0}}\n";
  bool dv = def == want;
  if (!dv) printf("     got  %s     want %s", def.c_str(), want.c_str());
  D3D11_BLEND_DESC bd = CD3D11_BLEND_DESC(CD3D11_DEFAULT());
  bd.AlphaToCoverageEnable = TRUE;
  bd.RenderTarget[0].BlendEnable = TRUE;
  bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
  bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
  bd.RenderTarget[1].RenderTargetWriteMask = 7;
  D3D11_DEPTH_STENCIL_DESC dd = CD3D11_DEPTH_STENCIL_DESC(CD3D11_DEFAULT());
  dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
  dd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
  dd.StencilEnable = TRUE;
  dd.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
  D3D11_RASTERIZER_DESC rd = CD3D11_RASTERIZER_DESC(CD3D11_DEFAULT());
  rd.FillMode = D3D11_FILL_WIREFRAME;
  rd.DepthBias = -5;
  rd.SlopeScaledDepthBias = 1.5f;
  rd.ScissorEnable = TRUE;
  const float f1[4] = {0.25f, 1, 0, 0.5f};
  const std::string s = StateJson("k", "lockon_shadows", 0, 3, &bd, f1, 0xf, &dd, 0x28, &rd);
  dv = dv && s.find("\"blend\":{\"a2c\":1,\"ind\":0,\"rt\":[[1,5,6,1,2,1,1,15],[0,2,1,1,2,1,1,7],") != std::string::npos &&
       s.find("\"factor\":[0.25,1,0,0.5],\"mask\":15,") != std::string::npos &&
       s.find("\"dss\":{\"de\":1,\"dwm\":0,\"df\":7,\"se\":1,\"srm\":255,\"swm\":255,\"ff\":[1,1,3,8],\"bf\":[1,1,1,8]},"
              "\"ref\":40,") != std::string::npos &&
       s.find("\"rs\":{\"fill\":2,\"cull\":3,\"fcc\":0,\"db\":-5,\"dbc\":0,\"ssdb\":1.5,\"dce\":1,\"se\":1,") !=
           std::string::npos &&
       s.back() == '\n' && std::count(s.begin(), s.end(), '\n') == 1;
  Check(dv, "gbuffer rec: state dump lines in fx_states.py's format (D3D11 defaults for null objects, escaped key)");
  // Drawn-stock reason lists (yaw profile): per frame, most frequent first, from index `first`.
  const char* const names[4] = {"executed", "late", "texture", "flags"};
  const uint64_t ra[4] = {0, 1, 0, 0}, rb[4] = {50, 21, 5, 20};
  const std::string rl = shrec::ReasonList(names, ra, rb, 4, 1, 10, 2);
  const std::string none = shrec::ReasonList(names, ra, ra, 4, 1, 10, 2);
  Check(rl == "late 2.00, flags 2.00, ..." && none == "none",
        "recorders: drawn-stock reasons per frame, most frequent first (ties by index), the rest elided");
  // Adaptive helpers: none for short jobs, one, then two; capped; all before the first measurement.
  Check(HelpersFor(-1, 2) == 2 && HelpersFor(400, 2) == 0 && HelpersFor(1500, 2) == 1 && HelpersFor(9000, 2) == 2 &&
            HelpersFor(9000, 1) == 1 && HelpersFor(9000, 0) == 0,
        "gbuffer rec: helpers per job follow the slot's measured work (capped by GBufferRecorderHelpers)");
}

// ---------------------------------------------------------------------------
// R73: the R61 hazard sequence on the G-buffer recorder's render-entry start
// ---------------------------------------------------------------------------
// R61 (shadow_rec.h): in the F10 map DCS resets the frame heap many times per
// frame without sorting the cascades' collections again; the job started at
// render entry on the last world frame's vector (generation current, no
// scene-change mark) and faulted in PreOne. gb_rec.h's OnRenderBody had the
// same start (StartJob(..., false)) without a check. Sequence: a mission
// restart outside the SceneChanging window, heap resets with no sort, the
// items' memory reused, the render entry, stage A with the helpers.
std::atomic<int> g_r73Faults{0};
struct R73Helper {
  Job* j;
  int t;
};
void R73HelperRun(R73Helper* h) {
  __try {
    PreChunks(*h->j, h->t);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_r73Faults.fetch_add(1);
    h->j->recycled.store(1);
  }
}
int R73Primary(Job* j) {  // the job's result, -1 faulted
  __try {
    return PreAndCommit(*j, defrec::Qpc());
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_r73Faults.fetch_add(1);
    return -1;
  }
}
bool R73Faults(const void* p) {  // reading p faults (what PreOne's [mat] / [item+0x10] did)
  __try {
    return *static_cast<const volatile uint64_t*>(p) == 0x1234 && false;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return true;
  }
}
// Stage A as JobMain runs it: BeginBuild, helpers (live threads) and the primary under SEH.
int R73StageA(Job* j, int helpers) {
  if (BeginBuild(*j) != kBuildOk) return j->result;
  ResetEvent(j->preGo);
  std::atomic<bool> go{false};
  R73Helper hs[kThreads];
  std::thread th[kThreads];
  for (int h = 1; h <= helpers && h < kThreads; ++h) {
    hs[h] = {j, h};
    th[h] = std::thread([&go, p = &hs[h]] {
      while (!go.load()) _mm_pause();
      R73HelperRun(p);
    });
  }
  go = true;
  const int r = R73Primary(j);
  for (int h = 1; h <= helpers && h < kThreads; ++h) th[h].join();
  return r;
}

void RestartF10Tests() {
  NgBuildPin pin;  // fake materials laid out for 2.9.31 (no real-install build leaks in)
  World* w = new World;
  w->Init();
  Tables t;
  AllocTables(t);
  TexTable tt;
  AllocTex(tt, 256);
  FakeView views[kTex], pages[kPages];
  for (int k = 0; k < kTex; ++k) w->SetView(k, &views[k]);
  for (int p = 0; p < kPages; ++p) w->SetPageSrv(p, &pages[p]);
  PubAll(t, *w);
  FillTex(tt, *w);
  // Saved globals.
  const bool sortPatched0 = shrec::g_sortPatched, on0 = g_on.load(), dis0 = g_disabled.load();
  shrec::SortObserverFn const obs0 = shrec::g_sortObserver2.load();
  void* const sortRg0 = g_sortRg.load();
  Job* const pub0 = g_jobPub[0].load();
  const int64_t scene0 = g_sceneChangeQpc.load();
  const uint64_t gen0 = g_graphSortGen.load();
  const uint64_t impl0 = g_implausible.load();
  Job* j = NewJob();
  bool ok = j != nullptr;
  // The G-buffer graph's collections as RenderGraph+0xa18 holds them (the slot's collection is 2 of 4).
  alignas(16) static uint8_t rg[0xa30] = {};
  alignas(16) static uint8_t arr[4 * 24] = {};
  *reinterpret_cast<uint8_t**>(rg + 0xa18) = arr;
  *reinterpret_cast<uint8_t**>(rg + 0xa20) = arr + sizeof(arr);
  void** out = reinterpret_cast<void**>(arr + 2 * 24);
  if (ok) {
    g_graphSortGen.store(0);
    j->armRg = rg;
    j->armIdx = 2;
    j->armVol = nullptr;
    j->armById = false;
    g_jobPub[0].store(j);
    g_sortRg.store(rg);
    shrec::g_sortPatched = true;
    shrec::g_sortObserver2 = &OnSorted;
    g_on = true;
    g_disabled = false;
    const double us = defrec::QpcToUs();
    // 1. Mission restart, 10 s ago (its containment window is over); the new mission's frames sort the vector.
    g_frameHeapGen.fetch_add(1);
    g_sceneChangeQpc.store(defrec::Qpc() - static_cast<int64_t>(10e6 / us));
    j->startState.store(kStartIdle);
    OnSorted(out);  // not armed: still noted
    ok = SortRecorded() && g_graphSortGen.load() == g_frameHeapGen.load() && EntryVectorFresh();
    // An armed job is still started by the sort (early start unchanged).
    j->startState.store(kStartArmed);
    OnSorted(out);
    ok = ok && j->startState.load() == kStartRun && j->vec == out && j->startedEarly;
    // Graph-wide (live R73: DCS refills some G-buffer collections without the sort in a parsed frame): another
    // collection's sort of the same graph counts.
    g_graphSortGen.store(0);
    ok = ok && !EntryVectorFresh();
    OnSorted(reinterpret_cast<void**>(arr + 1 * 24));
    ok = ok && EntryVectorFresh();
    // A vector outside the published graph's array (another graph's collection) is not noted.
    void* foreign[3] = {};
    g_graphSortGen.store(0);
    OnSorted(foreign);
    ok = ok && g_graphSortGen.load() == 0 && !EntryVectorFresh();
    OnSorted(out);
    ok = ok && EntryVectorFresh();
    // Normal frame order: resets, then the sort, then render entry: fresh (steady state: no skip).
    for (int f = 0; f < 3 && ok; ++f) {
      g_frameHeapGen.fetch_add(1);
      g_frameHeapGen.fetch_add(1);  // two resets per frame (R61 live: 2.00 resets/frame in flight)
      OnSorted(out);
      ok = EntryVectorFresh();
    }
    Check(ok, "R73 restart: the G-buffer sort observer notes every sort of the graph's collections (armed or not, any "
              "collection, not another graph's), still starts an armed job early, and a normal frame (resets, sorts, "
              "entry) passes the gate");
    // 2. F10-like: the frame heap reset, the vector not sorted again; the old items' memory reused.
    for (int r = 0; r < 3; ++r) g_frameHeapGen.fetch_add(1);
    int bad[3] = {-1, -1, -1};
    for (int i = 0, b = 0; i < kN && b < 3; ++i)
      if (w->kind[i] == 0 && i > 40 * b + 10) bad[b++] = i;
    ok = bad[2] >= 0;
    if (ok) {
      *reinterpret_cast<uint64_t*>(w->item[bad[0]] + 0x10) = 0xc600000005ull;      // R60's data address
      *reinterpret_cast<uint64_t*>(w->item[bad[1]] + 0x10) = 0xdead0000beef0000ull;  // non-canonical (R55)
      *reinterpret_cast<uint64_t*>(w->rend[bad[2]] + 0x10) = 0x3ull;                 // an item pointer of junk
    }
    const bool wouldFault = R73Faults(reinterpret_cast<void*>(0xc600000005ull)) &&
                            R73Faults(reinterpret_cast<void*>(0xdead0000beef0000ull)) &&
                            R73Faults(reinterpret_cast<void*>(0x13ull));
    // 3. Render entry: the armed job's collection was not sorted since the reset: not started.
    ok = ok && wouldFault && !EntryVectorFresh() && !EntryVectorFreshAt(true, 5, 8) && EntryVectorFreshAt(false, 5, 8);
    Check(ok, "R73 F10 map: after heap resets with no G-buffer sort, the collection is not started at render entry");
    // With no sort since the reset: an empty header names nothing (started as before, the pass stock), a non-empty
    // one is gated, an unreadable header counts as non-empty (gated).
    {
      void* one[1] = {};
      void* empty[3] = {one, one, one};
      void* none[3] = {};
      void* full[3] = {one, one + 1, one + 1};
      ok = VectorEmptyGuarded(empty) && VectorEmptyGuarded(none) && !VectorEmptyGuarded(full) &&
           !VectorEmptyGuarded(reinterpret_cast<void**>(0x10)) && !VectorEmptyGuarded(w->desc);
      Check(ok, "R73 render-entry gate: only a non-empty unsorted vector is skipped (empty and null headers start as "
                "before; an unreadable header is skipped)");
    }
    // 4. Started anyway (no sort hook: the old start path): stage A with two helpers on the recycled items.
    shrec::g_sortPatched = false;
    ok = EntryVectorFresh();  // without the hook: no record, the old behaviour
    InitJob(*j, *w, t, tt);
    j->heapGen = g_frameHeapGen.load();  // started now: the generation is current
    j->tStart = defrec::Qpc();
    j->recycled.store(0);
    const bool notContained = !HeapRecycled(*j) && !shrec::SceneChanging(j->tStart) &&
                              RecycledFilter(EXCEPTION_ACCESS_VIOLATION, *j) == EXCEPTION_CONTINUE_SEARCH;
    const int faults0 = g_r73Faults.load();
    const int res = R73StageA(j, kThreads - 1);
    ok = ok && notContained && g_r73Faults.load() == faults0 && res == kBuildRecycled && j->recycled.load() == 1 &&
         g_implausible.load() >= impl0 + 3;
    Check(ok, "R73 F10 map: G-buffer stage A on recycled items (unaligned / non-canonical material, junk item) "
              "drops the job without a fault (primary and helpers), where neither the heap nor the scene check "
              "contains one");
    // 5. Back in the world: sorted again, a healthy vector builds as before, no implausible item.
    w->Init();
    for (int k = 0; k < kTex; ++k) w->SetView(k, &views[k]);
    for (int p = 0; p < kPages; ++p) w->SetPageSrv(p, &pages[p]);
    shrec::g_sortPatched = true;
    OnSorted(out);
    InitJob(*j, *w, t, tt);
    j->heapGen = g_frameHeapGen.load();
    j->recycled.store(0);
    const uint64_t impl1 = g_implausible.load();
    const int res2 = R73StageA(j, kThreads - 1);
    ok = EntryVectorFresh() && res2 == kBuildOk && j->recycled.load() == 0 && g_implausible.load() == impl1 &&
         j->candCount > 0 && g_r73Faults.load() == faults0;
    Check(ok, "R73 back from F10: the sorted collection starts at render entry and builds as before (no "
              "implausible item in a healthy vector)");
  } else {
    Check(false, "R73: test job");
  }
  g_jobPub[0].store(pub0);
  g_sortRg.store(sortRg0);
  shrec::g_sortPatched = sortPatched0;
  shrec::g_sortObserver2 = obs0;
  g_on = on0;
  g_disabled = dis0;
  g_sceneChangeQpc.store(scene0);
  g_graphSortGen.store(gen0);
  if (j) {
    j->startState.store(kStartIdle);
    FreeJob(j);
  }
  FreeTex(tt);
  FreeTables(t);
  delete w;
}

// R129: the verify's latch rule and its difference decode (pure).
void R129VerifyTests() {
  {
    uint64_t run = 0;
    bool l[6];
    const int64_t seq[6] = {5, 0, 3, 4, 1, 0};
    for (int i = 0; i < 6; ++i) l[i] = gbrec::VerifyLatchStep(run, seq[i]);
    uint64_t run2 = 0;
    bool any2 = false;
    const int64_t seq2[7] = {1, 1, 0, 9, 9, 0, 1};
    for (int64_t v : seq2) any2 |= gbrec::VerifyLatchStep(run2, v);
    Check(!l[0] && !l[1] && !l[2] && !l[3] && l[4] && !l[5] && run == 0 && !any2 && run2 == 1 &&
              gbrec::kLatchRun == 3,
          "gbuffer rec verify (R129): unexplained differences latch only in 3 consecutive compares of an execution; "
          "a clean compare resets the run (R127: one single-pixel compare latched the shipped recorder off)");
  }
  {
    using gbverify::TexelMaxDelta;
    const uint8_t a8[2] = {10, 200}, b8[2] = {13, 199};
    const float fa = 0.5f, fb = 0.625f, fnan = std::nanf("");
    uint8_t ra[4], rb[4], rn[4];
    memcpy(ra, &fa, 4);
    memcpy(rb, &fb, 4);
    memcpy(rn, &fnan, 4);
    const uint16_t h1[2] = {0x3c00, 0x0001}, h2[2] = {0xc000, 0x0001};  // (1, 2^-24) vs (-2, 2^-24)
    const double dn = TexelMaxDelta(DXGI_FORMAT_R8G8_UNORM, a8, b8);
    const double df = TexelMaxDelta(DXGI_FORMAT_D32_FLOAT, ra, rb);
    const double dh = TexelMaxDelta(DXGI_FORMAT_R16G16_FLOAT, reinterpret_cast<const uint8_t*>(h1),
                                    reinterpret_cast<const uint8_t*>(h2));
    const double dx = TexelMaxDelta(DXGI_FORMAT_R32_FLOAT, ra, rn);
    const double du = TexelMaxDelta(DXGI_FORMAT_R10G10B10A2_UNORM, ra, rb);
    Check(std::fabs(dn - 3.0 / 255.0) < 1e-12 && df == 0.125 && dh == 3.0 && dx == 1e30 && du == -1.0 &&
              gbverify::HalfToFloat(0x0001) == std::ldexp(1.0f, -24) && gbverify::HalfToFloat(0xc000) == -2.0f,
          "gbuffer verify (R129): the largest component difference per format (UNORM8 /255, half, float; NaN on one "
          "side = gross; R10G10B10A2 not decoded)");
  }
}

void Run() {
  if (HMODULE gc = dcsinstall::LoadBinary(L"GraphicsCore.dll")) {
    Check(!CollBuildWhy(reinterpret_cast<uint8_t*>(gc)), "gbuffer rec: installed GraphicsCore collection layout is recognized");
    FreeLibrary(gc);
  } else {
    dcsinstall::Skip("gbuffer rec collection layout");
  }
  PureTests();
  R129VerifyTests();
  TexTableTests();
  srtest::Compiler c;
  if (!c.Load()) {
    Check(false, "gbuffer rec: d3dcompiler_47 for the reflection tests");
  } else {
    grtest::AnalyseTests(c);
    grtest::ProbeLeanMemoTests(c);
  }
  KeyCheckTests();
  ProbeBackoffTests();
  KeyVariantTests();
  PoolAndDumpTests();
  JobTests();
  RestartF10Tests();
  if (c.compile) {
    grtest::DeviceTests(c);
    srtest::EmulatedRun emu("gbuffer rec device tests");
    grtest::DeviceTests(c);
  }
  printf("     sizeof(gbrec::Job) = %.1f MB\n", sizeof(Job) / 1048576.0);
}

}  // namespace grtest
