#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

// HUD fix: what the still mask did, told by the layer and the synthesizers and
// written to the frame generation log by the live watcher's thread
// (embedded_control.cpp, live_settings 1280 to 1283).
// Counters only, no locks and no files: a frame thread writes here.
namespace xrfg {

struct HudFixReport {
    // One per picture size (a foveated game's periphery and focus are two).
    struct Picture {
        std::atomic<std::uint64_t> size{0}; // width << 32 | height, 0: free
        std::atomic<std::uint64_t> views{0};   // an eye's picture of a pair, looked at
        std::atomic<std::uint64_t> holding{0}; // and with something still in it
        std::atomic<std::uint64_t> helmet{0};  // something that stays before the eye
        std::atomic<std::uint64_t> cockpit{0}; // something that stays in the cockpit
        std::atomic<std::uint64_t> tiles{0};   // 32x32 px tiles with something still
        std::atomic<std::uint64_t> all_tiles{0};
    };

    // The session's frame generation, told when it starts. Bits: 1 it is
    // NVIDIA's (the fix can run), 2 foveated layers, 4 the HUD taken out
    // (hud_symbology).
    std::atomic<std::uint32_t> session{0};
    std::atomic<std::uint32_t> sessions{0}; // how often it was told
    std::atomic<std::uint32_t> made{0};     // still masks made
    std::atomic<std::uint32_t> failed{0};   // and not
    std::atomic<std::int32_t> error{0};     // the last failure's HRESULT
    std::atomic<std::uint64_t> pairs{0};    // pairs whose mask was built
    std::atomic<std::uint64_t> images{0};   // compositions drawn with the fix
    std::array<Picture, 6> pictures{};

    void told(bool nvidia, bool foveated, bool hud_symbology) noexcept {
        session.store((nvidia ? 1U : 0U) | (foveated ? 2U : 0U) | (hud_symbology ? 4U : 0U),
            std::memory_order_relaxed);
        sessions.fetch_add(1, std::memory_order_release);
    }

    void looked(std::uint32_t width, std::uint32_t height, std::uint32_t bits, std::uint32_t tiles) noexcept {
        const std::uint64_t size = (static_cast<std::uint64_t>(width) << 32U) | height;
        for (Picture& picture : pictures) {
            std::uint64_t held = picture.size.load(std::memory_order_acquire);
            if (held == 0 && picture.size.compare_exchange_strong(held, size, std::memory_order_acq_rel)) held = size;
            if (held != size) continue;
            const std::uint64_t all = static_cast<std::uint64_t>((width + 31U) / 32U) * ((height + 31U) / 32U);
            picture.views.fetch_add(1, std::memory_order_relaxed);
            picture.all_tiles.fetch_add(all, std::memory_order_relaxed);
            picture.tiles.fetch_add(tiles, std::memory_order_relaxed);
            if ((bits & 3U) != 0U) picture.holding.fetch_add(1, std::memory_order_relaxed);
            if ((bits & 1U) != 0U) picture.helmet.fetch_add(1, std::memory_order_relaxed);
            if ((bits & 2U) != 0U) picture.cockpit.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        // More sizes than that (a resolution changed over and over): not counted.
    }
};

inline HudFixReport& hud_fix_report() noexcept {
    static HudFixReport report;
    return report;
}

// The report as the frame generation log's records (live_settings 1280 to 1283,
// bridge_flight_logger.hpp). A change is told by result=1, a mask
// made or not by 1278; here how each session starts (1280),
// the first images drawn with it (1281) and what it did, soon after them, every
// half minute and when it is turned off (1282, and 1283 per picture size). The
// live watcher's thread alone calls it, a few times a second.
class HudFixTeller {
public:
    // state: 1 on, 0 off, -1 not known yet. now in milliseconds.
    template <typename Event>
    void tell(const HudFixReport& report, int state, std::uint64_t now, Event&& event) noexcept {
        const std::uint32_t sessions = report.sessions.load(std::memory_order_acquire);
        if (sessions == 0 || state < 0) return; // no frame generation, or the ini is not read yet
        const bool on = state > 0;
        if (sessions != sessions_) {
            sessions_ = sessions;
            on_ = on;
            running_ = false;
            did(report, [](std::int64_t, std::uint64_t, std::uint64_t, std::uint64_t) {}); // not this session's
            event(1280, report.session.load(std::memory_order_relaxed), on ? 1U : 0U, 0U);
        }
        if (!running_) {
            const std::uint64_t images = report.images.load(std::memory_order_relaxed);
            if (images != images_) {
                event(1281, images - images_, report.pairs.load(std::memory_order_relaxed) - pairs_, 0U);
                running_ = true;
                next_ = now + 5000U;
            }
        } else if (now >= next_ || (on_ && !on)) {
            did(report, event);
            next_ = now + 30000U;
        }
        on_ = on;
    }

private:
    [[nodiscard]] static constexpr std::uint64_t per_mille(std::uint64_t part, std::uint64_t whole) noexcept {
        const std::uint64_t value = whole == 0U ? 0U : (part * 1000U + whole / 2U) / whole;
        return value < 1000U ? value : 1000U;
    }

    template <typename Event>
    void did(const HudFixReport& report, Event&& event) noexcept {
        const std::uint64_t images = report.images.load(std::memory_order_relaxed);
        const std::uint64_t pairs = report.pairs.load(std::memory_order_relaxed);
        if (images == images_ && pairs == pairs_) return;
        event(1282, images - images_, pairs - pairs_, 0U);
        images_ = images;
        pairs_ = pairs;
        for (std::size_t index = 0; index < report.pictures.size(); ++index) {
            const HudFixReport::Picture& picture = report.pictures[index];
            const std::uint64_t size = picture.size.load(std::memory_order_acquire);
            if (size == 0) break;
            const std::array<std::uint64_t, 6> now{
                picture.views.load(std::memory_order_relaxed), picture.holding.load(std::memory_order_relaxed),
                picture.helmet.load(std::memory_order_relaxed), picture.cockpit.load(std::memory_order_relaxed),
                picture.tiles.load(std::memory_order_relaxed), picture.all_tiles.load(std::memory_order_relaxed)};
            std::array<std::uint64_t, 6> since{};
            for (std::size_t value = 0; value < now.size(); ++value) since[value] = now[value] - seen_[index][value];
            seen_[index] = now;
            if (since[0] == 0) continue;
            event(1283, size, since[0], per_mille(since[1], since[0]) | (per_mille(since[2], since[0]) << 16U) |
                (per_mille(since[3], since[0]) << 32U) | (per_mille(since[4], since[5]) << 48U));
        }
    }

    std::uint32_t sessions_{};
    bool on_{};
    bool running_{}; // 1281 told in this session
    std::uint64_t images_{}, pairs_{}, next_{};
    std::array<std::array<std::uint64_t, 6>, 6> seen_{};
};

} // namespace xrfg
