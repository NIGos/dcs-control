#pragma once
// Offline prototype. No binding from a DCS resource key to a semantic element
// exists. In particular do NOT turn a +c9 value or a stable pointer into proof.
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>

namespace helmet_isolation {
using Microsoft::WRL::ComPtr;
enum class Cue { unknown, fixed, conformal, mixed, glass };
struct Run {
  bool enabled = false;
  unsigned indicator = 0, eye = 0, eyeMask = 0;
  Cue cue = Cue::unknown;
  bool immutableDraw = false;    // single known draw, no state changes or UAV writes
  bool finalColour = false;     // no interleaving or occluders
  bool registered = false;      // projection, clip and source serial verified
  bool recoverable = false;     // original submission available even on refusal
  bool eligible() const noexcept {
    return enabled && indicator == 2 && eye < 2 && eyeMask <= 3 && (eyeMask & (1u << eye)) &&
           cue == Cue::fixed && immutableDraw && finalColour && registered && recoverable;
  }
};

inline bool over(const D3D11_BLEND_DESC& d) noexcept {
  const auto& b = d.RenderTarget[0];
  return !d.AlphaToCoverageEnable && !d.IndependentBlendEnable && b.BlendEnable &&
    b.SrcBlend == D3D11_BLEND_SRC_ALPHA && b.DestBlend == D3D11_BLEND_INV_SRC_ALPHA &&
    b.BlendOp == D3D11_BLEND_OP_ADD && b.SrcBlendAlpha == D3D11_BLEND_ONE &&
    b.DestBlendAlpha == D3D11_BLEND_ONE && b.BlendOpAlpha == D3D11_BLEND_OP_ADD &&
    b.RenderTargetWriteMask == D3D11_COLOR_WRITE_ENABLE_ALL;
}
inline HRESULT makeCoverage(ID3D11Device* device, ID3D11BlendState* original, ID3D11BlendState** out) noexcept {
  if (!device || !original || !out) return E_INVALIDARG;
  D3D11_BLEND_DESC d{};
  original->GetDesc(&d);
  if (!over(d)) return E_INVALIDARG;
  d.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
  return device->CreateBlendState(&d,out);
}

// Deliberately narrow. An immutable draw cannot change PS, IA, viewport,
// scissors, depth or blend. Only OM bindings and the blend are substituted.
// Never wrap RenderObject::render in this: it can bind materials internally.
class Redirect {
  ID3D11DeviceContext* active{};
  ComPtr<ID3D11RenderTargetView> scene;
  ComPtr<ID3D11DepthStencilView> depth;
  ComPtr<ID3D11BlendState> original;
  FLOAT factor[4]{};
  UINT mask{};
  static bool compatible(ID3D11RenderTargetView* a, ID3D11RenderTargetView* b) noexcept {
    D3D11_RENDER_TARGET_VIEW_DESC x{}, y{};
    a->GetDesc(&x); b->GetDesc(&y);
    if (x.Format != DXGI_FORMAT_R16G16B16A16_FLOAT || y.Format != x.Format ||
        x.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D || y.ViewDimension != x.ViewDimension ||
        x.Texture2D.MipSlice || y.Texture2D.MipSlice) return false;
    ComPtr<ID3D11Resource> src, dst;
    a->GetResource(&src); b->GetResource(&dst);
    if (!src || !dst || src.Get() == dst.Get()) return false;
    D3D11_TEXTURE2D_DESC s{}, t{};
    static_cast<ID3D11Texture2D*>(src.Get())->GetDesc(&s);
    static_cast<ID3D11Texture2D*>(dst.Get())->GetDesc(&t);
    return s.Width==t.Width && s.Height==t.Height && s.SampleDesc.Count==1 && t.SampleDesc.Count==1;
  }
public:
  Redirect() = default;
  Redirect(const Redirect&) = delete;
  Redirect& operator=(const Redirect&) = delete;
  bool begin(const Run& r, ID3D11DeviceContext* ctx, ID3D11RenderTargetView* expected,
             ID3D11RenderTargetView* target, ID3D11BlendState* expectedBlend, ID3D11BlendState* coverage) noexcept {
    if (!r.eligible() || active || !ctx || !expected || !target || !expectedBlend || !coverage) return false;
    // The target is private to this operation and unbound elsewhere.
    ID3D11RenderTargetView* rt[8]{};
    ctx->OMGetRenderTargets(8,rt,depth.ReleaseAndGetAddressOf());
    scene.Attach(rt[0]);
    bool single = true;
    for (unsigned i=1;i<8;i++) if (rt[i]) { rt[i]->Release(); single=false; }
    if (!single || scene.Get()!=expected || !compatible(expected,target)) return false;
    // OMSetRenderTargets can disturb otherwise idle OM UAVs. An unused
    // binding is still state owned by the caller, so reject it as well.
    ID3D11UnorderedAccessView* uavs[D3D11_1_UAV_SLOT_COUNT]{};
    const UINT slots = ctx->GetType()==D3D11_DEVICE_CONTEXT_IMMEDIATE ? D3D11_PS_CS_UAV_REGISTER_COUNT : 0;
    if (!slots) return false;
    ComPtr<ID3D11Device> device, other;
    ctx->GetDevice(&device); target->GetDevice(&other);
    if (other.Get()!=device.Get()) return false;
    const UINT count = device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1 ? D3D11_1_UAV_SLOT_COUNT : slots;
    ctx->OMGetRenderTargetsAndUnorderedAccessViews(0,nullptr,nullptr,0,count,uavs);
    for (UINT i=0;i<count;++i) if (uavs[i]) { uavs[i]->Release(); single=false; }
    if (!single) return false;
    coverage->GetDevice(other.ReleaseAndGetAddressOf());
    if (other.Get()!=device.Get()) return false;
    if (depth) {
      D3D11_DEPTH_STENCIL_VIEW_DESC d{};
      depth->GetDesc(&d);
      if (!(d.Flags & D3D11_DSV_READ_ONLY_DEPTH)) return false;
      if ((d.Format==DXGI_FORMAT_D24_UNORM_S8_UINT || d.Format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT) &&
          !(d.Flags & D3D11_DSV_READ_ONLY_STENCIL)) return false;
    }
    ctx->OMGetBlendState(original.ReleaseAndGetAddressOf(),factor,&mask);
    if (original.Get()!=expectedBlend) return false;
    D3D11_BLEND_DESC d{};
    original->GetDesc(&d);
    if (!over(d)) return false;
    coverage->GetDesc(&d);
    if (d.RenderTarget[0].DestBlendAlpha!=D3D11_BLEND_INV_SRC_ALPHA) return false;
    d.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_ONE;
    if (!over(d)) return false;
    active=ctx;
    active->OMSetRenderTargets(1,&target,depth.Get());
    active->OMSetBlendState(coverage,factor,mask);
    return true;
  }
  ~Redirect() {
    if (active) {
      active->OMSetRenderTargets(1,scene.GetAddressOf(),depth.Get());
      active->OMSetBlendState(original.Get(),factor,mask);
    }
  }
};
} // namespace helmet_isolation
