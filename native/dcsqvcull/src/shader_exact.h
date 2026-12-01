// Exact replacements for stock DCS shaders ([ShaderExact], all keys default 0: nothing installed).
//
// Each key swaps a family of DCS's own shaders for a rewrite that computes the same bits with less work. The
// rewrite is made from the bytecode DCS hands to Create*Shader (dxbc_patch.h: one precise instruction pattern per
// fix, checked by data flow; a blob that does not match in every detail keeps DCS's shader), so it follows whatever
// variant this installation compiled, mod or no mod.
//
//   [ShaderExact]
//   BuildingSway=1            varyhouse5.1 / varyhouselod5.1 vertex shaders (G-buffer, cascade and flat shadows,
//                             forward, FLIR, map): the rotation / sway chains (two sincos pairs, the period divide,
//                             the 2D rotations) of the current and of the previous-frame position run only for a
//                             material whose sway bits (64, 128) are set. Otherwise the position is the stock
//                             select's "not set" side: the same register copy.
//   BuildingInstanceSearch=1  merged-instance building vertex shaders (transform_vertinstanser): the 17 unrolled
//                             probes of the item search become a loop that leaves after the first probe that began
//                             with hi - lo <= 1. Every later stock probe recomputes exactly that state (integer
//                             logic, same loads).
//   BuildingShadowAlpha=1     varyhouselod5.1 cascade-shadow pixel shader: the anisotropic diffuse sample and its
//                             alpha discard run only for primitives whose alpha-test bit (8) is set. The bit is a
//                             per-primitive constant input, so every pixel of a 2x2 block takes the same side and
//                             the sample's implicit derivatives (its mip and anisotropy) are the stock ones.
//
// Proof: tools/shader_exact (sx_equiv): stock against rewritten on the same inputs, every output register of every
// vertex and the depth / coverage of every pixel, on WARP and on the GPU; negative controls included.
//
// Mechanism. Two hooks on d3d11's device table (CreateVertexShader, CreatePixelShader; installed the first time a
// key is on, then kept): DCS always gets its own shader object; when the bytes match a pattern, the rewrite is
// created beside it and the pair is remembered (the stock object is kept alive so its address cannot be reused;
// pairs whose stock object DCS has released are dropped on the worker). At bind time the split filter
// (split_filter.h: every VSSetShader / PSSetShader of DCS's renderer, and the context-table hooks for other
// callers) asks MapVs / MapPs and binds the rewrite instead while the key is on. Anything that does not pass
// through there keeps the stock shader: always the stock picture. Turning a key off or on is immediate for the
// shaders seen since the hooks went in (an ini reload, the engine kill switch); a key first turned on in flight
// acts on the shaders DCS creates from then on (the next mission load).
// Needs [D3D] SplitFilter=1 (the shipped setting). Included once from main.cpp before split_filter.h.
//
// DEVELOPMENT ONLY, never in a shipped ini: [ShaderExactDev] Ablate=<family>:<cull|ps|vspos> swaps one shader family
// for an ablation (dxbc_patch.h Ablate: the picture is WRONG on purpose) to measure what the family's vertex work,
// pixel work or whole draws cost; Families=<file> names the "<dxbc id>,<family>" list (tools/shader_exact/
// families.py). It rides on the same pairs and bind mapping, so it is also the positive control of an A/B rig.
//
// Live check: [Suite] ShaderExactVerify=N (default 0). For each replaced shader, at N of DCS's own draws:
//  - vertex shaders: DCS's shader and the rewrite are run in the same frame on the last draw's bound buffers and
//    constants (256 vertex ids x 8 instance ids, stream output, nothing rasterised) and every output word is compared;
//  - the shadow pixel shader: the draw's vertices are rasterised as 32 batches of triangles with each of the two
//    pixel shaders, depth writes off, and the pixels that survive the discard are counted per batch (occlusion
//    queries): the counts must be equal.
// DCS's state is put back after each check. A new value of N starts a new round.
#pragma once

#include "dxbc_patch.h"

namespace perfmon {
ID3D11Device* DcsDevice();
}
namespace chainfast {
bool AcquirePrivate(ID3D11Device** d, ID3D11DeviceContext** c);
}
// gap_ablate.h ([GapDev], development only): shader ids by object pointer, taken at creation through these hooks.
namespace gap {
extern std::atomic<bool> g_enabled;
void NoteCreate(int stage, const void* code, SIZE_T n, void* obj);
}

