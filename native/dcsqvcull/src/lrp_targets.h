// Left + right periphery in one pass (lever "lrp", artifacts/audit-2026-12-09/lr-periphery/PLAN.md), stream S2: the
// render-target slice plumbing. One draw under NVAPI single-pass stereo writes the left periphery into slice 0 and
// the right periphery into slice 1 of the bound render-target arrays (RT index offset kRtIndexOffset). DCS's own
// targets are one resource per eye, so the pair draws into private arrays and the slices are copied back.
//
// What DCS binds (gdd census 2026-11-17, F-2 ramp, 4 views; the same set in the 2026-10-11 census at 476x468):
//   GBufferPass        RT0-4 = slices 0..4 of ONE Texture2DArray R8G8_UNORM (49, 5 slices; GBuffer.hlsl packs two
//                      channels per target), RT5 = R16G16_FLOAT (34, motion vectors), DSV R32G8X24_TYPELESS (19,
//                      D32_FLOAT_S8X24_UINT view, reverse-Z GREATER_EQUAL); periphery 624x616, focus 1132x1120;
//   RiversPass / WaterSeaPass  RT0-2 = the same array's slices 0..2, RT3 = the RT5 texture, the same depth;
//   GBufferLightingPass / TransparentDecalPass / TransparentPass  R16G16B16A16_FLOAT (10) + the G-buffer depth;
//   TerrainShadowPass / SimpleFlatShadowPass  R8_UNORM (61) + a per-view R32G8X24 depth;
//   WaterWaveMaskPass  R16G16_UNORM (35) + R32_TYPELESS (39) depth, ONE resource reused by all four views (refused
//                      here: kWhySameResource, the pair needs two);
//   SSAO R8_UNORM / R16_FLOAT (54), SSLR R8G8B8A8_UNORM (28): screen-space, not paired. Every target has 1 mip and 1
//   sample; L and R periphery targets have equal descriptions.
//
// Layout: every DCS resource of the left eye gets one private array of twice its slices; DCS slice s of eye e lives
// in array slice 2 s + e. A bound DCS view (always one slice) becomes
//   - the pair view: Texture2DArray, FirstArraySlice 2 s, ArraySize 2 (stereo view v lands in slice 2 s + v: the RT
//     index offset is 1 for every bound target, as SPS requires one offset for all of them);
//   - the slice views: ArraySize 1 at 2 s + e, for a stock draw into one eye's slice (a refused clone keeps one draw
//     per eye, PLAN "refusal = stock path").
// Aliasing DCS's targets instead of copying is not possible on D3D11: SPS writes both views into ONE resource, while
// DCS samples each eye's G-buffer through its own Texture2DArray SRV of 5 contiguous slices (and Texture2D SRVs of
// RT5 / depth that cannot view an array): no layout lets both eyes' views and DCS's views share a resource. So the
// slices are copied: CopyOut after the paired passes (both eyes), and CopyIn where DCS drew into its targets before
// the paired part (ClearPair mirrors DCS's clears instead, which costs nothing).
//
// Measured (test/lrp_targets_test.h, QV_LRPT_HW=1, RTX 5090, 2026-12-09): the G-buffer binding's copy-out of both
// eyes (2 x 7 copies) costs a median 52 us at 476x468, 54 us at 624x616, 76 us at 1132x1120 GPU time, about 3.7 us
// per copy whatever its size (fixed cost per copy); copy-in costs the same. Arrays: 16.1 MiB at 624x616 by texel bytes
// (+14.8 MiB process local usage measured). SPS into these views = two stock passes byte for byte on the GPU.
//
// Rules kept: no draw dropped (a refused binding = stock path: Prepare returns null and says why); our own calls go
// through Calls (S9 passes the original context entries when they are hooked); nothing here touches NVAPI (the
// stereo switch is S1/S9's). Header only, d3d11 only, so tests and the payload include it alike.
#pragma once
#include <d3d11.h>
#include <stdint.h>
#include <string.h>

