// DCS Control (0031): the cockpit mask consumer (see xrfg/cockpit_mask.hpp).
//
// The producer (DCS Control's engine module, R65 v1) writes a 1024-byte block
// under a seqlock and three R8 atlases with a timeline fence, all NT handles
// of this process. Each frame's mask is copied out of its slot at once, on a
// copy queue of our own that waits on the producer's fence on the GPU, into a
// private texture the synthesis then reads at its own pace: the producer's
// slot is free again as soon as the copy has run (and the release fence, when
// the producer offers one, tells it exactly when).

//
// DCS Control (0035): with [ofxr] cockpit_depth the depth companion
// (Local\DcsVrCockpitDepth_v1, R68 Stage 1) the same way: its block opened
// once the mask's is, its reader heartbeat stored beside the mask's, its slot
// paired with the mask slot already chosen (same index, seq and generation)
// and copied on the same queue in the same list, after the same wait (one
// fence covers both) and before the same release. Anything missing or failed
// is that frame without depth: its mask alone.
//
// DCS Control (0036): with [ofxr] dcs_motion DCS's motion vectors
// (Local\DcsVrMotion_v1, R70 Stage 2, revision 2) the same way: the block
// opened once the mask's is, its own reader heartbeat stored beside the
// mask's, its slot paired with the mask slot (same index, seq, generation and
// fence), its MV and class rects copied in the same list after the same wait
// and before the same release. Only slots whose MVs are proven (jitter_free or
// includes_jitter, and sky_is_infinity), not reset and not late are handed on;
// anything else is that frame without MVs: the optical flow, as before.
//
// DCS Control (0057): 0039's content time (R74a SlotTime) is no longer read
// from the companions' headers; the contracts keep the fields.
//
// DCS Control (0049): with [ofxr] hud_symbology the HUD / helmet symbology
// (Local\DcsVrSymbology_v1, R89 v1) the same way as the motion vectors: the
// block opened once the mask's is, its own reader heartbeat (offset 2040)
// stored beside the mask's, its slot paired with the mask slot (same index,
// seq, generation and fence), the present views' windows of its emission and
// class atlases copied in the same list after the same wait and before the
// same release; its set kept while the export is off with the same
// generation (0044). A view that overflowed is not present (consumer rule
// 1); anything missing is that frame without symbology: composed as before.

#include "xrfg/cockpit_mask.hpp"
#include "xrfg/copy_gpu_timer.hpp" // DCS Control (0156)
#include "xrfg/dcsvr_cockpit_depth.h"
#include "xrfg/dcsvr_cockpit_mask.h"
#include "xrfg/dcsvr_motion.h" // DCS Control (0036)
#include "xrfg/dcsvr_pupil_fov.h" // DCS Control (0132)
#include "xrfg/dcsvr_symbology.h" // DCS Control (0049)
#include "xrfg/helmet_head_lock.hpp" // DCS Control (0246): the wide atlas given up
#include "xrfg/hud_symbology.hpp" // DCS Control (0054): the allocation record
#include "xrfg/pair_busy.hpp" // DCS Control (0226): wait_fence_event

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <optional>

namespace xrfg {

using Microsoft::WRL::ComPtr;
namespace cm = dcsvr_cockpit_mask;
namespace cd = dcsvr_cockpit_depth; // DCS Control (0035)
namespace cmv = dcsvr_motion; // DCS Control (0036)
namespace csy = dcsvr_symbology; // DCS Control (0049)

void D3D12CockpitMaskFrame::note_reader(ID3D12Fence* fence, std::uint64_t value) noexcept {
    if (fence == nullptr || value == 0) {
        return;
    }
    try {
        std::scoped_lock lock(mutex_);
        for (auto& reader : readers_) {
            if (reader.first.Get() == fence) {
                reader.second = std::max(reader.second, value);
                return;
            }
        }
        readers_.emplace_back(fence, value);
    } catch (...) {
    }
}

bool D3D12CockpitMaskFrame::readers_complete() noexcept {
    try {
        std::scoped_lock lock(mutex_);
        readers_.erase(
            std::remove_if(readers_.begin(), readers_.end(),
                [](const auto& reader) {
                    // A removed device reports UINT64_MAX: nothing runs there.
                    return reader.first->GetCompletedValue() >= reader.second;
                }),
            readers_.end());
        return readers_.empty();
    } catch (...) {
        return false;
    }
}

void D3D12CockpitMaskFrame::clear_readers() noexcept {
    try {
        std::scoped_lock lock(mutex_);
        readers_.clear();
    } catch (...) {
    }
}

namespace {

[[nodiscard]] std::int64_t qpc_now() noexcept {
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return counter.QuadPart;
}

constexpr std::uint64_t kStatsLogMilliseconds = 10000;
// DCS Control (0143): a lookup miss (no slot) is described at most this often,
// and only within this long of the last frame that paired (a session that
// pairs and drops the odd frame, not F10 or a pause, where none pair).
constexpr std::uint64_t kMissLogMilliseconds = 100;
constexpr std::uint64_t kMissLogPairedWithinMilliseconds = 1000;

// The reader heartbeat (R67): "masks wanted", the header's reader_heartbeat().
void store_reader_heartbeat(void* block, std::int64_t qpc) noexcept {
    cm::reader_heartbeat(static_cast<cm::Header*>(block), qpc);
}

// DCS Control (0035): "depth wanted", the depth header's own.
void store_depth_reader_heartbeat(void* block, std::int64_t qpc) noexcept {
    cd::reader_heartbeat(static_cast<cd::Header*>(block), qpc);
}

// DCS Control (0036): "motion vectors wanted", the motion header's own.
void store_motion_reader_heartbeat(void* block, std::int64_t qpc) noexcept {
    cmv::reader_heartbeat(static_cast<cmv::Header*>(block), qpc);
}

// DCS Control (0049): "symbology wanted", the symbology header's own.
void store_hud_reader_heartbeat(void* block, std::int64_t qpc) noexcept {
    csy::reader_heartbeat(static_cast<csy::Header*>(block), qpc);
}

// DCS Control (0226, audit F10): "no longer wanted" clears the heartbeat only if it is still this reader's own last
// stamp. A second reader of the same block (hb_reader.ps1, another session) may have stored a newer one since; storing
// 0 over it made the producer idle until that reader's next store (a self-healing gap of masks, depth or vectors).
template <typename Header, typename Accessor>
void clear_own_heartbeat(void* block, std::int64_t own, Accessor accessor) noexcept {
    auto expected = static_cast<std::uint64_t>(own);
    accessor(static_cast<Header*>(block)).compare_exchange_strong(expected, 0, std::memory_order_release,
        std::memory_order_relaxed);
}

[[nodiscard]] bool finite4(const float (&values)[4]) noexcept {
    return std::isfinite(values[0]) && std::isfinite(values[1]) && std::isfinite(values[2]) &&
        std::isfinite(values[3]);
}

// DCS Control (0044): the export off (header_flags::active clear) with the
// generation the reader opened, in its process and on its adapter: the
// producer keeps its textures, fences and NT handles while off and
// republishes the same generation when on again, so the opened set is kept
// (nothing paired or copied while off) and never imported again. Every
// import of a shared NT handle (D3D11 or D3D12 reader, the same allocation or
// a new one) adds its size to the process's "Dedicated Usage" for good, even
// once released (xrfg_cockpit_mask_import_bench); the memory itself is freed.
template <typename Header>
[[nodiscard]] bool inactive_same_generation(const Header& header, std::uint32_t magic, std::uint32_t version,
    std::uint32_t active, std::uint32_t generation, DWORD process_id, std::uint64_t adapter_luid) noexcept {
    return header.magic == magic && header.version == version && (header.flags & active) == 0 &&
        header.generation != 0 && header.generation == generation && header.ownerPid == process_id &&
        header.adapterLuid == adapter_luid;
}

// DCS Control (0097): a block's handles that failed to open are tried again
// at most once a retry interval for the same generation. They were tried on
// every acquire (every frame): up to five OpenSharedHandle calls a frame on
// the render path for as long as the producer's handles stayed unusable. A
// new generation is tried at once.
struct OpenBackoff {
    bool armed{};
    std::uint32_t generation{};
    std::uint64_t retry_at_ms{};

    [[nodiscard]] bool waiting(std::uint32_t header_generation, std::uint64_t now_ms) const noexcept {
        return armed && header_generation == generation && now_ms < retry_at_ms;
    }
    void failed(std::uint32_t header_generation, std::uint64_t now_ms, std::uint32_t interval_ms) noexcept {
        armed = true;
        generation = header_generation;
        retry_at_ms = now_ms + interval_ms;
    }
    void clear() noexcept { armed = false; }
};

}  // namespace

struct CockpitMaskConsumer::Impl {
    struct Opened {
        std::uint32_t generation{};
        std::array<ComPtr<ID3D12Resource>, cm::slot_count> textures{};
        ComPtr<ID3D12Fence> fence;
        ComPtr<ID3D12Fence> release_fence;
        std::uint32_t atlas_width{};
        std::uint32_t atlas_height{};
        // The last copy that read these textures.
        std::uint64_t last_use_copy_value{};
    };

    struct RingEntry {
        std::shared_ptr<D3D12CockpitMaskFrame> frame;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        std::uint64_t copy_value{};
        std::uint32_t width{};
        std::uint32_t height{};
    };

    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    // DCS Control (0156): the copies' GPU timer, with copy_timers only.
    std::unique_ptr<CopyGpuTimer> copy_timer;
    ComPtr<ID3D12Fence> copy_fence;
    // Signalled by the copy queue alone, after copy_fence: what has really
    // run there (a stall signals copy_fence from the CPU to release the
    // synthesis, never this one).
    ComPtr<ID3D12Fence> done_fence;
    HANDLE fence_event{};
    std::uint64_t next_copy_value{1};
    std::uint64_t last_copy_value{};
    std::int64_t last_copy_qpc{};
    std::int64_t qpc_frequency{1};
    std::uint64_t adapter_luid{};
    DWORD process_id{};
    Logger logger;
    CockpitMaskConsumerOptions options;
    std::wstring name;

    HANDLE mapping{};
    const cm::Header* block{};
    // The same view, when it could be mapped writable: the reader heartbeat.
    void* writable_block{};
    std::int64_t last_heartbeat_qpc{};
    std::uint64_t next_open_ms{};

    std::optional<Opened> opened;
    std::vector<Opened> retired;
    std::uint32_t open_failure_logged_generation{};
    OpenBackoff open_backoff; // DCS Control (0097)
    std::vector<RingEntry> ring;
    std::uint32_t next_ring{};
    std::shared_ptr<D3D12CockpitMaskFrame> last_frame;
    std::int64_t last_display_time{};
    std::uint64_t last_release_value{};
    // DCS Control (0041): the generation and newestMaskSeq of the last
    // consistent, usable header (released from when the header is busy).
    std::uint32_t last_header_generation{};
    std::uint64_t last_header_newest_seq{};
    bool stalled{};
    // DCS Control (0040): a stall that never ends (the device removed, a
    // fence signal failed); otherwise when the last one started (QPC) and
    // how long it holds at least, ms (see stall_recovery_milliseconds).
    bool stall_permanent{};
    std::int64_t stall_qpc{};
    std::uint64_t stall_hold_ms{};

    CockpitMaskConsumerStats stats{};
    // Logging: presence from what the last second saw.
    std::uint64_t last_paired_ms{};
    std::uint64_t last_usable_ms{};
    // DCS Control (0143): the last miss described (result=25), and the
    // misses since that were not.
    std::uint64_t last_miss_log_ms{};
    std::uint64_t misses_unlogged{};
    std::uint64_t last_block_ms{};
    CockpitMaskPresence logged_presence{CockpitMaskPresence::absent};
    std::uint64_t last_presence_log_ms{};
    std::uint64_t last_stats_log_ms{};
    CockpitMaskConsumerStats stats_at_log{};
    // DCS Control (0034): what the synthesis did with the masks (every frame
    // handed out points here), logged and started over with the ten second
    // counters.
    std::shared_ptr<CockpitMaskPairCounters> pair_counters =
        std::make_shared<CockpitMaskPairCounters>();
    mutable std::mutex mutex;

    // DCS Control (0035): the depth companion, opened only with
    // options.cockpit_depth and once the mask's block is.
    struct DepthOpened {
        std::uint32_t generation{};
        std::array<ComPtr<ID3D12Resource>, cd::slot_count> textures{};
        std::uint32_t atlas_width{};
        std::uint32_t atlas_height{};
        std::uint64_t last_use_copy_value{};
    };
    // What one frame's depth pairing found: the producer's slot texture to
    // copy and the eyes' views, or why there is none.
    struct DepthPairing {
        CockpitDepthLookup result{CockpitDepthLookup::none};
        ID3D12Resource* source{};
        std::array<D3D12CockpitDepthView, 2> views{};
        std::array<D3D12CockpitDepthView, 2> focus_views{}; // foveated layers
        std::uint64_t space{};
    };
    std::wstring depth_name;
    HANDLE depth_mapping{};
    const cd::Header* depth_block{};
    void* depth_writable_block{};
    std::int64_t depth_last_heartbeat_qpc{};
    std::uint64_t depth_next_open_ms{};
    std::optional<DepthOpened> depth_opened;
    std::vector<DepthOpened> depth_retired;
    std::uint32_t depth_open_failure_logged_generation{};
    OpenBackoff depth_open_backoff; // DCS Control (0097)

    // DCS Control (0036): the motion block, opened only with
    // options.dcs_motion and once the mask's block is.
    struct MotionOpened {
        std::uint32_t generation{};
        std::array<ComPtr<ID3D12Resource>, cmv::slot_count> textures{};
        std::array<ComPtr<ID3D12Resource>, cmv::slot_count> class_textures{};
        bool with_class{};
        std::uint32_t atlas_width{};
        std::uint32_t atlas_height{};
        std::uint64_t last_use_copy_value{};
        // DCS Control (0128): with options.dcs_motion_focus, the depth
        // planes (contract revision 4) where the producer shares them.
        std::array<ComPtr<ID3D12Resource>, cmv::slot_count> depth_textures{};
        bool with_depth{};
    };
    // What one frame's motion pairing found.
    struct MotionPairing {
        CockpitMotionLookup result{CockpitMotionLookup::none};
        ID3D12Resource* source{};
        ID3D12Resource* class_source{};
        std::array<D3D12DcsMotionView, 2> views{};
        // DCS Control (0128): the focus views (eyes 0, 1 = producer views 2,
        // 3) and the depth plane, with options.dcs_motion_focus only.
        std::array<D3D12DcsMotionView, 2> focus_views{};
        ID3D12Resource* depth_source{};
        bool focus_refused{};
        std::int64_t previous_display_time{};
        std::uint32_t slot_flags{};
        bool partial{};
        D3D12_BOX box{};
    };
    std::wstring motion_name;
    HANDLE motion_mapping{};
    const cmv::Header* motion_block{};
    void* motion_writable_block{};
    std::int64_t motion_last_heartbeat_qpc{};
    std::uint64_t motion_next_open_ms{};
    std::optional<MotionOpened> motion_opened;
    std::vector<MotionOpened> motion_retired;
    std::uint32_t motion_open_failure_logged_generation{};
    OpenBackoff motion_open_backoff; // DCS Control (0097)
    std::uint32_t motion_depth_reopened_generation{}; // DCS Control (0128)

