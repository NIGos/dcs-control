// The layer's file I/O off DCS's render thread (blind-spot audit 2026-11-29, B1): PupilShift.ini is checked and parsed
// on the layer's worker thread into one LoadedSettings, published, and swapped in by xrLocateViews at a frame boundary
// (SettingsWatcher::try_take never blocks and never touches the file); log lines are formatted with their time at the
// call site and written in call order by the worker (LogQueue). The same pattern as the Quad Views live reload
// (native/quadviews/dcsvr_live.h). Header-only so pupil_shift_tests can drive it with a fake file.
#pragma once
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <deque>
#include <functional>
#include <mutex>
#include <new>
#include <optional>
#include <share.h>
#include <string>
#include <utility>
#include <vector>

#include "predictive_depth.hpp"
#include "pupil_math.hpp"

namespace pupil_shift::io {

// One key: GetPrivateProfileStringW without the path (the layer's reader binds it; tests use a map).
using IniGet = std::function<void(const wchar_t* section, const wchar_t* key, const wchar_t* fallback, wchar_t* out, unsigned size)>;
// The same, and false when another program holds the file: Windows then gives every key as if it were not there.
using IniRead = std::function<bool(const wchar_t* section, const wchar_t* key, const wchar_t* fallback, wchar_t* out, unsigned size)>;
// The file's last write time; false when it cannot be read (missing): nothing is loaded then, as before.
using IniStat = std::function<bool(FILETIME& time)>;

inline bool read_ini_key(const wchar_t* path, const wchar_t* section, const wchar_t* key, const wchar_t* fallback, wchar_t* out, unsigned size) {
    SetLastError(ERROR_SUCCESS);
    GetPrivateProfileStringW(section, key, fallback, out, size, path);
    const DWORD error = GetLastError();  // a key that is not there: ERROR_FILE_NOT_FOUND
    return error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION && error != ERROR_ACCESS_DENIED;
}

inline float ini_float(const IniGet& get, const wchar_t* key, float fallback, const wchar_t* section = L"PupilShift") {
    wchar_t text[64]{};
    get(section, key, L"", text, 64);
    if (!text[0]) return fallback;
    wchar_t* end{};
    const float value = std::wcstof(text, &end);
    return end != text && std::isfinite(value) ? value : fallback;
}

// "virtual-key:modifiers"; ok false (the layer takes the key's default) for anything else.
struct KeySetting { int vk{}, mods{}; bool ok{}; };
inline KeySetting ini_hotkey(const IniGet& get, const wchar_t* section, const wchar_t* name = L"Toggle") {
    wchar_t text[32]{};
    get(section, name, L"", text, 32);
    int v{}, m{};
    if (!text[0] || swscanf_s(text, L"%d:%d", &v, &m) != 2 || v < 0 || v > 0xFE || m < 0 || m > 7) return {};
    return {v, m, true};
}

// Everything one read of PupilShift.ini sets, applied together on one frame (the layer's apply_settings_locked).
struct LoadedSettings {
    KeySetting pupil_key, depth_key, transition_key;
    Settings s;
    bool head_pose{};
    DepthBoostSettings d;
    bool pvr_wanted_setting{true};
    bool depth_trace{};
    float dual_camera_mm_per_s{20.0f};
    bool depth_legacy{};
    float min_agl_m{};
    predictive::Transition transition{predictive::Transition::gradual};
    predictive::Settings ps;
    // Read only at instance creation (the defaults are the file's without the keys): [PupilShift] OpenXrEyeGaze and
    // QuadViewsFixedFocus, [DlssPreset] IgnoreDriverPreset. [HeadPose] Publish (head_pose) also decides the time extension.
    bool open_xr_eye_gaze{true};
    bool quad_views_fixed_focus{};
    bool ignore_driver_preset{};
};

// The ranges are the app's; the layer clamps them again.
inline LoadedSettings parse_settings(const IniGet& get) {
    LoadedSettings L;
    L.pupil_key = ini_hotkey(get, L"PupilShift");
    L.depth_key = ini_hotkey(get, L"DepthBoost");
    L.transition_key = ini_hotkey(get, L"DepthBoost", L"TransitionToggle");
    Settings& s = L.s;
    s.enabled = ini_float(get, L"Enabled", 1) != 0;
    s.eye_radius = std::clamp(ini_float(get, L"EyeRadiusMm", 10.5f), 0.0f, 30.0f) / 1000.0f;
    s.virtual_image = std::clamp(ini_float(get, L"VirtualImageM", 1.5f), 0.2f, 100.0f);
    s.max_gaze_deg = std::clamp(ini_float(get, L"MaxGazeDeg", 35.0f), 0.0f, 60.0f);
    s.smooth_s = std::clamp(ini_float(get, L"SmoothMs", 250.0f), 0.0f, 1000.0f) / 1000.0f;
    const float ipd_mm = ini_float(get, L"Ipd", 0);
    s.ipd = ipd_mm >= 40 && ipd_mm <= 90 ? ipd_mm / 1000.0f : 0;
    s.simulate_x_deg = std::clamp(ini_float(get, L"SimulateGazeXDeg", 0), -60.0f, 60.0f);
    s.simulate_y_deg = std::clamp(ini_float(get, L"SimulateGazeYDeg", 0), -60.0f, 60.0f);
    s.simulate = ini_float(get, L"SimulateGaze", 0) != 0;
    s.publish_gaze = ini_float(get, L"PublishGaze", 0) != 0;
    L.head_pose = ini_float(get, L"Publish", 0, L"HeadPose") != 0;
    L.open_xr_eye_gaze = ini_float(get, L"OpenXrEyeGaze", 1) != 0;
    L.quad_views_fixed_focus = ini_float(get, L"QuadViewsFixedFocus", 0) != 0;
    L.ignore_driver_preset = ini_float(get, L"IgnoreDriverPreset", 0, L"DlssPreset") != 0;
    // [DepthBoost]: off unless Enabled=1.
    DepthBoostSettings& d = L.d;
    d.enabled = ini_float(get, L"Enabled", 0, L"DepthBoost") != 0;
    // Mode: realistic (default) or enhanced; each has its own curve and MaxScale range (pupil_math.hpp, DepthMode).
    wchar_t mode[32]{};
    get(L"DepthBoost", L"Mode", L"realistic", mode, 32);
    d.mode = _wcsicmp(mode, L"enhanced") == 0 ? DepthMode::enhanced : DepthMode::realistic;
    const DepthModeLimits limits = depth_mode_limits(d.mode);
    d.max_scale = std::clamp(ini_float(get, L"MaxScale", limits.max_default, L"DepthBoost"), limits.max_min, limits.max_max);
    d.far_start_m = std::clamp(ini_float(get, L"FarStartM", limits.far_start_m, L"DepthBoost"), 1.0f, 5000.0f);
    d.far_full_m = std::clamp(ini_float(get, L"FarFullM", limits.far_full_m, L"DepthBoost"), d.far_start_m * 1.1f, 20000.0f);
    L.pvr_wanted_setting = ini_float(get, L"PimaxPvrGaze", 1, L"DepthBoost") != 0;
    L.depth_trace = ini_float(get, L"Trace", 0, L"DepthBoost") != 0;
    d.near_m = std::clamp(ini_float(get, L"NearM", 1.5f, L"DepthBoost"), 0.5f, 5.0f);
    d.up_mm_per_s = std::clamp(ini_float(get, L"UpMmPerS", 5.0f, L"DepthBoost"), 0.5f, 20.0f);
    d.down_mm_per_s = std::clamp(ini_float(get, L"DownMmPerS", 40.0f, L"DepthBoost"), 5.0f, 100.0f);
    d.saccade_step_mm = std::clamp(ini_float(get, L"SaccadeStepMm", 4.0f, L"DepthBoost"), 0.0f, 10.0f);
    // Stepped (default): the scale changes in steps during saccades, at most DriftMmPerS while fixating
    // (DepthBoostController::step_stepped). Stepped=0 keeps the earlier ramps (UpMmPerS / DownMmPerS during fixations).
    d.stepped = ini_float(get, L"Stepped", 1, L"DepthBoost") != 0;
    d.fixation_drift_mm_per_s = std::clamp(ini_float(get, L"DriftMmPerS", 0.5f, L"DepthBoost"), 0.0f, 5.0f);
    d.step_down_mm = std::clamp(ini_float(get, L"StepDownMm", 8.0f, L"DepthBoost"), 0.0f, 40.0f);
    d.full_near_return = ini_float(get, L"FullNearReturn", 1, L"DepthBoost") != 0;
    // With the engine's dual camera acknowledged: the one world scale is approached at this rate, both ways.
    L.dual_camera_mm_per_s = std::clamp(ini_float(get, L"DualCameraMmPerS", 20.0f, L"DepthBoost"), 2.0f, 60.0f);
    L.depth_legacy = ini_float(get, L"Legacy", 0, L"DepthBoost") != 0;
    L.min_agl_m = std::clamp(ini_float(get, L"MinAglM", 0.0f, L"DepthBoost"), 0.0f, 3000.0f);
    d.near_return_mm_per_s = std::clamp(ini_float(get, L"NearReturnMmPerS", 80.0f, L"DepthBoost"), 5.0f, 400.0f);
    d.recover_ms = std::clamp(ini_float(get, L"RecoverMs", 800.0f, L"DepthBoost"), 200.0f, 3000.0f);
    d.hold_ms = std::clamp(ini_float(get, L"HoldMs", 500.0f, L"DepthBoost"), 0.0f, 2000.0f);
    // The transition (predictive_depth.hpp): gradual (default) or predictive.
    wchar_t transition[32]{};
    get(L"DepthBoost", L"Transition", L"gradual", transition, 32);
    L.transition = _wcsicmp(transition, L"predictive") == 0 ? predictive::Transition::predictive : predictive::Transition::gradual;
    predictive::Settings& ps = L.ps;
    ps.min_amplitude_deg = std::clamp(ini_float(get, L"PredictMinDeg", 8.0f, L"DepthBoost"), 3.0f, 30.0f);
    ps.max_step_mm = std::clamp(ini_float(get, L"PredictMaxStepMm", 12.0f, L"DepthBoost"), 0.0f, 20.0f);
    ps.disparity_deg = std::clamp(ini_float(get, L"PredictDisparityDeg", 0.4f, L"DepthBoost"), 0.05f, 2.0f);
    ps.lead_frames = std::clamp(ini_float(get, L"PredictLeadFrames", 0.5f, L"DepthBoost"), 0.0f, 3.0f);
    ps.poll_hz = static_cast<unsigned>(std::clamp(ini_float(get, L"PredictPollHz", 500.0f, L"DepthBoost"), 100.0f, 1000.0f));
    return L;
}

// When a frame asks the I/O worker to check PupilShift.ini: once per interval of the clock (0.5 s), whatever the frame
// rate. Every 90th xrLocateViews, as before, was 2 s and more at 2X frame generation (live 2026-11-29: a Depth boost
// change took 1.6-2.8 s to arrive). The first call after a reset only starts the clock. The frame thread asks; the check
// itself stays on the worker.
class CheckSchedule {
public:
    static constexpr std::int64_t kIntervalNs = 500'000'000;
    bool due(std::int64_t now_ns) {
        if (!started_) {
            started_ = true;
            next_ = now_ns + kIntervalNs;
            return false;
        }
        if (now_ns < next_) return false;
        next_ = now_ns + kIntervalNs;
        return true;
    }
    void reset() { started_ = false; next_ = 0; }

private:
    bool started_{};
    std::int64_t next_{};
};

// The file check and the parse run on the worker (check); the frame thread only takes a finished result (try_take).
class SettingsWatcher {
public:
    SettingsWatcher(IniStat stat, IniRead read) : stat_(std::move(stat)), read_(std::move(read)) {}

