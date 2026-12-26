#pragma once

// DCS Control (0156): GPU timers on the layer's copies (G9 of the 2026-12-07
// audit). `[diagnostics] copy_timers=1` with logging on (a developer key; the
// app never writes it). Off, nothing here is created: a copy site pays one
// relaxed load of g_copy_gpu_timing, or nothing where it tests a timer it
// never made.
//
// Each timed copy is bracketed by two timestamps in its own command list, the
// pair resolved into a readback buffer at the end of the bracket. After the
// list is submitted the site arms the pair with the fence value its queue
// signals behind it; a later harvest reads the pairs whose fence has passed
// and adds their time, count and bytes into the process-wide ledger by kind.
// The layer's xrEndFrame harvests every timer (harvest_copy_gpu_timers) and
// takes the ledger once per application frame, writing one copy_gpu record per
// kind that had a copy (bridge_flight_logger.hpp). DCS Control (0214): before,
// only a site's own begin or end-of-frame harvested its timer, so a kind's
// copies were logged late, in bursts, or (a timer no site harvested again)
// not at all.
//
// The times are upper bounds: the opening timestamp completes only after the
// work recorded before it in the same list (and on the queue), so a bracket
// can include some of that work's tail.
//
// A pair is freed only by a harvest (its fence passed), a cancel (its list was
// never submitted, or failed behind a submission on the same queue) or a drop
// (armed on a value whose list was dropped): never because it looks old, so two
// lists never share a pair.
//
// Header-only, so every library of the layer adds to the one ledger.

#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <mutex>
#include <vector>

