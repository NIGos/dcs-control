// "Fast head-turn compensation" (docs/EDGE_LEAD.md) as the built pupil shift layer sees it: a pretend runtime with OFXR in it turns the
// views to where the head will point, and the same looks around (tests/edge-lead/looks.h) are flown with and without it,
// once for each place the layer has a gaze from: Quad Views' export, the OpenXR eye gaze, Pimax's own client, and the
// focus views of a runtime that makes them itself.
//
//   The pupil is moved the same way in the world, and Depth boost comes to the same eye distance in every frame.
//   The gaze told to the engine points at the same place of the world, seen from the view DCS draws.
//   The field of view belongs to the view DCS draws. The headset gets back the pose DCS drew with.
//   The engine is told where the line between the eyes stands in the turned view, in every frame of the option.
//   3D audio gets the pose DCS drew with and the head's own way on from it.
//   With the block there and the option off, all of it is the same to the byte, and the line is 0.
//
// Usage: edge_views_test <layer dll> <folder> <fake Quad Views dll> <fake PVR dll>            everything, each run in a process of its own
//        edge_views_test <layer dll> <folder> <fake dll or -> <qv|xr|pvr|focus> <off|idle|on>   one, its frames to <folder>\frames.bin
#define XR_USE_PLATFORM_WIN32
#include <windows.h>
#include <openxr/openxr.h>
#include <unknwn.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../../tests/edge-lead/looks.h"
#include "head_pose_reader.h"
#include "perception_shm.h"
#include "pupil_math.hpp"
#include "pvr_gaze.hpp"

namespace fs = std::filesystem;
namespace dp = dcsvr_perception;
namespace pvr = pupil_shift::pvr;
using namespace edge_looks;

namespace {
int failed = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what.c_str());
    if (!ok) ++failed;
}
[[noreturn]] void stop(const char* what) {
    std::printf("FAILED: %s\n", what);
    std::exit(1);
}
void need(bool ok, const char* what) { if (!ok) stop(what); }

constexpr double kIpd = 0.0655, kCant = 3.0;
constexpr float kFocusHalf = 0.35f;
template <typename T> T handle(int n) { return reinterpret_cast<T>(static_cast<std::uintptr_t>(n)); }
const XrSpace kWorld = handle<XrSpace>(2), kView = handle<XrSpace>(3), kEyes = handle<XrSpace>(4);
const XrSession kSession = handle<XrSession>(1);

enum class Source { qv, xr, pvr, focus } source;
enum class Arm { off, idle, on } arm;
std::vector<Moment> looks;
dcsvr_edge_lead::Mapping turns;
XrView given_out[4];  // what the last locate call gave, as DCS is meant to hand it back
std::int64_t qpc_base{}, qpc_frequency{};

Quat in_head(int eye) { return Facing(eye ? -kCant : kCant, 0); }
std::size_t at(XrTime time) { return static_cast<std::size_t>(std::clamp<XrTime>(time / Step, 0, Frames - 1)); }
Dir gaze_in_head(const Moment& m) { return Rotate(FromFloats(m.gaze), {0, 0, -1}); }
// How far the thing looked at is: the cockpit below, the world above. Pimax's client tells each eye's own direction.
double distance(const Moment& m) { return gaze_in_head(m).y < -0.1 ? 0.7 : 2000; }
Dir from_eye(const Moment& m, int eye) {
    const Dir d = gaze_in_head(m);
    const double r = distance(m), x = d.x * r - (eye ? kIpd / 2 : -kIpd / 2), y = d.y * r, z = d.z * r, n = std::sqrt(x * x + y * y + z * z);
    return {x / n, y / n, z / n};
}
Dir place(double t) { return {0.03 * std::sin(0.5 * t), 1.2, 0.02 * std::cos(0.3 * t)}; }

