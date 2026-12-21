// Stereo terrain, stage 1: a TIMING-ONLY prototype ([D3D] StereoTerrain=1, default 0, live; needs StereoTerrainArm=1 at the
// start of DCS). THE RIGHT EYE'S PICTURE IS WRONG WHILE IT RUNS. Suspects, the line it is judged by:
// tools/sps_bench/README.md.
//
// The question it answers in DCS: does one pass over the terrain surface for both periphery views (NVIDIA single-pass stereo with
// a full second position) save more GPU time than everything it adds? So it does all the work an exact form would do:
//   left view, first draw of the main surface run (compute_cull_observe.h finds it and vouches for the state): DCS's targets are
//     copied into slice 0 of our arrays, slice 1 is cleared, DCS's vertex and pixel shader give way to clones (per_eye_pass.h);
//     each draw of the run then goes to both slices, once. At its end DCS's bindings go back, and slice 0 is copied back.
//   right view, first draw of the run: slice 1 is laid into DCS's targets, depth tested, with DCS's own depth, stencil and blend
//     state; draws of the run that were merged are not issued again, any other goes on as it came.
// What is wrong on purpose: the right eye's constants are those of the last frames (DCS writes them only when the right view
// begins), and the per-view constants of both pixel shaders come a few frames late. With a camera that stands still both are
// today's, and the picture is DCS's bit for bit: that is what the tests check (on WARP, a geometry shader in the driver's place).
// Not wrong, but a cost of the order DCS draws in: the right view's own models are not there yet, so nothing hides its terrain.
//
// It stands aside (DCS draws both views itself) without the vendor's feature, without the shaders' bytes, on any state it was not
// made for (Why), on deep frames of the observer, and for the session after a fault. Nothing stays set behind a run:
// the vendor mode goes off first, and each binding goes back only where it is still ours.
// Calls that swap bindings go past the split filter's hooks (Raw): its notes keep naming DCS's own bindings.
// Render thread, unless said. Included once from main.cpp after compute_cull_observe.h.
#pragma once
#include "nvapi_sps_min.h"
#include "per_eye_pass.h"
#include "sps_rows.h"

