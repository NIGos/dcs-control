// "Fast head-turn compensation" (docs/EDGE_LEAD.md) through the three built layers at once, as DCS loads them: pupil shift above Quad Views
// above OFXR, over a pretend runtime on a WARP device. The layers' own tests pretend their neighbours; here each one gets what
// the one below really gives, and OFXR makes the forecast itself. The same looks around (looks.h) are flown with the option off
// and on, with the keys DCS Control writes without frame generation, whole frames each time.
//
//   The eyes stand on the runtime's places bit for bit where OFXR gives them, and on the same places of the world for DCS.
//   The gaze Quad Views filters, every eye jump, the focus and the engine's gaze stay on the same point of the world.
//   Depth boost comes to the same eye distance; the engine is told how the line between the eyes stands in the turned view.
//   The headset gets the picture with the pose OFXR gave.
//   With the option off OFXR gives what the runtime gave, to the byte, nobody writes into the block of the turns, and with the
//   DLLs from before the option (the last three arguments) every pose, record and picture is the same to the byte.
//   All of it again with a left eye that sees wider and has the larger picture (GitHub #78).
//
// Usage: edge_chain_test <pupil shift dll> <Quad Views dll> <OFXR dll> <folder> [<old pupil shift dll> <old Quad Views dll> <old OFXR dll>]
//        edge_chain_test --run <folder> <off|on>[-uneven]    one flight, its frames to <folder>\frames.bin
// Exit code 2: Quad Views or OFXR is not built in this checkout, or from before the option (ctest: skipped).
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/openxr_platform.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "../../native/pupil_shift/perception_shm.h"
#include "looks.h"

namespace fs = std::filesystem;
namespace dp = dcsvr_perception;
using Microsoft::WRL::ComPtr;
using namespace edge_looks;

namespace {
int failed = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what.c_str());
    failed += !ok;
}
void need(bool ok, const char* what) {
    if (ok) return;
    std::printf("FAILED: %s\n", what);
    std::fflush(stdout);
    std::_Exit(1);  // the layers' threads still run
}
template <typename T> T handle(std::uintptr_t n) { return reinterpret_cast<T>(n); }

constexpr wchar_t PupilDll[] = L"XR_APILAYER_DCSVR_pupil_shift.dll", QuadDll[] = L"XR_APILAYER_MBUCCHIA_quad_views_foveated.dll",
                  OfxrDll[] = L"XR_APILAYER_XRFrameBridge_diagnostic.dll";
constexpr double EyeDistance = 0.0655, Cant = 3.0;
constexpr XrDuration Ahead = 33'333'333, HandOver = 21'000'000;  // a picture's display time, and when DCS hands it over
constexpr int Flown = LostFrom;

struct Placed {  // an XrView's own part: XrView has bytes between its members that no one writes
    XrPosef pose;
    XrFovf fov;
};
struct Frame {
    Placed runtime[2], ofxr[2], quad[4], dcs[4], shown[2];  // who gave them; shown: what the runtime got back
    std::uint32_t turned, filter_flags, gaze_flags, boost_flags;
    float eye_turn[2][4], filter[2][3], gaze[4][2], scale, rendered, line[3];
    std::uint64_t picture;  // now and then a sum of the picture's bytes
} now_flown;

// ---- The pretend runtime: its clock moves when the test moves it, and it answers any later time with the head of now ---
std::vector<Moment> looks;
XrTime clock_now = 0;
std::int64_t qpc_base = 0, qpc_frequency = 1;
enum class Kind { world, head, eyes };
std::map<XrSpace, Kind> spaces;
std::uintptr_t next_handle = 100;
bool uneven = false;  // the left eye wider than the right one, as a lens offset makes it
ComPtr<ID3D11Device> device;
ComPtr<ID3D11DeviceContext> context;
std::map<XrSwapchain, ComPtr<ID3D11Texture2D>> images;

struct Pose {
    Quat q{0, 0, 0, 1};
    Dir p{0, 0, 0};
};
Pose operator*(const Pose& a, const Pose& b) {
    const Dir r = Rotate(a.q, b.p);
    return {a.q * b.q, {a.p.x + r.x, a.p.y + r.y, a.p.z + r.z}};
}
Pose inverse(const Pose& a) { return {Inverse(a.q), Rotate(Inverse(a.q), {-a.p.x, -a.p.y, -a.p.z})}; }
void store(const Pose& a, XrPosef& out) {
    Store(a.q, &out.orientation.x);
    out.position = {float(a.p.x), float(a.p.y), float(a.p.z)};
}
const Moment& moment(XrTime told) { return looks[std::size_t(std::clamp<XrTime>((told - Ahead + Step / 2) / Step, 0, Frames - 1))]; }
Pose in_head(int eye) { return {Facing(eye ? -Cant : Cant, 0), {eye ? EyeDistance / 2 : -EyeDistance / 2, 0, 0}}; }
Pose pose_of(Kind kind, XrTime time) {
    if (kind == Kind::world) return {};
    const double t = double(std::min(time, clock_now)) * 1e-9;
    const Pose head{Facing(Yaw(t), Pitch(t)), {0.03 * std::sin(0.5 * t), 1.2, 0.02 * std::cos(0.3 * t)}};
    return kind == Kind::head ? head : head * Pose{FromFloats(moment(time).gaze), {0.003, -0.002, 0.001}};
}
Pose located(XrSpace space, XrSpace base, XrTime time) { return inverse(pose_of(spaces.at(base), time)) * pose_of(spaces.at(space), time); }