namespace lrpt {

constexpr UINT kRtIndexOffset = 1;  // SetSinglePassStereoMode(ctx, 2, kRtIndexOffset, ...) with the pair views bound
constexpr int kMaxRt = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
constexpr int kDsSlot = kMaxRt;           // slot index of the depth-stencil view in a Binding
constexpr int kMaxSlots = kMaxRt + 1;
constexpr int kMaxResources = 16;         // distinct DCS resources of the left eye (one array each)
constexpr int kMaxBindings = 16;          // distinct bound view sets (G-buffer, rivers, transparent, ...)
constexpr UINT kMaxSlices = 32;           // slices of one DCS resource (masks are 32 bits; DCS uses 5)

enum Why : int {
  kWhyOk = 0,
  kWhyNoDevice,        // null device or context
  kWhyNoTargets,       // nothing bound
  kWhyLayout,          // the two eyes bind different slot counts / a slot bound in one eye only
  kWhyViewDimension,   // not a Texture2D / Texture2DArray view (multisampled, 1D, 3D, buffer)
  kWhyViewSlices,      // a view of more than one slice, or a mip other than 0
  kWhyViewDesc,        // the two eyes' views differ in format, slice or flags
  kWhyResource,        // not a Texture2D, or its description is unreadable
  kWhyResourceDesc,    // the two eyes' resources differ (size, format, slices, bind flags)
  kWhySameResource,    // both eyes bind the same resource (WaterWaveMaskPass): no second slice to write
  kWhyMips,            // a resource with more than one mip
  kWhySamples,         // multisampled
  kWhyFormat,          // a format whose texel size is unknown (block-compressed, video)
  kWhyMisc,            // cube / shared / GDI resources
  kWhyFull,            // the resource or binding tables are full
  kWhyCreate,          // CreateTexture2D / Create*View failed (out of VRAM, device removed)
  kWhyCount
};

inline const char* WhyText(int w) {
  static const char* const k[kWhyCount] = {
      "ok", "no device", "no targets bound", "the eyes bind different slots", "view is not a single-sample 2D (array) view",
      "view spans more than one slice or mip", "the eyes' views differ", "resource is not a 2D texture",
      "the eyes' resources differ", "both eyes bind the same resource", "resource has more than one mip",
      "multisampled", "format without a known texel size", "cube, shared or GDI resource", "tables full",
      "resource or view creation failed"};
  return w >= 0 && w < kWhyCount ? k[w] : "?";
}

// Bytes per texel of the formats a render target or depth may have; 0: refused (block-compressed, packed video).
inline UINT TexelBytes(DXGI_FORMAT f) {
  const UINT v = static_cast<UINT>(f);
  if (v >= 1 && v <= 4) return 16;     // R32G32B32A32
  if (v >= 5 && v <= 8) return 12;     // R32G32B32
  if (v >= 9 && v <= 22) return 8;     // R16G16B16A16, R32G32, R32G8X24 / D32_FLOAT_S8X24 / its views
  if (v >= 23 && v <= 47) return 4;    // R10G10B10A2, R11G11B10, R8G8B8A8, R16G16, R32, R24G8 / D24S8 / its views
  if (v >= 48 && v <= 59) return 2;    // R8G8, R16 / D16
  if (v >= 60 && v <= 65) return 1;    // R8, A8 (66 R1_UNORM: bit-packed, refused)
  if (v == 67 || v == 68 || v == 69) return 4;  // R9G9B9E5, R8G8_B8G8, G8R8_G8B8
  if (v >= 85 && v <= 86) return 2;    // B5G6R5, B5G5R5A1
  if (v >= 87 && v <= 93) return 4;    // B8G8R8A8 / X8 family, R10G10B10_XR_BIAS
  if (v == 115) return 2;              // B4G4R4A4
  return 0;
}

// The context calls this file makes. A null entry calls the context's interface (fine outside the hooks); S9 sets
// the hooked entries to the originals so our own binds and copies never re-enter its hooks.
struct Calls {
  void(STDMETHODCALLTYPE* omSetRenderTargets)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*,
                                              ID3D11DepthStencilView*) = nullptr;
  void(STDMETHODCALLTYPE* copySubresourceRegion)(ID3D11DeviceContext*, ID3D11Resource*, UINT, UINT, UINT, UINT,
                                                 ID3D11Resource*, UINT, const D3D11_BOX*) = nullptr;
  void(STDMETHODCALLTYPE* clearRenderTargetView)(ID3D11DeviceContext*, ID3D11RenderTargetView*, const FLOAT[4]) = nullptr;
  void(STDMETHODCALLTYPE* clearDepthStencilView)(ID3D11DeviceContext*, ID3D11DepthStencilView*, UINT, FLOAT, UINT8) = nullptr;
};