XrResult XRAPI_CALL locate_views(XrSession, const XrViewLocateInfo* info, XrViewState* state, uint32_t capacity, uint32_t* count, XrView* views) {
    *count = 4;
    if (capacity < 4) return XR_ERROR_SIZE_INSUFFICIENT;
    const Moment& m = looks[at(info->displayTime)];
    const Quat head = FromFloats(m.head);
    const Dir p = place(info->displayTime * 1e-9), right = Rotate(head, {1, 0, 0});
    state->viewStateFlags = XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT |
        XR_VIEW_STATE_ORIENTATION_TRACKED_BIT;
    dcsvr_edge_lead::Entry entry{};
    const bool turned = arm == Arm::on && m.degrees > 0;
    if (turned && !dcsvr_edge_lead::find(turns.get(), info->displayTime, entry)) {
        const Quat eyes[2]{in_head(0), in_head(1)};
        entry = EntryOf(m, info->displayTime, eyes);
        dcsvr_edge_lead::publish(turns.get(), entry);
    }
    for (int v = 0; v < 4; ++v) {
        const int eye = v % 2;
        const double side = eye ? kIpd / 2 : -kIpd / 2;
        XrView& view = views[v];
        view = {XR_TYPE_VIEW};
        Store(head * in_head(eye), &view.pose.orientation.x);
        if (turned) dcsvr_edge_lead::detail::multiply(&view.pose.orientation.x, entry.eyeTurn[eye], &view.pose.orientation.x);
        view.pose.position = {float(p.x + right.x * side), float(p.y + right.y * side), float(p.z + right.z * side)};
        view.fov = eye ? XrFovf{-0.80f, 1.05f, 0.85f, -0.90f} : XrFovf{-1.05f, 0.80f, 0.85f, -0.90f};
        if (v < 2) continue;
        // A runtime with focus views of its own puts them where the eye looks from the view it gave.
        const Dir g = m.gazeValid ? Rotate(Inverse(in_head(eye)), gaze_in_head(m)) : Dir{0, 0, -1};
        const float x = float(g.x / -g.z), y = float(g.y / -g.z);
        view.fov = {std::atan(x - kFocusHalf), std::atan(x + kFocusHalf), std::atan(y + kFocusHalf), std::atan(y - kFocusHalf)};
    }
    std::copy(views, views + 4, given_out);
    return XR_SUCCESS;
}

