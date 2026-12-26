#pragma once
// DCS Control (F, Fable audit 2026-12-07): private DLSS features kept across DCS mission loads.
//
// DCS never releases its DLSS features; at every load it creates a new set, and the next create gives back the
// private resources of the previous load's idle views (dcs_release_idle_views, FEATURE_IDLE). With
// DcsReuseFeatures=1 the private D3D12 SR feature and the DLSS-NR feature of such a view are not released there but
// parked here, and the next view that would create a feature with the same creation key on the same device takes the
// parked one instead. Its first evaluation is a history reset (a new view has no history: SR keyChanged/Reset=1, NR
// "no-history"), exactly as the first evaluation of a new feature.
//
// A parked feature is released when:
//   * a view creates a feature that matches no parked one (one parked feature of that device per miss, before the
//     create, so the new feature reuses the memory);
//   * nothing claimed it within dcs_reuse_unclaimed_ms of the first new view after it was parked (a load that needs
//     fewer or different features, DLSS 5 switched off, ...), or within dcs_reuse_max_parked_ms in any case;
//   * the pool is full (dcs_reuse_capacity per kind), the key is off at the next adoption attempt, or the device or
//     runtime is torn down.
// The pool is pure bookkeeping: callers release the payloads it hands back (outside nothing; under their own lock,
// as their own release paths do). GPU work of a parked feature has completed before it is parked (the transport
// drains the view first; NR parks only a view whose recordings are complete).
#include <Windows.h>

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstdint>
#include <deque>
#include <vector>

namespace cheeky::dcsvr {

inline constexpr std::size_t dcs_reuse_capacity = 4U;            // per kind: two focus views, two loads
inline constexpr std::uint64_t dcs_reuse_unclaimed_ms = 10000U;  // after the first new view following a park
inline constexpr std::uint64_t dcs_reuse_max_parked_ms = 120000U; // whatever happens (a long stay in a menu)

// The unclaimed window; DCSVR_REUSE_UNCLAIMED_MS (fixtures only) shortens it.
inline std::uint64_t dcs_reuse_window_ms() noexcept {
    static const std::uint64_t value = [] {
        char text[24]{};
        const auto length = GetEnvironmentVariableA("DCSVR_REUSE_UNCLAIMED_MS", text, sizeof(text));
        if (length == 0U || length >= sizeof(text)) return dcs_reuse_unclaimed_ms;
        const auto parsed = std::strtoull(text, nullptr, 10);
        return parsed > 0U && parsed < dcs_reuse_unclaimed_ms ? static_cast<std::uint64_t>(parsed) : dcs_reuse_unclaimed_ms;
    }();
    return value;
}

// Set by dcs_release_idle_views around a view release when DcsReuseFeatures=1: the release parks instead.
inline thread_local bool dcs_reuse_parking_scope{};

struct DcsReuseParkingScope {
    bool previous{};
    explicit DcsReuseParkingScope(bool enabled) noexcept : previous(dcs_reuse_parking_scope) {
        dcs_reuse_parking_scope = enabled;
    }
    ~DcsReuseParkingScope() { dcs_reuse_parking_scope = previous; }
    DcsReuseParkingScope(const DcsReuseParkingScope&) = delete;
    DcsReuseParkingScope& operator=(const DcsReuseParkingScope&) = delete;
};

// The unclaimed window starts with the first view after a park that has no feature yet (SR or NR, either one arms
// both pools); a pool's expire() releases the entries parked before that moment once the window is over.
inline std::atomic<std::uint64_t> dcs_reuse_last_park_ms{};
inline std::atomic<std::uint64_t> dcs_reuse_armed_ms{};
inline void dcs_reuse_arm(std::uint64_t now_ms) noexcept {
    auto armed = dcs_reuse_armed_ms.load(std::memory_order_acquire);
    if (armed >= dcs_reuse_last_park_ms.load(std::memory_order_acquire) && armed != 0U) return;
    dcs_reuse_armed_ms.compare_exchange_strong(armed, now_ms, std::memory_order_acq_rel);
}

template<class Key, class Payload>
class DcsFeaturePool {
public:
    struct Entry {
        Key key{};
        const void* device{};
        Payload payload{};
        std::uint64_t parked_ms{};
    };
    // False when it was not kept (no memory): the caller releases the payload. Over capacity, the oldest entry is
    // handed back in `evicted`.
    [[nodiscard]] bool park(const Key& key, const void* device, const Payload& payload, std::uint64_t now_ms,
        std::vector<Payload>& evicted) noexcept {
        try {
            entries_.push_back({key, device, payload, now_ms});
        } catch (...) {
            return false;
        }
        auto last = dcs_reuse_last_park_ms.load(std::memory_order_acquire);
        while (last < now_ms && !dcs_reuse_last_park_ms.compare_exchange_weak(last, now_ms, std::memory_order_acq_rel)) {}
        count_.store(entries_.size(), std::memory_order_release);
        while (entries_.size() > dcs_reuse_capacity) {
            try { evicted.push_back(entries_.front().payload); } catch (...) { return true; }
            entries_.pop_front();
        }
        count_.store(entries_.size(), std::memory_order_release);
        return true;
    }
    // The most recently parked entry with this key on this device.
    [[nodiscard]] bool adopt(const Key& key, const void* device, Payload& out, std::uint64_t& parked_ms) noexcept {
        for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
            if (it->device != device || !(it->key == key)) continue;
            out = it->payload;
            parked_ms = it->parked_ms;
            entries_.erase(std::next(it).base());
            count_.store(entries_.size(), std::memory_order_release);
            return true;
        }
        return false;
    }
    // A create that matched nothing: the oldest entry of the device, to release before the create.
    [[nodiscard]] bool take_oldest(const void* device, Payload& out) noexcept {
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->device != device) continue;
            out = it->payload;
            entries_.erase(it);
            count_.store(entries_.size(), std::memory_order_release);
            return true;
        }
        return false;
    }
    // Entries parked before the armed moment once dcs_reuse_unclaimed_ms have passed since it, and entries parked
    // dcs_reuse_max_parked_ms ago. unclaimed_ms: the window (dcs_reuse_unclaimed_ms; tests shorten it).
    void expire(std::uint64_t now_ms, std::vector<Payload>& out,
        std::uint64_t unclaimed_ms = dcs_reuse_window_ms()) noexcept {
        const auto armed = dcs_reuse_armed_ms.load(std::memory_order_acquire);
        const bool window_over = armed != 0U && now_ms >= armed + unclaimed_ms;
        take_if([&](const Entry& entry) {
            return (window_over && entry.parked_ms <= armed) || now_ms >= entry.parked_ms + dcs_reuse_max_parked_ms;
        }, out);
    }
    // Every entry of the device (nullptr: every entry).
    void take_all(const void* device, std::vector<Payload>& out) noexcept {
        take_if([&](const Entry& entry) { return device == nullptr || entry.device == device; }, out);
    }
    [[nodiscard]] std::size_t size() const noexcept { return count_.load(std::memory_order_acquire); }

private:
    template<class Predicate>
    void take_if(Predicate predicate, std::vector<Payload>& out) noexcept {
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (!predicate(*it)) { ++it; continue; }
            try { out.push_back(it->payload); } catch (...) { ++it; continue; }  // kept; retried at the next call
            it = entries_.erase(it);
        }
        count_.store(entries_.size(), std::memory_order_release);
    }
    std::deque<Entry> entries_;
    std::atomic<std::size_t> count_{};  // read without the owner's lock (cheap "anything parked?" checks)
};

}  // namespace cheeky::dcsvr