// One eye's bound output views, as OMGetRenderTargets returns them (Capture AddRefs, Drop releases).
struct Bound {
  ID3D11RenderTargetView* rtv[kMaxRt] = {};
  ID3D11DepthStencilView* dsv = nullptr;
  static Bound Capture(ID3D11DeviceContext* ctx) {
    Bound b;
    if (ctx) ctx->OMGetRenderTargets(kMaxRt, b.rtv, &b.dsv);
    return b;
  }
  void Drop() {
    for (auto*& v : rtv)
      if (v) v->Release(), v = nullptr;
    if (dsv) dsv->Release(), dsv = nullptr;
  }
  UINT NumRtv() const {
    UINT n = kMaxRt;
    while (n && !rtv[n - 1]) --n;
    return n;
  }
};

// Which way a binding is bound.
enum Mode : int { kPair = -1, kEye0 = 0, kEye1 = 1 };

struct Stats {
  uint64_t arraysCreated = 0, arraysReleased = 0, bindingsCreated = 0, bindingsReleased = 0, refusals = 0;
  uint64_t copiesIn = 0, copiesOut = 0, binds = 0, clears = 0;
  int lastWhy = kWhyOk;
};

class Pair;

// One bound view set of the pair (the G-buffer pass's, the rivers pass's, ...). Owned by its Pair.
struct Binding {
  // Per slot: the DCS views of both eyes it stands for (held: identity), the resource it maps to, the DCS slice.
  ID3D11View* dcs[2][kMaxSlots] = {};
  int res[kMaxSlots] = {};              // index into the Pair's resources, -1: slot unbound
  UINT slice[kMaxSlots] = {};           // the DCS slice the view points at
  ID3D11RenderTargetView* pairRtv[kMaxRt] = {};
  ID3D11RenderTargetView* eyeRtv[2][kMaxRt] = {};
  ID3D11DepthStencilView* pairDsv = nullptr;
  ID3D11DepthStencilView* eyeDsv[2] = {};
  UINT numRtv = 0;
  uint32_t lastUse = 0;
  bool used = false;
};

class Pair {
 public:
  Pair() = default;
  Pair(const Pair&) = delete;
  Pair& operator=(const Pair&) = delete;
  ~Pair() { Release(); }

  // The binding standing for the two eyes' view sets (left = the left periphery pass's, right = the right one's),
  // created on first sight and reused while the same DCS views are bound. Null: refused, the pass stays stock; *why
  // says why. Render thread only.
  Binding* Prepare(ID3D11Device* dev, const Bound& left, const Bound& right, int* why = nullptr) {
    int w = kWhyOk;
    Binding* b = PrepareImpl(dev, left, right, w);
    stats_.lastWhy = w;
    if (!b) ++stats_.refusals;
    if (why) *why = w;
    return b;
  }

