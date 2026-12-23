// For w1_water_test.h and the compute cull tests.
#pragma once
#include <functional>

// The upload capture of the empty terrain items on this context, as [D3D] EmptyItemSkip has it in DCS: Arm() is what
// empty_live.h FrameStep does at every top-level pass begin. see: what it saw.
struct UploadCapture {
  static inline std::function<void(ID3D11Resource*, const void*)> see;
  ID3D11DeviceContext* const c;
  ID3D11DeviceContext* const ctxWas = chainfast::g_ctx;
  void** const vtWas = asubg::g_tpVt;
  void* const seenWas = asubg::g_tpSeen[asubg::kTpUpdate];
  explicit UploadCapture(ID3D11DeviceContext* ctx) : c(ctx) {
    chainfast::g_ctx = c, asubg::g_tpVt = nullptr, asubg::g_tpSeen[asubg::kTpUpdate] = nullptr;
    asubg::g_obsUpload = [](ID3D11DeviceContext*, ID3D11Resource* r, const D3D11_BOX*, const void* p) { if (see) see(r, p); };
  }
  void Arm() { asubg::ArmUpload(c); }
  ~UploadCapture() {
    asubg::WithdrawUpload();
    asubg::g_obsUpload = nullptr, see = nullptr;
    asubg::g_tpVt = vtWas, asubg::g_tpSeen[asubg::kTpUpdate] = seenWas, chainfast::g_ctx = ctxWas;
  }
  UploadCapture(const UploadCapture&) = delete;
  UploadCapture& operator=(const UploadCapture&) = delete;
};
