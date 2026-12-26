#include "xrfg/bridge_flight_logger.hpp"
#include "xrfg/copy_gpu_timer.hpp" // DCS Control (0156)
#include "xrfg/pose_drift.hpp" // DCS Control (0224)
#include "xrfg/vram_registry.hpp" // DCS Control (0180)
#include "xrfg/stall_note.hpp" // DCS Control (0284)

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <mutex>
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
    case BridgeFlightOperation::live_settings: // DCS Control (0066)
        return "live_settings";
    case BridgeFlightOperation::foveated_mode: // foveated frame generation
        return "foveated_mode";
    case BridgeFlightOperation::synthesis_busy: // DCS Control (0145)
        return "synthesis_busy";
    case BridgeFlightOperation::copy_gpu: // DCS Control (0156)
        return "copy_gpu";
    case BridgeFlightOperation::pose_drift: // DCS Control (0224)
        return "pose_drift";
    case BridgeFlightOperation::stall_note: // DCS Control (0284)
        return "stall_note";
    case BridgeFlightOperation::edge_lead:
        return "edge_lead";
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
        // DCS Control (0051): no FILE_FLAG_OVERLAPPED. One thread writes
        // the file now (Impl), so there are no concurrent positioned writes
        // for it to keep apart.
        HANDLE file = CreateFileW(
            path.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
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
// DCS Control (0051): the flight log is written by a thread of its own. A
// peer's WPR trace of DCS with frame records on counted 1,000-1,250
// synchronous WriteFile calls a second on its render thread. Now a line is
// formatted on the caller's thread as before and copied into a slot of a
// fixed ring, a bounded lock-free queue (one compare-exchange claims a slot,
// one release store publishes it): no allocation, lock or system call on
// the caller's side. The writer thread drains the ring into one buffer and
// writes it with one WriteFile once 64 KB have gathered or 100 ms have
// passed. It is the only thread that touches the file, so the cap, the
// rotation (0046) and a failed wrap's last line (0045) are plain sequential
// code there, and the shared/exclusive lock and the offset reservations of
// 0042-0046 are gone: each line lands right after the one before it, so the
// file never has a gap, and the ring's order is the file's, which keeps
// every caller thread's lines in the order it logged them. A full ring (the
// writer held up by the disk) drops the line and counts it, and the writer
// writes one record of the count (op=logger c=3) once it has caught up.
// flush_each_event=1 keeps the synchronous write, with FlushFileBuffers, on
// the caller's thread under a lock, for crash forensics; so does a writer
// thread that could not be started.
// DCS Control (0152): a slot holds the line's fields, not its text. The
// caller stores the sequence, the counter, its own thread id and the values
// (no snprintf with %.3f on the render thread, ~19.5 lines a DCS frame), and
// the writer thread formats each line as it drains it: the same format, the
// same fields, the same ring order, so the file is the same byte for byte. A
// line longer than kSlotBytes is still left out and counted (oversized), now
// by the one that formats it.
constexpr std::uint64_t kSlotCount = 16384; // 13 s of frame records
constexpr std::uint32_t kSlotBytes = 244;   // the longest line is 225
constexpr std::size_t kFlushBytes = 64 * 1024;
constexpr std::uint64_t kFlushSlots = kFlushBytes / 128;
constexpr ULONGLONG kFlushIntervalMs = 100;
// DCS Control (0154): the writer no longer wakes every kPollMs to look. It
// sleeps until its next drain is due (kFlushIntervalMs after the last one);
// a caller whose line makes kFlushSlots pending wakes it (one SetEvent, only
// for a burst of 512 lines within 100 ms: a flight logs ~1,600 a second, so
// in flight never), and stop, test_flush and the flush request wake it as
// before. Same drains, same lines, same order: ~10 wake-ups a second instead
// of ~100. kPollMs stays the wait while a test holds the writer.
constexpr DWORD kPollMs = 10;
constexpr DWORD kShutdownWaitMs = 2000;
constexpr ULONGLONG kShutdownDrainMs = 1500;
// DCS Control (0063): how a drain treats a slot claimed but not yet
// published. `pass` ends the pass there (its caller is between two
// instructions); `stopping` waits for it until the deadline (the callers
// still run); `abandon` skips it at once and counts it: at unload or exit
// no thread is left to publish it, so waiting would only spin under the
// loader lock.
enum class DrainMode { pass, stopping, abandon };
} // namespace

struct BridgeFlightLogger::Impl {
    // DCS Control (0051): one line of the ring. `sequence` is the ring
    // position the slot is free for (claimable when it equals the enqueue
    // position) or, once published, that position plus one.
    // DCS Control (0152): a line's fields as the caller gave them, its
    // thread id included; format_line makes the text from them.
    struct Fields {
        std::uint64_t sequence{};
        std::int64_t counter{};
        std::uint64_t duration_microseconds{};
        std::int64_t result{};
        std::uint64_t a{};
        std::uint64_t b{};
        std::uint64_t c{};
        DWORD thread_id{};
        BridgeFlightOperation operation{};
        char phase{};
    };
    struct Slot {
        std::atomic<std::uint64_t> sequence{};
        Fields fields{}; // DCS Control (0152): was the formatted text
    };

