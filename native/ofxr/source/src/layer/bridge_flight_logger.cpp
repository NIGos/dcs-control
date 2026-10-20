#include "xrfg/bridge_flight_logger.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>

namespace xrfg {
namespace {

#ifndef XRFG_IMPLEMENTATION_VERSION
#define XRFG_IMPLEMENTATION_VERSION 0
#endif

constexpr wchar_t kConfigurationFileName[] = L"ofxr_bridge.ini";
constexpr wchar_t kConfigurationSection[] = L"diagnostics";
constexpr std::uint64_t kMegabyte = 1024ull * 1024ull;

[[nodiscard]] const char* operation_name(
    BridgeFlightOperation operation) noexcept {
    switch (operation) {
    case BridgeFlightOperation::logger: return "logger";
    case BridgeFlightOperation::negotiation: return "negotiation";
    case BridgeFlightOperation::instance_create: return "instance_create";
    case BridgeFlightOperation::instance_destroy: return "instance_destroy";
    case BridgeFlightOperation::session_create: return "session_create";
    case BridgeFlightOperation::session_destroy: return "session_destroy";
    case BridgeFlightOperation::session_begin: return "session_begin";
    case BridgeFlightOperation::session_end: return "session_end";
    case BridgeFlightOperation::application_wait_frame: return "app_wait_frame";
    case BridgeFlightOperation::application_begin_frame: return "app_begin_frame";
    case BridgeFlightOperation::application_end_frame: return "app_end_frame";
    case BridgeFlightOperation::application_swapchain_acquire:
        return "app_swapchain_acquire";
    case BridgeFlightOperation::application_swapchain_wait:
        return "app_swapchain_wait";
    case BridgeFlightOperation::application_swapchain_release:
        return "app_swapchain_release";
    case BridgeFlightOperation::private_swapchain_acquire:
        return "private_swapchain_acquire";
    case BridgeFlightOperation::private_swapchain_wait:
        return "private_swapchain_wait";
    case BridgeFlightOperation::private_swapchain_release:
        return "private_swapchain_release";
    case BridgeFlightOperation::synthesis_initialize: return "synthesis_initialize";
    case BridgeFlightOperation::synthesis_prime: return "synthesis_prime";
    case BridgeFlightOperation::synthesis_pair: return "synthesis_pair";
    case BridgeFlightOperation::downstream_first_end_frame:
        return "downstream_first_end_frame";
    case BridgeFlightOperation::internal_wait_frame: return "internal_wait_frame";
    case BridgeFlightOperation::internal_begin_frame: return "internal_begin_frame";
    case BridgeFlightOperation::internal_end_frame: return "internal_end_frame";
    case BridgeFlightOperation::continuity_reset: return "continuity_reset";
    case BridgeFlightOperation::gpu_drain: return "gpu_drain";
    case BridgeFlightOperation::swapchain_create: return "swapchain_create";
    case BridgeFlightOperation::swapchain_eligibility: return "swapchain_eligibility";
    case BridgeFlightOperation::projection_mapping: return "projection_mapping";
    case BridgeFlightOperation::generation_prepare: return "generation_prepare";
    case BridgeFlightOperation::session_binding: return "session_binding";
    case BridgeFlightOperation::swapchain_image: return "swapchain_image";
    case BridgeFlightOperation::d3d11_capture: return "d3d11_capture";
    case BridgeFlightOperation::d3d11_publish: return "d3d11_publish";
    case BridgeFlightOperation::runtime_identity: return "runtime_identity";
    case BridgeFlightOperation::presenter_submission:
        return "presenter_submission";
    case BridgeFlightOperation::presenter_transition:
        return "presenter_transition";
    case BridgeFlightOperation::nvidia_gpu_stages:
        return "nvidia_gpu_stages";
    case BridgeFlightOperation::nvidia_gpu_total:
        return "nvidia_gpu_total";
    case BridgeFlightOperation::presenter_pace:
        return "presenter_pace";
    case BridgeFlightOperation::runtime_entry_section:
        return "runtime_entry_section";
    case BridgeFlightOperation::steamvr_delivery_attach:
        return "steamvr_delivery_attach";
    case BridgeFlightOperation::steamvr_delivery:
        return "steamvr_delivery";
    case BridgeFlightOperation::presenter_vsync_lock:
        return "presenter_vsync_lock";
    case BridgeFlightOperation::presenter_frame_presented:
        return "presenter_frame_presented";
    case BridgeFlightOperation::vulkan_negotiation:
        return "vulkan_negotiation";
    case BridgeFlightOperation::vulkan_interop:
        return "vulkan_interop";
    case BridgeFlightOperation::d3d11_bridge:
        return "d3d11_bridge";
    case BridgeFlightOperation::adaptive_switch:
        return "adaptive_switch";
    case BridgeFlightOperation::latency_status:
        return "latency_status";
    case BridgeFlightOperation::display_time_correction:
        return "display_time_correction";
    case BridgeFlightOperation::adaptive_throughput:
        return "adaptive_throughput";
    case BridgeFlightOperation::submission_timing:
        return "submission_timing";
    case BridgeFlightOperation::adaptive_probe:
        return "adaptive_probe";
    case BridgeFlightOperation::visibility_mask:
        return "visibility_mask";
    case BridgeFlightOperation::scene_change: // DCS VR Control (0009)
        return "scene_change";
    case BridgeFlightOperation::smooth_cursor: // DCS VR Control (0010)
        return "smooth_cursor";
    case BridgeFlightOperation::vram_status: // DCS VR Control (0011)
        return "vram_status";
    case BridgeFlightOperation::cockpit_mask: // DCS Control (0031)
        return "cockpit_mask";
    case BridgeFlightOperation::synthetic_slot: // DCS Control (0034)
        return "synthetic_slot";
    case BridgeFlightOperation::content_time: // DCS Control (0039)
        return "content_time";
    case BridgeFlightOperation::frame: // DCS Control (0048)
        return "frame";
    case BridgeFlightOperation::frame_slot: // DCS Control (0048)
        return "frame_slot";
    case BridgeFlightOperation::frame_gpu: // DCS Control (0048)
        return "frame_gpu";
    case BridgeFlightOperation::frame_hold: // DCS Control (0048)
        return "frame_hold";
    case BridgeFlightOperation::slow_step: // DCS Control (0050)
        return "slow_step";
    case BridgeFlightOperation::synthesis_frame_start_wait:
        return "synthesis_frame_start_wait";
    case BridgeFlightOperation::embedded_configuration: return "embedded_configuration";
    case BridgeFlightOperation::synthesis_gpu_span:
        return "synthesis_gpu_span";
    case BridgeFlightOperation::virtual_clock_clamp:
        return "virtual_clock_clamp";
    case BridgeFlightOperation::session_state:
        return "session_state";
    case BridgeFlightOperation::presenter_pair_release:
        return "presenter_pair_release";
    }
    return "unknown";
}

[[nodiscard]] std::filesystem::path fallback_log_directory() {
    std::array<wchar_t, 32768> buffer{};
    const DWORD length = GetEnvironmentVariableW(
        L"LOCALAPPDATA", buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return {};
    }
    return std::filesystem::path(buffer.data()) / L"OFXR Bridge" / L"Logs";
}

[[nodiscard]] std::wstring log_file_name() {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    std::array<wchar_t, 128> name{};
    _snwprintf_s(
        name.data(),
        name.size(),
        _TRUNCATE,
        L"ofxr-bridge-flight-%04u%02u%02u-%02u%02u%02u-pid%lu.log",
        static_cast<unsigned>(time.wYear),
        static_cast<unsigned>(time.wMonth),
        static_cast<unsigned>(time.wDay),
        static_cast<unsigned>(time.wHour),
        static_cast<unsigned>(time.wMinute),
        static_cast<unsigned>(time.wSecond),
        static_cast<unsigned long>(GetCurrentProcessId()));
    return name.data();
}

[[nodiscard]] HANDLE create_log_file(
    const std::filesystem::path& directory,
    std::filesystem::path* output_path) noexcept {
    try {
        if (directory.empty() || output_path == nullptr) {
            return INVALID_HANDLE_VALUE;
        }
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        if (error) {
            return INVALID_HANDLE_VALUE;
        }
        const auto path = directory / log_file_name();
        // FILE_FLAG_OVERLAPPED is what makes the positioned writes in
        // Impl::write concurrent. Without it the kernel serialises every
        // WriteFile on the file object no matter which offset is passed, and
        // the two threads queue behind each other exactly as they did when a
        // lock held the file pointer: measured at 46.5 us p99 either way,
        // against 19.5 us with the flag. Removing it silently reverts this
        // whole change.
        HANDLE file = CreateFileW(
            path.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED,
            nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            *output_path = path;
        }
        return file;
    } catch (...) {
        return INVALID_HANDLE_VALUE;
    }
}

[[nodiscard]] std::filesystem::path current_module_directory() noexcept {
    try {
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&initialize_bridge_flight_logger),
                &module)) {
            return {};
        }
        std::array<wchar_t, 32768> path{};
        const DWORD length = GetModuleFileNameW(
            module, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0 || length >= path.size()) {
            return {};
        }
        return std::filesystem::path(path.data()).parent_path();
    } catch (...) {
        return {};
    }
}

} // namespace