int not_given_back = 0;
XrResult XRAPI_CALL end_frame(XrSession, const XrFrameEndInfo* info) {
    const auto* projection = reinterpret_cast<const XrCompositionLayerProjection*>(info->layers[0]);
    for (int v = 0; v < 4; ++v)
        if (std::memcmp(&projection->views[v].pose, &given_out[v].pose, sizeof(XrPosef)) || std::memcmp(&projection->views[v].fov, &given_out[v].fov, sizeof(XrFovf)))
            ++not_given_back;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL locate_space(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation* location) {
    const Moment& m = looks[at(time)];
    location->locationFlags = 0;
    if (base != kWorld) return XR_ERROR_HANDLE_INVALID;
    constexpr XrSpaceLocationFlags all = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT |
        XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    const Dir p = place(time * 1e-9);
    location->pose.position = {float(p.x), float(p.y), float(p.z)};
    if (space == kView) {  // VIEW is the head DCS draws with; no velocity, as some runtimes
        Store(arm == Arm::on ? FromFloats(m.head) * m.turn : FromFloats(m.head), &location->pose.orientation.x);
        location->locationFlags = all;
    } else if (space == kEyes) {
        Store(FromFloats(m.head) * FromFloats(m.gaze), &location->pose.orientation.x);
        location->locationFlags = m.gazeValid ? all : 0;
    }
    return XR_SUCCESS;
}

std::uint32_t quad_views_gaze(std::int64_t time, float left[3], float right[3]) {
    const Moment& m = looks[at(time)];
    for (int eye = 0; eye < 2; ++eye) {
        const Dir d = m.gazeValid ? Rotate(Inverse(in_head(eye)), gaze_in_head(m)) : Dir{0, 0, -1};
        float* out = eye ? right : left;
        out[0] = float(d.x); out[1] = float(d.y); out[2] = float(d.z);
    }
    namespace f = pupil_shift::qv_gaze;
    return f::sample | (m.gazeValid ? f::valid : 0u) | (m.gazeValid && m.jump ? f::saccade : 0u);
}

pvr::EyeTrackingInfo pimax_now{};
void pimax_gaze(pvr::EyeTrackingInfo* info) { *info = pimax_now; }

XrResult XRAPI_CALL extensions(const char* layer, uint32_t capacity, uint32_t* count, XrExtensionProperties* out) {
    if (layer) return XR_ERROR_API_LAYER_NOT_PRESENT;
    std::vector<const char*> names{"XR_KHR_D3D11_enable", "XR_VARJO_quad_views", XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME};
    if (source == Source::xr) names.push_back(XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME);
    *count = static_cast<uint32_t>(names.size());
    if (!capacity) return XR_SUCCESS;
    if (capacity < *count) return XR_ERROR_SIZE_INSUFFICIENT;
    for (uint32_t i = 0; i < *count; ++i) { strcpy_s(out[i].extensionName, names[i]); out[i].extensionVersion = 1; }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL get_proc(XrInstance, const char* name, PFN_xrVoidFunction* function) {
    static int next = 100;
#define FN(n, ...) if (!std::strcmp(name, n)) { *function = reinterpret_cast<PFN_xrVoidFunction>(__VA_ARGS__); return XR_SUCCESS; }
    FN("xrLocateViews", locate_views)
    FN("xrEndFrame", end_frame)
    FN("xrLocateSpace", locate_space)
    FN("xrEnumerateInstanceExtensionProperties", extensions)
    FN("xrCreateActionSet", +[](XrInstance, const XrActionSetCreateInfo*, XrActionSet* set) -> XrResult { *set = handle<XrActionSet>(++next); return XR_SUCCESS; })
    FN("xrDestroyActionSet", +[](XrActionSet) -> XrResult { return XR_SUCCESS; })
    FN("xrCreateAction", +[](XrActionSet, const XrActionCreateInfo*, XrAction* action) -> XrResult { *action = handle<XrAction>(++next); return XR_SUCCESS; })
    FN("xrStringToPath", +[](XrInstance, const char*, XrPath* path) -> XrResult { *path = static_cast<XrPath>(++next); return XR_SUCCESS; })
    FN("xrGetSystemProperties", +[](XrInstance, XrSystemId, XrSystemProperties* properties) -> XrResult {
        for (auto* more = static_cast<XrBaseOutStructure*>(properties->next); more; more = more->next)
            if (more->type == XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT)
                reinterpret_cast<XrSystemEyeGazeInteractionPropertiesEXT*>(more)->supportsEyeGazeInteraction = source == Source::xr;
        return XR_SUCCESS;
    })
    FN("xrCreateActionSpace", +[](XrSession, const XrActionSpaceCreateInfo*, XrSpace* space) -> XrResult { *space = kEyes; return XR_SUCCESS; })
    FN("xrCreateReferenceSpace", +[](XrSession, const XrReferenceSpaceCreateInfo* info, XrSpace* space) -> XrResult {
        *space = info->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_VIEW ? kView : kWorld;
        return XR_SUCCESS;
    })
    FN("xrDestroySpace", +[](XrSpace) -> XrResult { return XR_SUCCESS; })
    FN("xrSuggestInteractionProfileBindings", +[](XrInstance, const XrInteractionProfileSuggestedBinding*) -> XrResult { return XR_SUCCESS; })
    FN("xrAttachSessionActionSets", +[](XrSession, const XrSessionActionSetsAttachInfo*) -> XrResult { return XR_SUCCESS; })
    FN("xrSyncActions", +[](XrSession, const XrActionsSyncInfo*) -> XrResult { return XR_SUCCESS; })
    FN("xrCreateSession", +[](XrInstance, const XrSessionCreateInfo*, XrSession* session) -> XrResult { *session = kSession; return XR_SUCCESS; })
    FN("xrDestroySession", +[](XrSession) -> XrResult { return XR_SUCCESS; })
    FN("xrDestroyInstance", +[](XrInstance) -> XrResult { return XR_SUCCESS; })
    FN("xrConvertTimeToWin32PerformanceCounterKHR", +[](XrInstance, XrTime time, LARGE_INTEGER* counter) -> XrResult {
        counter->QuadPart = qpc_base + std::llround(time * 1e-9 * qpc_frequency);
        return XR_SUCCESS;
    })
#undef FN
    *function = nullptr;
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}
XrResult XRAPI_CALL create_instance(const XrInstanceCreateInfo*, const XrApiLayerCreateInfo*, XrInstance* instance) {
    *instance = handle<XrInstance>(0x1234);
    return XR_SUCCESS;
}

// ---- One run --------------------------------------------------------------------------------------------------------
struct Placed {  // an XrView's own part: XrView has bytes between its members that no one writes
    XrPosef pose;
    XrFovf fov;
};
struct Frame {
    Placed located[4];
    XrVector3f runtime[2];  // where the runtime has the eyes
    std::uint32_t gaze_flags, boost_flags, quat_ok;
    float gaze[4][2];
    float scale, rendered, line[3], places[2];
    float drawn[4];      // the pose DCS drew with, as 3D audio reads it
    double ahead[4];     // and the head 10 ms after the display time
};

int one(wchar_t** argv) {
    const fs::path folder = argv[2];
    const std::wstring from = argv[4], how = argv[5];
    source = from == L"qv" ? Source::qv : from == L"xr" ? Source::xr : from == L"pvr" ? Source::pvr : Source::focus;
    arm = how == L"on" ? Arm::on : how == L"idle" ? Arm::idle : Arm::off;
    looks = Looks();
    LARGE_INTEGER n{};
    QueryPerformanceFrequency(&n); qpc_frequency = n.QuadPart;
    QueryPerformanceCounter(&n); qpc_base = n.QuadPart;
    const std::wstring suffix = L"_edge_views_" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", suffix.c_str());
    SetEnvironmentVariableW(L"DCSVR_PUPIL_SHIFT_TEST_CLOCK", L"display");
    std::ofstream(folder / "PupilShift.ini", std::ios::binary)
        << "[PupilShift]\nEnabled=1\nToggle=121:5\nEyeRadiusMm=10.5\nVirtualImageM=1.5\nMaxGazeDeg=35\nIpd=0\nPublishGaze=1\n"
           "[DepthBoost]\nEnabled=1\nToggle=121:6\nMode=enhanced\nMaxScale=1.4\nNearM=1.5\nUpMmPerS=5\nDownMmPerS=40\nSaccadeStepMm=4\n"
           "RecoverMs=800\nHoldMs=500\nStepped=0\nLegacy=1\n[HeadPose]\nPublish=1\n";
    const fs::path dll = folder / "XR_APILAYER_DCSVR_pupil_shift.dll";
    fs::copy_file(argv[1], dll, fs::copy_options::overwrite_existing);
    dp::SharedBlock<dp::GazeOut> gaze;
    dp::SharedBlock<dp::DepthIn> depth;
    dp::SharedBlock<dp::BoostOut> boost;
    dcsvr_headpose::SharedBlock pose;
    need(gaze.open(dp::gaze_block_name, suffix.c_str()) && depth.open(dp::depth_block_name, suffix.c_str()) &&
         boost.open(dp::boost_block_name, suffix.c_str()) && pose.open(suffix.c_str()), "the blocks of the engine and the audio module");
    if (arm != Arm::off) {
        need(turns.open(suffix.c_str()), "the block of the turns");
        dcsvr_edge_lead::start_session(turns.get(), GetCurrentProcessId(), arm == Arm::on ? dcsvr_edge_lead::modes::on : dcsvr_edge_lead::modes::off);
    }
    pvr::GetTrackingStateFn pimax_tracking{};
    void* pimax_hmd{};
    void (*pimax_time)(double){};
    pvr::Interface* pimax{};
    if (source == Source::qv || source == Source::pvr) {
        const HMODULE fake = LoadLibraryW(argv[3]);
        need(fake != nullptr, "the fake DLL loads");
        if (source == Source::qv) {
            using Set = void (*)(std::uint32_t (*)(std::int64_t, float*, float*));
            reinterpret_cast<Set>(GetProcAddress(fake, "FakeQv_SetProvider"))(quad_views_gaze);
        } else {
            pimax = reinterpret_cast<pvr::GetInterfaceFn>(GetProcAddress(fake, "getPvrInterface"))(1, 32);
            pimax_hmd = reinterpret_cast<void* (*)()>(GetProcAddress(fake, "FakePvr_Hmd"))();
            pimax_time = reinterpret_cast<void (*)(double)>(GetProcAddress(fake, "FakePvr_SetTime"));
            reinterpret_cast<void (*)(void (*)(pvr::EyeTrackingInfo*))>(GetProcAddress(fake, "FakePvr_SetProvider"))(pimax_gaze);
        }
    }
    const HMODULE module = LoadLibraryW(dll.c_str());
    need(module != nullptr, "the layer loads");
    XrNegotiateLoaderInfo loader{XR_LOADER_INTERFACE_STRUCT_LOADER_INFO, XR_LOADER_INFO_STRUCT_VERSION, sizeof(XrNegotiateLoaderInfo)};
    loader.minInterfaceVersion = 1; loader.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    loader.minApiVersion = XR_MAKE_VERSION(1, 0, 0); loader.maxApiVersion = XR_CURRENT_API_VERSION;
    XrNegotiateApiLayerRequest request{XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST, XR_API_LAYER_INFO_STRUCT_VERSION, sizeof(XrNegotiateApiLayerRequest)};
    const auto negotiate = reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(GetProcAddress(module, "xrNegotiateLoaderApiLayerInterface"));
    need(negotiate && negotiate(&loader, "XR_APILAYER_DCSVR_pupil_shift", &request) == XR_SUCCESS, "the layer negotiates");
    XrApiLayerNextInfo next{XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO, XR_API_LAYER_NEXT_INFO_STRUCT_VERSION, sizeof(XrApiLayerNextInfo)};
    strcpy_s(next.layerName, "pretend_runtime");
    next.nextGetInstanceProcAddr = get_proc;
    next.nextCreateApiLayerInstance = create_instance;
    XrApiLayerCreateInfo create{XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO, XR_API_LAYER_CREATE_INFO_STRUCT_VERSION, sizeof(XrApiLayerCreateInfo)};
    create.nextInfo = &next;
    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(info.applicationInfo.applicationName, "DCS");
    info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    const char* wanted[] = {"XR_KHR_D3D11_enable", "XR_VARJO_quad_views"};
    info.enabledExtensionCount = 2; info.enabledExtensionNames = wanted;
    XrInstance instance{};
    need(request.createApiLayerInstance(&info, &create, &instance) == XR_SUCCESS, "the instance");
    const auto get = [&](const char* name, auto& fn) {
        PFN_xrVoidFunction f{};
        request.getInstanceProcAddr(instance, name, &f);
        need(f != nullptr, name);
        fn = reinterpret_cast<std::decay_t<decltype(fn)>>(f);
    };
    PFN_xrLocateViews locate{}; PFN_xrEndFrame end{}; PFN_xrCreateActionSet create_set{}; PFN_xrCreateSession create_session{};
    PFN_xrAttachSessionActionSets attach{}; PFN_xrSyncActions sync{}; PFN_xrDestroySession destroy_session{}; PFN_xrDestroyInstance destroy_instance{};
    get("xrLocateViews", locate); get("xrEndFrame", end); get("xrCreateActionSet", create_set); get("xrCreateSession", create_session);
    get("xrAttachSessionActionSets", attach); get("xrSyncActions", sync); get("xrDestroySession", destroy_session); get("xrDestroyInstance", destroy_instance);
    XrActionSetCreateInfo set_info{XR_TYPE_ACTION_SET_CREATE_INFO};
    XrActionSet set{};
    create_set(instance, &set_info, &set);
    XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO, nullptr, 0, 1};
    XrSession session{};
    need(create_session(instance, &session_info, &session) == XR_SUCCESS, "the session");
    XrSessionActionSetsAttachInfo attach_info{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO, nullptr, 1, &set};
    attach(session, &attach_info);

    std::vector<Frame> frames(Frames);
    for (int i = 1; i < Frames; ++i) {
        const Moment& m = looks[i];
        const XrTime time = i * Step;
        Frame& f = frames[i];
        const XrActiveActionSet active{set, XR_NULL_PATH};
        XrActionsSyncInfo sync_info{XR_TYPE_ACTIONS_SYNC_INFO, nullptr, 1, &active};
        sync(session, &sync_info);
        if (pimax) {
            if (i % 7 != 3) {
                pimax_now = {};
                for (int eye = 0; eye < 2; ++eye) {
                    const Dir d = from_eye(m, eye);
                    pimax_now.GazeTan[eye] = {float(d.x / -d.z), float(d.y / -d.z)};
                }
                pimax_now.TimeInSeconds = time * 1e-9 + 1;
            }
            pimax_now.blink[0] = pimax_now.blink[1] = m.gazeValid ? 0.0f : 1.0f;
            pimax_time(time * 1e-9 + 1);
            pimax_tracking = reinterpret_cast<pvr::GetTrackingStateFn>(pimax->slots[pvr::slot_get_tracking_state]);
            pimax_tracking(pimax_hmd, time * 1e-9, nullptr);
        }
        if (i > 2 && looks[i - 2].gazeValid) {
            // The engine's depth where the eyes looked two frames ago.
            dp::DepthIn d{};
            const bool near_ = distance(looks[i - 2]) < 1;
            d.displayTime = time - 2 * Step;
            d.flags = dp::depth_flags::valid | dp::depth_flags::focus_view;
            d.view = 2; d.coneDeg = 1; d.latencyFrames = 2;
            d.nearShare = d.edgeNearShare = near_ ? 1.0f : 0.0f;
            d.farShare = d.edgeFarShare = near_ ? 0.0f : 1.0f;
            d.medianM = d.nearestM = near_ ? 0.7f : 2000.0f;
            d.farMedianM = near_ ? 0.0f : 2000.0f;
            d.histogram[near_ ? 1 : 12] = 137;
            dp::seqlock_write(depth.get(), d);
        }
        XrViewLocateInfo locate_info{XR_TYPE_VIEW_LOCATE_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO, time, kWorld};
        XrViewState state{XR_TYPE_VIEW_STATE};
        uint32_t count = 0;
        XrView views[4];
        for (XrView& v : views) v = {XR_TYPE_VIEW};
        need(locate(session, &locate_info, &state, 4, &count, views) == XR_SUCCESS && count == 4, "four views located");
        for (int v = 0; v < 4; ++v) f.located[v] = {views[v].pose, views[v].fov};
        for (int eye = 0; eye < 2; ++eye) f.runtime[eye] = given_out[eye].pose.position;
        dp::GazeOut g{};
        dp::BoostOut b{};
        need(dp::seqlock_read(gaze.get(), g) && g.displayTime == time && dp::seqlock_read(boost.get(), b) && b.displayTime == time, "this frame's records");
        f.gaze_flags = g.flags;
        std::memcpy(f.gaze, g.gazeTan, sizeof f.gaze);
        f.boost_flags = b.flags; f.scale = b.scale; f.rendered = b.renderedIpdM;
        std::memcpy(f.line, b.eyeLine, sizeof f.line);
        std::memcpy(f.places, b.placesLine, sizeof f.places);
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        dcsvr_headpose::PredictedPose p;
        dcsvr_headpose::ReaderLimits limits;
        limits.staleS = 10;
        const auto status = dcsvr_headpose::ReadPredicted(pose.get(), now.QuadPart,
            qpc_base + std::llround((time * 1e-9 + 0.010) * static_cast<double>(qpc_frequency)), limits, p);
        f.quat_ok = status == dcsvr_headpose::PoseStatus::kOk && p.entry.displayTime == time;
        std::memcpy(f.drawn, p.entry.orientation, sizeof f.drawn);
        f.ahead[0] = p.orientation.x; f.ahead[1] = p.orientation.y; f.ahead[2] = p.orientation.z; f.ahead[3] = p.orientation.w;

        XrCompositionLayerProjectionView submitted[4]{};
        for (int v = 0; v < 4; ++v) { submitted[v] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}; submitted[v].pose = f.located[v].pose; submitted[v].fov = f.located[v].fov; }
        XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        projection.viewCount = 4; projection.views = submitted;
        const XrCompositionLayerBaseHeader* layers[1] = {reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection)};
        XrFrameEndInfo end_info{XR_TYPE_FRAME_END_INFO};
        end_info.displayTime = time; end_info.layerCount = 1; end_info.layers = layers;
        end(session, &end_info);
    }
    destroy_session(session);
    destroy_instance(instance);
    std::ofstream(folder / "frames.bin", std::ios::binary).write(reinterpret_cast<const char*>(frames.data()), static_cast<std::streamsize>(frames.size() * sizeof(Frame)));
    check(not_given_back == 0, "the headset gets the pose and the field of view it gave");
    std::fflush(stdout);
    return failed ? 1 : 0;
}