namespace spst {

using Ctx = ID3D11DeviceContext;
constexpr UINT kMaxRt = 8;
constexpr int kStage = 4;  // read-backs of one view's constants under way

enum Why : int {
  kGo, kNoCode, kNoClone, kNoConst, kTargets, kFormat, kBlend, kDepth, kTable, kList, kFailed, kWhys
};
inline const char* const kWhyNames[kWhys] = {"go", "shader_bytes", "clone", "constants", "targets", "format", "blend", "depth", "table", "list_guard", "create"};

struct Stats {
  std::atomic<uint64_t> merged{0}, drawn{0}, laid{0}, skipped{0}, stock{0}, rebound{0}, replaced{0}, why[kWhys]{};
} g_st;

std::atomic<bool> g_armed{false}, g_on{false}, g_dead{false};
nvsps::Api g_api;
bool g_sps = false;
ID3D11GeometryShader* g_testGs = nullptr;  // tests without the vendor's feature: draws both slices from the same clones

// ---------------------------------------------------------------------------
// The two shaders' bytes, kept as DCS creates them (any thread)
// ---------------------------------------------------------------------------
std::mutex g_codeMu;
std::unordered_map<void*, std::vector<uint8_t>> g_code;
size_t g_codeBytes = 0;
constexpr size_t kCodeCap = 48u << 20;
// By signature only: a vertex shader fed with nothing but the vertex number, a pixel shader with six targets and four inputs.
inline bool Wanted(const uint8_t* b, size_t n) {
  std::vector<pep::Chunk> c;
  if (!pep::ParseContainer(b, n, c)) return false;
  uint32_t in = 0, out = 0, program = ~0u;
  bool vid = false;
  for (const auto& k : c) {
    const uint8_t* d = b + k.off;
    if (k.size < 8) continue;
    if (k.fourcc == 0x4e475349u) {  // ISGN
      in = pep::Rd32(d);
      if (in == 1 && k.size >= 32) vid = pep::Rd32(d + 16) == 6;  // D3D_NAME_VERTEX_ID
    } else if (k.fourcc == 0x4e47534fu) {
      out = pep::Rd32(d);
    } else if (k.fourcc == 0x52444853u || k.fourcc == 0x58454853u) {
      program = pep::Rd32(d) >> 16;
    }
  }
  return program == 1 ? in == 1 && vid : program == 0 && in == 4 && out == 6;
}
void NoteCode(void* obj, const void* code, SIZE_T n) {
  const uint8_t* b = static_cast<const uint8_t*>(code);
  const bool want = b && n >= 32 && !memcmp(b, "DXBC", 4) && Wanted(b, n);
  std::lock_guard<std::mutex> lock(g_codeMu);
  auto it = g_code.find(obj);
  if (it != g_code.end()) g_codeBytes -= it->second.size(), g_code.erase(it);  // the address belongs to another shader now
  if (!want || g_codeBytes + n > kCodeCap) return;
  g_code[obj].assign(b, b + n), g_codeBytes += n;
}
bool CodeOf(void* obj, std::vector<uint8_t>& out) {
  std::lock_guard<std::mutex> lock(g_codeMu);
  auto it = g_code.find(obj);
  if (it == g_code.end()) return false;
  out = it->second;
  return true;
}
// Payload start (worker), only with StereoTerrainArm=1: the mission's shaders are created later.
bool Arm() {
  if (g_armed.load()) return true;
  if (!eshd::InstallCreateRecord()) return false;
  eshd::g_createObjObs.store(&NoteCode);
  g_armed = true;
  return true;
}

// ---------------------------------------------------------------------------
// Calls past our own hooks
// ---------------------------------------------------------------------------
enum Call : int { kVsSet, kPsSet, kGsSet, kVsCb, kPsCb, kPsSrv, kOm, kVps, kScis, kRsSet, kDrawV, kCalls };
const char* const kCallNames[kCalls] = {"VSSetShader", "PSSetShader", "GSSetShader", "VSSetConstantBuffers", "PSSetConstantBuffers", "PSSetShaderResources",
                                        "OMSetRenderTargets", "RSSetViewports", "RSSetScissorRects", "RSSetState", "Draw"};
int g_call[kCalls] = {};
void* g_raw[kCalls] = {};
// The entries as they are now; false: one belongs to somebody we do not know.
bool Resolve(Ctx* c) {
  void** const vt = *reinterpret_cast<void***>(c);
  for (int i = 0; i < kCalls; ++i) {
    void* p = vt[g_call[i]];
    for (int k = 0; k < sfilt::kHookCount; ++k)
      if (p == sfilt::kHooks[k]) p = sfilt::g_orig[k];
    if (!p || (!ccull::OwnEntry(p) && !d3ds::InPayload(p))) return false;  // another part's hook here: called as DCS would
    g_raw[i] = p;
  }
  return true;
}
template <class F, class... A>
inline void Raw(Call k, A... a) { reinterpret_cast<F>(g_raw[k])(a...); }
using SetVs = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11VertexShader*, ID3D11ClassInstance* const*, UINT);
using SetPs = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11PixelShader*, ID3D11ClassInstance* const*, UINT);
using SetGs = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11GeometryShader*, ID3D11ClassInstance* const*, UINT);
using SetCb = void(STDMETHODCALLTYPE*)(Ctx*, UINT, UINT, ID3D11Buffer* const*);
using SetSrv = void(STDMETHODCALLTYPE*)(Ctx*, UINT, UINT, ID3D11ShaderResourceView* const*);
using SetOm = void(STDMETHODCALLTYPE*)(Ctx*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
using SetVp = void(STDMETHODCALLTYPE*)(Ctx*, UINT, const D3D11_VIEWPORT*);
using SetSc = void(STDMETHODCALLTYPE*)(Ctx*, UINT, const D3D11_RECT*);
using SetRs = void(STDMETHODCALLTYPE*)(Ctx*, ID3D11RasterizerState*);
using DrawV = void(STDMETHODCALLTYPE*)(Ctx*, UINT, UINT);

// ---------------------------------------------------------------------------
// Objects
// ---------------------------------------------------------------------------
template <class T>
inline void Drop(T*& p) {
  if (p) p->Release();
  p = nullptr;
}
ID3D11Device* g_dev = nullptr;
ID3D11VertexShader* g_vsFull = nullptr;
ID3D11PixelShader* g_psLay[kMaxRt + 1] = {};  // by the number of targets
ID3D11RasterizerState* g_rs = nullptr;
struct Clones {
  void *vs = nullptr, *ps = nullptr;  // DCS's (identity; their bytes are kept, a new shader at the address drops them)
  ID3D11VertexShader* v = nullptr;
  ID3D11PixelShader* p = nullptr;     // null with pStock: DCS's own reads nothing that differs
  bool pStock = false, ok = false;
  pep::PatchResult vr;
  pep::PsPatchResult pr;
  ID3D11Buffer *vb = nullptr, *pb = nullptr;
} g_cl;
struct Target {  // one of DCS's targets and our two slices of it
  DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN, tex = DXGI_FORMAT_UNKNOWN;
  ID3D11Texture2D* t = nullptr;
  ID3D11RenderTargetView *both = nullptr, *second = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
};
struct Arrays {
  UINT w = 0, h = 0, n = 0;
  Target rt[kMaxRt];
  DXGI_FORMAT dFmt = DXGI_FORMAT_UNKNOWN, dTex = DXGI_FORMAT_UNKNOWN;
  ID3D11Texture2D* d = nullptr;
  ID3D11DepthStencilView *both = nullptr, *second = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
} g_ar;

void DropClones() { Drop(g_cl.v), Drop(g_cl.p), Drop(g_cl.vb), Drop(g_cl.pb), g_cl = Clones{}; }
void DropArrays() {
  for (Target& t : g_ar.rt) Drop(t.t), Drop(t.both), Drop(t.second), Drop(t.srv);
  Drop(g_ar.d), Drop(g_ar.both), Drop(g_ar.second), Drop(g_ar.srv);
  g_ar = Arrays{};
}

// DCS's bindings of the left view while a run is ours, and what of the frame is in the arrays.
struct Run {
  bool on = false;
  ID3D11RenderTargetView* rtv[kMaxRt] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11GeometryShader* gs = nullptr;
  ID3D11Buffer *vcb = nullptr, *pcb = nullptr;
  D3D11_VIEWPORT vp[16] = {};
  UINT nvp = 0;
  D3D11_RECT sc[16] = {};
  UINT nsc = 0;
  uint32_t draws = 0;
} g_run;
struct Drawn {
  ccull::Key k;
  UINT n;
};
std::vector<Drawn> g_drawn;        // this frame's merged draws, in order
size_t g_at = 0;                   // the right view's place in them
uint64_t g_seq = ~0ull;            // the observer's frame they belong to
bool g_begun = false, g_laid = false, g_never = false;  // g_never: this frame's right view stays DCS's
const void* g_last = nullptr;      // the last index buffer of the left run, last frame: the run ends behind it
const void* g_lastNow = nullptr;
uint32_t g_lastN = 0, g_nowN = 0;

// The constants of both views, read back some frames later
struct Shot {
  ID3D11Buffer* st[2] = {};  // b7, b11
  UINT size[2] = {};
  bool busy = false;
};
struct ViewConst {
  Shot s[kStage];
  int next = 0;
  bool have = false;
  std::vector<uint8_t> b[2];
} g_vc[2];

void DropConst() {
  for (auto& v : g_vc) {
    for (Shot& s : v.s) Drop(s.st[0]), Drop(s.st[1]);
    v = ViewConst{};
  }
}
// The view's b7 and b11 as they are now, for a later frame; what has arrived is taken first.
void Shoot(Ctx* c, int view) {
  ViewConst& v = g_vc[view];
  for (int i = 0; i < kStage; ++i) {
    Shot& s = v.s[(v.next + i) % kStage];
    if (!s.busy) continue;
    D3D11_MAPPED_SUBRESOURCE m[2] = {};
    if (c->Map(s.st[0], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m[0]) != S_OK) break;
    if (c->Map(s.st[1], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m[1]) != S_OK) {
      c->Unmap(s.st[0], 0);
      break;
    }
    for (int k = 0; k < 2; ++k) v.b[k].assign(static_cast<uint8_t*>(m[k].pData), static_cast<uint8_t*>(m[k].pData) + s.size[k]), c->Unmap(s.st[k], 0);
    s.busy = false, v.have = true;
  }
  Shot& s = v.s[v.next];
  if (s.busy) return;
  ID3D11Buffer* b[2] = {};
  c->PSGetConstantBuffers(7, 1, &b[0]);
  c->VSGetConstantBuffers(11, 1, &b[1]);
  bool ok = b[0] && b[1];
  for (int k = 0; k < 2 && ok; ++k) {
    D3D11_BUFFER_DESC d{};
    b[k]->GetDesc(&d);
    if (s.st[k] && s.size[k] != d.ByteWidth) Drop(s.st[k]);
    s.size[k] = d.ByteWidth;
    const D3D11_BUFFER_DESC sd{d.ByteWidth, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ};
    if (!s.st[k] && FAILED(g_dev->CreateBuffer(&sd, nullptr, &s.st[k]))) s.st[k] = nullptr, ok = false;
  }
  if (ok) {
    c->CopyResource(s.st[0], b[0]), c->CopyResource(s.st[1], b[1]);
    s.busy = true, v.next = (v.next + 1) % kStage;
  }
  Drop(b[0]), Drop(b[1]);
}
const uint8_t* RowOf(int view, uint32_t cb, uint32_t row) {  // beyond its end a buffer reads zero, as in the shader
  static const uint8_t zero[16] = {};
  const std::vector<uint8_t>& b = g_vc[view].b[cb == 11];
  return (row + 1) * 16ull <= b.size() ? &b[row * 16] : zero;
}

bool MakeClones(ID3D11VertexShader* vs, ID3D11PixelShader* ps) {
  if (g_cl.vs == vs && g_cl.ps == ps) return g_cl.ok;
  DropClones();
  std::vector<uint8_t> vb, pb;
  if (!CodeOf(vs, vb) || !CodeOf(ps, pb)) return ++g_st.why[kNoCode], false;  // looked for again at the next frame
  g_cl.vs = vs, g_cl.ps = ps;
  const auto r11 = spsrows::Rows11(), r7 = spsrows::Rows7();
  pep::PatchOpts vo;
  vo.rows = r11.data(), vo.nRows = static_cast<uint32_t>(r11.size());
  g_cl.vr = pep::PatchVsDualPosition(vb.data(), vb.size(), vo);
  const pep::PsViewBuffer bufs[2] = {{11, r11.data(), static_cast<uint32_t>(r11.size())}, {7, r7.data(), static_cast<uint32_t>(r7.size())}};
  pep::PsPatchOpts po;
  po.bufs = bufs, po.nBufs = 2;
  g_cl.pr = pep::PatchPsViewSelect(pb.data(), pb.size(), po);
  g_cl.pStock = g_cl.pr.why == pep::kPwNoViewRows;
  if (g_cl.vr.why != pep::kPwOk || (g_cl.pr.why != pep::kPwOk && !g_cl.pStock)) return false;
  if (g_sps) {
    nvsps::CustomSemantic sem[2] = {nvsps::MakeSemantic(nvsps::kSemXyzwRight, "NV_XYZW_RIGHT"), nvsps::MakeSemantic(nvsps::kSemViewportMask, "NV_VIEWPORT_MASK")};
    const nvsps::CreateVsEx x{nvsps::kCreateVsExVer, 2, sem, FALSE, FALSE};
    if (g_api.createVsEx(g_dev, g_cl.vr.blob.data(), g_cl.vr.blob.size(), nullptr, &x, &g_cl.v) != nvsps::kOk) return false;
  } else if (FAILED(g_dev->CreateVertexShader(g_cl.vr.blob.data(), g_cl.vr.blob.size(), nullptr, &g_cl.v))) {
    return false;
  }
  if (!g_cl.pStock && FAILED(g_dev->CreatePixelShader(g_cl.pr.blob.data(), g_cl.pr.blob.size(), nullptr, &g_cl.p))) return false;
  const D3D11_BUFFER_DESC v{static_cast<UINT>(g_cl.vr.rows.size() + 1) * 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
  const D3D11_BUFFER_DESC p{static_cast<UINT>(std::max<size_t>(g_cl.pr.rows.size(), 1)) * 32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
  return g_cl.ok = g_cl.v && SUCCEEDED(g_dev->CreateBuffer(&v, nullptr, &g_cl.vb)) && SUCCEEDED(g_dev->CreateBuffer(&p, nullptr, &g_cl.pb));
}

struct Bound {  // the output merger as it is, with what the arrays are made from
  ID3D11RenderTargetView* rtv[kMaxRt] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11Texture2D *t[kMaxRt] = {}, *d = nullptr;
  UINT sub[kMaxRt] = {}, n = 0, w = 0, h = 0;
  DXGI_FORMAT fmt[kMaxRt] = {}, tex[kMaxRt] = {}, dFmt = DXGI_FORMAT_UNKNOWN, dTex = DXGI_FORMAT_UNKNOWN;
  ~Bound() {
    for (auto*& p : rtv) Drop(p);
    for (auto*& p : t) Drop(p);
    Drop(dsv), Drop(d);
  }
};
inline bool FormatOk(DXGI_FORMAT f) {
  return f == DXGI_FORMAT_R8G8_UNORM || f == DXGI_FORMAT_R16G16_FLOAT || f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R16G16B16A16_FLOAT ||
         f == DXGI_FORMAT_R11G11B10_FLOAT || f == DXGI_FORMAT_R10G10B10A2_UNORM;
}
Why ReadBound(Ctx* c, Bound& b) {
  ID3D11UnorderedAccessView* u[D3D11_PS_CS_UAV_REGISTER_COUNT] = {};
  c->OMGetRenderTargets(kMaxRt, b.rtv, &b.dsv);
  while (b.n < kMaxRt && b.rtv[b.n]) ++b.n;
  bool uav = false;
  if (b.n < kMaxRt) c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, b.n, D3D11_PS_CS_UAV_REGISTER_COUNT - b.n, u);
  for (auto*& p : u) uav = uav || p, Drop(p);
  for (UINT i = b.n; i < kMaxRt; ++i) uav = uav || b.rtv[i];  // a gap in the row of targets: not DCS's
  if (uav || !b.n || !b.dsv) return kTargets;
  for (UINT i = 0; i <= b.n; ++i) {
    ID3D11Resource* r = nullptr;
    ID3D11View* v = i < b.n ? static_cast<ID3D11View*>(b.rtv[i]) : b.dsv;
    v->GetResource(&r);
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    if (r) r->GetType(&dim);
    if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) return Drop(r), kTargets;
    ID3D11Texture2D* const t = static_cast<ID3D11Texture2D*>(r);
    D3D11_TEXTURE2D_DESC d{};
    t->GetDesc(&d);
    (i < b.n ? b.t[i] : b.d) = t;
    if (!i) b.w = d.Width, b.h = d.Height;
    if (d.Width != b.w || d.Height != b.h || d.SampleDesc.Count != 1 || d.MipLevels != 1) return kTargets;
    if (i < b.n) {
      D3D11_RENDER_TARGET_VIEW_DESC vd{};
      b.rtv[i]->GetDesc(&vd);
      if (vd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY && vd.Texture2DArray.ArraySize == 1)
        b.sub[i] = vd.Texture2DArray.FirstArraySlice;
      else if (vd.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D)
        return kTargets;
      b.fmt[i] = vd.Format == DXGI_FORMAT_UNKNOWN ? d.Format : vd.Format, b.tex[i] = d.Format;
      if (!FormatOk(b.fmt[i])) return kFormat;
    } else {
      D3D11_DEPTH_STENCIL_VIEW_DESC vd{};
      b.dsv->GetDesc(&vd);
      if (d.ArraySize != 1 || vd.Flags) return kTargets;
      b.dFmt = vd.Format == DXGI_FORMAT_UNKNOWN ? d.Format : vd.Format;
      b.dTex = b.dFmt == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ? DXGI_FORMAT_R32G8X24_TYPELESS : DXGI_FORMAT_R32_TYPELESS;
      if (b.dFmt != DXGI_FORMAT_D32_FLOAT_S8X24_UINT && b.dFmt != DXGI_FORMAT_D32_FLOAT) return kFormat;
    }
  }
  return kGo;
}
bool SameArrays(const Bound& b) {
  bool same = g_ar.d && g_ar.w == b.w && g_ar.h == b.h && g_ar.n == b.n && g_ar.dFmt == b.dFmt;
  for (UINT i = 0; same && i < b.n; ++i) same = g_ar.rt[i].fmt == b.fmt[i] && g_ar.rt[i].tex == b.tex[i];
  return same;
}
bool MakeArrays(const Bound& b) {
  if (SameArrays(b)) return true;
  DropArrays();
  Arrays& a = g_ar;
  a.w = b.w, a.h = b.h, a.n = b.n, a.dFmt = b.dFmt, a.dTex = b.dTex;
  bool ok = true;
  for (UINT i = 0; i <= b.n && ok; ++i) {
    const bool depth = i == b.n;
    D3D11_TEXTURE2D_DESC d{b.w, b.h, 1, 2, depth ? b.dTex : b.tex[i], {1, 0}, D3D11_USAGE_DEFAULT, UINT(depth ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET) | D3D11_BIND_SHADER_RESOURCE};
    ID3D11Texture2D*& t = depth ? a.d : a.rt[i].t;
    ok = SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, &t));
    D3D11_SHADER_RESOURCE_VIEW_DESC s{};
    s.Format = !depth ? b.fmt[i] : b.dFmt == DXGI_FORMAT_D32_FLOAT ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY, s.Texture2DArray = {0, 1, 0, 2};
    ok = ok && SUCCEEDED(g_dev->CreateShaderResourceView(t, &s, depth ? &a.srv : &a.rt[i].srv));
    for (UINT k = 0; k < 2 && ok; ++k) {  // both slices, the second alone
      if (depth) {
        D3D11_DEPTH_STENCIL_VIEW_DESC v{b.dFmt, D3D11_DSV_DIMENSION_TEXTURE2DARRAY};
        v.Texture2DArray = {0, k, 2 - k};
        ok = SUCCEEDED(g_dev->CreateDepthStencilView(t, &v, k ? &a.second : &a.both));
      } else {
        D3D11_RENDER_TARGET_VIEW_DESC v{b.fmt[i], D3D11_RTV_DIMENSION_TEXTURE2DARRAY};
        v.Texture2DArray = {0, k, 2 - k};
        ok = SUCCEEDED(g_dev->CreateRenderTargetView(t, &v, k ? &a.rt[i].second : &a.rt[i].both));
        a.rt[i].fmt = b.fmt[i], a.rt[i].tex = b.tex[i];
      }
    }
  }
  if (!ok) DropArrays();
  return ok;
}
// Depth, stencil and blend state under which laying the second slice in gives what the draws themselves would have.
// *clear: the depth no surface can lie behind.
Why StateOk(Ctx* c, float* clear) {
  ID3D11DepthStencilState* ds = nullptr;
  ID3D11BlendState* bs = nullptr;
  UINT ref = 0, sm = 0;
  float f[4];
  c->OMGetDepthStencilState(&ds, &ref), c->OMGetBlendState(&bs, f, &sm);
  D3D11_DEPTH_STENCIL_DESC d{TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_LESS, FALSE};
  D3D11_BLEND_DESC b{};
  if (ds) ds->GetDesc(&d);
  if (bs) bs->GetDesc(&b);
  Drop(ds), Drop(bs);
  Why w = kGo;
  if (b.AlphaToCoverageEnable || sm != 0xffffffffu) w = kBlend;
  for (int i = 0; i < 8; ++i)
    if (b.RenderTarget[b.IndependentBlendEnable ? i : 0].BlendEnable) w = kBlend;
  const bool less = d.DepthFunc == D3D11_COMPARISON_LESS || d.DepthFunc == D3D11_COMPARISON_LESS_EQUAL;
  const bool more = d.DepthFunc == D3D11_COMPARISON_GREATER || d.DepthFunc == D3D11_COMPARISON_GREATER_EQUAL;
  if (!d.DepthEnable || d.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ALL || (!less && !more)) w = kDepth;
  if (d.StencilEnable)
    for (const D3D11_DEPTH_STENCILOP_DESC& o : {d.FrontFace, d.BackFace})  // written the same however often a texel is hit, and by either face
      if (o.StencilFunc != D3D11_COMPARISON_ALWAYS || o.StencilDepthFailOp != D3D11_STENCIL_OP_KEEP ||
          (o.StencilPassOp != D3D11_STENCIL_OP_KEEP && o.StencilPassOp != D3D11_STENCIL_OP_REPLACE && o.StencilPassOp != D3D11_STENCIL_OP_ZERO) ||
          o.StencilPassOp != d.FrontFace.StencilPassOp)
        w = kDepth;
  *clear = more ? 0.f : 1.f;
  return w;
}

