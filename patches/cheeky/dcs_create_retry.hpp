#pragma once
// DCS Control: a private DLSS feature whose create fails is not asked for again every frame (each try is a slow driver
// call on the render thread). The tries stay close while a deferred focus view is held for its transport (3 s,
// dcs_deferred_feature.inc), so a brief failure still ends before DCS's own feature has to be created; then every 5 s.
// The caller keeps the feature's key: another feature is tried at once. Pure policy, no Windows dependency.
#include <algorithm>
#include <cstdint>
#include <iterator>

namespace cheeky::dcsvr {

struct DcsCreateRetry {
    static constexpr std::uint32_t waits_ms[]{250U, 500U, 1000U, 1000U, 5000U};
    std::uint64_t failed_at{};
    std::uint32_t failures{}, result{};

    [[nodiscard]] bool waits(const std::uint64_t now) const noexcept {
        return failures != 0U &&
            now - failed_at < waits_ms[(std::min)(failures, static_cast<std::uint32_t>(std::size(waits_ms))) - 1U];
    }
    // True when this error is new, to be logged.
    [[nodiscard]] bool failed(const std::uint64_t now, const std::uint32_t code) noexcept {
        const bool fresh = failures == 0U || result != code;
        failed_at = now;
        result = code;
        if (failures < std::size(waits_ms)) ++failures;
        return fresh;
    }
};

}  // namespace cheeky::dcsvr