namespace sx {

constexpr int kFixes = 3;
const char* const kFixName[kFixes] = {"building sway (BuildingSway)", "building instance search (BuildingInstanceSearch)",
                                      "building shadow alpha (BuildingShadowAlpha)"};
constexpr uint32_t kAll = dxbcp::kSway | dxbcp::kProbes | dxbcp::kShadowTex;
constexpr uint32_t kSlots = 4096;  // open addressing, never more than half full
constexpr uint32_t kMaxEntries = 2048;
constexpr SIZE_T kMaxBytes = 1u << 20;

struct Entry {
  std::atomic<void*> stock{nullptr};  // DCS's object (one reference of ours); null once retired
  std::atomic<void*> cur{nullptr};    // the rewrite in use, null = stock
  std::atomic<uint32_t> curMask{0};
  bool vs = true;
  uint32_t possible = 0;              // the fixes this blob takes
  ID3D11Device* dev = nullptr;        // one reference
  ID3D11ClassLinkage* linkage = nullptr;  // the class linkage DCS created the shader with (one reference), or null
  std::vector<uint8_t> code;          // DCS's bytes
  void* variant[8] = {};              // by applied mask (one reference each)
  int family = -1;                    // [ShaderExactDev]: index in g_familyNames, -1 none
  void* ablate[4] = {};               // by dxbcp::Ablation (one reference each)
  // [Suite] ShaderExactVerify (render thread only)
  int verified = 0, soState = 0;      // soState: 0 not built, 1 ready, -1 not verifiable
  std::vector<dxbcp::SigElement> outs;
  UINT soStride = 0;
  ID3D11GeometryShader* gsStock = nullptr;
  ID3D11GeometryShader* gsVar[8] = {};
};

std::atomic<Entry*> g_slots[kSlots];
std::atomic<bool> g_live{false};       // some key is on and a pair exists
std::atomic<uint32_t> g_want{0};
std::atomic<uint32_t> g_gen{0};        // bumped whenever a mapping may have changed
std::atomic<uint64_t> g_draws[kFixes], g_binds[kFixes];
std::atomic<uint64_t> g_abBinds{0};  // [ShaderExactDev]: binds of an ablation
uint32_t g_boundVs = 0, g_boundPs = 0;  // render thread: fixes of the rewrite bound on DCS's context
Entry* g_boundVsE = nullptr;            // render thread: their pairs
Entry* g_boundPsE = nullptr;
thread_local bool t_bypass = false;     // the verification binds DCS's own objects
std::mutex g_mutex;                    // entries list, variants
std::vector<Entry*> g_entries;
uint32_t g_used = 0;                   // slots ever taken
uint64_t g_seen[2] = {}, g_matched = 0, g_refused = 0, g_retired = 0, g_parseUs = 0;
bool g_fullLogged = false;

void** g_hookSlot[2] = {};
void* g_orig[2] = {};
std::atomic<bool> g_installed{false};

inline uint32_t Gen() { return g_gen.load(std::memory_order_relaxed); }
inline uint32_t Hash(void* p) {
  uint64_t x = reinterpret_cast<uintptr_t>(p) >> 4;
  x *= 0x9e3779b97f4a7c15ull;
  return static_cast<uint32_t>(x >> 40) & (kSlots - 1);
}
// The object to bind for DCS's shader `s`: its rewrite while a key that applies is on, else `s`.
inline void* Lookup(void* s, uint32_t* mask, Entry** entry = nullptr) {
  *mask = 0;
  if (entry) *entry = nullptr;
  if (!s || !g_live.load(std::memory_order_relaxed) || t_bypass) return s;
  for (uint32_t i = Hash(s);; i = (i + 1) & (kSlots - 1)) {
    Entry* e = g_slots[i].load(std::memory_order_acquire);
    if (!e) return s;
    if (e->stock.load(std::memory_order_relaxed) != s) continue;
    void* v = e->cur.load(std::memory_order_acquire);
    if (!v) return s;
    *mask = e->curMask.load(std::memory_order_relaxed);
    if (entry) *entry = e;
    return v;
  }
}
inline void CountBind(uint32_t m) {
  for (int i = 0; i < kFixes; ++i)
    if ((m >> i) & 1) g_binds[i].fetch_add(1, std::memory_order_relaxed);
  if (m & 8) g_abBinds.fetch_add(1, std::memory_order_relaxed);
}
// `track`: the call is on DCS's immediate context (the draw count follows what is bound there).
inline ID3D11VertexShader* MapVs(ID3D11VertexShader* s, bool track) {
  uint32_t m;
  Entry* e;
  void* r = Lookup(s, &m, &e);
  if (track && !t_bypass) g_boundVs = m, g_boundVsE = e;
  if (m) CountBind(m);
  return static_cast<ID3D11VertexShader*>(r);
}
inline ID3D11PixelShader* MapPs(ID3D11PixelShader* s, bool track) {
  uint32_t m;
  Entry* e;
  void* r = Lookup(s, &m, &e);
  if (track && !t_bypass) g_boundPs = m, g_boundPsE = e;
  if (m) CountBind(m);
  return static_cast<ID3D11PixelShader*>(r);
}
// One draw through DX11Renderer::draw (split_filter.h: its topology call). The terrain module's instanced
// indirect draws (most building draws) do not pass there: the bind count is the complete one.
inline void CountDraw() {
  const uint32_t m = g_boundVs | g_boundPs;
  if (!m) return;
  for (int i = 0; i < kFixes; ++i)
    if ((m >> i) & 1) g_draws[i].fetch_add(1, std::memory_order_relaxed);
}

using CreateFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, void**);