  // Binds the binding's views: kPair = both slices (the stereo draw, RT index offset kRtIndexOffset), kEye0/1 = that
  // eye's slices only (a stock draw for that eye). Marks the slices written for CopyOutTouched.
  void Bind(ID3D11DeviceContext* ctx, const Binding* b, int mode, const Calls& c = Calls()) {
    if (!ctx || !b) return;
    ID3D11RenderTargetView* const* r = mode == kPair ? b->pairRtv : b->eyeRtv[mode == kEye1];
    ID3D11DepthStencilView* d = mode == kPair ? b->pairDsv : b->eyeDsv[mode == kEye1];
    if (c.omSetRenderTargets) c.omSetRenderTargets(ctx, b->numRtv, b->numRtv ? r : nullptr, d);
    else ctx->OMSetRenderTargets(b->numRtv, b->numRtv ? r : nullptr, d);
    for (int s = 0; s < kMaxSlots; ++s)
      if (b->res[s] >= 0) {
        if (mode != kEye1) res_[b->res[s]].touched[0] |= 1u << b->slice[s];
        if (mode != kEye0) res_[b->res[s]].touched[1] |= 1u << b->slice[s];
      }
    ++stats_.binds;
  }

  // The slot of a DCS view in a binding (render target 0..7 or kDsSlot) and its eye; -1 if the binding does not
  // stand for it. For S9's clear mirror: DCS clears its left view -> ClearRtv / ClearDsv on the slot.
  int SlotOf(const Binding* b, const ID3D11View* dcsView, int* eye = nullptr) const {
    if (!b || !dcsView) return -1;
    for (int e = 0; e < 2; ++e)
      for (int s = 0; s < kMaxSlots; ++s)
        if (b->dcs[e][s] == dcsView) {
          if (eye) *eye = e;
          return s;
        }
    return -1;
  }

  // Clears a slot's slices (kPair: both, kEye0/1: one), as DCS's clear of its own view would.
  void ClearRtv(ID3D11DeviceContext* ctx, const Binding* b, int slot, int mode, const FLOAT color[4], const Calls& c = Calls()) {
    if (!ctx || !b || slot < 0 || slot >= kMaxRt || b->res[slot] < 0) return;
    ID3D11RenderTargetView* v = mode == kPair ? b->pairRtv[slot] : b->eyeRtv[mode == kEye1][slot];
    if (c.clearRenderTargetView) c.clearRenderTargetView(ctx, v, color);
    else ctx->ClearRenderTargetView(v, color);
    Touch(b, slot, mode);
    ++stats_.clears;
  }
  void ClearDsv(ID3D11DeviceContext* ctx, const Binding* b, int mode, UINT flags, FLOAT depth, UINT8 stencil, const Calls& c = Calls()) {
    if (!ctx || !b || b->res[kDsSlot] < 0) return;
    ID3D11DepthStencilView* v = mode == kPair ? b->pairDsv : b->eyeDsv[mode == kEye1];
    if (c.clearDepthStencilView) c.clearDepthStencilView(ctx, v, flags, depth, stencil);
    else ctx->ClearDepthStencilView(v, flags, depth, stencil);
    Touch(b, kDsSlot, mode);
    ++stats_.clears;
  }

  // DCS's targets of one eye -> that eye's slices, for every slice the binding maps (what DCS drew before the
  // paired part). Marks them touched (their content is the eye's now).
  void CopyIn(ID3D11DeviceContext* ctx, const Binding* b, int eye, const Calls& c = Calls()) {
    if (!ctx || !b || eye < 0 || eye > 1) return;
    for (int s = 0; s < kMaxSlots; ++s) {
      if (b->res[s] < 0 || SlotSeenBefore(b, s)) continue;
      Res& r = res_[b->res[s]];
      Copy(ctx, c, r.arr, Sub(r, 2 * b->slice[s] + eye), r.dcs[eye], Sub(r, b->slice[s]));
      r.touched[eye] |= 1u << b->slice[s];
      ++stats_.copiesIn;
    }
  }
  // One eye's slices -> DCS's targets of that eye, for every slice the binding maps.
  void CopyOut(ID3D11DeviceContext* ctx, const Binding* b, int eye, const Calls& c = Calls()) {
    if (!ctx || !b || eye < 0 || eye > 1) return;
    for (int s = 0; s < kMaxSlots; ++s) {
      if (b->res[s] < 0 || SlotSeenBefore(b, s)) continue;
      Res& r = res_[b->res[s]];
      Copy(ctx, c, r.dcs[eye], Sub(r, b->slice[s]), r.arr, Sub(r, 2 * b->slice[s] + eye));
      ++stats_.copiesOut;
    }
  }
  // Every slice of one eye written since the last call (any binding: the G-buffer pass and the rivers pass share
  // targets) -> DCS's targets of that eye; then forgets them. Returns the copies made.
  uint32_t CopyOutTouched(ID3D11DeviceContext* ctx, int eye, const Calls& c = Calls()) {
    if (!ctx || eye < 0 || eye > 1) return 0;
    uint32_t n = 0;
    for (int i = 0; i < kMaxResources; ++i) {
      Res& r = res_[i];
      if (!r.arr) continue;
      for (UINT s = 0; s < r.slices; ++s)
        if (r.touched[eye] >> s & 1) {
          Copy(ctx, c, r.dcs[eye], Sub(r, s), r.arr, Sub(r, 2 * s + eye));
          ++n;
        }
      r.touched[eye] = 0;
    }
    stats_.copiesOut += n;
    return n;
  }
  void ForgetTouched() {
    for (Res& r : res_) r.touched[0] = r.touched[1] = 0;
  }