// ---------------------------------------------------------------------------
// The left view's run
// ---------------------------------------------------------------------------
inline bool VendorMode(Ctx* c, bool on) { return !g_sps || g_api.setMode(c, on ? 2 : 1, on ? 1 : 0, on ? 1 : 0) == nvsps::kOk; }

void BindOurs(Ctx* c) {
  Raw<SetVs>(kVsSet, c, g_cl.v, nullptr, 0u);
  if (!g_cl.pStock) Raw<SetPs>(kPsSet, c, g_cl.p, nullptr, 0u), Raw<SetCb>(kPsCb, c, UINT(g_cl.pr.slot), 1u, &g_cl.pb);
  Raw<SetCb>(kVsCb, c, UINT(g_cl.vr.slot), 1u, &g_cl.vb);
}
Why Begin(Ctx* c) {
  if (!sfilt::g_table || (*reinterpret_cast<void***>(c))[sfilt::g_slot[sfilt::kHExecuteCommandList]] != sfilt::kHooks[sfilt::kHExecuteCommandList])
    return kList;  // a list inside the run would draw into targets we have copied: only the split filter tells us before
  if (!Resolve(c)) return kTable;
  if (!g_vc[0].have || !g_vc[1].have) return kNoConst;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  c->VSGetShader(&vs, nullptr, nullptr), c->PSGetShader(&ps, nullptr, nullptr);
  const bool cloned = vs && ps && MakeClones(vs, ps);
  const bool known = g_cl.vs == vs;
  Drop(vs), Drop(ps);  // identities: the context holds them
  if (!cloned) return known ? kNoClone : kNoCode;
  Bound b;
  float clear = 0;
  Why w = ReadBound(c, b);
  if (w == kGo) w = StateOk(c, &clear);
  if (w != kGo) return w;
  if (!MakeArrays(b)) return kFailed;

  std::vector<uint8_t> in((g_cl.vr.rows.size() + 1) * 16);
  for (size_t i = 0; i < g_cl.vr.rows.size(); ++i) memcpy(&in[i * 16], RowOf(1, 11, g_cl.vr.rows[i]), 16);
  const uint32_t mask = pep::PackViewportMasks(1, 2);
  memcpy(&in[g_cl.vr.rows.size() * 16], &mask, 4);
  c->UpdateSubresource(g_cl.vb, 0, nullptr, in.data(), 0, 0);
  if (!g_cl.pStock) {
    pep::BuildPsInject(g_cl.pr, [](int v, uint32_t cb, uint32_t row) { return RowOf(v, cb, row); }, in);
    c->UpdateSubresource(g_cl.pb, 0, nullptr, in.data(), 0, 0);
  }

  Run& r = g_run;
  r = Run{};
  r.nvp = r.nsc = 16;
  c->RSGetViewports(&r.nvp, r.vp), c->RSGetScissorRects(&r.nsc, r.sc);
  c->VSGetShader(&r.vs, nullptr, nullptr), c->PSGetShader(&r.ps, nullptr, nullptr), c->GSGetShader(&r.gs, nullptr, nullptr);
  c->VSGetConstantBuffers(g_cl.vr.slot, 1, &r.vcb);
  if (!g_cl.pStock) c->PSGetConstantBuffers(g_cl.pr.slot, 1, &r.pcb);
  for (UINT i = 0; i < b.n; ++i) std::swap(r.rtv[i], b.rtv[i]);
  std::swap(r.dsv, b.dsv);
  for (UINT i = 0; i < b.n; ++i) c->CopySubresourceRegion(g_ar.rt[i].t, 0, 0, 0, 0, b.t[i], b.sub[i], nullptr);
  c->CopySubresourceRegion(g_ar.d, 0, 0, 0, 0, b.d, 0, nullptr);
  c->ClearDepthStencilView(g_ar.second, D3D11_CLEAR_DEPTH | (b.dFmt == DXGI_FORMAT_D32_FLOAT ? 0 : D3D11_CLEAR_STENCIL), clear, 0);
  ID3D11RenderTargetView* t[kMaxRt] = {};
  for (UINT i = 0; i < b.n; ++i) t[i] = g_ar.rt[i].both;
  r.on = true;
  Raw<SetOm>(kOm, c, b.n, t, g_ar.both);
  const D3D11_VIEWPORT vp[2] = {r.vp[0], r.vp[0]};
  Raw<SetVp>(kVps, c, 2u, vp);
  if (r.nsc) {
    const D3D11_RECT sc[2] = {r.sc[0], r.sc[0]};
    Raw<SetSc>(kScis, c, 2u, sc);
  }
  if (g_testGs) Raw<SetGs>(kGsSet, c, g_testGs, nullptr, 0u);
  BindOurs(c);
  if (!VendorMode(c, true)) return kFailed;  // the caller ends the run
  return kGo;
}
// DCS's bindings back, each only where it is still ours; then its targets.
void End(Ctx* c) {
  Run& r = g_run;
  if (!r.on) return;
  r.on = false;
  if (!VendorMode(c, false)) g_dead = true;
  if (!Resolve(c)) g_dead = true;  // the entries of the run's begin are called
  const auto was = [&](bool ours, auto&& put) {
    if (ours) put();
    else ++g_st.replaced;  // DCS has set its own there since: it stays
  };
  {
    ID3D11VertexShader* v = nullptr;
    c->VSGetShader(&v, nullptr, nullptr);
    was(v == g_cl.v, [&] { Raw<SetVs>(kVsSet, c, r.vs, nullptr, 0u); });
    Drop(v);
    ID3D11Buffer* b = nullptr;
    c->VSGetConstantBuffers(g_cl.vr.slot, 1, &b);
    was(b == g_cl.vb, [&] { Raw<SetCb>(kVsCb, c, UINT(g_cl.vr.slot), 1u, &r.vcb); });
    Drop(b);
    if (!g_cl.pStock) {
      ID3D11PixelShader* p = nullptr;
      c->PSGetShader(&p, nullptr, nullptr);
      was(p == g_cl.p, [&] { Raw<SetPs>(kPsSet, c, r.ps, nullptr, 0u); });
      Drop(p);
      c->PSGetConstantBuffers(g_cl.pr.slot, 1, &b);
      was(b == g_cl.pb, [&] { Raw<SetCb>(kPsCb, c, UINT(g_cl.pr.slot), 1u, &r.pcb); });
      Drop(b);
    }
    if (g_testGs) Raw<SetGs>(kGsSet, c, r.gs, nullptr, 0u);
  }
  UINT nvp = 16, nsc = 16;
  D3D11_VIEWPORT vp[16];
  D3D11_RECT sc[16];
  c->RSGetViewports(&nvp, vp), c->RSGetScissorRects(&nsc, sc);
  was(nvp == 2 && !memcmp(&vp[0], &r.vp[0], sizeof(vp[0])) && !memcmp(&vp[1], &r.vp[0], sizeof(vp[0])), [&] { Raw<SetVp>(kVps, c, r.nvp, r.vp); });
  if (r.nsc) was(nsc == 2 && !memcmp(&sc[0], &r.sc[0], sizeof(sc[0])) && !memcmp(&sc[1], &r.sc[0], sizeof(sc[0])), [&] { Raw<SetSc>(kScis, c, r.nsc, r.sc); });
  ID3D11RenderTargetView* t = nullptr;
  ID3D11DepthStencilView* z = nullptr;
  c->OMGetRenderTargets(1, &t, &z);
  was(t == g_ar.rt[0].both && z == g_ar.both, [&] { Raw<SetOm>(kOm, c, g_ar.n, r.rtv, r.dsv); });
  Drop(t), Drop(z);
  for (UINT i = 0; i <= g_ar.n; ++i) {
    ID3D11Resource* o = nullptr;
    UINT sub = 0;
    if (i < g_ar.n) {
      D3D11_RENDER_TARGET_VIEW_DESC d{};
      r.rtv[i]->GetDesc(&d), r.rtv[i]->GetResource(&o);
      if (d.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY) sub = d.Texture2DArray.FirstArraySlice;
    } else {
      r.dsv->GetResource(&o);
    }
    c->CopySubresourceRegion(o, sub, 0, 0, 0, i < g_ar.n ? g_ar.rt[i].t : g_ar.d, 0, nullptr);
    Drop(o);
  }
  for (auto*& p : r.rtv) Drop(p);
  Drop(r.dsv), Drop(r.vs), Drop(r.ps), Drop(r.gs), Drop(r.vcb), Drop(r.pcb);
  if (r.draws) ++g_st.merged;
}

