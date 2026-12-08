// DCS Control (0190): the frame contract's reader (`[ofxr] frame_contract=1`, off unless set; read once per session).
// DCS Control's engine module publishes, per DCS frame, the frame contract (xrfg/dcsvr_frame_contract.h, block
// Local\DcsVrFrameContract_v1, [Contract] Enable=1 in DcsQvCull.ini): among others the frame's content time (DCS's
// own xrLocateViews call for the display time it ends the frame with) and a scene generation (a load, a mission
// change, a scene cut). This reader, at the application's xrEndFrame:
//   - keeps the block's reader heartbeat (without it the engine module writes no frames);
//   - tags the application frame with the contract's content time and scene generation, found by the frame's display
//     time (tag(displayTime): what a later synthesis or cadence change would read);
//   - measures, between consecutive tagged frames of one scene, d(display time) - d(content time): how far the
//     display steps of real frames differ from the content steps they show (the A2 model's per-frame judder,
//     tools/fgpace/contract_ct.py in DCS Control), sd and p95, once a second. DCS Control (0215): consecutive means
//     no untagged frame between them (an untagged frame ends the run), and both with the same content source (a pose
//     content time and a begin one are different clocks of the frame: never compared).
// It changes nothing the layer shows, places or holds: synthetics stay where 0057 puts them (k/N by display times).
// The A2 model (pilot flights, 2026-12-07) found that placing synthetics by the true content time does not reduce the
// per-refresh content-step sd under free cadence (k/N is the smoothest per refresh; content-time placement +44 % step
// sd for -10 % position error), so no placement reads the tag yet.
// Header only; Windows. Pure parts (Window) are tested offline (tests/frame_contract_tests.cpp).
#pragma once

#include "xrfg/dcsvr_frame_contract.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace xrfg::frame_contract {

namespace dfc = ::dcsvr_frame_contract;

// One second's statistics (pure).
struct Window {
    std::uint32_t frames{};        // application frames seen
    std::uint32_t tagged{};        // of them found in the contract by display time
    std::uint32_t pose{};          // of them with DCS's own content time (content_source::pose)
    std::uint32_t scene_changes{}; // scene generation changes between tagged frames
    std::vector<double> judder_ms; // d(display) - d(content), consecutive tagged frames of one scene
    std::uint32_t outliers{};      // |judder| > 50 ms (not in judder_ms)

    void add(double judder) {
        if (std::fabs(judder) > 50.0) {
            ++outliers;
            return;
        }
        judder_ms.push_back(judder);
    }
    [[nodiscard]] double sd() const {
        const std::size_t n = judder_ms.size();
        if (n < 2) {
            return 0.0;
        }
        double s = 0, ss = 0;
        for (double x : judder_ms) {
            s += x;
            ss += x * x;
        }
        const double m = s / static_cast<double>(n);
        const double v = (ss - static_cast<double>(n) * m * m) / static_cast<double>(n - 1);
        return v > 0 ? std::sqrt(v) : 0.0;
    }
    [[nodiscard]] double p95_abs() const {
        if (judder_ms.empty()) {
            return 0.0;
        }
        std::vector<double> a(judder_ms.size());
        std::transform(judder_ms.begin(), judder_ms.end(), a.begin(), [](double x) { return std::fabs(x); });
        const std::size_t k = static_cast<std::size_t>(std::ceil(0.95 * static_cast<double>(a.size()))) - 1;
        std::nth_element(a.begin(), a.begin() + static_cast<std::ptrdiff_t>(k), a.end());
        return a[k];
    }
};

// A frame's tag.
struct Tag {
    std::int64_t display_time{};   // XrTime the application ended the frame with
    std::int64_t content_ns{};     // QPC-clock ns (steady_clock on Windows); 0 none
    std::uint32_t scene_generation{};
    std::uint32_t content_source{}; // dfc::content_source
    double sim_time{};              // DCS model time (s), when frame_flags::sim
    bool sim{};
};