namespace {
// DCS Control (0042): the thread's completion event, closed when the thread
// exits. The handle and the closed flag are trivial thread_locals, never
// destroyed, so a write after the closer ran (the close record written from
// ~BridgeFlightLogger, after the main thread's thread_locals are gone) reads
// null and writes with an event of its own instead (Impl::write_at).
thread_local HANDLE t_completion_event = nullptr;
thread_local bool t_completion_event_closed = false;
struct CompletionEventCloser {
    bool armed{};
    ~CompletionEventCloser() {
        if (t_completion_event != nullptr) {
            CloseHandle(t_completion_event);
            t_completion_event = nullptr;
        }
        t_completion_event_closed = true;
    }
};
thread_local CompletionEventCloser t_completion_event_closer;
} // namespace

[[nodiscard]] HANDLE write_completion_event() noexcept {
    // One event per thread, so two writes in flight never share completion
    // state.
    if (t_completion_event == nullptr && !t_completion_event_closed) {
        t_completion_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        t_completion_event_closer.armed = true;
    }
    return t_completion_event;
}

struct BridgeFlightLogger::Impl {
    HANDLE file{INVALID_HANDLE_VALUE};
    LARGE_INTEGER frequency{};
    LARGE_INTEGER origin{};
    // Held SHARED by every write and EXCLUSIVE only by a wrap. Shared holders
    // do not block each other, so the two threads no longer queue: the point
    // of this lock is to stop a wrap rebasing the offset while writes are in
    // flight, not to serialise the writes themselves. At 32 MB the exclusive
    // acquisition happens about once every 105 seconds.
    SRWLOCK wrap_lock = SRWLOCK_INIT;
    std::atomic<std::uint64_t> next_sequence{1};
    std::filesystem::path path;
    // The byte range a writer owns is claimed with one fetch_add; nothing
    // touches the handle's own file pointer, which is what used to need a
    // lock. Reservation order is the file's order.
    std::atomic<std::uint64_t> write_offset{0};
    std::uint64_t maximum_bytes{32 * kMegabyte};
    bool flush_each_event{};
    // DCS Control (0042): atomic, as a failed wrap turns it off while other
    // threads read it.
    std::atomic<bool> active{};
    // DCS Control (0042): the header record's maximum, written again at the
    // top of the file after each wrap.
    std::uint64_t header_maximum_mb{};
    // DCS Control (0042): tests only (BridgeFlightLogger::test_fail_wraps).
    std::atomic<bool> test_fail_wrap{};
    // DCS Control (0045): the lowest reservation past the cap since the last
    // wrap, kept under the shared lock before it is released, so whoever
    // takes the exclusive lock sees every one made. A failed wrap writes its
    // last line there: the reservations past the cap are never written, and
    // a line at a later one left the bytes before it zero.
    static constexpr std::uint64_t kNoReservation =
        std::numeric_limits<std::uint64_t>::max();
    std::atomic<std::uint64_t> first_over_cap{kNoReservation};

