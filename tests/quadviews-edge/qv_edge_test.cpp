// "Fast head-turn compensation" (docs/EDGE_LEAD.md) as the built Quad Views DLL sees it: a pretend OFXR below it turns the views and VIEW to
// where the head will point, and the same looks around are flown with and without it (no loader, no headset, a WARP device).
//
//   The gaze the filter gets (DcsVr_QuadViewsGaze) is the same, to 0.001 degrees, and so is every eye jump it sees: a turn
//   that changes from frame to frame is no movement of the eye. A tracker's repeated sample stays a repeated one.
//   The focus lies on the same point of the world, to 0.02 degrees, in the turned view DCS draws.
//   A lost gaze starts on its way from that point and ends at the fixed focus, without a step.
//   With the block there and the option off, every view is the same to the byte.
//
// Usage: qv_edge_test <layer.dll> <empty folder>                 everything, each run in a process of its own
//        qv_edge_test <layer.dll> <folder> <layout> <off|idle|on>    one of them, its frames written to <folder>\frames.bin
#include "../quadviews-locate/pretend_runtime.h"
#include "../edge-lead/looks.h"

#include <fstream>
#include <iterator>

namespace {
    using dcsvr_edge_lead::Entry;
    using namespace edge_looks;
    const XrSpace EyeSpace = (XrSpace)6;

    Quat Of(const XrQuaternionf& q) { return FromFloats(&q.x); }

    // ---- The pretend runtime with an eye tracker, and OFXR below Quad Views -----------------------------------------
    std::vector<Moment> g_looks;
    enum class Arm { Off, Idle, On } g_arm = Arm::Off;
    dcsvr_edge_lead::Mapping g_block;
    size_t At(XrTime time) { return size_t(std::clamp<XrTime>((time + Step / 2) / Step, 0, Frames - 1)); }
    // What OFXR did to a display time: false, nothing.
    bool Turned(XrTime time, Entry& entry) {
        if (g_arm != Arm::On || time % Step != 0) return false;
        const Moment& m = g_looks[At(time)];
        if (m.degrees == 0) return false;
        if (dcsvr_edge_lead::find(g_block.get(), time, entry)) return true;
        const Quat inHead[2]{Of(g_eyes.inHead[0].orientation), Of(g_eyes.inHead[1].orientation)};
        entry = EntryOf(m, time, inHead);
        dcsvr_edge_lead::publish(g_block.get(), entry);
        return true;
    }
    XrResult XRAPI_CALL LocateTurnedViews(XrSession session, const XrViewLocateInfo* info, XrViewState* state, uint32_t capacity, uint32_t* count, XrView* views) {
        memcpy(&g_head.orientation, g_looks[At(info->displayTime)].head, sizeof(XrQuaternionf));
        const XrResult result = LocateViews(session, info, state, capacity, count, views);
        Entry entry;
        if (info->space != HeadSpace && Turned(info->displayTime, entry))
            for (uint32_t e = 0; e < 2 && e < capacity; e++) {
                float q[4];
                memcpy(q, &views[e].pose.orientation, sizeof(q));
                dcsvr_edge_lead::detail::multiply(q, entry.eyeTurn[e], q);
                memcpy(&views[e].pose.orientation, q, sizeof(q));
            }
        return result;
    }
    XrResult XRAPI_CALL LocateGaze(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation* location) {
        if (space != EyeSpace || base != HeadSpace) return XR_ERROR_HANDLE_INVALID;
        const Moment& m = g_looks[At(time)];
        location->locationFlags = m.gazeValid ? XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT |
                                                    XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT
                                              : 0;
        memcpy(&location->pose.orientation, m.gaze, sizeof(m.gaze));
        location->pose.position = {0.003f, -0.002f, 0.001f};
        Entry entry;
        if (Turned(time, entry)) {
            float back[4], q[4], p[3];
            dcsvr_edge_lead::detail::inverse(entry.turn, back);
            memcpy(q, &location->pose.orientation, sizeof(q));
            memcpy(p, &location->pose.position, sizeof(p));
            dcsvr_edge_lead::detail::multiply(back, q, q);
            dcsvr_edge_lead::detail::rotate(back, p);
            memcpy(&location->pose.orientation, q, sizeof(q));
            memcpy(&location->pose.position, p, sizeof(p));
        }
        return XR_SUCCESS;
    }
    PFN_xrVoidFunction MoreFunctions(const char* name) {
#define FN(n, f) \
    if (!strcmp(name, n)) return reinterpret_cast<PFN_xrVoidFunction>(f);
        FN("xrLocateViews", LocateTurnedViews)
        FN("xrLocateSpace", LocateGaze)
        FN("xrCreateActionSet", (+[](XrInstance, const XrActionSetCreateInfo*, XrActionSet* set) -> XrResult { return *set = (XrActionSet)7, XR_SUCCESS; }))
        FN("xrCreateAction", (+[](XrActionSet, const XrActionCreateInfo*, XrAction* action) -> XrResult { return *action = (XrAction)8, XR_SUCCESS; }))
        FN("xrCreateActionSpace", (+[](XrSession, const XrActionSpaceCreateInfo*, XrSpace* space) -> XrResult { return *space = EyeSpace, XR_SUCCESS; }))
        FN("xrGetActionStatePose", (+[](XrSession, const XrActionStateGetInfo*, XrActionStatePose* state) -> XrResult { return state->isActive = XR_TRUE, XR_SUCCESS; }))
#undef FN
        return nullptr;
    }