// [ShaderExactDev] state (g_mutex)
std::unordered_map<std::string, int> g_familyOf;  // dxbc id (32 hex digits) -> family
std::vector<std::string> g_familyNames;
int g_abFamily = -1, g_abMode = 0;
inline void LoadFamilies(const std::wstring& file) {
  FILE* f = nullptr;
  if (file.empty() || _wfopen_s(&f, file.c_str(), L"r") != 0 || !f) return;
  char line[256];
  while (fgets(line, sizeof(line), f)) {
    char* comma = strchr(line, ',');
    if (!comma || comma - line != 32) continue;
    std::string fam(comma + 1);
    while (!fam.empty() && (fam.back() == '\n' || fam.back() == '\r' || fam.back() == ' ')) fam.pop_back();
    int idx = -1;
    for (size_t i = 0; i < g_familyNames.size(); ++i)
      if (g_familyNames[i] == fam) idx = static_cast<int>(i);
    if (idx < 0) g_familyNames.push_back(fam), idx = static_cast<int>(g_familyNames.size()) - 1;
    g_familyOf[std::string(line, 32)] = idx;
  }
  fclose(f);
  Log("shader exact dev: %zu shaders in %zu families read from %ls", g_familyOf.size(), g_familyNames.size(), file.c_str());
}

// ---------------------------------------------------------------------------
// [Suite] ShaderExactVerify: same-frame checks on DCS's own draws (render thread)
// ---------------------------------------------------------------------------
std::atomic<int> g_verifyPer{0};
std::atomic<uint64_t> g_vDraws{0}, g_vItems{0}, g_vWords{0}, g_vDiff{0}, g_vNan{0}, g_vSkipped{0};
std::atomic<uint64_t> g_pDraws{0}, g_pBatches{0}, g_pPixels{0}, g_pDiff{0};
constexpr UINT kVerVerts = 256, kVerInst = 8, kPsBatches = 32, kPsBatchVerts = 96, kPsInst = 4;
ID3D11Buffer* g_vSo[2] = {};
ID3D11Buffer* g_vStage[2] = {};
UINT g_vBytes = 0;
ID3D11DepthStencilState* g_pDss = nullptr;
ID3D11Query* g_pQuery[kPsBatches][2] = {};
std::atomic<bool> g_verifyFirstLogged{false};

inline bool IsNanWord(uint32_t w) { return (w & 0x7f800000u) == 0x7f800000u && (w & 0x007fffffu) != 0; }

