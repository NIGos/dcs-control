#pragma once
// A runtime for the tests of "Fast head-turn compensation" (docs/EDGE_LEAD.md), the built layer loaded over it, and the readers of what the
// layer tells: the block for the other layers and the flight log.
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/openxr_platform.h>

#include "xrfg/dcsvr_edge_lead.h"
#include "xrfg/edge_lead.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using namespace xrfg::edge_lead;

void require(bool pass, const std::string& message) {
    if (!pass) {
        std::cout << "FAIL  " << message << std::endl; // before the layer is unloaded with its session open
        throw std::runtime_error(message);
    }
}
template <class Handle>
Handle handle(std::uintptr_t value) {
    return reinterpret_cast<Handle>(value);
}
// Poses in the test's own precision.
struct Pose {
    Quat q{};
    Vec p{};
};
Pose operator*(const Pose& a, const Pose& b) { return {multiply(a.q, b.q), a.p + rotate(a.q, b.p)}; }
Pose inverse(const Pose& a) { return {conjugate(a.q), rotate(conjugate(a.q), a.p) * -1.0}; }
Pose pose_of(const XrPosef& x) {
    return {{x.orientation.x, x.orientation.y, x.orientation.z, x.orientation.w}, {x.position.x, x.position.y, x.position.z}};
}
XrPosef pose_of(const Pose& x) {
    const auto f = [](double v) { return static_cast<float>(v); };
    return {{f(x.q.x), f(x.q.y), f(x.q.z), f(x.q.w)}, {f(x.p.x), f(x.p.y), f(x.p.z)}};
}
Quat degrees_about(double x, double y, double z) { return to_quat(Vec{x, y, z} * (1.0 / kDegreesPerRadian)); }
double degrees_between(Quat a, Quat b) { return length(to_vector(multiply(conjugate(a), b))) * kDegreesPerRadian; }
bool bytes_equal(const XrPosef& a, const XrPosef& b) { return std::memcmp(&a, &b, sizeof(XrPosef)) == 0; }
bool bytes_equal(const std::array<XrView, 2>& a, const std::array<XrView, 2>& b) { // XrView itself ends with padding
    return bytes_equal(a[0].pose, b[0].pose) && bytes_equal(a[1].pose, b[1].pose) && std::memcmp(&a[0].fov, &b[0].fov, sizeof(XrFovf)) == 0 &&
        std::memcmp(&a[1].fov, &b[1].fov, sizeof(XrFovf)) == 0;
}

constexpr XrDuration kMs = 1'000'000;
enum class Kind { local, stage, view, gaze };
struct Space {
    Kind kind{};
    Pose offset{};
};
const XrSpace kGaze = handle<XrSpace>(0x13); // an eye tracker's, made through a call this layer does not know