    void note_over_cap(std::uint64_t at) noexcept {
        std::uint64_t seen = first_over_cap.load(std::memory_order_relaxed);
        while (at < seen &&
               !first_over_cap.compare_exchange_weak(
                   seen, at, std::memory_order_relaxed, std::memory_order_relaxed)) {
        }
    }

    [[nodiscard]] int format_line(
        std::array<char, 384>& line,
        std::uint64_t sequence,
        std::int64_t counter,
        char phase,
        BridgeFlightOperation operation,
        std::int64_t result,
        std::uint64_t duration_microseconds,
        std::uint64_t a,
        std::uint64_t b,
        std::uint64_t c) const noexcept {
        const double elapsed_ms = frequency.QuadPart > 0
            ? static_cast<double>(counter - origin.QuadPart) * 1000.0 /
                  static_cast<double>(frequency.QuadPart)
            : 0.0;
        const int length = std::snprintf(
            line.data(),
            line.size(),
            "seq=%llu ms=%.3f tid=%lu phase=%c op=%s result=%lld dur_us=%llu "
            "a=%llu b=%llu c=%llu\r\n",
            static_cast<unsigned long long>(sequence),
            elapsed_ms,
            static_cast<unsigned long>(GetCurrentThreadId()),
            phase,
            operation_name(operation),
            static_cast<long long>(result),
            static_cast<unsigned long long>(duration_microseconds),
            static_cast<unsigned long long>(a),
            static_cast<unsigned long long>(b),
            static_cast<unsigned long long>(c));
        return length <= 0 || static_cast<std::size_t>(length) >= line.size() ? 0 : length;
    }