  // Frame bookkeeping: Tick once per frame; ReleaseUnused drops bindings (then arrays) unused for `frames` frames,
  // so a resized or reallocated DCS target set does not keep its arrays (and DCS's old targets) alive.
  void Tick() { ++frame_; }
  void ReleaseUnused(uint32_t frames) {
    for (Binding& b : bind_)
      if (b.used && frame_ - b.lastUse > frames) DropBinding(b);
    for (Res& r : res_)
      if (r.arr && !ResInUse(&r - res_)) DropRes(r);
  }
  void Release() {
    for (Binding& b : bind_)
      if (b.used) DropBinding(b);
    for (Res& r : res_)
      if (r.arr) DropRes(r);
  }

  // VRAM: the arrays' texel bytes (the driver adds alignment and metadata: measured on the GPU by the test).
  uint64_t ArrayBytes() const {
    uint64_t n = 0;
    for (const Res& r : res_)
      if (r.arr) n += r.sliceBytes * r.slices * 2;
    return n;
  }
  // Bytes one eye's CopyOut of a binding moves (read and written once each).
  uint64_t CopyBytes(const Binding* b) const {
    uint64_t n = 0;
    if (!b) return 0;
    for (int s = 0; s < kMaxSlots; ++s)
      if (b->res[s] >= 0 && !SlotSeenBefore(b, s)) n += res_[b->res[s]].sliceBytes;
    return n;
  }
  int Arrays() const {
    int n = 0;
    for (const Res& r : res_) n += r.arr != nullptr;
    return n;
  }
  int Bindings() const {
    int n = 0;
    for (const Binding& b : bind_) n += b.used;
    return n;
  }
  // The private array a slot maps to (tests and the S9 image verify read it).
  ID3D11Texture2D* ArrayOf(const Binding* b, int slot, UINT* arraySlice0 = nullptr) const {
    if (!b || slot < 0 || slot >= kMaxSlots || b->res[slot] < 0) return nullptr;
    if (arraySlice0) *arraySlice0 = 2 * b->slice[slot];
    return res_[b->res[slot]].arr;
  }
  const Stats& stats() const { return stats_; }

 private:
  struct Res {
    ID3D11Texture2D* dcs[2] = {};  // held: identity (a pointer DCS freed cannot come back as another texture)
    ID3D11Texture2D* arr = nullptr;
    D3D11_TEXTURE2D_DESC desc = {};  // DCS's (left eye)
    UINT slices = 0;
    uint64_t sliceBytes = 0;
    uint32_t touched[2] = {};
  };
  Res res_[kMaxResources];
  Binding bind_[kMaxBindings];
  Stats stats_;
  uint32_t frame_ = 0;

  static UINT Sub(const Res&, UINT slice) { return D3D11CalcSubresource(0, slice, 1); }