std::vector<Frame> run(wchar_t** argv, const std::wstring& from, const wchar_t* how) {
    const fs::path folder = fs::path(argv[2]) / (from + L"-" + how);
    fs::create_directories(folder);
    fs::remove(folder / "frames.bin");
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const std::wstring fake = from == L"qv" ? argv[3] : from == L"pvr" ? argv[4] : L"-";
    std::wstring command = L"\"" + std::wstring(self) + L"\" \"" + argv[1] + L"\" \"" + folder.wstring() + L"\" \"" + fake + L"\" " + from + L" " + how;
    STARTUPINFOW start{sizeof(start)};
    PROCESS_INFORMATION process{};
    need(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process) != 0, "a run starts");
    CloseHandle(process.hThread);
    DWORD code = 1;
    if (WaitForSingleObject(process.hProcess, 120'000) == WAIT_OBJECT_0) GetExitCodeProcess(process.hProcess, &code);
    else TerminateProcess(process.hProcess, 1);
    CloseHandle(process.hProcess);
    std::ifstream file(folder / "frames.bin", std::ios::binary);
    const std::string bytes(std::istreambuf_iterator<char>(file), {});
    need(code == 0 && bytes.size() == Frames * sizeof(Frame), "a run flies all its frames");
    std::vector<Frame> frames(Frames);
    std::memcpy(frames.data(), bytes.data(), bytes.size());
    return frames;
}

// ---- What must be so --------------------------------------------------------------------------------------------------
Quat of(const XrQuaternionf& q) { return FromFloats(&q.x); }
Dir apart(const XrVector3f& a, const XrVector3f& b) { return {double(b.x) - a.x, double(b.y) - a.y, double(b.z) - a.z}; }
double size(const Dir& d) { return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z); }