    // Positioned: the offset comes from the reservation, so concurrent
    // writers never contend for the file pointer. Synchronous to this
    // caller either way - the record has reached the OS by the time this
    // returns, which is what survives a crash.
    void write_at(const char* data, int length, std::uint64_t at) noexcept {
        OVERLAPPED overlapped{};
        overlapped.Offset = static_cast<DWORD>(at & 0xFFFFFFFFull);
        overlapped.OffsetHigh = static_cast<DWORD>(at >> 32);
        overlapped.hEvent = write_completion_event();
        // DCS Control (0042): no event of the thread's (it has exited, or
        // none could be made): one for this write alone.
        HANDLE own_event = nullptr;
        if (overlapped.hEvent == nullptr) {
            own_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (own_event == nullptr) {
                return;
            }
            overlapped.hEvent = own_event;
        }
        DWORD written = 0;
        BOOL complete = WriteFile(
            file, data, static_cast<DWORD>(length), &written, &overlapped);
        if (!complete && GetLastError() == ERROR_IO_PENDING) {
            complete = GetOverlappedResult(file, &overlapped, &written, TRUE);
        }
        if (complete && flush_each_event) {
            static_cast<void>(FlushFileBuffers(file));
        }
        if (own_event != nullptr) {
            CloseHandle(own_event);
        }
    }

    // DCS Control (0042): a logger record of its own (the header again after
    // a wrap, or the last line), at `at` or else at the reserved end.
    // Exclusive lock held.
    void write_logger_record(
        std::int64_t result, std::uint64_t a, std::uint64_t b, std::uint64_t c,
        std::optional<std::uint64_t> at = std::nullopt) noexcept {
        std::array<char, 384> record{};
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        const int length = format_line(
            record, next_sequence.fetch_add(1, std::memory_order_relaxed),
            now.QuadPart, 'I', BridgeFlightOperation::logger, result, 0, a, b, c);
        if (length != 0) {
            write_at(record.data(), length,
                at ? *at
                   : write_offset.fetch_add(
                         static_cast<std::uint64_t>(length), std::memory_order_relaxed));
        }
    }