    // Worker: when the file's write time changed since the last read, parses it and publishes the result for the next
    // frame (a result the frame thread has not taken yet is replaced: the newest file wins). True when published. A file
    // another program holds is read again at the next check; the settings in use stay until then.
    bool check() {
        std::lock_guard lock(check_mutex_);
        return check_locked();
    }

    // The frame thread's check, without a worker (it could not start): the same, but never waits. A worker stuck in a
    // file call holds check_mutex_ (review of the 0.7.3 candidate, layers finding 5): the frame skips the check then
    // and asks again 0.5 s later (CheckSchedule). False when nothing was published or the lock was held.
    bool try_check() {
        std::unique_lock lock(check_mutex_, std::try_to_lock);
        if (!lock.owns_lock()) return false;
        return check_locked();
    }

    // Instance creation (not a frame): reads the file now, whatever its time; a result still pending is dropped (this
    // one is newer). A file another program holds is tried for up to a second. Empty when the file cannot be read.
    static constexpr int kHeldTries = 20;
    static constexpr DWORD kHeldWaitMs = 50;
    std::optional<LoadedSettings> load_now() {
        std::lock_guard lock(check_mutex_);
        for (int held = 0;; ++held) {
            FILETIME t{};
            if (!stat_(t)) return std::nullopt;
            time_ = t;
            have_time_ = true;
            {
                std::lock_guard pending(pending_mutex_);
                pending_.reset();
                has_pending_.store(false, std::memory_order_release);
            }
            std::optional<LoadedSettings> parsed = parse_stable();
            if (parsed || held == kHeldTries) return parsed;
            Sleep(kHeldWaitMs);
        }
    }