XrResult XRAPI_CALL locate_views(XrSession, const XrViewLocateInfo* info, XrViewState* state, uint32_t capacity, uint32_t* count, XrView* views) {
    *count = 2;
    if (!capacity) return XR_SUCCESS;
    state->viewStateFlags = XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT | XR_VIEW_STATE_ORIENTATION_TRACKED_BIT;
    const Kind base = spaces.at(info->space);
    const Pose head = inverse(pose_of(base, info->displayTime)) * pose_of(Kind::head, info->displayTime);
    for (int eye = 0; eye < 2; ++eye) {
        store(head * in_head(eye), views[eye].pose);
        views[eye].fov = eye ? XrFovf{-0.80f, 1.00f, 0.85f, -0.90f} : XrFovf{uneven ? -1.10f : -1.00f, 0.80f, 0.85f, -0.90f};
        if (base == Kind::world) now_flown.runtime[eye] = {views[eye].pose, views[eye].fov};
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL locate_space(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation* location) {
    const bool lost = (spaces.at(space) == Kind::eyes || spaces.at(base) == Kind::eyes) && !moment(time).gazeValid;
    location->locationFlags = lost ? 0 : XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    store(located(space, base, time), location->pose);
    return XR_SUCCESS;
}
bool sum_picture = false;
XrResult XRAPI_CALL end_frame(XrSession, const XrFrameEndInfo* info) {
    need(info->layerCount == 1 && info->layers[0]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION, "one picture is submitted");
    const auto& layer = *reinterpret_cast<const XrCompositionLayerProjection*>(info->layers[0]);
    need(layer.viewCount == 2, "of two views");
    now_flown.picture = sum_picture ? 14695981039346656037u : 0;
    for (int eye = 0; eye < 2; ++eye) {
        now_flown.shown[eye] = {layer.views[eye].pose, layer.views[eye].fov};
        if (!sum_picture) continue;
        ID3D11Texture2D* const image = images.at(layer.views[eye].subImage.swapchain).Get();
        D3D11_TEXTURE2D_DESC desc{};
        image->GetDesc(&desc);
        const UINT width = desc.Width, height = desc.Height;
        desc.Usage = D3D11_USAGE_STAGING, desc.BindFlags = 0, desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ, desc.MiscFlags = 0;
        ComPtr<ID3D11Texture2D> copy;
        D3D11_MAPPED_SUBRESOURCE map{};
        need(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &copy)), "a copy of the picture");
        context->CopyResource(copy.Get(), image);
        need(SUCCEEDED(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map)), "the picture is read");
        for (UINT y = 0; y < height; ++y)
            for (UINT x = 0; x < width; ++x)
                now_flown.picture = (now_flown.picture ^ reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(map.pData) + std::size_t(y) * map.RowPitch)[x]) * 1099511628211u;
        context->Unmap(copy.Get(), 0);
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL make_images(XrSession, const XrSwapchainCreateInfo* info, XrSwapchain* chain) {
    const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R8G8B8A8_TYPELESS, info->width, info->height, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
    *chain = handle<XrSwapchain>(++next_handle);
    return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &images[*chain])) ? XR_SUCCESS : XR_ERROR_RUNTIME_FAILURE;
}
XrResult XRAPI_CALL list_images(XrSwapchain chain, uint32_t capacity, uint32_t* count, XrSwapchainImageBaseHeader* out) {
    *count = 1;
    if (capacity) reinterpret_cast<XrSwapchainImageD3D11KHR*>(out)->texture = images.at(chain).Get();
    return XR_SUCCESS;
}
XrResult XRAPI_CALL extensions(const char* layer, uint32_t capacity, uint32_t* count, XrExtensionProperties* out) {
    if (layer) return XR_ERROR_API_LAYER_NOT_PRESENT;
    const char* const names[] = {XR_KHR_D3D11_ENABLE_EXTENSION_NAME, XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME, XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME,
                                 XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME};
    *count = uint32_t(std::size(names));
    if (!capacity) return XR_SUCCESS;
    if (capacity < *count) return XR_ERROR_SIZE_INSUFFICIENT;
    for (uint32_t i = 0; i < *count; ++i) strcpy_s(out[i].extensionName, names[i]), out[i].extensionVersion = 1;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL not_there() { return XR_ERROR_RUNTIME_FAILURE; }
XrResult XRAPI_CALL runtime_proc(XrInstance, const char* name, PFN_xrVoidFunction* function) {
#define FN(n, ...) if (!std::strcmp(name, n)) { *function = reinterpret_cast<PFN_xrVoidFunction>(__VA_ARGS__); return XR_SUCCESS; }
#define YES(n, ...) FN(n, +[](__VA_ARGS__) -> XrResult { return XR_SUCCESS; })
#define MAKES(n, type, ...) FN(n, +[](__VA_ARGS__, type* made) -> XrResult { *made = (type)(++next_handle); return XR_SUCCESS; })
    FN("xrLocateViews", locate_views)
    FN("xrLocateSpace", locate_space)
    FN("xrEndFrame", end_frame)
    FN("xrCreateSwapchain", make_images)
    FN("xrEnumerateSwapchainImages", list_images)
    FN("xrEnumerateInstanceExtensionProperties", extensions)
    FN("xrDestroySwapchain", +[](XrSwapchain chain) -> XrResult { return images.erase(chain) ? XR_SUCCESS : XR_ERROR_HANDLE_INVALID; })
    FN("xrAcquireSwapchainImage", +[](XrSwapchain, const XrSwapchainImageAcquireInfo*, uint32_t* index) -> XrResult { *index = 0; return XR_SUCCESS; })
    FN("xrWaitFrame", +[](XrSession, const XrFrameWaitInfo*, XrFrameState* state) -> XrResult {
        state->predictedDisplayTime = clock_now + Ahead;
        state->predictedDisplayPeriod = Step / 2;
        state->shouldRender = XR_TRUE;
        return XR_SUCCESS;
    })
    FN("xrCreateReferenceSpace", +[](XrSession, const XrReferenceSpaceCreateInfo* info, XrSpace* space) -> XrResult {
        *space = handle<XrSpace>(++next_handle);
        spaces[*space] = info->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_VIEW ? Kind::head : Kind::world;
        return XR_SUCCESS;
    })
    FN("xrCreateActionSpace", +[](XrSession, const XrActionSpaceCreateInfo*, XrSpace* space) -> XrResult {
        *space = handle<XrSpace>(++next_handle);
        spaces[*space] = Kind::eyes;
        return XR_SUCCESS;
    })
    FN("xrGetActionStatePose", +[](XrSession, const XrActionStateGetInfo*, XrActionStatePose* state) -> XrResult { state->isActive = XR_TRUE; return XR_SUCCESS; })
    FN("xrGetInstanceProperties", +[](XrInstance, XrInstanceProperties* p) -> XrResult {
        p->runtimeVersion = XR_MAKE_VERSION(1, 0, 0);
        strcpy_s(p->runtimeName, "Test runtime");
        return XR_SUCCESS;
    })
    FN("xrGetSystemProperties", +[](XrInstance, XrSystemId, XrSystemProperties* p) -> XrResult {
        strcpy_s(p->systemName, "Test headset");
        for (auto* more = static_cast<XrBaseOutStructure*>(p->next); more; more = more->next)
            if (more->type == XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT)
                reinterpret_cast<XrSystemEyeGazeInteractionPropertiesEXT*>(more)->supportsEyeGazeInteraction = XR_TRUE;
        return XR_SUCCESS;
    })
    FN("xrGetViewConfigurationProperties", +[](XrInstance, XrSystemId, XrViewConfigurationType type, XrViewConfigurationProperties* p) -> XrResult {
        p->viewConfigurationType = type;
        p->fovMutable = XR_TRUE;
        return XR_SUCCESS;
    })
    FN("xrEnumerateViewConfigurationViews", +[](XrInstance, XrSystemId, XrViewConfigurationType, uint32_t capacity, uint32_t* count, XrViewConfigurationView* views) -> XrResult {
        *count = 2;
        for (uint32_t i = 0; i < 2 && i < capacity; ++i) {
            views[i].recommendedImageRectWidth = uneven && !i ? 348 : 300, views[i].recommendedImageRectHeight = 292;
            views[i].maxImageRectWidth = views[i].maxImageRectHeight = 16384;
            views[i].recommendedSwapchainSampleCount = views[i].maxSwapchainSampleCount = 1;
        }
        return XR_SUCCESS;
    })
    FN("xrGetVisibilityMaskKHR", +[](XrSession, XrViewConfigurationType, uint32_t, XrVisibilityMaskTypeKHR, XrVisibilityMaskKHR* mask) -> XrResult {
        mask->vertexCountOutput = mask->indexCountOutput = 0;
        return XR_SUCCESS;
    })
    FN("xrConvertWin32PerformanceCounterToTimeKHR", +[](XrInstance, const LARGE_INTEGER*, XrTime* time) -> XrResult { *time = clock_now; return XR_SUCCESS; })
    FN("xrConvertTimeToWin32PerformanceCounterKHR", +[](XrInstance, XrTime time, LARGE_INTEGER* counter) -> XrResult {
        counter->QuadPart = qpc_base + std::llround(double(time) * 1e-9 * double(qpc_frequency));
        return XR_SUCCESS;
    })
    FN("xrPollEvent", +[](XrInstance, XrEventDataBuffer*) -> XrResult { return XR_EVENT_UNAVAILABLE; })
    MAKES("xrGetSystem", XrSystemId, XrInstance, const XrSystemGetInfo*)
    MAKES("xrCreateSession", XrSession, XrInstance, const XrSessionCreateInfo*)
    MAKES("xrCreateActionSet", XrActionSet, XrInstance, const XrActionSetCreateInfo*)
    MAKES("xrCreateAction", XrAction, XrActionSet, const XrActionCreateInfo*)
    MAKES("xrStringToPath", XrPath, XrInstance, const char*)
    YES("xrBeginSession", XrSession, const XrSessionBeginInfo*)
    YES("xrEndSession", XrSession)
    YES("xrDestroySession", XrSession)
    YES("xrDestroyInstance", XrInstance)
    YES("xrDestroySpace", XrSpace)
    YES("xrDestroyAction", XrAction)
    YES("xrDestroyActionSet", XrActionSet)
    YES("xrBeginFrame", XrSession, const XrFrameBeginInfo*)
    YES("xrWaitSwapchainImage", XrSwapchain, const XrSwapchainImageWaitInfo*)
    YES("xrReleaseSwapchainImage", XrSwapchain, const XrSwapchainImageReleaseInfo*)
    YES("xrSuggestInteractionProfileBindings", XrInstance, const XrInteractionProfileSuggestedBinding*)
    YES("xrAttachSessionActionSets", XrSession, const XrSessionActionSetsAttachInfo*)
    YES("xrSyncActions", XrSession, const XrActionsSyncInfo*)
#undef MAKES
#undef YES
#undef FN
    *function = reinterpret_cast<PFN_xrVoidFunction>(not_there);
    return XR_SUCCESS;
}

// ---- The layers, and what each gives the next ------------------------------------------------------------------------
struct Joint {
    PFN_xrGetInstanceProcAddr below{};
    PFN_xrLocateViews locate{};
};
Joint under_quad, under_pupil;
XrResult XRAPI_CALL ofxr_views(XrSession session, const XrViewLocateInfo* info, XrViewState* state, uint32_t capacity, uint32_t* count, XrView* views) {
    const XrResult result = under_quad.locate(session, info, state, capacity, count, views);
    if (capacity >= 2 && spaces.at(info->space) == Kind::world)
        for (int v = 0; v < 2; ++v) now_flown.ofxr[v] = {views[v].pose, views[v].fov};
    return result;
}
XrResult XRAPI_CALL quad_views(XrSession session, const XrViewLocateInfo* info, XrViewState* state, uint32_t capacity, uint32_t* count, XrView* views) {
    const XrResult result = under_pupil.locate(session, info, state, capacity, count, views);
    if (capacity >= 4 && spaces.at(info->space) == Kind::world)
        for (int v = 0; v < 4; ++v) now_flown.quad[v] = {views[v].pose, views[v].fov};
    return result;
}
XrResult ask(Joint& joint, PFN_xrLocateViews own, XrInstance instance, const char* name, PFN_xrVoidFunction* function) {
    const XrResult result = joint.below(instance, name, function);
    if (XR_SUCCEEDED(result) && !std::strcmp(name, "xrLocateViews")) {
        joint.locate = reinterpret_cast<PFN_xrLocateViews>(*function);
        *function = reinterpret_cast<PFN_xrVoidFunction>(own);
    }
    return result;
}
XrResult XRAPI_CALL ofxr_proc(XrInstance instance, const char* name, PFN_xrVoidFunction* function) { return ask(under_quad, ofxr_views, instance, name, function); }
XrResult XRAPI_CALL quad_proc(XrInstance instance, const char* name, PFN_xrVoidFunction* function) { return ask(under_pupil, quad_views, instance, name, function); }

XrNegotiateApiLayerRequest load(const fs::path& dll, const char* name) {
    const HMODULE module = LoadLibraryW(dll.c_str());
    need(module != nullptr, "a layer's DLL loads");
    XrNegotiateLoaderInfo loader{XR_LOADER_INTERFACE_STRUCT_LOADER_INFO, XR_LOADER_INFO_STRUCT_VERSION, sizeof(XrNegotiateLoaderInfo)};
    loader.minInterfaceVersion = 1, loader.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    loader.minApiVersion = XR_MAKE_VERSION(1, 0, 0), loader.maxApiVersion = XR_MAKE_VERSION(1, 0x3ff, 0xfff);
    XrNegotiateApiLayerRequest request{XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST, XR_API_LAYER_INFO_STRUCT_VERSION, sizeof(XrNegotiateApiLayerRequest)};
    const auto negotiate = reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(GetProcAddress(module, "xrNegotiateLoaderApiLayerInterface"));
    need(negotiate && negotiate(&loader, name, &request) == XR_SUCCESS, "a layer negotiates");
    return request;
}
XrApiLayerNextInfo entry(const char* name, PFN_xrGetInstanceProcAddr proc, PFN_xrCreateApiLayerInstance create, XrApiLayerNextInfo* next) {
    XrApiLayerNextInfo e{XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO, XR_API_LAYER_NEXT_INFO_STRUCT_VERSION, sizeof(XrApiLayerNextInfo)};
    strcpy_s(e.layerName, name);
    e.nextGetInstanceProcAddr = proc, e.nextCreateApiLayerInstance = create, e.next = next;
    return e;
}

// ---- One flight, in a process of its own; the DLLs lie in its folder ---------------------------------------------------
int fly(const fs::path& folder, bool on) {
    looks = Looks();
    for (Moment& m : looks) m.gazeValid = true;  // no blinks: Quad Views gives a gaze up by the wall clock, and a busy PC is slow
    LARGE_INTEGER n{};
    QueryPerformanceFrequency(&n), qpc_frequency = n.QuadPart;
    QueryPerformanceCounter(&n), qpc_base = n.QuadPart;
    const std::wstring suffix = L"_edge_chain_" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", suffix.c_str());
    SetEnvironmentVariableW(L"DCSVR_PUPIL_SHIFT_TEST_CLOCK", L"display");
    SetEnvironmentVariableW(L"LOCALAPPDATA", folder.c_str());
    SetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", (folder / "settings.cfg").c_str());
    std::ofstream(folder / "PupilShift.ini", std::ios::binary)
        << "[PupilShift]\nEnabled=1\nToggle=121:5\nEyeRadiusMm=10.5\nVirtualImageM=1.5\nMaxGazeDeg=35\nIpd=0\nPublishGaze=1\nOpenXrEyeGaze=0\n"
           "[DepthBoost]\nEnabled=1\nToggle=121:6\nMode=enhanced\nMaxScale=1.4\nNearM=1.5\nUpMmPerS=5\nDownMmPerS=40\nSaccadeStepMm=4\n"
           "RecoverMs=800\nHoldMs=500\nStepped=0\nLegacy=1\n[HeadPose]\nPublish=1\n";
    std::ofstream(folder / "settings.cfg", std::ios::binary)
        << "focus_multiplier=1.1\nperipheral_multiplier=0.32\nhorizontal_fixed_section=0.4\nvertical_fixed_section=0.36\nhorizontal_focus_section=0.3\n"
           "vertical_focus_section=0.26\nhorizontal_focus_widening_multiplier=0\nvertical_focus_widening_multiplier=0\nturbo_mode=0\n"
           "dcsvr_saccade_widening=1\ndcsvr_saccade_tail=1\ndcsvr_saccade_lead_ms=55\ndcsvr_gaze_deadzone=0.5\ndcsvr_gaze_glide_ms=40\n"
           "dcsvr_lost_ease_ms=300\ndcsvr_focus_distance=1\n" << (on ? "dcsvr_edge_rim=2\n" : "");
    std::ofstream(folder / "ofxr_bridge.ini", std::ios::binary)
        << "[ofxr]\r\nenabled=0\r\nd3d11_bridge=0\r\nvisibility_mask=0\r\nbackend=nvidia\r\n" << (on ? "edge_lead=1\r\nedge_rim=2\r\n" : "")
        << "[diagnostics]\r\nlogging_enabled=0\r\nflush_each_event=0\r\n[overlay]\r\nposition=off\r\n";
    dp::SharedBlock<dp::GazeOut> gaze;
    dp::SharedBlock<dp::DepthIn> depth;
    dp::SharedBlock<dp::BoostOut> boost;
    need(gaze.open(dp::gaze_block_name, suffix.c_str()) && depth.open(dp::depth_block_name, suffix.c_str()) && boost.open(dp::boost_block_name, suffix.c_str()),
         "the engine's blocks");

    // The DLLs from before the option have the same names: the layers find each other by them.
    const auto ofxr = load(folder / OfxrDll, "XR_APILAYER_XRFrameBridge_diagnostic"), quad = load(folder / QuadDll, "XR_APILAYER_MBUCCHIA_quad_views_foveated"),
               pupil = load(folder / PupilDll, "XR_APILAYER_DCSVR_pupil_shift");
    under_quad.below = ofxr.getInstanceProcAddr, under_pupil.below = quad.getInstanceProcAddr;
    XrApiLayerNextInfo below_ofxr = entry("XR_APILAYER_XRFrameBridge_diagnostic", runtime_proc, +[](const XrInstanceCreateInfo*, const XrApiLayerCreateInfo*, XrInstance* made) -> XrResult {
        *made = handle<XrInstance>(1);
        return XR_SUCCESS;
    }, nullptr);
    XrApiLayerNextInfo below_quad = entry("XR_APILAYER_MBUCCHIA_quad_views_foveated", ofxr_proc, ofxr.createApiLayerInstance, &below_ofxr);
    XrApiLayerNextInfo below_pupil = entry("XR_APILAYER_DCSVR_pupil_shift", quad_proc, quad.createApiLayerInstance, &below_quad);
    XrApiLayerCreateInfo chain{XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO, XR_API_LAYER_CREATE_INFO_STRUCT_VERSION, sizeof(XrApiLayerCreateInfo)};
    chain.nextInfo = &below_pupil;
    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(info.applicationInfo.applicationName, "DCS");
    info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    const char* wanted[] = {XR_KHR_D3D11_ENABLE_EXTENSION_NAME, XR_VARJO_QUAD_VIEWS_EXTENSION_NAME};
    info.enabledExtensionCount = 2, info.enabledExtensionNames = wanted;
    XrInstance instance{};
    need(pupil.createApiLayerInstance(&info, &chain, &instance) == XR_SUCCESS, "the instance");
    // The loader asks the chain for every function at once; a layer may call only those that were asked for.
    for (const char* name : {"xrGetInstanceProperties", "xrPollEvent", "xrGetSystemProperties", "xrEnumerateEnvironmentBlendModes", "xrLocateSpace", "xrDestroySpace",
                             "xrEnumerateReferenceSpaces", "xrGetReferenceSpaceBoundsRect", "xrEnumerateViewConfigurations", "xrGetViewConfigurationProperties",
                             "xrEnumerateSwapchainFormats", "xrDestroySwapchain", "xrEndSession", "xrRequestExitSession", "xrStringToPath", "xrPathToString",
                             "xrCreateActionSet", "xrDestroyActionSet", "xrCreateAction", "xrDestroyAction", "xrCreateActionSpace", "xrSuggestInteractionProfileBindings",
                             "xrAttachSessionActionSets", "xrGetCurrentInteractionProfile", "xrGetActionStateBoolean", "xrGetActionStateFloat", "xrGetActionStateVector2f",
                             "xrGetActionStatePose", "xrSyncActions", "xrApplyHapticFeedback", "xrStopHapticFeedback", "xrGetVisibilityMaskKHR"}) {
        PFN_xrVoidFunction asked = nullptr;
        pupil.getInstanceProcAddr(instance, name, &asked);
    }
#define GET(name) PFN_##name name = nullptr; \
    need(pupil.getInstanceProcAddr(instance, #name, reinterpret_cast<PFN_xrVoidFunction*>(&name)) == XR_SUCCESS && name, #name)
    GET(xrGetSystem); GET(xrEnumerateViewConfigurationViews); GET(xrCreateSession); GET(xrBeginSession); GET(xrDestroySession); GET(xrCreateReferenceSpace);
    GET(xrWaitFrame); GET(xrBeginFrame); GET(xrLocateViews); GET(xrEndFrame); GET(xrCreateSwapchain); GET(xrEnumerateSwapchainImages);
    GET(xrAcquireSwapchainImage); GET(xrWaitSwapchainImage); GET(xrReleaseSwapchainImage); GET(xrDestroyInstance);
#undef GET
    need(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)), "a WARP device");
    constexpr auto Quad = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO;
    XrSystemGetInfo system_info{XR_TYPE_SYSTEM_GET_INFO, nullptr, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
    XrSystemId system{};
    need(xrGetSystem(instance, &system_info, &system) == XR_SUCCESS, "the headset");
    uint32_t count = 0;
    XrViewConfigurationView config[4];
    for (auto& v : config) v = {XR_TYPE_VIEW_CONFIGURATION_VIEW};
    need(xrEnumerateViewConfigurationViews(instance, system, Quad, 4, &count, config) == XR_SUCCESS && count == 4, "four views are offered");
    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR, nullptr, device.Get()};
    XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO, &binding, 0, system};
    XrSession session{};
    XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO, nullptr, Quad};
    need(xrCreateSession(instance, &session_info, &session) == XR_SUCCESS && xrBeginSession(session, &begin) == XR_SUCCESS, "the session");
    XrReferenceSpaceCreateInfo space_info{XR_TYPE_REFERENCE_SPACE_CREATE_INFO, nullptr, XR_REFERENCE_SPACE_TYPE_LOCAL, {{0, 0, 0, 1}, {0, 0, 0}}};
    XrSpace world{};
    need(xrCreateReferenceSpace(session, &space_info, &world) == XR_SUCCESS, "DCS's space");
    XrSwapchain chains[4]{};
    XrRect2Di whole[4]{};
    for (int v = 0; v < 4; ++v) {
        XrSwapchainCreateInfo c{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        c.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        c.format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        c.sampleCount = c.faceCount = c.arraySize = c.mipCount = 1;
        c.width = config[v].recommendedImageRectWidth, c.height = config[v].recommendedImageRectHeight;
        XrSwapchainImageD3D11KHR image{XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR};
        need(xrCreateSwapchain(session, &c, &chains[v]) == XR_SUCCESS &&
                 xrEnumerateSwapchainImages(chains[v], 1, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(&image)) == XR_SUCCESS, "a view's images");
        std::vector<std::uint32_t> picture(std::size_t(c.width) * c.height);
        for (uint32_t y = 0; y < c.height; ++y)
            for (uint32_t x = 0; x < c.width; ++x)
                picture[std::size_t(y) * c.width + x] = 0xff000000u | (60 + 120 * x / c.width) | (60 + 120 * y / c.height) << 8 | (((x / 7) ^ (y / 9)) & 1 ? 150u : 90u + 10 * v) << 16;
        context->UpdateSubresource(image.texture, 0, nullptr, picture.data(), c.width * 4, 0);
        whole[v] = {{0, 0}, {int32_t(c.width), int32_t(c.height)}};
    }
    const auto filtered = reinterpret_cast<uint32_t (*)(int64_t, float*, float*)>(GetProcAddress(GetModuleHandleW(QuadDll), "DcsVr_QuadViewsGaze"));
    need(filtered != nullptr, "Quad Views tells its gaze");
    dcsvr_edge_lead::Mapping turns;  // whoever comes first makes it
    need(turns.open(suffix.c_str()), "the block of the turns");

    std::vector<Frame> frames(Flown);
    const auto near_ = [](const Moment& m) { return Rotate(FromFloats(m.gaze), {0, 0, -1}).y < -0.1; };  // the cockpit below, the world above
    for (int i = 1; i < Flown; ++i) {
        clock_now = i * Step;
        now_flown = {};
        XrFrameState state{XR_TYPE_FRAME_STATE};
        need(xrWaitFrame(session, nullptr, &state) == XR_SUCCESS && xrBeginFrame(session, nullptr) == XR_SUCCESS, "a frame begins");
        const XrTime told = state.predictedDisplayTime;
        if (i > 2) {  // the engine's depth where the eyes looked two frames ago
            const float close = near_(looks[i - 2]) ? 1.0f : 0.0f;
            dp::DepthIn d{};
            d.displayTime = told - 2 * Step;
            d.flags = dp::depth_flags::valid | dp::depth_flags::focus_view;
            d.view = 2, d.coneDeg = 1, d.latencyFrames = 2;
            d.nearShare = d.edgeNearShare = close, d.farShare = d.edgeFarShare = 1 - close;
            d.medianM = d.nearestM = close > 0 ? 0.7f : 2000.0f, d.farMedianM = close > 0 ? 0.0f : 2000.0f;
            d.histogram[close > 0 ? 1 : 12] = 137;
            dp::seqlock_write(depth.get(), d);
        }
        XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO, nullptr, Quad, told, world};
        XrViewState view_state{XR_TYPE_VIEW_STATE};
        XrView views[4]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}, {XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
        need(xrLocateViews(session, &locate, &view_state, 4, &count, views) == XR_SUCCESS && count == 4, "four views located");
        Frame& f = now_flown;
        for (int v = 0; v < 4; ++v) f.dcs[v] = {views[v].pose, views[v].fov};
        dcsvr_edge_lead::Entry turn{};
        f.turned = dcsvr_edge_lead::find(turns.get(), told, turn);
        std::memcpy(f.eye_turn, turn.eyeTurn, sizeof f.eye_turn);
        f.filter_flags = filtered(told, f.filter[0], f.filter[1]);
        dp::GazeOut g{};
        dp::BoostOut b{};
        need(dp::seqlock_read(gaze.get(), g) && g.displayTime == told && dp::seqlock_read(boost.get(), b) && b.displayTime == told, "this frame's records");
        f.gaze_flags = g.flags, f.boost_flags = b.flags, f.scale = b.scale, f.rendered = b.renderedIpdM;
        std::memcpy(f.gaze, g.gazeTan, sizeof f.gaze);
        std::memcpy(f.line, b.eyeLine, sizeof f.line);

        clock_now += HandOver;
        XrCompositionLayerProjectionView submitted[4]{};
        for (int v = 0; v < 4; ++v) {
            uint32_t index = 0;
            XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, XR_INFINITE_DURATION};
            need(xrAcquireSwapchainImage(chains[v], nullptr, &index) == XR_SUCCESS && xrWaitSwapchainImage(chains[v], &wait) == XR_SUCCESS &&
                     xrReleaseSwapchainImage(chains[v], nullptr) == XR_SUCCESS, "an image goes through");
            submitted[v] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW, nullptr, views[v].pose, views[v].fov, {chains[v], whole[v], 0}};
        }
        const XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION, nullptr, 0, world, 4, submitted};
        const XrCompositionLayerBaseHeader* layers[] = {reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection)};
        const XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO, nullptr, told, XR_ENVIRONMENT_BLEND_MODE_OPAQUE, 1, layers};
        sum_picture = i % 40 == 20;
        need(xrEndFrame(session, &end) == XR_SUCCESS, "the frame is submitted");
        frames[i] = now_flown;
    }
    const dcsvr_edge_lead::Block nothing{};
    need(on ? turns.get()->writeCount > 0 : !std::memcmp(turns.get(), &nothing, sizeof nothing), on ? "OFXR tells its turns" : "the option off: nobody writes into the block of the turns");
    xrDestroySession(session);
    xrDestroyInstance(instance);
    std::ofstream(folder / "frames.bin", std::ios::binary).write(reinterpret_cast<const char*>(frames.data()), std::streamsize(frames.size() * sizeof(Frame)));
    std::fflush(stdout);
    std::_Exit(0);  // the layers stay loaded, as in DCS
}