namespace xrfg {

// What a copy is for. The record's result is this number.
enum class CopyGpuKind : std::uint32_t {
    // The D3D11 bridge: the shared texture into a runtime (or lazy runtime)
    // image, on the layer's binding queue (D3D11BridgeSwapchain).
    bridge = 0,
    // The history capture of an application image (D3D12SwapchainHistory),
    // when it is not read in place.
    history = 1,
    // The real frame into its private ("current") output image, after a
    // pair's synthesis (NVIDIA, FidelityFX, the DLSS-vector path).
    current = 2,
    // A repeated pair: the real frame copied again into a current output.
    repeat = 3,
    // A prime: the first frame of a generation into an output, or the
    // optical flow's seed.
    prime = 4,
    // The HUD symbology's copies: a cleaned copy of a frame, rectangle
    // backups and their restore (DCS Control 0049, 0055).
    hud = 5,
    // The cockpit mask's rectangles (mask, depth, motion, HUD atlases) on the
    // layer's copy queue (CockpitMaskConsumer).
    mask = 6,
};
inline constexpr std::size_t kCopyGpuKinds = 7;

[[nodiscard]] inline const char* copy_gpu_kind_name(CopyGpuKind kind) noexcept {
    switch (kind) {
    case CopyGpuKind::bridge: return "bridge";
    case CopyGpuKind::history: return "history";
    case CopyGpuKind::current: return "current";
    case CopyGpuKind::repeat: return "repeat";
    case CopyGpuKind::prime: return "prime";
    case CopyGpuKind::hud: return "hud";
    case CopyGpuKind::mask: return "mask";
    }
    return "unknown";
}

struct CopyGpuTotals {
    std::int64_t nanoseconds{};
    std::uint64_t count{};
    std::uint64_t bytes{};
    // Copies that went untimed: every pair of their timer in flight.
    std::uint64_t missed{};
};

// Used only with copy_timers on. One lock for the whole record, so a take never
// mixes two adds (a count from one copy, the time of another).
class CopyGpuLedger final {
public:
    void add(CopyGpuKind kind, std::int64_t nanoseconds, std::uint64_t bytes) noexcept {
        std::scoped_lock lock(mutex_);
        CopyGpuTotals& slot = slots_[index(kind)];
        slot.nanoseconds += nanoseconds;
        slot.bytes += bytes;
        ++slot.count;
    }
    void miss(CopyGpuKind kind) noexcept {
        std::scoped_lock lock(mutex_);
        ++slots_[index(kind)].missed;
    }
    // Everything added for `kind` since the last take, and zeroed.
    [[nodiscard]] CopyGpuTotals take(CopyGpuKind kind) noexcept {
        std::scoped_lock lock(mutex_);
        CopyGpuTotals& slot = slots_[index(kind)];
        const CopyGpuTotals totals = slot;
        slot = {};
        return totals;
    }

private:
    [[nodiscard]] static std::size_t index(CopyGpuKind kind) noexcept {
        const auto value = static_cast<std::size_t>(kind);
        return value < kCopyGpuKinds ? value : 0;
    }
    std::mutex mutex_;
    std::array<CopyGpuTotals, kCopyGpuKinds> slots_{};
};

// Set by the flight logger's initialize from `[diagnostics] copy_timers`
// (logging on), cleared at its shutdown. Timers are made only while it is set.
inline std::atomic<bool> g_copy_gpu_timing{false};
inline CopyGpuLedger g_copy_gpu_ledger;

[[nodiscard]] inline bool copy_gpu_timing() noexcept {
    return g_copy_gpu_timing.load(std::memory_order_relaxed);
}

class CopyGpuTimer;

// DCS Control (0214): every initialized timer of the process, for
// harvest_copy_gpu_timers. Lock order: this list's mutex, then a timer's.
// Never destroyed (timers may outlive static destruction at exit).
struct CopyGpuTimerList {
    std::mutex mutex;
    std::vector<CopyGpuTimer*> timers;
};
[[nodiscard]] inline CopyGpuTimerList& copy_gpu_timer_list() noexcept {
    static CopyGpuTimerList* list = new CopyGpuTimerList;
    return *list;
}

// The bytes a copy of the whole resource moves (all subresources), as the
// device lays them out for a copy; 0 when unknown.
[[nodiscard]] inline std::uint64_t copy_gpu_bytes(
    ID3D12Device* device, ID3D12Resource* resource) noexcept {
    if (device == nullptr || resource == nullptr) {
        return 0;
    }
    const D3D12_RESOURCE_DESC description = resource->GetDesc();
    if (description.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
        return description.Width;
    }
    const UINT subresources = static_cast<UINT>(description.MipLevels) *
        (description.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D
                ? 1U
                : static_cast<UINT>(description.DepthOrArraySize));
    UINT64 total = 0;
    device->GetCopyableFootprints(
        &description, 0, subresources == 0 ? 1 : subresources, 0, nullptr, nullptr,
        nullptr, &total);
    return total == (std::numeric_limits<UINT64>::max)() ? 0 : total;
}

// A box of a 2D texture: width x height x the format's bytes per texel (one
// slice), from the resource's own copy footprint of its first subresource.
[[nodiscard]] inline std::uint64_t copy_gpu_box_bytes(
    ID3D12Device* device, ID3D12Resource* resource, const D3D12_BOX& box) noexcept {
    if (device == nullptr || resource == nullptr || box.right <= box.left ||
        box.bottom <= box.top) {
        return 0;
    }
    const D3D12_RESOURCE_DESC description = resource->GetDesc();
    if (description.Width == 0 || description.Height == 0) {
        return 0;
    }
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT rows = 0;
    UINT64 row_bytes = 0;
    device->GetCopyableFootprints(&description, 0, 1, 0, &footprint, &rows, &row_bytes, nullptr);
    const std::uint64_t texel = row_bytes / description.Width;
    return texel * static_cast<std::uint64_t>(box.right - box.left) *
        static_cast<std::uint64_t>(box.bottom - box.top) *
        static_cast<std::uint64_t>(box.back > box.front ? box.back - box.front : 1U);
}

// Timestamp pairs for the copies of one queue. All members are thread-safe.
class CopyGpuTimer final {
public:
    static constexpr std::uint32_t kNone = (std::numeric_limits<std::uint32_t>::max)();

