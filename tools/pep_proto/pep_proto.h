// Per-eye single pass: TIMING-ONLY prototype. DEVELOPMENT ONLY (driven by [GapDev] plans; never in a shipped ini; the
// picture is WRONG on purpose while it runs). One question: does drawing a family's geometry once per eye (periphery
// + focus view in one draw, NVIDIA single-pass stereo) save GPU time inside DCS, after the fixed costs the exact
// design (docs/research/R152_per_eye_single_pass.md) needs? Plan term "c:<class id>:pep<bits>" (gap_run.h).
//
// Per eye (the main G-buffer passes: GBufferPassData calls #0 / #2 = periphery L / R, #4 / #6 = focus L / R; checked
// every frame: 8 calls in the previous frame, else everything stays stock):
//   periphery pass, at its first pep draw: (X) DCS's targets are copied into slice 0 of per-eye texture arrays
//     (pept::EyeTargets::CopyIn: colours by copy, depth by an SV_Depth pass and 8 stencil bit-plane passes), (Z) the
//     focus slices are cleared; the arrays then stay bound to the pass's end (viewport 0 = periphery, viewport 1 = the
//     focus size of the same eye's last focus pass) and (M) single-pass stereo is on (RT index offset 1, independent
//     viewport masks). A pep draw (M) runs with a vertex-shader clone that also writes a second position
//     (NV_XYZW_RIGHT) and the viewport mask: the periphery clip position mapped onto the focus sub-frustum by the
//     measured projection ratio (pos2.xy = a * pos.xy + b * pos.w; a, b per eye from DCS's TerrainContext rows 16 / 17,
//     census 2026-11-17: focus = periphery x 10/3, centre offset +-0.54). Same triangles, both views, one draw. The
//     pass's other draws render stock (view 0 only) into slice 0. At the pass end: stereo off, (X) slice 0 back to
//     DCS's targets (CopyOut).
//   focus pass: (C) the pep draws are not issued; (K) at the pass end one composite per run of pep draws (at most 4)
//     of slice 1 over DCS's focus targets (pept::EyeTargets::Composite: colours, SV_Depth, motion-vector recompute).
// Bits: 1 M merged draws, 2 C focus cull, 4 X copy in / out (and the arrays bound), 8 Z focus-slice clears,
//       16 K composites. "pep" alone = 31 (the whole design's GPU work).
// NOT modelled (state it with every number): the exact design's pixel-shader clones (a few instructions per pixel and
// the world-position target write), the focus-run recorder / replay on the render thread, the per-draw constant
// prediction and byte verify, eye-tracked misses (every pep draw merges here), and which focus draws really match.
//
// Included once from main.cpp (features.inc) after per_eye_pass.h; gap_ablate.h calls in through the declarations it
// carries. Render thread only (DCS's immediate context), except LogCounters.
#pragma once

#include "nvapi_sps_min.h"
#include "pep_terrain_d3d.h"
#include "pep_proto_patch.h"