    // The frame thread: the settings the worker published, if any; never waits (a worker busy publishing is taken on
    // the next frame) and never reads the file.
    bool try_take(LoadedSettings& out) {
        if (!has_pending_.load(std::memory_order_acquire)) return false;
        std::unique_lock pending(pending_mutex_, std::try_to_lock);
        if (!pending.owns_lock() || !pending_) return false;
        out = std::move(*pending_);
        pending_.reset();
        has_pending_.store(false, std::memory_order_release);
        return true;
    }

    bool pending() const { return has_pending_.load(std::memory_order_acquire); }
    unsigned published() const { return published_.load(std::memory_order_relaxed); }

private:
    // Each key is its own file read: a file replaced during the parse (the app's atomic write) would mix two versions in
    // one result. The write time (time_, just taken) is checked again after the parse; when it moved, the newer file is
    // parsed again (at most 3 parses; the next check catches anything later). Empty when another program held the file
    // at any key: its time is forgotten, so the next check reads it again.
    std::optional<LoadedSettings> parse_stable() {
        std::optional<LoadedSettings> parsed = parse_whole();
        for (int retry = 0; parsed && retry < 2; ++retry) {
            FILETIME after{};
            if (!stat_(after) || CompareFileTime(&after, &time_) == 0) break;
            time_ = after;
            parsed = parse_whole();
        }
        if (!parsed) have_time_ = false;
        return parsed;
    }