    // DCS Control (0046): the full log becomes <name>.prev<ext>, replacing an
    // older one, and logging goes on in a new file under the log's own name,
    // so a wrap keeps one whole earlier segment instead of losing it. The
    // open file is renamed in place: create_log_file shares it for delete,
    // which is what lets MoveFileExW move it while this handle stays open.
    // False, with nothing changed, when the rename cannot be done (an older
    // .prev held open by a reader without delete sharing) or the new file
    // cannot be made; the caller then cuts the file back as before 0046.
    // Exclusive lock held, so no write is in flight on the old handle.
    [[nodiscard]] bool rotate() noexcept {
        try {
            if (path.empty()) {
                return false;
            }
            std::filesystem::path previous = path;
            previous.replace_filename(
                path.stem().native() + L".prev" + path.extension().native());
            if (!MoveFileExW(path.c_str(), previous.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                return false;
            }
            // The same flags as create_log_file (FILE_FLAG_OVERLAPPED matters
            // for the positioned writes, see there).
            HANDLE fresh = CreateFileW(
                path.c_str(),
                GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,
                CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED,
                nullptr);
            if (fresh == INVALID_HANDLE_VALUE) {
                const DWORD error = GetLastError();
                // Back under its own name, so the fallback cuts the live
                // log rather than leaving it named .prev. Should that fail
                // too, the old handle still writes, into the .prev name.
                static_cast<void>(MoveFileExW(previous.c_str(), path.c_str(), 0));
                SetLastError(error);
                return false;
            }
            CloseHandle(file);
            file = fresh;
            return true;
        } catch (...) {
            return false;
        }
    }

    void write(
        std::uint64_t sequence,
        std::int64_t counter,
        char phase,
        BridgeFlightOperation operation,
        std::int64_t result,
        std::uint64_t duration_microseconds,
        std::uint64_t a,
        std::uint64_t b,
        std::uint64_t c) noexcept {
        if (!active.load(std::memory_order_relaxed) || file == INVALID_HANDLE_VALUE) {
            return;
        }

        std::array<char, 384> line{};
        const int length = format_line(
            line, sequence, counter, phase, operation, result,
            duration_microseconds, a, b, c);
        if (length == 0) {
            return;
        }

        const auto span = static_cast<std::uint64_t>(length);
        AcquireSRWLockShared(&wrap_lock);
        std::uint64_t at = write_offset.fetch_add(span, std::memory_order_relaxed);
        if (at + span > maximum_bytes) {
            // Past the cap. Promote to exclusive so the truncate cannot race a
            // write still in flight, then re-check: another thread may have
            // wrapped while this one was waiting for the lock, in which case
            // its reservation already stands and this one only needs a fresh
            // slot at the new base.
            note_over_cap(at); // DCS Control (0045)
            ReleaseSRWLockShared(&wrap_lock);
            AcquireSRWLockExclusive(&wrap_lock);
            // DCS Control (0042): logging stopped by a failed wrap while this
            // one waited.
            if (!active.load(std::memory_order_relaxed)) {
                ReleaseSRWLockExclusive(&wrap_lock);
                return;
            }
            if (write_offset.load(std::memory_order_relaxed) > maximum_bytes) {
                LARGE_INTEGER beginning{};
                // DCS Control (0046): the file is rotated out to .prev and a
                // fresh one opened; only when that cannot be done (the .prev
                // file is held open, say) is it cut back as before.
                if (test_fail_wrap.load(std::memory_order_relaxed) ||
                    (!rotate() &&
                     (!SetFilePointerEx(file, beginning, nullptr, FILE_BEGIN) ||
                      !SetEndOfFile(file)))) {
                    // DCS Control (0042): the file cannot be cut back, so the
                    // cap cannot hold: logging stops here, with a last line
                    // in this record's place saying so (c = 2). Every later
                    // reservation lies past it and is dropped.
                    // DCS Control (0045): in the first reservation's place
                    // past the cap, whichever writer gets here.
                    const DWORD error = GetLastError();
                    const std::uint64_t first =
                        first_over_cap.load(std::memory_order_relaxed);
                    write_logger_record(static_cast<std::int64_t>(error), 0, 0, 2,
                        first < at ? first : at);
                    active.store(false, std::memory_order_relaxed);
                    ReleaseSRWLockExclusive(&wrap_lock);
                    return;
                }
                write_offset.store(0, std::memory_order_relaxed);
                // DCS Control (0045): every reservation before it is void.
                first_over_cap.store(kNoReservation, std::memory_order_relaxed);
                // DCS Control (0042): the header again, so a wrapped file
                // still says what wrote it and how.
                write_logger_record(
                    XRFG_IMPLEMENTATION_VERSION, header_maximum_mb,
                    flush_each_event ? 1u : 0u, GetCurrentProcessId());
            }
            at = write_offset.fetch_add(span, std::memory_order_relaxed);
            ReleaseSRWLockExclusive(&wrap_lock);
            AcquireSRWLockShared(&wrap_lock);
        }
        write_at(line.data(), length, at);
        ReleaseSRWLockShared(&wrap_lock);
    }
};

BridgeFlightLogger::BridgeFlightLogger() noexcept = default;

BridgeFlightLogger::~BridgeFlightLogger() {
    shutdown();
}

void BridgeFlightLogger::initialize(
    const std::filesystem::path& module_directory) noexcept {
    try {
        if (impl_) {
            return;
        }
        const auto config_path = module_directory / kConfigurationFileName;
        if (GetPrivateProfileIntW(
                kConfigurationSection,
                L"logging_enabled",
                0,
                config_path.c_str()) == 0) {
            return;
        }

        auto implementation = std::make_unique<Impl>();
        const UINT maximum_mb = std::clamp<UINT>(
            GetPrivateProfileIntW(
                kConfigurationSection,
                L"max_file_mb",
                32,
                config_path.c_str()),
            1,
            256);
        implementation->maximum_bytes =
            static_cast<std::uint64_t>(maximum_mb) * kMegabyte;
        implementation->header_maximum_mb = maximum_mb; // DCS Control (0042)
        implementation->flush_each_event = GetPrivateProfileIntW(
            kConfigurationSection,
            L"flush_each_event",
            0,
            config_path.c_str()) != 0;
        implementation->file = create_log_file(
            module_directory, &implementation->path);
        if (implementation->file == INVALID_HANDLE_VALUE) {
            implementation->file = create_log_file(
                fallback_log_directory(), &implementation->path);
        }
        if (implementation->file == INVALID_HANDLE_VALUE ||
            !QueryPerformanceFrequency(&implementation->frequency) ||
            !QueryPerformanceCounter(&implementation->origin)) {
            if (implementation->file != INVALID_HANDLE_VALUE) {
                CloseHandle(implementation->file);
            }
            return;
        }
        implementation->active = true;
        impl_ = std::move(implementation);
        // DCS Control (0048): the per-real-frame records, with logging only.
        frame_records_.store(
            GetPrivateProfileIntW(
                kConfigurationSection,
                L"frame_records",
                0,
                config_path.c_str()) != 0,
            std::memory_order_relaxed);
        // And the fence waits' timing for the frame_hold record.
        if (frame_records_.load(std::memory_order_relaxed)) {
            g_frame_hold_timing.store(true, std::memory_order_relaxed);
        }
        event(
            BridgeFlightOperation::logger,
            XRFG_IMPLEMENTATION_VERSION,
            maximum_mb,
            impl_->flush_each_event ? 1u : 0u,
            GetCurrentProcessId());
    } catch (...) {
        impl_.reset();
    }
}

void BridgeFlightLogger::shutdown() noexcept {
    try {
        if (!impl_) {
            return;
        }
        frame_records_.store(false, std::memory_order_relaxed); // 0048
        g_frame_hold_timing.store(false, std::memory_order_relaxed);
        event(BridgeFlightOperation::logger, 0);
        // Exclusive, so this waits out any write still inside the shared
        // section before the handle it is writing through is closed.
        AcquireSRWLockExclusive(&impl_->wrap_lock);
        impl_->active = false;
        if (impl_->file != INVALID_HANDLE_VALUE) {
            static_cast<void>(FlushFileBuffers(impl_->file));
            CloseHandle(impl_->file);
            impl_->file = INVALID_HANDLE_VALUE;
        }
        ReleaseSRWLockExclusive(&impl_->wrap_lock);
        impl_.reset();
    } catch (...) {
        impl_.reset();
    }
}

bool BridgeFlightLogger::enabled() const noexcept {
    return impl_ && impl_->active.load(std::memory_order_relaxed);
}

void BridgeFlightLogger::test_fail_wraps() noexcept {
    if (impl_) {
        impl_->test_fail_wrap.store(true, std::memory_order_relaxed);
    }
}

std::int64_t BridgeFlightLogger::microseconds_for_counter(
    std::int64_t counter) const noexcept {
    if (impl_ == nullptr || impl_->frequency.QuadPart <= 0) {
        return 0;
    }
    return static_cast<std::int64_t>(
        (counter - impl_->origin.QuadPart) * 1000000ll /
        impl_->frequency.QuadPart);
}

std::filesystem::path BridgeFlightLogger::log_path() const {
    return impl_ ? impl_->path : std::filesystem::path{};
}

namespace {
// DCS VR Control (0011): the swapchain calls the layer makes for every image of
// every frame (about 50 lines per DCS frame, two thirds of a flight log, each
// a synchronous write on the game's render thread). They are logged only when
// they took kQuietThresholdMicroseconds or longer or failed: one end line
// then, with the duration.
constexpr std::uint64_t kQuietThresholdMicroseconds = 250;
[[nodiscard]] bool quiet_operation(BridgeFlightOperation operation) noexcept {
    switch (operation) {
    case BridgeFlightOperation::application_swapchain_acquire:
    case BridgeFlightOperation::application_swapchain_wait:
    case BridgeFlightOperation::application_swapchain_release:
    case BridgeFlightOperation::private_swapchain_acquire:
    case BridgeFlightOperation::private_swapchain_wait:
    case BridgeFlightOperation::private_swapchain_release:
        return true;
    default:
        return false;
    }
}
}  // namespace

BridgeFlightToken BridgeFlightLogger::begin(
    BridgeFlightOperation operation,
    std::uint64_t a,
    std::uint64_t b,
    std::uint64_t c) noexcept {
    if (!enabled()) {
        return {};
    }
    LARGE_INTEGER now{};
    if (!QueryPerformanceCounter(&now)) {
        return {};
    }
    const BridgeFlightToken token{
        impl_->next_sequence.fetch_add(1, std::memory_order_relaxed),
        now.QuadPart};
    if (!quiet_operation(operation)) {
        impl_->write(
            token.sequence, token.start_counter, 'B', operation, 0, 0, a, b, c);
    }
    return token;
}

void BridgeFlightLogger::end(
    BridgeFlightToken token,
    BridgeFlightOperation operation,
    std::int64_t result,
    std::uint64_t a,
    std::uint64_t b,
    std::uint64_t c) noexcept {
    if (!enabled() || token.sequence == 0) {
        return;
    }
    LARGE_INTEGER now{};
    if (!QueryPerformanceCounter(&now)) {
        return;
    }
    const std::uint64_t duration = impl_->frequency.QuadPart > 0 &&
            now.QuadPart >= token.start_counter
        ? static_cast<std::uint64_t>(
              (now.QuadPart - token.start_counter) * 1000000ll /
              impl_->frequency.QuadPart)
        : 0;
    // DCS Control (0016): only a plain success is quiet; S_FALSE and other
    // positive results carry meaning (e.g. a stale copy taken) and are kept.
    if (quiet_operation(operation) && result == 0 && duration < kQuietThresholdMicroseconds) {
        return;
    }
    impl_->write(
        token.sequence, now.QuadPart, 'E', operation, result, duration, a, b, c);
}

void BridgeFlightLogger::event(
    BridgeFlightOperation operation,
    std::int64_t result,
    std::uint64_t a,
    std::uint64_t b,
    std::uint64_t c) noexcept {
    if (!enabled()) {
        return;
    }
    LARGE_INTEGER now{};
    if (!QueryPerformanceCounter(&now)) {
        return;
    }
    impl_->write(
        impl_->next_sequence.fetch_add(1, std::memory_order_relaxed),
        now.QuadPart,
        'I',
        operation,
        result,
        0,
        a,
        b,
        c);
}

void BridgeFlightLogger::timed_event(
    BridgeFlightOperation operation,
    std::int64_t result,
    std::uint64_t duration_us,
    std::uint64_t a,
    std::uint64_t b,
    std::uint64_t c) noexcept {
    if (!enabled()) {
        return;
    }
    LARGE_INTEGER now{};
    if (!QueryPerformanceCounter(&now)) {
        return;
    }
    impl_->write(
        impl_->next_sequence.fetch_add(1, std::memory_order_relaxed),
        now.QuadPart,
        'I',
        operation,
        result,
        duration_us,
        a,
        b,
        c);
}

BridgeFlightLogger& bridge_flight_logger() noexcept {
    static BridgeFlightLogger logger;
    return logger;
}

void initialize_bridge_flight_logger() noexcept {
    static std::once_flag once;
    try {
        std::call_once(once, [] {
            bridge_flight_logger().initialize(current_module_directory());
        });
    } catch (...) {
    }
}

} // namespace xrfg