    // ---- One run ----------------------------------------------------------------------------------------------------
    struct Frame {
        uint32_t flags;
        float gaze[2][3];
        XrView view[4];  // next is 0
    };
    // As the app writes it with eye tracking and every part of the filter on, but one size of the focus: the size would
    // hide a wrong place.
    constexpr const char* Settings =
        "focus_multiplier=1.1\nperipheral_multiplier=0.32\nhorizontal_fixed_section=0.4\nvertical_fixed_section=0.36\n"
        "horizontal_focus_section=0.3\nvertical_focus_section=0.26\nhorizontal_focus_widening_multiplier=0\n"
        "vertical_focus_widening_multiplier=0\nturbo_mode=0\ndcsvr_saccade_widening=1\ndcsvr_saccade_tail=1\ndcsvr_saccade_lead_ms=55\n"
        "dcsvr_gaze_deadzone=0.5\ndcsvr_gaze_glide_ms=40\ndcsvr_lost_ease_ms=300\ndcsvr_focus_distance=1\n";

    int One(wchar_t** argv) {
        const std::wstring folder = argv[2], settings = folder + L"\\settings.cfg";
        const auto layout = std::find_if(std::begin(layouts::All), std::end(layouts::All), [&](const auto& l) { return !wcscmp(l.name, argv[3]); });
        Need(layout != std::end(layouts::All), "a known layout");
        g_arm = !wcscmp(argv[4], L"on") ? Arm::On : !wcscmp(argv[4], L"idle") ? Arm::Idle : Arm::Off;
        std::ofstream(settings.c_str(), std::ios::binary) << Settings;
        // The layer's log, settings and shared memory: this run's own.
        const std::wstring suffix = L"_qv_edge_" + std::to_wstring(GetCurrentProcessId());
        SetEnvironmentVariableW(L"LOCALAPPDATA", folder.c_str());
        SetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", settings.c_str());
        SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", suffix.c_str());
        SetEyes(*layout, layout->pixels);
        g_looks = Looks();
        g_moreExtension = XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME;
        g_moreFunctions = MoreFunctions;
        const Layer layer = StartLayer(argv[1]);
        if (g_arm != Arm::Off) {
            Need(g_block.open(suffix.c_str()), "the block of the turns");
            dcsvr_edge_lead::start_session(g_block.get(), GetCurrentProcessId(), g_arm == Arm::On ? dcsvr_edge_lead::modes::on : dcsvr_edge_lead::modes::off);
        }
        GET(xrGetSystem);
        GET(xrEnumerateViewConfigurationViews);  // the layer calls the ones the application asks for
        GET(xrCreateSession);
        GET(xrBeginSession);
        GET(xrLocateViews);
        GET(xrLocateSpace);
        GET(xrDestroySession);
        XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO, nullptr, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
        XrSystemId system = 0;
        Need(xrGetSystem(layer.instance, &systemInfo, &system) == XR_SUCCESS, "xrGetSystem succeeds");
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Need(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, device.GetAddressOf(), nullptr, nullptr)),
             "a WARP device");
        XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR, nullptr, device.Get()};
        XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO, &binding, 0, system};
        XrSession session = XR_NULL_HANDLE;
        Need(xrCreateSession(layer.instance, &sessionInfo, &session) == XR_SUCCESS, "the session is created");
        XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO};
        Need(xrBeginSession(session, &begin) == XR_SUCCESS, "the quad views session begins");
        const auto exported = reinterpret_cast<uint32_t (*)(int64_t, float*, float*)>(GetProcAddress(GetModuleHandleW(argv[1]), "DcsVr_QuadViewsGaze"));
        Need(exported, "the gaze export");

        std::vector<Frame> frames(Frames);
        for (int i = 1; i < Frames; i++) {
            if (i == LostFrom) Sleep(650);  // Quad Views keeps the last gaze for 600 ms of the clock
            const XrTime time = i * Step;
            Frame& f = frames[i];
            for (XrView& v : f.view) v = {XR_TYPE_VIEW};
            XrViewLocateInfo info{XR_TYPE_VIEW_LOCATE_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO, time, BaseSpace};
            XrViewState state{XR_TYPE_VIEW_STATE};
            uint32_t count = 0;
            Need(xrLocateViews(session, &info, &state, 4, &count, f.view) == XR_SUCCESS && count == 4, "four views located");
            f.flags = exported(time, f.gaze[0], f.gaze[1]);
        }
        xrDestroySession(session);
        std::ofstream((folder + L"\\frames.bin").c_str(), std::ios::binary).write(reinterpret_cast<const char*>(frames.data()), frames.size() * sizeof(Frame));
        printf("done\n");
        return g_failed ? 1 : 0;
    }

    std::vector<Frame> Run(wchar_t** argv, const wchar_t* layout, const wchar_t* arm) {
        const std::wstring own = std::wstring(argv[2]) + L"\\" + layout + L"-" + arm;
        CreateDirectoryW(own.c_str(), nullptr);
        DeleteFileW((own + L"\\frames.bin").c_str());
        wchar_t self[MAX_PATH]{};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::wstring command = L"\"" + std::wstring(self) + L"\" \"" + argv[1] + L"\" \"" + own + L"\" " + layout + L" " + arm;
        STARTUPINFOW start{sizeof(start)};
        PROCESS_INFORMATION process{};
        Need(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process), "a run starts");
        CloseHandle(process.hThread);
        DWORD code = 1;
        if (WaitForSingleObject(process.hProcess, 120'000) == WAIT_OBJECT_0) GetExitCodeProcess(process.hProcess, &code);
        else TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hProcess);
        std::ifstream file((own + L"\\frames.bin").c_str(), std::ios::binary);
        const std::string bytes(std::istreambuf_iterator<char>(file), {});
        Need(code == 0 && bytes.size() == Frames * sizeof(Frame), "a run flies all its frames");
        std::vector<Frame> frames(Frames);
        memcpy(frames.data(), bytes.data(), bytes.size());
        return frames;
    }

    // ---- What must be so ---------------------------------------------------------------------------------------------
    struct Box {
        double left, right, down, up;
    };
    Box Tangents(const XrFovf& f) {
        return {std::tan(double(f.angleLeft)), std::tan(double(f.angleRight)), std::tan(double(f.angleDown)), std::tan(double(f.angleUp))};
    }
    bool Same(const std::vector<Frame>& a, const std::vector<Frame>& b) {
        for (size_t i = 0; i < a.size(); i++) {
            if (a[i].flags != b[i].flags || memcmp(a[i].gaze, b[i].gaze, sizeof(a[i].gaze))) return false;
            for (int v = 0; v < 4; v++)
                if (memcmp(&a[i].view[v].pose, &b[i].view[v].pose, sizeof(XrPosef)) || memcmp(&a[i].view[v].fov, &b[i].view[v].fov, sizeof(XrFovf))) return false;
        }
        return true;
    }
    // The middle of a view, as a direction of the world.
    Dir Middle(const XrView& v) {
        const Box b = Tangents(v.fov);
        return Rotate(Of(v.pose.orientation), {(b.left + b.right) / 2, (b.down + b.up) / 2, -1});
    }
    // Quad Views cuts the focus at its eye's edge, and makes it wider for an eye jump: then its middle is not the gaze.
    bool Whole(const Frame& f, int eye) {
        const Box all = Tangents(f.view[eye].fov), focus = Tangents(f.view[2 + eye].fov);
        return focus.left > all.left + 1e-3 && focus.right < all.right - 1e-3 && focus.down > all.down + 1e-3 && focus.up < all.up - 1e-3;
    }
    bool Plain(const Frame& f, int eye, double width, double height) {
        const Box focus = Tangents(f.view[2 + eye].fov);
        return Whole(f, eye) && std::fabs(focus.right - focus.left - width) < 2e-4 && std::fabs(focus.up - focus.down - height) < 2e-4;
    }

    void Compare(const std::string& name, const std::vector<Frame>& off, const std::vector<Frame>& on) {
        char text[300];
        const std::vector<Moment> looks = Looks();
        double input = 0, apart = 0, turned = 0;
        int jumps = 0, otherJumps = 0, otherValid = 0, compared = 0, focuses = 0, wider = 0, otherWider = 0;
        double width[2]{9, 9}, height[2]{9, 9};  // the plain focus: the smallest one that is not cut
        for (int e = 0; e < 2; e++)
            for (int i = 1; i < LostFrom; i++) {
                const Box b = Tangents(off[i].view[2 + e].fov);
                if (Whole(off[i], e)) width[e] = std::min(width[e], b.right - b.left), height[e] = std::min(height[e], b.up - b.down);
            }
        for (int i = 1; i < LostFrom; i++) {
            const Frame &a = off[i], &b = on[i];
            jumps += (a.flags & 4) != 0;
            otherJumps += (a.flags & 4) != (b.flags & 4);
            otherValid += (a.flags & 3) != (b.flags & 3);
            turned = std::max(turned, Between(Rotate(Of(a.view[0].pose.orientation), {0, 0, -1}), Rotate(Of(b.view[0].pose.orientation), {0, 0, -1})));
            for (int e = 0; e < 2; e++) {
                input = std::max(input, Between({a.gaze[e][0], a.gaze[e][1], a.gaze[e][2]}, {b.gaze[e][0], b.gaze[e][1], b.gaze[e][2]}));
                focuses++;
                const bool plainA = Plain(a, e, width[e], height[e]), plainB = Plain(b, e, width[e], height[e]);
                if (Whole(a, e) && Whole(b, e)) wider += !plainA, otherWider += plainA != plainB;
                if (!plainA || !plainB) continue;
                compared++;
                apart = std::max(apart, Between(Middle(a.view[2 + e]), Middle(b.view[2 + e])));
            }
        }
        Check(turned > 5, name + ": the views are turned by up to " + std::to_string(turned) + " degrees");
        snprintf(text, sizeof(text), "%s: the gaze the filter gets is the same to %.5f degrees (0.001 allowed)", name.c_str(), input);
        Check(input <= 0.001 && otherValid == 0, text);
        snprintf(text, sizeof(text), "%s: %d frames with an eye jump, %d decided otherwise; %d focuses made wider for one, %d otherwise", name.c_str(), jumps, otherJumps, wider, otherWider);
        Check(jumps > 40 && otherJumps == 0 && wider > 40 && otherWider == 0, text);
        snprintf(text, sizeof(text), "%s: %d of %d focuses compared, at most %.4f degrees from the same point of the world (0.02 allowed)", name.c_str(), compared, focuses, apart);
        Check(compared > focuses / 2 && apart <= 0.02, text);

        // The gaze lost for good, over 300 ms: from the point of the world it was on, to the fixed focus of the view.
        double start = 0, end = 0, step = 0;
        for (int e = 0; e < 2; e++) {
            start = std::max(start, Between(Middle(off[LostFrom].view[2 + e]), Middle(on[LostFrom].view[2 + e])));
            end = std::max(end, double(memcmp(&off[Frames - 1].view[2 + e].fov, &on[Frames - 1].view[2 + e].fov, sizeof(XrFovf)) != 0));
            for (int i = LostFrom + 1; i < Frames; i++) {
                // Across the view: how far the focus moves in a frame, more than without the turn.
                const auto across = [&](const std::vector<Frame>& f, int k) {
                    const Box b = Tangents(f[k].view[2 + e].fov);
                    return Dir{(b.left + b.right) / 2, (b.down + b.up) / 2, -1};
                };
                step = std::max(step, Between(across(on, i), across(on, i - 1)) - Between(across(off, i), across(off, i - 1)));
            }
        }
        snprintf(text, sizeof(text), "%s: a lost gaze leaves its point of the world (%.4f degrees off) and ends at the fixed focus, no step beyond %.2f degrees", name.c_str(), start, step);
        Check(start <= 0.05 && end == 0 && step < 2.5, text);
    }
} // namespace

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc == 5) return One(argv);
    Need(argc == 3, "usage: qv_edge_test <layer.dll> <folder>");
    CreateDirectoryW(argv[2], nullptr);
    for (const wchar_t* layout : {L"a", L"f-uneven"}) {  // even eyes, and views turned outward
        const std::string name = !wcscmp(layout, L"a") ? "even eyes" : "canted views";
        const std::vector<Frame> off = Run(argv, layout, L"off"), idle = Run(argv, layout, L"idle"), on = Run(argv, layout, L"on");
        Check(Same(off, idle), name + ": the option off, the block there: the same to the byte");
        Compare(name, off, on);
    }
    printf(g_failed ? "qv_edge_test: %d check(s) failed\n" : "qv_edge_test: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