    HANDLE file{INVALID_HANDLE_VALUE};
    LARGE_INTEGER frequency{};
    LARGE_INTEGER origin{};
    std::atomic<std::uint64_t> next_sequence{1};
    std::filesystem::path path;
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

    // DCS Control (0051): the ring, shared by the callers and the writer.
    std::unique_ptr<Slot[]> slots;
    // The callers' and the writer's positions a cache line apart.
    char enqueue_padding[64]{};
    std::atomic<std::uint64_t> enqueue_position{0};
    char dequeue_padding[64]{};
    std::atomic<std::uint64_t> dequeue_position{0};
    char dropped_padding[64]{};
    // DCS Control (0063): lines a full ring dropped, and apart from them
    // lines too long for a slot (none today: the longest is 225 bytes of
    // 244), so a count in the c=3 record says which it was.
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<std::uint64_t> oversized{0};
    // DCS Control (0063): slots an unload or exit drain found claimed and
    // never published (their caller's thread was gone), skipped.
    std::uint64_t abandoned{};
    // The writer thread; null in the synchronous mode.
    // DCS Control (0063): and null again once stop_writer has joined it.
    // The thread holds a reference on this module (taken before it starts,
    // given back by FreeLibraryAndExitThread), so a FreeLibrary that comes
    // while it still runs leaves the code mapped until it has left it.
    HANDLE thread{};
    HANDLE wake{};
    HMODULE writer_module{};
    // DCS Control (0063): the writer thread takes the lines (the ring) or
    // the callers write them (synchronous). Atomic: stop_writer and
    // resume_writer switch it while the callers log.
    std::atomic<bool> ring_mode{};
    // DCS Control (0063): a stop_writer whose join timed out: the writer is
    // left to finish on its own, and logging is off.
    bool writer_abandoned{};
    std::atomic<DWORD> writer_thread_id{0};
    std::atomic<bool> stop{};
    std::atomic<bool> flush_requested{};
    std::atomic<bool> test_paused{};
    std::atomic<std::uint64_t> flushed_through{0};
    std::atomic<std::uint64_t> file_writes{0};
    std::atomic<std::uint64_t> caller_file_writes{0};
    std::atomic<std::uint64_t> writer_wakes{0}; // DCS Control (0154): tests
    // The synchronous mode's callers take turns on the file under this.
    // DCS Control (0063): the writer thread drains under it too (alone on
    // it in the ring mode, so it costs nothing), which lets the mode switch
    // while lines are logged: whoever holds it is the file's side.
    SRWLOCK file_lock = SRWLOCK_INIT;
    // The file's side: the writer thread's alone (or, in the synchronous
    // mode, the caller's holding file_lock). write_offset is where the next
    // write goes, the staged bytes not counted.
    std::unique_ptr<char[]> staging;
    std::size_t staged{};
    std::uint64_t write_offset{0};
    bool stopped_at_cap{};
    std::uint64_t dropped_reported{};
    std::uint64_t oversized_reported{}; // DCS Control (0063)
    // DCS Control (0065): the file's side. `close_last`: the close record is
    // the file's last line and nothing has been staged since (append clears
    // it), so a later close (shutdown, the static destructor) adds no second
    // one. `instance_closed`: the teardown wrote it, and the next instance's
    // resume_writer writes the reopen marker first. `lifetime`: the instance
    // lifetime the file is in, from 1 (the reopen marker's a).
    bool close_last{};
    bool instance_closed{};
    std::uint64_t lifetime{1};

    [[nodiscard]] bool asynchronous() const noexcept {
        return ring_mode.load(std::memory_order_acquire);
    }

    // DCS Control (0152): the thread id is a field (the caller's, taken on
    // its own thread), so the writer thread can format the callers' lines.
    [[nodiscard]] int format_line(
        std::array<char, 384>& line, const Fields& fields) const noexcept {
        const double elapsed_ms = frequency.QuadPart > 0
            ? static_cast<double>(fields.counter - origin.QuadPart) * 1000.0 /
                  static_cast<double>(frequency.QuadPart)
            : 0.0;
        const int length = std::snprintf(
            line.data(),
            line.size(),
            "seq=%llu ms=%.3f tid=%lu phase=%c op=%s result=%lld dur_us=%llu "
            "a=%llu b=%llu c=%llu\r\n",
            static_cast<unsigned long long>(fields.sequence),
            elapsed_ms,
            static_cast<unsigned long>(fields.thread_id),
            fields.phase,
            operation_name(fields.operation),
            static_cast<long long>(fields.result),
            static_cast<unsigned long long>(fields.duration_microseconds),
            static_cast<unsigned long long>(fields.a),
            static_cast<unsigned long long>(fields.b),
            static_cast<unsigned long long>(fields.c));
        return length <= 0 || static_cast<std::size_t>(length) >= line.size() ? 0 : length;
    }

    // DCS Control (0152): the fields of a line logged now, on this thread.
    [[nodiscard]] static Fields fields_of(
        std::uint64_t sequence, std::int64_t counter, char phase,
        BridgeFlightOperation operation, std::int64_t result,
        std::uint64_t duration_microseconds, std::uint64_t a, std::uint64_t b,
        std::uint64_t c) noexcept {
        Fields fields;
        fields.sequence = sequence;
        fields.counter = counter;
        fields.duration_microseconds = duration_microseconds;
        fields.result = result;
        fields.a = a;
        fields.b = b;
        fields.c = c;
        fields.thread_id = GetCurrentThreadId();
        fields.operation = operation;
        fields.phase = phase;
        return fields;
    }