    // DCS Control (0049): the symbology block, opened only with
    // options.hud_symbology and once the mask's block is.
    struct HudOpened {
        std::uint32_t generation{};
        std::array<ComPtr<ID3D12Resource>, csy::slot_count> textures{};
        std::array<ComPtr<ID3D12Resource>, csy::slot_count> class_textures{};
        std::uint32_t atlas_width{};
        std::uint32_t atlas_height{};
        std::uint64_t last_use_copy_value{};
    };
    // What one frame's symbology pairing found: the producer's slot
    // textures, the frame's views and eyes, and per present view the window
    // to copy (the same box in both atlases).
    struct HudPairing {
        CockpitHudLookup result{CockpitHudLookup::none};
        ID3D12Resource* source{};
        ID3D12Resource* class_source{};
        D3D12HudSymbology symbology{};
        std::array<D3D12_BOX, csy::max_views> boxes{};
        UINT box_count{};
    };
    std::wstring hud_name;
    HANDLE hud_mapping{};
    const csy::Header* hud_block{};
    void* hud_writable_block{};
    std::int64_t hud_last_heartbeat_qpc{};
    std::uint64_t hud_next_open_ms{};
    std::optional<HudOpened> hud_opened;
    std::vector<HudOpened> hud_retired;
    std::uint32_t hud_open_failure_logged_generation{};
    OpenBackoff hud_open_backoff; // DCS Control (0097)
    // DCS Control (0054): the bytes of the frames' private symbology copies
    // and of the producer atlases opened (result=22's owner total).
    std::uint64_t hud_copy_bytes{};
    std::uint64_t hud_import_bytes{};
    // DCS Control (0132): the pupil shift layer's FOV pairs
    // (Local\DcsVrPupilFov_v1, the same suffix; read-only), looked for at
    // most once a retry interval while missing, and the copy read into.
    std::wstring pupil_name;
    HANDLE pupil_mapping{};
    const dcsvr_pupil_fov::Block* pupil_block{};
    std::uint64_t pupil_next_open_ms{};
    dcsvr_pupil_fov::Block pupil_copy{};

    ~Impl() {
        stop_heartbeat();
        if (pupil_block != nullptr) { // DCS Control (0132)
            UnmapViewOfFile(pupil_block);
        }
        if (pupil_mapping != nullptr) {
            CloseHandle(pupil_mapping);
        }
        if (hud_block != nullptr) { // DCS Control (0049)
            UnmapViewOfFile(hud_block);
        }
        if (hud_mapping != nullptr) {
            CloseHandle(hud_mapping);
        }
        if (motion_block != nullptr) { // DCS Control (0036)
            UnmapViewOfFile(motion_block);
        }
        if (motion_mapping != nullptr) {
            CloseHandle(motion_mapping);
        }
        if (depth_block != nullptr) { // DCS Control (0035)
            UnmapViewOfFile(depth_block);
        }
        if (depth_mapping != nullptr) {
            CloseHandle(depth_mapping);
        }
        if (block != nullptr) {
            UnmapViewOfFile(block);
        }
        if (mapping != nullptr) {
            CloseHandle(mapping);
        }
        if (fence_event != nullptr) {
            CloseHandle(fence_event);
        }
    }

    void log(std::int64_t result, std::uint64_t a, std::uint64_t b, std::uint64_t c) noexcept {
        if (!logger) {
            return;
        }
        try {
            logger(result, a, b, c);
        } catch (...) {
        }
    }

    [[nodiscard]] std::uint64_t completed_copies() const noexcept {
        return done_fence ? done_fence->GetCompletedValue() : 0;
    }

    // Waits up to `milliseconds` for every copy to complete.
    [[nodiscard]] bool drain(DWORD milliseconds) noexcept {
        if (!done_fence || last_copy_value == 0 || completed_copies() >= last_copy_value) {
            return true;
        }
        if (fence_event == nullptr) {
            return false;
        }
        // DCS Control (0226): the fence is read after every wake (wait_fence_event), as in the composer since 0225:
        // fence_event is auto-reset and a wait that ran out earlier leaves its registration on it, so a stale wake
        // took "drained" for copies still running. A removed device is not drained.
        return xrfg::wait_fence_event(done_fence.Get(), fence_event, last_copy_value, milliseconds) == S_OK;
    }

    // "No masks wanted": the producer idles at once instead of after 2 s.
    void stop_heartbeat() noexcept {
        // DCS Control (0226): each clear only takes back this reader's own stamp (clear_own_heartbeat).
        if (writable_block != nullptr && last_heartbeat_qpc != 0) {
            clear_own_heartbeat<cm::Header>(writable_block, last_heartbeat_qpc,
                [](cm::Header* h) -> auto& { return cm::reader_heartbeat_of(h); });
            ++stats.heartbeats_stopped;
        }
        last_heartbeat_qpc = 0;
        // DCS Control (0035): and "no depth wanted".
        if (depth_writable_block != nullptr && depth_last_heartbeat_qpc != 0) {
            clear_own_heartbeat<cd::Header>(depth_writable_block, depth_last_heartbeat_qpc,
                [](cd::Header* h) -> auto& { return cd::reader_heartbeat_of(h); });
        }
        depth_last_heartbeat_qpc = 0;
        // DCS Control (0036): and "no motion vectors wanted".
        if (motion_writable_block != nullptr && motion_last_heartbeat_qpc != 0) {
            clear_own_heartbeat<cmv::Header>(motion_writable_block, motion_last_heartbeat_qpc,
                [](cmv::Header* h) -> auto& { return cmv::reader_heartbeat_of(h); });
        }
        motion_last_heartbeat_qpc = 0;
        // DCS Control (0049): and "no symbology wanted".
        if (hud_writable_block != nullptr && hud_last_heartbeat_qpc != 0) {
            clear_own_heartbeat<csy::Header>(hud_writable_block, hud_last_heartbeat_qpc,
                [](csy::Header* h) -> auto& { return csy::reader_heartbeat_of(h); });
        }
        hud_last_heartbeat_qpc = 0;
        // DCS Control (0043): no lookup may follow (a stall, the end): the
        // retired sets whose copies completed go now.
        drop_retired();
    }

    // "Masks wanted", whatever the header says (the producer starts only
    // after it sees one), at most every kHeartbeatMilliseconds: called only
    // while frame generation consumes masks (acquire), so it stops with it.
    void heartbeat(std::int64_t now) noexcept {
        if (writable_block == nullptr) {
            return;
        }
        const std::int64_t interval =
            qpc_frequency * static_cast<std::int64_t>(options.heartbeat_store_milliseconds) / 1000;
        if (last_heartbeat_qpc != 0 && now - last_heartbeat_qpc < interval) {
            return;
        }
        store_reader_heartbeat(writable_block, now);
        last_heartbeat_qpc = now;
        ++stats.heartbeats_stored;
    }

    // DCS Control (0035): "depth wanted", on the same terms as the mask's
    // (the producer writes depth only while both are fresh).
    void depth_heartbeat(std::int64_t now) noexcept {
        if (depth_writable_block == nullptr) {
            return;
        }
        const std::int64_t interval =
            qpc_frequency * static_cast<std::int64_t>(options.heartbeat_store_milliseconds) / 1000;
        if (depth_last_heartbeat_qpc != 0 && now - depth_last_heartbeat_qpc < interval) {
            return;
        }
        store_depth_reader_heartbeat(depth_writable_block, now);
        depth_last_heartbeat_qpc = now;
        ++stats.depth_heartbeats_stored;
    }

    // DCS Control (0036): "motion vectors wanted", on the same terms.
    void motion_heartbeat(std::int64_t now) noexcept {
        if (motion_writable_block == nullptr) {
            return;
        }
        const std::int64_t interval =
            qpc_frequency * static_cast<std::int64_t>(options.heartbeat_store_milliseconds) / 1000;
        if (motion_last_heartbeat_qpc != 0 && now - motion_last_heartbeat_qpc < interval) {
            return;
        }
        store_motion_reader_heartbeat(motion_writable_block, now);
        motion_last_heartbeat_qpc = now;
        ++stats.motion_heartbeats_stored;
    }