class Reader {
public:
    // Called at the application's xrEndFrame with its display time. Returns true once a second when `out` holds the
    // window just closed (the caller logs it).
    bool on_end_frame(std::int64_t display_time, Window& out) {
        std::scoped_lock lock(mutex_);
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        const std::int64_t now = q.QuadPart;
        if (!view_ && now - last_open_try_ >= freq()) {
            last_open_try_ = now;
            open();
        }
        ++win_.frames;
        bool tagged = false; // DCS Control (0215)
        if (view_) {
            if (now - last_heartbeat_ >= freq() / 4) {
                dfc::reader_heartbeat(view_, now);
                last_heartbeat_ = now;
            }
            if (dfc::seqlock_read(view_, header_) && dfc::header_usable(header_, owner_pid_)) {
                const int i = dfc::find_frame(header_, display_time);
                if (i >= 0) {
                    const dfc::Frame& f = header_.frame[i];
                    Tag t{};
                    t.display_time = display_time;
                    t.content_ns = dfc::content_ns(header_, f);
                    t.scene_generation = f.sceneGeneration;
                    t.content_source = f.contentSource;
                    t.sim = (f.flags & dfc::frame_flags::sim) != 0;
                    t.sim_time = f.simTime;
                    note(t);
                    tagged = true;
                }
            }
        }
        if (!tagged) {
            // DCS Control (0215): the next tagged frame is not this run's next: its step spans the untagged one(s).
            have_prev_ = false;
        }
        if (window_start_ == 0) {
            window_start_ = now;
        }
        if (now - window_start_ >= freq()) {
            out = std::move(win_);
            win_ = Window{};
            window_start_ = now;
            return true;
        }
        return false;
    }

    // The tag of the frame ended with display_time (the newest 16 tagged frames), or none.
    [[nodiscard]] bool tag(std::int64_t display_time, Tag& out) {
        std::scoped_lock lock(mutex_);
        for (const Tag& t : ring_) {
            if (t.display_time == display_time && display_time != 0) {
                out = t;
                return true;
            }
        }
        return false;
    }

    // A tag from outside the block (tests; the pure path of on_end_frame).
    void note(const Tag& t) {
        ++win_.tagged;
        if (t.content_source == dfc::content_source::pose) {
            ++win_.pose;
        }
        if (have_prev_) {
            if (t.scene_generation != prev_.scene_generation) {
                ++win_.scene_changes;
            } else if (t.content_ns && prev_.content_ns && t.display_time > prev_.display_time &&
                       t.content_source == prev_.content_source) { // DCS Control (0215): one clock
                win_.add(static_cast<double>((t.display_time - prev_.display_time) - (t.content_ns - prev_.content_ns)) /
                         1e6);
            }
        }
        prev_ = t;
        have_prev_ = true;
        ring_[ring_next_++ % ring_.size()] = t;
    }

    void close() {
        std::scoped_lock lock(mutex_);
        if (view_) {
            dfc::reader_heartbeat(view_, 0);
            UnmapViewOfFile(view_);
            view_ = nullptr;
        }
        if (mapping_) {
            CloseHandle(mapping_);
            mapping_ = nullptr;
        }
    }
    ~Reader() { close(); }

    void set_owner_pid(std::uint32_t pid) { owner_pid_ = pid; }  // tests; default: this process (the layer in DCS)
    [[nodiscard]] bool attached() const { return view_ != nullptr; }

private:
    static std::int64_t freq() {
        static const std::int64_t f = [] {
            LARGE_INTEGER v;
            QueryPerformanceFrequency(&v);
            return v.QuadPart;
        }();
        return f;
    }
    void open() {
        std::wstring name = dfc::block_name;
        wchar_t suffix[64] = {};
        const DWORD n = GetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", suffix, 64);
        if (n > 0 && n < 64) {
            name += suffix;
        }
        HANDLE m = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name.c_str());
        if (!m) {
            return;
        }
        void* v = MapViewOfFile(m, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, dfc::block_size);
        if (!v) {
            CloseHandle(m);
            return;
        }
        mapping_ = m;
        view_ = static_cast<dfc::Header*>(v);
    }

    std::mutex mutex_;
    HANDLE mapping_{};
    dfc::Header* view_{};
    dfc::Header header_{};
    std::uint32_t owner_pid_{GetCurrentProcessId()};
    std::int64_t last_open_try_{-(std::int64_t{1} << 62)};
    std::int64_t last_heartbeat_{};
    std::int64_t window_start_{};
    Window win_;
    Tag prev_{};
    bool have_prev_{};
    std::array<Tag, 16> ring_{};
    std::size_t ring_next_{};
};

}  // namespace xrfg::frame_contract