// Stream-output shaders for DCS's vertex shader and its rewrite. Only for shaders without vertex-buffer inputs.
inline bool VerifyPrepareVs(Entry* e, uint32_t mask) {
  if (e->soState < 0 || !e->vs) return false;
  if (e->soState == 0) {
    e->soState = -1;
    std::vector<dxbcp::SigElement> ins;
    if (!dxbcp::Signature(e->code.data(), e->code.size(), "ISGN", &ins) ||
        !dxbcp::Signature(e->code.data(), e->code.size(), "OSGN", &e->outs) || e->outs.empty())
      return false;
    for (const auto& i : ins)
      if (i.sysValue != 6 && i.sysValue != 8) return false;  // SV_VertexID, SV_InstanceID only
    e->soStride = 0;
    for (const auto& o : e->outs) e->soStride += 4 * static_cast<UINT>(__popcnt(o.mask));
    e->soState = 1;
  }
  std::vector<D3D11_SO_DECLARATION_ENTRY> decl;
  for (const auto& o : e->outs)
    decl.push_back({0, o.name.c_str(), o.index, 0, static_cast<BYTE>(__popcnt(o.mask)), 0});
  if (!e->gsStock &&
      FAILED(e->dev->CreateGeometryShaderWithStreamOutput(e->code.data(), e->code.size(), decl.data(),
                                                          static_cast<UINT>(decl.size()), &e->soStride, 1,
                                                          D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &e->gsStock))) {
    e->soState = -1;
    return false;
  }
  if (!e->gsVar[mask]) {
    std::vector<uint8_t> out;
    dxbcp::Result r;
    if (!dxbcp::Rewrite(e->code.data(), e->code.size(), mask, &out, &r) || (r.applied & 7) != mask ||
        FAILED(e->dev->CreateGeometryShaderWithStreamOutput(out.data(), out.size(), decl.data(),
                                                            static_cast<UINT>(decl.size()), &e->soStride, 1,
                                                            D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &e->gsVar[mask]))) {
      e->soState = -1;
      return false;
    }
  }
  const UINT need = e->soStride * kVerVerts * kVerInst;
  if (need > g_vBytes) {
    for (int k = 0; k < 2; ++k) {
      if (g_vSo[k]) g_vSo[k]->Release(), g_vSo[k] = nullptr;
      if (g_vStage[k]) g_vStage[k]->Release(), g_vStage[k] = nullptr;
      D3D11_BUFFER_DESC a{need, D3D11_USAGE_DEFAULT, D3D11_BIND_STREAM_OUTPUT};
      D3D11_BUFFER_DESC b{need, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
      if (FAILED(e->dev->CreateBuffer(&a, nullptr, &g_vSo[k])) || FAILED(e->dev->CreateBuffer(&b, nullptr, &g_vStage[k]))) {
        g_vBytes = 0;
        return false;
      }
    }
    g_vBytes = need;
  }
  return true;
}

inline void VerifyVs(ID3D11DeviceContext* c, Entry* e) {
  ID3D11VertexShader* variant = static_cast<ID3D11VertexShader*>(e->cur.load(std::memory_order_acquire));
  ID3D11VertexShader* stock = static_cast<ID3D11VertexShader*>(e->stock.load(std::memory_order_relaxed));
  const uint32_t mask = e->curMask.load(std::memory_order_relaxed) & 7;
  ID3D11HullShader* hs = nullptr;
  UINT n = 0;
  c->HSGetShader(&hs, nullptr, &n);
  if (hs) hs->Release();
  if (!variant || !stock || !mask || hs || !VerifyPrepareVs(e, mask)) {
    ++e->verified;
    g_vSkipped.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  ID3D11GeometryShader* gs0 = nullptr;
  ID3D11VertexShader* vs0 = nullptr;
  ID3D11Buffer* so0[4] = {};
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  c->GSGetShader(&gs0, nullptr, &n);
  c->VSGetShader(&vs0, nullptr, &n);
  c->SOGetTargets(4, so0);
  c->IAGetPrimitiveTopology(&topo);
  const uint32_t keepVs = g_boundVs;
  Entry* keepE = g_boundVsE;
  t_bypass = true;
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
  for (int k = 0; k < 2; ++k) {
    const UINT zero = 0;
    c->VSSetShader(k ? variant : stock, nullptr, 0);
    c->GSSetShader(k ? e->gsVar[mask] : e->gsStock, nullptr, 0);
    c->SOSetTargets(1, &g_vSo[k], &zero);
    c->DrawInstanced(kVerVerts, kVerInst, 0, 0);
  }
  const UINT append[4] = {~0u, ~0u, ~0u, ~0u};
  c->SOSetTargets(4, so0, append);
  c->GSSetShader(gs0, nullptr, 0);
  c->IASetPrimitiveTopology(topo);
  c->VSSetShader(vs0, nullptr, 0);
  t_bypass = false;
  g_boundVs = keepVs, g_boundVsE = keepE;
  if (gs0) gs0->Release();
  if (vs0) vs0->Release();
  for (auto* b : so0)
    if (b) b->Release();
  const UINT bytes = e->soStride * kVerVerts * kVerInst;
  D3D11_MAPPED_SUBRESOURCE m[2] = {};
  D3D11_BOX box{0, 0, 0, bytes, 1, 1};
  c->CopySubresourceRegion(g_vStage[0], 0, 0, 0, 0, g_vSo[0], 0, &box);
  c->CopySubresourceRegion(g_vStage[1], 0, 0, 0, 0, g_vSo[1], 0, &box);
  if (SUCCEEDED(c->Map(g_vStage[0], 0, D3D11_MAP_READ, 0, &m[0]))) {
    if (SUCCEEDED(c->Map(g_vStage[1], 0, D3D11_MAP_READ, 0, &m[1]))) {
      std::vector<char> isFloat;
      for (const auto& o : e->outs)
        for (unsigned k = 0; k < __popcnt(o.mask); ++k) isFloat.push_back(o.compType == 3);
      const uint32_t* a = static_cast<const uint32_t*>(m[0].pData);
      const uint32_t* b = static_cast<const uint32_t*>(m[1].pData);
      const UINT words = e->soStride / 4;
      uint64_t diff = 0, nan = 0;
      for (UINT v = 0; v < kVerVerts * kVerInst; ++v) {
        int cls = 0;
        for (UINT w = 0; w < words; ++w) {
          const uint32_t x = a[v * words + w], y = b[v * words + w];
          if (x == y) continue;
          if (isFloat[w] && IsNanWord(x) && IsNanWord(y)) cls = cls ? cls : 1;
          else cls = 2;
        }
        if (cls == 1) ++nan;
        if (cls == 2) ++diff;
      }
      g_vDraws.fetch_add(1, std::memory_order_relaxed);
      g_vItems.fetch_add(kVerVerts * kVerInst, std::memory_order_relaxed);
      g_vWords.fetch_add(static_cast<uint64_t>(words) * kVerVerts * kVerInst, std::memory_order_relaxed);
      g_vDiff.fetch_add(diff, std::memory_order_relaxed);
      g_vNan.fetch_add(nan, std::memory_order_relaxed);
      c->Unmap(g_vStage[1], 0);
    }
    c->Unmap(g_vStage[0], 0);
  }
  ++e->verified;
}

// The shadow pixel shader on the draw's own vertices: surviving pixels per batch, DCS's shader against the rewrite.
inline void VerifyPs(ID3D11DeviceContext* c, Entry* e) {
  ID3D11PixelShader* variant = static_cast<ID3D11PixelShader*>(e->cur.load(std::memory_order_acquire));
  ID3D11PixelShader* stock = static_cast<ID3D11PixelShader*>(e->stock.load(std::memory_order_relaxed));
  ID3D11HullShader* hs = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  UINT n = 0;
  c->HSGetShader(&hs, nullptr, &n);
  c->GSGetShader(&gs, nullptr, &n);
  bool ok = variant && stock && !hs && !gs;
  if (hs) hs->Release();
  if (gs) gs->Release();
  if (ok && !g_pDss) {
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    ok = SUCCEEDED(e->dev->CreateDepthStencilState(&dd, &g_pDss));
    D3D11_QUERY_DESC qd{D3D11_QUERY_OCCLUSION, 0};
    for (UINT b = 0; ok && b < kPsBatches; ++b)
      for (int k = 0; ok && k < 2; ++k) ok = SUCCEEDED(e->dev->CreateQuery(&qd, &g_pQuery[b][k]));
  }
  ++e->verified;
  if (!ok || !g_pQuery[kPsBatches - 1][1]) {
    g_vSkipped.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  ID3D11DepthStencilState* dss0 = nullptr;
  ID3D11PixelShader* ps0 = nullptr;
  UINT ref0 = 0;
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  c->OMGetDepthStencilState(&dss0, &ref0);
  c->PSGetShader(&ps0, nullptr, &n);
  c->IAGetPrimitiveTopology(&topo);
  const uint32_t keepPs = g_boundPs;
  Entry* keepE = g_boundPsE;
  t_bypass = true;
  c->OMSetDepthStencilState(g_pDss, 0);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  for (UINT b = 0; b < kPsBatches; ++b)
    for (int k = 0; k < 2; ++k) {
      c->PSSetShader(k ? variant : stock, nullptr, 0);
      c->Begin(g_pQuery[b][k]);
      c->DrawInstanced(kPsBatchVerts, kPsInst, b * kPsBatchVerts, 0);
      c->End(g_pQuery[b][k]);
    }
  c->PSSetShader(ps0, nullptr, 0);
  c->IASetPrimitiveTopology(topo);
  c->OMSetDepthStencilState(dss0, ref0);
  t_bypass = false;
  g_boundPs = keepPs, g_boundPsE = keepE;
  if (dss0) dss0->Release();
  if (ps0) ps0->Release();
  uint64_t px = 0, bad = 0;
  for (UINT b = 0; b < kPsBatches; ++b) {
    UINT64 v[2] = {};
    for (int k = 0; k < 2; ++k) {
      int spins = 0;
      while (c->GetData(g_pQuery[b][k], &v[k], sizeof(UINT64), 0) == S_FALSE && ++spins < 20000) SwitchToThread();
    }
    px += v[0];
    if (v[0] != v[1]) ++bad;
  }
  g_pDraws.fetch_add(1, std::memory_order_relaxed);
  g_pBatches.fetch_add(kPsBatches, std::memory_order_relaxed);
  g_pPixels.fetch_add(px, std::memory_order_relaxed);
  g_pDiff.fetch_add(bad, std::memory_order_relaxed);
}

// Render thread, before DCS's renderer binds another vertex or pixel shader on its context (split_filter.h): the
// shaders still bound and their buffers are those of the draw DCS has just issued.
inline void VerifyAtDraw(ID3D11DeviceContext* c) {
  const int per = g_verifyPer.load(std::memory_order_relaxed);
  if (per <= 0 || t_bypass) return;
  Entry* ev = g_boundVsE;
  Entry* ep = g_boundPsE;
  if (ev && ev->verified < per) VerifyVs(c, ev);
  // the pixel check draws with the bound vertex shader: only one that takes no vertex buffers
  if (ep && ep->verified < per && ev && ev->soState == 1) VerifyPs(c, ep);
}

inline bool CopyGuarded(const void* p, size_t n, uint8_t* out) {
  __try {
    memcpy(out, p, n);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// g_mutex held. Points the entry at the rewrite for `want` (creating it on first use), or at stock.
inline void Select(Entry* e, uint32_t want) {
  const uint32_t m = want & e->possible;
  void* v = nullptr;
  uint32_t applied = 0;
  if (g_abMode && e->family >= 0 && e->family == g_abFamily && (g_abMode == dxbcp::kAbConstPs) != e->vs) {
    if (!e->ablate[g_abMode]) {  // development only: the family's ablation instead of DCS's shader
      std::vector<uint8_t> out;
      void* obj = nullptr;
      if (dxbcp::Ablate(e->code.data(), e->code.size(), g_abMode, &out) &&
          SUCCEEDED(reinterpret_cast<CreateFn>(g_orig[e->vs ? 0 : 1])(e->dev, out.data(), out.size(), e->linkage, &obj)))
        e->ablate[g_abMode] = obj;
    }
    if (e->ablate[g_abMode]) {
      e->curMask.store(8, std::memory_order_relaxed);
      e->cur.store(e->ablate[g_abMode], std::memory_order_release);
      return;
    }
  }
  if (m) {
    std::vector<uint8_t> out;
    dxbcp::Result r;
    if (dxbcp::Rewrite(e->code.data(), e->code.size(), m, &out, &r)) {
      applied = r.applied & 7;
      if (!e->variant[applied]) {
        void* obj = nullptr;
        const HRESULT hr = reinterpret_cast<CreateFn>(g_orig[e->vs ? 0 : 1])(e->dev, out.data(), out.size(), e->linkage, &obj);
        if (SUCCEEDED(hr) && obj) {
          e->variant[applied] = obj;
        } else {
          ++g_refused;
          Log("shader exact: d3d11 refused a rewritten %s shader (%zu bytes, fixes 0x%x, hr 0x%08lx): it stays stock",
              e->vs ? "vertex" : "pixel", out.size(), applied, static_cast<unsigned long>(hr));
          e->possible &= ~applied;
          applied = 0;
        }
      }
      v = applied ? e->variant[applied] : nullptr;
    }
  }
  e->curMask.store(v ? applied : 0, std::memory_order_relaxed);
  e->cur.store(v, std::memory_order_release);
}

// Any thread (DCS's creating thread). `shader` is the object DCS received.
inline void Note(int stage, ID3D11Device* dev, const void* code, SIZE_T n, ID3D11ClassLinkage* linkage, void* shader) {
  if (!code || n < 64 || n > kMaxBytes) return;
  std::vector<uint8_t> b(n);
  if (!CopyGuarded(code, n, b.data())) return;
  LARGE_INTEGER t0, t1, f;
  QueryPerformanceCounter(&t0);
  std::vector<uint8_t> out;
  dxbcp::Result r;
  const bool hit = dxbcp::Rewrite(b.data(), b.size(), kAll, &out, &r);
  QueryPerformanceCounter(&t1);
  QueryPerformanceFrequency(&f);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_parseUs += static_cast<uint64_t>((t1.QuadPart - t0.QuadPart) * 1000000 / f.QuadPart);
  ++g_seen[stage];
  int family = -1;
  if (!g_familyOf.empty()) {
    char id[33];
    for (int k = 0; k < 16; ++k) sprintf_s(id + 2 * k, 3, "%02x", b[4 + k]);
    const auto it = g_familyOf.find(std::string(id, 32));
    if (it != g_familyOf.end()) family = it->second;
  }
  if (!hit && family < 0) return;
  if (g_entries.size() >= kMaxEntries || g_used >= kSlots / 2) {
    if (!g_fullLogged) Log("shader exact: pair table full (%zu): further shaders stay stock", g_entries.size());
    g_fullLogged = true;
    return;
  }
  Entry* e = new Entry;
  e->vs = stage == 0;
  e->possible = hit ? (r.applied & 7) : 0;
  e->family = family;
  e->dev = dev;
  dev->AddRef();
  e->linkage = linkage;  // DCS's effects pass one for every shader; the rewrite is created with the same
  if (linkage) linkage->AddRef();
  e->code.swap(b);
  static_cast<IUnknown*>(shader)->AddRef();
  Select(e, g_want.load(std::memory_order_relaxed));
  e->stock.store(shader, std::memory_order_release);
  uint32_t i = Hash(shader);
  while (g_slots[i].load(std::memory_order_relaxed)) i = (i + 1) & (kSlots - 1);
  g_slots[i].store(e, std::memory_order_release);
  ++g_used;
  g_entries.push_back(e);
  ++g_matched;
  if (g_want.load(std::memory_order_relaxed) || g_abMode) g_live.store(true, std::memory_order_release);
}

template <int I>
HRESULT STDMETHODCALLTYPE HCreate(ID3D11Device* d, const void* code, SIZE_T n, ID3D11ClassLinkage* l, void** out) {
  const HRESULT r = reinterpret_cast<CreateFn>(g_orig[I])(d, code, n, l, out);
  if (SUCCEEDED(r) && out && *out) gap::NoteCreate(I, code, n, *out);  // [GapDev] (development only): the shader's id by object
  if (SUCCEEDED(r) && out && *out && g_installed.load(std::memory_order_relaxed)) Note(I, d, code, n, l, *out);
  return r;
}
void* const kHook[2] = {reinterpret_cast<void*>(&HCreate<0>), reinterpret_cast<void*>(&HCreate<1>)};
constexpr int kDeviceSlot[2] = {12, 15};  // ID3D11Device::CreateVertexShader, CreatePixelShader

inline bool Install() {
  // d3d11 keeps one device table for every device of the process: DCS's device, or the module's private one
  // while DCS's is not known yet.
  ID3D11Device* dev = perfmon::DcsDevice();
  if (!dev) {
    ID3D11Device* priv = nullptr;
    if (!chainfast::AcquirePrivate(&priv, nullptr) || !priv) return false;
    dev = priv;
    dev->AddRef();
  }
  void** vt = *reinterpret_cast<void***>(dev);
  const HMODULE d3d = GetModuleHandleW(L"d3d11.dll");
  int n = 0;
  for (int i = 0; i < 2; ++i) {
    void** slot = &vt[kDeviceSlot[i]];
    void* cur = SlotOriginal(slot);
    HMODULE owner = nullptr;
    if (*slot != cur ||
        !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(cur), &owner) ||
        owner != d3d)
      continue;  // someone else's hook is there: left alone, that stage stays stock
    g_orig[i] = cur;
    if (HookSlot(slot, kHook[i], nullptr)) g_hookSlot[i] = slot, ++n;
  }
  dev->Release();
  g_installed.store(true, std::memory_order_release);
  Log("shader exact: %d of 2 device create entries hooked (vertex %s, pixel %s)", n, g_hookSlot[0] ? "yes" : "no",
      g_hookSlot[1] ? "yes" : "no");
  return true;
}

// g_mutex held. Pairs whose stock object only we still hold: DCS released it.
inline void Sweep() {
  for (Entry* e : g_entries) {
    IUnknown* s = static_cast<IUnknown*>(e->stock.load(std::memory_order_relaxed));
    if (!s) continue;
    s->AddRef();
    if (s->Release() != 1) continue;
    e->cur.store(nullptr, std::memory_order_release);
    e->stock.store(nullptr, std::memory_order_release);
    MemoryBarrier();
    s->Release();
    for (void*& v : e->variant)
      if (v) static_cast<IUnknown*>(v)->Release(), v = nullptr;
    for (void*& v : e->ablate)
      if (v) static_cast<IUnknown*>(v)->Release(), v = nullptr;
    if (e->dev) e->dev->Release(), e->dev = nullptr;
    if (e->linkage) e->linkage->Release(), e->linkage = nullptr;
    if (e->gsStock) e->gsStock->Release(), e->gsStock = nullptr;
    for (auto*& g : e->gsVar)
      if (g) g->Release(), g = nullptr;
    std::vector<uint8_t>().swap(e->code);
    ++g_retired;
  }
}

// Worker thread, every loop pass. `want`: bit 0 BuildingSway, bit 1 BuildingInstanceSearch, bit 2
// BuildingShadowAlpha; 0 with the engine kill switch. `splitFilter`: the bind path exists.
inline void Apply(uint32_t want, bool splitFilter, int verifyPer = 0, const std::wstring& ablate = L"",
                  const std::wstring& familyFile = L"") {
  static ULONGLONG lastLog = 0, lastSweep = 0;
  static uint64_t lastDraws[kFixes] = {}, lastBinds[kFixes] = {};
  static uint32_t lastReplaced[kFixes] = {~0u, ~0u, ~0u};
  static bool warned = false;
  want &= kAll;
  static std::wstring lastAblate;
  if (!want && ablate.empty() && !g_installed.load() && !gap::g_enabled.load()) return;
  if (!g_installed.load()) {
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (g_familyOf.empty()) LoadFamilies(familyFile);
    }
    if (!splitFilter) {
      if (!warned) Log("shader exact: off, it needs [D3D] SplitFilter=1 (keys 0x%x ignored)", want);
      warned = true;
      return;
    }
    if (!Install()) return;
  }
  const ULONGLONG now = GetTickCount64();
  if (want != g_want.load() || ablate != lastAblate) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_want.store(want);
    if (ablate != lastAblate) {  // "<family>:<cull|ps|vspos>", empty = none
      lastAblate = ablate;
      g_abFamily = -1, g_abMode = 0;
      const size_t colon = ablate.find(L':');
      if (colon != std::wstring::npos) {
        std::string fam;
        for (size_t k = 0; k < colon; ++k) fam.push_back(static_cast<char>(ablate[k]));
        const std::wstring mode = ablate.substr(colon + 1);
        for (size_t i = 0; i < g_familyNames.size(); ++i)
          if (g_familyNames[i] == fam) g_abFamily = static_cast<int>(i);
        g_abMode = mode == L"cull" ? dxbcp::kAbCull : mode == L"ps" ? dxbcp::kAbConstPs : mode == L"vspos" ? dxbcp::kAbVsPos : 0;
        if (g_abFamily < 0) g_abMode = 0;
      }
      int n = 0;
      for (Entry* e : g_entries)
        if (e->stock.load(std::memory_order_relaxed) && g_abMode && e->family == g_abFamily && (g_abMode == dxbcp::kAbConstPs) != e->vs) ++n;
      Log("shader exact dev: ablation '%ls' %s, %d shader objects of the family (DEVELOPMENT ONLY: the picture is wrong on "
          "purpose; %llu binds of an ablation so far)",
          ablate.c_str(), g_abMode ? "on" : "off", n, static_cast<unsigned long long>(g_abBinds.load()));
    }
    bool any = false;
    for (Entry* e : g_entries) {
      if (!e->stock.load(std::memory_order_relaxed)) continue;
      Select(e, want);
      any = true;
    }
    g_live.store((want != 0 || g_abMode != 0) && any, std::memory_order_release);
    g_gen.fetch_add(1, std::memory_order_release);
    Log("shader exact: BuildingSway %d, BuildingInstanceSearch %d, BuildingShadowAlpha %d", want & 1, (want >> 1) & 1,
        (want >> 2) & 1);
    lastLog = 0;
  }
  static int lastVerify = 0;
  if (verifyPer != lastVerify) {  // a new round: every pair is checked again
    lastVerify = verifyPer;
    g_verifyPer.store(0);
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      for (Entry* e : g_entries) e->verified = 0;
    }
    for (auto* a : {&g_vDraws, &g_vItems, &g_vWords, &g_vDiff, &g_vNan, &g_vSkipped, &g_pDraws, &g_pBatches, &g_pPixels, &g_pDiff})
      a->store(0);
    g_verifyPer.store(verifyPer);
    Log("shader exact verify: %s (%d draws per replaced shader)", verifyPer > 0 ? "round started" : "off", verifyPer);
    lastLog = 0;
  }
  if (now - lastSweep >= 5000) {
    lastSweep = now;
    std::lock_guard<std::mutex> lock(g_mutex);
    Sweep();
  }
  if (now - lastLog < 10000) return;
  lastLog = now;
  uint32_t replaced[kFixes] = {}, candidates[kFixes] = {};
  uint64_t seenVs, seenPs, parseUs, retired;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (Entry* e : g_entries) {
      if (!e->stock.load(std::memory_order_relaxed)) continue;
      const uint32_t m = e->curMask.load(std::memory_order_relaxed);
      for (int i = 0; i < kFixes; ++i) {
        if ((m >> i) & 1) ++replaced[i];
        if ((e->possible >> i) & 1) ++candidates[i];
      }
    }
    seenVs = g_seen[0], seenPs = g_seen[1], parseUs = g_parseUs, retired = g_retired;
  }
  for (int i = 0; i < kFixes; ++i) {
    const uint64_t d = g_draws[i].load(std::memory_order_relaxed), b = g_binds[i].load(std::memory_order_relaxed);
    if (replaced[i] == lastReplaced[i] && d == lastDraws[i] && b == lastBinds[i]) continue;
    Log("shader exact: %s: %s, %u shaders replaced of %u with the pattern; since the last line %llu binds of a "
        "rewrite and %llu draws through DX11Renderer::draw (instanced indirect draws are not counted)",
        kFixName[i], ((want >> i) & 1) ? "on" : "off", replaced[i], candidates[i],
        static_cast<unsigned long long>(b - lastBinds[i]), static_cast<unsigned long long>(d - lastDraws[i]));
    lastReplaced[i] = replaced[i], lastDraws[i] = d, lastBinds[i] = b;
  }
  static uint64_t lastV = ~0ull;
  const uint64_t vNow = g_vDraws.load() + g_pDraws.load() + g_vSkipped.load();
  if (g_verifyPer.load() > 0 && vNow != lastV) {
    lastV = vNow;
    int vsDone = 0, psDone = 0;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      for (Entry* e : g_entries)
        if (e->stock.load(std::memory_order_relaxed) && e->verified > 0) (e->vs ? vsDone : psDone)++;
    }
    Log("shader exact verify: vertex: %d shaders, %llu draws, %llu vertices, %llu words compared, %llu vertices "
        "different, %llu NaN-for-NaN only; pixel: %d shaders, %llu draws, %llu batches, %llu pixels kept, %llu batches "
        "with a different count; %llu checks not possible",
        vsDone, static_cast<unsigned long long>(g_vDraws.load()), static_cast<unsigned long long>(g_vItems.load()),
        static_cast<unsigned long long>(g_vWords.load()), static_cast<unsigned long long>(g_vDiff.load()),
        static_cast<unsigned long long>(g_vNan.load()), psDone, static_cast<unsigned long long>(g_pDraws.load()),
        static_cast<unsigned long long>(g_pBatches.load()), static_cast<unsigned long long>(g_pPixels.load()),
        static_cast<unsigned long long>(g_pDiff.load()), static_cast<unsigned long long>(g_vSkipped.load()));
  }
  static uint64_t lastSeen = 0;
  if (seenVs + seenPs != lastSeen) {
    lastSeen = seenVs + seenPs;
    Log("shader exact: %llu vertex and %llu pixel shaders seen at creation, %.1f ms spent matching them, %llu pairs "
        "dropped after DCS released the shader",
        static_cast<unsigned long long>(seenVs), static_cast<unsigned long long>(seenPs), parseUs / 1000.0,
        static_cast<unsigned long long>(retired));
  }
}

// Payload stop: bindings back to stock, hooks out, objects released.
inline void Shutdown() {
  if (!g_installed.load()) return;
  g_live.store(false, std::memory_order_release);
  g_gen.fetch_add(1, std::memory_order_release);
  g_installed.store(false, std::memory_order_release);
  for (int i = 0; i < 2; ++i)
    if (g_hookSlot[i]) {
      if (*g_hookSlot[i] == kHook[i]) UnhookSlot(g_hookSlot[i], g_orig[i]);
      g_hookSlot[i] = nullptr;
    }
  Sleep(50);  // a bind that already took a rewrite's pointer finishes (d3d11 holds its own reference once bound)
  std::lock_guard<std::mutex> lock(g_mutex);
  for (Entry* e : g_entries) {
    IUnknown* s = static_cast<IUnknown*>(e->stock.exchange(nullptr));
    e->cur.store(nullptr);
    if (s) s->Release();
    for (void*& v : e->variant)
      if (v) static_cast<IUnknown*>(v)->Release(), v = nullptr;
    if (e->dev) e->dev->Release(), e->dev = nullptr;
    if (e->linkage) e->linkage->Release(), e->linkage = nullptr;
  }
}

}  // namespace sx
