// The built Quad Views DLL between this program and a pretend runtime (no loader, no headset, a WARP device):
// xrLocateViews for four views, with a valid view pose and without one. The runtime may answer success with neither the
// position nor the orientation valid (tracking lost); the focus views must then still be filled (patch 0045).
// Usage: qv_locate_test <layer.dll> <empty folder for the layer's log>
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <loader_interfaces.h>

namespace {
    constexpr const char* LayerName = "XR_APILAYER_MBUCCHIA_quad_views_foveated";
    XrViewStateFlags g_viewState = XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT;
    const XrFovf RuntimeFov[2] = {{-0.9f, 0.7f, 0.8f, -0.85f}, {-0.7f, 0.9f, 0.8f, -0.85f}};
    const XrPosef RuntimePose[2] = {{{0.f, 0.6f, 0.f, 0.8f}, {-0.032f, 1.2f, 0.1f}}, {{0.f, 0.6f, 0.f, 0.8f}, {0.032f, 1.2f, 0.1f}}};

    // The pretend runtime: only what the layer needs to begin a quad views session and locate its views.
    XrResult XRAPI_CALL GetInstanceProperties(XrInstance, XrInstanceProperties* p) {
        p->runtimeVersion = XR_MAKE_VERSION(1, 0, 0);
        strcpy_s(p->runtimeName, "Test runtime");
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL EnumerateExtensions(const char*, uint32_t, uint32_t* count, XrExtensionProperties*) {
        *count = 0;
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL GetSystem(XrInstance, const XrSystemGetInfo*, XrSystemId* id) {
        *id = 1;
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL GetSystemProperties(XrInstance, XrSystemId, XrSystemProperties* p) {
        strcpy_s(p->systemName, "Test headset");
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL EnumerateViews(XrInstance, XrSystemId, XrViewConfigurationType, uint32_t capacity, uint32_t* count,
                                       XrViewConfigurationView* views) {
        *count = 2;
        for (uint32_t i = 0; i < 2 && i < capacity; i++) {
            views[i].recommendedImageRectWidth = views[i].recommendedImageRectHeight = 1000;
            views[i].maxImageRectWidth = views[i].maxImageRectHeight = 4000;
            views[i].recommendedSwapchainSampleCount = views[i].maxSwapchainSampleCount = 1;
        }
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL CreateSession(XrInstance, const XrSessionCreateInfo*, XrSession* session) {
        *session = (XrSession)2;
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL BeginSession(XrSession, const XrSessionBeginInfo*) { return XR_SUCCESS; }
    XrResult XRAPI_CALL DestroySession(XrSession) { return XR_SUCCESS; }
    XrResult XRAPI_CALL DestroyInstance(XrInstance) { return XR_SUCCESS; }
    XrResult XRAPI_CALL CreateReferenceSpace(XrSession, const XrReferenceSpaceCreateInfo*, XrSpace* space) {
        *space = (XrSpace)3;
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL DestroySpace(XrSpace) { return XR_SUCCESS; }
    XrResult XRAPI_CALL WaitFrame(XrSession, const XrFrameWaitInfo*, XrFrameState* state) {
        state->predictedDisplayTime = 1000;
        state->predictedDisplayPeriod = 11'000'000;
        state->shouldRender = XR_TRUE;
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL BeginFrame(XrSession, const XrFrameBeginInfo*) { return XR_SUCCESS; }
    XrResult XRAPI_CALL LocateViews(XrSession, const XrViewLocateInfo*, XrViewState* state, uint32_t capacity, uint32_t* count,
                                    XrView* views) {
        state->viewStateFlags = g_viewState;
        *count = 2;
        for (uint32_t i = 0; i < 2 && i < capacity; i++) {
            views[i].pose = RuntimePose[i];
            views[i].fov = RuntimeFov[i];
        }
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL Unused() { return XR_ERROR_RUNTIME_FAILURE; }

    XrResult XRAPI_CALL RuntimeProc(XrInstance, const char* name, PFN_xrVoidFunction* function) {
#define FN(n, f) \
    if (!strcmp(name, n)) return *function = reinterpret_cast<PFN_xrVoidFunction>(f), XR_SUCCESS;
        FN("xrGetInstanceProperties", GetInstanceProperties)
        FN("xrEnumerateInstanceExtensionProperties", EnumerateExtensions)
        FN("xrGetSystem", GetSystem)
        FN("xrGetSystemProperties", GetSystemProperties)
        FN("xrEnumerateViewConfigurationViews", EnumerateViews)
        FN("xrCreateSession", CreateSession)
        FN("xrBeginSession", BeginSession)
        FN("xrDestroySession", DestroySession)
        FN("xrDestroyInstance", DestroyInstance)
        FN("xrCreateReferenceSpace", CreateReferenceSpace)
        FN("xrDestroySpace", DestroySpace)
        FN("xrWaitFrame", WaitFrame)
        FN("xrBeginFrame", BeginFrame)
        FN("xrLocateViews", LocateViews)
#undef FN
        *function = reinterpret_cast<PFN_xrVoidFunction>(Unused);
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL RuntimeCreate(const XrInstanceCreateInfo*, const XrApiLayerCreateInfo*, XrInstance* instance) {
        *instance = (XrInstance)1;
        return XR_SUCCESS;
    }

    int g_failed = 0;
    void Check(bool ok, const std::string& what) {
        if (!ok) g_failed++;
        printf("%s: %s\n", ok ? "ok" : "FAILED", what.c_str());
    }
    void Need(bool ok, const char* what) {
        if (ok) return;
        printf("FAILED: %s\n", what);
        exit(1);
    }
    bool FovInside(const XrFovf& f, const XrFovf& eye) {
        return std::isfinite(f.angleLeft) && std::isfinite(f.angleRight) && std::isfinite(f.angleUp) && std::isfinite(f.angleDown) &&
               f.angleLeft < f.angleRight && f.angleDown < f.angleUp && f.angleLeft >= eye.angleLeft - 1e-4f &&
               f.angleRight <= eye.angleRight + 1e-4f && f.angleUp <= eye.angleUp + 1e-4f && f.angleDown >= eye.angleDown - 1e-4f;
    }
} // namespace

int wmain(int argc, wchar_t** argv) {
    Need(argc == 3, "usage: qv_locate_test <layer.dll> <folder>");
    // The layer's log and user settings: in the test's own folder, never the user's.
    CreateDirectoryW(argv[2], nullptr);
    SetEnvironmentVariableW(L"LOCALAPPDATA", argv[2]);
    SetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", nullptr);
    const HMODULE layer = LoadLibraryW(argv[1]);
    Need(layer, "the layer's DLL loads");

    const auto negotiate =
        reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(GetProcAddress(layer, "xrNegotiateLoaderApiLayerInterface"));
    Need(negotiate, "the layer's entry point");
    XrNegotiateLoaderInfo loader{XR_LOADER_INTERFACE_STRUCT_LOADER_INFO, XR_LOADER_INFO_STRUCT_VERSION, sizeof(XrNegotiateLoaderInfo)};
    loader.minInterfaceVersion = 1;
    loader.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    loader.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
    loader.maxApiVersion = XR_MAKE_VERSION(1, 0x3ff, 0xfff);
    XrNegotiateApiLayerRequest request{
        XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST, XR_API_LAYER_INFO_STRUCT_VERSION, sizeof(XrNegotiateApiLayerRequest)};
    Need(negotiate(&loader, LayerName, &request) == XR_SUCCESS, "the layer negotiates");

    XrApiLayerNextInfo next{XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO, XR_API_LAYER_NEXT_INFO_STRUCT_VERSION, sizeof(XrApiLayerNextInfo)};
    strcpy_s(next.layerName, LayerName);
    next.nextGetInstanceProcAddr = RuntimeProc;
    next.nextCreateApiLayerInstance = RuntimeCreate;
    XrApiLayerCreateInfo layerInfo{
        XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO, XR_API_LAYER_CREATE_INFO_STRUCT_VERSION, sizeof(XrApiLayerCreateInfo)};
    layerInfo.nextInfo = &next;
    const char* extensions[] = {XR_VARJO_QUAD_VIEWS_EXTENSION_NAME, XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
    XrInstanceCreateInfo create{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(create.applicationInfo.applicationName, "DCS World");
    create.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    create.enabledExtensionCount = 2;
    create.enabledExtensionNames = extensions;
    XrInstance instance = XR_NULL_HANDLE;
    Need(request.createApiLayerInstance(&create, &layerInfo, &instance) == XR_SUCCESS, "the instance is created");

#define GET(name) \
    PFN_##name name = nullptr; \
    Need(request.getInstanceProcAddr(instance, #name, reinterpret_cast<PFN_xrVoidFunction*>(&name)) == XR_SUCCESS && name, #name)
    GET(xrGetSystem);
    GET(xrEnumerateViewConfigurationViews);
    GET(xrCreateSession);
    GET(xrBeginSession);
    GET(xrLocateViews);
    GET(xrDestroySession);
#undef GET
    XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO, nullptr, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
    XrSystemId system = 0;
    Need(xrGetSystem(instance, &systemInfo, &system) == XR_SUCCESS, "xrGetSystem succeeds");

    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Need(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     device.GetAddressOf(), nullptr, nullptr)), "a WARP device");
    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR, nullptr, device.Get()};
    XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO, &binding, 0, system};
    XrSession session = XR_NULL_HANDLE;
    Need(xrCreateSession(instance, &sessionInfo, &session) == XR_SUCCESS, "the session is created");
    XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO};
    Need(xrBeginSession(session, &begin) == XR_SUCCESS, "the quad views session begins");

    XrFovf validFov[2]{};
    for (const bool valid : {true, false}) {
        g_viewState = valid ? XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT : 0;
        const std::string when = valid ? "valid view pose: " : "no valid view pose: ";
        XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO,
                                valid ? 2000 : 3000, (XrSpace)3};
        XrViewState state{XR_TYPE_VIEW_STATE};
        const float nan = std::numeric_limits<float>::quiet_NaN();
        XrView views[4];
        for (XrView& view : views) view = {XR_TYPE_VIEW, nullptr, {{nan, nan, nan, nan}, {nan, nan, nan}}, {nan, nan, nan, nan}};
        uint32_t count = 0;
        Check(xrLocateViews(session, &locate, &state, 4, &count, views) == XR_SUCCESS && count == 4, when + "four views located");
        Check(state.viewStateFlags == g_viewState, when + "the runtime's state is passed on");
        for (uint32_t eye = 0; eye < 2; eye++) {
            const std::string which = when + (eye ? "right" : "left") + " focus view, ";
            const XrView& focus = views[2 + eye];
            Check(!memcmp(&focus.pose, &RuntimePose[eye], sizeof(XrPosef)), which + "its eye's pose");
            Check(FovInside(focus.fov, RuntimeFov[eye]), which + "a field of view inside its eye's");
            if (valid) validFov[eye] = focus.fov;
            else Check(!memcmp(&focus.fov, &validFov[eye], sizeof(XrFovf)), which + "the fixed focus area");
        }
    }
    xrDestroySession(session);
    printf(g_failed ? "qv_locate_test: %d check(s) failed\n" : "qv_locate_test: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
