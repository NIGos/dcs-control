#pragma once
// The soft edge of "Fast head-turn compensation" (docs/EDGE_LEAD.md): how many whole pixels a finished picture gets at its left and right side,
// and the field of view it then has. The picture's own pixels stay where they were, so it stays as sharp and its size in the
// headset is the same.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace xrfg::edge_rim {

struct Pixels {
    std::uint32_t left{}, right{};
    [[nodiscard]] std::uint32_t both() const noexcept { return left + right; }
};

// A picture as the headset sees it: tangents of its left, right, upper and lower border.
using Tangents = std::array<float, 4>;

// The pixels for `degrees` more at either side of a picture `width` pixels wide. None for a picture that already reaches beyond
// 80 degrees or whose borders are no borders.
[[nodiscard]] inline Pixels pixels(const Tangents& picture, std::uint32_t width, double degrees) noexcept {
    const double left = picture[0], right = picture[1], more = degrees / 57.29577951308232;
    if (!(degrees > 0.0) || width == 0 || !(right > left) || !std::isfinite(left) || !std::isfinite(right)) {
        return {};
    }
    const double low = std::atan(left) - more, high = std::atan(right) + more;
    if (low < -1.396 || high > 1.396) {
        return {};
    }
    const double pitch = (right - left) / width;
    return {static_cast<std::uint32_t>(std::lround((left - std::tan(low)) / pitch)),
            static_cast<std::uint32_t>(std::lround((std::tan(high) - right) / pitch))};
}

// The borders with exactly these pixels more.
[[nodiscard]] inline Tangents widened(const Tangents& picture, std::uint32_t width, const Pixels& rim) noexcept {
    const double pitch = (static_cast<double>(picture[1]) - picture[0]) / std::max(width, 1U);
    return {static_cast<float>(picture[0] - rim.left * pitch), static_cast<float>(picture[1] + rim.right * pitch), picture[2], picture[3]};
}

} // namespace xrfg::edge_rim
