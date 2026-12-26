// OFXR loaded for "Clear edges" with frame generation off (docs/EDGE_LEAD.md): the built layer over a fake runtime of its own,
// a D3D11 session as DCS has it, and the ini DCS Control writes then (enabled=0, d3d11_bridge=0, visibility_mask=0).
//   layer_edge_lead_tests <layer dll> off    the option off: the layer's frame hooks run, on the caller's thread, and views, spaces
//                                            and submitted layers are the runtime's and the application's, byte for byte
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/openxr_platform.h>

#include "xrfg/dcsvr_edge_lead.h"

#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;

void require(bool pass, const std::string& message) {
    if (!pass) {
        throw std::runtime_error(message);
    }
}
template <class Handle>
Handle handle(std::uintptr_t value) {
    return reinterpret_cast<Handle>(value);
}
const XrSpace kLocal = handle<XrSpace>(0x11), kView = handle<XrSpace>(0x12), kGaze = handle<XrSpace>(0x13);

// The runtime: a head that turns 100 deg/s. It counts what reaches it and on which thread.
struct Runtime {
    int waits{}, begins{}, ends{}, views{}, spaces{};
    DWORD thread{};
    bool other_thread{};
    XrTime time{1'000'000'000};
    std::vector<XrCompositionLayerProjectionView> submitted;
    std::vector<const XrCompositionLayerBaseHeader*> layers;
    XrTime submitted_time{};
    void called() { other_thread |= GetCurrentThreadId() != thread; }
} g_runtime;
constexpr XrDuration kPeriod = 11'111'111;

XrPosef head_at(XrTime time) {
    const double half = 0.1 * static_cast<double>(time) * 1e-6 / 57.29577951308232 / 2.0;
    return {{0.0F, static_cast<float>(std::sin(half)), 0.0F, static_cast<float>(std::cos(half))}, {0.1F, 1.2F, -0.3F}};
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_ok_instance(XrInstance) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_ok_session(XrSession) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_ok_space(XrSpace) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_ok_swapchain(XrSwapchain) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_poll(XrInstance, XrEventDataBuffer*) { return XR_EVENT_UNAVAILABLE; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_properties(XrInstance, XrInstanceProperties* out) {
    out->runtimeVersion = XR_MAKE_VERSION(1, 0, 0);
    strcpy_s(out->runtimeName, "edge lead test runtime");
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_extensions(const char*, std::uint32_t capacity, std::uint32_t* count, XrExtensionProperties* out) {
    *count = 1;
    if (capacity > 0) {
        strcpy_s(out[0].extensionName, "XR_KHR_D3D11_enable");
        out[0].extensionVersion = 1;
    }
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_create_session(XrInstance, const XrSessionCreateInfo*, XrSession* out) {
    *out = handle<XrSession>(0x21);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_begin_session(XrSession, const XrSessionBeginInfo*) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_wait(XrSession, const XrFrameWaitInfo*, XrFrameState* out) {
    g_runtime.called();
    ++g_runtime.waits;
    g_runtime.time += kPeriod;
    out->predictedDisplayTime = g_runtime.time;
    out->predictedDisplayPeriod = kPeriod;
    out->shouldRender = XR_TRUE;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_begin(XrSession, const XrFrameBeginInfo*) {
    g_runtime.called();
    ++g_runtime.begins;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_end(XrSession, const XrFrameEndInfo* info) {
    g_runtime.called();
    ++g_runtime.ends;
    g_runtime.submitted_time = info->displayTime;
    g_runtime.layers.assign(info->layers, info->layers + info->layerCount);
    g_runtime.submitted.clear();
    for (const auto* layer : g_runtime.layers) {
        const auto* p = reinterpret_cast<const XrCompositionLayerProjection*>(layer);
        g_runtime.submitted.insert(g_runtime.submitted.end(), p->views, p->views + p->viewCount);
    }
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_locate_views(XrSession, const XrViewLocateInfo* info, XrViewState* state, std::uint32_t capacity,
                                                    std::uint32_t* count, XrView* views) {
    g_runtime.called();
    ++g_runtime.views;
    *count = 2;
    if (capacity == 0) {
        return XR_SUCCESS;
    }
    state->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
    for (std::uint32_t eye = 0; eye < 2; ++eye) {
        views[eye].pose = head_at(info->displayTime);
        views[eye].pose.position.x += eye == 0 ? -0.0325F : 0.0325F;
        views[eye].fov = {-0.99F, 0.80F, 0.90F, -0.90F};
    }
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_create_space(XrSession, const XrReferenceSpaceCreateInfo* info, XrSpace* out) {
    *out = info->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_VIEW ? kView : kLocal;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_locate_space(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation* out) {
    g_runtime.called();
    ++g_runtime.spaces;
    out->locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    out->pose = space == kView && base != kView ? head_at(time) : XrPosef{{0.1F, 0.2F, 0.0F, 0.97F}, {0.0F, 0.0F, -1.0F}};
    return XR_SUCCESS;
}
// Not reached here, but the layer refuses a runtime without them.
XRAPI_ATTR XrResult XRAPI_CALL runtime_no_swapchain(XrSession, const XrSwapchainCreateInfo*, XrSwapchain*) { return XR_ERROR_RUNTIME_FAILURE; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_no_images(XrSwapchain, std::uint32_t, std::uint32_t*, XrSwapchainImageBaseHeader*) { return XR_ERROR_RUNTIME_FAILURE; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_no_acquire(XrSwapchain, const XrSwapchainImageAcquireInfo*, std::uint32_t*) { return XR_ERROR_RUNTIME_FAILURE; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_no_image_wait(XrSwapchain, const XrSwapchainImageWaitInfo*) { return XR_ERROR_RUNTIME_FAILURE; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_no_release(XrSwapchain, const XrSwapchainImageReleaseInfo*) { return XR_ERROR_RUNTIME_FAILURE; }

XRAPI_ATTR XrResult XRAPI_CALL runtime_get(XrInstance, const char* name, PFN_xrVoidFunction* out) {
#define ENTRY(text, function) {text, reinterpret_cast<PFN_xrVoidFunction>(function)}
    static const std::pair<const char*, PFN_xrVoidFunction> kTable[] = {
        ENTRY("xrDestroyInstance", runtime_ok_instance), ENTRY("xrGetInstanceProperties", runtime_properties),
        ENTRY("xrEnumerateInstanceExtensionProperties", runtime_extensions), ENTRY("xrCreateSession", runtime_create_session),
        ENTRY("xrDestroySession", runtime_ok_session), ENTRY("xrBeginSession", runtime_begin_session), ENTRY("xrEndSession", runtime_ok_session),
        ENTRY("xrWaitFrame", runtime_wait), ENTRY("xrBeginFrame", runtime_begin), ENTRY("xrEndFrame", runtime_end),
        ENTRY("xrLocateViews", runtime_locate_views), ENTRY("xrLocateSpace", runtime_locate_space),
        ENTRY("xrCreateReferenceSpace", runtime_create_space), ENTRY("xrDestroySpace", runtime_ok_space), ENTRY("xrPollEvent", runtime_poll),
        ENTRY("xrCreateSwapchain", runtime_no_swapchain), ENTRY("xrDestroySwapchain", runtime_ok_swapchain),
        ENTRY("xrEnumerateSwapchainImages", runtime_no_images), ENTRY("xrAcquireSwapchainImage", runtime_no_acquire),
        ENTRY("xrWaitSwapchainImage", runtime_no_image_wait), ENTRY("xrReleaseSwapchainImage", runtime_no_release),
    };
#undef ENTRY
    *out = nullptr;
    for (const auto& [known, function] : kTable) {
        if (std::strcmp(known, name) == 0) {
            *out = function;
            return XR_SUCCESS;
        }
    }
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_create_instance(const XrInstanceCreateInfo*, const XrApiLayerCreateInfo*, XrInstance* out) {
    *out = handle<XrInstance>(0x31);
    return XR_SUCCESS;
}

// The layer's DLL in a folder of its own, with an ini beside it.
struct Layer {
    std::filesystem::path root{std::filesystem::temp_directory_path() / (L"ofxr-edge-lead-" + std::to_wstring(GetCurrentProcessId()))};
    HMODULE module{};
    XrInstance instance{XR_NULL_HANDLE};
    PFN_xrGetInstanceProcAddr get{};

    void write_ini(const std::string& more) const {
        std::ofstream(root / L"ofxr_bridge.ini", std::ios::binary | std::ios::trunc)
            << "[ofxr]\r\nenabled=0\r\nd3d11_bridge=0\r\nvisibility_mask=0\r\nbackend=nvidia\r\n" << more
            << "[diagnostics]\r\nlogging_enabled=0\r\n[overlay]\r\nposition=off\r\n";
    }
    void load(const char* dll, const std::string& more) {
        std::filesystem::create_directories(root);
        std::filesystem::copy_file(dll, root / L"OptiScaler.dll", std::filesystem::copy_options::overwrite_existing);
        write_ini(more);
        module = LoadLibraryW((root / L"OptiScaler.dll").c_str());
        require(module != nullptr, "load the layer");
        const auto negotiate = reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(GetProcAddress(module, "xrNegotiateLoaderApiLayerInterface"));
        require(negotiate != nullptr, "negotiation export");
        constexpr char kName[] = "XR_APILAYER_XRFrameBridge_diagnostic";
        XrNegotiateLoaderInfo loader{};
        loader.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
        loader.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
        loader.structSize = sizeof(loader);
        loader.minInterfaceVersion = 1;
        loader.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
        loader.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
        loader.maxApiVersion = XR_CURRENT_API_VERSION;
        XrNegotiateApiLayerRequest request{};
        request.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST;
        request.structVersion = XR_API_LAYER_INFO_STRUCT_VERSION;
        request.structSize = sizeof(request);
        require(XR_SUCCEEDED(negotiate(&loader, kName, &request)), "negotiate");
        XrApiLayerNextInfo next{};
        next.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO;
        next.structVersion = XR_API_LAYER_NEXT_INFO_STRUCT_VERSION;
        next.structSize = sizeof(next);
        strcpy_s(next.layerName, kName);
        next.nextGetInstanceProcAddr = runtime_get;
        next.nextCreateApiLayerInstance = runtime_create_instance;
        XrApiLayerCreateInfo create{};
        create.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO;
        create.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION;
        create.structSize = sizeof(create);
        create.nextInfo = &next;
        XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
        info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
        const char* extension = "XR_KHR_D3D11_enable";
        info.enabledExtensionCount = 1;
        info.enabledExtensionNames = &extension;
        require(XR_SUCCEEDED(request.createApiLayerInstance(&info, &create, &instance)), "create the instance");
        get = request.getInstanceProcAddr;
    }
    template <class Function>
    Function function(const char* name) const {
        PFN_xrVoidFunction out = nullptr;
        require(XR_SUCCEEDED(get(instance, name, &out)) && out != nullptr, name);
        return reinterpret_cast<Function>(out);
    }
    template <class Function>
    [[nodiscard]] bool own(Function f) const {
        HMODULE from{};
        return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                  reinterpret_cast<const wchar_t*>(f), &from) && from == module;
    }
    ~Layer() {
        std::error_code ignored;
        if (module != nullptr) {
            FreeLibrary(module);
        }
        std::filesystem::remove_all(root, ignored);
    }
};

void run_off(const char* dll) {
    ComPtr<ID3D11Device> device;
    require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr)),
            "a D3D11 device on WARP");
    g_runtime.thread = GetCurrentThreadId();
    const std::wstring suffix = L"_layer_edge_lead_" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", suffix.c_str());
    Layer layer;
    layer.load(dll, "");
    const auto create_session = layer.function<PFN_xrCreateSession>("xrCreateSession");
    const auto begin_session = layer.function<PFN_xrBeginSession>("xrBeginSession");
    const auto create_space = layer.function<PFN_xrCreateReferenceSpace>("xrCreateReferenceSpace");
    const auto locate_space = layer.function<PFN_xrLocateSpace>("xrLocateSpace");
    const auto locate_views = layer.function<PFN_xrLocateViews>("xrLocateViews");
    const auto wait = layer.function<PFN_xrWaitFrame>("xrWaitFrame");
    const auto begin = layer.function<PFN_xrBeginFrame>("xrBeginFrame");
    const auto end = layer.function<PFN_xrEndFrame>("xrEndFrame");
    require(layer.own(create_session) && layer.own(wait) && layer.own(begin) && layer.own(end), "enabled=0: the frame hooks are the layer's");

    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
    binding.device = device.Get();
    XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO};
    session_info.next = &binding;
    session_info.systemId = 1;
    XrSession session{};
    require(XR_SUCCEEDED(create_session(layer.instance, &session_info, &session)), "create the session");
    XrSessionBeginInfo begin_info{XR_TYPE_SESSION_BEGIN_INFO};
    begin_info.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    require(XR_SUCCEEDED(begin_session(session, &begin_info)), "begin the session");
    XrSpace local{}, view{};
    XrReferenceSpaceCreateInfo space_info{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    space_info.poseInReferenceSpace.orientation.w = 1.0F;
    space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    require(XR_SUCCEEDED(create_space(session, &space_info, &local)), "LOCAL");
    space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    require(XR_SUCCEEDED(create_space(session, &space_info, &view)), "VIEW");
    const Runtime before = g_runtime;

    constexpr int kFrames = 200;
    for (int frame = 0; frame < kFrames; ++frame) {
        XrFrameState state{XR_TYPE_FRAME_STATE};
        require(XR_SUCCEEDED(wait(session, nullptr, &state)) && state.predictedDisplayTime == g_runtime.time, "the runtime's display time");
        require(XR_SUCCEEDED(begin(session, nullptr)), "begin");
        XrViewLocateInfo where{XR_TYPE_VIEW_LOCATE_INFO};
        where.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        where.displayTime = state.predictedDisplayTime;
        where.space = local;
        std::array<XrView, 2> views{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}}, wanted = views;
        XrViewState view_state{XR_TYPE_VIEW_STATE};
        std::uint32_t count = 0;
        require(XR_SUCCEEDED(locate_views(session, &where, &view_state, 2, &count, views.data())) && count == 2, "locate the views");
        for (std::uint32_t eye = 0; eye < 2; ++eye) {
            wanted[eye].pose = head_at(where.displayTime);
            wanted[eye].pose.position.x += eye == 0 ? -0.0325F : 0.0325F;
            require(std::memcmp(&wanted[eye].pose, &views[eye].pose, sizeof(XrPosef)) == 0, "the views are the runtime's, byte for byte");
        }
        XrSpaceLocation head{XR_TYPE_SPACE_LOCATION}, gaze{XR_TYPE_SPACE_LOCATION};
        require(XR_SUCCEEDED(locate_space(view, local, where.displayTime, &head)) && XR_SUCCEEDED(locate_space(kGaze, view, where.displayTime, &gaze)),
                "locate the head and a gaze");
        const XrPosef wanted_head = head_at(where.displayTime), wanted_gaze{{0.1F, 0.2F, 0.0F, 0.97F}, {0.0F, 0.0F, -1.0F}};
        require(std::memcmp(&head.pose, &wanted_head, sizeof(XrPosef)) == 0 && std::memcmp(&gaze.pose, &wanted_gaze, sizeof(XrPosef)) == 0,
                "the head and the gaze are the runtime's, byte for byte");

        // Two layers, as Quad Views sends them.
        std::array<XrCompositionLayerProjectionView, 4> sent{};
        std::array<XrCompositionLayerProjection, 2> projections{};
        std::array<const XrCompositionLayerBaseHeader*, 2> layers{};
        for (std::uint32_t v = 0; v < 4; ++v) {
            sent[v].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
            sent[v].pose = views[v % 2].pose;
            sent[v].fov = views[v % 2].fov;
            sent[v].subImage.swapchain = handle<XrSwapchain>(0x41 + v);
            sent[v].subImage.imageRect.extent = {64, 64};
        }
        for (std::uint32_t l = 0; l < 2; ++l) {
            projections[l].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION;
            projections[l].space = local;
            projections[l].viewCount = 2;
            projections[l].views = &sent[l * 2];
            layers[l] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projections[l]);
        }
        XrFrameEndInfo submit{XR_TYPE_FRAME_END_INFO};
        submit.displayTime = where.displayTime;
        submit.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        submit.layerCount = 2;
        submit.layers = layers.data();
        require(XR_SUCCEEDED(end(session, &submit)), "end the frame");
        require(g_runtime.submitted_time == submit.displayTime && g_runtime.layers == std::vector(layers.begin(), layers.end()) &&
                    g_runtime.submitted.size() == sent.size() &&
                    std::memcmp(g_runtime.submitted.data(), sent.data(), sizeof(sent)) == 0,
                "the application's own layers reach the runtime, byte for byte");
    }
    const auto per_frame = [&](int now, int was) { return static_cast<double>(now - was) / kFrames; };
    std::cout << "calls to the runtime per frame: wait " << per_frame(g_runtime.waits, before.waits) << ", begin " << per_frame(g_runtime.begins, before.begins)
              << ", locate views " << per_frame(g_runtime.views, before.views) << ", locate space " << per_frame(g_runtime.spaces, before.spaces)
              << ", end " << per_frame(g_runtime.ends, before.ends) << "; locate hooks are the layer's: views " << layer.own(locate_views) << ", space "
              << layer.own(locate_space) << '\n';
    require(g_runtime.waits - before.waits == kFrames && g_runtime.begins - before.begins == kFrames && g_runtime.ends - before.ends == kFrames &&
                g_runtime.views - before.views == kFrames && g_runtime.spaces - before.spaces == 2 * kFrames,
            "the option off: no call to the runtime the application did not make");
    require(!g_runtime.other_thread, "every call on the application's thread");
    require(OpenFileMappingW(FILE_MAP_READ, FALSE, (dcsvr_edge_lead::block_name + suffix).c_str()) == nullptr, "the option off: no shared memory");
    require(XR_SUCCEEDED(layer.function<PFN_xrEndSession>("xrEndSession")(session)) &&
                XR_SUCCEEDED(layer.function<PFN_xrDestroySession>("xrDestroySession")(session)) &&
                XR_SUCCEEDED(layer.function<PFN_xrDestroyInstance>("xrDestroyInstance")(layer.instance)),
            "end");
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 3 || std::strcmp(argv[2], "off") != 0) {
        std::cerr << "layer_edge_lead_tests <layer dll> off\n";
        return 2;
    }
    try {
        run_off(argv[1]);
        std::cout << "passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cout << "FAIL  " << error.what() << '\n';
        return 1;
    }
}
