// Rig panel layer: TEST-ONLY OpenXR API layer. Not a shipped component, never registered or installed.
// Loaded FIRST in XR_ENABLE_API_LAYERS (next to the application), where a kneeboard program sits: it adds two small
// quad layers, half transparent, to every frame of the application that has layers of its own (GitHub #79).
//
// The quads show one image, cleared once. A D3D11 session only (DCS's); on another binding it forwards.
// Switch: `[rig] panels` = 0 / 1 in the ofxr_bridge.ini beside the loaded frame generation layer, read four times a
// second (no such key: RIGPANEL_DEFAULT, else 0; with 0 every call is forwarded). RIGPANEL_INI names another file.
// Log: <RIGTAP_DIR>\rigpanel.log, a line for each change and one with the counts every 10 s.
// The application's call never fails because of this layer: an error switches the panels off for good and is logged.
#include <windows.h>
#include <d3d11.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>
namespace {
PFN_xrGetInstanceProcAddr g_next = nullptr;
XrInstance g_instance = XR_NULL_HANDLE;
PFN_xrEndFrame g_end = nullptr;
PFN_xrCreateSession g_createSession = nullptr;
PFN_xrDestroySession g_destroySession = nullptr;
XrSession g_session = XR_NULL_HANDLE;
ID3D11Device* g_device = nullptr;
XrSwapchain g_chain = XR_NULL_HANDLE;
XrSpace g_space = XR_NULL_HANDLE;
bool g_dead = false, g_on = false;
ULONGLONG g_polled = 0, g_told = 0;
unsigned long long g_frames = 0, g_added = 0;
constexpr int kWidth = 512, kHeight = 256;

void Log(const char* format, ...) {
  char dir[1024];
  if (!GetEnvironmentVariableA("RIGTAP_DIR", dir, sizeof(dir))) return;
  FILE* file = nullptr;
  if (fopen_s(&file, (std::string(dir) + "\\rigpanel.log").c_str(), "a") || !file) return;
  SYSTEMTIME t; GetLocalTime(&t);
  fprintf(file, "%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  va_list args; va_start(args, format); vfprintf(file, format, args); va_end(args);
  fputc('\n', file); fclose(file);
}
template <class T> T Proc(const char* name) {
  PFN_xrVoidFunction f = nullptr;
  return g_next && XR_SUCCEEDED(g_next(g_instance, name, &f)) ? reinterpret_cast<T>(f) : nullptr;
}
bool Wanted() {
  static std::string path;
  if (path.empty()) {
    char text[1024];
    if (GetEnvironmentVariableA("RIGPANEL_INI", text, sizeof(text))) path = text;
    else if (HMODULE m = GetModuleHandleA("XR_APILAYER_XRFrameBridge_diagnostic.dll"); m && GetModuleFileNameA(m, text, sizeof(text)))
      path = std::string(text).substr(0, std::string(text).find_last_of("\\/") + 1) + "ofxr_bridge.ini";
    if (path.empty()) return false;
    Log("switch: [rig] panels in %s", path.c_str());
  }
  char value[8];
  const int usual = GetEnvironmentVariableA("RIGPANEL_DEFAULT", value, sizeof(value)) ? atoi(value) : 0;
  return GetPrivateProfileIntA("rig", "panels", usual, path.c_str()) != 0;
}
bool Fail(const char* what, long long code) {
  Log("ERROR %s (%lld): the panels stay off", what, code); g_dead = true; return false;
}
bool Ready() {
  if (g_chain != XR_NULL_HANDLE) return true;
  if (!g_device) return Fail("no D3D11 session", 0);
  auto formats = Proc<PFN_xrEnumerateSwapchainFormats>("xrEnumerateSwapchainFormats");
  auto create = Proc<PFN_xrCreateSwapchain>("xrCreateSwapchain");
  auto images = Proc<PFN_xrEnumerateSwapchainImages>("xrEnumerateSwapchainImages");
  auto acquire = Proc<PFN_xrAcquireSwapchainImage>("xrAcquireSwapchainImage");
  auto wait = Proc<PFN_xrWaitSwapchainImage>("xrWaitSwapchainImage");
  auto release = Proc<PFN_xrReleaseSwapchainImage>("xrReleaseSwapchainImage");
  auto space = Proc<PFN_xrCreateReferenceSpace>("xrCreateReferenceSpace");
  if (!formats || !create || !images || !acquire || !wait || !release || !space) return Fail("a function is missing", 0);
  uint32_t n = 0; formats(g_session, 0, &n, nullptr);
  std::vector<int64_t> list(n); if (n) formats(g_session, n, &n, list.data());
  int64_t format = 0;
  for (int64_t want : {int64_t(DXGI_FORMAT_B8G8R8A8_UNORM_SRGB), int64_t(DXGI_FORMAT_R8G8B8A8_UNORM_SRGB), int64_t(DXGI_FORMAT_R8G8B8A8_UNORM)}) {
    for (int64_t have : list) if (!format && have == want) format = want;
  }
  if (!format) return Fail("no 8-bit format", n);
  XrReferenceSpaceCreateInfo view{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
  view.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW; view.poseInReferenceSpace.orientation.w = 1;
  XrResult r = space(g_session, &view, &g_space); if (XR_FAILED(r)) return Fail("xrCreateReferenceSpace", r);
  XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
  info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
  info.format = format; info.sampleCount = 1; info.width = kWidth; info.height = kHeight;
  info.faceCount = info.arraySize = info.mipCount = 1;
  XrSwapchain chain = XR_NULL_HANDLE;
  r = create(g_session, &info, &chain); if (XR_FAILED(r)) return Fail("xrCreateSwapchain", r);
  n = 0; images(chain, 0, &n, nullptr);
  std::vector<XrSwapchainImageD3D11KHR> texture(n, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
  r = images(chain, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(texture.data()));
  if (XR_FAILED(r) || !n) return Fail("xrEnumerateSwapchainImages", r);
  uint32_t index = 0;
  r = acquire(chain, nullptr, &index); if (XR_FAILED(r)) return Fail("xrAcquireSwapchainImage", r);
  XrSwapchainImageWaitInfo forever{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; forever.timeout = 1'000'000'000;
  r = wait(chain, &forever); if (r != XR_SUCCESS) return Fail("xrWaitSwapchainImage", r);
  D3D11_RENDER_TARGET_VIEW_DESC desc{}; desc.Format = DXGI_FORMAT(format); desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
  ID3D11RenderTargetView* target = nullptr;
  HRESULT h = g_device->CreateRenderTargetView(texture[index].texture, &desc, &target);
  if (SUCCEEDED(h)) {
    ID3D11DeviceContext* context = nullptr; g_device->GetImmediateContext(&context);
    const float colour[4] = {0.05f, 0.2f, 0.25f, 0.5f};
    context->ClearRenderTargetView(target, colour); target->Release(); context->Release();
  }
  r = release(chain, nullptr);
  if (FAILED(h)) return Fail("CreateRenderTargetView", h);
  if (XR_FAILED(r)) return Fail("xrReleaseSwapchainImage", r);
  g_chain = chain;
  Log("panels ready: one swapchain %dx%d, format %lld, %u images, two quads of it", kWidth, kHeight, (long long)format, n);
  return true;
}
XrResult XRAPI_CALL EndFrame(XrSession session, const XrFrameEndInfo* info) {
  if (!info || session != g_session || g_dead) return g_end(session, info);
  const ULONGLONG now = GetTickCount64();
  if (now - g_polled >= 250) {
    g_polled = now;
    if (const bool on = Wanted(); on != g_on) { g_on = on; Log("panels %s (frame %llu)", on ? "on" : "off", g_frames); }
  }
  ++g_frames;
  if (now - g_told >= 10'000) { g_told = now; Log("frames %llu, with panels %llu", g_frames, g_added); }
  if (!g_on || !info->layerCount || !info->layers || !Ready()) return g_end(session, info);
  XrCompositionLayerQuad quads[2]{};
  std::vector<const XrCompositionLayerBaseHeader*> layers(info->layers, info->layers + info->layerCount);
  for (int i = 0; i < 2; ++i) {
    XrCompositionLayerQuad& q = quads[i]; q.type = XR_TYPE_COMPOSITION_LAYER_QUAD;
    q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    q.space = g_space; q.eyeVisibility = XR_EYE_VISIBILITY_BOTH; q.subImage.swapchain = g_chain;
    q.subImage.imageRect = {{i * kWidth / 2, 0}, {kWidth / 2, kHeight}};
    q.pose.orientation.w = 1; q.pose.position = {i ? 0.25f : -0.25f, -0.35f, -1.0f}; q.size = {0.12f, 0.12f};
    layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&q));
  }
  XrFrameEndInfo with = *info; with.layerCount = uint32_t(layers.size()); with.layers = layers.data();
  const XrResult r = g_end(session, &with);
  ++g_added;
  if (r == XR_ERROR_LAYER_INVALID || r == XR_ERROR_VALIDATION_FAILURE || r == XR_ERROR_LAYER_LIMIT_EXCEEDED || r == XR_ERROR_SWAPCHAIN_RECT_INVALID) {
    Fail("xrEndFrame with the panels", r); return g_end(session, info);
  }
  return r;
}
XrResult XRAPI_CALL CreateSession(XrInstance instance, const XrSessionCreateInfo* info, XrSession* session) {
  const XrResult r = g_createSession(instance, info, session);
  if (XR_FAILED(r) || !info || !session) return r;
  g_session = *session; g_chain = XR_NULL_HANDLE; g_space = XR_NULL_HANDLE; g_dead = false; g_on = false;
  if (g_device) { g_device->Release(); g_device = nullptr; }
  for (auto* n = static_cast<const XrBaseInStructure*>(info->next); n; n = n->next)
    if (n->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR && (g_device = reinterpret_cast<const XrGraphicsBindingD3D11KHR*>(n)->device)) g_device->AddRef();
  Log("session created, D3D11 %s", g_device ? "yes" : "NO");
  return r;
}
XrResult XRAPI_CALL DestroySession(XrSession session) {
  if (session == g_session) {   // the swapchain and the space go with the session
    Log("session destroyed: frames %llu, with panels %llu", g_frames, g_added);
    g_session = XR_NULL_HANDLE; g_chain = XR_NULL_HANDLE; g_space = XR_NULL_HANDLE;
    if (g_device) { g_device->Release(); g_device = nullptr; }
  }
  return g_destroySession(session);
}
XrResult XRAPI_CALL GetProc(XrInstance instance, const char* name, PFN_xrVoidFunction* function) {
  if (!g_next || !name || !function) return XR_ERROR_VALIDATION_FAILURE;
  const XrResult r = g_next(instance, name, function);
  if (XR_FAILED(r)) return r;
  if (!strcmp(name, "xrEndFrame") && g_end) *function = reinterpret_cast<PFN_xrVoidFunction>(EndFrame);
  if (!strcmp(name, "xrCreateSession") && g_createSession) *function = reinterpret_cast<PFN_xrVoidFunction>(CreateSession);
  if (!strcmp(name, "xrDestroySession") && g_destroySession) *function = reinterpret_cast<PFN_xrVoidFunction>(DestroySession);
  return r;
}
XrResult XRAPI_CALL CreateInstance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layer, XrInstance* instance) {
  if (!layer || !layer->nextInfo) return XR_ERROR_INITIALIZATION_FAILED;
  XrApiLayerCreateInfo next = *layer; next.nextInfo = layer->nextInfo->next;
  g_next = layer->nextInfo->nextGetInstanceProcAddr;
  const XrResult r = layer->nextInfo->nextCreateApiLayerInstance(info, &next, instance);
  if (XR_FAILED(r)) return r;
  g_instance = *instance;
  g_end = Proc<PFN_xrEndFrame>("xrEndFrame");
  g_createSession = Proc<PFN_xrCreateSession>("xrCreateSession");
  g_destroySession = Proc<PFN_xrDestroySession>("xrDestroySession");
  Log("TEST-ONLY panel layer loaded");
  return r;
}
}  // namespace
extern "C" __declspec(dllexport) XrResult XRAPI_CALL xrNegotiateLoaderApiLayerInterface(const XrNegotiateLoaderInfo* loader, const char*, XrNegotiateApiLayerRequest* request) {
  if (!loader || !request) return XR_ERROR_INITIALIZATION_FAILED;
  request->layerInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION; request->layerApiVersion = XR_CURRENT_API_VERSION;
  request->getInstanceProcAddr = GetProc; request->createApiLayerInstance = CreateInstance;
  return XR_SUCCESS;
}