void compare(const std::string& name, const std::vector<Frame>& off, const std::vector<Frame>& idle, const std::vector<Frame>& on) {
    using pupil_shift::Fov;
    using pupil_shift::shifted_fov;
    char text[320];
    const std::vector<Moment> all = Looks();
    check(!std::memcmp(off.data(), idle.data(), off.size() * sizeof(Frame)), name + ": the option off, the block there: the same to the byte");
    double shift = 0, moved = 0, gaze = 0, turned = 0, line = 0, places = 0, view = 0, drawn = 0, ahead = 0, ipd = 0;
    int other_flags = 0, boosted = 0, gazes = 0, lines_off = 0, unread = 0;
    for (int i = 1; i < Frames; ++i) {
        const Frame &a = off[i], &b = on[i];
        other_flags += a.gaze_flags != b.gaze_flags || a.boost_flags != b.boost_flags;
        boosted += b.scale > 1.05f;
        ipd = std::max(ipd, double(std::fabs(a.rendered - b.rendered)));
        lines_off += a.line[0] != 0 || a.line[1] != 0 || a.line[2] != 0 || a.places[0] != 0 || a.places[1] != 0;
        unread += !a.quat_ok || !b.quat_ok;
        turned = std::max(turned, Between(Rotate(of(a.located[0].pose.orientation), {0, 0, -1}), Rotate(of(b.located[0].pose.orientation), {0, 0, -1})));
        for (int v = 0; v < 4; ++v) {
            const Dir from = apart(a.runtime[v % 2], a.located[v].pose.position), to = apart(b.runtime[v % 2], b.located[v].pose.position);
            shift = std::max(shift, size({from.x - to.x, from.y - to.y, from.z - to.z}));
            const Quat q = of(b.located[v].pose.orientation);
            if (a.gaze_flags & b.gaze_flags & dp::gaze_flags::valid) {
                ++gazes;
                gaze = std::max(gaze, Between(Rotate(of(a.located[v].pose.orientation), {a.gaze[v][0], a.gaze[v][1], -1}), Rotate(q, {b.gaze[v][0], b.gaze[v][1], -1})));
            }
            // The field of view: the runtime's, shifted by what the pupil did, in the axes of the view DCS draws.
            const Dir eyes = apart(b.runtime[0], b.runtime[1]);
            const double k = (b.rendered / size(eyes) - 1) / 2 * (v % 2 ? 1 : -1);
            const Dir pupil = Rotate(Inverse(q), {to.x - eyes.x * k, to.y - eyes.y * k, to.z - eyes.z * k});
            moved = std::max(moved, size(pupil));
            const XrFovf given = v % 2 ? XrFovf{-0.80f, 1.05f, 0.85f, -0.90f} : XrFovf{-1.05f, 0.80f, 0.85f, -0.90f};
            if (v < 2) {
                const Fov want = shifted_fov({given.angleLeft, given.angleRight, given.angleUp, given.angleDown}, {float(pupil.x), float(pupil.y), float(pupil.z)}, 1.5f);
                const XrFovf& f = b.located[v].fov;
                view = std::max(view, Degrees * std::max({std::fabs(want.left - f.angleLeft), std::fabs(want.right - f.angleRight), std::fabs(want.up - f.angleUp), std::fabs(want.down - f.angleDown)}));
            }
        }
        const Dir l{b.line[0], b.line[1], b.line[2]};
        line = std::max(line, std::fabs(size(l) - 1) < 1e-4 ? Between(Rotate(of(b.located[0].pose.orientation), l), apart(b.runtime[0], b.runtime[1])) : 180.0);
        const Dir between{std::sqrt(std::max(0.0, 1.0 - b.places[0] * b.places[0] - b.places[1] * b.places[1])), b.places[0], b.places[1]};
        places = std::max(places, Between(Rotate(of(b.located[0].pose.orientation), between), apart(b.located[0].pose.position, b.located[1].pose.position)));
        const Quat want = FromFloats(all[i].head) * all[i].turn;
        drawn = std::max(drawn, std::max(Between(Rotate(want, {0, 0, -1}), Rotate(FromFloats(b.drawn), {0, 0, -1})), Between(Rotate(want, {1, 0, 0}), Rotate(FromFloats(b.drawn), {1, 0, 0}))));
        const Quat pa{a.ahead[0], a.ahead[1], a.ahead[2], a.ahead[3]}, pb{b.ahead[0], b.ahead[1], b.ahead[2], b.ahead[3]};
        ahead = std::max(ahead, std::max(Between(Rotate(pa, {0, 0, -1}), Rotate(pb, {0, 0, -1})), Between(Rotate(pa, {1, 0, 0}), Rotate(pb, {1, 0, 0}))));
    }
    std::snprintf(text, sizeof text, "%s: views turned by up to %.2f degrees, the pupil moved by up to %.2f mm, %d frames with a wider eye distance", name.c_str(), turned, moved * 1000, boosted);
    check(turned > 5 && moved > 0.002 && boosted > 100, text);
    std::snprintf(text, sizeof text, "%s: the eyes stand on the same place of the world to %.4f mm (0.001 allowed), the eye distance to %.5f mm", name.c_str(), shift * 1000, ipd * 1000);
    check(shift <= 1e-6 && ipd <= 1e-6, text);
    std::snprintf(text, sizeof text, "%s: the engine's gaze points at the same place of the world to %.5f degrees (0.001 allowed) in %d views, %d frames with other flags", name.c_str(), gaze, gazes, other_flags);
    check(gaze <= 0.001 && gazes > 2 * Frames && other_flags == 0, text);
    std::snprintf(text, sizeof text, "%s: the field of view belongs to the turned view to %.5f degrees", name.c_str(), view);
    check(view <= 0.001, text);
    std::snprintf(text, sizeof text, "%s: the line between the eyes, in every frame, to %.5f degrees, between their moved places to %.5f; %d lines without the option", name.c_str(), line, places, lines_off);
    check(line <= 0.001 && places <= 0.001 && lines_off == 0, text);
    std::snprintf(text, sizeof text, "%s: 3D audio reads the pose DCS drew with to %.5f degrees and the head 10 ms on to %.5f; %d frames not read", name.c_str(), drawn, ahead, unread);
    check(drawn <= 0.001 && ahead <= 0.01 && unread == 0, text);
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc == 6) return one(argv);
    if (argc != 5) { std::printf("usage: edge_views_test <layer dll> <folder> <fake Quad Views dll> <fake PVR dll>\n"); return 2; }
    for (const std::wstring from : {L"qv", L"xr", L"pvr", L"focus"}) {
        const std::string name = from == L"qv" ? "Quad Views' gaze" : from == L"xr" ? "OpenXR gaze" : from == L"pvr" ? "Pimax's gaze" : "focus views";
        compare(name, run(argv, from, L"off"), run(argv, from, L"idle"), run(argv, from, L"on"));
    }
    std::printf("edge_views_test: %s\n", failed ? (std::to_string(failed) + " check(s) failed").c_str() : "all checks passed");
    return failed ? 1 : 0;
}