    std::optional<LoadedSettings> parse_whole() {
        bool whole = true;
        LoadedSettings parsed = parse_settings([&](const wchar_t* section, const wchar_t* key, const wchar_t* fallback, wchar_t* out, unsigned size) {
            whole = whole && read_(section, key, fallback, out, size);
        });
        return whole ? std::optional(std::move(parsed)) : std::nullopt;
    }

    bool check_locked() {
        FILETIME t{};
        if (!stat_(t)) return false;
        if (have_time_ && CompareFileTime(&t, &time_) == 0) return false;
        time_ = t;
        have_time_ = true;
        std::optional<LoadedSettings> parsed = parse_stable();
        if (!parsed) return false;
        {
            std::lock_guard pending(pending_mutex_);
            pending_ = std::move(parsed);
            has_pending_.store(true, std::memory_order_release);
        }
        published_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    IniStat stat_;
    IniRead read_;
    std::mutex check_mutex_;
    FILETIME time_{};
    bool have_time_{};
    std::mutex pending_mutex_;
    std::optional<LoadedSettings> pending_;
    std::atomic<bool> has_pending_{};
    std::atomic<unsigned> published_{};
};

// Log lines in call order: push (any thread, the time already in the line) appends under a short lock; write drains
// everything queued so far into the file and flushes once. Writes are serialised, so two drains never reorder lines.
class LogQueue {
public:
    void push(std::string line) {
        std::lock_guard lock(queue_mutex_);
        queue_.push_back(std::move(line));
    }
    // Returns the number of lines written (0 without a file: they are dropped, as log() did without one).
    std::size_t write(FILE* file) {
        std::lock_guard write_lock(write_mutex_);
        return write_locked(file);
    }
    // The same, waiting at most <wait> for a write under way (a normal one takes microseconds); false (nothing written)
    // when it is still under way then (a writer stuck in a file call): that writer, or the worker as it ends, writes
    // what is queued. For the last xrDestroyInstance, which must not wait on a stuck worker (layers finding 4).
    bool try_write(FILE* file, std::chrono::milliseconds wait = std::chrono::milliseconds(0)) {
        std::unique_lock write_lock(write_mutex_, std::defer_lock);
        if (!(wait.count() > 0 ? write_lock.try_lock_for(wait) : write_lock.try_lock())) return false;
        write_locked(file);
        return true;
    }
    // A line that says something failed is the one a crash right after it must not lose (review of the 0.7.3
    // candidate, layers finding 3): it goes to the file at once, with everything queued before it, in order.
    static bool urgent(const std::string& line) {
        for (const char* mark : {"FAILED", "failed", "could not", "unavailable"})
            if (line.find(mark) != std::string::npos) return true;
        return false;
    }
    // One formatted line: queued; written now (with what is queued before it, in call order) when no worker writes the
    // queue (async false) or the line is urgent. True when it was written now.
    bool log_line(std::string line, FILE* file, bool async) {
        const bool now = !async || urgent(line);
        push(std::move(line));
        if (now) write(file);
        return now;
    }
    // At process exit other threads are gone and may have died holding a lock: try the locks, write without the CRT's
    // stream lock. False when a lock was held.
    bool write_at_exit(FILE* file) {
        std::unique_lock write_lock(write_mutex_, std::try_to_lock);
        if (!write_lock.owns_lock()) return false;
        std::unique_lock queue_lock(queue_mutex_, std::try_to_lock);
        if (!queue_lock.owns_lock()) return false;
        std::deque<std::string> lines;
        lines.swap(queue_);
        queue_lock.unlock();
        if (!file) return true;
        for (const auto& l : lines) _fwrite_nolock(l.data(), 1, l.size(), file);
        _fflush_nolock(file);
        return true;
    }
    void set_cap(std::size_t bytes) { cap_ = bytes; }  // tests
    std::size_t size() {
        std::lock_guard lock(queue_mutex_);
        return queue_.size();
    }

private:
    std::size_t write_locked(FILE* file) {
        std::deque<std::string> lines;
        {
            std::lock_guard lock(queue_mutex_);
            lines.swap(queue_);
        }
        if (!file || lines.empty()) return 0;
        for (const auto& l : lines) {
            // The size cap (overhead audit 2026-12-08, item 1): the once-a-second stats lines are ~5 MB an hour; past the
            // cap the file stops growing (one notice; the lines that say something failed still go in).
            if (written_ + l.size() > cap_ && !urgent(l)) {
                if (!capped_) {
                    capped_ = true;
                    static const char notice[] = "log: size limit reached; further lines are dropped until the next start\n";
                    std::fwrite(notice, 1, sizeof notice - 1, file);
                }
                continue;
            }
            written_ += l.size();
            std::fwrite(l.data(), 1, l.size(), file);
        }
        std::fflush(file);
        return lines.size();
    }
    std::size_t written_ = 0;
    std::size_t cap_ = 64u * 1024 * 1024;  // bytes of one session's file
    bool capped_ = false;
    std::timed_mutex write_mutex_;  // timed: try_write waits a bounded time
    std::mutex queue_mutex_;
    std::deque<std::string> queue_;
};

// The I/O worker's lifetime (review of the 0.7.3 candidate, layers finding 4). stop() never waits: the last
// xrDestroyInstance can run under the loader lock (DCS's exit), where waiting for a thread can deadlock, and a worker
// stuck in a file call used to cost a 2 s wait there and then kept any later worker from starting. stop() moves the
// generation on and wakes the worker; it finishes its round, runs `last` (the final drain) and ends, dropping the module
// reference it was started with (FreeLibraryAndExitThread), so the DLL is never unloaded under it. start() makes a new
// worker at once, also while an earlier one is still ending: each runs only while the generation is its own.
// The I/O worker's wait between rounds when nothing wakes it (was a fixed 50 ms: 20 wakes a second for nothing). A queued
// log line and a settings check wake it at once.
inline constexpr DWORD kIdleMs = 1000;

class Worker {
public:
    using Round = void (*)();
    // round: one pass, every idle_ms (50 ms by default) or when woken; last: once as the worker ends. module: a reference to the DLL taken for
    // this worker, dropped as it ends (null in tests). True when a worker runs; false when the thread could not start
    // (the reference is then still the caller's).
    bool start(Round round, Round last, HMODULE module, int priority = THREAD_PRIORITY_BELOW_NORMAL, DWORD idle_ms = 50) {
        if (running_.load(std::memory_order_acquire)) return true;
        if (!wake_) wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!wake_) return false;
        const unsigned own = generation_.fetch_add(1, std::memory_order_acq_rel) + 1;
        auto* context = new (std::nothrow) Context{this, own, round, last, module, idle_ms ? idle_ms : 50};
        if (!context) return false;
        HANDLE thread = CreateThread(nullptr, 0, &Worker::main, context, CREATE_SUSPENDED, nullptr);
        if (!thread) {
            delete context;
            return false;
        }
        SetThreadPriority(thread, priority);
        running_.store(true, std::memory_order_release);
        started_.fetch_add(1, std::memory_order_relaxed);
        ResumeThread(thread);
        CloseHandle(thread);  // never waited for
        return true;
    }
    // Tells the running worker to end; returns at once.
    void stop() {
        if (!running_.exchange(false, std::memory_order_acq_rel)) return;
        generation_.fetch_add(1, std::memory_order_acq_rel);
        if (wake_) SetEvent(wake_);
    }
    void wake() {
        if (wake_) SetEvent(wake_);
    }
    static constexpr DWORD kBatchMs = 20;
    bool running() const { return running_.load(std::memory_order_acquire); }
    unsigned started() const { return started_.load(std::memory_order_relaxed); }
    unsigned ended() const { return ended_.load(std::memory_order_acquire); }

private:
    struct Context {
        Worker* worker;
        unsigned own;
        Round round, last;
        HMODULE module;
        DWORD idle_ms;  // the wait between rounds when nobody wakes the worker
    };
    static DWORD WINAPI main(LPVOID parameter) {
        const Context c = *static_cast<Context*>(parameter);
        delete static_cast<Context*>(parameter);
        while (c.worker->generation_.load(std::memory_order_acquire) == c.own) {
            const DWORD woken = WaitForSingleObject(c.worker->wake_, c.idle_ms);
            if (c.worker->generation_.load(std::memory_order_acquire) != c.own) break;
            // A wake (a log line queued, a settings check asked for) starts a round after a short batch delay, so the
            // lines of one burst are written and flushed together, as the fixed 50 ms rounds did.
            if (woken == WAIT_OBJECT_0 && c.idle_ms > kBatchMs) {
                Sleep(kBatchMs);
                if (c.worker->generation_.load(std::memory_order_acquire) != c.own) break;
            }
            c.round();
        }
        c.last();
        c.worker->ended_.fetch_add(1, std::memory_order_release);
        if (c.module) FreeLibraryAndExitThread(c.module, 0);
        return 0;
    }
    HANDLE wake_{};  // auto-reset, shared by every worker; never closed (it lives as long as the DLL)
    std::atomic<unsigned> generation_{};
    std::atomic<bool> running_{};
    std::atomic<unsigned> started_{}, ended_{};
};

}  // namespace pupil_shift::io

