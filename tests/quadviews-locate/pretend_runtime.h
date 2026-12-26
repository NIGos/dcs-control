// The pretend runtime under the built Quad Views DLL (no loader, no headset): what the layer needs to begin a quad views
// session and locate its views, and the start of the layer itself. Used by qv_locate_test, qv_frame_test and
// qv_turbo_test.
#pragma once
#include "view_layouts.h"

#define NOMINMAX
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
    // What the runtime gives: each eye's field of view, pose in the head's frame and recommended size, the head's pose in
    // the space DCS locates in, and with g_tracker an eye tracker (XR_FB_eye_tracking_social) that reports g_gaze while
    // g_gazeValid. A test changes them before (or, as a headset's moving lenses would, during) the session.
    struct Eyes {
        XrFovf fov[2];
        XrPosef inHead[2];
        XrExtent2Di size[2];
    };
    Eyes g_eyes = {{{-0.9f, 0.7f, 0.8f, -0.85f}, {-0.7f, 0.9f, 0.8f, -0.85f}},
                   {{{0.f, 0.f, 0.f, 1.f}, {-0.032f, 0.f, 0.f}}, {{0.f, 0.f, 0.f, 1.f}, {0.032f, 0.f, 0.f}}},
                   {{1000, 1000}, {1000, 1000}}};
    XrPosef g_head = {{0.f, 0.6f, 0.f, 0.8f}, {0.f, 1.2f, 0.1f}};
    bool g_tracker = false, g_gazeValid = false;
    XrPosef g_gaze = {{0.f, 0.f, 0.f, 1.f}, {}};
    const XrSpace BaseSpace = (XrSpace)3, HeadSpace = (XrSpace)4;
    // A display time's views were asked for in both spaces. A layer below Quad Views that keeps the views of each display
    // time (Cheeky's) would take the ones in the head's frame for DCS's.
    bool g_bothSpaces = false;
    // One more extension the runtime offers, and functions a test answers itself, asked before the ones here (qv_edge_test).
    const char* g_moreExtension = nullptr;
    PFN_xrVoidFunction (*g_moreFunctions)(const char* name) = nullptr;

    XrVector3f Turn(const XrQuaternionf& q, const XrVector3f& v) {
        const XrVector3f t{2 * (q.y * v.z - q.z * v.y), 2 * (q.z * v.x - q.x * v.z), 2 * (q.x * v.y - q.y * v.x)};
        return {v.x + q.w * t.x + q.y * t.z - q.z * t.y, v.y + q.w * t.y + q.z * t.x - q.x * t.z, v.z + q.w * t.z + q.x * t.y - q.y * t.x};
    }
    XrQuaternionf Times(const XrQuaternionf& a, const XrQuaternionf& b) {
        return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    }
    // An eye's pose as the runtime answers it in the space DCS locates in.
    XrPosef EyePose(int eye) {
        const XrPosef& e = g_eyes.inHead[eye];
        const XrVector3f p = Turn(g_head.orientation, e.position);
        return {Times(g_head.orientation, e.orientation), {g_head.position.x + p.x, g_head.position.y + p.y, g_head.position.z + p.z}};
    }
    // The runtime with a layout's eyes, at this many pixels per unit of tangent.
    void SetEyes(const layouts::Layout& layout, double pixels) {
        for (int e = 0; e < 2; e++) {
            const layouts::Tangents& t = layout.eye[e];
            const double outward = e ? 1 : -1, half = outward * -layout.cant * 3.14159265358979 / 360;
            g_eyes.fov[e] = {float(std::atan(t.left)), float(std::atan(t.right)), float(std::atan(t.up)), float(std::atan(t.down))};
            g_eyes.inHead[e] = {{0.f, float(std::sin(half)), 0.f, float(std::cos(half))}, {float(outward * layout.ipd / 2000), 0.f, 0.f}};
            g_eyes.size[e] = {int32_t(std::lround((t.right - t.left) * pixels / 2)) * 2, int32_t(std::lround((t.up - t.down) * pixels / 2)) * 2};
        }
        g_head = {{0.f, 0.f, 0.f, 1.f}, {0.f, 1.2f, 0.1f}};
    }

    const char* g_runtime = "Test runtime";  // its name
    // The pretend runtime: only what the layer needs to begin a quad views session and locate its views.
    XrResult XRAPI_CALL GetInstanceProperties(XrInstance, XrInstanceProperties* p) {
        p->runtimeVersion = XR_MAKE_VERSION(1, 0, 0);
        strcpy_s(p->runtimeName, g_runtime);
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL EnumerateExtensions(const char*, uint32_t capacity, uint32_t* count, XrExtensionProperties* extensions) {
        *count = 0;
        for (const char* name : {g_tracker ? XR_FB_EYE_TRACKING_SOCIAL_EXTENSION_NAME : nullptr, g_moreExtension}) {
            if (!name) continue;
            if (*count < capacity) strcpy_s(extensions[*count].extensionName, name);
            ++*count;
        }
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL GetSystem(XrInstance, const XrSystemGetInfo*, XrSystemId* id) {
        *id = 1;
        return XR_SUCCESS;
    }
    int g_refuseProperties = 0;  // the next calls that fail
    XrResult XRAPI_CALL GetSystemProperties(XrInstance, XrSystemId, XrSystemProperties* p) {
        if (g_refuseProperties > 0) return g_refuseProperties--, XR_ERROR_RUNTIME_FAILURE;
        strcpy_s(p->systemName, "Test headset");
        for (auto* next = static_cast<XrBaseOutStructure*>(p->next); next; next = next->next)
            if (next->type == XR_TYPE_SYSTEM_EYE_TRACKING_PROPERTIES_FB)
                reinterpret_cast<XrSystemEyeTrackingPropertiesFB*>(next)->supportsEyeTracking = g_tracker;
            else if (next->type == XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT)
                reinterpret_cast<XrSystemEyeGazeInteractionPropertiesEXT*>(next)->supportsEyeGazeInteraction = XR_TRUE;
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL EnumerateViews(XrInstance, XrSystemId, XrViewConfigurationType, uint32_t capacity, uint32_t* count,
                                       XrViewConfigurationView* views) {
        *count = 2;
        for (uint32_t i = 0; i < 2 && i < capacity; i++) {
            views[i].recommendedImageRectWidth = g_eyes.size[i].width;
            views[i].recommendedImageRectHeight = g_eyes.size[i].height;
            views[i].maxImageRectWidth = views[i].maxImageRectHeight = 16384;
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
    int g_instances = 0;
    XrResult XRAPI_CALL DestroyInstance(XrInstance) { return g_instances--, XR_SUCCESS; }
    XrResult XRAPI_CALL CreateReferenceSpace(XrSession, const XrReferenceSpaceCreateInfo* info, XrSpace* space) {
        *space = info->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_VIEW ? HeadSpace : BaseSpace;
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
    XrResult XRAPI_CALL LocateViews(XrSession, const XrViewLocateInfo* info, XrViewState* state, uint32_t capacity, uint32_t* count,
                                    XrView* views) {
        static XrTime asked[2] = {-1, -1};
        const bool head = info->space == HeadSpace;
        asked[head] = info->displayTime;
        if (asked[!head] == info->displayTime) g_bothSpaces = true;
        state->viewStateFlags = g_viewState;
        *count = 2;
        for (uint32_t i = 0; i < 2 && i < capacity; i++) {
            views[i].pose = info->space == HeadSpace ? g_eyes.inHead[i] : EyePose(i);
            views[i].fov = g_eyes.fov[i];
        }
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL CreateEyeTracker(XrSession, const XrEyeTrackerCreateInfoFB*, XrEyeTrackerFB* tracker) {
        *tracker = (XrEyeTrackerFB)5;
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL DestroyEyeTracker(XrEyeTrackerFB) { return XR_SUCCESS; }
    XrResult XRAPI_CALL EyeGazes(XrEyeTrackerFB, const XrEyeGazesInfoFB*, XrEyeGazesFB* gazes) {
        for (auto& gaze : gazes->gaze) gaze = {g_gazeValid, g_gaze, 1.f};
        return XR_SUCCESS;
    }
    // Swapchains and submitted frames: a test that draws whole frames sets these (qv_frame_test), one that only ends its
    // frames the last (qv_locate_test); without them the calls fail.
    PFN_xrCreateSwapchain g_createSwapchain = nullptr;
    PFN_xrDestroySwapchain g_destroySwapchain = nullptr;
    PFN_xrEnumerateSwapchainImages g_swapchainImages = nullptr;
    PFN_xrAcquireSwapchainImage g_acquireImage = nullptr;
    PFN_xrWaitSwapchainImage g_waitImage = nullptr;
    PFN_xrReleaseSwapchainImage g_releaseImage = nullptr;
    PFN_xrEndFrame g_endFrame = nullptr;
    // A runtime that keeps the frames' order and pace has its own (qv_turbo_test).
    PFN_xrBeginSession g_beginSession = BeginSession;
    PFN_xrEndSession g_endSession = nullptr;
    PFN_xrDestroySession g_destroySession = DestroySession;
    PFN_xrWaitFrame g_waitFrame = WaitFrame;
    PFN_xrBeginFrame g_beginFrame = BeginFrame;
    XrResult XRAPI_CALL Unused() { return XR_ERROR_RUNTIME_FAILURE; }

    XrResult XRAPI_CALL RuntimeProc(XrInstance, const char* name, PFN_xrVoidFunction* function) {
#define FN(n, f) \
    if (!strcmp(name, n)) return *function = reinterpret_cast<PFN_xrVoidFunction>(f), XR_SUCCESS;
        if (g_moreFunctions) {
            if (const PFN_xrVoidFunction more = g_moreFunctions(name)) return *function = more, XR_SUCCESS;
        }
        FN("xrGetInstanceProperties", GetInstanceProperties)
        FN("xrEnumerateInstanceExtensionProperties", EnumerateExtensions)
        FN("xrGetSystem", GetSystem)
        FN("xrGetSystemProperties", GetSystemProperties)
        FN("xrEnumerateViewConfigurationViews", EnumerateViews)
        FN("xrCreateSession", CreateSession)
        FN("xrBeginSession", g_beginSession)
        FN("xrDestroySession", g_destroySession)
        FN("xrDestroyInstance", DestroyInstance)
        FN("xrCreateReferenceSpace", CreateReferenceSpace)
        FN("xrDestroySpace", DestroySpace)
        FN("xrWaitFrame", g_waitFrame)
        FN("xrBeginFrame", g_beginFrame)
        FN("xrLocateViews", LocateViews)
        if (g_tracker) {
            FN("xrCreateEyeTrackerFB", CreateEyeTracker)
            FN("xrDestroyEyeTrackerFB", DestroyEyeTracker)
            FN("xrGetEyeGazesFB", EyeGazes)
        }
        if (g_endFrame) FN("xrEndFrame", g_endFrame)
        if (g_endSession) FN("xrEndSession", g_endSession)
        if (g_createSwapchain) {
            FN("xrCreateSwapchain", g_createSwapchain)
            FN("xrDestroySwapchain", g_destroySwapchain)
            FN("xrEnumerateSwapchainImages", g_swapchainImages)
            FN("xrAcquireSwapchainImage", g_acquireImage)
            FN("xrWaitSwapchainImage", g_waitImage)
            FN("xrReleaseSwapchainImage", g_releaseImage)
        }
#undef FN
        *function = reinterpret_cast<PFN_xrVoidFunction>(Unused);
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL RuntimeCreate(const XrInstanceCreateInfo*, const XrApiLayerCreateInfo*, XrInstance* instance) {
        *instance = (XrInstance)1;
        g_instances++;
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
    const char* g_application = "DCS";  // DCS's own name for itself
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
        strcpy_s(create.applicationInfo.applicationName, g_application);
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
