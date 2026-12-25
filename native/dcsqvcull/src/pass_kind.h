// DCS's render passes by kind, read from the inline name in the pass object (length at +8, at most 32 characters at +0x10),
// and the device and boundary probe the pass instruments share (measure_kit.h's chain census).
// Included once from main.cpp after gpu_pass_timing.h.
#pragma once

namespace plod {

ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
std::unordered_map<void*, int> g_kind;  // render thread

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
  return g_ctx != nullptr;
}

// The boundary callback the census rides on (render thread).
using BFn = void (*)(void*, bool, int);
std::atomic<BFn> g_probe{nullptr};
std::atomic<bool> g_installedCb{false};
void OnBoundary(void* pass, bool begin, int depth) {
  if (GetCurrentThreadId() != ptiming::g_topTid.load(std::memory_order_relaxed)) return;
  if (BFn pr = g_probe.load(std::memory_order_relaxed)) pr(pass, begin, depth);
}
bool InstallCallback() {
  ptiming::Install();
  if (!ptiming::g_orig) return false;
  EnsureDevice();
  if (!g_ctx) return false;
  ptiming::g_viewBoundary = &OnBoundary;
  g_installedCb = true;
  return true;
}
void Shutdown() {
  if (g_installedCb.load()) {
    ptiming::BoundaryFn me = &OnBoundary;
    ptiming::g_viewBoundary.compare_exchange_strong(me, nullptr);
    Sleep(50);
  }
  if (g_ctx) g_ctx->Release();
  if (g_dev) g_dev->Release();
  g_ctx = nullptr;
  g_dev = nullptr;
}

}  // namespace plod