// ---------------------------------------------------------------------------
// The right view
// ---------------------------------------------------------------------------
Why Lay(Ctx* c) {
  if (!Resolve(c)) return kTable;
  Bound b;
  float clear = 0;
  Why w = ReadBound(c, b);
  if (w == kGo) w = StateOk(c, &clear);
  if (w != kGo) return w;
  if (!SameArrays(b)) return kTargets;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11RasterizerState* rs = nullptr;
  ID3D11ShaderResourceView *was[kMaxRt + 1] = {}, *s[kMaxRt + 1] = {};
  c->VSGetShader(&vs, nullptr, nullptr), c->PSGetShader(&ps, nullptr, nullptr), c->RSGetState(&rs), c->PSGetShaderResources(0, kMaxRt + 1, was);
  for (UINT i = 0; i < b.n; ++i) s[i + 1] = g_ar.rt[i].srv;
  s[0] = g_ar.srv;
  Raw<SetSrv>(kPsSrv, c, 0u, b.n + 1, s);
  Raw<SetRs>(kRsSet, c, g_rs);
  Raw<SetVs>(kVsSet, c, g_vsFull, nullptr, 0u), Raw<SetPs>(kPsSet, c, g_psLay[b.n], nullptr, 0u);
  Raw<DrawV>(kDrawV, c, 3u, 0u);
  Raw<SetVs>(kVsSet, c, vs, nullptr, 0u), Raw<SetPs>(kPsSet, c, ps, nullptr, 0u);
  Raw<SetRs>(kRsSet, c, rs);
  Raw<SetSrv>(kPsSrv, c, 0u, b.n + 1, was);
  Drop(vs), Drop(ps), Drop(rs);
  for (auto*& p : was) Drop(p);
  ++g_st.laid;
  return kGo;
}

