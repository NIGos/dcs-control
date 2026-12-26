#pragma once
#include <array>
#include <cstddef>
#include <mutex>

namespace cheeky::dcsvr {

// DCS Control: DLSS 5 without foveated DLSS runs the game's upscaling on the private DX12 DLSS. The DLSS 5 key off hands
// the view to the game's own DLSS, on again takes it back, and the history either kept is from the last time it ran: each
// starts again on its first frame. After upscaling the game's own DLSS runs all along (game_drew), so its history is
// current and stays, DLSS 5's does not. A deferred Quad Views focus view stays on the private DLSS and never gets here.
class DcsKeyHandover {
public:
    struct Taken {
        bool from_transport{}; // the view's frame before this one ran on the transport
        bool reset_game{};     // and the game's own DLSS did not run in it
    };
    void transport_frame(const void* const view, const bool game_drew) noexcept {
        std::lock_guard lock(mutex_);
        for (auto& entry : entries_)
            if (entry.view == view) { entry.game_drew = game_drew; return; }
        entries_[next_] = {view, game_drew};
        next_ = (next_ + 1U) % entries_.size(); // the game never releases a finished mission's features
    }
    [[nodiscard]] Taken game_frame(const void* const view) noexcept {
        std::lock_guard lock(mutex_);
        for (auto& entry : entries_) {
            if (entry.view != view) continue;
            const Taken taken{true, !entry.game_drew};
            entry = {};
            return taken;
        }
        return {};
    }

private:
    struct Entry { const void* view{}; bool game_drew{}; };
    std::mutex mutex_;
    std::array<Entry, 16> entries_{};
    std::size_t next_{};
};

} // namespace cheeky::dcsvr
