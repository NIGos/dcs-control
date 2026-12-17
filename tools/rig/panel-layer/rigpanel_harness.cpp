// Offline test of the rig panel layer: a fake runtime in this program, a D3D11 device on WARP (never the graphics card).
//   rigpanel_harness.exe <XR_APILAYER_RIG_panel.dll> <work folder>
#include <windows.h>
#include <d3d11.h>
#include <cstdio>
#include <cstring>
#include <string>
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>
namespace {
const XrInstance kInstance = reinterpret_cast<XrInstance>(1);
const XrSession kSession = reinterpret_cast<XrSession>(2);
const XrSwapchain kChain = reinterpret_cast<XrSwapchain>(3);
const XrSpace kSpace = reinterpret_cast<XrSpace>(4);
ID3D11Texture2D* g_images[3]{};
int g_acquired = 0, g_released = 0, g_created = 0, g_calls = 0, g_bad = 0;
uint32_t g_layers = 0; bool g_quads = false; const XrFrameEndInfo* g_last = nullptr; XrResult g_answer = XR_SUCCESS;

XrResult XRAPI_CALL CreateSession(XrInstance, const XrSessionCreateInfo*, XrSession* s) { *s = kSession; return XR_SUCCESS; }
XrResult XRAPI_CALL DestroySession(XrSession) { return XR_SUCCESS; }
XrResult XRAPI_CALL Formats(XrSession, uint32_t cap, uint32_t* n, int64_t* f) { *n = 2; if (cap) { f[0] = DXGI_FORMAT_R16G16B16A16_FLOAT; f[1] = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; } return XR_SUCCESS; }
XrResult XRAPI_CALL CreateChain(XrSession, const XrSwapchainCreateInfo* i, XrSwapchain* c) { ++g_created; if (i->format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || i->width != 512 || i->height != 256) ++g_bad; *c = kChain; return XR_SUCCESS; }
XrResult XRAPI_CALL Images(XrSwapchain, uint32_t cap, uint32_t* n, XrSwapchainImageBaseHeader* out) { *n = 3; if (cap) for (int i = 0; i < 3; ++i) reinterpret_cast<XrSwapchainImageD3D11KHR*>(out)[i].texture = g_images[i]; return XR_SUCCESS; }
XrResult XRAPI_CALL Acquire(XrSwapchain, const XrSwapchainImageAcquireInfo*, uint32_t* i) { *i = 1; ++g_acquired; return XR_SUCCESS; }
XrResult XRAPI_CALL Wait(XrSwapchain, const XrSwapchainImageWaitInfo*) { return XR_SUCCESS; }
XrResult XRAPI_CALL Release(XrSwapchain, const XrSwapchainImageReleaseInfo*) { ++g_released; return XR_SUCCESS; }
XrResult XRAPI_CALL Space(XrSession, const XrReferenceSpaceCreateInfo* i, XrSpace* s) { if (i->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_VIEW) ++g_bad; *s = kSpace; return XR_SUCCESS; }
XrResult XRAPI_CALL EndFrame(XrSession, const XrFrameEndInfo* i) {
  ++g_calls; g_last = i; g_layers = i->layerCount; g_quads = false;
  if (i->layerCount < 3) return XR_SUCCESS;
  g_quads = true;
  for (uint32_t k = i->layerCount - 2; k < i->layerCount; ++k) {
    auto* q = reinterpret_cast<const XrCompositionLayerQuad*>(i->layers[k]);
    g_quads = g_quads && q->type == XR_TYPE_COMPOSITION_LAYER_QUAD && q->layerFlags == XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT && q->space == kSpace &&
        q->subImage.swapchain == kChain && q->subImage.imageRect.extent.width == 256 && q->size.width > 0;
  }
  return g_answer;
}
XrResult XRAPI_CALL Gipa(XrInstance, const char* n, PFN_xrVoidFunction* f) {
  const struct { const char* name; void* f; } all[] = {{"xrCreateSession", CreateSession}, {"xrDestroySession", DestroySession}, {"xrEnumerateSwapchainFormats", Formats},
      {"xrCreateSwapchain", CreateChain}, {"xrEnumerateSwapchainImages", Images}, {"xrAcquireSwapchainImage", Acquire}, {"xrWaitSwapchainImage", Wait},
      {"xrReleaseSwapchainImage", Release}, {"xrCreateReferenceSpace", Space}, {"xrEndFrame", EndFrame}};
  for (auto& a : all) if (!strcmp(a.name, n)) { *f = reinterpret_cast<PFN_xrVoidFunction>(a.f); return XR_SUCCESS; }
  *f = nullptr; return XR_ERROR_FUNCTION_UNSUPPORTED;
}
XrResult XRAPI_CALL CreateInstance(const XrInstanceCreateInfo*, const XrApiLayerCreateInfo*, XrInstance* i) { *i = kInstance; return XR_SUCCESS; }
int g_failed = 0;
void Check(bool ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) ++g_failed; }
}  // namespace
int main(int argc, char** argv) {
  if (argc != 3) return 2;
  const std::string work = argv[2], ini = work + "\\panel.ini";
  SetEnvironmentVariableA("RIGTAP_DIR", work.c_str()); SetEnvironmentVariableA("RIGPANEL_INI", ini.c_str());
  auto set = [&](const char* v) { WritePrivateProfileStringA("rig", "panels", v, ini.c_str()); Sleep(300); };
  set("0");
  ID3D11Device* device = nullptr; ID3D11DeviceContext* context = nullptr;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) return 2;
  D3D11_TEXTURE2D_DESC d{}; d.Width = 512; d.Height = 256; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_TYPELESS; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  for (auto& i : g_images) if (FAILED(device->CreateTexture2D(&d, nullptr, &i))) return 2;
  HMODULE dll = LoadLibraryA(argv[1]);
  auto negotiate = dll ? reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(GetProcAddress(dll, "xrNegotiateLoaderApiLayerInterface")) : nullptr;
  if (!negotiate) return 2;
  XrNegotiateLoaderInfo loader{}; XrNegotiateApiLayerRequest request{};
  XrApiLayerNextInfo next{}; next.nextGetInstanceProcAddr = Gipa; next.nextCreateApiLayerInstance = CreateInstance;
  XrApiLayerCreateInfo create{}; create.nextInfo = &next; XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO}; XrInstance instance = XR_NULL_HANDLE;
  Check(negotiate(&loader, "XR_APILAYER_RIG_panel", &request) == XR_SUCCESS && request.createApiLayerInstance(&info, &create, &instance) == XR_SUCCESS && instance == kInstance, "negotiated and created");
  auto get = [&](const char* n) { PFN_xrVoidFunction f = nullptr; request.getInstanceProcAddr(kInstance, n, &f); return f; };
  XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR}; binding.device = device;
  XrSessionCreateInfo si{XR_TYPE_SESSION_CREATE_INFO}; si.next = &binding; XrSession session = XR_NULL_HANDLE;
  reinterpret_cast<PFN_xrCreateSession>(get("xrCreateSession"))(kInstance, &si, &session);
  auto end = reinterpret_cast<PFN_xrEndFrame>(get("xrEndFrame"));
  XrCompositionLayerProjection p{XR_TYPE_COMPOSITION_LAYER_PROJECTION}; const XrCompositionLayerBaseHeader* one = reinterpret_cast<XrCompositionLayerBaseHeader*>(&p);
  XrFrameEndInfo f{XR_TYPE_FRAME_END_INFO}; f.layerCount = 1; f.layers = &one;
  end(session, &f); Check(g_last == &f && !g_created, "off: the application's own frame goes on, nothing made");
  set("1");
  for (int i = 0; i < 3; ++i) end(session, &f);
  Check(g_layers == 3 && g_quads && f.layerCount == 1, "on: two quads behind the application's layer");
  Check(g_created == 1 && g_acquired == 1 && g_released == 1 && !g_bad, "one swapchain, one image shown");
  D3D11_TEXTURE2D_DESC s = d; s.Usage = D3D11_USAGE_STAGING; s.BindFlags = 0; s.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ID3D11Texture2D* copy = nullptr; D3D11_MAPPED_SUBRESOURCE m{};
  device->CreateTexture2D(&s, nullptr, &copy); context->CopyResource(copy, g_images[1]);
  Check(SUCCEEDED(context->Map(copy, 0, D3D11_MAP_READ, 0, &m)) && static_cast<uint8_t*>(m.pData)[3] >= 126 && static_cast<uint8_t*>(m.pData)[3] <= 129, "the image is half transparent");
  XrFrameEndInfo none{XR_TYPE_FRAME_END_INFO}; end(session, &none); Check(g_last == &none, "a frame without layers is left alone");
  set("0"); end(session, &f); Check(g_last == &f, "off again");
  set("1"); g_answer = XR_ERROR_LAYER_INVALID; g_calls = 0;
  Check(end(session, &f) == XR_SUCCESS && g_calls == 2 && g_last == &f, "refused by the runtime: the frame goes without them");
  end(session, &f); Check(g_last == &f, "and they stay off");
  reinterpret_cast<PFN_xrDestroySession>(get("xrDestroySession"))(session);
  printf("%s\n", g_failed ? "FAILED" : "panel layer harness passed");
  return g_failed ? 1 : 0;
}