// ---------------------------------------------------------------------------
// What the observer tells (compute_cull_observe.h g_drawAsk, g_endAsk). Answers: 0 as it came, 1 not at all, 2 and tell me after.
// ---------------------------------------------------------------------------
int AskBody(Ctx* c, UINT n, bool main) {
  if (g_seq != ccull::g_seq) {
    g_seq = ccull::g_seq, g_drawn.clear(), g_at = 0, g_begun = g_laid = g_never = false;
    g_last = g_lastNow, g_lastN = g_nowN, g_lastNow = nullptr, g_nowN = 0;
  }
  if (!main) return End(c), 0;
  const int view = ccull::g_w.view;
  const ccull::Key k{ccull::g_w.ib, ccull::g_w.t[0], ccull::g_w.t[1]};
  if (view == 0) {
    g_lastNow = k.ib, ++g_nowN;
    if (!g_begun) {
      g_begun = true;
      Shoot(c, 0);
      const Why w = Begin(c);
      ++g_st.why[w];
      if (w != kGo) End(c);
    }
    if (!g_run.on) return 0;
    ID3D11VertexShader* v = nullptr;
    c->VSGetShader(&v, nullptr, nullptr);
    if (v != g_cl.v) {
      if (v != g_run.vs) return Drop(v), End(c), 0;
      ++g_st.rebound;  // DCS set its own again
      if (!Resolve(c)) return Drop(v), End(c), 0;
      BindOurs(c);
    }
    Drop(v);
    g_drawn.push_back({k, n}), ++g_run.draws, ++g_st.drawn;
    return k.ib == g_last && g_nowN >= g_lastN ? 2 : 0;
  }
  if (!g_laid) {
    g_laid = true;
    Shoot(c, 1);
    if (!g_drawn.empty()) {
      const Why w = Lay(c);
      if (w != kGo) ++g_st.why[w], g_never = true;
    }
  }
  if (!g_never)
    for (size_t i = g_at; i < g_drawn.size(); ++i)
      if (g_drawn[i].k == k && g_drawn[i].n == n) return g_at = i + 1, ++g_st.skipped, 1;
  ++g_st.stock;
  return 0;
}
void Fault(Ctx* c) {
  g_dead = true;
  __try {
    if (g_run.on) End(c);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    VendorMode(c, false);
  }
}
int Ask(Ctx* c, UINT n, bool main) {
  if (g_dead.load(std::memory_order_relaxed) && !g_run.on) return 0;
  __try {
    return AskBody(c, n, main && !g_dead.load(std::memory_order_relaxed));
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    Fault(c);
  }
  return 0;
}
// The window ends, a command list comes, or the draw answered with 2 is out.
void AskEnd(Ctx* c) {
  if (!g_run.on) return;
  __try {
    End(c);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    Fault(c);
  }
}
void BeforeList(void* c) {
  if (g_run.on && c == ccull::g_ctx && GetCurrentThreadId() == ptiming::g_topTid.load(std::memory_order_relaxed)) AskEnd(static_cast<Ctx*>(c));
}

