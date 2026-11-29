// The layer's file I/O off DCS's render thread (blind-spot audit 2026-11-29, B1): PupilShift.ini is checked and parsed
// on the layer's worker thread into one LoadedSettings, published, and swapped in by xrLocateViews at a frame boundary
// (SettingsWatcher::try_take never blocks and never touches the file); log lines are formatted with their time at the
// call site and written in call order by the worker (LogQueue). The same pattern as the Quad Views live reload
// (native/quadviews/dcsvr_live.h). Header-only so pupil_shift_tests can drive it with a fake file.
#pragma once
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <deque>
#include <functional>
#include <mutex>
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
// The file's last write time; false when it cannot be read (missing): nothing is loaded then, as before.
using IniStat = std::function<bool(FILETIME& time)>;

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

// The file check and the parse run on the worker (check); the frame thread only takes a finished result (try_take).
class SettingsWatcher {
public:
    SettingsWatcher(IniStat stat, IniGet get) : stat_(std::move(stat)), get_(std::move(get)) {}

    // Worker: when the file's write time changed since the last read, parses it and publishes the result for the next
    // frame (a result the frame thread has not taken yet is replaced: the newest file wins). True when published.
    bool check() {
        std::lock_guard lock(check_mutex_);
        FILETIME t{};
        if (!stat_(t)) return false;
        if (have_time_ && CompareFileTime(&t, &time_) == 0) return false;
        time_ = t;
        have_time_ = true;
        LoadedSettings parsed = parse_settings(get_);
        {
            std::lock_guard pending(pending_mutex_);
            pending_ = std::move(parsed);
            has_pending_.store(true, std::memory_order_release);
        }
        published_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    // Instance creation (not a frame): reads the file now, whatever its time; a result still pending is dropped (this
    // one is newer). Empty when the file cannot be read.
    std::optional<LoadedSettings> load_now() {
        std::lock_guard lock(check_mutex_);
        FILETIME t{};
        if (!stat_(t)) return std::nullopt;
        time_ = t;
        have_time_ = true;
        {
            std::lock_guard pending(pending_mutex_);
            pending_.reset();
            has_pending_.store(false, std::memory_order_release);
        }
        return parse_settings(get_);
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
    IniStat stat_;
    IniGet get_;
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
        for (const auto& l : lines) std::fwrite(l.data(), 1, l.size(), file);
        std::fflush(file);
        return lines.size();
    }
    std::mutex write_mutex_;
    std::mutex queue_mutex_;
    std::deque<std::string> queue_;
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