namespace pepp {

using Ctx = ID3D11DeviceContext;
enum Bits : int { kM = 1, kC = 2, kX = 4, kZ = 8, kK = 16, kKeyed = 32, kAll = 63 };

// ---------------------------------------------------------------------------
// State (render thread)
// ---------------------------------------------------------------------------
std::atomic<bool> g_broken{false};  // a fault or a failed device object: everything stock for the session
bool g_apiTried = false, g_apiOk = false;
nvsps::Api g_api;
pD3DCompile g_compile = nullptr;
ID3D11Device* g_dev = nullptr;  // DCS's (weak)
ID3D11Buffer* g_eyeCb[2] = {};
struct CloneRec {
  ID3D11VertexShader* vs = nullptr;
  uint32_t slot = 0;
  int why = kCwOk;
};
std::unordered_map<void*, CloneRec> g_clones;  // DCS's VS object -> clone
std::unique_ptr<pept::EyeTargets> g_eye[2];
struct SrvPair {
  ID3D11ShaderResourceView* d = nullptr;
  ID3D11ShaderResourceView* s = nullptr;
};
std::unordered_map<void*, SrvPair> g_depthSrv;  // DCS's depth texture -> its depth / stencil SRVs (null: not readable)
float g_wF[2] = {}, g_hF[2] = {};               // the focus viewport of the eye's last focus pass
int g_gbCount = 0;                               // GBufferPassData calls in the previous frame
bool g_prevPep = false;                          // the previous draw of the pass was a pep draw
int g_passBits = 0;                              // OR of the pep bits seen in the pass now running

struct PState {
  bool active = false, stereo = false, tried = false;
  int bits = 0;
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11Resource* rtTex[8] = {};
  UINT rtSub[8] = {};
  UINT nRt = 0;
  D3D11_VIEWPORT vp{};
  D3D11_RECT sc{};
  UINT nsc = 0;
} g_p[2];
struct FState {
  bool seen = false;
  int runs = 0;
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11DepthStencilState* dss = nullptr;
  UINT ref = 0;
  ID3D11BlendState* bs = nullptr;
  float bf[4] = {};
  UINT sm = 0xffffffff;
  ID3D11Buffer* cb7 = nullptr;
  ID3D11Buffer* cb11 = nullptr;
} g_f[2];
// The per-draw swap (Before -> After)
ID3D11VertexShader* g_savedVs = nullptr;
ID3D11Buffer* g_savedCb = nullptr;
uint32_t g_savedSlot = 0;
Ctx* g_ctxLast = nullptr;  // DCS's immediate context (PassEnd comes without one)

std::atomic<uint64_t> c_merged{0}, c_stockP{0}, c_culled{0}, c_setups{0}, c_rebinds{0}, c_vprebinds{0}, c_copies{0},
    c_composites{0}, c_focusPasses{0}, c_runs{0}, c_noFocusVp{0}, c_badCount{0}, c_noDepthSrv{0}, c_cloneFail{0},
    c_stereoFail{0};

template <class T>
void Rel(T*& p) {
  if (p) p->Release(), p = nullptr;
}
struct Own {  // our own draws: gap::Classify leaves them alone
  Own() { gap::t_inPep = true; }
  ~Own() { gap::t_inPep = false; }
};

// ---------------------------------------------------------------------------
// Saved context state around our own passes (what CopyIn / CopyOut / Composite touch)
// ---------------------------------------------------------------------------
struct Saved {
  ID3D11RenderTargetView* rtv[8] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11BlendState* bs = nullptr;
  float bf[4] = {};
  UINT sm = 0;
  ID3D11DepthStencilState* dss = nullptr;
  UINT ref = 0;
  ID3D11RasterizerState* rs = nullptr;
  D3D11_VIEWPORT vp[16] = {};
  UINT nvp = 16;
  D3D11_RECT sc[16] = {};
  UINT nsc = 16;
  ID3D11InputLayout* il = nullptr;
  D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
  ID3D11VertexShader* vs = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11HullShader* hs = nullptr;
  ID3D11DomainShader* ds = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11ShaderResourceView* srv[10] = {};
  ID3D11Buffer* cb0 = nullptr;
  ID3D11Buffer* cb7 = nullptr;
  ID3D11Buffer* cb11 = nullptr;
  void Take(Ctx* c) {
    c->OMGetRenderTargets(8, rtv, &dsv);
    c->OMGetBlendState(&bs, bf, &sm);
    c->OMGetDepthStencilState(&dss, &ref);
    c->RSGetState(&rs);
    c->RSGetViewports(&nvp, vp);
    c->RSGetScissorRects(&nsc, sc);
    c->IAGetInputLayout(&il);
    c->IAGetPrimitiveTopology(&topo);
    c->VSGetShader(&vs, nullptr, nullptr);
    c->GSGetShader(&gs, nullptr, nullptr);
    c->HSGetShader(&hs, nullptr, nullptr);
    c->DSGetShader(&ds, nullptr, nullptr);
    c->PSGetShader(&ps, nullptr, nullptr);
    c->PSGetShaderResources(0, 10, srv);
    c->PSGetConstantBuffers(0, 1, &cb0);
    c->PSGetConstantBuffers(7, 1, &cb7);
    c->PSGetConstantBuffers(11, 1, &cb11);
  }
  void Put(Ctx* c) {
    c->OMSetRenderTargets(8, rtv, dsv);
    c->OMSetBlendState(bs, bf, sm);
    c->OMSetDepthStencilState(dss, ref);
    c->RSSetState(rs);
    c->RSSetViewports(nvp, vp);
    c->RSSetScissorRects(nsc, sc);
    c->IASetInputLayout(il);
    c->IASetPrimitiveTopology(topo);
    c->VSSetShader(vs, nullptr, 0);
    c->GSSetShader(gs, nullptr, 0);
    c->HSSetShader(hs, nullptr, 0);
    c->DSSetShader(ds, nullptr, 0);
    c->PSSetShader(ps, nullptr, 0);
    c->PSSetShaderResources(0, 10, srv);
    c->PSSetConstantBuffers(0, 1, &cb0);
    c->PSSetConstantBuffers(7, 1, &cb7);
    c->PSSetConstantBuffers(11, 1, &cb11);
    for (auto*& p : rtv) Rel(p);
    Rel(dsv), Rel(bs), Rel(dss), Rel(rs), Rel(il), Rel(vs), Rel(gs), Rel(hs), Rel(ds), Rel(ps), Rel(cb0), Rel(cb7), Rel(cb11);
    for (auto*& p : srv) Rel(p);
  }
};

// ---------------------------------------------------------------------------
// Device objects
// ---------------------------------------------------------------------------
bool EnsureApi() {
  if (g_apiTried) return g_apiOk;
  g_apiTried = true;
  HMODULE m = GetModuleHandleW(L"nvapi64.dll");
  if (!m) m = LoadLibraryW(L"nvapi64.dll");
  const int b = nvsps::Bind(m, g_api);
  nvsps::QuerySps q{nvsps::kQuerySpsVer, 0};
  const int qs = b == 0 ? g_api.query(g_dev, &q) : -99;
  wchar_t sys[MAX_PATH];
  GetSystemDirectoryW(sys, MAX_PATH);
  if (HMODULE dc = LoadLibraryW((std::wstring(sys) + L"\\d3dcompiler_47.dll").c_str()))
    g_compile = reinterpret_cast<pD3DCompile>(GetProcAddress(dc, "D3DCompile"));
  for (int e = 0; e < 2; ++e) {
    D3D11_BUFFER_DESC bd = {16, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA sd = {kAffine[e], 0, 0};
    if (FAILED(g_dev->CreateBuffer(&bd, &sd, &g_eyeCb[e]))) g_eyeCb[e] = nullptr;
  }
  g_apiOk = b == 0 && qs == nvsps::kOk && (q.bits & nvsps::kSpsXyzwBit) && g_compile && g_eyeCb[0] && g_eyeCb[1];
  Log("pep proto: NvAPI bind %d, single-pass stereo query %d bits 0x%x, compiler %s: %s", b, qs, q.bits,
      g_compile ? "yes" : "no", g_apiOk ? "ready" : "NOT usable (every pep draw stays stock)");
  return g_apiOk;
}

const CloneRec& GetClone(void* vs) {
  auto it = g_clones.find(vs);
  if (it != g_clones.end()) return it->second;
  CloneRec r;
  std::vector<uint8_t> bytes;
  {
    std::lock_guard<std::mutex> lock(gap::g_vsBytesMu);
    auto jt = gap::g_vsBytes.find(vs);
    if (jt != gap::g_vsBytes.end()) bytes = jt->second;
  }
  if (bytes.empty()) {
    r.why = kCwNoBytes;
  } else {
    std::vector<uint8_t> blob;
    r.why = PatchVsAffine(bytes.data(), bytes.size(), blob, &r.slot);
    if (r.why == kCwOk) {
      nvsps::CustomSemantic sem[2] = {nvsps::MakeSemantic(nvsps::kSemXyzwRight, "NV_XYZW_RIGHT"),
                                      nvsps::MakeSemantic(nvsps::kSemViewportMask, "NV_VIEWPORT_MASK")};
      nvsps::CreateVsEx args = {nvsps::kCreateVsExVer, 2u, sem, FALSE, FALSE};
      const int st = g_api.createVsEx(g_dev, blob.data(), blob.size(), nullptr, &args, &r.vs);
      if (st != nvsps::kOk || !r.vs) r.why = kCwNvapi, r.vs = nullptr;
    }
  }
  if (r.why != kCwOk) c_cloneFail.fetch_add(1, std::memory_order_relaxed);
  Log("pep proto: vertex shader %p (%s, %zu B): %s, cb slot %u%s", vs, gap::IdOf(vs).c_str(), bytes.size(), CloneWhyName(r.why),
      r.slot, r.why == kCwOk ? "" : " (its draws stay stock)");
  return g_clones.emplace(vs, r).first->second;
}

DXGI_FORMAT TypelessDepth(DXGI_FORMAT f) {
  switch (f) {
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32G8X24_TYPELESS;
    case DXGI_FORMAT_D24_UNORM_S8_UINT: case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24G8_TYPELESS;
    default: return DXGI_FORMAT_R32G8X24_TYPELESS;  // no stencil plane in DCS's: ours keeps one (cost alike)
  }
}
const SrvPair& DepthSrvs(ID3D11Resource* res) {
  auto it = g_depthSrv.find(res);
  if (it != g_depthSrv.end()) return it->second;
  SrvPair p;
  ID3D11Texture2D* tex = nullptr;
  if (res && SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
    D3D11_TEXTURE2D_DESC d{};
    tex->GetDesc(&d);
    if ((d.BindFlags & D3D11_BIND_SHADER_RESOURCE) &&
        (d.Format == DXGI_FORMAT_R32G8X24_TYPELESS || d.Format == DXGI_FORMAT_R24G8_TYPELESS) && d.ArraySize == 1) {
      D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
      sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
      sv.Texture2D.MipLevels = 1;
      sv.Format = pept::DepthSrvFormat(d.Format);
      if (FAILED(g_dev->CreateShaderResourceView(tex, &sv, &p.d))) p.d = nullptr;
      sv.Format = pept::StencilSrvFormat(d.Format);
      if (FAILED(g_dev->CreateShaderResourceView(tex, &sv, &p.s))) p.s = nullptr;
    }
    Log("pep proto: DCS depth texture %p format %d bind 0x%x %ux%u x %u: depth copy %s", res, static_cast<int>(d.Format),
        d.BindFlags, d.Width, d.Height, d.ArraySize, p.d && p.s ? "real" : "from null views (same passes, nothing read)");
    tex->Release();
  }
  if (!p.d || !p.s) c_noDepthSrv.fetch_add(1, std::memory_order_relaxed);
  return g_depthSrv.emplace(res, p).first->second;
}

bool SameLayout(const pept::TargetLayout& a, const pept::TargetLayout& b) {
  if (a.nRt != b.nRt || a.dsTex != b.dsTex || a.wP != b.wP || a.hP != b.hP || a.wF != b.wF || a.hF != b.hF || a.mvRt != b.mvRt) return false;
  for (uint32_t i = 0; i < a.nRt; ++i)
    if (a.rt[i] != b.rt[i]) return false;
  return true;
}

// ---------------------------------------------------------------------------
// The passes
// ---------------------------------------------------------------------------
int ViewOf(int occ) {
  if (g_gbCount != 8) return -1;
  return occ == 0 ? 0 : occ == 2 ? 1 : occ == 4 ? 2 : occ == 6 ? 3 : -1;
}

void ReleaseP(PState& p) {
  for (auto*& r : p.rtv) Rel(r);
  for (auto*& r : p.rtTex) Rel(r);
  Rel(p.dsv);
  p.active = p.stereo = false;
  p.nRt = 0;
}

D3D11_VIEWPORT VpP(int eye) {
  const PState& p = g_p[eye];
  return {0, 0, p.vp.Width, p.vp.Height, p.vp.MinDepth, p.vp.MaxDepth};
}
D3D11_VIEWPORT VpF(int eye) {
  const PState& p = g_p[eye];
  return {0, 0, g_wF[eye], g_hF[eye], p.vp.MinDepth, p.vp.MaxDepth};
}

bool Setup(Ctx* c, int eye, int bits) {
  PState& p = g_p[eye];
  if (g_wF[eye] < 1 || g_hF[eye] < 1) {
    c_noFocusVp.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  c->OMGetRenderTargets(8, p.rtv, &p.dsv);
  UINT nvp = 1;
  c->RSGetViewports(&nvp, &p.vp);
  p.nsc = 1;
  c->RSGetScissorRects(&p.nsc, &p.sc);
  pept::TargetLayout l;
  for (UINT i = 0; i < 6 && p.rtv[i]; ++i) {
    D3D11_RENDER_TARGET_VIEW_DESC d{};
    p.rtv[i]->GetDesc(&d);
    p.rtv[i]->GetResource(&p.rtTex[i]);
    UINT mips = 1;
    ID3D11Texture2D* t = nullptr;
    if (p.rtTex[i] && SUCCEEDED(p.rtTex[i]->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
      D3D11_TEXTURE2D_DESC td{};
      t->GetDesc(&td);
      mips = td.MipLevels;
      t->Release();
    }
    p.rtSub[i] = d.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY
                     ? D3D11CalcSubresource(d.Texture2DArray.MipSlice, d.Texture2DArray.FirstArraySlice, mips)
                     : D3D11CalcSubresource(d.Texture2D.MipSlice, 0, mips);
    l.rt[i] = d.Format;
    l.nRt = ++p.nRt;
  }
  if (!p.nRt || !p.dsv || nvp < 1) {
    ReleaseP(p);
    return false;
  }
  ID3D11Resource* dres = nullptr;
  p.dsv->GetResource(&dres);
  D3D11_TEXTURE2D_DESC dd{};
  if (dres) static_cast<ID3D11Texture2D*>(dres)->GetDesc(&dd);
  l.dsTex = TypelessDepth(dd.Format);
  l.wP = static_cast<uint32_t>(p.vp.Width + 0.5f), l.hP = static_cast<uint32_t>(p.vp.Height + 0.5f);
  l.wF = static_cast<uint32_t>(g_wF[eye] + 0.5f), l.hF = static_cast<uint32_t>(g_hF[eye] + 0.5f);
  l.mvRt = l.nRt == 6 ? 5 : -1;
  std::unique_ptr<pept::EyeTargets>& e = g_eye[eye];
  if (!e || !SameLayout(e->l, l)) {
    std::unique_ptr<pept::EyeTargets> n(new pept::EyeTargets());
    if (!n->Create(g_dev, g_compile, l)) {
      Log("pep proto: eye %d targets NOT created (%s): %u RTs, depth format %d, periphery %ux%u, focus %ux%u; prototype off",
          eye, n->err.c_str(), l.nRt, static_cast<int>(dd.Format), l.wP, l.hP, l.wF, l.hF);
      g_broken = true;
      if (dres) dres->Release();
      ReleaseP(p);
      return false;
    }
    char f[128];
    int k = 0;
    for (uint32_t i = 0; i < l.nRt; ++i) k += snprintf(f + k, sizeof(f) - k, "%s%d", i ? "," : "", static_cast<int>(l.rt[i]));
    Log("pep proto: eye %d targets created: %u RTs (formats %s), DCS depth format %d, periphery viewport %.0f,%.0f %ux%u, "
        "focus %ux%u, arrays %ux%u x %d slices",
        eye, l.nRt, f, static_cast<int>(dd.Format), p.vp.TopLeftX, p.vp.TopLeftY, l.wP, l.hP, l.wF, l.hF, n->w, n->h,
        pept::kArraySlices);
    e = std::move(n);
  }
  p.bits = bits;
  if (bits & kX) {
    const SrvPair& sp = DepthSrvs(dres);
    Own own;
    Saved s;
    s.Take(c);
    e->CopyIn(c, p.rtTex, p.rtSub, sp.d, sp.s);
    s.Put(c);
    c_copies.fetch_add(1, std::memory_order_relaxed);
  }
  if (dres) dres->Release();
  if (bits & kZ) e->ClearFocus(c, 0);
  e->BindMerged(c, VpP(eye), VpF(eye));
  if (bits & kM) {
    p.stereo = pept::StereoOn(g_api, c, 1);
    if (!p.stereo) c_stereoFail.fetch_add(1, std::memory_order_relaxed);
  }
  p.active = true;
  c_setups.fetch_add(1, std::memory_order_relaxed);
  return true;
}

void EnsureBound(Ctx* c, int eye) {
  pept::EyeTargets& e = *g_eye[eye];
  ID3D11RenderTargetView* r = nullptr;
  c->OMGetRenderTargets(1, &r, nullptr);
  const bool mine = r == e.rtvAll[0].p;
  Rel(r);
  if (!mine) {
    e.BindMerged(c, VpP(eye), VpF(eye));
    c_rebinds.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  UINT n = 0;
  c->RSGetViewports(&n, nullptr);
  if (n != 2) {
    const D3D11_VIEWPORT vps[2] = {VpP(eye), VpF(eye)};
    c->RSSetViewports(2, vps);
    c_vprebinds.fetch_add(1, std::memory_order_relaxed);
  }
}

// gap_ablate.h, before a pep class's draw (render thread). 0 = forward the draw as it is, 1 = do not issue it,
// 2 = forward it, then After.
// Bit 32 (kKeyed): direct (non-indirect) draws merge only when the same eye's last focus pass drew the same draw
// (shaders, index buffer and offset, arguments), and the focus culls only the draws merged this frame: R152's rule
// that only predicted focus runs are merged (terrain patches). Indirect draws (forest, buildings) keep the periphery's
// whole instance list in both views, as the design must.
std::unordered_set<uint64_t> g_focusKeys[2], g_focusKeysCur[2], g_mergedKeys[2];
std::atomic<uint64_t> c_unmatchedP{0}, c_unmatchedF{0};
int g_keyDiag[4] = {};  // first draws of each view, logged once (why do keys match or not)
uint64_t FullKey(Ctx* c, uint64_t key, int v, bool relaxed) {
  ID3D11VertexShader* vs = nullptr;
  c->VSGetShader(&vs, nullptr, nullptr);
  ID3D11Buffer* ib = nullptr;
  DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN;
  UINT off = 0;
  c->IAGetIndexBuffer(&ib, &f, &off);
  ID3D11Buffer* vb = nullptr;
  UINT st = 0, vo = 0;
  c->IAGetVertexBuffers(0, 1, &vb, &st, &vo);
  if (v >= 0 && v < 4 && g_keyDiag[v] < 12) {
    ++g_keyDiag[v];
    Log("pep key view %d: vs %p ib %p +%u vb0 %p +%u args %u %u %u %u", v, vs, ib, off, vb, vo, gap::g_pepArgs[0], gap::g_pepArgs[1],
        gap::g_pepArgs[2], gap::g_pepArgs[3]);
  }
  // relaxed (bit 64): the draw's arguments and the index buffer only
  const uint64_t k = relaxed ? (key ^ reinterpret_cast<uintptr_t>(ib) * 0x165667b19e3779f9ull)
                             : (key ^ reinterpret_cast<uintptr_t>(vs) * 0x9e3779b97f4a7c15ull) * 0xc2b2ae3d27d4eb4full ^
                                   reinterpret_cast<uintptr_t>(ib) * 0x165667b19e3779f9ull ^ off;
  Rel(vs), Rel(ib), Rel(vb);
  return k;
}
int Before(Ctx* c, int occ, int bits, uint64_t key, bool indirect) {
  if (g_broken.load(std::memory_order_relaxed)) return 0;
  const bool keyed = (bits & kKeyed) && !indirect;
  if (keyed) key = FullKey(c, key, ViewOf(occ), (bits & 64) != 0);
  const int v = ViewOf(occ);
  if (v < 0) {
    c_badCount.fetch_add(1, std::memory_order_relaxed);
    return 0;
  }
  g_ctxLast = c;
  if (!g_dev) {
    c->GetDevice(&g_dev);
    if (!g_dev) return 0;
    g_dev->Release();  // DCS's device outlives every frame we touch
  }
  g_passBits |= bits;
  if (v >= 2) {  // focus
    FState& f = g_f[v - 2];
    if (!f.seen) {
      f.seen = true;
      D3D11_VIEWPORT vp{};
      UINT n = 1;
      c->RSGetViewports(&n, &vp);
      if (n) g_wF[v - 2] = vp.Width, g_hF[v - 2] = vp.Height;
      c->OMGetRenderTargets(8, f.rtv, &f.dsv);
      c->OMGetDepthStencilState(&f.dss, &f.ref);
      c->OMGetBlendState(&f.bs, f.bf, &f.sm);
      c->PSGetConstantBuffers(7, 1, &f.cb7);
      c->VSGetConstantBuffers(11, 1, &f.cb11);
      c_focusPasses.fetch_add(1, std::memory_order_relaxed);
    }
    if (!g_prevPep) ++f.runs, c_runs.fetch_add(1, std::memory_order_relaxed);
    g_prevPep = true;
    if (keyed) {
      g_focusKeysCur[v - 2].insert(key);
      if (!g_mergedKeys[v - 2].count(key)) {
        c_unmatchedF.fetch_add(1, std::memory_order_relaxed);
        return 0;
      }
    }
    if (bits & kC) {
      c_culled.fetch_add(1, std::memory_order_relaxed);
      return 1;
    }
    return 0;
  }
  g_prevPep = true;
  const bool match = !keyed || g_focusKeys[v].count(key) != 0;  // keyed: the draw is in the focus's last list
  if (keyed && match) g_mergedKeys[v].insert(key);            // the focus pass culls exactly these
  if (!(bits & (kM | kX))) return 0;
  if (!EnsureApi()) return 0;
  PState& p = g_p[v];
  if (!p.active) {
    if (p.tried) return 0;  // one setup attempt per pass
    p.tried = true;
    if (!Setup(c, v, bits)) return 0;
  }
  EnsureBound(c, v);
  if (!(bits & kM) || !p.stereo) {
    c_stockP.fetch_add(1, std::memory_order_relaxed);
    return 0;
  }
  if (!match) {  // periphery-only draw: view 0 only, as the design draws it
    c_unmatchedP.fetch_add(1, std::memory_order_relaxed);
    return 0;
  }
  ID3D11VertexShader* vs = nullptr;
  c->VSGetShader(&vs, nullptr, nullptr);
  const CloneRec& r = GetClone(vs);
  if (!r.vs) {
    Rel(vs);
    c_stockP.fetch_add(1, std::memory_order_relaxed);
    return 0;
  }
  g_savedVs = vs;  // keeps the reference until After
  g_savedSlot = r.slot;
  c->VSGetConstantBuffers(r.slot, 1, &g_savedCb);
  c->VSSetShader(r.vs, nullptr, 0);
  c->VSSetConstantBuffers(r.slot, 1, &g_eyeCb[v]);
  c_merged.fetch_add(1, std::memory_order_relaxed);
  return 2;
}
void After(Ctx* c) {
  c->VSSetShader(g_savedVs, nullptr, 0);
  c->VSSetConstantBuffers(g_savedSlot, 1, &g_savedCb);
  Rel(g_savedVs);
  Rel(g_savedCb);
}
// gap_ablate.h, at every other draw (render thread).
void OtherDraw() { g_prevPep = false; }
void FrameOpen(int gbCalls) { g_gbCount = gbCalls; }

// gap_ablate.h Boundary (render thread): a GBufferPassData execution begins / ends (before its end timestamp).
void PassBegin(int occ) {
  g_prevPep = false;
  g_passBits = 0;
  const int v = ViewOf(occ);
  if (v == 0 || v == 1) g_p[v].tried = false, g_mergedKeys[v].clear();
}
void PassEndBody(Ctx* c, int v) {
  if (v < 2) {
    PState& p = g_p[v];
    if (!p.active) return;
    if (p.stereo) pept::StereoOff(g_api, c);
    pept::EyeTargets& e = *g_eye[v];
    ID3D11RenderTargetView* r = nullptr;
    c->OMGetRenderTargets(1, &r, nullptr);
    const bool mine = r == e.rtvAll[0].p;
    Rel(r);
    if (p.bits & kX) {
      Own own;
      Saved s;
      s.Take(c);
      e.CopyOut(c, p.rtTex, p.rtSub, p.dsv);
      s.Put(c);
    }
    if (mine) {  // DCS did not rebind at its pass end: its own targets back
      c->OMSetRenderTargets(p.nRt, p.rtv, p.dsv);
      c->RSSetViewports(1, &p.vp);
      if (p.nsc) c->RSSetScissorRects(1, &p.sc);
    }
    ReleaseP(p);
    return;
  }
  FState& f = g_f[v - 2];
  if (f.seen && (g_passBits & kK) && g_eye[v - 2] && f.dsv && f.rtv[0]) {
    const int n = f.runs < 4 ? f.runs : 4;
    Own own;
    Saved s;
    s.Take(c);
    const D3D11_VIEWPORT vpF = {0, 0, g_wF[v - 2], g_hF[v - 2], 0, 1};
    for (int i = 0; i < n; ++i) g_eye[v - 2]->Composite(c, 1, f.rtv, f.dsv, vpF, f.dss, f.ref, f.bs, f.bf, f.sm, f.cb7, f.cb11);
    s.Put(c);
    c_composites.fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
  }
  if (g_passBits & kKeyed) g_focusKeys[v - 2].swap(g_focusKeysCur[v - 2]), g_focusKeysCur[v - 2].clear();
  for (auto*& r : f.rtv) Rel(r);
  Rel(f.dsv), Rel(f.dss), Rel(f.bs), Rel(f.cb7), Rel(f.cb11);
  f.seen = false, f.runs = 0;
}
void PassEnd(Ctx* c, int occ) {
  const int v = ViewOf(occ);
  if (!c) c = g_ctxLast;
  if (v < 0 || !c) return;
  __try {
    PassEndBody(c, v);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_broken = true;
  }
}

void LogCounters(const char* when) {
  auto u = [](const std::atomic<uint64_t>& a) { return static_cast<unsigned long long>(a.load()); };
  Log("pep proto (%s): merged draws %llu, periphery pep draws left stock %llu, focus draws culled %llu; setups %llu "
      "(copies in/out %llu, stereo failed %llu), RT rebinds %llu, viewport rebinds %llu; focus passes %llu with %llu runs, "
      "composites %llu; skipped: no focus viewport yet %llu, G-buffer call count not 8 %llu; DCS depth not readable %llu; "
      "clone failures %llu; keyed: periphery draws not in the focus list %llu, focus draws not merged %llu; %s",
      when, u(c_merged), u(c_stockP), u(c_culled), u(c_setups), u(c_copies), u(c_stereoFail), u(c_rebinds), u(c_vprebinds),
      u(c_focusPasses), u(c_runs), u(c_composites), u(c_noFocusVp), u(c_badCount), u(c_noDepthSrv), u(c_cloneFail), u(c_unmatchedP), u(c_unmatchedF),
      g_broken.load() ? "BROKEN (fault or device object failure: stock)" : "ok");
}

}  // namespace pepp
