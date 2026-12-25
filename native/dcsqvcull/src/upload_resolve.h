// NGModel's per-frame model data upload and the buffer class it writes through, found by content: the places the empty
// item skip's write guard hooks (empty_item_guard.h).
// Written for direct upload and its counters (removed 2026-12-25), whose namespace it keeps (the callers say
// ducount::Resolve).
// Included once from main.cpp inside its anonymous namespace, after alloc_slab.h.
#pragma once

namespace ducount {

constexpr int kUploadSlot = 8;
constexpr uint32_t kUploadRva = 0xbdb0;  // the analysed build's (tests' oracle); found by content (ResolveIn)
constexpr size_t kSbD3dBuffer = 0x20;  // DX11StructuredBuffer: ID3D11Buffer* [V dx11backend 0x3222d]
constexpr size_t kSbRenderer = 0x10;   // DX11StructuredBuffer: DX11Renderer* [V dx11backend 0x32226]
constexpr size_t kRendererCtx = 0x30;  // DX11Renderer: immediate context [V dx11backend 0x32239]
constexpr size_t kSbUsage = 0x44;      // DX11StructuredBuffer: D3D11_USAGE [V dx11backend 0x321e4]

// Update-robust S7a: what the guard relies on, found by content (resolve/manifest_gen.h lever DirectUploadCount):
// StructBufferManager's slot-8 upload by its slot and masked hash, the Page fields it reads (used, data, GPU buffer,
// stride) and the update slot it calls; DX11StructuredBuffer by RTTI, Map (slot 3, hashed: usage, renderer, D3D buffer,
// the renderer's context); DX11Renderer's vtable by RTTI. Every learnt value must be the one this file and
// allocslab::Page are compiled for.
// Writes only through the grants. nullptr when everything verified (r filled), else the refusal.
struct Resolved {
  uint32_t sbmVt = 0, upload = 0, sbVt = 0, map = 0, rendVt = 0;
  resolve::Grant uploadSlot;  // StructBufferManager vt[8]
  resolve::Grant rendVtbl;    // DX11Renderer's whole vtable (its draw entries)
};
const char* ResolveIn(resolve::Engine& e, const uint8_t* ng, const uint8_t* dx, Resolved* r) {
  namespace rg = resolve::gen;
  static thread_local std::string line;
  e.ResolveModule(rg::kNGModel, ng);
  e.ResolveModule(rg::kdx11backend, dx);
  const resolve::Engine::Decision d = e.Lever(rg::kLeverDirectUploadCount);
  if (!d.ready) {
    line = d.line;
    return line.c_str();
  }
  auto v = [&](uint16_t dep) { return e.Dep(dep).value; };
  if (v(rg::NG_uploadPageUsed) != static_cast<int64_t>(offsetof(allocslab::Page, used)) ||
      v(rg::NG_uploadPageData) != static_cast<int64_t>(offsetof(allocslab::Page, data)) ||
      v(rg::NG_uploadPageGpuBuf) != static_cast<int64_t>(offsetof(allocslab::Page, gpuBuf)) ||
      v(rg::NG_uploadPageStride) != static_cast<int64_t>(allocslab::kPageStride))
    return "direct upload: the upload's Page layout (used, data, GPU buffer, stride) differs from the compiled one";
  if (v(rg::NG_uploadUpdateSlot) != 2 * 8) return "direct upload: the upload does not call DX11StructuredBuffer slot 2";
  if (v(rg::DX_sbUsage) != static_cast<int64_t>(kSbUsage) || v(rg::DX_sbD3dBuffer) != static_cast<int64_t>(kSbD3dBuffer) ||
      v(rg::DX_sbRenderer) != static_cast<int64_t>(kSbRenderer) || v(rg::DX_rendererContext) != static_cast<int64_t>(kRendererCtx))
    return "direct upload: DX11StructuredBuffer's layout (usage, D3D buffer, renderer, context) differs from the compiled one";
  r->sbmVt = e.Dep(rg::NG_sbmVtbl).rva;
  r->upload = e.Dep(rg::NG_sbmUpload).rva;
  r->sbVt = e.Dep(rg::DX_structuredBufferVtbl).rva;
  r->map = e.Dep(rg::DX_sbMap).rva;
  r->rendVt = e.Dep(rg::DX_rendererVtbl).rva;
  r->uploadSlot = e.GrantFor(rg::NG_sbmVtbl, kUploadSlot * sizeof(void*), sizeof(void*));
  r->rendVtbl = e.GrantFor(rg::DX_rendererVtbl);
  if (!r->uploadSlot.ok() || !r->rendVtbl.ok()) return "direct upload: no write grant";
  return nullptr;
}
// The payload's resolution (its engine, the loaded modules).
const char* Resolve(const uint8_t* ng, const uint8_t* dx, Resolved* r) {
  std::lock_guard<std::mutex> lock(resolve::payload::Mu());
  return ResolveIn(resolve::payload::Get(), ng, dx, r);
}

}  // namespace ducount