    // DCS Control (0152): a caller's line, formatted from its fields, into
    // the staging buffer through the cap check (stage). As before 0152, a
    // line that cannot be formatted is not written and one longer than a
    // slot is left out and counted (oversized, the c=3 record's b).
    void stage_fields(const Fields& fields) noexcept {
        std::array<char, 384> line{};
        const int length = format_line(line, fields);
        if (length == 0) {
            return;
        }
        if (static_cast<std::uint32_t>(length) > kSlotBytes) {
            oversized.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        stage(line.data(), static_cast<std::size_t>(length));
    }

    // DCS Control (0051): positioned and synchronous; returns the bytes
    // written. Only the file's side calls it.
    [[nodiscard]] std::size_t write_at(
        const char* data, std::size_t length, std::uint64_t at) noexcept {
        OVERLAPPED overlapped{};
        overlapped.Offset = static_cast<DWORD>(at & 0xFFFFFFFFull);
        overlapped.OffsetHigh = static_cast<DWORD>(at >> 32);
        file_writes.fetch_add(1, std::memory_order_relaxed);
        if (GetCurrentThreadId() != writer_thread_id.load(std::memory_order_relaxed)) {
            caller_file_writes.fetch_add(1, std::memory_order_relaxed);
        }
        DWORD written = 0;
        if (!WriteFile(file, data, static_cast<DWORD>(length), &written, &overlapped)) {
            return 0;
        }
        if (flush_each_event) {
            static_cast<void>(FlushFileBuffers(file));
        }
        return written;
    }

    // DCS Control (0051): the staged lines to the file, in one write. A
    // failed write loses them but leaves no gap: the offset moves only by
    // what was written.
    void flush_staging() noexcept {
        if (staged == 0 || file == INVALID_HANDLE_VALUE) {
            staged = 0;
            return;
        }
        write_offset += write_at(staging.get(), staged, write_offset);
        staged = 0;
    }

    // DCS Control (0051): a line into the staging buffer, past the cap or
    // not; full at 64 KB, when it is written first.
    void append(const char* data, std::size_t length) noexcept {
        close_last = false; // DCS Control (0065): a line after the close record
        if (staged + length > kFlushBytes) {
            flush_staging();
        }
        std::memcpy(staging.get() + staged, data, length);
        staged += length;
    }

    // DCS Control (0051): a line, wrapping first when it would take the
    // file past the cap.
    void stage(const char* data, std::size_t length) noexcept {
        if (stopped_at_cap || file == INVALID_HANDLE_VALUE) {
            return;
        }
        if (write_offset + staged + length > maximum_bytes) {
            flush_staging();
            wrap();
            if (stopped_at_cap) {
                return;
            }
        }
        append(data, length);
        // DCS Control (0063): the synchronous caller flushes after it
        // (write), not stage: the writer's last drain may run after the
        // switch to the synchronous mode and still gathers its lines.
    }

    // DCS Control (0042): a logger record of the file's side (the header
    // again after a wrap, the last line, the dropped count).
    // DCS Control (0051): through the cap check (stage) or not (append).
    void logger_record(
        std::int64_t result, std::uint64_t a, std::uint64_t b, std::uint64_t c,
        bool capped) noexcept {
        std::array<char, 384> record{};
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        const int length = format_line(
            record, fields_of(next_sequence.fetch_add(1, std::memory_order_relaxed),
                now.QuadPart, 'I', BridgeFlightOperation::logger, result, 0, a, b, c));
        if (length == 0) {
            return;
        }
        if (capped) {
            stage(record.data(), static_cast<std::size_t>(length));
        } else {
            append(record.data(), static_cast<std::size_t>(length));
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
    // DCS Control (0051): on the file's side, so no write is in flight on
    // the old handle.
    // DCS Control (0063): the fresh file is made first, under
    // <name>.next<ext>, and only then is the log renamed over .prev and the
    // fresh file renamed to the log's name. Before, the log replaced .prev
    // first and a fresh file that could not be made then left the log moved
    // back but the older .prev gone. A fresh file that cannot be made now
    // changes nothing. Should the last rename fail (the name was freed a
    // moment before), the fresh file is written under the .next name.
    [[nodiscard]] bool rotate() noexcept {
        try {
            if (path.empty()) {
                return false;
            }
            std::filesystem::path previous = path;
            previous.replace_filename(
                path.stem().native() + L".prev" + path.extension().native());
            std::filesystem::path next = path;
            next.replace_filename(
                path.stem().native() + L".next" + path.extension().native());
            // The same flags as create_log_file.
            HANDLE fresh = CreateFileW(
                next.c_str(),
                GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,
                CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
            if (fresh == INVALID_HANDLE_VALUE) {
                return false;
            }
            if (!MoveFileExW(path.c_str(), previous.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                const DWORD error = GetLastError();
                CloseHandle(fresh);
                static_cast<void>(DeleteFileW(next.c_str()));
                SetLastError(error);
                return false;
            }
            static_cast<void>(MoveFileExW(next.c_str(), path.c_str(), 0));
            CloseHandle(file);
            file = fresh;
            return true;
        } catch (...) {
            return false;
        }
    }

    // DCS Control (0051): the cap reached, with every line before it in
    // the file. The file is rotated out to .prev and a fresh one opened
    // (0046); only when that cannot be done is it cut back as before.
    void wrap() noexcept {
        LARGE_INTEGER beginning{};
        if (test_fail_wrap.load(std::memory_order_relaxed) ||
            (!rotate() &&
             (!SetFilePointerEx(file, beginning, nullptr, FILE_BEGIN) ||
              !SetEndOfFile(file)))) {
            // DCS Control (0042): the file cannot be cut back, so the cap
            // cannot hold: logging stops here, with a last line saying so
            // (c = 2), and every later line is dropped.
            // DCS Control (0045): right after the last line that fit, the
            // place of the first that did not, so there is no gap before it.
            const DWORD error = GetLastError();
            stopped_at_cap = true;
            active.store(false, std::memory_order_relaxed);
            logger_record(static_cast<std::int64_t>(error), 0, 0, 2, false);
            flush_staging();
            return;
        }
        write_offset = 0;
        // DCS Control (0042): the header again, so a wrapped file still says
        // what wrote it and how.
        logger_record(
            XRFG_IMPLEMENTATION_VERSION, header_maximum_mb,
            flush_each_event ? 1u : 0u, GetCurrentProcessId(), false);
    }

    // DCS Control (0051): the caller's side of the ring. Never waits: a
    // full ring drops the line and counts it.
    // DCS Control (0152): the line's fields go in the slot; the length check
    // is made where it is formatted (stage_fields).
    void enqueue(const Fields& fields) noexcept {
        std::uint64_t position = enqueue_position.load(std::memory_order_relaxed);
        for (;;) {
            Slot& slot = slots[position & (kSlotCount - 1)];
            const std::uint64_t sequence = slot.sequence.load(std::memory_order_acquire);
            const auto difference = static_cast<std::int64_t>(sequence - position);
            if (difference == 0) {
                if (enqueue_position.compare_exchange_weak(
                        position, position + 1, std::memory_order_relaxed,
                        std::memory_order_relaxed)) {
                    slot.fields = fields;
                    slot.sequence.store(position + 1, std::memory_order_release);
                    // DCS Control (0154): the line that makes kFlushSlots
                    // pending wakes the writer, which no longer polls.
                    if (position + 1 - dequeue_position.load(std::memory_order_relaxed) ==
                        kFlushSlots) {
                        SetEvent(wake);
                    }
                    return;
                }
            } else if (difference < 0) {
                dropped.fetch_add(1, std::memory_order_relaxed);
                return;
            } else {
                position = enqueue_position.load(std::memory_order_relaxed);
            }
        }
    }

    // DCS Control (0051): the writer's side. Every published line in ring
    // order into the file. A slot claimed but not yet published ends the
    // pass (its caller is between two instructions), except when stopping,
    // which waits for it until `deadline`. Then, caught up, the count of
    // lines a full ring dropped since the last one.
    // DCS Control (0063): under file_lock (or at unload/exit, alone). Every
    // pass is bounded by `deadline`, published slots included, and `mode`
    // says what an unpublished slot does (DrainMode).
    void drain(DrainMode mode, ULONGLONG deadline) noexcept {
        if (!slots) {
            return;
        }
        std::uint64_t position = dequeue_position.load(std::memory_order_relaxed);
        std::uint64_t skipped = 0;
        for (;;) {
            if (position == enqueue_position.load(std::memory_order_acquire) ||
                GetTickCount64() >= deadline) {
                break;
            }
            Slot& slot = slots[position & (kSlotCount - 1)];
            if (slot.sequence.load(std::memory_order_acquire) != position + 1) {
                if (mode == DrainMode::stopping) {
                    SwitchToThread();
                    continue;
                }
                if (mode == DrainMode::pass) {
                    break;
                }
                // abandon: its caller is gone; the slot is left as it is.
                ++skipped;
                dequeue_position.store(++position, std::memory_order_release);
                continue;
            }
            stage_fields(slot.fields); // DCS Control (0152): formatted here
            slot.sequence.store(position + kSlotCount, std::memory_order_release);
            dequeue_position.store(++position, std::memory_order_release);
        }
        // DCS Control (0063): c=3 a= ring-full drops, b= over-length lines.
        const std::uint64_t lost = dropped.load(std::memory_order_relaxed);
        const std::uint64_t long_lines = oversized.load(std::memory_order_relaxed);
        if (lost != dropped_reported || long_lines != oversized_reported) {
            logger_record(0, lost - dropped_reported, long_lines - oversized_reported, 3, true);
            dropped_reported = lost;
            oversized_reported = long_lines;
        }
        // DCS Control (0063): c=4 a= slots abandoned unpublished.
        if (skipped != 0) {
            abandoned += skipped;
            logger_record(0, skipped, 0, 4, true);
        }
        flush_staging();
    }

    // DCS Control (0154): milliseconds on the performance counter. The
    // interval between drains is measured on it: GetTickCount64's 15.6 ms
    // steps would end a 100 ms sleep a step short and wake the writer twice.
    [[nodiscard]] std::int64_t precise_ms() const noexcept {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        return frequency.QuadPart > 0 ? now.QuadPart * 1000 / frequency.QuadPart
                                      : static_cast<std::int64_t>(GetTickCount64());
    }

    void writer_loop() noexcept {
        std::int64_t last_write = precise_ms();
        for (;;) {
            // DCS Control (0154): until the next drain is due, not kPollMs.
            DWORD timeout = kPollMs;
            if (!test_paused.load(std::memory_order_relaxed)) {
                const std::int64_t remaining =
                    last_write + static_cast<std::int64_t>(kFlushIntervalMs) - precise_ms();
                timeout = remaining > 0 ? static_cast<DWORD>(remaining) : 0;
            }
            static_cast<void>(WaitForSingleObject(wake, timeout));
            writer_wakes.fetch_add(1, std::memory_order_relaxed);
            const bool stopping = stop.load(std::memory_order_acquire);
            if (!stopping && test_paused.load(std::memory_order_relaxed)) {
                continue;
            }
            const bool requested = flush_requested.exchange(false, std::memory_order_acq_rel);
            const ULONGLONG now = GetTickCount64();
            const std::int64_t now_precise = precise_ms(); // DCS Control (0154)
            const std::uint64_t pending =
                enqueue_position.load(std::memory_order_relaxed) -
                dequeue_position.load(std::memory_order_relaxed);
            if (stopping || requested || pending >= kFlushSlots ||
                now_precise - last_write >= static_cast<std::int64_t>(kFlushIntervalMs)) {
                // DCS Control (0063): under file_lock, as the synchronous
                // callers write after a switch.
                AcquireSRWLockExclusive(&file_lock);
                drain(stopping ? DrainMode::stopping : DrainMode::pass,
                    now + kShutdownDrainMs);
                ReleaseSRWLockExclusive(&file_lock);
                last_write = now_precise;
                flushed_through.store(
                    dequeue_position.load(std::memory_order_relaxed),
                    std::memory_order_release);
            }
            if (stopping) {
                return;
            }
        }
    }

    static DWORD WINAPI writer_main(void* parameter) noexcept {
        auto* self = static_cast<Impl*>(parameter);
        self->writer_thread_id.store(GetCurrentThreadId(), std::memory_order_relaxed);
        static_cast<void>(SetThreadDescription(GetCurrentThread(), L"OFXR flight log writer"));
        self->writer_loop();
        // DCS Control (0063): the module reference start_writer took for
        // this thread, given back from kernel32 so no code of this module
        // runs after it. stop_writer waits on the thread handle, outside the
        // loader lock (the last xrDestroyInstance); the static destructor
        // never waits on this thread.
        FreeLibraryAndExitThread(self->writer_module, 0);
    }

    // DCS Control (0051): the writer thread and its ring, or false (with
    // nothing left over) for the synchronous mode.
    // DCS Control (0063): again after stop_writer (resume_writer), with the
    // ring kept: its positions go on where they were.
    [[nodiscard]] bool start_writer() noexcept {
        if (!slots) {
            try {
                slots = std::make_unique<Slot[]>(static_cast<std::size_t>(kSlotCount));
            } catch (...) {
                return false;
            }
            for (std::uint64_t index = 0; index < kSlotCount; ++index) {
                slots[index].sequence.store(index, std::memory_order_relaxed);
            }
        }
        if (wake == nullptr) {
            wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        }
        stop.store(false, std::memory_order_relaxed);
        // DCS Control (0063): the module stays loaded while the thread
        // runs; the thread gives this reference back as it ends.
        HMODULE module = nullptr;
        if (wake != nullptr &&
            GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(&Impl::writer_main),
                &module)) {
            writer_module = module;
            thread = CreateThread(nullptr, 0, &Impl::writer_main, this, 0, nullptr);
            if (thread == nullptr) {
                FreeLibrary(module);
                writer_module = nullptr;
            }
        }
        if (thread == nullptr) {
            return false;
        }
        ring_mode.store(true, std::memory_order_release);
        return true;
    }

    // DCS Control (0063): the writer thread stopped and joined (its handle,
    // at most kShutdownWaitMs): the explicit teardown, never the static
    // destructor. New lines go to the file on the callers' threads from
    // here; whatever the writer left in the ring is written first. A join
    // that times out (a disk holding the writer) leaves the writer to
    // finish on its own, keeping this module loaded, and turns logging off
    // so no caller waits behind it.
    void stop_writer() noexcept {
        if (thread == nullptr) {
            return;
        }
        ring_mode.store(false, std::memory_order_release);
        stop.store(true, std::memory_order_release);
        SetEvent(wake);
        if (WaitForSingleObject(thread, kShutdownWaitMs) != WAIT_OBJECT_0) {
            writer_abandoned = true;
            active.store(false, std::memory_order_relaxed);
            return;
        }
        CloseHandle(thread);
        thread = nullptr;
        writer_module = nullptr;
        writer_thread_id.store(0, std::memory_order_relaxed);
        AcquireSRWLockExclusive(&file_lock);
        drain(DrainMode::stopping, GetTickCount64() + kShutdownDrainMs);
        ReleaseSRWLockExclusive(&file_lock);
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
        if (!active.load(std::memory_order_relaxed)) {
            return;
        }

        // DCS Control (0152): only the fields on the caller's thread in the
        // ring mode; the writer formats them.
        const Fields fields = fields_of(
            sequence, counter, phase, operation, result, duration_microseconds, a, b, c);
        if (asynchronous()) {
            enqueue(fields);
            return;
        }
        // DCS Control (0051): the synchronous mode, as before 0051 on the
        // caller's thread, one caller at a time.
        AcquireSRWLockExclusive(&file_lock);
        if (active.load(std::memory_order_relaxed)) {
            // DCS Control (0063): after stop_writer, a line a caller put in
            // the ring as the mode switched goes first (no wait for one
            // still being published: a later caller or the close takes it).
            if (slots && dequeue_position.load(std::memory_order_relaxed) !=
                    enqueue_position.load(std::memory_order_acquire)) {
                drain(DrainMode::pass, GetTickCount64() + kShutdownDrainMs);
            }
            // As before 0152: formatted on the caller, no slot length check.
            std::array<char, 384> line{};
            const int length = format_line(line, fields);
            if (length != 0) {
                stage(line.data(), static_cast<std::size_t>(length));
            }
            flush_staging(); // DCS Control (0063): as stage did before
        }
        ReleaseSRWLockExclusive(&file_lock);
    }

    // DCS Control (0063): the file flushed and closed, with the close
    // record, by whoever holds the file's side. Later lines find the file
    // closed (stage) and are not written.
    void close_file(DrainMode mode) noexcept {
        drain(mode, GetTickCount64() + kShutdownDrainMs);
        if (file == INVALID_HANDLE_VALUE) {
            return;
        }
        // DCS Control (0065): not again when the teardown's close record is
        // still the last line (the drain above wrote nothing).
        if (!close_last) {
            logger_record(0, 0, 0, 0, true);
        }
        flush_staging();
        static_cast<void>(FlushFileBuffers(file));
        CloseHandle(file);
        file = INVALID_HANDLE_VALUE;
    }

    // DCS Control (0065): the close record at the last xrDestroyInstance,
    // under file_lock with the writer joined (or never started). DCS's exit
    // does not reach the static destructor (a 45 min soak's log ended at
    // instance_destroy phase E), so this is the close the log gets. The ring
    // and the pending drop (c=3) and skip (c=4) counts first, then the
    // record, flushed to the disk. The file stays open: later lines are
    // written synchronously after it, and a new instance writes the reopen
    // marker (reopen).
    void close_at_teardown() noexcept {
        drain(DrainMode::stopping, GetTickCount64() + kShutdownDrainMs);
        if (file == INVALID_HANDLE_VALUE || stopped_at_cap) {
            return;
        }
        logger_record(0, 0, 0, 0, true);
        // Staged unless the cap stopped logging on the way (wrap's c=2 line,
        // already flushed, is then the last one).
        const bool staged_close = staged != 0 && !stopped_at_cap;
        flush_staging();
        static_cast<void>(FlushFileBuffers(file));
        close_last = staged_close;
        instance_closed = true;
    }

    // DCS Control (0065): a new instance after close_at_teardown, under
    // file_lock: the reopen marker (op=logger result=0 a= the lifetime, from
    // 2, b= the process id, c=5), so each lifetime's close record is told
    // apart. c=5 is never a header's pid (Windows process ids are multiples
    // of 4).
    void reopen() noexcept {
        if (!instance_closed) {
            return;
        }
        instance_closed = false;
        if (!active.load(std::memory_order_relaxed)) {
            return;
        }
        drain(DrainMode::pass, GetTickCount64() + kShutdownDrainMs);
        ++lifetime;
        logger_record(0, lifetime, GetCurrentProcessId(), 5, true);
        flush_staging();
    }
};

BridgeFlightLogger::BridgeFlightLogger() noexcept = default;

// DCS Control (0063): the static destructor of the layer's logger (at a
// FreeLibrary unload or at process exit, under the loader lock) or a test's
// logger going out of scope. It never waits on the writer thread:
// - joined (stop_writer at the last xrDestroyInstance, or shutdown) or never
//   started: the file is closed (if shutdown has not) and the Impl freed;
// - ended without a join: at process exit Windows ends every other thread
//   before the DLLs' detach, or the writer itself runs this (its
//   FreeLibraryAndExitThread gave back the module's last reference). The
//   ring is drained on this thread without waiting for a slot that will
//   never be published (DrainMode::abandon), the file closed, and the Impl
//   left allocated (its owner may have been ended inside it);
// - still running (a timed-out stop_writer it is still finishing): left
//   alone, file and Impl included.
// The file's lock is only tried: a thread ended at exit may have held it.
// DCS Control (0065): the close record only when the teardown's is not the
// file's last line already (close_file); DCS's exit may not run this at all.
BridgeFlightLogger::~BridgeFlightLogger() {
    try {
        if (!impl_) {
            return;
        }
        frame_records_.store(false, std::memory_order_relaxed);
        hud_capture_.store(0, std::memory_order_relaxed);
        join_probe_.store(false, std::memory_order_relaxed); // 0150
        g_frame_hold_timing.store(false, std::memory_order_relaxed);
        g_copy_gpu_timing.store(false, std::memory_order_relaxed); // 0156
        vram::g_registry.store(false, std::memory_order_relaxed); // 0180
        pose_drift::g_enabled.store(false, std::memory_order_relaxed); // 0224
        stall_note::g_enabled.store(false, std::memory_order_relaxed); // 0284
        Impl& impl = *impl_;
        if (impl.thread == nullptr) {
            impl.active.store(false, std::memory_order_relaxed);
            if (impl.file != INVALID_HANDLE_VALUE &&
                TryAcquireSRWLockExclusive(&impl.file_lock)) {
                impl.close_file(DrainMode::abandon);
                ReleaseSRWLockExclusive(&impl.file_lock);
            }
            if (impl.wake != nullptr) {
                CloseHandle(impl.wake);
                impl.wake = nullptr;
            }
            impl_.reset();
            return;
        }
        const bool own_thread = impl.writer_thread_id.load(std::memory_order_relaxed) ==
            GetCurrentThreadId();
        if (!own_thread && WaitForSingleObject(impl.thread, 0) != WAIT_OBJECT_0) {
            static_cast<void>(impl_.release());
            return;
        }
        impl.active.store(false, std::memory_order_relaxed);
        impl.ring_mode.store(false, std::memory_order_release);
        if (impl.file != INVALID_HANDLE_VALUE &&
            TryAcquireSRWLockExclusive(&impl.file_lock)) {
            impl.close_file(DrainMode::abandon);
            ReleaseSRWLockExclusive(&impl.file_lock);
        }
        static_cast<void>(impl_.release());
    } catch (...) {
    }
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
        // DCS Control (0051): up to 2048 MB (256 before), for DCS Control's
        // 1024 with frame records.
        const UINT maximum_mb = std::clamp<UINT>(
            GetPrivateProfileIntW(
                kConfigurationSection,
                L"max_file_mb",
                32,
                config_path.c_str()),
            1,
            2048);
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
        // DCS Control (0051): the staging buffer for either mode, and the
        // writer thread unless flush_each_event asks for synchronous writes.
        implementation->staging = std::make_unique<char[]>(kFlushBytes);
        implementation->active = true;
        if (!implementation->flush_each_event) {
            static_cast<void>(implementation->start_writer());
        }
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
        // DCS Control (0053): the developer's HUD captures, with logging only.
        hud_capture_.store(
            std::min<UINT>(
                GetPrivateProfileIntW(
                    kConfigurationSection,
                    L"hud_capture",
                    0,
                    config_path.c_str()),
                10000U),
            std::memory_order_relaxed);
        // DCS Control (0150): the layer's JoinProbe, with logging only, on
        // its own developer key or with the per-frame records.
        join_probe_.store(
            frame_records_.load(std::memory_order_relaxed) ||
                GetPrivateProfileIntW(
                    kConfigurationSection,
                    L"join_probe",
                    0,
                    config_path.c_str()) != 0,
            std::memory_order_relaxed);
        // DCS Control (0156): GPU timers on the layer's copies, with logging
        // only (xrfg/copy_gpu_timer.hpp), on their own developer key.
        g_copy_gpu_timing.store(
            GetPrivateProfileIntW(
                kConfigurationSection,
                L"copy_timers",
                0,
                config_path.c_str()) != 0,
            std::memory_order_relaxed);
        // DCS Control (0180): the VRAM allocation registry, with logging only
        // (xrfg/vram_registry.hpp), on its own developer key.
        vram::g_interval_seconds.store(
            std::clamp<UINT>(GetPrivateProfileIntW(
                kConfigurationSection,
                L"vram_registry_interval_s",
                10,
                config_path.c_str()), 1U, 3600U),
            std::memory_order_relaxed);
        vram::g_registry.store(
            GetPrivateProfileIntW(
                kConfigurationSection,
                L"vram_registry",
                0,
                config_path.c_str()) != 0,
            std::memory_order_relaxed);
        // DCS Control (0224): the pose drift diagnostic (GitHub #64), with
        // logging only (xrfg/pose_drift.hpp), on its own developer key.
        pose_drift::g_enabled.store(
            GetPrivateProfileIntW(
                kConfigurationSection,
                L"pose_drift",
                0,
                config_path.c_str()) != 0,
            std::memory_order_relaxed);
        // DCS Control (0284): the stall note (GitHub #86), with logging only
        // (xrfg/stall_note.hpp); on unless the developer key turns it off.
        stall_note::g_enabled.store(
            GetPrivateProfileIntW(
                kConfigurationSection,
                L"stall_note",
                1,
                config_path.c_str()) != 0,
            std::memory_order_relaxed);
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

// DCS Control (0063): the explicit end of the log, outside the loader lock:
// the writer joined (stop_writer), the ring drained, the close record
// written, the file flushed and closed. The Impl stays allocated: a caller
// that passed enabled() just before may still be in write(); it fills a
// ring slot (harmless) or finds the file closed under file_lock, and never
// writes after the close. Before 0063 shutdown freed the Impl under such a
// caller, and at a DLL unload waited, under the loader lock, for a writer
// thread whose exit needed that lock.
void BridgeFlightLogger::shutdown() noexcept {
    try {
        if (!impl_) {
            return;
        }
        frame_records_.store(false, std::memory_order_relaxed); // 0048
        hud_capture_.store(0, std::memory_order_relaxed); // 0053
        join_probe_.store(false, std::memory_order_relaxed); // 0150
        g_frame_hold_timing.store(false, std::memory_order_relaxed);
        g_copy_gpu_timing.store(false, std::memory_order_relaxed); // 0156
        vram::g_registry.store(false, std::memory_order_relaxed); // 0180
        pose_drift::g_enabled.store(false, std::memory_order_relaxed); // 0224
        stall_note::g_enabled.store(false, std::memory_order_relaxed); // 0284
        Impl& impl = *impl_;
        impl.stop_writer();
        if (impl.thread != nullptr) {
            // The join timed out: the writer still owns the file.
            return;
        }
        AcquireSRWLockExclusive(&impl.file_lock);
        impl.active.store(false, std::memory_order_relaxed);
        impl.close_file(DrainMode::stopping);
        ReleaseSRWLockExclusive(&impl.file_lock);
    } catch (...) {
    }
}

// DCS Control (0063): the layer's last xrDestroyInstance, outside the
// loader lock, before the loader unloads the layer: the writer thread
// stopped and joined, logging goes on synchronously (the file stays open
// for the static destructor to close).
// DCS Control (0065): then the close record, flushed (close_at_teardown),
// in either mode; not when the join timed out (the writer still owns the
// file) or logging has stopped.
void BridgeFlightLogger::stop_writer() noexcept {
    if (!impl_) {
        return;
    }
    Impl& impl = *impl_;
    impl.stop_writer();
    if (impl.thread != nullptr) {
        return;
    }
    AcquireSRWLockExclusive(&impl.file_lock);
    if (impl.active.load(std::memory_order_relaxed)) {
        impl.close_at_teardown();
    }
    ReleaseSRWLockExclusive(&impl.file_lock);
}

// DCS Control (0063): a later xrCreateInstance in a process that kept the
// layer loaded: the writer thread again, unless flush_each_event asks for
// synchronous writes or logging has stopped.
// DCS Control (0065): after a teardown's close record, the reopen marker
// first (synchronously, so it precedes the new instance's lines), in either
// mode.
void BridgeFlightLogger::resume_writer() noexcept {
    if (impl_ && impl_->thread == nullptr) {
        AcquireSRWLockExclusive(&impl_->file_lock);
        impl_->reopen();
        ReleaseSRWLockExclusive(&impl_->file_lock);
    }
    if (!impl_ || impl_->flush_each_event || impl_->thread != nullptr ||
        impl_->writer_abandoned || !impl_->active.load(std::memory_order_relaxed)) {
        return;
    }
    static_cast<void>(impl_->start_writer());
}

bool BridgeFlightLogger::test_writer_running() const noexcept {
    return impl_ && impl_->thread != nullptr &&
        WaitForSingleObject(impl_->thread, 0) == WAIT_TIMEOUT;
}

bool BridgeFlightLogger::enabled() const noexcept {
    return impl_ && impl_->active.load(std::memory_order_relaxed);
}

void BridgeFlightLogger::test_fail_wraps() noexcept {
    if (impl_) {
        impl_->test_fail_wrap.store(true, std::memory_order_relaxed);
    }
}

// DCS Control (0051): the test hooks.
BridgeFlightLogger::TestCounters BridgeFlightLogger::test_counters() const noexcept {
    if (!impl_) {
        return {};
    }
    TestCounters counters;
    counters.dropped = impl_->dropped.load(std::memory_order_relaxed);
    counters.oversized = impl_->oversized.load(std::memory_order_relaxed); // 0063
    counters.queued = impl_->enqueue_position.load(std::memory_order_relaxed) -
        impl_->dequeue_position.load(std::memory_order_relaxed);
    counters.file_writes = impl_->file_writes.load(std::memory_order_relaxed);
    counters.caller_file_writes =
        impl_->caller_file_writes.load(std::memory_order_relaxed);
    counters.writer_wakes = impl_->writer_wakes.load(std::memory_order_relaxed); // 0154
    return counters;
}

void BridgeFlightLogger::test_pause_writer(bool paused) noexcept {
    if (impl_) {
        impl_->test_paused.store(paused, std::memory_order_relaxed);
    }
}

void BridgeFlightLogger::test_flush() noexcept {
    if (!impl_ || !impl_->asynchronous()) {
        return;
    }
    const std::uint64_t target = impl_->enqueue_position.load(std::memory_order_acquire);
    const ULONGLONG deadline = GetTickCount64() + 10000;
    while (impl_->flushed_through.load(std::memory_order_acquire) < target &&
           !impl_->test_paused.load(std::memory_order_relaxed) &&
           GetTickCount64() < deadline) {
        impl_->flush_requested.store(true, std::memory_order_release);
        SetEvent(impl_->wake);
        Sleep(1);
    }
}

// DCS Control (0152): tests only.
std::int64_t BridgeFlightLogger::test_origin_counter() const noexcept {
    return impl_ ? impl_->origin.QuadPart : 0;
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