std::vector<Frame> flight(wchar_t** dlls, const fs::path& folder, const wchar_t* how) {
    fs::create_directories(folder);
    fs::remove(folder / "frames.bin");
    const wchar_t* const names[] = {PupilDll, QuadDll, OfxrDll};
    for (int i = 0; i < 3; ++i) fs::copy_file(dlls[i], folder / names[i], fs::copy_options::overwrite_existing);
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(self) + L"\" --run \"" + folder.wstring() + L"\" " + how;
    STARTUPINFOW start{sizeof(start)};
    PROCESS_INFORMATION process{};
    std::fflush(stdout);
    need(CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process) != 0, "a flight starts");
    CloseHandle(process.hThread);
    DWORD code = 1;
    if (WaitForSingleObject(process.hProcess, 240'000) == WAIT_OBJECT_0) GetExitCodeProcess(process.hProcess, &code);
    else TerminateProcess(process.hProcess, 1);
    CloseHandle(process.hProcess);
    std::ifstream file(folder / "frames.bin", std::ios::binary);
    const std::string bytes(std::istreambuf_iterator<char>(file), {});
    need(code == 0 && bytes.size() == Flown * sizeof(Frame), "a flight flies all its frames");
    std::vector<Frame> frames(Flown);
    std::memcpy(static_cast<void*>(frames.data()), bytes.data(), bytes.size());
    return frames;
}

// Whether a layer's DLL is there and reads this key of its settings file.
bool has_key(const fs::path& dll, const std::string& key) {
    std::ifstream file(dll, std::ios::binary);
    const std::string bytes(std::istreambuf_iterator<char>(file), {});
    std::string wide;
    for (const char c : key) wide += c, wide += '\0';
    return bytes.find(key) != std::string::npos || bytes.find(wide) != std::string::npos;
}

// ---- What must be so --------------------------------------------------------------------------------------------------
Quat of(const XrQuaternionf& q) { return FromFloats(&q.x); }
Dir apart(const XrVector3f& a, const XrVector3f& b) { return {double(b.x) - a.x, double(b.y) - a.y, double(b.z) - a.z}; }
double size(const Dir& d) { return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z); }
double wide(const Placed& v) { return std::tan(double(v.fov.angleRight)) - std::tan(double(v.fov.angleLeft)); }
double high(const Placed& v) { return std::tan(double(v.fov.angleUp)) - std::tan(double(v.fov.angleDown)); }
Dir middle(const Placed& v) {  // of a view, in the world
    return Rotate(of(v.pose.orientation), {(std::tan(double(v.fov.angleLeft)) + std::tan(double(v.fov.angleRight))) / 2,
                                           (std::tan(double(v.fov.angleDown)) + std::tan(double(v.fov.angleUp))) / 2, -1});
}
double turned_by(const XrQuaternionf& a, const XrQuaternionf& b) {
    return std::max(Between(Rotate(of(a), {0, 0, -1}), Rotate(of(b), {0, 0, -1})), Between(Rotate(of(a), {1, 0, 0}), Rotate(of(b), {1, 0, 0})));
}

