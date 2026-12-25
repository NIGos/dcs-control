// DCS's render passes by kind, read from the inline name in the pass object (length at +8, at most 32 characters at +0x10),
// and the device and boundary probe the pass instruments share (measure_kit.h's chain census).
// Included once from main.cpp after gpu_pass_timing.h.
#pragma once

namespace plod {

ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
void* g_bufVt = nullptr;         // d3d11's ID3D11Buffer vtable

std::unordered_map<void*, int> g_kind;

enum Kind { kOther, kLights, kHeight, kCascade, kHmd, kGBuffer };

int KindRaw(void* pass) {
  __try {
    const uint8_t* b = static_cast<const uint8_t*>(pass);
    const uint64_t n = *reinterpret_cast<const uint64_t*>(b + 8);
    if (n == 0 || n > 32) return kOther;
    const char* s = reinterpret_cast<const char*>(b + 0x10);
    auto is = [&](const char* w) { return n == strlen(w) && memcmp(s, w, n) == 0; };
    if (is("LightsBuffersPass")) return kLights;
    if (is("HeightMapPass")) return kHeight;
    if (is("CopyToHMDPass")) return kHmd;
    if (is("GBufferPass")) return kGBuffer;
    if (n == 18 && memcmp(s, "CascadeShadowPass", 17) == 0) return kCascade;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
  return kOther;
}
int KindOf(void* pass) {
  auto it = g_kind.find(pass);
  if (it != g_kind.end()) return it->second;
  const int k = KindRaw(pass);
  if (g_kind.size() < 4096) g_kind.emplace(pass, k);
  return k;
}

bool EnsureDevice() {
  if (g_ctx) return true;
  ID3D11Device* dev = shadowinst::g_device;
  if (!dev) return false;
  dev->AddRef();
  g_dev = dev;
  dev->GetImmediateContext(&g_ctx);
  D3D11_BUFFER_DESC d{};
  d.ByteWidth = 16;
  d.Usage = D3D11_USAGE_DEFAULT;
  d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  ID3D11Buffer* b = nullptr;
  if (SUCCEEDED(dev->CreateBuffer(&d, nullptr, &b)) && b) {
    g_bufVt = *reinterpret_cast<void**>(b);
    b->Release();
  }
  return g_ctx != nullptr;
}

using BFn = void (*)(void*, bool, int);
std::atomic<BFn> g_probe{nullptr};  // uav_overlap.h's callback, chained here
std::atomic<bool> g_installedCb{false};

}  // namespace plod
