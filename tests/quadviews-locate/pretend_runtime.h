// The pretend runtime under the built Quad Views DLL (no loader, no headset): what the layer needs to begin a quad views
// session and locate its views, and the start of the layer itself. Used by qv_locate_test and qv_frame_test.
#pragma once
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
    // Swapchains and submitted frames: a test that draws whole frames sets these (qv_frame_test); without them the calls fail.
    PFN_xrCreateSwapchain g_createSwapchain = nullptr;
    PFN_xrDestroySwapchain g_destroySwapchain = nullptr;
    PFN_xrEnumerateSwapchainImages g_swapchainImages = nullptr;
    PFN_xrAcquireSwapchainImage g_acquireImage = nullptr;
    PFN_xrWaitSwapchainImage g_waitImage = nullptr;
    PFN_xrReleaseSwapchainImage g_releaseImage = nullptr;
    PFN_xrEndFrame g_endFrame = nullptr;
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
        if (g_endFrame) {
            FN("xrCreateSwapchain", g_createSwapchain)
            FN("xrDestroySwapchain", g_destroySwapchain)
            FN("xrEnumerateSwapchainImages", g_swapchainImages)
            FN("xrAcquireSwapchainImage", g_acquireImage)
            FN("xrWaitSwapchainImage", g_waitImage)
            FN("xrReleaseSwapchainImage", g_releaseImage)
            FN("xrEndFrame", g_endFrame)
        }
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

    struct Layer {
        XrNegotiateApiLayerRequest request{
            XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST, XR_API_LAYER_INFO_STRUCT_VERSION, sizeof(XrNegotiateApiLayerRequest)};
        XrInstance instance = XR_NULL_HANDLE;
    };
    // The DLL loaded and its instance made, as the loader does it for DCS.
    Layer StartLayer(const wchar_t* dll) {
        Layer result;
        XrNegotiateApiLayerRequest& request = result.request;
        XrInstance& instance = result.instance;
        const HMODULE layer = LoadLibraryW(dll);
        Need(layer, "the layer's DLL loads");

        const auto negotiate =
            reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(GetProcAddress(layer, "xrNegotiateLoaderApiLayerInterface"));
        Need(negotiate, "the layer's entry point");
        XrNegotiateLoaderInfo loader{XR_LOADER_INTERFACE_STRUCT_LOADER_INFO, XR_LOADER_INFO_STRUCT_VERSION, sizeof(XrNegotiateLoaderInfo)};
        loader.minInterfaceVersion = 1;
        loader.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
        loader.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
        loader.maxApiVersion = XR_MAKE_VERSION(1, 0x3ff, 0xfff);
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
        Need(request.createApiLayerInstance(&create, &layerInfo, &instance) == XR_SUCCESS, "the instance is created");
        return result;
    }
} // namespace

#define GET(name) \
    PFN_##name name = nullptr; \
    Need(layer.request.getInstanceProcAddr(layer.instance, #name, reinterpret_cast<PFN_xrVoidFunction*>(&name)) == XR_SUCCESS && name, #name)