    // DCS Control (0036): the motion block, as the depth's.
    [[nodiscard]] bool open_motion_block(std::uint64_t now_ms) noexcept {
        if (motion_block != nullptr) {
            return true;
        }
        if (motion_next_open_ms != 0 && now_ms < motion_next_open_ms) {
            return false;
        }
        motion_next_open_ms = now_ms + options.retry_milliseconds;
        bool writable = true;
        motion_mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, motion_name.c_str());
        if (motion_mapping == nullptr) {
            writable = false;
            motion_mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, motion_name.c_str());
        }
        if (motion_mapping == nullptr) {
            return false;
        }
        void* view = MapViewOfFile(motion_mapping,
            writable ? FILE_MAP_READ | FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, sizeof(cmv::Header));
        if (view == nullptr) {
            CloseHandle(motion_mapping);
            motion_mapping = nullptr;
            return false;
        }
        motion_block = static_cast<const cmv::Header*>(view);
        motion_writable_block = writable ? view : nullptr;
        motion_last_heartbeat_qpc = 0;
        return true;
    }

    void retire_motion_opened() noexcept {
        if (!motion_opened) {
            return;
        }
        try {
            motion_retired.push_back(std::move(*motion_opened));
        } catch (...) {
            static_cast<void>(drain(1000));
        }
        motion_opened.reset();
    }

    // DCS Control (0036): the MV (and class) textures of `header`'s
    // generation.
    [[nodiscard]] CockpitMotionLookup open_motion_handles(const cmv::Header& header) noexcept {
        MotionOpened next{};
        next.generation = header.generation;
        next.atlas_width = header.atlasW;
        next.atlas_height = header.atlasH;
        next.with_class = (header.flags & cmv::header_flags::class_atlas) != 0 &&
            header.classFormat == cmv::format_r8_uint;
        const auto failed = [&](HRESULT result, std::uint64_t which) {
            if (motion_open_failure_logged_generation != header.generation) {
                motion_open_failure_logged_generation = header.generation;
                log(14, static_cast<std::uint32_t>(result), which, header.generation);
            }
            return CockpitMotionLookup::open_failed;
        };
        const auto open = [&](std::uint64_t handle, ComPtr<ID3D12Resource>& texture, bool class_atlas) {
            HRESULT result = device->OpenSharedHandle(
                reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(handle)),
                IID_PPV_ARGS(texture.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            const D3D12_RESOURCE_DESC description = texture->GetDesc();
            const bool format_ok = class_atlas
                ? (description.Format == DXGI_FORMAT_R8_UINT || description.Format == DXGI_FORMAT_R8_TYPELESS)
                : (description.Format == DXGI_FORMAT_R16G16_FLOAT ||
                      description.Format == DXGI_FORMAT_R16G16_TYPELESS);
            return description.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && format_ok &&
                    description.Width >= header.atlasW && description.Height >= header.atlasH &&
                    description.SampleDesc.Count == 1
                ? S_OK
                : E_INVALIDARG;
        };
        for (int index = 0; index < cmv::slot_count; ++index) {
            const HRESULT result = open(header.textureHandle[index], next.textures[index], false);
            if (FAILED(result)) {
                return failed(result, static_cast<std::uint64_t>(index));
            }
            // Optional: without it the composition treats every texel as a
            // surface of unknown class.
            if (next.with_class && (header.classTextureHandle[index] == 0 ||
                                       FAILED(open(header.classTextureHandle[index],
                                           next.class_textures[index], true)))) {
                next.with_class = false;
            }
        }
        if (!next.with_class) {
            for (auto& texture : next.class_textures) {
                texture.Reset();
            }
        }
        // DCS Control (0128): the depth planes, optional as the class: a
        // plane that does not open leaves the focus MVs without depth.
        next.with_depth = options.dcs_motion_focus && header.revision >= 4 &&
            header.depthFormat == cmv::format_r16_float;
        for (int index = 0; index < cmv::slot_count && next.with_depth; ++index) {
            const std::uint64_t handle = header.depthTextureHandle[index];
            ComPtr<ID3D12Resource>& texture = next.depth_textures[static_cast<std::size_t>(index)];
            if (handle == 0 ||
                FAILED(device->OpenSharedHandle(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(handle)),
                    IID_PPV_ARGS(texture.GetAddressOf())))) {
                next.with_depth = false;
                break;
            }
            const D3D12_RESOURCE_DESC description = texture->GetDesc();
            next.with_depth = description.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
                (description.Format == DXGI_FORMAT_R16_FLOAT || description.Format == DXGI_FORMAT_R16_TYPELESS) &&
                description.Width >= header.atlasW && description.Height >= header.atlasH &&
                description.SampleDesc.Count == 1;
        }
        if (!next.with_depth) {
            for (auto& texture : next.depth_textures) {
                texture.Reset();
            }
        }
        cmv::Header again{};
        // DCS Control (0041): and still active.
        if (options.test_before_open_recheck) {
            options.test_before_open_recheck(2);
        }
        if (!cmv::seqlock_read(motion_block, again) || again.generation != header.generation ||
            (again.flags & cmv::header_flags::active) == 0) {
            return CockpitMotionLookup::generation_mismatch;
        }
        retire_motion_opened();
        motion_opened = std::move(next);
        ++stats.motion_generations_opened;
        log(13, header.generation,
            static_cast<std::uint64_t>(header.atlasW) | (static_cast<std::uint64_t>(header.atlasH) << 32U),
            header.flags);
        return CockpitMotionLookup::paired;
    }

    // DCS Control (0036): the motion slot of the mask slot `slot` already
    // chosen for `display_time` (mask header `mask`), or why there is none.
    // Never waits. The previous capture's check (prevDisplayTime) is the
    // synthesizer's, which knows the pair.
    [[nodiscard]] MotionPairing pair_motion(
        const cm::Header& mask, int slot, std::int64_t display_time) noexcept {
        MotionPairing pairing{};
        if (!options.dcs_motion) {
            pairing.result = CockpitMotionLookup::off;
            return pairing;
        }
        if (motion_block == nullptr) {
            pairing.result = CockpitMotionLookup::no_block;
            return pairing;
        }
        cmv::Header header{};
        if (!cmv::seqlock_read(motion_block, header)) {
            pairing.result = CockpitMotionLookup::header_busy;
            return pairing;
        }
        if (!cmv::header_usable(header, process_id) || header.adapterLuid != adapter_luid) {
            // DCS Control (0044): kept while the export is off with the same
            // generation.
            if (!motion_opened ||
                !inactive_same_generation(header, cmv::block_magic, cmv::block_version, cmv::header_flags::active,
                    motion_opened->generation, process_id, adapter_luid)) {
                retire_motion_opened();
            }
            pairing.result = CockpitMotionLookup::header_unusable;
            return pairing;
        }
        if ((header.flags & cmv::header_flags::idle) != 0) {
            pairing.result = CockpitMotionLookup::idle;
            return pairing;
        }
        // One fence: the mask's, whose single Wait the copy already takes.
        if ((header.flags & cmv::header_flags::fence) == 0 ||
            (header.flags & cmv::header_flags::shares_mask_fence) == 0 ||
            header.fenceHandle != mask.fenceHandle) {
            pairing.result = CockpitMotionLookup::fence_mismatch;
            return pairing;
        }
        if (header.generation != mask.generation) {
            pairing.result = CockpitMotionLookup::generation_mismatch;
            return pairing;
        }
        const int motion_slot = cmv::find_slot(header, display_time);
        if (!cmv::paired_with_mask(header, motion_slot, slot, mask.slot[slot].maskSeq, mask.generation)) {
            pairing.result = CockpitMotionLookup::unpaired;
            return pairing;
        }
        const cmv::MotionSlot& source = header.slot[motion_slot];
        if ((source.flags & cmv::slot_flags::late_commit) != 0) {
            pairing.result = CockpitMotionLookup::late_commit;
            return pairing;
        }
        if ((source.flags & cmv::slot_flags::reset) != 0 || source.prevSeq == 0 || source.prevDisplayTime == 0) {
            pairing.result = CockpitMotionLookup::reset;
            return pairing;
        }
        // Proven MVs only (R70 T1 / T2): the contract's helper says whether
        // the flags make a raw MV the true motion at all.
        const float zero[2]{0.0F, 0.0F};
        float probe[2]{};
        if (!cmv::true_motion(source.flags, source.view[0], zero, probe) ||
            (source.flags & cmv::slot_flags::sky_is_infinity) == 0) {
            pairing.result = CockpitMotionLookup::unproven;
            return pairing;
        }
        UINT left = std::numeric_limits<UINT>::max(), top = std::numeric_limits<UINT>::max();
        UINT right = 0, bottom = 0;
        bool any = false;
        for (int eye = 0; eye < 2; ++eye) {
            if (!cmv::view_usable(header, motion_slot, eye)) {
                continue;
            }
            const cmv::MotionView& view = source.view[eye];
            // NaN means unknown: that view is not used (the producer resets
            // the slot as well).
            // DCS Control (0040): the rect in 64 bits (view_usable's sum can
            // wrap in 32).
            if (!finite4(view.fovTan) || !(view.fovTan[1] > view.fovTan[0]) ||
                !(view.fovTan[2] > view.fovTan[3]) || view.w < 2 || view.h < 2 ||
                !cockpit_rect_inside(view.x, view.y, view.w, view.h, header.atlasW, header.atlasH) ||
                !std::isfinite(view.jitterCurPx[0]) || !std::isfinite(view.jitterCurPx[1]) ||
                !std::isfinite(view.jitterPrevPx[0]) || !std::isfinite(view.jitterPrevPx[1])) {
                continue;
            }
            // What a raw MV takes to be the true motion: the helper is
            // mv + a constant per view, its value at mv = 0.
            float offset[2]{};
            if (!cmv::true_motion(source.flags, view, zero, offset) || !std::isfinite(offset[0]) ||
                !std::isfinite(offset[1])) {
                continue;
            }
            D3D12DcsMotionView& out = pairing.views[eye];
            out.valid = true;
            out.x = view.x;
            out.y = view.y;
            out.width = view.w;
            out.height = view.h;
            out.fov_tan = {view.fovTan[0], view.fovTan[1], view.fovTan[2], view.fovTan[3]};
            out.offset_px = {offset[0], offset[1]};
            out.no_stencil = (view.flags & cmv::view_flags::no_stencil) != 0;
            left = std::min(left, view.x);
            top = std::min(top, view.y);
            right = std::max(right, view.x + view.w);
            bottom = std::max(bottom, view.y + view.h);
            any = true;
        }
        // DCS Control (0128): the focus views (producer views 2, 3), with
        // [ofxr] dcs_motion_focus and a producer that publishes them (revision
        // 4): the same checks, and their jitter proven per view
        // (true_motion_view; without it the periphery's MVs cover the focus
        // as before). Their rects join the one copy.
        bool want_depth = false;
        if (options.dcs_motion_focus && header.revision >= 4 &&
            (header.flags & cmv::header_flags::focus_views) != 0) {
            for (int eye = 0; eye < 2; ++eye) {
                const int index = cmv::periphery_views + eye;
                if (!cmv::view_usable(header, motion_slot, index)) {
                    continue;
                }
                const cmv::MotionView& view = *cmv::view_record(header, motion_slot, index);
                float offset[2]{};
                if (!finite4(view.fovTan) || !(view.fovTan[1] > view.fovTan[0]) ||
                    !(view.fovTan[2] > view.fovTan[3]) || view.w < 2 || view.h < 2 ||
                    !cockpit_rect_inside(view.x, view.y, view.w, view.h, header.atlasW, header.atlasH) ||
                    // DCS Control (0130): review LOW-3, the periphery's jitter
                    // check too (NaN: gProj not parsed, its fovTan suspect).
                    !std::isfinite(view.jitterCurPx[0]) || !std::isfinite(view.jitterCurPx[1]) ||
                    !std::isfinite(view.jitterPrevPx[0]) || !std::isfinite(view.jitterPrevPx[1]) ||
                    !cmv::true_motion_view(header, motion_slot, index, zero, offset) ||
                    !std::isfinite(offset[0]) || !std::isfinite(offset[1])) {
                    pairing.focus_refused = true;
                    continue;
                }
                D3D12DcsMotionView& out = pairing.focus_views[eye];
                out.valid = true;
                out.x = view.x;
                out.y = view.y;
                out.width = view.w;
                out.height = view.h;
                out.fov_tan = {view.fovTan[0], view.fovTan[1], view.fovTan[2], view.fovTan[3]};
                out.offset_px = {offset[0], offset[1]};
                out.no_stencil = (view.flags & cmv::view_flags::no_stencil) != 0;
                out.depth = cmv::depth_usable(header, motion_slot, index);
                want_depth = want_depth || out.depth;
                left = std::min(left, view.x);
                top = std::min(top, view.y);
                right = std::max(right, view.x + view.w);
                bottom = std::max(bottom, view.y + view.h);
                any = true;
            }
        }
        if (!any) {
            pairing.result = CockpitMotionLookup::no_view;
            return pairing;
        }
        // DCS Control (0128): a generation opened before its depth planes
        // were shared (the producer turned the plane on later under the same
        // generation) is opened again, once: the set it had stays retired
        // until its copies complete.
        if (want_depth && motion_opened && motion_opened->generation == header.generation &&
            !motion_opened->with_depth && motion_depth_reopened_generation != header.generation) {
            motion_depth_reopened_generation = header.generation;
            retire_motion_opened();
        }
        if (!motion_opened || motion_opened->generation != header.generation) {
            // DCS Control (0097): a generation that failed to open waits for
            // its retry interval.
            const std::uint64_t now_ms = GetTickCount64();
            if (motion_open_backoff.waiting(header.generation, now_ms)) {
                ++stats.motion_open_retry_waits;
                pairing.result = CockpitMotionLookup::open_failed;
                return pairing;
            }
            const CockpitMotionLookup opened_result = open_motion_handles(header);
            if (opened_result == CockpitMotionLookup::open_failed) {
                ++stats.motion_open_failures;
                motion_open_backoff.failed(header.generation, now_ms, options.retry_milliseconds);
            } else if (opened_result == CockpitMotionLookup::paired) {
                motion_open_backoff.clear();
            }
            if (opened_result != CockpitMotionLookup::paired) {
                pairing.result = opened_result;
                return pairing;
            }
        }
        // DCS Control (0040): and inside the textures as opened (the copy's
        // box, and the private copies made at that size).
        if (!cockpit_rect_inside(left, top, right - left, bottom - top, motion_opened->atlas_width,
                motion_opened->atlas_height)) {
            pairing.result = CockpitMotionLookup::no_view;
            return pairing;
        }
        pairing.source = motion_opened->textures[static_cast<std::size_t>(motion_slot)].Get();
        pairing.class_source = motion_opened->with_class
            ? motion_opened->class_textures[static_cast<std::size_t>(motion_slot)].Get()
            : nullptr;
        // DCS Control (0128): the depth plane where a focus view has it and
        // the set opened it; else no view has depth.
        pairing.depth_source = want_depth && motion_opened->with_depth
            ? motion_opened->depth_textures[static_cast<std::size_t>(motion_slot)].Get()
            : nullptr;
        if (pairing.depth_source == nullptr) {
            for (auto& view : pairing.focus_views) {
                view.depth = false;
            }
        }
        pairing.previous_display_time = source.prevDisplayTime;
        pairing.slot_flags = source.flags;
        pairing.partial = (source.flags & cmv::slot_flags::partial) != 0 ||
            !(pairing.views[0].valid && pairing.views[1].valid);
        pairing.box = {left, top, 0, right, bottom, 1};
        pairing.result = CockpitMotionLookup::paired;
        return pairing;
    }

    // DCS Control (0036): a ring entry's motion copies, made at first use
    // (again when the producer's atlas changes size).
    [[nodiscard]] bool ensure_motion_textures(
        D3D12CockpitMaskFrame& frame, std::uint32_t width, std::uint32_t height, bool with_class,
        bool with_depth = false) noexcept {
        const auto make = [&](ComPtr<ID3D12Resource>& texture, DXGI_FORMAT format, const wchar_t* label) {
            if (texture) {
                const D3D12_RESOURCE_DESC current = texture->GetDesc();
                if (current.Width == width && current.Height == height) {
                    return true;
                }
                texture.Reset();
            }
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC description{};
            description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            description.Width = width;
            description.Height = height;
            description.DepthOrArraySize = 1;
            description.MipLevels = 1;
            description.Format = format;
            description.SampleDesc.Count = 1;
            description.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(texture.GetAddressOf())))) {
                texture.Reset();
                return false;
            }
            texture->SetName(label);
            return true;
        };
        return make(frame.motion_texture, DXGI_FORMAT_R16G16_FLOAT, L"OFXR DCS Motion Copy") &&
            (!with_class || make(frame.motion_class_texture, DXGI_FORMAT_R8_UINT, L"OFXR DCS Motion Class Copy")) &&
            // DCS Control (0128): the depth plane's copy, made at first use.
            (!with_depth || make(frame.motion_depth_texture, DXGI_FORMAT_R16_FLOAT, L"OFXR DCS Motion Depth Copy"));
    }

    // DCS Control (0049): "symbology wanted", on the same terms as the
    // mask's (the producer writes symbology only while both are fresh).
    void hud_heartbeat(std::int64_t now) noexcept {
        if (hud_writable_block == nullptr) {
            return;
        }
        const std::int64_t interval =
            qpc_frequency * static_cast<std::int64_t>(options.heartbeat_store_milliseconds) / 1000;
        if (hud_last_heartbeat_qpc != 0 && now - hud_last_heartbeat_qpc < interval) {
            return;
        }
        store_hud_reader_heartbeat(hud_writable_block, now);
        hud_last_heartbeat_qpc = now;
        ++stats.hud_heartbeats_stored;
    }

    // DCS Control (0049): the symbology block, as the motion block's.
    [[nodiscard]] bool open_hud_block(std::uint64_t now_ms) noexcept {
        if (hud_block != nullptr) {
            return true;
        }
        if (hud_next_open_ms != 0 && now_ms < hud_next_open_ms) {
            return false;
        }
        hud_next_open_ms = now_ms + options.retry_milliseconds;
        bool writable = true;
        hud_mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, hud_name.c_str());
        if (hud_mapping == nullptr) {
            writable = false;
            hud_mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, hud_name.c_str());
        }
        if (hud_mapping == nullptr) {
            return false;
        }
        void* view = MapViewOfFile(hud_mapping,
            writable ? FILE_MAP_READ | FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, sizeof(csy::Header));
        if (view == nullptr) {
            CloseHandle(hud_mapping);
            hud_mapping = nullptr;
            return false;
        }
        hud_block = static_cast<const csy::Header*>(view);
        hud_writable_block = writable ? view : nullptr;
        hud_last_heartbeat_qpc = 0;
        return true;
    }

    void retire_hud_opened() noexcept {
        if (!hud_opened) {
            return;
        }
        try {
            hud_retired.push_back(std::move(*hud_opened));
        } catch (...) {
            static_cast<void>(drain(1000));
        }
        hud_opened.reset();
        // DCS Control (0054): the generation retired: the private copies no
        // frame holds go with it (a held one goes when its entry is taken
        // over without symbology: see lookup), and the imports' bytes.
        hud_import_bytes = 0;
        free_idle_hud_copies();
    }

    // DCS Control (0054): a ring entry nobody holds any more: no frame
    // handed out, its copy complete, its readers done (free_entry's rule; a
    // fence read, never a wait).
    [[nodiscard]] bool entry_idle(RingEntry& entry, std::uint64_t completed) noexcept {
        return entry.frame && entry.frame.use_count() == 1 && entry.copy_value <= completed &&
            entry.frame->readers_complete();
    }

    // DCS Control (0054): one frame's private symbology copy freed.
    void free_hud_copy(D3D12CockpitMaskFrame& frame) noexcept {
        if (!frame.hud_texture && !frame.hud_class_texture) {
            return;
        }
        for (ID3D12Resource* texture : {frame.hud_texture.Get(), frame.hud_class_texture.Get()}) {
            if (texture != nullptr) {
                const D3D12_RESOURCE_DESC description = texture->GetDesc();
                const std::uint64_t bytes = hud_texture_bytes(device.Get(),
                    static_cast<std::uint32_t>(description.Width), description.Height, 1U, description.Format);
                hud_copy_bytes -= std::min(hud_copy_bytes, bytes);
            }
        }
        frame.hud_texture.Reset();
        frame.hud_class_texture.Reset();
        frame.hud = false;
        frame.hud_symbology = {};
        stats.hud_copies -= std::min<std::uint64_t>(stats.hud_copies, 1U);
        ++stats.hud_copies_freed;
    }

    void free_idle_hud_copies() noexcept {
        const std::uint64_t completed = completed_copies();
        for (RingEntry& entry : ring) {
            if (entry_idle(entry, completed)) {
                free_hud_copy(*entry.frame);
            }
        }
    }

    // DCS Control (0049): the emission and class textures of `header`'s
    // generation (both needed: the class says what may be taken out).
    [[nodiscard]] CockpitHudLookup open_hud_handles(const csy::Header& header) noexcept {
        HudOpened next{};
        next.generation = header.generation;
        next.atlas_width = header.atlasW;
        next.atlas_height = header.atlasH;
        const auto failed = [&](HRESULT result, std::uint64_t which) {
            if (hud_open_failure_logged_generation != header.generation) {
                hud_open_failure_logged_generation = header.generation;
                log(18, static_cast<std::uint32_t>(result), which, header.generation);
            }
            return CockpitHudLookup::open_failed;
        };
        const auto open = [&](std::uint64_t handle, ComPtr<ID3D12Resource>& texture, bool class_atlas) {
            if (handle == 0) {
                return E_HANDLE;
            }
            HRESULT result = device->OpenSharedHandle(
                reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(handle)),
                IID_PPV_ARGS(texture.GetAddressOf()));
            if (FAILED(result)) {
                return result;
            }
            const D3D12_RESOURCE_DESC description = texture->GetDesc();
            const bool format_ok = class_atlas
                ? (description.Format == DXGI_FORMAT_R8_UINT || description.Format == DXGI_FORMAT_R8_TYPELESS)
                : (description.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
                      description.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS);
            return description.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && format_ok &&
                    description.Width >= header.atlasW && description.Height >= header.atlasH &&
                    description.SampleDesc.Count == 1
                ? S_OK
                : E_INVALIDARG;
        };
        for (int index = 0; index < csy::slot_count; ++index) {
            HRESULT result = open(header.textureHandle[index], next.textures[index], false);
            if (FAILED(result)) {
                return failed(result, static_cast<std::uint64_t>(index));
            }
            result = open(header.classTextureHandle[index], next.class_textures[index], true);
            if (FAILED(result)) {
                return failed(result, static_cast<std::uint64_t>(csy::slot_count + index));
            }
        }
        csy::Header again{};
        // And still active (DCS Control 0041's rule).
        if (options.test_before_open_recheck) {
            options.test_before_open_recheck(3);
        }
        if (!csy::seqlock_read(hud_block, again) || again.generation != header.generation ||
            (again.flags & csy::header_flags::active) == 0) {
            return CockpitHudLookup::generation_mismatch;
        }
        retire_hud_opened();
        hud_opened = std::move(next);
        ++stats.hud_generations_opened;
        // DCS Control (0054): the imports, in the allocation record
        // (result=22): an import's size counts in the process's dedicated
        // usage (0044's xrfg_cockpit_mask_import_bench), each generation again.
        for (const bool class_atlas : {false, true}) {
            const auto& textures = class_atlas ? hud_opened->class_textures : hud_opened->textures;
            const D3D12_RESOURCE_DESC description = textures[0]->GetDesc();
            HudAllocation allocation{};
            allocation.kind = class_atlas ? HudAllocationKind::producer_class_atlas : HudAllocationKind::producer_atlas;
            allocation.format = description.Format;
            allocation.width = static_cast<std::uint32_t>(description.Width);
            allocation.height = description.Height;
            allocation.array_size = description.DepthOrArraySize;
            allocation.count = static_cast<std::uint32_t>(csy::slot_count);
            allocation.owner = kHudAllocationOwnerConsumer;
            allocation.bytes = hud_texture_bytes(device.Get(), allocation.width, allocation.height,
                allocation.array_size, description.Format);
            hud_import_bytes += allocation.bytes * csy::slot_count;
            const HudAllocationRecord record = hud_allocation_record(allocation, hud_copy_bytes + hud_import_bytes);
            log(22, record.a, record.b, record.c);
        }
        log(17, header.generation,
            static_cast<std::uint64_t>(header.atlasW) | (static_cast<std::uint64_t>(header.atlasH) << 32U),
            static_cast<std::uint64_t>(header.flags) | (static_cast<std::uint64_t>(header.emissionFlags) << 32U));
        return CockpitHudLookup::paired;
    }

    // DCS Control (0049): the symbology slot of the mask slot `slot` already
    // chosen for `display_time` (mask header `mask`), or why there is none.
    // Never waits.
    [[nodiscard]] HudPairing pair_hud(const cm::Header& mask, int slot, std::int64_t display_time) noexcept {
        HudPairing pairing{};
        if (!options.hud_symbology) {
            pairing.result = CockpitHudLookup::off;
            return pairing;
        }
        if (hud_block == nullptr) {
            pairing.result = CockpitHudLookup::no_block;
            return pairing;
        }
        csy::Header header{};
        if (!csy::seqlock_read(hud_block, header)) {
            pairing.result = CockpitHudLookup::header_busy;
            return pairing;
        }
        if (!csy::header_usable(header, process_id) || header.adapterLuid != adapter_luid) {
            // Kept while the export is off with the same generation (0044).
            if (!hud_opened ||
                !inactive_same_generation(header, csy::block_magic, csy::block_version, csy::header_flags::active,
                    hud_opened->generation, process_id, adapter_luid)) {
                retire_hud_opened();
            }
            pairing.result = CockpitHudLookup::header_unusable;
            return pairing;
        }
        if ((header.flags & csy::header_flags::idle) != 0) {
            pairing.result = CockpitHudLookup::idle;
            return pairing;
        }
        // One fence: the mask's, whose single Wait the copy already takes.
        if ((header.flags & csy::header_flags::fence) == 0 ||
            (header.flags & csy::header_flags::shares_mask_fence) == 0 ||
            header.fenceHandle != mask.fenceHandle) {
            pairing.result = CockpitHudLookup::fence_mismatch;
            return pairing;
        }
        if (header.generation != mask.generation) {
            pairing.result = CockpitHudLookup::generation_mismatch;
            return pairing;
        }
        if ((header.flags & csy::header_flags::class_atlas) == 0 || header.classFormat != csy::format_r8_uint) {
            pairing.result = CockpitHudLookup::header_unusable;
            return pairing;
        }
        const int hud_slot = csy::find_slot(header, display_time);
        if (!csy::paired_with_mask(header, hud_slot, slot, mask.slot[slot].maskSeq, mask.generation)) {
            pairing.result = CockpitHudLookup::unpaired;
            return pairing;
        }
        const csy::EmissionSlot& source = header.slot[hud_slot];
        if ((source.flags & csy::slot_flags::late_commit) != 0) {
            pairing.result = CockpitHudLookup::late_commit;
            return pairing;
        }
        D3D12HudSymbology& out = pairing.symbology;
        // Quad Views' edge blend; its own defaults where the writer could not
        // read its settings (smoothen_focus_view_edges 0.2, focus_view_shape 0).
        const bool qv_known = (header.flags & csy::header_flags::qv_settings) != 0;
        const float smoothing = qv_known ? header.qv.smoothenFocusViewEdges : 0.2F;
        const float shape = qv_known ? header.qv.focusViewShape : 0.0F;
        out.focus_smoothing = std::isfinite(smoothing) ? std::clamp(smoothing, 0.0F, 0.5F) : 0.2F;
        out.focus_shape = std::isfinite(shape) ? std::clamp(shape, 0.0F, 16.0F) : 0.0F;
        out.alpha_valid = (header.emissionFlags & csy::emission_flags::alpha_valid) != 0;
        out.emission_flags = header.emissionFlags;
        out.generation = header.generation; // DCS Control (0054): HudAlphaLatch
        if (csy::layout_usable(header, hud_slot)) {
            for (int eye = 0; eye < csy::eye_count; ++eye) {
                const csy::EyeFocus& focus = source.focus.eye[eye];
                float rect[4]{};
                // From the tangents (the same source as rectNorm, which is
                // the fallback).
                bool ok = finite4(focus.eyeFovTan) && finite4(focus.focusFovTan) &&
                    csy::focus_rect(focus.eyeFovTan, focus.focusFovTan, rect) && finite4(rect);
                if (!ok && finite4(focus.rectNorm) && focus.rectNorm[2] > focus.rectNorm[0] &&
                    focus.rectNorm[3] > focus.rectNorm[1]) {
                    std::copy(std::begin(focus.rectNorm), std::end(focus.rectNorm), std::begin(rect));
                    ok = true;
                }
                out.eyes[eye].layout = ok;
                out.eyes[eye].focus_rect = {rect[0], rect[1], rect[2], rect[3]};
            }
        } else {
            ++stats.hud_no_layout;
        }
        for (int view = 0; view < csy::max_views; ++view) {
            const csy::EmissionView& m = source.view[view];
            if ((m.flags & csy::view_flags::overflow) != 0) {
                ++stats.hud_overflow;
            }
            // Consumer rule 1 (overflow is not present), the rects in 64 bits.
            if (!csy::view_present(header, hud_slot, view) ||
                !cockpit_rect_inside(m.x, m.y, m.capW, m.capH, header.atlasW, header.atlasH) ||
                !cockpit_rect_inside(m.winX, m.winY, m.winW, m.winH, m.outW, m.outH) ||
                m.winW > m.capW || m.winH > m.capH) {
                continue;
            }
            D3D12HudSymbologyView& entry = out.views[static_cast<std::size_t>(view)];
            entry.present = true;
            entry.x = m.x;
            entry.y = m.y;
            entry.out_width = m.outW;
            entry.out_height = m.outH;
            entry.window_x = m.winX;
            entry.window_y = m.winY;
            entry.window_width = m.winW;
            entry.window_height = m.winH;
            entry.flags = m.flags;
            ++stats.hud_view_present[static_cast<std::size_t>(view)];
            pairing.boxes[pairing.box_count++] = {m.x, m.y, 0, m.x + m.winW, m.y + m.winH, 1};
        }
        if (pairing.box_count == 0 || !(out.eye_present(0) || out.eye_present(1))) {
            pairing.result = CockpitHudLookup::no_view;
            return pairing;
        }
        if (!hud_opened || hud_opened->generation != header.generation) {
            // DCS Control (0097): a generation that failed to open waits for
            // its retry interval.
            const std::uint64_t now_ms = GetTickCount64();
            if (hud_open_backoff.waiting(header.generation, now_ms)) {
                ++stats.hud_open_retry_waits;
                pairing.result = CockpitHudLookup::open_failed;
                return pairing;
            }
            const CockpitHudLookup opened_result = open_hud_handles(header);
            if (opened_result == CockpitHudLookup::open_failed) {
                ++stats.hud_open_failures;
                hud_open_backoff.failed(header.generation, now_ms, options.retry_milliseconds);
            } else if (opened_result == CockpitHudLookup::paired) {
                hud_open_backoff.clear();
            }
            if (opened_result != CockpitHudLookup::paired) {
                pairing.result = opened_result;
                return pairing;
            }
        }
        // And inside the textures as opened (the copy's boxes, and the
        // private copies made at that size).
        for (UINT index = 0; index < pairing.box_count; ++index) {
            const D3D12_BOX& box = pairing.boxes[index];
            if (!cockpit_rect_inside(box.left, box.top, box.right - box.left, box.bottom - box.top,
                    hud_opened->atlas_width, hud_opened->atlas_height)) {
                pairing.result = CockpitHudLookup::no_view;
                return pairing;
            }
        }
        pairing.source = hud_opened->textures[static_cast<std::size_t>(hud_slot)].Get();
        pairing.class_source = hud_opened->class_textures[static_cast<std::size_t>(hud_slot)].Get();
        pairing.result = CockpitHudLookup::paired;
        return pairing;
    }

    // DCS Control (0049): a ring entry's symbology copies, made at first use
    // (again when the producer's atlas changes size).
    // DCS Control (0054): the copies are the frames', not the ring's: a frame
    // that needs one takes over the copy of an entry nobody holds any more
    // before a new one is made, so the copies in existence are the frames
    // held at once (the synthesizers' pair, the GPU's readers, the one being
    // copied), not the ring's six. Each one is the producer's atlas size
    // (its capacity windows packed, no unused texel) and is logged when made
    // (result=22).
    [[nodiscard]] bool ensure_hud_textures(
        D3D12CockpitMaskFrame& frame, std::uint32_t width, std::uint32_t height) noexcept {
        const auto fits = [&](const D3D12CockpitMaskFrame& holder) {
            if (!holder.hud_texture || !holder.hud_class_texture) {
                return false;
            }
            const D3D12_RESOURCE_DESC emission = holder.hud_texture->GetDesc();
            const D3D12_RESOURCE_DESC classes = holder.hud_class_texture->GetDesc();
            return emission.Width == width && emission.Height == height && classes.Width == width &&
                classes.Height == height;
        };
        if (fits(frame)) {
            return true;
        }
        free_hud_copy(frame);
        const std::uint64_t completed = completed_copies();
        for (RingEntry& other : ring) {
            if (!other.frame || other.frame.get() == &frame || !other.frame->hud_texture ||
                !entry_idle(other, completed)) {
                continue;
            }
            if (!fits(*other.frame)) {
                free_hud_copy(*other.frame);
                continue;
            }
            frame.hud_texture = std::move(other.frame->hud_texture);
            frame.hud_class_texture = std::move(other.frame->hud_class_texture);
            other.frame->hud = false;
            other.frame->hud_symbology = {};
            ++stats.hud_copies_reused;
            return true;
        }
        const auto make = [&](ComPtr<ID3D12Resource>& texture, DXGI_FORMAT format, const wchar_t* label) {
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC description{};
            description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            description.Width = width;
            description.Height = height;
            description.DepthOrArraySize = 1;
            description.MipLevels = 1;
            description.Format = format;
            description.SampleDesc.Count = 1;
            description.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(texture.GetAddressOf())))) {
                texture.Reset();
                return false;
            }
            texture->SetName(label);
            // DCS Control (0054): logged once, when made (result=22).
            HudAllocation allocation{};
            allocation.kind = format == DXGI_FORMAT_R8_UINT ? HudAllocationKind::symbology_class_copy
                                                            : HudAllocationKind::symbology_copy;
            allocation.format = format;
            allocation.width = width;
            allocation.height = height;
            allocation.count = static_cast<std::uint32_t>(stats.hud_copies + 1U);
            allocation.owner = kHudAllocationOwnerConsumer;
            allocation.bytes = hud_texture_bytes(device.Get(), width, height, 1U, format);
            hud_copy_bytes += allocation.bytes;
            const HudAllocationRecord record = hud_allocation_record(allocation, hud_copy_bytes + hud_import_bytes);
            log(22, record.a, record.b, record.c);
            return true;
        };
        if (!make(frame.hud_texture, DXGI_FORMAT_R16G16B16A16_FLOAT, L"OFXR HUD Symbology Copy") ||
            !make(frame.hud_class_texture, DXGI_FORMAT_R8_UINT, L"OFXR HUD Symbology Class Copy")) {
            // DCS Control (0054): never half a copy.
            if (frame.hud_texture) {
                hud_copy_bytes -= std::min(hud_copy_bytes,
                    hud_texture_bytes(device.Get(), width, height, 1U, DXGI_FORMAT_R16G16B16A16_FLOAT));
                frame.hud_texture.Reset();
            }
            return false;
        }
        ++stats.hud_copies;
        ++stats.hud_copies_made;
        return true;
    }

    // DCS Control (0049): a frame's symbology pairing, by reason.
    void account_hud(const HudPairing& hud) noexcept {
        stats.hud_last = hud.result;
        if (hud.result == CockpitHudLookup::paired) {
            ++stats.hud_paired;
        } else if (hud.result != CockpitHudLookup::off) {
            ++stats.hud_misses;
        }
    }

    // DCS Control (0035): the depth block, looked for at most once a retry
    // interval while missing (writable for the heartbeat; read-only if
    // refused, when the producer stays idle).
    [[nodiscard]] bool open_depth_block(std::uint64_t now_ms) noexcept {
        if (depth_block != nullptr) {
            return true;
        }
        if (depth_next_open_ms != 0 && now_ms < depth_next_open_ms) {
            return false;
        }
        depth_next_open_ms = now_ms + options.retry_milliseconds;
        bool writable = true;
        depth_mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, depth_name.c_str());
        if (depth_mapping == nullptr) {
            writable = false;
            depth_mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, depth_name.c_str());
        }
        if (depth_mapping == nullptr) {
            return false;
        }
        void* view = MapViewOfFile(depth_mapping,
            writable ? FILE_MAP_READ | FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, sizeof(cd::Header));
        if (view == nullptr) {
            CloseHandle(depth_mapping);
            depth_mapping = nullptr;
            return false;
        }
        depth_block = static_cast<const cd::Header*>(view);
        depth_writable_block = writable ? view : nullptr;
        depth_last_heartbeat_qpc = 0;
        return true;
    }

    void retire_depth_opened() noexcept {
        if (!depth_opened) {
            return;
        }
        try {
            depth_retired.push_back(std::move(*depth_opened));
        } catch (...) {
            static_cast<void>(drain(1000));
        }
        depth_opened.reset();
    }

    // DCS Control (0035): the depth textures of `header`'s generation (the
    // handles are this process's, as the mask's).
    [[nodiscard]] CockpitDepthLookup open_depth_handles(const cd::Header& header) noexcept {
        DepthOpened next{};
        next.generation = header.generation;
        next.atlas_width = header.atlasW;
        next.atlas_height = header.atlasH;
        const auto failed = [&](HRESULT result, std::uint64_t which) {
            if (depth_open_failure_logged_generation != header.generation) {
                depth_open_failure_logged_generation = header.generation;
                log(9, static_cast<std::uint32_t>(result), which, header.generation);
            }
            return CockpitDepthLookup::open_failed;
        };
        for (int index = 0; index < cd::slot_count; ++index) {
            const HRESULT result = device->OpenSharedHandle(
                reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(header.textureHandle[index])),
                IID_PPV_ARGS(next.textures[index].GetAddressOf()));
            if (FAILED(result)) {
                return failed(result, static_cast<std::uint64_t>(index));
            }
            const D3D12_RESOURCE_DESC description = next.textures[index]->GetDesc();
            if (description.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
                (description.Format != DXGI_FORMAT_R16G16_FLOAT &&
                    description.Format != DXGI_FORMAT_R16G16_TYPELESS) ||
                description.Width < header.atlasW || description.Height < header.atlasH ||
                description.SampleDesc.Count != 1) {
                return failed(E_INVALIDARG, static_cast<std::uint64_t>(index));
            }
        }
        cd::Header again{};
        // DCS Control (0041): and still active.
        if (options.test_before_open_recheck) {
            options.test_before_open_recheck(1);
        }
        if (!cd::seqlock_read(depth_block, again) || again.generation != header.generation ||
            (again.flags & cd::header_flags::active) == 0) {
            return CockpitDepthLookup::generation_mismatch;
        }
        retire_depth_opened();
        depth_opened = std::move(next);
        ++stats.depth_generations_opened;
        log(10, header.generation,
            static_cast<std::uint64_t>(header.atlasW) | (static_cast<std::uint64_t>(header.atlasH) << 32U),
            header.flags);
        return CockpitDepthLookup::paired;
    }

    // DCS Control (0035): the depth slot of the mask slot `slot` already
    // chosen for `display_time` (mask header `mask`, its usable eyes
    // `views`), or why there is none. Never waits.
    // Foveated layers: `focus_views` the mask's usable focus views (all
    // invalid without CockpitMaskConsumerOptions::focus_views): their depth
    // cameras go to DepthPairing::focus_views by the same rules.
    [[nodiscard]] DepthPairing pair_depth(const cm::Header& mask, int slot, std::int64_t display_time,
        const std::array<D3D12CockpitMaskView, 2>& views,
        const std::array<D3D12CockpitMaskView, 2>& focus_views = {}) noexcept {
        DepthPairing pairing{};
        if (!options.cockpit_depth) {
            pairing.result = CockpitDepthLookup::off;
            return pairing;
        }
        if (depth_block == nullptr) {
            pairing.result = CockpitDepthLookup::no_block;
            return pairing;
        }
        cd::Header header{};
        if (!cd::seqlock_read(depth_block, header)) {
            pairing.result = CockpitDepthLookup::header_busy;
            return pairing;
        }
        if (!cd::header_usable(header, process_id) || header.adapterLuid != adapter_luid ||
            header.atlasW != mask.atlasW || header.atlasH != mask.atlasH) {
            // DCS Control (0044): kept while the export is off with the same
            // generation.
            if (!depth_opened ||
                !inactive_same_generation(header, cd::block_magic, cd::block_version, cd::header_flags::active,
                    depth_opened->generation, process_id, adapter_luid)) {
                retire_depth_opened();
            }
            pairing.result = CockpitDepthLookup::header_unusable;
            return pairing;
        }
        if ((header.flags & cd::header_flags::idle) != 0) {
            pairing.result = CockpitDepthLookup::idle;
            return pairing;
        }
        // One fence: the mask's, whose single Wait the copy already takes.
        if ((header.flags & cd::header_flags::fence) == 0 ||
            (header.flags & cd::header_flags::shares_mask_fence) == 0 ||
            header.fenceHandle != mask.fenceHandle) {
            pairing.result = CockpitDepthLookup::fence_mismatch;
            return pairing;
        }
        if (header.generation != mask.generation) {
            pairing.result = CockpitDepthLookup::generation_mismatch;
            return pairing;
        }
        const cm::MaskSlot& mask_slot = mask.slot[slot];
        const int depth_slot = cd::find_slot(header, display_time);
        if ((mask_slot.flags & cm::slot_flags::depth) == 0 ||
            !cd::paired_with_mask(header, depth_slot, slot, mask_slot.maskSeq, mask.generation)) {
            pairing.result = CockpitDepthLookup::unpaired;
            return pairing;
        }
        const cd::DepthSlot& source = header.slot[depth_slot];
        if ((source.flags & cd::slot_flags::late_commit) != 0 ||
            (source.flags & cd::slot_flags::poses) == 0) {
            pairing.result = CockpitDepthLookup::late_commit;
            return pairing;
        }
        bool any = false;
        // Foveated layers: entries 2 and 3 are the focus views (the producer's
        // views 2 and 3), never reached while focus_views holds none.
        for (int entry = 0; entry < 4; ++entry) {
            const int eye = entry % 2;
            const bool focus_entry = entry >= 2;
            const D3D12CockpitMaskView& grid = focus_entry ? focus_views[eye] : views[eye];
            if (!grid.valid || !cd::view_usable(header, depth_slot, entry)) {
                continue;
            }
            const cd::DepthView& view = source.view[entry];
            // The mask's own grid (the producer's contract, checked).
            if ((view.flags & cd::view_flags::same_grid_as_mask) == 0 ||
                (view.flags & cd::view_flags::pose) == 0 || view.x != grid.x || view.y != grid.y ||
                view.w != grid.width || view.h != grid.height) {
                continue;
            }
            float centre[3]{};
            if (!finite4(view.poseOrientation) || !cd::cockpit_camera_position(view, centre) ||
                !std::isfinite(centre[0]) || !std::isfinite(centre[1]) || !std::isfinite(centre[2])) {
                continue;
            }
            D3D12CockpitDepthView& out = focus_entry ? pairing.focus_views[eye] : pairing.views[eye];
            out.valid = true;
            out.orientation = {view.poseOrientation[0], view.poseOrientation[1], view.poseOrientation[2],
                view.poseOrientation[3]};
            out.cockpit_position = {centre[0], centre[1], centre[2]};
            out.jitter_known = (view.flags & cd::view_flags::jitter) != 0 &&
                std::isfinite(view.jitterPx[0]) && std::isfinite(view.jitterPx[1]);
            out.jitter_px = out.jitter_known ? std::array<float, 2>{view.jitterPx[0], view.jitterPx[1]}
                                             : std::array<float, 2>{};
            // The periphery views decide whether the frame has depth, as
            // before (the focus views' depth is an addition to it).
            any = any || !focus_entry;
        }
        if (!any) {
            pairing.result = CockpitDepthLookup::no_view;
            return pairing;
        }
        if (!depth_opened || depth_opened->generation != header.generation) {
            // DCS Control (0097): a generation that failed to open waits for
            // its retry interval.
            const std::uint64_t now_ms = GetTickCount64();
            if (depth_open_backoff.waiting(header.generation, now_ms)) {
                ++stats.depth_open_retry_waits;
                pairing.result = CockpitDepthLookup::open_failed;
                return pairing;
            }
            const CockpitDepthLookup opened_result = open_depth_handles(header);
            if (opened_result == CockpitDepthLookup::open_failed) {
                ++stats.depth_open_failures;
                depth_open_backoff.failed(header.generation, now_ms, options.retry_milliseconds);
            } else if (opened_result == CockpitDepthLookup::paired) {
                depth_open_backoff.clear();
            }
            if (opened_result != CockpitDepthLookup::paired) {
                pairing.result = opened_result;
                return pairing;
            }
        }
        pairing.source = depth_opened->textures[static_cast<std::size_t>(depth_slot)].Get();
        pairing.space = source.xrSpace;
        pairing.result = CockpitDepthLookup::paired;
        return pairing;
    }

    // DCS Control (0035): a ring entry's depth copy, made at first use.
    [[nodiscard]] bool ensure_depth_texture(D3D12CockpitMaskFrame& frame, std::uint32_t width,
        std::uint32_t height) noexcept {
        if (frame.depth_texture) {
            return true;
        }
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC description{};
        description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        description.Width = width;
        description.Height = height;
        description.DepthOrArraySize = 1;
        description.MipLevels = 1;
        description.Format = DXGI_FORMAT_R16G16_FLOAT;
        description.SampleDesc.Count = 1;
        description.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                D3D12_RESOURCE_STATE_COMMON, nullptr,
                IID_PPV_ARGS(frame.depth_texture.GetAddressOf())))) {
            frame.depth_texture.Reset();
            return false;
        }
        frame.depth_texture->SetName(L"OFXR Cockpit Depth Copy");
        return true;
    }

    void close_block() noexcept {
        writable_block = nullptr;
        last_heartbeat_qpc = 0;
        if (block != nullptr) {
            UnmapViewOfFile(block);
            block = nullptr;
        }
        if (mapping != nullptr) {
            CloseHandle(mapping);
            mapping = nullptr;
        }
    }

    void retire_opened() noexcept {
        if (!opened) {
            return;
        }
        // DCS Control (0040): release signals queued after its last copy
        // name its release fence: kept until a done_fence signal behind them
        // has run, as the copies' textures are.
        if (opened->release_fence && last_release_value != 0 && !stalled) {
            const std::uint64_t value = next_copy_value;
            if (SUCCEEDED(queue->Signal(done_fence.Get(), value))) {
                ++next_copy_value;
                last_copy_value = value;
                last_copy_qpc = qpc_now(); // the stall check times it as a copy
                opened->last_use_copy_value = value;
            }
        }
        try {
            retired.push_back(std::move(*opened));
        } catch (...) {
            // Nowhere to keep them: wait for the copies that read them.
            static_cast<void>(drain(1000));
        }
        opened.reset();
        last_release_value = 0;
    }

    // DCS Control (0043): the mask's set and its companions' together: a
    // header no longer usable (inactive, gone, another adapter) frees the
    // depth and motion textures as well, instead of keeping them until the
    // next pair_depth / pair_motion (none while the export is off). Each is
    // kept until the copies that read it complete (drop_retired).
    void retire_all_opened() noexcept {
        retire_opened();
        retire_depth_opened();
        retire_motion_opened();
        retire_hud_opened(); // DCS Control (0049)
    }

    void drop_retired() noexcept {
        const std::uint64_t completed = completed_copies();
        // DCS Control (0043): counted (stats().sets_dropped).
        // DCS Control (0049): the symbology's as well.
        const std::size_t before =
            retired.size() + depth_retired.size() + motion_retired.size() + hud_retired.size();
        retired.erase(
            std::remove_if(retired.begin(), retired.end(),
                [completed](const Opened& old) { return old.last_use_copy_value <= completed; }),
            retired.end());
        depth_retired.erase( // DCS Control (0035)
            std::remove_if(depth_retired.begin(), depth_retired.end(),
                [completed](const DepthOpened& old) { return old.last_use_copy_value <= completed; }),
            depth_retired.end());
        motion_retired.erase( // DCS Control (0036)
            std::remove_if(motion_retired.begin(), motion_retired.end(),
                [completed](const MotionOpened& old) { return old.last_use_copy_value <= completed; }),
            motion_retired.end());
        hud_retired.erase( // DCS Control (0049)
            std::remove_if(hud_retired.begin(), hud_retired.end(),
                [completed](const HudOpened& old) { return old.last_use_copy_value <= completed; }),
            hud_retired.end());
        stats.sets_dropped +=
            before - (retired.size() + depth_retired.size() + motion_retired.size() + hud_retired.size());
    }

    [[nodiscard]] double milliseconds_since(std::int64_t now, std::int64_t then) const noexcept {
        return double(now - then) * 1000.0 / double(std::max<std::int64_t>(qpc_frequency, 1));
    }

    // DCS Control (0040): a stall that holds for the session, logged once.
    void stall_for_good(std::uint64_t completed) noexcept {
        if (!stall_permanent) {
            if (!stalled) {
                ++stats.stalls;
            }
            stall_permanent = true;
            stalled = true;
            log(5, last_copy_value, completed, 0);
        }
    }

    // The copy queue never finished a copy (the producer's fence not
    // signalled, a hang): release whatever waits on our fence and stop.
    // DCS Control (0040): until the copy queue has run everything queued
    // before the stall and the backoff has passed (result=15), unless the
    // device is gone.
    [[nodiscard]] bool check_stall(std::int64_t now) noexcept {
        if (stalled) {
            if (stall_permanent) {
                return true;
            }
            const std::uint64_t completed = completed_copies();
            if (completed == std::numeric_limits<std::uint64_t>::max()) {
                stall_for_good(completed);
                return true;
            }
            const double stalled_ms = milliseconds_since(now, stall_qpc);
            // done_fence is signalled by the copy queue alone, after
            // copy_fence: once it reaches the last copy, every copy and
            // every signal of copy_fence queued before the stall has run,
            // so nothing of the stall's is left to land on a later frame.
            if (completed < last_copy_value || stalled_ms < double(stall_hold_ms)) {
                return true;
            }
            stalled = false;
            ++stats.stall_recoveries;
            log(15, last_copy_value, stats.stalls, static_cast<std::uint64_t>(stalled_ms));
            return false;
        }
        const std::uint64_t completed = completed_copies();
        if (completed == std::numeric_limits<std::uint64_t>::max()) {
            stall_for_good(completed);
            return true;
        }
        if (last_copy_value == 0 || completed >= last_copy_value) {
            return false;
        }
        const double waited_ms = milliseconds_since(now, last_copy_qpc);
        if (waited_ms < double(options.stall_milliseconds)) {
            return false;
        }
        static_cast<void>(copy_fence->Signal(last_copy_value));
        stalled = true;
        // DCS Control (0040): the hold doubles with each stall.
        ++stats.stalls;
        stall_qpc = now;
        const std::uint64_t shift = std::min<std::uint64_t>(stats.stalls - 1U, 16U);
        stall_hold_ms = std::min<std::uint64_t>(std::uint64_t(options.stall_recovery_milliseconds) << shift,
            CockpitMaskConsumerOptions::kMaximumStallRecoveryMilliseconds);
        log(5, last_copy_value, completed, static_cast<std::uint64_t>(waited_ms));
        return true;
    }

    // DCS Control (0132): the pupil shift layer's entry for `display_time`
    // (a consistent copy of its block, written by this process), or null:
    // no block (the layer not loaded), the layer changing nothing, being
    // written, or no entry for that time (DCS rendered with the runtime's
    // own views).
    [[nodiscard]] const dcsvr_pupil_fov::Entry* pupil_entry(
        std::int64_t display_time, std::uint64_t now_ms) noexcept {
        if (display_time == 0) {
            return nullptr;
        }
        if (pupil_block == nullptr) {
            if (pupil_next_open_ms != 0 && now_ms < pupil_next_open_ms) {
                return nullptr;
            }
            pupil_next_open_ms = now_ms + options.retry_milliseconds;
            pupil_mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, pupil_name.c_str());
            if (pupil_mapping == nullptr) {
                return nullptr;
            }
            void* view = MapViewOfFile(pupil_mapping, FILE_MAP_READ, 0, 0, sizeof(dcsvr_pupil_fov::Block));
            if (view == nullptr) {
                CloseHandle(pupil_mapping);
                pupil_mapping = nullptr;
                return nullptr;
            }
            pupil_block = static_cast<const dcsvr_pupil_fov::Block*>(view);
        }
        // The seqlock (dcsvr_pupil_fov.h): a copy between two equal even
        // reads of seq.
        const auto& seq = *reinterpret_cast<const std::atomic<std::uint64_t>*>(&pupil_block->seq);
        // DCS Control (0226, audit F10): a read that meets the writer is retried after a CPU pause, up to 16 times
        // (a few microseconds; the pupil layer rewrites the small block in one go), instead of giving up after three
        // back-to-back tries: a collision then skipped the relabel for the frame, leaving the mask offset by the shift.
        // 0 is a block never written: nothing to wait for.
        for (int attempt = 0; attempt < 16; ++attempt) {
            if (attempt != 0) {
                YieldProcessor();
            }
            const std::uint64_t before = seq.load(std::memory_order_acquire);
            if (before == 0) {
                return nullptr;
            }
            if ((before & 1U) != 0) {
                continue;
            }
            std::memcpy(&pupil_copy, pupil_block, sizeof(pupil_copy));
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq.load(std::memory_order_relaxed) != before) {
                continue;
            }
            if (pupil_copy.writerPid != process_id) {
                return nullptr;
            }
            return dcsvr_pupil_fov::find(pupil_copy, display_time);
        }
        return nullptr;
    }

    // DCS Control (0132): with Pupil shift on, every tangent of this frame
    // (the mask's views, the focus insets, the focus views' masks, the MVs'
    // views; the depth shares the mask's) relabelled from the FOV DCS
    // rendered with to the one the layer below receives (relabel_tangents):
    // view v of the engine module's blocks is view v of the pupil shift
    // layer's entry. Unchanged without an entry, and per view where the
    // entry has no usable pair. True where any view was relabelled.
    bool relabel_by_pupil(std::int64_t display_time, std::uint64_t now_ms,
        std::array<D3D12CockpitMaskView, 2>& views, std::array<D3D12CockpitFocusView, 2>& focus,
        std::array<D3D12CockpitMaskView, 2>& focus_views, std::array<D3D12DcsMotionView, 2>& motion_views,
        std::array<D3D12DcsMotionView, 2>& motion_focus_views) noexcept {
        const dcsvr_pupil_fov::Entry* entry = pupil_entry(display_time, now_ms);
        if (entry == nullptr) {
            return false;
        }
        const std::uint32_t view_count = std::min<std::uint32_t>(entry->viewCount, 4U);
        bool any = false;
        for (std::uint32_t view = 0; view < view_count; ++view) {
            const dcsvr_pupil_fov::View& pair = entry->views[view];
            std::array<float, 4> shifted{}, original{};
            bool usable = true, same = true;
            for (int k = 0; k < 4; ++k) {
                shifted[k] = std::tan(pair.shiftedFov[k]);
                original[k] = std::tan(pair.originalFov[k]);
                usable = usable && std::isfinite(shifted[k]) && std::isfinite(original[k]) &&
                    std::fabs(pair.shiftedFov[k]) < 1.55F && std::fabs(pair.originalFov[k]) < 1.55F;
                same = same && pair.shiftedFov[k] == pair.originalFov[k];
            }
            if (!usable || same) {
                continue;
            }
            const auto relabel = [&](std::array<float, 4>& tangents) {
                tangents = relabel_tangents(tangents, shifted, original);
            };
            const std::size_t eye = view % 2U;
            if (view < 2U) {
                if (views[eye].valid) {
                    relabel(views[eye].fov_tan);
                }
                if (motion_views[eye].valid) {
                    relabel(motion_views[eye].fov_tan);
                }
            } else {
                if (focus[eye].valid) {
                    relabel(focus[eye].fov_tan);
                }
                if (focus_views[eye].valid) {
                    relabel(focus_views[eye].fov_tan);
                }
                if (motion_focus_views[eye].valid) {
                    relabel(motion_focus_views[eye].fov_tan);
                }
            }
            any = true;
        }
        return any;
    }

    // The block, looked for at most once a retry interval while missing.
    [[nodiscard]] CockpitMaskLookup open_block(std::uint64_t now_ms) noexcept {
        if (block != nullptr) {
            return CockpitMaskLookup::paired;
        }
        if (next_open_ms != 0 && now_ms < next_open_ms) {
            return CockpitMaskLookup::retry_wait;
        }
        next_open_ms = now_ms + options.retry_milliseconds;
        // Writable for the reader heartbeat alone; read-only if refused (no
        // heartbeat: a producer that waits for one then stays idle).
        bool writable = true;
        mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name.c_str());
        if (mapping == nullptr) {
            writable = false;
            mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
        }
        if (mapping == nullptr) {
            return CockpitMaskLookup::no_block;
        }
        void* view = MapViewOfFile(
            mapping, writable ? FILE_MAP_READ | FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, sizeof(cm::Header));
        if (view == nullptr) {
            CloseHandle(mapping);
            mapping = nullptr;
            return CockpitMaskLookup::no_block;
        }
        block = static_cast<const cm::Header*>(view);
        writable_block = writable ? view : nullptr;
        last_heartbeat_qpc = 0;
        return CockpitMaskLookup::paired;
    }

    [[nodiscard]] CockpitMaskLookup open_handles(const cm::Header& header) noexcept {
        Opened next{};
        next.generation = header.generation;
        next.atlas_width = header.atlasW;
        next.atlas_height = header.atlasH;
        const auto failed = [&](HRESULT result, std::uint64_t which) {
            if (open_failure_logged_generation != header.generation) {
                open_failure_logged_generation = header.generation;
                log(4, static_cast<std::uint32_t>(result), which, header.generation);
            }
            return CockpitMaskLookup::open_failed;
        };
        for (int index = 0; index < cm::slot_count; ++index) {
            const HRESULT result = device->OpenSharedHandle(
                reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(header.textureHandle[index])),
                IID_PPV_ARGS(next.textures[index].GetAddressOf()));
            if (FAILED(result)) {
                return failed(result, static_cast<std::uint64_t>(index));
            }
            const D3D12_RESOURCE_DESC description = next.textures[index]->GetDesc();
            if (description.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
                (description.Format != DXGI_FORMAT_R8_UNORM &&
                    description.Format != DXGI_FORMAT_R8_TYPELESS) ||
                description.Width < header.atlasW || description.Height < header.atlasH ||
                description.SampleDesc.Count != 1) {
                return failed(E_INVALIDARG, static_cast<std::uint64_t>(index));
            }
        }
        HRESULT result = device->OpenSharedHandle(
            reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(header.fenceHandle)),
            IID_PPV_ARGS(next.fence.GetAddressOf()));
        if (FAILED(result)) {
            return failed(result, 3);
        }
        if (options.use_release_fence && (header.flags & cm::header_flags::release_fence) != 0 &&
            header.releaseFenceHandle != 0) {
            // Optional: without it the copy at once is the protection.
            if (FAILED(device->OpenSharedHandle(
                    reinterpret_cast<HANDLE>(
                        static_cast<std::uintptr_t>(header.releaseFenceHandle)),
                    IID_PPV_ARGS(next.release_fence.GetAddressOf())))) {
                next.release_fence.Reset();
            }
        }
        // The handles stay open for 2 s after a generation change, so they
        // were valid when opened only if the generation still holds now.
        cm::Header again{};
        // DCS Control (0041): and still active (the handles of an inactive
        // export may be gone).
        if (options.test_before_open_recheck) {
            options.test_before_open_recheck(0);
        }
        if (!cm::seqlock_read(block, again) || again.generation != header.generation ||
            (again.flags & cm::header_flags::active) == 0) {
            return CockpitMaskLookup::generation_changed;
        }
        retire_opened();
        opened = std::move(next);
        ++stats.generations_opened;
        log(2, header.generation,
            static_cast<std::uint64_t>(header.atlasW) |
                (static_cast<std::uint64_t>(header.atlasH) << 32U),
            static_cast<std::uint64_t>(header.flags) |
                (opened->release_fence ? 0x100U : 0U));
        return CockpitMaskLookup::paired;
    }

    // Our producer-facing promise: every slot up to `value` may be written.
    void signal_release(std::uint64_t value) noexcept {
        if (!opened || !opened->release_fence || value <= last_release_value) {
            return;
        }
        if (SUCCEEDED(queue->Signal(opened->release_fence.Get(), value))) {
            last_release_value = value;
            ++stats.releases_signalled;
        }
    }

    // DCS Control (0041): every slot up to `newest` of `generation` back to
    // the producer, on a frame that queues no copy of its own: the signal runs
    // on the copy queue after every copy queued before it, so no slot is
    // released while a copy of ours still reads it. Only for the generation
    // opened (its release fence). Without it a producer that skips frames
    // while we hold every slot (and, before R76, stopped refreshing its
    // heartbeat then) and a reader that releases only on a fresh header lock
    // each other out: no mask, depth or motion for the rest of the generation.
    void release_unused(std::uint32_t generation, std::uint64_t newest) noexcept {
        if (opened && opened->release_fence && opened->generation == generation) {
            signal_release(newest);
        }
    }

    [[nodiscard]] RingEntry* free_entry(std::uint32_t width, std::uint32_t height) noexcept {
        const std::uint64_t completed = completed_copies();
        const std::size_t count = ring.size();
        for (std::size_t step = 0; step < count; ++step) {
            RingEntry& entry = ring[(next_ring + step) % count];
            if (entry.frame && entry.frame.use_count() > 1) {
                continue;
            }
            if (entry.copy_value > completed) {
                continue;
            }
            if (entry.frame && !entry.frame->readers_complete()) {
                continue;
            }
            if (!entry.frame || entry.width != width || entry.height != height) {
                if (!create_entry(entry, width, height)) {
                    return nullptr;
                }
            }
            next_ring = static_cast<std::uint32_t>((next_ring + step + 1) % count);
            return &entry;
        }
        return nullptr;
    }

    [[nodiscard]] bool create_entry(RingEntry& entry, std::uint32_t width, std::uint32_t height) noexcept {
        // DCS Control (0054): the frame it replaces gives its copy back.
        if (entry.frame) {
            free_hud_copy(*entry.frame);
        }
        try {
            auto frame = std::make_shared<D3D12CockpitMaskFrame>();
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC description{};
            description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            description.Width = width;
            description.Height = height;
            description.DepthOrArraySize = 1;
            description.MipLevels = 1;
            description.Format = DXGI_FORMAT_R8_UNORM;
            description.SampleDesc.Count = 1;
            description.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                    D3D12_RESOURCE_STATE_COMMON, nullptr,
                    IID_PPV_ARGS(frame->texture.GetAddressOf())))) {
                return false;
            }
            frame->texture->SetName(L"OFXR Cockpit Mask Copy");
            if (!entry.allocator) {
                if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY,
                        IID_PPV_ARGS(entry.allocator.GetAddressOf()))) ||
                    FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY,
                        entry.allocator.Get(), nullptr, IID_PPV_ARGS(entry.list.GetAddressOf()))) ||
                    FAILED(entry.list->Close())) {
                    entry.allocator.Reset();
                    entry.list.Reset();
                    return false;
                }
            }
            frame->ready_fence = copy_fence;
            entry.frame = std::move(frame);
            entry.width = width;
            entry.height = height;
            return true;
        } catch (...) {
            return false;
        }
    }

    [[nodiscard]] CockpitMaskLookup lookup(
        std::int64_t display_time, std::shared_ptr<D3D12CockpitMaskFrame>* output) noexcept {
        if (!device) {
            return CockpitMaskLookup::disabled;
        }
        const std::int64_t now = qpc_now();
        const std::uint64_t now_ms = GetTickCount64();
        if (check_stall(now)) {
            stop_heartbeat();
            return CockpitMaskLookup::stalled;
        }
        // One frame, several swapchains: the same mask again.
        if (last_frame && display_time != 0 && display_time == last_display_time) {
            *output = last_frame;
            return CockpitMaskLookup::paired;
        }
        last_frame.reset();
        drop_retired();
        if (const CockpitMaskLookup state = open_block(now_ms);
            state != CockpitMaskLookup::paired) {
            return state;
        }
        heartbeat(now);
        // DCS Control (0035): the depth block once the mask's is there, and
        // its heartbeat beside the mask's.
        if (options.cockpit_depth && open_depth_block(now_ms)) {
            depth_heartbeat(now);
        }
        // DCS Control (0036): and the motion block's.
        if (options.dcs_motion && open_motion_block(now_ms)) {
            motion_heartbeat(now);
        }
        // DCS Control (0049): and the symbology block's.
        if (options.hud_symbology && open_hud_block(now_ms)) {
            hud_heartbeat(now);
        }
        last_block_ms = now_ms;
        cm::Header header{};
        if (!cm::seqlock_read(block, header)) {
            // DCS Control (0041): the last consistent header's slots back.
            release_unused(last_header_generation, last_header_newest_seq);
            return CockpitMaskLookup::header_busy;
        }
        if (!cm::header_usable(header, process_id) ||
            (header.flags & cm::header_flags::fence) == 0 || header.fenceHandle == 0) {
            // DCS Control (0044): the export off with the generation opened:
            // every set kept (the depth's and the motion's too), nothing
            // paired or copied; the slots already held go back as on a frame
            // without a copy (the release fence is kept open).
            if (opened &&
                inactive_same_generation(header, cm::block_magic, cm::block_version, cm::header_flags::active,
                    opened->generation, process_id, adapter_luid)) {
                ++stats.inactive_kept;
                release_unused(header.generation, header.newestMaskSeq);
                return CockpitMaskLookup::header_unusable;
            }
            retire_all_opened(); // DCS Control (0043)
            return CockpitMaskLookup::header_unusable;
        }
        if (header.adapterLuid != adapter_luid) {
            retire_all_opened(); // DCS Control (0043)
            return CockpitMaskLookup::adapter_mismatch;
        }
        last_header_generation = header.generation; // DCS Control (0041)
        last_header_newest_seq = header.newestMaskSeq;
        if (!cm::heartbeat_fresh(header, now, options.heartbeat_milliseconds)) {
            // DCS Control (0041): stale, the slots go back all the same: a
            // producer that holds its heartbeat while we hold every slot
            // (before R76) publishes again only once they are released.
            release_unused(header.generation, header.newestMaskSeq);
            return CockpitMaskLookup::stale;
        }
        last_usable_ms = now_ms;
        stats.generation = header.generation;
        if (!opened || opened->generation != header.generation) {
            // DCS Control (0097): a generation that failed to open waits for
            // its retry interval.
            if (open_backoff.waiting(header.generation, now_ms)) {
                ++stats.open_retry_waits;
                return CockpitMaskLookup::open_failed;
            }
            const CockpitMaskLookup opened_result = open_handles(header);
            if (opened_result == CockpitMaskLookup::open_failed) {
                ++stats.open_failures;
                open_backoff.failed(header.generation, now_ms, options.retry_milliseconds);
            } else if (opened_result == CockpitMaskLookup::paired) {
                open_backoff.clear();
            }
            if (opened_result != CockpitMaskLookup::paired) {
                return opened_result;
            }
        }
        const int slot = cm::find_slot(header, display_time);
        if (slot < 0) {
            log_miss(header, display_time, now, now_ms); // DCS Control (0143)
            signal_release(header.newestMaskSeq);
            return CockpitMaskLookup::no_slot;
        }
        const cm::MaskSlot& source = header.slot[slot];
        std::array<D3D12CockpitMaskView, 2> views{};
        UINT left = std::numeric_limits<UINT>::max(), top = std::numeric_limits<UINT>::max();
        UINT right = 0, bottom = 0;
        for (int eye = 0; eye < 2; ++eye) {
            if (!cm::view_usable(header, slot, eye)) {
                continue;
            }
            const cm::MaskView& view = source.view[eye];
            // DCS Control (0040): the rect in 64 bits (the depth's, on the
            // same grid, is checked equal to this one).
            // DCS Control (0225): finite, as the focus and motion views are checked (an infinite tangent passed
            // the order test and reached the relabel).
            if (!finite4(view.fovTan) || !(view.fovTan[1] > view.fovTan[0]) || !(view.fovTan[2] > view.fovTan[3]) ||
                !cockpit_rect_inside(view.x, view.y, view.w, view.h, opened->atlas_width, opened->atlas_height)) {
                continue;
            }
            views[eye].valid = true;
            views[eye].x = view.x;
            views[eye].y = view.y;
            views[eye].width = view.w;
            views[eye].height = view.h;
            views[eye].fov_tan = {view.fovTan[0], view.fovTan[1], view.fovTan[2], view.fovTan[3]};
            left = std::min(left, view.x);
            top = std::min(top, view.y);
            right = std::max(right, view.x + view.w);
            bottom = std::max(bottom, view.y + view.h);
        }
        // DCS Control (0034): the focus views' tangents (2 left, 3 right),
        // where the producer exports them; their texels are not needed.
        std::array<D3D12CockpitFocusView, 2> focus{};
        for (int eye = 0; eye < 2; ++eye) {
            const int focus_view = 2 + eye;
            if (!cm::view_usable(header, slot, focus_view)) {
                continue;
            }
            const cm::MaskView& view = source.view[focus_view];
            if (!(view.fovTan[1] > view.fovTan[0]) || !(view.fovTan[2] > view.fovTan[3]) ||
                !std::isfinite(view.fovTan[0]) || !std::isfinite(view.fovTan[1]) ||
                !std::isfinite(view.fovTan[2]) || !std::isfinite(view.fovTan[3])) {
                continue;
            }
            focus[eye].valid = true;
            focus[eye].fov_tan = {view.fovTan[0], view.fovTan[1], view.fovTan[2], view.fovTan[3]};
        }
        // Foveated layers (options.focus_views): the focus views' texels too,
        // where the producer exports them inside the atlas; the copy's box
        // grows to hold their rects. Only beside a periphery view (below).
        std::array<D3D12CockpitMaskView, 2> focus_views{};
        if (options.focus_views && (views[0].valid || views[1].valid)) {
            for (int eye = 0; eye < 2; ++eye) {
                const cm::MaskView& view = source.view[2 + eye];
                if (!focus[eye].valid ||
                    !cockpit_rect_inside(view.x, view.y, view.w, view.h, opened->atlas_width, opened->atlas_height)) {
                    continue;
                }
                focus_views[eye].valid = true;
                focus_views[eye].x = view.x;
                focus_views[eye].y = view.y;
                focus_views[eye].width = view.w;
                focus_views[eye].height = view.h;
                focus_views[eye].fov_tan = focus[eye].fov_tan;
                left = std::min(left, view.x);
                top = std::min(top, view.y);
                right = std::max(right, view.x + view.w);
                bottom = std::max(bottom, view.y + view.h);
            }
        }
        if (!views[0].valid && !views[1].valid) {
            signal_release(header.newestMaskSeq);
            return CockpitMaskLookup::no_view;
        }
        RingEntry* entry = free_entry(opened->atlas_width, opened->atlas_height);
        if (entry == nullptr) {
            signal_release(header.newestMaskSeq);
            return CockpitMaskLookup::ring_busy;
        }
        // DCS Control (0035): this frame's depth, if it has any to pair.
        DepthPairing depth = pair_depth(header, slot, display_time, views, focus_views);
        if (depth.result == CockpitDepthLookup::paired &&
            !ensure_depth_texture(*entry->frame, opened->atlas_width, opened->atlas_height)) {
            depth.result = CockpitDepthLookup::no_texture;
        }
        const bool with_depth = depth.result == CockpitDepthLookup::paired;
        // DCS Control (0036): this frame's motion vectors, if it has any.
        MotionPairing motion = pair_motion(header, slot, display_time);
        if (motion.result == CockpitMotionLookup::paired &&
            !ensure_motion_textures(*entry->frame, motion_opened->atlas_width, motion_opened->atlas_height,
                motion.class_source != nullptr)) {
            motion.result = CockpitMotionLookup::no_texture;
        }
        // DCS Control (0128): the depth plane's copy; where it cannot be
        // made, the focus MVs go on without depth.
        if (motion.result == CockpitMotionLookup::paired && motion.depth_source != nullptr &&
            !ensure_motion_textures(*entry->frame, motion_opened->atlas_width, motion_opened->atlas_height,
                motion.class_source != nullptr, true)) {
            motion.depth_source = nullptr;
            for (auto& view : motion.focus_views) {
                view.depth = false;
            }
        }
        const bool with_motion = motion.result == CockpitMotionLookup::paired;
        // DCS Control (0049): this frame's symbology, if it has any.
        HudPairing hud = pair_hud(header, slot, display_time);
        if (hud.result == CockpitHudLookup::paired &&
            !ensure_hud_textures(*entry->frame, hud_opened->atlas_width, hud_opened->atlas_height)) {
            hud.result = CockpitHudLookup::no_texture;
            // DCS Control (0246): no memory for the copies: Best falls back to
            // Faster until the next mission, so the engine's atlas gets small again.
            helmet_head_lock::trial.failed.store(true);
        }
        const bool with_hud = hud.result == CockpitHudLookup::paired;
        // DCS Control (0054): an entry taken over without symbology while no
        // generation is opened gives its copy back (a copy held when the
        // generation retired goes here).
        if (!with_hud && !hud_opened) {
            free_hud_copy(*entry->frame);
        }
        // DCS Control (0041): a copy that fails before it is queued releases
        // the slots as a frame without one does (release_unused); one that
        // fails after it releases its own slot behind it.
        if (options.test_copy_failure == CockpitMaskConsumerOptions::kTestFailListReset ||
            FAILED(entry->allocator->Reset()) ||
            FAILED(entry->list->Reset(entry->allocator.Get(), nullptr))) {
            release_unused(header.generation, header.newestMaskSeq);
            return CockpitMaskLookup::copy_failed;
        }
        // DCS Control (0156): the bracket around every copy of the list.
        std::uint32_t copy_token = CopyGpuTimer::kNone;
        std::uint64_t copy_bytes = 0;
        if (copy_timer) {
            copy_timer->harvest();
            copy_token = copy_timer->begin(entry->list.Get());
        }
        const auto add_copy_bytes = [&](ID3D12Resource* resource, const D3D12_BOX& region) {
            if (copy_timer) {
                copy_bytes += copy_gpu_box_bytes(device.Get(), resource, region);
            }
        };
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = entry->frame->texture.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        destination.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION origin{};
        origin.pResource = opened->textures[static_cast<std::size_t>(slot)].Get();
        origin.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        origin.SubresourceIndex = 0;
        const D3D12_BOX box{left, top, 0, right, bottom, 1};
        entry->list->CopyTextureRegion(&destination, left, top, 0, &origin, &box);
        add_copy_bytes(entry->frame->texture.Get(), box);
        if (with_depth) {
            // DCS Control (0035): the same rects of the depth slot (the same
            // grid), in the same list: the one wait below covers both.
            destination.pResource = entry->frame->depth_texture.Get();
            origin.pResource = depth.source;
            entry->list->CopyTextureRegion(&destination, left, top, 0, &origin, &box);
            add_copy_bytes(entry->frame->depth_texture.Get(), box);
        }
        if (with_motion) {
            // DCS Control (0036): the MV rects (their own grid), and the
            // class rects on it, in the same list: the one wait covers all.
            destination.pResource = entry->frame->motion_texture.Get();
            origin.pResource = motion.source;
            entry->list->CopyTextureRegion(
                &destination, motion.box.left, motion.box.top, 0, &origin, &motion.box);
            add_copy_bytes(entry->frame->motion_texture.Get(), motion.box);
            if (motion.class_source != nullptr) {
                destination.pResource = entry->frame->motion_class_texture.Get();
                origin.pResource = motion.class_source;
                entry->list->CopyTextureRegion(
                    &destination, motion.box.left, motion.box.top, 0, &origin, &motion.box);
                add_copy_bytes(entry->frame->motion_class_texture.Get(), motion.box);
            }
            // DCS Control (0128): and the depth plane's (the same grid).
            if (motion.depth_source != nullptr) {
                destination.pResource = entry->frame->motion_depth_texture.Get();
                origin.pResource = motion.depth_source;
                entry->list->CopyTextureRegion(
                    &destination, motion.box.left, motion.box.top, 0, &origin, &motion.box);
                add_copy_bytes(entry->frame->motion_depth_texture.Get(), motion.box);
            }
        }
        if (with_hud) {
            // DCS Control (0049): the present views' windows of both
            // atlases, to the same place, in the same list: the one wait
            // covers them.
            for (UINT index = 0; index < hud.box_count; ++index) {
                const D3D12_BOX& hud_box = hud.boxes[index];
                destination.pResource = entry->frame->hud_texture.Get();
                origin.pResource = hud.source;
                entry->list->CopyTextureRegion(&destination, hud_box.left, hud_box.top, 0, &origin, &hud_box);
                destination.pResource = entry->frame->hud_class_texture.Get();
                origin.pResource = hud.class_source;
                entry->list->CopyTextureRegion(&destination, hud_box.left, hud_box.top, 0, &origin, &hud_box);
                add_copy_bytes(entry->frame->hud_texture.Get(), hud_box);
                add_copy_bytes(entry->frame->hud_class_texture.Get(), hud_box);
            }
        }
        if (copy_timer) {
            copy_timer->end(entry->list.Get(), copy_token); // DCS Control (0156)
        }
        if (FAILED(entry->list->Close()) ||
            options.test_copy_failure == CockpitMaskConsumerOptions::kTestFailListClose) {
            if (copy_timer) {
                copy_timer->cancel(copy_token); // DCS Control (0156)
            }
            release_unused(header.generation, header.newestMaskSeq); // DCS Control (0041)
            return CockpitMaskLookup::copy_failed;
        }
        // The producer signals maskSeq once the slot's writes are queued; the
        // copy waits for it on the GPU, never here.
        if (options.test_copy_failure == CockpitMaskConsumerOptions::kTestFailQueueWait ||
            FAILED(queue->Wait(opened->fence.Get(), source.maskSeq))) {
            if (copy_timer) {
                copy_timer->cancel(copy_token); // DCS Control (0156)
            }
            release_unused(header.generation, header.newestMaskSeq); // DCS Control (0041)
            return CockpitMaskLookup::copy_failed;
        }
        ID3D12CommandList* lists[] = {entry->list.Get()};
        queue->ExecuteCommandLists(1, lists);
        // DCS Control (0040): the list runs whatever the signals below do,
        // so its textures (the entry's, the producer's it reads) count as in
        // use from here: noted before the signals, which may fail. A failed
        // one never completes the copy (done_fence stays short of it): masks
        // are off for the session, and the textures it names are kept to
        // the end (the destructor's drain does not wait on a stalled queue
        // and leaks them).
        const std::uint64_t copy_value = next_copy_value++;
        entry->copy_value = copy_value;
        last_copy_value = copy_value;
        last_copy_qpc = now;
        opened->last_use_copy_value = copy_value;
        if (with_depth && depth_opened) { // DCS Control (0035)
            depth_opened->last_use_copy_value = copy_value;
        }
        if (with_motion && motion_opened) { // DCS Control (0036)
            motion_opened->last_use_copy_value = copy_value;
        }
        if (with_hud && hud_opened) { // DCS Control (0049)
            hud_opened->last_use_copy_value = copy_value;
        }
        if (options.test_copy_failure == CockpitMaskConsumerOptions::kTestFailCopySignal ||
            FAILED(queue->Signal(copy_fence.Get(), copy_value)) ||
            FAILED(queue->Signal(done_fence.Get(), copy_value))) {
            stall_for_good(completed_copies());
            // DCS Control (0041): the Wait and the copy are queued: the slot
            // goes back behind them on the same queue (never a newer one, and
            // never before the copy has read it), as after a copy that worked.
            signal_release(source.maskSeq);
            if (copy_timer) {
                // DCS Control (0214): no fence value to arm the pair on (it
                // stayed taken for good); later lists on this queue run
                // after it.
                copy_timer->cancel(copy_token);
            }
            return CockpitMaskLookup::copy_failed;
        }
        // After the copy on the same queue: the slot is ours no longer.
        signal_release(source.maskSeq);
        if (copy_timer) {
            // DCS Control (0156): done_fence, which only this queue signals.
            copy_timer->arm(copy_token, CopyGpuKind::mask, copy_bytes, done_fence.Get(), copy_value);
        }

        // DCS Control (0132): the tangents onto the submitted FOV.
        if (relabel_by_pupil(display_time, now_ms, views, focus, focus_views, motion.views, motion.focus_views)) {
            ++stats.pupil_relabelled;
        }
        D3D12CockpitMaskFrame& frame = *entry->frame;
        frame.clear_readers();
        frame.ready_fence = copy_fence;
        frame.ready_value = copy_value;
        frame.views = views;
        frame.focus = focus; // DCS Control (0034)
        frame.focus_views = focus_views; // foveated layers
        frame.counters = pair_counters;
        // DCS Control (0035): the depth, or none for this frame.
        frame.depth = with_depth;
        frame.depth_views = with_depth ? depth.views : std::array<D3D12CockpitDepthView, 2>{};
        frame.focus_depth_views = with_depth ? depth.focus_views : std::array<D3D12CockpitDepthView, 2>{};
        frame.depth_space = with_depth ? depth.space : 0U;
        stats.depth_last = depth.result;
        if (with_depth) {
            ++stats.depth_paired;
        } else if (depth.result != CockpitDepthLookup::off) {
            ++stats.depth_misses;
        }
        // DCS Control (0036): the motion vectors, or none for this frame.
        frame.motion = with_motion;
        frame.motion_class = with_motion && motion.class_source != nullptr;
        frame.motion_views = with_motion ? motion.views : std::array<D3D12DcsMotionView, 2>{};
        frame.motion_previous_display_time = with_motion ? motion.previous_display_time : 0;
        frame.motion_slot_flags = with_motion ? motion.slot_flags : 0U;
        // DCS Control (0128): the focus views' MVs and the depth plane.
        frame.motion_focus_views = with_motion ? motion.focus_views : std::array<D3D12DcsMotionView, 2>{};
        frame.motion_depth = with_motion && motion.depth_source != nullptr;
        if (with_motion) {
            stats.motion_focus_paired += motion.focus_views[0].valid || motion.focus_views[1].valid ? 1U : 0U;
            stats.motion_depth_paired += frame.motion_depth ? 1U : 0U;
            stats.motion_focus_refused += motion.focus_refused ? 1U : 0U;
        }
        account_motion(motion);
        // DCS Control (0049): the symbology, or none for this frame.
        frame.hud = with_hud;
        frame.hud_symbology = with_hud ? hud.symbology : D3D12HudSymbology{};
        account_hud(hud);
        frame.display_time = display_time;
        frame.mask_seq = source.maskSeq;
        last_frame = entry->frame;
        last_display_time = display_time;
        last_paired_ms = now_ms;
        *output = entry->frame;
        return CockpitMaskLookup::paired;
    }

    // DCS Control (0143): result=25, a no-slot miss while frames pair, with
    // what the three slots held (describe_cockpit_mask_miss), at most once a
    // kMissLogMilliseconds; the misses in between are counted in the next.
    void log_miss(const cm::Header& header, std::int64_t display_time, std::int64_t now,
        std::uint64_t now_ms) noexcept {
        if (last_paired_ms == 0 || now_ms - last_paired_ms > kMissLogPairedWithinMilliseconds) {
            return;
        }
        if (last_miss_log_ms != 0 && now_ms - last_miss_log_ms < kMissLogMilliseconds) {
            ++misses_unlogged;
            return;
        }
        std::array<CockpitMaskMissSlot, 3> slots{};
        static_assert(cm::slot_count == 3, "result=25 describes three slots");
        for (int i = 0; i < cm::slot_count; ++i) {
            const cm::MaskSlot& source = header.slot[i];
            const std::uint32_t need = cm::slot_flags::valid | cm::slot_flags::display_time;
            slots[static_cast<std::size_t>(i)] = {source.displayTime, source.engineFrame, source.maskSeq,
                source.qpcCommit, (source.flags & need) == need && source.maskSeq != 0};
        }
        const CockpitMaskMissRecord record = describe_cockpit_mask_miss(display_time, slots,
            header.newestMaskSeq, header.newestSlot, now, header.qpcFrequency, misses_unlogged);
        log(25, record.a, record.b, record.c);
        last_miss_log_ms = now_ms;
        misses_unlogged = 0;
    }

    // DCS Control (0036): a frame's motion pairing, by reason.
    void account_motion(const MotionPairing& motion) noexcept {
        stats.motion_last = motion.result;
        switch (motion.result) {
        case CockpitMotionLookup::paired:
            ++stats.motion_paired;
            stats.motion_partial += motion.partial ? 1U : 0U;
            break;
        case CockpitMotionLookup::off:
        case CockpitMotionLookup::no_block:
            break;
        case CockpitMotionLookup::reset:
            ++stats.motion_resets;
            break;
        case CockpitMotionLookup::late_commit:
            ++stats.motion_late;
            break;
        case CockpitMotionLookup::unproven:
            ++stats.motion_unproven;
            break;
        case CockpitMotionLookup::no_view:
            ++stats.motion_no_view;
            break;
        case CockpitMotionLookup::unpaired:
            ++stats.motion_unpaired;
            break;
        default:
            ++stats.motion_other;
            break;
        }
    }

    void account(CockpitMaskLookup result) noexcept {
        stats.last = result;
        switch (result) {
        case CockpitMaskLookup::paired:
            ++stats.paired;
            break;
        case CockpitMaskLookup::no_slot:
            ++stats.no_slot;
            break;
        case CockpitMaskLookup::stale:
            ++stats.stale;
            break;
        default:
            ++stats.other_misses;
            break;
        }
        const std::uint64_t now_ms = GetTickCount64();
        const auto recent = [now_ms](std::uint64_t at) { return at != 0 && now_ms - at <= 1000U; };
        stats.presence = recent(last_paired_ms) ? CockpitMaskPresence::active
            : recent(last_usable_ms)            ? CockpitMaskPresence::unpaired
            : recent(last_block_ms)             ? CockpitMaskPresence::inactive
                                                : CockpitMaskPresence::absent;
        if (stalled) {
            stats.presence = CockpitMaskPresence::inactive;
        }
        // result=1: a change of presence, at most once a log interval.
        if (stats.presence != logged_presence &&
            (last_presence_log_ms == 0 ||
                now_ms - last_presence_log_ms >= options.log_interval_milliseconds)) {
            logged_presence = stats.presence;
            last_presence_log_ms = now_ms;
            log(1, static_cast<std::uint64_t>(stats.presence), static_cast<std::uint64_t>(result),
                stats.generation);
        }
        // result=3: what the last ten seconds saw, while a block exists.
        if (last_stats_log_ms == 0) {
            last_stats_log_ms = now_ms;
            stats_at_log = stats;
        } else if (now_ms - last_stats_log_ms >= kStatsLogMilliseconds) {
            const auto saturate16 = [](std::uint64_t value) {
                return std::min<std::uint64_t>(value, 0xffffU);
            };
            if (stats.presence != CockpitMaskPresence::absent ||
                stats_at_log.presence != CockpitMaskPresence::absent) {
                log(3, stats.paired - stats_at_log.paired, stats.lookups - stats_at_log.lookups,
                    saturate16(stats.no_slot - stats_at_log.no_slot) |
                        (saturate16(stats.stale - stats_at_log.stale) << 16U) |
                        (saturate16(stats.other_misses - stats_at_log.other_misses) << 32U) |
                        (static_cast<std::uint64_t>(result) << 48U));
                // DCS Control (0034): and what the synthesis did with them.
                if (pair_counters) {
                    const std::uint64_t eyes = pair_counters->eyes.exchange(0);
                    const std::uint64_t skips = pair_counters->parallax_skips.exchange(0);
                    const std::uint64_t band = pair_counters->focus_band_eyes.exchange(0);
                    const std::uint64_t largest =
                        pair_counters->parallax_max_centipixels.exchange(0);
                    log(7, eyes, skips, saturate16(band) | (std::min<std::uint64_t>(largest, 0xffffffffULL) << 32U));
                    // DCS Control (0035): and the cockpit depth's share.
                    if (options.cockpit_depth) {
                        const std::uint64_t pixels = pair_counters->depth_pixels.exchange(0);
                        const std::uint64_t fallbacks = pair_counters->depth_fallback_pixels.exchange(0);
                        const std::uint64_t pairs = pair_counters->depth_pairs.exchange(0);
                        const auto saturate24 = [](std::uint64_t value) {
                            return std::min<std::uint64_t>(value, 0xffffffU);
                        };
                        log(8, pixels, fallbacks,
                            saturate24(pairs) |
                                (saturate24(stats.depth_paired - stats_at_log.depth_paired) << 24U) |
                                (static_cast<std::uint64_t>(stats.depth_last) << 48U));
                        // DCS Control (0282): head-fixed geometry, where seen.
                        const std::uint64_t head = pair_counters->head_pixels.exchange(0);
                        const std::uint64_t beyond = pair_counters->head_beyond_pixels.exchange(0);
                        const std::uint64_t head_views = pair_counters->head_views.exchange(0);
                        if (head != 0 || beyond != 0 || head_views != 0) {
                            log(28, head, beyond, head_views);
                        }
                    }
                    // DCS Control (0036): and the motion vectors' share
                    // (result=11), and the frames and pairs without them by
                    // reason (result=12).
                    if (options.dcs_motion) {
                        const std::uint64_t pixels = pair_counters->motion_pixels.exchange(0);
                        const std::uint64_t fallbacks = pair_counters->motion_fallback_pixels.exchange(0);
                        const std::uint64_t pairs = pair_counters->motion_pairs.exchange(0);
                        const std::uint64_t mismatches = pair_counters->motion_previous_mismatch.exchange(0);
                        const std::uint64_t backoffs = pair_counters->motion_backoff_pairs.exchange(0);
                        const std::uint64_t focus_moved = pair_counters->motion_focus_moved.exchange(0); // 0130
                        const auto saturate24 = [](std::uint64_t value) {
                            return std::min<std::uint64_t>(value, 0xffffffU);
                        };
                        log(11, pixels, fallbacks,
                            saturate24(pairs) |
                                (saturate24(stats.motion_paired - stats_at_log.motion_paired) << 24U) |
                                (static_cast<std::uint64_t>(stats.motion_last) << 48U));
                        log(12,
                            saturate16(stats.motion_resets - stats_at_log.motion_resets) |
                                (saturate16(mismatches) << 16U) |
                                (saturate16(stats.motion_late - stats_at_log.motion_late) << 32U) |
                                (saturate16(stats.motion_no_view - stats_at_log.motion_no_view) << 48U),
                            saturate16(stats.motion_unproven - stats_at_log.motion_unproven) |
                                (saturate16(stats.motion_partial - stats_at_log.motion_partial) << 16U) |
                                (saturate16(stats.motion_unpaired - stats_at_log.motion_unpaired) << 32U) |
                                (saturate16(stats.motion_other - stats_at_log.motion_other) << 48U),
                            saturate16(backoffs) | (saturate16(focus_moved) << 16U) |
                                (std::min<std::uint64_t>(stats.motion_generations_opened, 0xffffffffULL) << 32U));
                    }
                    // DCS Control (0049): the HUD symbology: what the frames
                    // carried (result=19) and what the synthesis did with it
                    // (result=20).
                    // DCS Control (0054): result=20's b counts fallbacks with
                    // their reason; reason 0 means one frame of the pair had
                    // no symbology for that view (composed as before).
                    if (options.hud_symbology) {
                        const auto saturate24 = [](std::uint64_t value) {
                            return std::min<std::uint64_t>(value, 0xffffffU);
                        };
                        std::uint64_t present = 0;
                        for (std::size_t view = 0; view < stats.hud_view_present.size(); ++view) {
                            present |= saturate16(stats.hud_view_present[view] - stats_at_log.hud_view_present[view])
                                << (16U * view);
                        }
                        log(19,
                            saturate24(stats.hud_paired - stats_at_log.hud_paired) |
                                (saturate24(stats.hud_misses - stats_at_log.hud_misses) << 24U) |
                                (static_cast<std::uint64_t>(stats.hud_last) << 48U),
                            present,
                            saturate16(stats.hud_overflow - stats_at_log.hud_overflow) |
                                (saturate16(stats.hud_no_layout - stats_at_log.hud_no_layout) << 16U) |
                                (std::min<std::uint64_t>(stats.hud_generations_opened, 0xffffffffULL) << 32U));
                        const std::uint64_t views = pair_counters->hud_views.exchange(0);
                        const std::uint64_t fallbacks = pair_counters->hud_fallback_views.exchange(0);
                        const std::uint64_t from_previous = pair_counters->hud_from_previous.exchange(0);
                        const std::uint64_t from_current = pair_counters->hud_from_current.exchange(0);
                        const std::uint64_t reason = pair_counters->hud_fallback_reason.exchange(0);
                        log(20, views, fallbacks,
                            saturate24(from_previous) | (saturate24(from_current) << 24U) |
                                (std::min<std::uint64_t>(reason, 0xffU) << 48U));
                        // DCS Control (0230): the helmet symbology head-locked on the headset.
                        const std::uint64_t locked = pair_counters->hud_helmet_locked.exchange(0);
                        const std::uint64_t unlocked = pair_counters->hud_helmet_unlocked.exchange(0);
                        const std::uint64_t angle_sum = pair_counters->hud_helmet_angle_mdeg.exchange(0);
                        const std::uint64_t angle_max = pair_counters->hud_helmet_angle_max_mdeg.exchange(0);
                        if (locked != 0 || unlocked != 0) {
                            log(26, saturate24(locked) | (saturate24(unlocked) << 24U),
                                std::min<std::uint64_t>(locked != 0 ? angle_sum / locked : 0U, 0xffffffffULL) |
                                    (std::min<std::uint64_t>(angle_max, 0xffffffffULL) << 32U),
                                0);
                        }
                    }
                }
            }
            last_stats_log_ms = now_ms;
            stats_at_log = stats;
        }
    }
};

