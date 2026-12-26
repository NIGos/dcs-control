// Turbo mode of the built Quad Views DLL (patch 0053) between this program and a pretend runtime that keeps the rules of
// OpenXR's frames: xrWaitFrame returns once the frame before has begun and its turn has come (every refresh, or every
// second one), xrBeginFrame belongs to one xrWaitFrame, xrEndFrame to one xrBeginFrame, and two xrWaitFrame at once are
// noted. The application waits, begins and ends on one thread; waits for the next frame before it ends this one; or waits
// on a second thread, as DCS does. In every case all frames must end, no call may take long, the runtime's rules must
// hold, and the times Turbo makes up must be the runtime's own of that frame. Without Turbo every call goes to the runtime
// from the application's own thread. No frame may be one that SteamVR would lose, also after a frame that took several
// refreshes. When the headset software hangs in xrWaitFrame, the session must still come to its end, and the wait that
// comes back later must touch nothing. Each case has a process and a time limit of its own. They run in real time and
// mostly sleep; at high priority, so that a PC busy with other programs does not hold a call up.
// Usage: qv_turbo_test <layer.dll> <empty folder>           every case
//        qv_turbo_test <layer.dll> <folder> <case>          one of them
#include "../quadviews-locate/pretend_runtime.h"

#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

namespace {
    using Clock = std::chrono::steady_clock;
    constexpr int64_t Period = 25'000'000;   // ns
    constexpr XrTime FirstTime = 50'000'000'000;
    constexpr int Limit = 20'000, Long = 800;  // ms: a case, a call (Turbo's old freeze was a second)

    // ---- The runtime ------------------------------------------------------------------------------------------------
    struct Runtime {
        std::mutex mutex;
        std::condition_variable changed;
        const Clock::time_point start = Clock::now();
        bool running = false;
        int session = 0;                     // begun so far; a wait of an earlier one ends
        int64_t rate = 1, slot = 0;          // refreshes per frame, the last frame's refresh
        uint64_t waited = 0, begun = 0, ended = 0;
        int inside = 0;
        bool two = false;                    // two xrWaitFrame at once
        int wrong = 0;                       // calls out of order
        int lost = 0;                        // frames for a time before the runtime's own of the frame begun before: SteamVR's rule
        std::vector<XrTime> times;           // each frame's, as xrWaitFrame gave it
        std::vector<XrTime> submitted, meant;  // the time each ended frame was submitted for, and the runtime's
        std::vector<std::thread::id> waiters;
        std::string calls;
        bool hang = false;                   // the next xrWaitFrame does not return
        int hanging = 0, letGo = 0;          // so far, and those that may after all
    } g;
    XrResult XRAPI_CALL PacedBeginSession(XrSession, const XrSessionBeginInfo*) {
        std::lock_guard lock(g.mutex);
        g.running = true;
        g.session++;
        g.waited = g.begun = g.ended = 0;
        g.times.clear();
        return XR_SUCCESS;
    }
    void Stop() {
        std::lock_guard lock(g.mutex);
        g.running = false;
        g.changed.notify_all();
    }
    XrResult XRAPI_CALL PacedEndSession(XrSession) { return Stop(), XR_SUCCESS; }
    XrResult XRAPI_CALL PacedDestroySession(XrSession) { return Stop(), XR_SUCCESS; }
    XrResult XRAPI_CALL PacedWait(XrSession, const XrFrameWaitInfo*, XrFrameState* state) {
        std::unique_lock lock(g.mutex);
        if (g.hang) {
            g.hang = false;
            const int own = ++g.hanging;
            g.changed.wait(lock, [&] { return g.letGo >= own; });
            state->predictedDisplayTime = 7;
            state->predictedDisplayPeriod = 3;
            return XR_SUCCESS;
        }
        const int session = g.session;
        const auto over = [&] { return !g.running || g.session != session; };
        g.two = g.two || g.inside++ > 0;
        g.changed.wait(lock, [&] { return over() || g.waited == g.begun; });
        if (!over()) {
            g.slot = std::max(g.slot + g.rate, int64_t((Clock::now() - g.start).count() / Period) + 1);
            g.changed.wait_until(lock, g.start + std::chrono::nanoseconds(g.slot * Period), over);
        }
        g.inside--;
        if (over()) return XR_ERROR_SESSION_NOT_RUNNING;
        g.waited++;
        g.waiters.push_back(std::this_thread::get_id());
        g.calls += 'W';
        state->predictedDisplayTime = FirstTime + g.slot * Period;
        state->predictedDisplayPeriod = Period;
        state->shouldRender = XR_TRUE;
        g.times.push_back(state->predictedDisplayTime);
        return XR_SUCCESS;
    }
    XrResult XRAPI_CALL PacedBegin(XrSession, const XrFrameBeginInfo*) {
        std::lock_guard lock(g.mutex);
        if (!g.running) return XR_ERROR_SESSION_NOT_RUNNING;
        g.calls += 'B';
        if (g.begun == g.waited) return g.wrong++, XR_ERROR_CALL_ORDER_INVALID;
        g.begun++;
        g.changed.notify_all();
        return g.begun > g.ended + 1 ? XR_FRAME_DISCARDED : XR_SUCCESS;
    }
    XrResult XRAPI_CALL PacedEnd(XrSession, const XrFrameEndInfo* frame) {
        std::lock_guard lock(g.mutex);
        if (!g.running) return XR_ERROR_SESSION_NOT_RUNNING;
        g.calls += 'E';
        if (g.ended == g.begun) return g.wrong++, XR_ERROR_CALL_ORDER_INVALID;
        g.ended = g.begun;
        g.submitted.push_back(frame->displayTime);
        g.meant.push_back(g.times[size_t(g.begun) - 1]);
        if (g.begun > 1 && frame->displayTime < g.times[size_t(g.begun) - 2]) g.lost++;
        return XR_SUCCESS;
    }

    // ---- The application --------------------------------------------------------------------------------------------
    PFN_xrWaitFrame g_wait;
    PFN_xrBeginFrame g_begin;
    PFN_xrEndFrame g_end;
    XrSession g_session = XR_NULL_HANDLE;
    std::atomic<const char*> g_doing{"starting"};
    std::atomic<int64_t> g_longest{0};
    std::atomic<int> g_refused{0};
    std::mutex g_idsMutex;
    std::set<std::thread::id> g_ids;  // the application's own threads
    template <typename Call> void Timed(const char* name, Call call) {
        {
            std::lock_guard lock(g_idsMutex);
            g_ids.insert(std::this_thread::get_id());
        }
        g_doing = name;
        const auto start = Clock::now();
        if (XR_FAILED(call())) g_refused++;
        const int64_t took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
        int64_t longest = g_longest;
        while (took > longest && !g_longest.compare_exchange_weak(longest, took)) {}
    }
    XrFrameState Wait() {
        XrFrameState state{XR_TYPE_FRAME_STATE};
        Timed("xrWaitFrame", [&] { return g_wait(g_session, nullptr, &state); });
        return state;
    }
    void Begin() {
        Timed("xrBeginFrame", [] { return g_begin(g_session, nullptr); });
    }
    void End(const XrFrameState& state) {
        const XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO, nullptr, state.predictedDisplayTime, XR_ENVIRONMENT_BLEND_MODE_OPAQUE, 0, nullptr};
        Timed("xrEndFrame", [&] { return g_end(g_session, &end); });
    }
    int g_late = -1;  // the frame that takes several refreshes
    int g_back = -1;  // the one during which the xrWaitFrame that hung comes back
    void LetGo() {
        std::lock_guard lock(g.mutex);
        g.letGo = g.hanging;
        g.changed.notify_all();
    }
    void Draw(int frame) {
        if (frame == g_back) LetGo();
        std::this_thread::sleep_for(std::chrono::milliseconds(frame == g_late ? 110 : 5));
    }

    enum class App {
        Single,  // waits, begins and ends one frame after the other
        Early,   // waits for the next frame before it ends this one
        Second,  // the same with the waits on a second thread, each once the frame before has begun
        Ahead,   // the second thread waits on as soon as it may, up to two frames ahead
    };
    void Play(App app, int frames) {
        if (app == App::Single) {
            for (int i = 0; i < frames; i++) {
                const XrFrameState state = Wait();
                Begin();
                Draw(i);
                End(state);
            }
            return;
        }
        if (app == App::Early) {
            XrFrameState state = Wait();
            for (int i = 0; i < frames; i++) {
                Begin();
                Draw(i);
                const XrFrameState next = i + 1 < frames ? Wait() : state;
                End(state);
                state = next;
            }
            return;
        }
        std::mutex mutex;
        std::condition_variable changed;
        std::deque<XrFrameState> ready;
        int begun = 0;
        std::thread second([&] {
            for (int i = 0; i < frames; i++) {
                {
                    std::unique_lock lock(mutex);
                    changed.wait(lock, [&] { return app == App::Ahead ? ready.size() < 2 : begun == i; });
                }
                const XrFrameState state = Wait();
                std::lock_guard lock(mutex);
                ready.push_back(state);
                changed.notify_all();
            }
        });
        for (int i = 0; i < frames; i++) {
            XrFrameState state;
            {
                std::unique_lock lock(mutex);
                changed.wait(lock, [&] { return !ready.empty(); });
                state = ready.front();
                ready.pop_front();
                changed.notify_all();
            }
            Begin();
            {
                std::lock_guard lock(mutex);
                begun++;
                changed.notify_all();
            }
            Draw(i);
            End(state);
        }
        second.join();
    }

    struct Case {
        const wchar_t* name;
        const char* what;
        bool turbo;
        App app;
        int rate;  // refreshes per frame
        enum { Frames, Late, Restart, NewSession, Lock, Swapchain, Quit, Hang } kind = Frames;
    };
    constexpr Case Cases[] = {
        {L"off", "Turbo off, one thread", false, App::Single, 1},
        {L"off-early", "Turbo off, waiting before the end", false, App::Early, 1},
        {L"off-second", "Turbo off, waiting on a second thread", false, App::Second, 1},
        {L"off-restart", "Turbo off, the session begun again", false, App::Single, 1, Case::Restart},
        {L"one", "Turbo, one thread", true, App::Single, 1},
        {L"one-half", "Turbo, one thread, half the refresh rate", true, App::Single, 2},
        {L"early", "Turbo, waiting before the end", true, App::Early, 1},
        {L"early-half", "Turbo, waiting before the end, half the refresh rate", true, App::Early, 2},
        {L"second", "Turbo, waiting on a second thread", true, App::Second, 1},
        {L"second-half", "Turbo, waiting on a second thread, half the refresh rate", true, App::Second, 2},
        {L"ahead", "Turbo, a second thread two frames ahead", true, App::Ahead, 1},
        {L"ahead-late", "Turbo, the same with one frame of 110 ms", true, App::Ahead, 1, Case::Late},
        {L"late", "Turbo, one thread with one frame of 110 ms", true, App::Single, 1, Case::Late},
        {L"restart", "Turbo, the session ended and begun again", true, App::Single, 1, Case::Restart},
        {L"restart-second", "Turbo, the same with a second thread", true, App::Second, 1, Case::Restart},
        {L"new-session", "Turbo, a new session", true, App::Second, 1, Case::NewSession},
        {L"lock", "Turbo, the second thread waits while the first ends its frame", true, App::Early, 1, Case::Lock},
        {L"swapchain", "Turbo, a swapchain destroyed while Turbo starts", true, App::Early, 1, Case::Swapchain},
        {L"quit", "Turbo, the session destroyed while Turbo starts", true, App::Early, 1, Case::Quit},
        {L"hang", "Turbo, the headset software hangs in its xrWaitFrame", true, App::Single, 1, Case::Hang},
    };

    int One(wchar_t** argv) {
        const Case* test = nullptr;
        for (const Case& c : Cases)
            if (!wcscmp(c.name, argv[3])) test = &c;
        Need(test, "a known case");
        std::thread([] {
            std::this_thread::sleep_for(std::chrono::milliseconds(Limit));
            printf("FAILED: stuck, last in %s\n", g_doing.load());
            fflush(stdout);
            TerminateProcess(GetCurrentProcess(), 1);
        }).detach();
        timeBeginPeriod(1);
        SetEnvironmentVariableW(L"LOCALAPPDATA", argv[2]);
        SetEnvironmentVariableW(L"DCSVR_QUAD_SETTINGS", (std::wstring(argv[2]) + L"\\settings.cfg").c_str());
        g_beginSession = PacedBeginSession;
        g_endSession = PacedEndSession;
        g_destroySession = PacedDestroySession;
        g_waitFrame = PacedWait;
        g_beginFrame = PacedBegin;
        g_endFrame = PacedEnd;
        g.rate = test->rate;
        const Layer layer = StartLayer(argv[1]);
        GET(xrGetSystem);
        GET(xrCreateSession);
        GET(xrBeginSession);
        GET(xrEndSession);
        GET(xrDestroySession);
        GET(xrDestroySwapchain);
        GET(xrDestroyInstance);
        GET(xrEnumerateViewConfigurationViews);  // the layer resolves what the application asks for, and uses these itself
        GET(xrLocateViews);
        GET(xrWaitFrame);
        GET(xrBeginFrame);
        GET(xrEndFrame);
        g_wait = xrWaitFrame;
        g_begin = xrBeginFrame;
        g_end = xrEndFrame;
        XrSystemGetInfo systemInfo{XR_TYPE_SYSTEM_GET_INFO, nullptr, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
        XrSystemId system = 0;
        Need(xrGetSystem(layer.instance, &systemInfo, &system) == XR_SUCCESS, "xrGetSystem succeeds");
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Need(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, device.GetAddressOf(), nullptr, nullptr)),
             "a WARP device");
        XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR, nullptr, device.Get()};
        const XrSessionCreateInfo sessionInfo{XR_TYPE_SESSION_CREATE_INFO, &binding, 0, system};
        const XrSessionBeginInfo beginInfo{XR_TYPE_SESSION_BEGIN_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO};
        int frames = 0;
        std::string expected, calls;
        // One stretch of frames, from the session's begin; what the layer itself does in there is not looked at.
        const auto play = [&](int count) {
            Timed("xrBeginSession", [&] { return xrBeginSession(g_session, &beginInfo); });
            {
                std::lock_guard lock(g.mutex);
                g.wrong = g.lost = 0;
                g.waiters.clear();
                g.calls.clear();
                g.submitted.clear();
                g.meant.clear();
            }
            Play(test->app, count);
            frames += count;
            std::lock_guard lock(g.mutex);
            char text[300];
            const size_t ended = g.submitted.size();
            snprintf(text, sizeof(text), "%zu of %d frames ended, %d calls refused, %d out of order, two waits at once: %s", ended, count, g_refused.load(), g.wrong, g.two ? "yes" : "no");
            Check(ended == size_t(count) && g_refused == 0 && g.wrong == 0 && !g.two, text);
            snprintf(text, sizeof(text), "%d frames for a time before the one the runtime gave the frame before", g.lost);
            Check(g.lost == 0, text);
            size_t foreign = 0, right = 0, off = 0;
            for (const auto& id : g.waiters) foreign += !g_ids.count(id);
            for (size_t i = 0; i < ended; i++) {
                right += g.submitted[i] == g.meant[i];
                off += (g.submitted[i] - FirstTime) % Period != 0;
            }
            snprintf(text, sizeof(text), "%zu of %zu waits in the background; %zu of %zu frames for the runtime's time, %zu between two refreshes", foreign,
                     g.waiters.size(), right, ended, off);
            // Not in the cases about something else: after a late frame the times made up are off for a while.
            const bool even = test->kind != Case::Late && test->kind != Case::Hang;
            Check(test->turbo ? foreign * 2 > g.waiters.size() && (!even || right * 3 >= ended * 2) : foreign == 0 && right == ended, text);
            if (!test->turbo && test->app == App::Single) {
                std::string plain;
                for (int i = 0; i < count; i++) plain += "WBE";
                Check(g.calls == plain, "the application's calls and no others, in its order");
            }
        };
        // One frame whose end starts a wait that hangs; then the session goes, its swapchains first.
        const auto hang = [&] {
            const XrFrameState state = Wait();
            Begin();
            // The wait for this frame is in the background too: not that one, or its end would wait for it.
            for (bool back = false; !back; std::this_thread::sleep_for(std::chrono::milliseconds(1))) {
                std::lock_guard lock(g.mutex);
                g.hang = back = g.waited > g.begun;
            }
            End(state);
            const auto start = Clock::now();
            g_doing = "xrDestroySwapchain";
            for (uint64_t chain = 9; chain < 13; chain++) xrDestroySwapchain((XrSwapchain)chain);
            g_doing = "xrDestroySession";
            Check(xrDestroySession(g_session) == XR_SUCCESS, "the session is destroyed");
            const int64_t took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
            Check(took < 5000 + Long, "four swapchains and the session went in " + std::to_string(took) + " ms");
        };
        Timed("xrCreateSession", [&] { return xrCreateSession(layer.instance, &sessionInfo, &g_session); });
        switch (test->kind) {
        case Case::Late:
            g_late = 20;
            [[fallthrough]];
        case Case::Frames:
            play(40);
            break;
        case Case::Restart:
            play(12);
            Timed("xrEndSession", [&] { return xrEndSession(g_session); });
            play(12);
            break;
        case Case::NewSession:
            play(12);
            Timed("xrEndSession", [&] { return xrEndSession(g_session); });
            Timed("xrDestroySession", [&] { return xrDestroySession(g_session); });
            Timed("xrCreateSession", [&] { return xrCreateSession(layer.instance, &sessionInfo, &g_session); });
            play(12);
            break;
        case Case::Lock: {
            // The fourth wait, on the second thread, is called before the second frame ends and must not keep it from ending.
            Timed("xrBeginSession", [&] { return xrBeginSession(g_session, &beginInfo); });
            const XrFrameState first = Wait();
            Begin();
            const XrFrameState second = Wait();
            End(first);
            Begin();
            const XrFrameState third = Wait();
            XrFrameState fourth;
            std::thread other([&] { fourth = Wait(); });
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            End(second);
            Begin();
            End(third);
            other.join();
            Begin();
            End(fourth);
            std::lock_guard lock(g.mutex);
            Check(g.submitted.size() == 4 && g_refused == 0 && !g.two, "all four frames ended");
            break;
        }
        case Case::Swapchain:
        case Case::Quit: {
            // Three waits before the second frame begins: the runtime holds the third until it does.
            Timed("xrBeginSession", [&] { return xrBeginSession(g_session, &beginInfo); });
            const XrFrameState first = Wait();
            Begin();
            const XrFrameState second = Wait();
            End(first);
            const XrFrameState third = Wait();
            if (test->kind == Case::Quit) break;
            g_doing = "xrDestroySwapchain";
            xrDestroySwapchain((XrSwapchain)9);
            Begin();
            End(second);
            Begin();
            End(third);
            std::lock_guard lock(g.mutex);
            Check(g.submitted.size() == 3 && g_refused == 0 && !g.two, "all three frames ended");
            break;
        }
        case Case::Hang: {
            play(6);
            hang();
            // It comes back in the next session, with a time of its own.
            g_back = 5;
            Timed("xrCreateSession", [&] { return xrCreateSession(layer.instance, &sessionInfo, &g_session); });
            play(12);
            // And when the layer is gone.
            hang();
            Check(xrDestroyInstance(layer.instance) == XR_SUCCESS, "the instance is destroyed");
            FreeLibrary(GetModuleHandleW(argv[1]));
            LetGo();
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            Check(GetModuleHandleW(argv[1]) != nullptr, "the layer's DLL stays for the thread");
            Check(g_longest < Long, "the longest other call took " + std::to_string(g_longest) + " ms");
            printf("done\n");
            fflush(stdout);
            // The device the layer held goes with the process.
            TerminateProcess(GetCurrentProcess(), g_failed ? 1 : 0);
        }
        }
        Timed("xrDestroySession", [&] { return xrDestroySession(g_session); });
        Check(g_longest < Long, "the longest call took " + std::to_string(g_longest) + " ms");
        printf("done\n");
        return g_failed ? 1 : 0;
    }
} // namespace

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc == 4) return One(argv);
    Need(argc == 3, "usage: qv_turbo_test <layer.dll> <folder>");
    CreateDirectoryW(argv[2], nullptr);
    struct Run {
        const Case* test;
        std::wstring output;
        HANDLE process = nullptr;
    };
    std::vector<Run> runs;
    size_t finished = 0;
    const auto finish = [&] {
        Run& run = runs[finished++];
        DWORD code = 1;
        if (run.process) {
            if (WaitForSingleObject(run.process, 2 * Limit) == WAIT_OBJECT_0) GetExitCodeProcess(run.process, &code);
            else TerminateProcess(run.process, 1);
            CloseHandle(run.process);
        }
        std::stringstream out;
        out << std::ifstream(run.output.c_str()).rdbuf();
        Check(code == 0 && out.str().find("done") != std::string::npos, run.test->what);
        for (std::string line; std::getline(out, line);)
            if (line.rfind("done", 0)) printf("    %s\n", line.c_str());
    };
    for (const Case& test : Cases) {
        if (runs.size() - finished == 4) finish();
        const std::wstring own = std::wstring(argv[2]) + L"\\" + test.name;
        CreateDirectoryW(own.c_str(), nullptr);
        std::ofstream((own + L"\\settings.cfg").c_str(), std::ios::binary) << "turbo_mode=" << test.turbo << "\nforce_no_eye_tracking=1\n";
        Run run{&test, own + L"\\checks.txt"};
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        const HANDLE file = CreateFileW(run.output.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, 0, nullptr);
        Need(file != INVALID_HANDLE_VALUE, "a file for a case's checks");
        wchar_t self[MAX_PATH]{};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::wstring command = L"\"" + std::wstring(self) + L"\" \"" + argv[1] + L"\" \"" + own + L"\" " + test.name;
        STARTUPINFOW start{sizeof(start)};
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdOutput = start.hStdError = file;
        PROCESS_INFORMATION process{};
        if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | HIGH_PRIORITY_CLASS, nullptr, nullptr, &start, &process)) {
            CloseHandle(process.hThread);
            run.process = process.hProcess;
        }
        CloseHandle(file);
        runs.push_back(run);
    }
    while (finished < runs.size()) finish();
    printf(g_failed ? "qv_turbo_test: %d case(s) failed\n" : "qv_turbo_test: all cases passed\n", g_failed);
    return g_failed ? 1 : 0;
}
