// GitHub #43: DCS did not start with 3D audio on. The layer order there was motion compensation (OpenXR-MotionCompensation)
// above pupil shift above the bundled Quad Views above the runtime, and pupil shift's instance creation asked Quad Views
// for xrEnumerateInstanceExtensionProperties before Quad Views had its own downstream dispatcher: a call to address 0
// (Quad Views +0x1fbe9 from pupil shift's probe of the head pose's time extension). PR #46 fixed it twice: pupil shift
// does not probe through Quad Views (it adds the extensions and retries without them on a refusal), and Quad Views'
// xrGetInstanceProcAddr answers XR_ERROR_FUNCTION_UNSUPPORTED before its dispatcher exists (patch 0038).
//
// This test builds that chain with the real layer DLLs: a stand-in for motion compensation (in this program), pupil
// shift, the Quad Views built from patches/quadviews, and a fake runtime (in this program). Each scenario runs in a
// child process (one copy of each DLL per process) with its own PupilShift.ini and LOCALAPPDATA (Quad Views' log):
//   layer_chain_test <pupil shift dll> <quad views dll> <work dir>     every scenario, exit 0 when all pass
// Without the Quad Views DLL (Quad Views not built in this checkout) it exits 2: ctest reports a skip.
//   layer_chain_test <pupil shift dll> <quad views dll> <work dir> --expect-null-call
//       only head_pose_audio, passing only when it faults at address 0: an older pair of DLLs, to show the test sees the
//       crash (ctest's layer_chain_old_dlls, when CMake is given LAYER_CHAIN_OLD_PUPIL_DLL and LAYER_CHAIN_OLD_QUADVIEWS_DLL)
// The child: layer_chain_test --child <scenario> <work dir> (or --expect-null-call <scenario> <work dir>). Each child
// checks the two fixes on their own: no xrGetInstanceProcAddr from pupil shift into the layer below before that layer's
// instance creation (pupil shift's fix, exit 10), and Quad Views' xrGetInstanceProcAddr answering
// XR_ERROR_FUNCTION_UNSUPPORTED before its dispatcher exists, asked directly (Quad Views' fix, exit 11); no extension
// enumeration reaches the runtime before it (exit 12). A child that does not finish in 60 s is terminated (exit 14).
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <string>
#include <vector>

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>