CockpitMaskConsumer::CockpitMaskConsumer() noexcept = default;

CockpitMaskConsumer::~CockpitMaskConsumer() {
    if (impl_ == nullptr) {
        return;
    }
    try {
        std::scoped_lock lock(impl_->mutex);
        impl_->last_frame.reset();
        // DCS Control (0040): the release fence's signals (signal_release)
        // go on the queue after the last copy's done_fence signal, and name
        // the producer's fence this frees: one more done_fence signal behind
        // everything queued, so the drain below covers them as well.
        if (!impl_->stalled && impl_->queue && impl_->done_fence) {
            const std::uint64_t final_value = impl_->next_copy_value;
            if (SUCCEEDED(impl_->queue->Signal(impl_->done_fence.Get(), final_value))) {
                ++impl_->next_copy_value;
                impl_->last_copy_value = final_value;
            }
        }
        // The copies read the producer's textures and write ours: keep them
        // alive until the queue is done, and leak them if it never is (a
        // stalled queue: not waited for at all).
        if (!impl_->drain(impl_->stalled ? 0U : 1000U)) {
            impl_->stop_heartbeat();
            static_cast<void>(impl_.release());
            return;
        }
    } catch (...) {
    }
}

HRESULT CockpitMaskConsumer::initialize(
    ID3D12Device* device, Logger logger, CockpitMaskConsumerOptions options) noexcept {
    if (device == nullptr) {
        return E_INVALIDARG;
    }
    if (impl_ != nullptr) {
        return E_ILLEGAL_METHOD_CALL;
    }
    try {
        auto impl = std::make_unique<Impl>();
        impl->device = device;
        impl->logger = std::move(logger);
        impl->options = std::move(options);
        impl->options.ring_size = std::clamp<std::uint32_t>(impl->options.ring_size, 3U, 16U);
        impl->name = cm::block_name;
        if (impl->options.suffix_from_environment) {
            std::array<wchar_t, 128> suffix{};
            const DWORD length = GetEnvironmentVariableW(
                L"DCSVR_PERCEPTION_SHM_SUFFIX", suffix.data(), static_cast<DWORD>(suffix.size()));
            if (length > 0 && length < suffix.size()) {
                impl->name.append(suffix.data(), length);
            }
        } else {
            impl->name += impl->options.suffix;
        }
        // DCS Control (0035): the depth companion's name, the same suffix.
        impl->depth_name = cd::block_name + impl->name.substr(std::wstring(cm::block_name).size());
        // DCS Control (0036): and the motion block's.
        impl->motion_name = cmv::block_name + impl->name.substr(std::wstring(cm::block_name).size());
        // DCS Control (0049): and the symbology block's.
        impl->hud_name = csy::block_name + impl->name.substr(std::wstring(cm::block_name).size());
        // DCS Control (0132): and the pupil shift layer's.
        impl->pupil_name = dcsvr_pupil_fov::block_name + impl->name.substr(std::wstring(cm::block_name).size());
        D3D12_COMMAND_QUEUE_DESC queue_description{};
        queue_description.Type = D3D12_COMMAND_LIST_TYPE_COPY;
        HRESULT result = device->CreateCommandQueue(
            &queue_description, IID_PPV_ARGS(impl->queue.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        impl->queue->SetName(L"OFXR Cockpit Mask Copy");
        // DCS Control (0156): a timer on this copy queue, where the device
        // times copy queues.
        if (copy_gpu_timing()) {
            auto timer = std::make_unique<CopyGpuTimer>();
            if (timer->initialize(device, impl->queue.Get(), D3D12_COMMAND_LIST_TYPE_COPY, 8)) {
                impl->copy_timer = std::move(timer);
            }
        }
        result = device->CreateFence(
            0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(impl->copy_fence.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        result = device->CreateFence(
            0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(impl->done_fence.GetAddressOf()));
        if (FAILED(result)) {
            return result;
        }
        impl->fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (impl->fence_event == nullptr) {
            return HRESULT_FROM_WIN32(GetLastError());
        }
        const LUID luid = device->GetAdapterLuid();
        impl->adapter_luid = static_cast<std::uint64_t>(luid.LowPart) |
            (static_cast<std::uint64_t>(static_cast<std::uint32_t>(luid.HighPart)) << 32U);
        impl->process_id = GetCurrentProcessId();
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        impl->qpc_frequency = std::max<std::int64_t>(frequency.QuadPart, 1);
        impl->ring.resize(impl->options.ring_size);
        impl_ = std::move(impl);
        return S_OK;
    } catch (...) {
        return E_OUTOFMEMORY;
    }
}

std::shared_ptr<D3D12CockpitMaskFrame> CockpitMaskConsumer::acquire(
    std::int64_t display_time) noexcept {
    if (impl_ == nullptr) {
        return nullptr;
    }
    try {
        std::scoped_lock lock(impl_->mutex);
        ++impl_->stats.lookups;
        std::shared_ptr<D3D12CockpitMaskFrame> frame;
        const CockpitMaskLookup result = impl_->lookup(display_time, &frame);
        impl_->account(result);
        return result == CockpitMaskLookup::paired ? frame : nullptr;
    } catch (...) {
        return nullptr;
    }
}

// DCS Control (0043).
void CockpitMaskConsumer::drop_idle() noexcept {
    if (impl_ == nullptr) {
        return;
    }
    try {
        std::scoped_lock lock(impl_->mutex);
        impl_->drop_retired();
    } catch (...) {
    }
}

std::uint32_t CockpitMaskConsumer::test_copy_timer_pairs() const noexcept {
    if (impl_ == nullptr) {
        return 0;
    }
    std::scoped_lock lock(impl_->mutex);
    return impl_->copy_timer ? impl_->copy_timer->test_recorded() + impl_->copy_timer->test_armed() : 0U;
}

CockpitMaskConsumerStats CockpitMaskConsumer::stats() const noexcept {
    if (impl_ == nullptr) {
        CockpitMaskConsumerStats none{};
        none.last = CockpitMaskLookup::disabled;
        return none;
    }
    try {
        std::scoped_lock lock(impl_->mutex);
        CockpitMaskConsumerStats out = impl_->stats;
        // DCS Control (0043): the sets held now.
        out.sets_opened = (impl_->opened ? 1U : 0U) + (impl_->depth_opened ? 1U : 0U) +
            (impl_->motion_opened ? 1U : 0U) + (impl_->hud_opened ? 1U : 0U); // DCS Control (0049)
        out.sets_retired = static_cast<std::uint32_t>(impl_->retired.size() + impl_->depth_retired.size() +
            impl_->motion_retired.size() + impl_->hud_retired.size());
        return out;
    } catch (...) {
        return {};
    }
}

}  // namespace xrfg