    // `type` the command lists' type (DIRECT, COMPUTE or COPY; a COPY queue
    // only where the device can time it); `queue` for its timestamp
    // frequency. False (and the timer stays unready: every begin answers
    // kNone) when either is refused.
    bool initialize(
        ID3D12Device* device,
        ID3D12CommandQueue* queue,
        D3D12_COMMAND_LIST_TYPE type,
        std::uint32_t pairs = 32) noexcept {
        enlist(); // DCS Control (0214): before the timer's own lock
        std::scoped_lock lock(mutex_);
        reset_locked();
        if (device == nullptr || queue == nullptr || pairs == 0) {
            return false;
        }
        D3D12_QUERY_HEAP_TYPE heap_type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        if (type == D3D12_COMMAND_LIST_TYPE_COPY) {
            D3D12_FEATURE_DATA_D3D12_OPTIONS3 options{};
            if (FAILED(device->CheckFeatureSupport(
                    D3D12_FEATURE_D3D12_OPTIONS3, &options, sizeof(options))) ||
                !options.CopyQueueTimestampQueriesSupported) {
                return false;
            }
            heap_type = D3D12_QUERY_HEAP_TYPE_COPY_QUEUE_TIMESTAMP;
        }
        UINT64 frequency = 0;
        if (FAILED(queue->GetTimestampFrequency(&frequency)) || frequency == 0) {
            return false;
        }
        try {
            entries_.assign(pairs, Entry{});
        } catch (...) {
            return false;
        }
        D3D12_QUERY_HEAP_DESC heap_description{};
        heap_description.Type = heap_type;
        heap_description.Count = 2U * pairs;
        heap_description.NodeMask = queue->GetDesc().NodeMask;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = 2ULL * pairs * sizeof(std::uint64_t);
        buffer.Height = 1;
        buffer.DepthOrArraySize = 1;
        buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        void* mapped = nullptr;
        if (FAILED(device->CreateQueryHeap(&heap_description, IID_PPV_ARGS(heap_.GetAddressOf()))) ||
            FAILED(device->CreateCommittedResource(
                &heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(readback_.GetAddressOf()))) ||
            FAILED(readback_->Map(0, nullptr, &mapped)) || mapped == nullptr) {
            reset_locked();
            return false;
        }
        ticks_ = static_cast<const std::uint64_t*>(mapped);
        frequency_ = frequency;
        return true;
    }

    [[nodiscard]] bool ready() const noexcept {
        std::scoped_lock lock(mutex_);
        return ticks_ != nullptr;
    }

    // The bracket's start, before the copy (and its barriers) in `list`.
    // kNone: untimed (no timer, or every pair still in flight: counted as
    // missed when the site arms it).
    [[nodiscard]] std::uint32_t begin(ID3D12GraphicsCommandList* list) noexcept {
        if (list == nullptr) {
            return kNone;
        }
        std::scoped_lock lock(mutex_);
        if (ticks_ == nullptr) {
            return kNone;
        }
        std::uint32_t found = find_free_locked();
        if (found == kNone) {
            harvest_locked();
            found = find_free_locked();
        }
        if (found == kNone) {
            return kNone;
        }
        Entry& entry = entries_[found];
        entry = {};
        entry.state = State::recorded;
        list->EndQuery(heap_.Get(), heap_type(), 2U * found);
        return found;
    }

    // The bracket's end, after the copy (and its barriers), with the resolve.
    void end(ID3D12GraphicsCommandList* list, std::uint32_t token) noexcept {
        if (list == nullptr || token == kNone) {
            return;
        }
        std::scoped_lock lock(mutex_);
        if (ticks_ == nullptr || token >= entries_.size() ||
            entries_[token].state != State::recorded) {
            return;
        }
        list->EndQuery(heap_.Get(), heap_type(), 2U * token + 1U);
        list->ResolveQueryData(
            heap_.Get(), heap_type(), 2U * token, 2, readback_.Get(),
            2ULL * token * sizeof(std::uint64_t));
        entries_[token].state = State::ended;
    }