void compare(const std::vector<Frame>& off, const std::vector<Frame>& on) {
    int turned = 0, places = 0, given = 0, back = 0, back_off = 0, lines_off = 0, filter_flags = 0, jumps = 0, other_flags = 0, gazes = 0, focuses = 0, boosted = 0, plain_edge = 0;
    double most = 0, by_entry = 0, stands = 0, filter = 0, focus = 0, gaze = 0, line = 0, distance = 0;
    double width[2]{}, height[2]{};  // of an eye's focus neither cut nor made wider
    for (int eye = 0; eye < 2; ++eye) {
        std::vector<double> widths, heights;
        for (int i = 1; i < Flown; ++i) widths.push_back(wide(off[i].quad[2 + eye])), heights.push_back(high(off[i].quad[2 + eye]));
        std::sort(widths.begin(), widths.end()), std::sort(heights.begin(), heights.end());
        width[eye] = widths[widths.size() / 2], height[eye] = heights[heights.size() / 2];
    }
    const auto plain = [&](const Placed& v, int eye) { return std::fabs(wide(v) - width[eye]) < 2e-4 && std::fabs(high(v) - height[eye]) < 2e-4; };
    for (int i = 1; i < Flown; ++i) {
        const Frame &a = off[i], &b = on[i];
        turned += b.turned;
        jumps += (a.filter_flags & 4) != 0;
        filter_flags += a.filter_flags != b.filter_flags;
        other_flags += a.gaze_flags != b.gaze_flags || a.boost_flags != b.boost_flags;
        boosted += b.scale > 1.05f;
        distance = std::max(distance, double(std::fabs(a.rendered - b.rendered)));
        lines_off += a.line[0] != 0 || a.line[1] != 0 || a.line[2] != 0;
        const Dir l{b.line[0], b.line[1], b.line[2]};
        line = std::max(line, std::fabs(size(l) - 1) < 1e-4 ? Between(Rotate(of(b.dcs[0].pose.orientation), l), apart(b.runtime[0].pose.position, b.runtime[1].pose.position)) : 180.0);
        for (int eye = 0; eye < 2; ++eye) {
            most = std::max(most, turned_by(b.runtime[eye].pose.orientation, b.ofxr[eye].pose.orientation));
            places += std::memcmp(&b.runtime[eye].pose.position, &b.ofxr[eye].pose.position, sizeof(XrVector3f)) != 0;
            given += std::memcmp(&a.runtime[eye], &a.ofxr[eye], sizeof(Placed)) != 0 || std::memcmp(&a.runtime[eye], &b.runtime[eye], sizeof(Placed)) != 0;
            XrQuaternionf wanted = b.runtime[eye].pose.orientation;
            if (b.turned) dcsvr_edge_lead::detail::multiply(&wanted.x, b.eye_turn[eye], &wanted.x);
            by_entry = std::max(by_entry, turned_by(wanted, b.ofxr[eye].pose.orientation));
            back += std::memcmp(&b.shown[eye].pose, &b.ofxr[eye].pose, sizeof(XrPosef)) != 0;
            back_off += std::memcmp(&a.shown[eye], &a.runtime[eye], sizeof(Placed)) != 0;
            plain_edge += wide(b.shown[eye]) <= wide(b.ofxr[eye]);
            filter = std::max(filter, Between({a.filter[eye][0], a.filter[eye][1], a.filter[eye][2]}, {b.filter[eye][0], b.filter[eye][1], b.filter[eye][2]}));
            if (plain(a.quad[2 + eye], eye) && plain(b.quad[2 + eye], eye)) ++focuses, focus = std::max(focus, Between(middle(a.quad[2 + eye]), middle(b.quad[2 + eye])));
        }
        for (int v = 0; v < 4; ++v) {
            stands = std::max(stands, size(apart(a.dcs[v].pose.position, b.dcs[v].pose.position)));
            if (!(a.gaze_flags & b.gaze_flags & dp::gaze_flags::valid)) continue;
            ++gazes;
            gaze = std::max(gaze, Between(Rotate(of(a.dcs[v].pose.orientation), {a.gaze[v][0], a.gaze[v][1], -1}), Rotate(of(b.dcs[v].pose.orientation), {b.gaze[v][0], b.gaze[v][1], -1})));
        }
    }
    char text[320];
    const auto say = [&](bool ok, auto... values) { std::snprintf(text, sizeof text, values...); check(ok, text); };
    say(turned > Flown / 2 && most > 2, "%d of %d frames turned ahead by OFXR, by up to %.2f degrees; the views it gives are the runtime's and its own entry to %.5f degrees", turned, Flown - 1, most, by_entry);
    check(by_entry <= 0.001, "the views and what OFXR tells of them agree");
    say(places == 0, "%d of %d eye places changed by OFXR", places, 2 * (Flown - 1));
    say(stands <= 1e-6, "DCS's eyes stand on the same place of the world to %.5f mm (0.001 allowed)", stands * 1000);
    say(filter <= 0.001 && filter_flags == 0 && jumps > 40, "the gaze Quad Views filters is the same to %.5f degrees (0.001 allowed); %d eye jumps, %d frames decided otherwise", filter, jumps, filter_flags);
    say(focus <= 0.02 && focuses > Flown, "%d focuses on the same point of the world to %.4f degrees (0.02 allowed)", focuses, focus);
    say(gaze <= 0.001 && other_flags == 0 && gazes > 2 * Flown, "the engine's gaze on the same point of the world to %.5f degrees (0.001 allowed) in %d views, %d frames with other flags", gaze, gazes, other_flags);
    say(distance <= 1e-6 && boosted > 100, "Depth boost comes to the same eye distance to %.5f mm, %d frames wider", distance * 1000, boosted);
    say(line <= 0.001 && lines_off == 0, "the line between the eyes, as the engine is told it, to %.5f degrees in every frame; %d lines with the option off", line, lines_off);
    say(back == 0 && plain_edge == 0, "the headset gets %d of %d pictures with another pose than OFXR gave, %d without the soft edge", back, 2 * (Flown - 1), plain_edge);
    say(given == 0 && back_off == 0, "the option off: %d views changed by OFXR, %d pictures with another pose or field of view than the runtime's", given, back_off);
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc == 4 && !wcscmp(argv[1], L"--run")) {
        uneven = wcsstr(argv[3], L"-uneven") != nullptr;
        return fly(argv[2], !wcsncmp(argv[3], L"on", 2));
    }
    if (argc != 5 && argc != 8) {
        std::printf("usage: edge_chain_test <pupil shift dll> <Quad Views dll> <OFXR dll> <folder> [<the three from before the option>]\n");
        return 1;
    }
    if (!has_key(argv[2], "dcsvr_edge_rim") || !has_key(argv[3], "edge_lead")) {
        std::printf("SKIP: no Quad Views or OFXR DLL with Fast head-turn compensation (scripts/build-quadviews.ps1, scripts/build-ofxr-djules75.ps1)\n");
        return 2;
    }
    const fs::path folder = argv[4];
    const std::vector<Frame> off = flight(argv + 1, folder / "off", L"off");
    compare(off, flight(argv + 1, folder / "on", L"on"));
    std::printf("a wider left eye\n");
    const std::vector<Frame> wider = flight(argv + 1, folder / "off-uneven", L"off-uneven");
    check(wide(wider[1].runtime[0]) > 1.1 * wide(wider[1].runtime[1]), "the left eye sees wider than the right one");
    compare(wider, flight(argv + 1, folder / "on-uneven", L"on-uneven"));
    if (argc == 8) {
        const std::vector<Frame> before = flight(argv + 5, folder / "before", L"off");
        int other = 0, pictures = 0;
        for (int i = 0; i < Flown; ++i) other += std::memcmp(&off[i], &before[i], sizeof(Frame)) != 0, pictures += off[i].picture != 0;
        check(other == 0 && pictures > 20, "the option off, against the DLLs from before it: " + std::to_string(other) + " of " + std::to_string(Flown - 1) + " frames differ in a byte of a pose, a record or a picture (" + std::to_string(pictures) + " pictures summed)");
    }
    std::printf("edge_chain_test: %s\n", failed ? (std::to_string(failed) + " check(s) failed").c_str() : "all checks passed");
    return failed ? 1 : 0;
}
