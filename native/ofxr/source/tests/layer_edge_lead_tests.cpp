// OFXR loaded for "Fast head-turn compensation" with frame generation off (docs/EDGE_LEAD.md): the built layer over a fake runtime of its own,
// a D3D11 session as DCS has it, and the ini DCS Control writes then (enabled=0, d3d11_bridge=0, visibility_mask=0).
//   layer_edge_lead_tests <layer dll> off    the option off: the layer's frame hooks run, on the caller's thread, and views, spaces
//                                            and submitted layers are the runtime's and the application's, byte for byte
//   layer_edge_lead_tests <layer dll> on     the option on: the turn is what the block says and leads the head, for every caller and
//                                            space the same; 10,000 calls without a changed eye place; switched live, a recentre,
//                                            a second session
//   layer_edge_lead_tests <layer dll> log    calculate and log only: byte for byte the runtime's, no entry, but the log's lines
// The runtime's clock is the test's own: it only moves when the test moves it, so nothing here depends on the PC's speed.
#include <windows.h>

#include "edge_lead_runtime.hpp"

namespace {
// DCS as far as this option is concerned: one session, its spaces, and a frame every two refreshes.
struct App {
    ComPtr<ID3D11Device> device;
    std::wstring suffix{L"_layer_edge_lead_" + std::to_wstring(GetCurrentProcessId())};
    Layer layer;
    XrSession session{};
    // VIEW spaces as an eye tracker's or a panel's layer may make them: straight, and with an offset of its own.
    XrSpace local{}, stage{}, view{}, off_view{};
    const Pose off{degrees_about(10.0, -20.0, 5.0), {0.05, 0.1, -0.2}};
    PFN_xrLocateSpace locate_space{};
    PFN_xrLocateViews locate_views{};
    PFN_xrCreateReferenceSpace create_reference_space{};
    PFN_xrWaitFrame wait{};
    PFN_xrBeginFrame begin{};
    PFN_xrEndFrame end{};
    PFN_xrPollEvent poll{};
    XrTime told{};