// ---------------------------------------------------------------------------
// On and off (worker). The observer must be installed: it holds the context and calls us.
// ---------------------------------------------------------------------------
std::string LayHlsl(UINT n) {
  std::string s = "Texture2DArray<float> d:register(t0);";
  char b[160];
  for (UINT i = 0; i < n; ++i) snprintf(b, sizeof(b), "Texture2DArray c%u:register(t%u);", i, i + 1), s += b;
  s += "struct O{";
  for (UINT i = 0; i < n; ++i) snprintf(b, sizeof(b), "float4 c%u:SV_Target%u;", i, i), s += b;
  s += "float d:SV_Depth;};O main(float4 p:SV_Position){uint3 q=uint3(p.xy,1);O o;o.d=d[q];if(o.d==0||o.d==1)discard;";
  for (UINT i = 0; i < n; ++i) snprintf(b, sizeof(b), "o.c%u=c%u[q];", i, i), s += b;
  return s + "return o;}";
}
void Free() {
  DropClones(), DropArrays(), DropConst();
  Drop(g_vsFull), Drop(g_rs);
  for (auto*& p : g_psLay) Drop(p);
  Drop(g_dev);
  g_drawn.clear(), g_seq = ~0ull, g_last = g_lastNow = nullptr;
}
std::string Start(ID3D11Device* dev, ID3D11GeometryShader* testGs = nullptr) {
  if (g_on.load()) return "";
  if (g_dead.load()) return "off for this session after a fault";
  if (!g_armed.load() && !testGs) return "[D3D] StereoTerrainArm was not 1 when DCS started: its shaders' bytes are not known";
  if (!dev) return "no D3D device yet";
  g_testGs = testGs, g_sps = false;
  if (!testGs) {
    HMODULE m = GetModuleHandleW(L"nvapi64.dll");  // the driver loads it itself on its own cards; never loaded by us
    nvsps::QuerySps q{nvsps::kQuerySpsVer, 0};
    if (!m || nvsps::Bind(m, g_api) || g_api.query(dev, &q) != nvsps::kOk || (q.bits & 3) != 3)
      return "this card or driver has no single-pass stereo with a second position: DCS draws as always";
    g_sps = true;
  }
  if (!chainfast::LoadCompiler()) return "no shader compiler";
  for (int i = 0; i < kCalls; ++i)
    if ((g_call[i] = DcsQv_ContextSlot(kCallNames[i])) < 0) return "context slots unknown";
  g_dev = dev, g_dev->AddRef();
  const auto comp = [&](const std::string& s, const char* t) {
    ID3DBlob *b = nullptr, *e = nullptr;
    chainfast::g_compile(s.c_str(), s.size(), "stereo terrain", nullptr, nullptr, "main", t, 0, 0, &b, &e);
    Drop(e);
    return b;
  };
  ID3DBlob* b = comp("float4 main(uint i:SV_VertexID):SV_Position{return float4(i==1?3:-1,i==2?-3:1,0.5,1);}", "vs_5_0");
  bool ok = b && SUCCEEDED(dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_vsFull));
  Drop(b);
  for (UINT n = 1; n <= kMaxRt && ok; ++n) {
    b = comp(LayHlsl(n), "ps_5_0");
    ok = b && SUCCEEDED(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_psLay[n]));
    Drop(b);
  }
  const D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, FALSE};
  ok = ok && SUCCEEDED(dev->CreateRasterizerState(&rd, &g_rs));
  if (!ok) return Free(), "a shader or state could not be made";
  sfilt::g_beforeEcl.store(&BeforeList);
  ccull::g_endAsk.store(&AskEnd), ccull::g_drawAsk.store(&Ask);
  g_on = true;
  return "";
}
// After the observer has gone (ccull::Uninstall waits for the pass that runs), or with no pass running.
void Stop() {
  if (!g_on.exchange(false)) return;
  ccull::g_drawAsk.store(nullptr);
  Sleep(50);  // a window that is open ends its run through g_endAsk
  for (int i = 0; i < 200 && (ccull::g_busy.load() || ccull::g_w.open); ++i) Sleep(5);
  ccull::g_endAsk.store(nullptr), sfilt::g_beforeEcl.store(nullptr);
  Sleep(20);
  Free();
}
std::string Line(double frames) {
  char b[700];
  const double f = frames > 0 ? frames : 1;
  int k = snprintf(b, sizeof(b), "stereo terrain: TIMING ONLY, the right eye is wrong. frames=%.0f merged=%llu laid=%llu per frame: drawn=%.1f skipped=%.1f stock_right=%.1f; rebound=%llu replaced=%llu dead=%d stood aside:",
                   frames, static_cast<unsigned long long>(g_st.merged.exchange(0)), static_cast<unsigned long long>(g_st.laid.exchange(0)), g_st.drawn.exchange(0) / f,
                   g_st.skipped.exchange(0) / f, g_st.stock.exchange(0) / f, static_cast<unsigned long long>(g_st.rebound.exchange(0)), static_cast<unsigned long long>(g_st.replaced.exchange(0)), g_dead.load());
  for (int i = kGo + 1; i < kWhys && k > 0 && k < static_cast<int>(sizeof(b)); ++i) k += snprintf(b + k, sizeof(b) - k, " %s=%llu", kWhyNames[i], static_cast<unsigned long long>(g_st.why[i].exchange(0)));
  g_st.why[kGo] = 0;
  return b;
}

}  // namespace spst