namespace {

constexpr char kPupil[] = "XR_APILAYER_DCSVR_pupil_shift";
constexpr char kQuad[] = "XR_APILAYER_MBUCCHIA_quad_views_foveated";
constexpr char kMotion[] = "XR_APILAYER_NOVENDOR_motion_compensation";
constexpr char kD3D11[] = "XR_KHR_D3D11_enable";
constexpr char kTime[] = "XR_KHR_win32_convert_performance_counter_time";
constexpr char kGaze[] = "XR_EXT_eye_gaze_interaction";

struct Scenario {
    const char* name;
    const char* ini;        // PupilShift.ini
    bool runtime_time;      // the runtime offers XR_KHR_win32_convert_performance_counter_time
    bool runtime_gaze;      // and XR_EXT_eye_gaze_interaction
    bool between;           // a pass-through layer between pupil shift and Quad Views (as Cheeky sits there)
    bool no_quad{};         // no Quad Views: below pupil shift only a layer that answers no global query before its
                            // instance (XR_ERROR_HANDLE_INVALID, as Cheeky), then the runtime (Pimax native quad views)
};
// 3D audio's head pose path is [HeadPose] Publish=1 (ConfigurationWriters.HeadPoseLines); the issue's profile had no eye
// gaze (OpenXrEyeGaze=0, LayerGazeOffLine). The others: the eye gaze wanted too, a runtime without the time extension
// (the layer's retry), a layer between.
// The layer reads OpenXrEyeGaze and QuadViewsFixedFocus from [PupilShift], as the app writes them.
// QuadViewsFixedFocus=1 (the layer's own OpenXR gaze under a fixed Quad Views focus): the gaze is wanted but never added
// by pupil shift (Quad Views asks for it below), so it must not reach Quad Views from above.
const Scenario kScenarios[] = {
    {"head_pose_audio", "[PupilShift]\r\nOpenXrEyeGaze=0\r\n[HeadPose]\r\nPublish=1\r\n", true, true, false},
    {"head_pose_runtime_without_time", "[PupilShift]\r\nOpenXrEyeGaze=0\r\n[HeadPose]\r\nPublish=1\r\n", false, true, false},
    {"head_pose_and_gaze", "[HeadPose]\r\nPublish=1\r\n", true, true, false},
    {"gaze_runtime_without_gaze", "[HeadPose]\r\nPublish=0\r\n", true, false, false},
    {"head_pose_layer_between", "[PupilShift]\r\nOpenXrEyeGaze=0\r\n[HeadPose]\r\nPublish=1\r\n", true, true, true},
    {"quadviews_fixed_focus", "[PupilShift]\r\nQuadViewsFixedFocus=1\r\n[HeadPose]\r\nPublish=1\r\n", true, true, false},
    {"quadviews_fixed_focus_runtime_without_gaze", "[PupilShift]\r\nQuadViewsFixedFocus=1\r\n", true, false, false},
    // The chain below cannot say (unknown): the time extension is tried, and dropped on a refusal.
    {"head_pose_opaque_layer_no_quadviews", "[PupilShift]\r\nOpenXrEyeGaze=0\r\n[HeadPose]\r\nPublish=1\r\n", true, true, false, true},
    {"head_pose_opaque_layer_runtime_without_time", "[PupilShift]\r\nOpenXrEyeGaze=0\r\n[HeadPose]\r\nPublish=1\r\n", false, true, false, true},
};

const Scenario* g_scenario{};
unsigned g_runtime_creates{}, g_runtime_dummy{}, g_runtime_refused{}, g_runtime_chain_errors{};
bool g_runtime_d3d11{}, g_runtime_time_passed{}, g_runtime_duplicate{};
// Before Quad Views' xrCreateApiLayerInstance is entered: the xrGetInstanceProcAddr calls into Quad Views (from pupil
// shift, directly or through the layer between) and the calls that reach the runtime, counted apart.
bool g_quad_create_entered{};
unsigned g_quad_gipa_before_create{}, g_runtime_enumerations_before_create{}, g_runtime_gipa_before_create{};
unsigned g_quad_creates{}, g_gaze_from_above{};
PFN_xrGetInstanceProcAddr g_quad_gipa{};
PFN_xrCreateApiLayerInstance g_quad_create{};
ULONG_PTR g_fault_op{}, g_fault_addr{};

// ---- fake runtime (the end of the chain) ----
XrResult XRAPI_CALL RuntimeEnumerateExtensions(const char* layer, uint32_t capacity, uint32_t* count, XrExtensionProperties* out) {
    if (!g_quad_create_entered) ++g_runtime_enumerations_before_create;
    if (layer) return XR_ERROR_API_LAYER_NOT_PRESENT;
    std::vector<const char*> names{kD3D11, "XR_KHR_composition_layer_depth"};
    if (g_scenario->runtime_time) names.push_back(kTime);
    if (g_scenario->runtime_gaze) names.push_back(kGaze);
    *count = static_cast<uint32_t>(names.size());
    if (capacity == 0) return XR_SUCCESS;
    if (capacity < names.size()) return XR_ERROR_SIZE_INSUFFICIENT;
    for (size_t i = 0; i < names.size(); ++i) {
        strcpy_s(out[i].extensionName, names[i]);
        out[i].extensionVersion = 1;
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL RuntimeGetProc(XrInstance, const char* name, PFN_xrVoidFunction* function) {
    if (!g_quad_create_entered) ++g_runtime_gipa_before_create;
    if (!function) return XR_ERROR_VALIDATION_FAILURE;
    *function = nullptr;
    if (name && std::strcmp(name, "xrEnumerateInstanceExtensionProperties") == 0) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(RuntimeEnumerateExtensions);
        return XR_SUCCESS;
    }
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}
// Refuses an extension it does not offer, and otherwise fails the creation: the test is about reaching the runtime
// without a fault, not about an instance.
XrResult XRAPI_CALL RuntimeCreate(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layer, XrInstance*) {
    if (!layer || layer->nextInfo) { ++g_runtime_chain_errors; return XR_ERROR_VALIDATION_FAILURE; }
    if (info->enabledExtensionCount == 0) { ++g_runtime_dummy; return XR_ERROR_INITIALIZATION_FAILED; }
    bool d3d11{}, time{};
    for (uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
        const char* e = info->enabledExtensionNames[i];
        for (uint32_t j = 0; j < i; ++j) g_runtime_duplicate |= std::strcmp(e, info->enabledExtensionNames[j]) == 0;
        d3d11 |= std::strcmp(e, kD3D11) == 0;
        time |= std::strcmp(e, kTime) == 0;
        const bool offered = std::strcmp(e, kD3D11) == 0 || std::strcmp(e, "XR_KHR_composition_layer_depth") == 0 ||
            (std::strcmp(e, kTime) == 0 && g_scenario->runtime_time) || (std::strcmp(e, kGaze) == 0 && g_scenario->runtime_gaze) ||
            std::strcmp(e, "XR_VARJO_quad_views") == 0 || std::strcmp(e, "XR_VARJO_foveated_rendering") == 0;
        if (!offered) { ++g_runtime_refused; return XR_ERROR_EXTENSION_NOT_PRESENT; }
    }
    ++g_runtime_creates;
    g_runtime_d3d11 |= d3d11;
    g_runtime_time_passed |= time;
    return XR_ERROR_INITIALIZATION_FAILED;
}

// ---- Quad Views' entry points as the layer above sees them: forwarded unchanged, counted ----
XrResult XRAPI_CALL QuadGetProc(XrInstance instance, const char* name, PFN_xrVoidFunction* function) {
    if (!g_quad_create_entered) ++g_quad_gipa_before_create;
    return g_quad_gipa(instance, name, function);
}
XrResult XRAPI_CALL QuadCreate(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layer, XrInstance* instance) {
    g_quad_create_entered = true;
    ++g_quad_creates;
    for (uint32_t i = 0; i < info->enabledExtensionCount; ++i) g_gaze_from_above += std::strcmp(info->enabledExtensionNames[i], kGaze) == 0;
    return g_quad_create(info, layer, instance);
}

// ---- a pass-through layer between pupil shift and Quad Views ----
PFN_xrGetInstanceProcAddr g_between_next_gipa{};
XrResult XRAPI_CALL BetweenGetProc(XrInstance instance, const char* name, PFN_xrVoidFunction* function) {
    return g_between_next_gipa ? g_between_next_gipa(instance, name, function) : XR_ERROR_FUNCTION_UNSUPPORTED;
}
XrResult XRAPI_CALL BetweenCreate(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layer, XrInstance* instance) {
    XrApiLayerCreateInfo next = *layer;
    next.nextInfo = layer->nextInfo->next;
    g_between_next_gipa = layer->nextInfo->nextGetInstanceProcAddr;
    return layer->nextInfo->nextCreateApiLayerInstance(info, &next, instance);
}

// ---- an opaque layer (no Quad Views scenarios): no global query before its instance, as Cheeky's dispatcher ----
PFN_xrGetInstanceProcAddr g_opaque_next_gipa{};
unsigned g_opaque_null_queries{};
XrResult XRAPI_CALL OpaqueGetProc(XrInstance instance, const char* name, PFN_xrVoidFunction* function) {
    if (function) *function = nullptr;
    if (instance == XR_NULL_HANDLE) { ++g_opaque_null_queries; return XR_ERROR_HANDLE_INVALID; }
    return g_opaque_next_gipa ? g_opaque_next_gipa(instance, name, function) : XR_ERROR_FUNCTION_UNSUPPORTED;
}
XrResult XRAPI_CALL OpaqueCreate(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layer, XrInstance* instance) {
    XrApiLayerCreateInfo next = *layer;
    next.nextInfo = layer->nextInfo->next;
    g_opaque_next_gipa = layer->nextInfo->nextGetInstanceProcAddr;
    return layer->nextInfo->nextCreateApiLayerInstance(info, &next, instance);
}

// ---- the motion compensation stand-in (the top of the chain): forwards the creation, as OpenXR-MotionCompensation does ----
XrResult XRAPI_CALL MotionCreate(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layer, XrInstance* instance) {
    XrApiLayerCreateInfo next = *layer;
    next.nextInfo = layer->nextInfo->next;
    return layer->nextInfo->nextCreateApiLayerInstance(info, &next, instance);
}

bool Negotiate(const std::wstring& dll, const char* name, XrNegotiateApiLayerRequest& request) {
    HMODULE module = LoadLibraryW(dll.c_str());
    if (!module) { std::printf("cannot load %ls (error %lu)\n", dll.c_str(), GetLastError()); return false; }
    const auto negotiate = reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(GetProcAddress(module, "xrNegotiateLoaderApiLayerInterface"));
    if (!negotiate) { std::printf("%ls exports no xrNegotiateLoaderApiLayerInterface\n", dll.c_str()); return false; }
    XrNegotiateLoaderInfo loader{XR_LOADER_INTERFACE_STRUCT_LOADER_INFO, XR_LOADER_INFO_STRUCT_VERSION, sizeof(XrNegotiateLoaderInfo)};
    loader.minInterfaceVersion = 1;
    loader.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    loader.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
    loader.maxApiVersion = XR_MAKE_VERSION(1, 1, 0x3ff);
    request = {XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST, XR_API_LAYER_INFO_STRUCT_VERSION, sizeof(XrNegotiateApiLayerRequest)};
    if (negotiate(&loader, name, &request) != XR_SUCCESS || !request.getInstanceProcAddr || !request.createApiLayerInstance) {
        std::printf("negotiation with %s failed\n", name);
        return false;
    }
    return true;
}

int Fault(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || e->ExceptionRecord->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
    g_fault_op = e->ExceptionRecord->ExceptionInformation[0];
    g_fault_addr = e->ExceptionRecord->ExceptionInformation[1];
    return EXCEPTION_EXECUTE_HANDLER;
}
// Quad Views' fix on its own: its xrGetInstanceProcAddr asked for a global function before its instance creation.
bool ProbeQuadBeforeCreate(PFN_xrGetInstanceProcAddr gipa, XrResult& result, PFN_xrVoidFunction& function) {
    function = reinterpret_cast<PFN_xrVoidFunction>(RuntimeGetProc);  // anything but null: the answer must clear it
    __try { result = gipa(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties", &function); }
    __except (Fault(GetExceptionInformation())) { return false; }
    return true;
}
bool Call(PFN_xrCreateApiLayerInstance create, const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* chain, XrResult& result) {
    XrInstance instance{};
    __try { result = create(info, chain, &instance); }
    __except (Fault(GetExceptionInformation())) { return false; }
    return true;
}

// One scenario in this process: the DLLs are already copied to <dir>\pupil and <dir>\qv with the scenario's ini.
int Child(const Scenario& s, const std::wstring& dir, bool expect_null_call) {
    g_scenario = &s;
    XrNegotiateApiLayerRequest pupil{}, quad{};
    if (!Negotiate(dir + L"\\pupil\\XR_APILAYER_DCSVR_pupil_shift.dll", kPupil, pupil) ||
        !Negotiate(dir + L"\\qv\\XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", kQuad, quad))
        return 3;
    g_quad_gipa = quad.getInstanceProcAddr;
    g_quad_create = quad.createApiLayerInstance;
    if (!expect_null_call) {
        XrResult probe{};
        PFN_xrVoidFunction function{};
        const bool probed = ProbeQuadBeforeCreate(quad.getInstanceProcAddr, probe, function);
        std::printf("%s: Quad Views' xrGetInstanceProcAddr before its instance: completed %d result %d function %p\n", s.name, probed, probe,
                    reinterpret_cast<void*>(function));
        if (!probed || probe != XR_ERROR_FUNCTION_UNSUPPORTED || function != nullptr) return 11;
        g_runtime_gipa_before_create = g_runtime_enumerations_before_create = 0;  // the chain's own count starts here
    }
    // The loader's chain: one entry per layer, named after the layer that receives it and holding the functions of the
    // layer below it (the last entry: the runtime's). Each layer passes the entry after its own to the layer below.
    const auto entry = [](const char* name, PFN_xrGetInstanceProcAddr gipa, PFN_xrCreateApiLayerInstance create, XrApiLayerNextInfo* next) {
        XrApiLayerNextInfo e{XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO, XR_API_LAYER_NEXT_INFO_STRUCT_VERSION, sizeof(XrApiLayerNextInfo)};
        strcpy_s(e.layerName, name);
        e.nextGetInstanceProcAddr = gipa;
        e.nextCreateApiLayerInstance = create;
        e.next = next;
        return e;
    };
    XrApiLayerNextInfo quadEntry = entry(kQuad, RuntimeGetProc, RuntimeCreate, nullptr);
    XrApiLayerNextInfo betweenEntry = entry("XR_APILAYER_TEST_pass_through", QuadGetProc, QuadCreate, &quadEntry);
    XrApiLayerNextInfo opaqueEntry = entry("XR_APILAYER_TEST_opaque", RuntimeGetProc, RuntimeCreate, nullptr);
    XrApiLayerNextInfo pupilEntry = s.no_quad ? entry(kPupil, OpaqueGetProc, OpaqueCreate, &opaqueEntry)
                                  : s.between ? entry(kPupil, BetweenGetProc, BetweenCreate, &betweenEntry)
                                              : entry(kPupil, QuadGetProc, QuadCreate, &quadEntry);
    XrApiLayerNextInfo motionEntry = entry(kMotion, pupil.getInstanceProcAddr, pupil.createApiLayerInstance, &pupilEntry);
    XrApiLayerCreateInfo chain{XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO, XR_API_LAYER_CREATE_INFO_STRUCT_VERSION, sizeof(XrApiLayerCreateInfo)};
    chain.nextInfo = &motionEntry;
    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(info.applicationInfo.applicationName, "DCS");
    info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    const char* extensions[] = {kD3D11, "XR_VARJO_quad_views", "XR_VARJO_foveated_rendering", "XR_KHR_composition_layer_depth"};
    info.enabledExtensionCount = 4;
    info.enabledExtensionNames = extensions;
    XrResult result{};
    // The loader calls the top layer's xrCreateApiLayerInstance (the motion compensation stand-in) with the chain.
    const bool completed = Call(MotionCreate, &info, &chain, result);
    std::printf("%s: completed %d result %d fault op %llu addr 0x%llx; runtime creates %u (D3D11 %d, time ext %d) dummy %u refused %u chain errors %u\n",
                s.name, completed, result, static_cast<unsigned long long>(g_fault_op), static_cast<unsigned long long>(g_fault_addr),
                g_runtime_creates, g_runtime_d3d11, g_runtime_time_passed, g_runtime_dummy, g_runtime_refused, g_runtime_chain_errors);
    std::printf("%s: before Quad Views' instance creation: %u xrGetInstanceProcAddr into Quad Views, %u runtime xrGetInstanceProcAddr, "
                "%u runtime extension enumerations; Quad Views creates %u, eye gaze from above %u, duplicate extension at the runtime %d\n",
                s.name, g_quad_gipa_before_create, g_runtime_gipa_before_create, g_runtime_enumerations_before_create, g_quad_creates,
                g_gaze_from_above, g_runtime_duplicate);
    if (expect_null_call) return !completed && g_fault_op == 8 && g_fault_addr == 0 ? 0 : 4;
    if (!completed) return 5;
    // Pupil shift's fix on its own: it asks nothing of the layer below before that layer's instance creation.
    if (g_quad_gipa_before_create != 0) return 10;
    // And nothing reaches the runtime's extension list through the chain before it (the call that hit address 0).
    if (g_runtime_enumerations_before_create != 0 || g_runtime_gipa_before_create != 0) return 12;
    // Quad Views has the gaze (its export) or asks for it itself (fixed focus): pupil shift never adds it above it,
    // and the runtime never gets an extension twice.
    if ((!s.no_quad && g_quad_creates == 0) || g_gaze_from_above != 0 || g_runtime_duplicate) return 13;
    // Without Quad Views the layer below could not say (it answered XR_ERROR_HANDLE_INVALID): asked, then tried.
    if (s.no_quad && (g_quad_creates != 0 || g_opaque_null_queries == 0)) return 15;
    if (g_runtime_creates == 0 || !g_runtime_d3d11 || g_runtime_chain_errors) return 6;
    // The head pose's time extension reaches the runtime when it offers it, and is dropped (not fatal) when it does not.
    const bool head_pose = std::strstr(s.ini, "Publish=1") != nullptr;
    if (head_pose && s.runtime_time && !g_runtime_time_passed) return 7;
    if (result != XR_ERROR_INITIALIZATION_FAILED) return 8;  // the runtime's own answer, passed up unchanged
    return 0;
}

bool Copy(const std::wstring& from, const std::wstring& folder, const wchar_t* name) {
    CreateDirectoryW(folder.c_str(), nullptr);
    return CopyFileW(from.c_str(), (folder + L"\\" + name).c_str(), FALSE) != 0;
}

constexpr DWORD kChildTimeoutMs = 60000;
constexpr UINT kChildTimedOut = 14;

int RunChild(const std::wstring& self, const std::wstring& pupil, const std::wstring& quad, const std::wstring& work, const Scenario& s,
             bool expect_null_call) {
    std::wstring dir = work + L"\\";
    for (const char* c = s.name; *c; ++c) dir += static_cast<wchar_t>(*c);
    if (expect_null_call) dir += L"_expect_null_call";
    std::error_code ignored;
    std::filesystem::create_directories(work, ignored);
    CreateDirectoryW(dir.c_str(), nullptr);
    if (!Copy(pupil, dir + L"\\pupil", L"XR_APILAYER_DCSVR_pupil_shift.dll") || !Copy(quad, dir + L"\\qv", L"XR_APILAYER_MBUCCHIA_quad_views_foveated.dll")) {
        std::printf("%s: cannot copy the DLLs into %ls\n", s.name, dir.c_str());
        return 1;
    }
    FILE* f{};
    if (_wfopen_s(&f, (dir + L"\\pupil\\PupilShift.ini").c_str(), L"wb") || !f) return 1;
    std::fputs(s.ini, f);
    std::fclose(f);
    std::wstring cmd = L"\"" + self + L"\" " + (expect_null_call ? L"--expect-null-call" : L"--child") + L" ";
    for (const char* c = s.name; *c; ++c) cmd += static_cast<wchar_t>(*c);
    cmd += L" \"" + dir + L"\"";
    // Quad Views writes its log under %LOCALAPPDATA%: the scenario's folder, not the user's.
    std::vector<wchar_t> env;
    wchar_t* const block = GetEnvironmentStringsW();
    for (const wchar_t* e = block; *e; e += wcslen(e) + 1)
        if (_wcsnicmp(e, L"LOCALAPPDATA=", 13) != 0) env.insert(env.end(), e, e + wcslen(e) + 1);
    FreeEnvironmentStringsW(block);
    const std::wstring local = L"LOCALAPPDATA=" + dir;
    env.insert(env.end(), local.c_str(), local.c_str() + local.size() + 1);
    env.push_back(0);
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT, env.data(), dir.c_str(), &si, &pi)) return 1;
    DWORD code = 1;
    if (WaitForSingleObject(pi.hProcess, kChildTimeoutMs) != WAIT_OBJECT_0) {
        // A hung child (a deadlock in a layer) must not outlive the test: end it, and fail the scenario.
        std::printf("%s: no answer in %lu s, child terminated\n", s.name, kChildTimeoutMs / 1000);
        TerminateProcess(pi.hProcess, kChildTimedOut);
        WaitForSingleObject(pi.hProcess, 5000);
        code = kChildTimedOut;
    } else {
        GetExitCodeProcess(pi.hProcess, &code);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    // Faults are the result here, not a dialog on the screen.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc == 4 && (wcscmp(argv[1], L"--child") == 0 || wcscmp(argv[1], L"--expect-null-call") == 0)) {
        for (const auto& s : kScenarios) {
            std::wstring name;
            for (const char* c = s.name; *c; ++c) name += static_cast<wchar_t>(*c);
            if (name == argv[2]) return Child(s, argv[3], wcscmp(argv[1], L"--expect-null-call") == 0);
        }
        return 9;
    }
    // layer_chain_test <pupil> <quad> <work> [--expect-null-call]: the last runs only the head pose scenario and passes when
    // it faults at address 0 (older DLLs).
    if (argc != 4 && argc != 5) {
        std::printf("usage: layer_chain_test <pupil shift dll> <quad views dll> <work dir> [--expect-null-call]\n");
        return 1;
    }
    if (GetFileAttributesW(argv[2]) == INVALID_FILE_ATTRIBUTES) {
        std::printf("SKIP: no Quad Views DLL at %ls (scripts/build-quadviews.ps1 builds it)\n", argv[2]);
        return 2;
    }
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (argc == 5 && wcscmp(argv[4], L"--expect-null-call") != 0) {
        std::printf("unknown option %ls (the only one: --expect-null-call)\n", argv[4]);
        return 1;
    }
    const bool expect_null_call = argc == 5;
    int failed = 0;
    for (const auto& s : kScenarios) {
        if (expect_null_call && std::strcmp(s.name, "head_pose_audio") != 0) continue;
        const int code = RunChild(self, argv[1], argv[2], argv[3], s, expect_null_call);
        std::printf("%s %s%s (exit %d)\n", code == 0 ? "PASS" : "FAIL", s.name, expect_null_call ? " faults at address 0" : "", code);
        failed += code != 0;
    }
    std::printf("%d failed\n", failed);
    return failed ? 1 : 0;
}