    App(const char* dll, const std::string& ini, bool logging = false) {
        require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr)),
                "a D3D11 device on WARP");
        g_runtime.thread = GetCurrentThreadId();
        SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", suffix.c_str());
        layer.logging = logging;
        layer.load(dll, ini);
        locate_space = layer.function<PFN_xrLocateSpace>("xrLocateSpace");
        locate_views = layer.function<PFN_xrLocateViews>("xrLocateViews");
        create_reference_space = layer.function<PFN_xrCreateReferenceSpace>("xrCreateReferenceSpace");
        wait = layer.function<PFN_xrWaitFrame>("xrWaitFrame");
        begin = layer.function<PFN_xrBeginFrame>("xrBeginFrame");
        end = layer.function<PFN_xrEndFrame>("xrEndFrame");
        poll = layer.function<PFN_xrPollEvent>("xrPollEvent");
        open();
    }
    void open() {
        XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
        binding.device = device.Get();
        XrSessionCreateInfo info{XR_TYPE_SESSION_CREATE_INFO};
        info.next = &binding;
        info.systemId = 1;
        require(XR_SUCCEEDED(layer.function<PFN_xrCreateSession>("xrCreateSession")(layer.instance, &info, &session)), "create the session");
        XrSessionBeginInfo begin_info{XR_TYPE_SESSION_BEGIN_INFO};
        begin_info.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        require(XR_SUCCEEDED(layer.function<PFN_xrBeginSession>("xrBeginSession")(session, &begin_info)), "begin the session");
        local = space(XR_REFERENCE_SPACE_TYPE_LOCAL, {});
        stage = space(XR_REFERENCE_SPACE_TYPE_STAGE, {});
        view = space(XR_REFERENCE_SPACE_TYPE_VIEW, {});
        off_view = space(XR_REFERENCE_SPACE_TYPE_VIEW, off);
    }
    void close() {
        for (const XrSpace made : {local, stage, view, off_view}) {
            require(XR_SUCCEEDED(layer.function<PFN_xrDestroySpace>("xrDestroySpace")(made)), "destroy a space");
        }
        require(XR_SUCCEEDED(layer.function<PFN_xrEndSession>("xrEndSession")(session)) &&
                    XR_SUCCEEDED(layer.function<PFN_xrDestroySession>("xrDestroySession")(session)), "end the session");
    }
    void close_all() {
        close();
        require(XR_SUCCEEDED(layer.function<PFN_xrDestroyInstance>("xrDestroyInstance")(layer.instance)), "end");
        require(!g_runtime.other_thread, "every call on the application's thread");
        require(g_runtime.made.size() == 1, "the layer's own spaces are gone with the session");
    }
    [[nodiscard]] XrSpace space(XrReferenceSpaceType type, const Pose& offset) const {
        XrReferenceSpaceCreateInfo info{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        info.referenceSpaceType = type;
        info.poseInReferenceSpace = pose_of(offset);
        XrSpace out{};
        require(XR_SUCCEEDED(create_reference_space(session, &info, &out)), "a space");
        return out;
    }
    [[nodiscard]] std::array<XrView, 2> views(PFN_xrLocateViews from, XrSpace space, XrTime time) const {
        XrViewLocateInfo where{XR_TYPE_VIEW_LOCATE_INFO};
        where.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        where.displayTime = time;
        where.space = space;
        std::array<XrView, 2> out{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
        XrViewState state{XR_TYPE_VIEW_STATE};
        std::uint32_t count = 0;
        require(XR_SUCCEEDED(from(session, &where, &state, 2, &count, out.data())) && count == 2, "locate the views");
        return out;
    }
    static XrPosef place(PFN_xrLocateSpace from, XrSpace space, XrSpace base, XrTime time, XrSpaceVelocity* velocity = nullptr) {
        XrSpaceLocation out{XR_TYPE_SPACE_LOCATION, velocity};
        require(XR_SUCCEEDED(from(space, base, time, &out)), "locate a space");
        return out.pose;
    }
    void start_frame() {
        XrFrameState state{XR_TYPE_FRAME_STATE};
        require(XR_SUCCEEDED(wait(session, nullptr, &state)) && state.predictedDisplayTime == g_runtime.time, "the runtime's display time");
        require(XR_SUCCEEDED(begin(session, nullptr)), "begin");
        told = state.predictedDisplayTime;
    }
    // Two layers, as Quad Views sends them; they must reach the runtime as they are.
    void end_frame(const std::array<XrView, 2>& views) const {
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
        submit.displayTime = told;
        submit.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        submit.layerCount = 2;
        submit.layers = layers.data();
        require(XR_SUCCEEDED(end(session, &submit)), "end the frame");
        require(g_runtime.submitted_time == submit.displayTime && g_runtime.layers == std::vector(layers.begin(), layers.end()) &&
                    g_runtime.submitted.size() == sent.size() && std::memcmp(g_runtime.submitted.data(), sent.data(), sizeof(sent)) == 0,
                "the application's own layers reach the runtime, byte for byte");
    }
    // What a frame of DCS and of the layers above asks, against the runtime's own answers: the block says by how much each was
    // turned, and without an entry nothing was.
    struct Seen {
        std::array<XrView, 2> views;
        bool turned;
        dcsvr_edge_lead::Entry entry;
        int calls;
    };
    Seen last{}; // the frame before
    [[nodiscard]] Seen look(const dcsvr_edge_lead::Block* block) {
        const XrTime t = told;
        Seen seen{views(locate_views, local, t), false, {}, 0};
        seen.turned = dcsvr_edge_lead::find(block, t, seen.entry);
        const auto quat = [](const float q[4]) { return Quat{q[0], q[1], q[2], q[3]}; };
        const Quat turn = seen.turned ? quat(seen.entry.turn) : Quat{};
        const auto alike = [](const Pose& a, const Pose& b, const char* what) {
            require(degrees_between(a.q, b.q) < 1e-3 && length(a.p - b.p) < 5e-6, what);
        };
        if (last.turned) { // also when the option was switched off since: DCS may still draw that frame
            const Pose given = pose_of(views(runtime_locate_views, local, last.entry.displayTime)[0].pose);
            alike(pose_of(views(locate_views, local, last.entry.displayTime)[0].pose), {multiply(given.q, quat(last.entry.eyeTurn[0])), given.p},
                 "a time once answered keeps its turn");
        }
        for (const XrSpace space : {local, stage}) {
            const auto got = space == local ? seen.views : views(locate_views, space, t);
            const auto was = views(runtime_locate_views, space, t);
            for (std::uint32_t eye = 0; eye < 2; ++eye) {
                require(std::memcmp(&got[eye].pose.position, &was[eye].pose.position, sizeof(XrVector3f)) == 0, "an eye's place, bit for bit");
                require(std::memcmp(&got[eye].fov, &was[eye].fov, sizeof(XrFovf)) == 0, "the field of view");
                require(seen.turned || bytes_equal(got[eye].pose, was[eye].pose), "no entry: the runtime's views, byte for byte");
                if (seen.turned) {
                    const Pose given = pose_of(was[eye].pose);
                    alike(pose_of(got[eye].pose), {multiply(given.q, quat(seen.entry.eyeTurn[eye])), given.p}, "a view is given * eyeTurn");
                }
            }
        }
        const Pose drawn_head = place_of({Kind::view, {}}, t) * Pose{turn, {}};
        const Pose world = place_of(g_runtime.made.at(local), t);
        const auto check = [&](XrSpace space, XrSpace base, const Pose& wanted, const char* what) {
            const XrPosef got = place(locate_space, space, base, t), was = place(runtime_locate_space, space, base, t);
            if (seen.turned) {
                alike(pose_of(got), wanted, what);
            } else {
                require(bytes_equal(got, was), "no entry: the runtime's place, byte for byte");
            }
            return std::pair(got, was);
        };
        const auto [head, given_head] = check(view, local, inverse(world) * drawn_head, "VIEW in the world is the turned head");
        require(std::memcmp(&head.position, &given_head.position, sizeof(XrVector3f)) == 0, "the head's place, bit for bit");
        check(off_view, local, inverse(world) * drawn_head * off, "a VIEW space with an offset is fixed to the turned head");
        const Pose gaze = place_of(g_runtime.made.at(kGaze), t);
        check(kGaze, view, inverse(drawn_head) * gaze, "a gaze in VIEW is seen from the turned head");
        check(kGaze, off_view, inverse(drawn_head * off) * gaze, "a gaze in a VIEW space with an offset");
        check(local, view, inverse(drawn_head) * world, "the world in VIEW");
        require(bytes_equal(check(kGaze, local, inverse(world) * gaze, "a gaze in the world").first, place(runtime_locate_space, kGaze, local, t)),
                "nothing of the head in it: untouched");
        require(bytes_equal(place(locate_space, off_view, view, t), place(runtime_locate_space, off_view, view, t)), "VIEW in VIEW: untouched");
        XrSpaceVelocity velocity{XR_TYPE_SPACE_VELOCITY};
        static_cast<void>(place(locate_space, kGaze, view, t, &velocity));
        const Vec speed = rotate(conjugate(turn), {1.0, 2.0, 3.0});
        require(length(Vec{velocity.linearVelocity.x, velocity.linearVelocity.y, velocity.linearVelocity.z} - speed) < 1e-5, "a speed in VIEW turns too");
        const auto in_view = views(locate_views, view, t), in_view_was = views(runtime_locate_views, view, t);
        const auto past = views(locate_views, local, t - 150 * kMs), past_was = views(runtime_locate_views, local, t - 150 * kMs);
        for (std::uint32_t eye = 0; eye < 2; ++eye) {
            require(bytes_equal(in_view[eye].pose, in_view_was[eye].pose), "views in VIEW: untouched");
            require(bytes_equal(past[eye].pose, past_was[eye].pose), "a time that is over: untouched");
        }
        require(bytes_equal(views(locate_views, local, t), seen.views), "the same time, the same answer");
        seen.calls = 13;
        last = seen;
        return seen;
    }
};

// One frame at 45 fps: xrWaitFrame, everybody's questions, and the hand-over 14 ms later.
App::Seen frame(App& app, const dcsvr_edge_lead::Block* block, double* today = nullptr, double* with_turn = nullptr) {
    app.start_frame();
    g_runtime.clock += kMs / 2;
    const auto seen = app.look(block);
    const Quat given = place_of({Kind::view, {}}, app.told).q;
    g_runtime.clock += 14 * kMs - kMs / 2;
    app.end_frame(seen.views);
    const Quat now = head_at(g_runtime.clock).q;
    if (today != nullptr && seen.turned) {
        *today += degrees_between(given, now);
        *with_turn += degrees_between(multiply(given, {seen.entry.turn[0], seen.entry.turn[1], seen.entry.turn[2], seen.entry.turn[3]}), now);
    }
    g_runtime.clock += 2 * kPeriod - 14 * kMs;
    return seen;
}
// Frames until the layer's watcher has seen the new ini (it looks every 250 ms) and the wanted state is there.
template <class Until>
void frames_until(App& app, const dcsvr_edge_lead::Block* block, const char* what, Until&& until) {
    const ULONGLONG from = GetTickCount64();
    while (!until(frame(app, block))) {
        require(GetTickCount64() - from < 10'000, what);
        Sleep(1);
    }
}

void run_on(const char* dll) {
    App app(dll, "edge_lead=1\r\n");
    static_cast<void>(frame(app, nullptr));
    Reader reader(app.suffix);
    require(reader.block != nullptr && dcsvr_edge_lead::mode(reader.block) == dcsvr_edge_lead::modes::on, "the block is there and says on");
    require(reader.block->writerPid == GetCurrentProcessId(), "the block names its writer");
    int calls = 0, frames = 0, turned = 0;
    double today = 0.0, with_turn = 0.0;
    while (calls < 10'000) {
        const auto seen = frame(app, reader.block, &today, &with_turn);
        calls += seen.calls;
        ++frames;
        turned += seen.turned;
    }
    std::cout << calls << " calls in " << frames << " frames, " << turned << " turned: the head was " << today / turned << " degrees from the picture, now "
              << with_turn / turned << '\n';
    require(turned > frames / 2, "most frames of a head that looks around are turned");
    require(with_turn < 0.35 * today, "the forecast leads the head");

    // Off and on while it runs: a time once answered keeps its answer.
    app.layer.write_ini("");
    frames_until(app, reader.block, "switched off", [&](const App::Seen&) { return dcsvr_edge_lead::mode(reader.block) == dcsvr_edge_lead::modes::off; });
    for (int i = 0; i < 40; ++i) {
        require(!frame(app, reader.block).turned, "off: the runtime's views from the next display time on");
    }
    const Runtime before = g_runtime;
    app.start_frame();
    const auto views = app.views(app.locate_views, app.local, app.told);
    app.end_frame(views);
    require(g_runtime.views - before.views == 1 && g_runtime.spaces == before.spaces, "off: no question of the layer's own");
    app.layer.write_ini("edge_lead=1\r\nedge_rim=2\r\nedge_lead_light_ms=-5\r\n");
    frames_until(app, reader.block, "switched on again", [](const App::Seen& seen) { return seen.turned; });

    // A recentre with the head at rest: five degrees at once are no movement of the head.
    g_runtime.still_from = static_cast<double>(g_runtime.clock) * 1e-9;
    for (int i = 0; i < 20; ++i) {
        static_cast<void>(frame(app, reader.block));
    }
    g_runtime.world_moved_at = g_runtime.clock + 40 * kMs;
    g_recentre_event = true;
    XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
    require(app.poll(app.layer.instance, &event) == XR_SUCCESS && event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING, "the event passes");
    for (int i = 0; i < 20; ++i) {
        require(!frame(app, reader.block).turned, "a recentre turns nothing");
    }
    g_runtime.still_from = 1e30;

    // A second session begins with an empty block and learns again.
    app.close();
    app.last = {};
    dcsvr_edge_lead::Entry left{};
    require(dcsvr_edge_lead::mode(reader.block) == dcsvr_edge_lead::modes::off && !dcsvr_edge_lead::find(reader.block, app.told, left) &&
                reader.block->writeCount == 0, "the session is over: no entry is left");
    app.open();
    frames_until(app, reader.block, "a second session", [](const App::Seen& seen) { return seen.turned; });
    app.close_all();
}

void run_log(const char* dll) {
    App app(dll, "edge_lead=2\r\n", true);
    static_cast<void>(frame(app, nullptr));
    Reader reader(app.suffix);
    require(reader.block != nullptr && dcsvr_edge_lead::mode(reader.block) == dcsvr_edge_lead::modes::only_log, "the block says only log");
    for (int i = 0; i < 600; ++i) {
        require(!frame(app, reader.block).turned, "nothing is turned");
    }
    require(reader.block->writeCount == 0, "and no entry written");
    const std::filesystem::path root = app.layer.root;
    app.close_all();
    std::map<int, std::string> lines;
    for (const std::string& line : app.layer.log("edge_lead")) {
        const int result = std::atoi(line.c_str() + line.find(" result=") + 8);
        lines[result] = line;
        std::cout << line << '\n';
    }
    for (const int result : {1, 2, 3, 4, 5, 6, 7}) {
        require(lines.contains(result), "the log has edge_lead result=" + std::to_string(result));
    }
    require((half(lines[1], "a", 0) & 0xffffU) == 2 && half(lines[1], "c", 0) == 3, "result 1: only log, the runtime's clock, the block");
    require(half(lines[2], "a", 0) >= 600 && half(lines[2], "a", 1) > 300 && half(lines[2], "c", 0) < 20'000 && half(lines[2], "c", 1) < 100,
            "result 2: most display times would be turned, little noise, a runtime that does not predict");
    require(half(lines[3], "a", 0) > 500 && half(lines[3], "a", 1) == half(lines[3], "a", 0), "result 3: every lead right within 11 ms");
    require(half(lines[4], "a", 0) > 1800 && half(lines[4], "a", 1) == 0 && half(lines[4], "b", 0) > 0, "result 4: the questions and their time");
    require(half(lines[5], "a", 0) >= 2400 && half(lines[5], "a", 1) == 0 && half(lines[5], "b", 0) == 0 && half(lines[5], "b", 1) == 0,
            "result 5: every view came back as it was given");
    require(half(lines[7], "a", 1) > 1000 && half(lines[7], "b", 1) < half(lines[7], "a", 1) / 2, "result 7: the strip would be less than half");
}

void run_off(const char* dll) {
    App app(dll, "");
    require(app.layer.own(app.wait) && app.layer.own(app.begin) && app.layer.own(app.end), "enabled=0: the frame hooks are the layer's");
    require(g_runtime.extensions == std::vector<std::string>{app.layer.extension}, "the option off: the instance is the application's own");
    const Runtime before = g_runtime;
    constexpr int kFrames = 200;
    for (int i = 0; i < kFrames; ++i) {
        app.start_frame();
        const auto views = app.views(app.locate_views, app.local, app.told);
        const Runtime asked = g_runtime;
        const auto wanted = app.views(runtime_locate_views, app.local, app.told);
        const XrPosef head = App::place(app.locate_space, app.view, app.local, app.told), gaze = App::place(app.locate_space, kGaze, app.view, app.told);
        g_runtime.views = asked.views;
        require(bytes_equal(views, wanted), "the views are the runtime's, byte for byte");
        require(bytes_equal(head, pose_of(located(app.view, app.local, app.told))) && bytes_equal(gaze, pose_of(located(kGaze, app.view, app.told))),
                "the head and the gaze are the runtime's, byte for byte");
        app.end_frame(views);
        g_runtime.clock += 2 * kPeriod;
    }
    const auto per_frame = [&](int now, int was) { return static_cast<double>(now - was) / kFrames; };
    std::cout << "calls to the runtime per frame: wait " << per_frame(g_runtime.waits, before.waits) << ", begin " << per_frame(g_runtime.begins, before.begins)
              << ", locate views " << per_frame(g_runtime.views, before.views) << ", locate space " << per_frame(g_runtime.spaces, before.spaces)
              << ", end " << per_frame(g_runtime.ends, before.ends) << "; locate hooks are the layer's: views " << app.layer.own(app.locate_views) << ", space "
              << app.layer.own(app.locate_space) << '\n';
    require(g_runtime.waits - before.waits == kFrames && g_runtime.begins - before.begins == kFrames && g_runtime.ends - before.ends == kFrames &&
                g_runtime.views - before.views == kFrames && g_runtime.spaces - before.spaces == 2 * kFrames,
            "the option off: no call to the runtime the application did not make");
    require(OpenFileMappingW(FILE_MAP_READ, FALSE, (dcsvr_edge_lead::block_name + app.suffix).c_str()) == nullptr, "the option off: no shared memory");
    app.close_all();
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc == 3 ? argv[2] : "";
    void (*const run)(const char*) = mode == "off" ? run_off : mode == "on" ? run_on : mode == "log" ? run_log : nullptr;
    if (run == nullptr) {
        std::cerr << "layer_edge_lead_tests <layer dll> off|on|log\n";
        return 2;
    }
    try {
        run(argv[1]);
        std::cout << "passed\n";
        return 0;
    } catch (const std::exception&) {
        return 1;
    }
}