    // The list holding the bracket went to the queue, which signals `value`
    // on `fence` behind it. `bytes` what the bracket copies. A kNone token
    // counts a missed copy of `kind`; a bracket whose end was never recorded
    // (a failure between the two) is freed unread.
    void arm(
        std::uint32_t token,
        CopyGpuKind kind,
        std::uint64_t bytes,
        ID3D12Fence* fence,
        std::uint64_t value) noexcept {
        if (token == kNone) {
            if (copy_gpu_timing()) {
                g_copy_gpu_ledger.miss(kind);
            }
            return;
        }
        std::scoped_lock lock(mutex_);
        if (token >= entries_.size() || entries_[token].state != State::ended ||
            fence == nullptr || value == 0) {
            if (token < entries_.size()) {
                entries_[token] = {};
            }
            return;
        }
        Entry& entry = entries_[token];
        entry.state = State::armed;
        entry.kind = kind;
        entry.bytes = bytes;
        entry.fence = fence;
        entry.value = value;
    }

    // A bracket recorded into a list that will not be submitted (or that was
    // submitted with no fence value to arm it on: later lists on the same
    // queue run after it, so its pair can be reused at once).
    void cancel(std::uint32_t token) noexcept {
        if (token == kNone) {
            return;
        }
        std::scoped_lock lock(mutex_);
        if (token < entries_.size() &&
            (entries_[token].state == State::recorded || entries_[token].state == State::ended)) {
            entries_[token] = {};
        }
    }

    // Armed pairs whose list will never run although `value` was armed for
    // it (a deferred list dropped before submission): freed unread, since the
    // fence may still pass `value` with later work while their timestamps are
    // stale. Returns how many were dropped.
    std::uint32_t drop_armed(ID3D12Fence* fence, std::uint64_t value) noexcept {
        std::scoped_lock lock(mutex_);
        std::uint32_t dropped = 0;
        for (Entry& entry : entries_) {
            if (entry.state == State::armed && entry.fence.Get() == fence && entry.value == value) {
                entry = {};
                ++dropped;
            }
        }
        return dropped;
    }

    // Every armed pair whose fence has passed, into the ledger. Also from
    // harvest_copy_gpu_timers, each xrEndFrame (0214).
    void harvest() noexcept {
        std::scoped_lock lock(mutex_);
        harvest_locked();
    }

    // Tests: pairs recorded and not yet armed or cancelled.
    [[nodiscard]] std::uint32_t test_recorded() const noexcept {
        std::scoped_lock lock(mutex_);
        std::uint32_t recorded = 0;
        for (const Entry& entry : entries_) {
            recorded += entry.state == State::recorded || entry.state == State::ended ? 1U : 0U;
        }
        return recorded;
    }

    // Tests: pairs armed and not yet harvested.
    [[nodiscard]] std::uint32_t test_armed() const noexcept {
        std::scoped_lock lock(mutex_);
        std::uint32_t armed = 0;
        for (const Entry& entry : entries_) {
            armed += entry.state == State::armed ? 1U : 0U;
        }
        return armed;
    }

private:
    // DCS Control (0214): into copy_gpu_timer_list, once (no timer lock held).
    void enlist() noexcept {
        try {
            auto& list = copy_gpu_timer_list();
            std::scoped_lock lock(list.mutex);
            for (const CopyGpuTimer* timer : list.timers) {
                if (timer == this) {
                    return;
                }
            }
            list.timers.push_back(this);
        } catch (...) {
        }
    }
    void delist() noexcept {
        auto& list = copy_gpu_timer_list();
        std::scoped_lock lock(list.mutex);
        for (auto found = list.timers.begin(); found != list.timers.end(); ++found) {
            if (*found == this) {
                list.timers.erase(found);
                return;
            }
        }
    }

