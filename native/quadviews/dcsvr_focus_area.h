// DCS Control: the fields of view the submitted pictures were drawn with (copied in by scripts/build-quadviews.ps1;
// patches 0054 and 0055; tested by tests/quadviews-gaze and, in the built layer, by tests/quadviews-frame).
//
// DCS locates the next frame's views on its simulation thread while its render thread still draws this one, so what it
// hands back for the focus views in xrEndFrame can be another frame's, where the gaze is by then. Shown there, the focus
// lies off its place by the way the gaze went. Every focus area handed out is kept for a second with its display time:
//  - the area handed back is one of this display time's (DCS may locate one time more than once): DCS drew with it;
//  - it is not: the last one of this display time stands for it;
//  - nothing is known of this display time: what DCS says stands.
// The eyes' own views (EyeViewHistory): a runtime can give others while DCS runs, when the lenses are moved apart or a
// setting of the headset's software changes. A frame shows the ones of its display time.
// No allocation, one lock; xrLocateViews' thread writes, xrEndFrame's reads.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>

namespace dcsvr {

struct FocusArea {
    float left{}, right{}, up{}, down{};  // angles, radians (XrFovf)
};
// Where a view looks. Its place is not compared: DCS puts its own eye distance there.
struct FocusTurn {
    float x{}, y{}, z{}, w{1.f};
};

constexpr float SameAngle = 1e-5f;  // radians
inline bool Same(const FocusArea& a, const FocusArea& b) {
    const auto same = [](float x, float y) { return std::fabs(x - y) <= SameAngle; };
    return same(a.left, b.left) && same(a.right, b.right) && same(a.up, b.up) && same(a.down, b.down);
}
// A field of view that can be drawn: finite, and not empty.
inline bool Usable(const FocusArea& a) { return std::isfinite(a.left + a.right + a.up + a.down) && a.left < a.right && a.down < a.up; }
// A rotation: finite, and not all zero.
inline bool Usable(const FocusTurn& a) {
    const float n = a.x * a.x + a.y * a.y + a.z * a.z + a.w * a.w;
    return std::isfinite(n) && n > 1e-6f;
}

// Both eyes' views from a display time on, and each eye's turn in the head's frame.
struct EyeViews {
    int64_t time{};
    FocusArea area[2];
    FocusTurn turn[2];
};
class EyeViewHistory {
  public:
    void Add(const EyeViews& views) {
        std::lock_guard lock(m_mutex);
        m_views[m_next] = views;
        m_next = (m_next + 1) % Size;
        m_count = std::min(m_count + 1, Size);
    }
    // The views at a display time: the last ones added for it or for one before, else the oldest kept.
    EyeViews At(int64_t time) const {
        std::lock_guard lock(m_mutex);
        EyeViews views;
        for (uint32_t i = 0; i < m_count; ++i) {
            views = m_views[(m_next + Size - 1 - i) % Size];
            if (views.time <= time) break;
        }
        return views;
    }

  private:
    static constexpr uint32_t Size = 32;
    mutable std::mutex m_mutex;
    EyeViews m_views[Size]{};
    uint32_t m_next{}, m_count{};
};

class FocusAreas {
  public:
    static constexpr int64_t Kept = 1'000'000'000;        // ns of display time
    static constexpr int64_t ReportEvery = 30'000'000'000;  // ns

    void HandOut(int64_t time, const FocusArea (&area)[2], const FocusTurn (&turn)[2]) {
        std::lock_guard lock(m_mutex);
        const Handed next{time, {area[0], area[1]}, {turn[0], turn[1]}};
        if (m_count) {
            const Handed& last = Back(0);
            if (last.time == time && Same(last.area[0], area[0]) && Same(last.area[1], area[1]) && Same(last.turn[0], turn[0]) && Same(last.turn[1], turn[1])) return;
        }
        m_handed[m_next] = next;
        m_next = (m_next + 1) % Size;
        m_count = std::min(m_count + 1, Size);
    }