namespace pupil_shift::io {

// PupilShift.log, or PupilShift.<pid>.log when another process still holds it (an earlier DCS.exe that has not exited
// yet keeps its handle, opened without write sharing): the new session's lines used to be lost and the app showed the
// old session's status (blind-spot audit C6; the engine's R62 rule). Shared for reading: the app reads it while DCS
// runs. used: the file opened (empty when none).
inline FILE* open_log(const std::wstring& dir, unsigned long pid, std::wstring& used) {
    used = dir + L"PupilShift.log";
    if (FILE* f = _wfsopen(used.c_str(), L"w", _SH_DENYWR)) return f;
    used = dir + L"PupilShift." + std::to_wstring(pid) + L".log";
    if (FILE* f = _wfsopen(used.c_str(), L"w", _SH_DENYWR)) return f;
    used.clear();
    return nullptr;
}

// The PupilShift.<pid>.log files of earlier fallback sessions: all but the newest are deleted (one a running DCS still
// holds cannot be, and stays); one named after our own pid that is not the file we opened is stale (pid reuse) and goes
// too. The engine's R77 rule. Returns the count removed.
inline int prune_pid_logs(const std::wstring& dir, const std::wstring& own, unsigned long pid) {
    struct Old { std::wstring path; FILETIME t; };
    std::vector<Old> old;
    const std::wstring self = dir + L"PupilShift." + std::to_wstring(pid) + L".log";
    int removed = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"PupilShift.*.log").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::wstring n = fd.cFileName;
        const std::size_t pre = 11, post = 4;  // "PupilShift." <digits> ".log"
        if (n.size() <= pre + post || n.compare(0, pre, L"PupilShift.") != 0 || n.compare(n.size() - post, post, L".log") != 0) continue;
        if (n.substr(pre, n.size() - pre - post).find_first_not_of(L"0123456789") != std::wstring::npos) continue;
        const std::wstring p = dir + n;
        if (_wcsicmp(p.c_str(), own.c_str()) == 0) continue;
        if (_wcsicmp(p.c_str(), self.c_str()) == 0) { removed += DeleteFileW(p.c_str()) != 0; continue; }
        old.push_back({p, fd.ftLastWriteTime});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::size_t newest = 0;
    for (std::size_t i = 1; i < old.size(); ++i)
        if (CompareFileTime(&old[i].t, &old[newest].t) > 0) newest = i;
    for (std::size_t i = 0; i < old.size(); ++i)
        if (i != newest) removed += DeleteFileW(old[i].path.c_str()) != 0;
    return removed;
}

}  // namespace pupil_shift::io