// The runtime: its clock, a head that looks around, and what reaches it on which thread. It answers for any later time with the
// head of now, as the Pimax does.
struct Runtime {
    int waits{}, begins{}, ends{}, views{}, spaces{};
    DWORD thread{};
    bool other_thread{};
    XrTime clock{1'000'000'000};    // moved by the test alone
    bool real_time{};               // or the PC's
    XrTime time{1'000'000'000};     // the last display time told
    double still_from{1e30};        // seconds: the head stands still from here on
    XrTime world_moved_at{};        // a recentre
    std::vector<XrCompositionLayerProjectionView> submitted;
    std::vector<const XrCompositionLayerBaseHeader*> layers;
    XrTime submitted_time{};
    std::map<XrSpace, Space> made{{kGaze, {Kind::gaze, {degrees_about(-4.0, 9.0, 0.0), {0.0, 0.0, -0.05}}}}};
    std::uintptr_t next_space{0x100};
    std::map<XrSpace, std::array<XrView, 2>> answered; // the last views it gave in a space
    bool has_clock{true};                // it tells its time to an instance that asks for the extension
    std::vector<std::string> extensions; // the instance's
    void called() { other_thread |= GetCurrentThreadId() != thread; }
    [[nodiscard]] XrTime now() const {
        return real_time ? std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() + 5'000'000'000
                         : clock;
    }
} g_runtime;
constexpr XrDuration kPeriod = 11'111'111;
constexpr const char* kClock = "XR_KHR_win32_convert_performance_counter_time";
// The displays of a headset that is not flat: each eye looks 5 degrees outward.
const std::array<Pose, 2> kEyes{{{degrees_about(0.0, 5.0, 0.0), {-0.0325, 0.0, 0.0}}, {degrees_about(0.0, -5.0, 0.0), {0.0325, 0.0, 0.0}}}};

// Up to 100 deg/s to the side.
Pose head_at(XrTime time) {
    const double s = std::min(static_cast<double>(time) * 1e-9, g_runtime.still_from), turn = 6.283185307179586;
    const Quat yaw = degrees_about(0.0, 35.0 * std::sin(turn * 0.45 * s), 0.0), pitch = degrees_about(8.0 * std::sin(turn * 0.3 * s), 0.0, 0.0);
    return {multiply(yaw, pitch), {0.1 + (g_runtime.real_time ? 0.0 : 0.02 * std::sin(s)), 1.2, -0.3}};
}
Pose place_of(const Space& space, XrTime time) {
    const XrTime known = std::min(time, g_runtime.now());
    switch (space.kind) {
    case Kind::local:
        return (g_runtime.world_moved_at != 0 && time >= g_runtime.world_moved_at ? Pose{degrees_about(0.0, 5.0, 0.0), {}} : Pose{}) * space.offset;
    case Kind::stage:
        return Pose{degrees_about(0.0, 30.0, 0.0), {1.0, -1.0, 2.0}} * space.offset;
    default:
        return head_at(known) * space.offset;
    }
}
Pose located(XrSpace space, XrSpace base, XrTime time) {
    return inverse(place_of(g_runtime.made.at(base), time)) * place_of(g_runtime.made.at(space), time);
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_ok_instance(XrInstance) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_ok_session(XrSession) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_destroy_space(XrSpace space) {
    return g_runtime.made.erase(space) == 1 ? XR_SUCCESS : XR_ERROR_HANDLE_INVALID;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_to_time(XrInstance, const LARGE_INTEGER*, XrTime* out) {
    *out = g_runtime.now();
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_ok_swapchain(XrSwapchain) { return XR_SUCCESS; }
bool g_recentre_event = false;
XRAPI_ATTR XrResult XRAPI_CALL runtime_poll(XrInstance, XrEventDataBuffer* out) {
    if (!g_recentre_event) {
        return XR_EVENT_UNAVAILABLE;
    }
    g_recentre_event = false;
    XrEventDataReferenceSpaceChangePending changed{XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING};
    changed.session = handle<XrSession>(0x21);
    changed.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    changed.changeTime = g_runtime.world_moved_at;
    std::memcpy(out, &changed, sizeof(changed));
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_properties(XrInstance, XrInstanceProperties* out) {
    out->runtimeVersion = XR_MAKE_VERSION(1, 0, 0);
    strcpy_s(out->runtimeName, "edge lead test runtime");
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_extensions(const char*, std::uint32_t capacity, std::uint32_t* count, XrExtensionProperties* out) {
    constexpr std::array<const char*, 3> kNames{"XR_KHR_D3D11_enable", "XR_KHR_D3D12_enable", kClock};
    *count = g_runtime.has_clock ? 3 : 2;
    for (std::uint32_t i = 0; i < *count && i < capacity; ++i) {
        strcpy_s(out[i].extensionName, kNames[i]);
        out[i].extensionVersion = 1;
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
    g_runtime.time = std::max(g_runtime.time + kPeriod, g_runtime.clock + 3 * kPeriod);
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
    const Pose head = inverse(place_of(g_runtime.made.at(info->space), info->displayTime)) * place_of({Kind::view, {}}, info->displayTime);
    for (std::uint32_t eye = 0; eye < 2; ++eye) {
        views[eye].pose = pose_of(head * kEyes[eye]);
        views[eye].fov = {-0.99F, 0.80F, 0.90F, -0.90F};
        g_runtime.answered[info->space][eye] = views[eye];
    }
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_create_space(XrSession, const XrReferenceSpaceCreateInfo* info, XrSpace* out) {
    *out = handle<XrSpace>(g_runtime.next_space++);
    const auto kind = info->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_VIEW ? Kind::view
        : info->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_STAGE ? Kind::stage : Kind::local;
    g_runtime.made[*out] = {kind, pose_of(info->poseInReferenceSpace)};
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_locate_space(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation* out) {
    g_runtime.called();
    ++g_runtime.spaces;
    out->locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    out->pose = pose_of(located(space, base, time));
    if (auto* const velocity = static_cast<XrSpaceVelocity*>(out->next)) {
        velocity->velocityFlags = XR_SPACE_VELOCITY_LINEAR_VALID_BIT | XR_SPACE_VELOCITY_ANGULAR_VALID_BIT;
        velocity->linearVelocity = {1.0F, 2.0F, 3.0F};
        velocity->angularVelocity = {0.0F, 0.0F, -1.0F};
    }
    return XR_SUCCESS;
}
// Not reached here, but the layer refuses a runtime without them.
XRAPI_ATTR XrResult XRAPI_CALL runtime_no_swapchain(XrSession, const XrSwapchainCreateInfo*, XrSwapchain*) { return XR_ERROR_RUNTIME_FAILURE; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_no_images(XrSwapchain, std::uint32_t, std::uint32_t*, XrSwapchainImageBaseHeader*) { return XR_ERROR_RUNTIME_FAILURE; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_no_acquire(XrSwapchain, const XrSwapchainImageAcquireInfo*, std::uint32_t*) { return XR_ERROR_RUNTIME_FAILURE; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_no_image_wait(XrSwapchain, const XrSwapchainImageWaitInfo*) { return XR_ERROR_RUNTIME_FAILURE; }
XRAPI_ATTR XrResult XRAPI_CALL runtime_no_release(XrSwapchain, const XrSwapchainImageReleaseInfo*) { return XR_ERROR_RUNTIME_FAILURE; }

template <class Function>
PFN_xrVoidFunction entry(Function function) { return reinterpret_cast<PFN_xrVoidFunction>(function); }
// What the runtime has; a test may put functions of its own in.
std::map<std::string, PFN_xrVoidFunction, std::less<>> g_functions{
    {"xrDestroyInstance", entry(runtime_ok_instance)},
    {"xrGetInstanceProperties", entry(runtime_properties)},
    {"xrEnumerateInstanceExtensionProperties", entry(runtime_extensions)},
    {"xrCreateSession", entry(runtime_create_session)},
    {"xrDestroySession", entry(runtime_ok_session)},
    {"xrBeginSession", entry(runtime_begin_session)},
    {"xrEndSession", entry(runtime_ok_session)},
    {"xrWaitFrame", entry(runtime_wait)},
    {"xrBeginFrame", entry(runtime_begin)},
    {"xrEndFrame", entry(runtime_end)},
    {"xrLocateViews", entry(runtime_locate_views)},
    {"xrLocateSpace", entry(runtime_locate_space)},
    {"xrCreateReferenceSpace", entry(runtime_create_space)},
    {"xrDestroySpace", entry(runtime_destroy_space)},
    {"xrConvertWin32PerformanceCounterToTimeKHR", entry(runtime_to_time)},
    {"xrPollEvent", entry(runtime_poll)},
    {"xrCreateSwapchain", entry(runtime_no_swapchain)},
    {"xrDestroySwapchain", entry(runtime_ok_swapchain)},
    {"xrEnumerateSwapchainImages", entry(runtime_no_images)},
    {"xrAcquireSwapchainImage", entry(runtime_no_acquire)},
    {"xrWaitSwapchainImage", entry(runtime_no_image_wait)},
    {"xrReleaseSwapchainImage", entry(runtime_no_release)},
};
XRAPI_ATTR XrResult XRAPI_CALL runtime_get(XrInstance, const char* name, PFN_xrVoidFunction* out) {
    const auto known = std::string_view(name) == "xrConvertWin32PerformanceCounterToTimeKHR" && std::ranges::count(g_runtime.extensions, kClock) != 1
        ? g_functions.end() : g_functions.find(std::string_view(name));
    *out = known != g_functions.end() ? known->second : nullptr;
    return *out != nullptr ? XR_SUCCESS : XR_ERROR_FUNCTION_UNSUPPORTED;
}
XRAPI_ATTR XrResult XRAPI_CALL runtime_create_instance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo*, XrInstance* out) {
    g_runtime.extensions.assign(info->enabledExtensionNames, info->enabledExtensionNames + info->enabledExtensionCount);
    *out = handle<XrInstance>(0x31);
    return XR_SUCCESS;
}

// The layer's DLL in a folder of its own, with an ini beside it.
struct Layer {
    std::filesystem::path root{std::filesystem::temp_directory_path() / (L"ofxr-edge-lead-" + std::to_wstring(GetCurrentProcessId()))};
    HMODULE module{};
    XrInstance instance{XR_NULL_HANDLE};
    PFN_xrGetInstanceProcAddr get{};

    const char* extension{"XR_KHR_D3D11_enable"};
    std::string keys{"enabled=0\r\nd3d11_bridge=0\r\nvisibility_mask=0\r\nbackend=nvidia\r\n"}; // as DCS Control writes them without frame generation
    bool logging{};
    void write_ini(const std::string& more) const { // whole at once: the layer may read it at any time
        std::ofstream(root / L"new.ini", std::ios::binary | std::ios::trunc)
            << "[ofxr]\r\n" << keys << more
            << "[diagnostics]\r\nlogging_enabled=" << logging << "\r\nflush_each_event=" << logging << "\r\n[overlay]\r\nposition=off\r\n";
        for (int i = 0; !MoveFileExW((root / L"new.ini").c_str(), (root / L"ofxr_bridge.ini").c_str(), MOVEFILE_REPLACE_EXISTING); ++i) {
            require(i < 200, "write the ini");
            Sleep(5); // it is being read
        }
    }
    // The flight log's lines of one operation, once the layer has written them.
    [[nodiscard]] std::vector<std::string> log(const std::string& operation) const {
        std::vector<std::string> found;
        for (const auto& file : std::filesystem::directory_iterator(root)) {
            if (file.path().extension() == L".log") {
                std::ifstream in(file.path());
                for (std::string line; std::getline(in, line);) {
                    if (line.find(" op=" + operation + " ") != std::string::npos) {
                        found.push_back(line);
                    }
                }
            }
        }
        return found;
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

// The other layers' side of the block; the option on.
struct Reader {
    HANDLE mapping{};
    const dcsvr_edge_lead::Block* block{};
    explicit Reader(const std::wstring& suffix) : mapping(OpenFileMappingW(FILE_MAP_READ, FALSE, (dcsvr_edge_lead::block_name + suffix).c_str())) {
        block = mapping != nullptr ? static_cast<const dcsvr_edge_lead::Block*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(dcsvr_edge_lead::Block))) : nullptr;
    }
    ~Reader() {
        if (block != nullptr) {
            UnmapViewOfFile(block);
        }
        if (mapping != nullptr) {
            CloseHandle(mapping);
        }
    }
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
};

// a=, b= or c= of a log line, one half of it.
std::uint32_t half(const std::string& line, const char* column, int which) {
    const auto at = line.find(std::string(" ") + column + "=");
    require(at != std::string::npos, "a column of the log: " + line);
    return static_cast<std::uint32_t>(std::strtoull(line.c_str() + at + 3, nullptr, 0) >> (which == 0 ? 0 : 32));
}
} // namespace