    // The area focus view `eye` of the frame for `time` was drawn with, given what DCS handed back for it.
    FocusArea Drawn(int64_t time, int eye, const FocusArea& back, const FocusTurn& turn) {
        std::lock_guard lock(m_mutex);
        const Handed *own = nullptr, *other = nullptr;
        bool ownArea = false, ownTurn = false, otherTurn = false;
        for (uint32_t i = 0; i < m_count; ++i) {
            const Handed& h = Back(i);
            if (Away(h.time, time) > Kept) continue;
            if (h.time == time) {
                if (!own) own = &h;
                ownArea = ownArea || Same(h.area[eye], back);
                ownTurn = ownTurn || Same(h.turn[eye], turn);
            } else {
                if (Same(h.area[eye], back) && (!other || Away(h.time, time) < Away(other->time, time))) other = &h;
                otherTurn = otherTurn || Same(h.turn[eye], turn);
            }
        }
        if (!own) {
            ++m_stats.unknown;
            return back;
        }
        if (!ownTurn) ++(otherTurn ? m_stats.otherTurn : m_stats.noTurn);
        if (ownArea) {
            ++m_stats.own;
            return back;
        }
        const FocusArea& drawn = own->area[eye];
        m_stats.farthest = std::max(m_stats.farthest, std::max({std::fabs(back.left - drawn.left), std::fabs(back.right - drawn.right),
                                                                std::fabs(back.up - drawn.up), std::fabs(back.down - drawn.down)}));
        if (other) {
            const int frames = FramesTo(time, other->time);
            m_stats.first = m_stats.placed ? std::min(m_stats.first, frames) : frames;
            m_stats.last = m_stats.placed ? std::max(m_stats.last, frames) : frames;
            ++m_stats.placed;
        }
        ++m_stats.other;
        return drawn;
    }

    // Once a frame, with a clock in ns: true with a line for the log, 30 s after the first frame and then every 30 s in
    // which DCS handed back anything but its own frame's.
    template <size_t N> bool Report(int64_t now, char (&text)[N]) {
        std::lock_guard lock(m_mutex);
        if (!m_since) m_since = now;
        if (now - m_since < ReportEvery) return false;
        const Stats s = m_stats;
        m_stats = {};
        m_since = now;
        if (m_reported && !s.other && !s.unknown && !s.otherTurn) return false;
        m_reported = true;
        char how[96] = "", turns[48] = "";
        if (s.placed) std::snprintf(how, sizeof(how), " (up to %.2f deg, %+d to %+d frames away)", s.farthest * 57.29578f, s.first, s.last);
        else if (s.other) std::snprintf(how, sizeof(how), " (up to %.2f deg, not one handed out)", s.farthest * 57.29578f);
        if (s.noTurn) std::snprintf(turns, sizeof(turns), ", of none known %u", s.noTurn);
        std::snprintf(text, N, "DCSVR focus views: DCS handed back its own frame's area %u, another frame's %u%s, none known %u; pose of another frame %u%s",
                      s.own, s.other, how, s.unknown, s.otherTurn, turns);
        return true;
    }

  private:
    static constexpr uint32_t Size = 256;  // over a second at 120 frames located twice each
    struct Handed {
        int64_t time{};
        FocusArea area[2];
        FocusTurn turn[2];
    };
    struct Stats {
        uint32_t own{}, other{}, unknown{};  // areas, each eye's counted
        uint32_t placed{};                   // of `other`, those found in the history
        int first{}, last{};                 // and how many frames away
        float farthest{};
        uint32_t otherTurn{}, noTurn{};
    };
    static bool Near(float a, float b) { return std::fabs(a - b) <= SameAngle; }
    static bool Same(const FocusArea& a, const FocusArea& b) { return dcsvr::Same(a, b); }
    static bool Same(const FocusTurn& a, const FocusTurn& b) {
        const float s = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.f ? -1.f : 1.f;
        return Near(a.x, s * b.x) && Near(a.y, s * b.y) && Near(a.z, s * b.z) && Near(a.w, s * b.w);
    }
    static int64_t Away(int64_t a, int64_t b) { return a > b ? a - b : b - a; }
    // The i-th newest.
    const Handed& Back(uint32_t i) const { return m_handed[(m_next + Size - 1 - i) % Size]; }
    // Display times handed out from one to the other: 1 is the next frame's, -1 the one before.
    int FramesTo(int64_t from, int64_t to) const {
        int frames = 0;
        for (uint32_t i = 0; i < m_count; ++i) {
            const int64_t t = Back(i).time;
            if (to > from ? t <= from || t > to : t >= from || t < to) continue;
            bool seen = false;
            for (uint32_t k = 0; k < i && !seen; ++k) seen = Back(k).time == t;
            frames += !seen;
        }
        return to > from ? frames : -frames;
    }

    std::mutex m_mutex;
    Handed m_handed[Size]{};
    uint32_t m_next{}, m_count{};
    Stats m_stats{};
    int64_t m_since{};
    bool m_reported{};
};

} // namespace dcsvr