    // recorded: the opening timestamp is in a list; ended: the closing one
    // and the resolve too; armed: submitted, waiting for its fence value.
    enum class State : std::uint8_t { free, recorded, ended, armed };
    struct Entry {
        State state{State::free};
        CopyGpuKind kind{CopyGpuKind::bridge};
        std::uint64_t bytes{};
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        std::uint64_t value{};
    };

    [[nodiscard]] D3D12_QUERY_TYPE heap_type() const noexcept {
        return D3D12_QUERY_TYPE_TIMESTAMP;
    }

    // A recorded pair is never taken back here, however old: its list may
    // still be waiting for its submission (every site cancels or arms what it
    // recorded, the synthesizer's slots at their next reset).
    [[nodiscard]] std::uint32_t find_free_locked() const noexcept {
        for (std::uint32_t index = 0; index < entries_.size(); ++index) {
            if (entries_[index].state == State::free) {
                return index;
            }
        }
        return kNone;
    }

    void harvest_locked() noexcept {
        if (ticks_ == nullptr) {
            return;
        }
        for (std::uint32_t index = 0; index < entries_.size(); ++index) {
            Entry& entry = entries_[index];
            if (entry.state != State::armed) {
                continue;
            }
            const std::uint64_t completed = entry.fence->GetCompletedValue();
            if (completed == (std::numeric_limits<std::uint64_t>::max)()) {
                entry = {}; // removed device: nothing to read
                continue;
            }
            if (completed < entry.value) {
                continue;
            }
            const std::uint64_t begin_tick = ticks_[2U * index];
            const std::uint64_t end_tick = ticks_[2U * index + 1U];
            if (end_tick >= begin_tick && end_tick != 0) {
                const auto nanoseconds = static_cast<std::int64_t>(
                    static_cast<long double>(end_tick - begin_tick) * 1'000'000'000.0L /
                    static_cast<long double>(frequency_));
                g_copy_gpu_ledger.add(entry.kind, nanoseconds, entry.bytes);
            }
            entry = {};
        }
    }

    void reset_locked() noexcept {
        if (readback_ && ticks_ != nullptr) {
            const D3D12_RANGE none{0, 0};
            readback_->Unmap(0, &none);
        }
        ticks_ = nullptr;
        readback_.Reset();
        heap_.Reset();
        entries_.clear();
        frequency_ = 0;
    }

    mutable std::mutex mutex_;
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> heap_;
    Microsoft::WRL::ComPtr<ID3D12Resource> readback_;
    const std::uint64_t* ticks_{};
    std::uint64_t frequency_{};
    std::vector<Entry> entries_;

public:
    CopyGpuTimer() = default;
    ~CopyGpuTimer() {
        delist(); // DCS Control (0214): before the timer's own lock
        std::scoped_lock lock(mutex_);
        reset_locked();
    }
    CopyGpuTimer(const CopyGpuTimer&) = delete;
    CopyGpuTimer& operator=(const CopyGpuTimer&) = delete;
};

// DCS Control (0214): every timer's armed pairs whose fence has passed, into
// the ledger: the layer's xrEndFrame, before it takes the ledger.
inline void harvest_copy_gpu_timers() noexcept {
    auto& list = copy_gpu_timer_list();
    std::scoped_lock lock(list.mutex);
    for (CopyGpuTimer* timer : list.timers) {
        timer->harvest();
    }
}

// Tests: how many timers harvest_copy_gpu_timers reaches.
[[nodiscard]] inline std::size_t test_copy_gpu_timer_count() noexcept {
    auto& list = copy_gpu_timer_list();
    std::scoped_lock lock(list.mutex);
    return list.timers.size();
}

} // namespace xrfg