  static void Copy(ID3D11DeviceContext* ctx, const Calls& c, ID3D11Resource* dst, UINT dsub, ID3D11Resource* src, UINT ssub) {
    // Whole subresources, no box: the only copy depth-stencil resources allow.
    if (c.copySubresourceRegion) c.copySubresourceRegion(ctx, dst, dsub, 0, 0, 0, src, ssub, nullptr);
    else ctx->CopySubresourceRegion(dst, dsub, 0, 0, 0, src, ssub, nullptr);
  }

  // A slot mapping the same resource slice as an earlier slot (a view bound twice) is copied once.
  static bool SlotSeenBefore(const Binding* b, int s) {
    for (int k = 0; k < s; ++k)
      if (b->res[k] == b->res[s] && b->slice[k] == b->slice[s]) return true;
    return false;
  }

  void Touch(const Binding* b, int slot, int mode) {
    Res& r = res_[b->res[slot]];
    if (mode != kEye1) r.touched[0] |= 1u << b->slice[slot];
    if (mode != kEye0) r.touched[1] |= 1u << b->slice[slot];
  }

  bool ResInUse(ptrdiff_t i) const {
    for (const Binding& b : bind_)
      if (b.used)
        for (int s = 0; s < kMaxSlots; ++s)
          if (b.res[s] == i) return true;
    return false;
  }

  template <class T>
  static void Rel(T*& p) {
    if (p) p->Release();
    p = nullptr;
  }

  void DropBinding(Binding& b) {
    for (int e = 0; e < 2; ++e)
      for (auto*& v : b.dcs[e]) Rel(v);
    for (auto*& v : b.pairRtv) Rel(v);
    for (int e = 0; e < 2; ++e) {
      for (auto*& v : b.eyeRtv[e]) Rel(v);
      Rel(b.eyeDsv[e]);
    }
    Rel(b.pairDsv);
    b = Binding();
    ++stats_.bindingsReleased;
  }
  void DropRes(Res& r) {
    Rel(r.dcs[0]);
    Rel(r.dcs[1]);
    Rel(r.arr);
    r = Res();
    ++stats_.arraysReleased;
  }

