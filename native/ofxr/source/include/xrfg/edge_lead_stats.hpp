#pragma once
// "Fast head-turn compensation" (docs/EDGE_LEAD.md): what a reader of the flight log needs to judge the forecast. Counted since the keys last
// changed, so the last records before a change are the whole of that setting. Free of Windows and OpenXR; not thread safe.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "xrfg/edge_lead.hpp"

namespace xrfg::edge_lead {

// The left and right borders of a view, degrees from its middle.
struct Sides {
    double left{}, right{};
};

// How far a picture falls short of the view at its worse side when the headset has turned it to the head: degrees on the
// midline, 0 when nothing is missing. The picture's border plane as the head sees it (tools/strip.py of the research). The
// display ends before the view does: on a Pimax Crystal Super 2.3 degrees at the temple and 1.2 at the nose are never seen.
[[nodiscard]] inline double missing_strip(Quat drawn, Quat head, const Sides& view) noexcept {
    const Quat to_picture = conjugate(multiply(conjugate(drawn), head));
    const auto side = [&](double border, double sign) {
        const Vec plane = rotate(to_picture, {sign, 0.0, -std::tan(border / kDegreesPerRadian)});
        return border + sign * std::atan2(plane.z * sign, plane.x * sign) * kDegreesPerRadian;
    };
    return std::max({0.0, side(view.left, 1.0), side(view.right, -1.0)});
}

// Angles in steps of 0.1 degree, up to 40.
class Angles {
public:
    void add(double degrees) noexcept {
        ++steps_[static_cast<std::size_t>(std::clamp(degrees * 10.0, 0.0, static_cast<double>(steps_.size() - 1)))];
        ++count_;
        most_ = std::max(most_, degrees);
    }
    // The angle that this share of them does not exceed (to the step).
    [[nodiscard]] double share(double part) const noexcept {
        std::uint64_t seen = 0;
        for (std::size_t i = 0; i < steps_.size(); ++i) {
            seen += steps_[i];
            if (count_ != 0 && static_cast<double>(seen) >= part * count_) {
                return static_cast<double>(i) * 0.1;
            }
        }
        return 0.0;
    }
    [[nodiscard]] std::uint32_t count() const noexcept { return count_; }
    [[nodiscard]] double most() const noexcept { return most_; }

private:
    std::array<std::uint32_t, 400> steps_{};
    std::uint32_t count_{};
    double most_{};
};

struct Stats {
    // Head speeds, deg/s, the strips are kept apart for.
    static constexpr std::array<double, 4> kSpeeds{20.0, 60.0, 100.0, 720.0};
    struct Strips {
        Angles today;  // with the head the runtime gave
        Angles turned; // with the forecast
    };
    std::array<Strips, 3> strips{};
    Strips stopped; // fast (kFast) when DCS asked, slower than kSpeeds[0] when shown: a forecast of a turn that ended or went back
    static constexpr double kFast = 60.0;

    std::uint32_t asked{}, turned{};       // display times with an answer, and those with a turn
    double degrees{}, most_degrees{};      // of the turned
    std::uint32_t looked{}, right{};       // real pictures with a forecast hand-over, and those met within 11 ms
    double late_ms{}, off_ms{}, most_off_ms{}; // signed and absolute, summed
    std::uint32_t queries{}, refused{};    // the layer's own head queries
    std::int64_t query_ns{}, most_query_ns{};
    std::uint32_t views{}, unknown{};      // submitted views compared with the ones DCS was given, and those without a match
    std::uint32_t moved{}, redirected{};   // eye places and directions that came back changed
    double most_moved_um{}, most_redirected_deg{};

    void query(std::int64_t ns, bool answered) noexcept {
        ++queries;
        refused += answered ? 0U : 1U;
        query_ns += ns;
        most_query_ns = std::max(most_query_ns, ns);
    }
    void answer(const Turn& turn) noexcept {
        ++asked;
        if (turn.on) {
            ++turned;
            degrees += turn.degrees;
            most_degrees = std::max(most_degrees, turn.degrees);
        }
    }
    void handed_over(double late) noexcept {
        ++looked;
        right += std::abs(late) <= 11.0 ? 1U : 0U;
        late_ms += late;
        off_ms += std::abs(late);
        most_off_ms = std::max(most_off_ms, std::abs(late));
    }
    // `speed_asked`: the head's speed when DCS asked for this picture.
    void shown(double speed_asked, double speed, double today, double with_turn) noexcept {
        const auto add = [&](Strips& to) {
            to.today.add(today);
            to.turned.add(with_turn);
        };
        for (std::size_t i = 0; i < strips.size(); ++i) {
            if (speed >= kSpeeds[i] && speed < kSpeeds[i + 1]) {
                add(strips[i]);
            }
        }
        if (speed_asked >= kFast && speed < kSpeeds[0]) {
            add(stopped);
        }
    }
};

} // namespace xrfg::edge_lead