  // A bound DCS view, read: its resource (AddRef'd), its slice, the view description pieces that must match.
  struct ViewInfo {
    ID3D11Texture2D* tex = nullptr;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    UINT slice = 0, flags = 0;
  };
  static int ReadView(ID3D11View* v, bool depth, ViewInfo& out) {
    UINT mip = 0, count = 1;
    if (depth) {
      D3D11_DEPTH_STENCIL_VIEW_DESC d;
      static_cast<ID3D11DepthStencilView*>(v)->GetDesc(&d);
      out.format = d.Format, out.flags = d.Flags;
      if (d.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2D) mip = d.Texture2D.MipSlice;
      else if (d.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2DARRAY)
        mip = d.Texture2DArray.MipSlice, out.slice = d.Texture2DArray.FirstArraySlice, count = d.Texture2DArray.ArraySize;
      else return kWhyViewDimension;
    } else {
      D3D11_RENDER_TARGET_VIEW_DESC d;
      static_cast<ID3D11RenderTargetView*>(v)->GetDesc(&d);
      out.format = d.Format;
      if (d.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D) mip = d.Texture2D.MipSlice;
      else if (d.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY)
        mip = d.Texture2DArray.MipSlice, out.slice = d.Texture2DArray.FirstArraySlice, count = d.Texture2DArray.ArraySize;
      else return kWhyViewDimension;
    }
    if (mip != 0 || count != 1 || out.slice >= kMaxSlices) return kWhyViewSlices;
    ID3D11Resource* r = nullptr;
    v->GetResource(&r);
    if (!r) return kWhyResource;
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    r->GetType(&dim);
    if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
      r->Release();
      return kWhyResource;
    }
    out.tex = static_cast<ID3D11Texture2D*>(r);
    return kWhyOk;
  }

  static bool SameDesc(const D3D11_TEXTURE2D_DESC& a, const D3D11_TEXTURE2D_DESC& b) {
    return a.Width == b.Width && a.Height == b.Height && a.MipLevels == b.MipLevels && a.ArraySize == b.ArraySize &&
           a.Format == b.Format && a.SampleDesc.Count == b.SampleDesc.Count &&
           a.SampleDesc.Quality == b.SampleDesc.Quality && a.BindFlags == b.BindFlags && a.MiscFlags == b.MiscFlags;
  }

  // The array of a left-eye DCS resource (found or created). -1 and w set on refusal.
  int FindOrMakeRes(ID3D11Device* dev, ID3D11Texture2D* l, ID3D11Texture2D* r, int& w) {
    for (int i = 0; i < kMaxResources; ++i)
      if (res_[i].arr && res_[i].dcs[0] == l) {
        if (res_[i].dcs[1] != r) return w = kWhyResourceDesc, -1;  // the left target pairs with another right one
        return i;
      }
    if (l == r) return w = kWhySameResource, -1;
    D3D11_TEXTURE2D_DESC dl, dr;
    l->GetDesc(&dl);
    r->GetDesc(&dr);
    if (!SameDesc(dl, dr)) return w = kWhyResourceDesc, -1;
    if (dl.SampleDesc.Count != 1) return w = kWhySamples, -1;
    if (dl.MipLevels != 1) return w = kWhyMips, -1;
    if (dl.MiscFlags & (D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX |
                        D3D11_RESOURCE_MISC_GDI_COMPATIBLE | D3D11_RESOURCE_MISC_SHARED_NTHANDLE))
      return w = kWhyMisc, -1;
    const UINT bpt = TexelBytes(dl.Format);
    if (!bpt) return w = kWhyFormat, -1;
    if (dl.ArraySize > kMaxSlices || dl.ArraySize * 2 > D3D11_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION) return w = kWhyViewSlices, -1;
    int slot = -1;
    for (int i = 0; i < kMaxResources && slot < 0; ++i)
      if (!res_[i].arr) slot = i;
    if (slot < 0) return w = kWhyFull, -1;
    D3D11_TEXTURE2D_DESC d = dl;
    d.ArraySize = dl.ArraySize * 2;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.CPUAccessFlags = 0;
    d.MiscFlags = 0;  // (cube / shared / GDI refused above; nothing else matters for one mip)
    ID3D11Texture2D* a = nullptr;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &a)) || !a) return w = kWhyCreate, -1;
    Res& x = res_[slot];
    x.arr = a;
    x.dcs[0] = l, l->AddRef();
    x.dcs[1] = r, r->AddRef();
    x.desc = dl;
    x.slices = dl.ArraySize;
    x.sliceBytes = static_cast<uint64_t>(dl.Width) * dl.Height * bpt;
    ++stats_.arraysCreated;
    return slot;
  }

  Binding* PrepareImpl(ID3D11Device* dev, const Bound& left, const Bound& right, int& w) {
    if (!dev) return w = kWhyNoDevice, nullptr;
    ID3D11View* lv[kMaxSlots], *rv[kMaxSlots];
    for (int s = 0; s < kMaxRt; ++s) lv[s] = left.rtv[s], rv[s] = right.rtv[s];
    lv[kDsSlot] = left.dsv, rv[kDsSlot] = right.dsv;
    bool any = false;
    for (int s = 0; s < kMaxSlots; ++s) {
      if (!lv[s] != !rv[s]) return w = kWhyLayout, nullptr;
      any |= lv[s] != nullptr;
    }
    if (!any) return w = kWhyNoTargets, nullptr;
    // Already known: the same views in every slot.
    for (Binding& b : bind_) {
      if (!b.used) continue;
      bool same = true;
      for (int s = 0; s < kMaxSlots && same; ++s) same = b.dcs[0][s] == lv[s] && b.dcs[1][s] == rv[s];
      if (same) {
        b.lastUse = frame_;
        return &b;
      }
    }
    Binding* nb = nullptr;
    for (Binding& b : bind_)
      if (!b.used) {
        nb = &b;
        break;
      }
    if (!nb) return w = kWhyFull, nullptr;
    Binding b;
    for (int s = 0; s < kMaxSlots; ++s) b.res[s] = -1;
    D3D11_RENDER_TARGET_VIEW_DESC rdesc[kMaxRt] = {};
    D3D11_DEPTH_STENCIL_VIEW_DESC ddesc = {};
    for (int s = 0; s < kMaxSlots && w == kWhyOk; ++s) {
      if (!lv[s]) continue;
      const bool depth = s == kDsSlot;
      ViewInfo li, ri;
      w = ReadView(lv[s], depth, li);
      if (w == kWhyOk) w = ReadView(rv[s], depth, ri);
      if (w == kWhyOk && (li.format != ri.format || li.slice != ri.slice || li.flags != ri.flags)) w = kWhyViewDesc;
      if (w == kWhyOk) {
        const int i = FindOrMakeRes(dev, li.tex, ri.tex, w);
        if (i >= 0) {
          if (li.slice >= res_[i].slices) w = kWhyViewSlices;
          b.res[s] = i, b.slice[s] = li.slice;
        }
      }
      if (li.tex) li.tex->Release();
      if (ri.tex) ri.tex->Release();
      if (w != kWhyOk) break;
      if (depth) {
        ddesc.Format = li.format, ddesc.Flags = li.flags;
        ddesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
      } else {
        rdesc[s].Format = li.format;
        rdesc[s].ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
      }
    }
    // The views on the arrays.
    for (int s = 0; s < kMaxSlots && w == kWhyOk; ++s) {
      if (b.res[s] < 0) continue;
      ID3D11Texture2D* a = res_[b.res[s]].arr;
      const UINT first = 2 * b.slice[s];
      bool ok = true;
      if (s == kDsSlot) {
        D3D11_DEPTH_STENCIL_VIEW_DESC d = ddesc;
        d.Texture2DArray.FirstArraySlice = first, d.Texture2DArray.ArraySize = 2;
        ok = SUCCEEDED(dev->CreateDepthStencilView(a, &d, &b.pairDsv));
        for (UINT e = 0; e < 2 && ok; ++e) {
          d.Texture2DArray.FirstArraySlice = first + e, d.Texture2DArray.ArraySize = 1;
          ok = SUCCEEDED(dev->CreateDepthStencilView(a, &d, &b.eyeDsv[e]));
        }
      } else {
        D3D11_RENDER_TARGET_VIEW_DESC d = rdesc[s];
        d.Texture2DArray.FirstArraySlice = first, d.Texture2DArray.ArraySize = 2;
        ok = SUCCEEDED(dev->CreateRenderTargetView(a, &d, &b.pairRtv[s]));
        for (UINT e = 0; e < 2 && ok; ++e) {
          d.Texture2DArray.FirstArraySlice = first + e, d.Texture2DArray.ArraySize = 1;
          ok = SUCCEEDED(dev->CreateRenderTargetView(a, &d, &b.eyeRtv[e][s]));
        }
      }
      if (!ok) w = kWhyCreate;
    }
    if (w != kWhyOk) {
      // Nothing half-made stays: the views go, arrays no binding uses go.
      for (auto*& v : b.pairRtv) Rel(v);
      for (int e = 0; e < 2; ++e) {
        for (auto*& v : b.eyeRtv[e]) Rel(v);
        Rel(b.eyeDsv[e]);
      }
      Rel(b.pairDsv);
      for (int i = 0; i < kMaxResources; ++i)
        if (res_[i].arr && !ResInUse(i)) {
          bool mine = false;
          for (int s = 0; s < kMaxSlots; ++s) mine |= b.res[s] == i;
          if (mine) DropRes(res_[i]);
        }
      return nullptr;
    }
    for (int s = 0; s < kMaxSlots; ++s) {
      if (!lv[s]) continue;
      b.dcs[0][s] = lv[s], lv[s]->AddRef();
      b.dcs[1][s] = rv[s], rv[s]->AddRef();
    }
    b.numRtv = left.NumRtv();
    b.used = true;
    b.lastUse = frame_;
    *nb = b;
    ++stats_.bindingsCreated;
    return nb;
  }
};

}  // namespace lrpt
