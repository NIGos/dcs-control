// DCS Control (0284): see xrfg/stall_note.hpp.
#include "xrfg/stall_note.hpp"
#include "xrfg/bridge_flight_logger.hpp"

#include <Windows.h>
#include <intrin.h>
#include <winternl.h>

#include <mutex>
#include <vector>

namespace xrfg::stall_note {
namespace {

constexpr std::uint64_t kSummaryUs = 30'000'000;
constexpr DWORD kSampleGapMs = 3;

struct State {
    // Written by the frame thread, read by the watcher. serial: odd while a frame is open; frame = serial / 2 + 1.
    std::atomic<std::uint64_t> serial{0};
    std::atomic<std::int64_t> opened{0};
    std::atomic<std::uint32_t> limit{0};
    std::atomic<std::uint32_t> thread_id{0};
    std::atomic<std::uint8_t> call{0};
    std::atomic<std::uint32_t> presenter{0};
    // The samples taken: serial << 2 | count.
    std::atomic<std::uint64_t> sampled{0};
    // Since the last result=9 record.
    std::atomic<std::uint32_t> frames{0}, stalls{0}, stalled_us{0}, stalled_running_us{0};
    std::atomic<std::uint32_t> pending_frames{0}, pending_stalls{0};
    std::atomic<std::uint32_t> saw_running{0}, saw_ready{0}, saw_waiting{0}, saw_unknown{0};

    // The frame thread's own.
    Neighbours neighbours;
    std::uint64_t open_cycles{}, open_counter{}, calls_ticks{};
    std::uint32_t open_processor{}, pending_waits{};
    bool open_cycles_valid{};

    std::mutex watcher_mutex;
    HANDLE watcher{};
    HANDLE stop_event{};
    std::atomic<bool> watching{false};
    Budget budget;
};

// Never destroyed: the watcher may outlive the static destructors.
State& state() noexcept {
    static State* const value = new State;
    return *value;
}

std::int64_t ticks_per_second() noexcept {
    static const std::int64_t value = [] {
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        return frequency.QuadPart;
    }();
    return value;
}
std::int64_t now_ticks() noexcept {
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return counter.QuadPart;
}
std::uint32_t to_us(std::int64_t ticks) noexcept {
    if (ticks <= 0) {
        return 0;
    }
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(
        static_cast<std::uint64_t>(ticks) * 1'000'000U / static_cast<std::uint64_t>(ticks_per_second()), 0xFFFFFFFFU));
}

std::uint32_t processor() noexcept {
    PROCESSOR_NUMBER number{};
    GetCurrentProcessorNumberEx(&number);
    return number.Group * 64U + number.Number;
}

// EfficiencyClass in bits 0-3 (higher is faster), SchedulingClass in bits 4-7; read once.
std::uint8_t processor_class(std::uint32_t index) noexcept {
    static const std::array<std::uint8_t, 256> classes = [] {
        std::array<std::uint8_t, 256> table{};
        ULONG size = 0;
        GetSystemCpuSetInformation(nullptr, 0, &size, GetCurrentProcess(), 0);
        try {
            std::vector<std::byte> buffer(size);
            if (size != 0 && GetSystemCpuSetInformation(
                    reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buffer.data()), size, &size, GetCurrentProcess(), 0)) {
                for (ULONG at = 0; at + sizeof(SYSTEM_CPU_SET_INFORMATION) <= size;) {
                    const auto* const info = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer.data() + at);
                    if (info->Size == 0) {
                        break;
                    }
                    const std::uint32_t slot = info->CpuSet.Group * 64U + info->CpuSet.LogicalProcessorIndex;
                    if (info->Type == CpuSetInformation && slot < table.size()) {
                        table[slot] = static_cast<std::uint8_t>(std::min<unsigned>(info->CpuSet.EfficiencyClass, 15U) |
                            std::min<unsigned>(info->CpuSet.SchedulingClass, 15U) << 4U);
                    }
                    at += info->Size;
                }
            }
        } catch (...) {
        }
        return table;
    }();
    return index < classes.size() ? classes[index] : std::uint8_t{0};
}

struct Threads {
    bool found{};
    std::uint32_t state{}, reason{}, priority{}, switches{};
    std::uint32_t presenter_state{}, presenter_reason{};
    std::uint32_t system_running{}, system_ready{}, own_running{}, own_ready{};
};

using Query = NTSTATUS(NTAPI*)(SYSTEM_INFORMATION_CLASS, PVOID, ULONG, PULONG);

// One reading of every thread's state. Counts and our own two threads only: no other process is named in the log.
Threads read_threads(std::vector<std::byte>& buffer, std::uint32_t thread_id, std::uint32_t presenter) {
    static const auto query = reinterpret_cast<Query>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
    Threads result;
    if (query == nullptr) {
        return result;
    }
    if (buffer.empty()) {
        buffer.resize(2U << 20U);
    }
    ULONG used = 0;
    NTSTATUS status = query(SystemProcessInformation, buffer.data(), static_cast<ULONG>(buffer.size()), &used);
    if (status < 0 && used > buffer.size()) {
        buffer.resize(std::size_t{used} + (1U << 18U));
        status = query(SystemProcessInformation, buffer.data(), static_cast<ULONG>(buffer.size()), &used);
    }
    if (status < 0) {
        return result;
    }
    const DWORD own = GetCurrentProcessId();
    const DWORD watcher = GetCurrentThreadId();
    for (std::size_t at = 0;;) {
        const auto* const process = reinterpret_cast<const SYSTEM_PROCESS_INFORMATION*>(buffer.data() + at);
        const auto process_id = static_cast<DWORD>(reinterpret_cast<std::uintptr_t>(process->UniqueProcessId));
        const auto* const threads = reinterpret_cast<const SYSTEM_THREAD_INFORMATION*>(process + 1);
        for (ULONG index = 0; process_id != 0 && index < process->NumberOfThreads; ++index) {  // 0: the idle threads
            const SYSTEM_THREAD_INFORMATION& thread = threads[index];
            const auto id = static_cast<DWORD>(reinterpret_cast<std::uintptr_t>(thread.ClientId.UniqueThread));
            const Spent spent = spent_of(thread.ThreadState);
            if (id != watcher) {
                result.system_running += spent == Spent::running;
                result.system_ready += spent == Spent::ready;
                result.own_running += process_id == own && spent == Spent::running;
                result.own_ready += process_id == own && spent == Spent::ready;
            }
            if (process_id == own && id == thread_id) {
                result.found = true;
                result.state = thread.ThreadState;
                result.reason = thread.WaitReason;
                result.priority = static_cast<std::uint32_t>(thread.Priority);
                result.switches = thread.Reserved3;  // ContextSwitches
            } else if (process_id == own && presenter != 0 && id == presenter) {
                result.presenter_state = thread.ThreadState;
                result.presenter_reason = thread.WaitReason;
            }
        }
        if (process->NextEntryOffset == 0) {
            return result;
        }
        at += process->NextEntryOffset;
    }
}

void sample(State& s, std::vector<std::byte>& buffer, std::uint64_t serial, std::int64_t opened, std::uint32_t count) {
    const std::uint32_t at_us = to_us(now_ticks() - opened);
    const std::uint8_t call = s.call.load(std::memory_order_relaxed);
    const Threads t = read_threads(buffer, s.thread_id.load(std::memory_order_relaxed),
        s.presenter.load(std::memory_order_relaxed));
    // The frame ended meanwhile: the reading may be of what came after it.
    if (!t.found || s.serial.load(std::memory_order_acquire) != serial) {
        return;
    }
    s.sampled.store(serial << 2U | count, std::memory_order_relaxed);
    switch (spent_of(t.state)) {
    case Spent::running: s.saw_running.fetch_add(1, std::memory_order_relaxed); break;
    case Spent::ready: s.saw_ready.fetch_add(1, std::memory_order_relaxed); break;
    case Spent::waiting: s.saw_waiting.fetch_add(1, std::memory_order_relaxed); break;
    default: s.saw_unknown.fetch_add(1, std::memory_order_relaxed); break;
    }
    if (!s.budget.line()) {
        return;
    }
    const auto byte = [](std::uint32_t value) { return static_cast<std::uint64_t>(std::min(value, 0xFFU)); };
    const auto word = [](std::uint32_t value) { return static_cast<std::uint64_t>(std::min(value, 0xFFFFU)); };
    bridge_flight_logger().timed_event(BridgeFlightOperation::stall_note, 2, at_us,
        byte(t.state) | byte(t.reason) << 8U | byte(t.priority) << 16U | std::uint64_t{call} << 24U |
            byte(t.presenter_state) << 32U | byte(t.presenter_reason) << 40U |
            word(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)) << 48U,
        std::uint64_t{t.switches} | word(t.system_running) << 32U | word(t.system_ready) << 48U,
        word(t.own_running) | word(t.own_ready) << 16U | (serial / 2U + 1U) << 32U);
}

void summary(State& s) noexcept {
    const std::uint32_t frames = s.frames.exchange(0, std::memory_order_relaxed);
    if (frames == 0) {
        return;
    }
    const auto word = [](std::atomic<std::uint32_t>& value) {
        return static_cast<std::uint64_t>(std::min(value.exchange(0, std::memory_order_relaxed), 0xFFFFU));
    };
    const std::uint64_t stalls = s.stalls.exchange(0, std::memory_order_relaxed);
    const std::uint64_t stalled = s.stalled_us.exchange(0, std::memory_order_relaxed);
    const std::uint64_t running = s.stalled_running_us.exchange(0, std::memory_order_relaxed);
    const std::uint64_t seen = word(s.saw_running) | word(s.saw_ready) << 16U | word(s.saw_waiting) << 32U |
        word(s.saw_unknown) << 48U;
    bridge_flight_logger().event(BridgeFlightOperation::stall_note, 9, frames | stalls << 32U, stalled | running << 32U, seen);
    bridge_flight_logger().event(BridgeFlightOperation::stall_note, 8,
        s.pending_frames.exchange(0, std::memory_order_relaxed), s.pending_stalls.exchange(0, std::memory_order_relaxed));
}

DWORD WINAPI watch(void* module) noexcept {
    State& s = state();
    const HANDLE stop = s.stop_event;
    SetThreadDescription(GetCurrentThread(), L"OFXR stall note");
    // Above DCS's workers, or a frame thread without a core would go unseen; it runs a few ms, four times a second at most.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    const HANDLE timer = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    const auto sleep = [&](std::uint32_t microseconds) {
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>(std::max<std::uint32_t>(microseconds, 100U)) * 10;
        const HANDLE handles[]{stop, timer};
        if (timer != nullptr && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
            return WaitForMultipleObjects(2, handles, FALSE, INFINITE) != WAIT_OBJECT_0;
        }
        return WaitForSingleObject(stop, microseconds / 1000U + 1U) != WAIT_OBJECT_0;
    };
    try {
        std::vector<std::byte> buffer;
        std::uint64_t judged = 0;
        std::int64_t last_summary = now_ticks();
        std::uint32_t next = 1000;
        while (sleep(next) && g_enabled.load(std::memory_order_relaxed)) {
            const std::int64_t now = now_ticks();
            if (to_us(now - last_summary) >= kSummaryUs) {
                last_summary = now;
                summary(s);
            }
            const std::uint64_t serial = s.serial.load(std::memory_order_acquire);
            const std::int64_t opened = s.opened.load(std::memory_order_relaxed);
            const std::uint32_t limit = s.limit.load(std::memory_order_relaxed);
            const std::uint32_t since = to_us(now - opened);
            if ((serial & 1U) == 0 || limit == 0 || serial == judged) {
                // Between frames (or this one is done with). No frame for a second: the game is loading or paused.
                next = opened == 0 || since > 1'000'000U ? 50'000U : 2'000U;
                continue;
            }
            if (since < limit) {
                next = limit - since;
                continue;
            }
            if (s.serial.load(std::memory_order_acquire) != serial) {
                next = 100;
                continue;
            }
            judged = serial;
            next = 2'000;
            if (!s.budget.sample(static_cast<std::uint64_t>(now) / static_cast<std::uint64_t>(ticks_per_second()) * 1'000'000U +
                    static_cast<std::uint64_t>(now) % static_cast<std::uint64_t>(ticks_per_second()) * 1'000'000U /
                        static_cast<std::uint64_t>(ticks_per_second()))) {
                continue;
            }
            sample(s, buffer, serial, opened, 1);
            if (!sleep(kSampleGapMs * 1000U)) {
                break;
            }
            if (s.serial.load(std::memory_order_acquire) == serial) {
                sample(s, buffer, serial, opened, 2);
            }
        }
        summary(s);
    } catch (...) {
    }
    if (timer != nullptr) {
        CloseHandle(timer);
    }
    s.watching.store(false, std::memory_order_release);
    FreeLibraryAndExitThread(static_cast<HMODULE>(module), 0);
}

void start(State& s) noexcept {
    try {
        std::scoped_lock lock(s.watcher_mutex);
        if (s.watcher != nullptr) {
            if (WaitForSingleObject(s.watcher, 0) != WAIT_OBJECT_0) {
                return;  // running, or on its way out: the next frame looks again
            }
            CloseHandle(s.watcher);  // it ended by itself with an earlier logger
            s.watcher = nullptr;
        }
        if (s.stop_event == nullptr) {
            s.stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        }
        // The thread's own reference on this module: an unload cannot take its code away.
        HMODULE module = nullptr;
        if (s.stop_event == nullptr || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(&watch), &module)) {
            s.watching.store(true, std::memory_order_relaxed);  // not tried again each frame
            return;
        }
        ResetEvent(s.stop_event);
        s.watching.store(true, std::memory_order_relaxed);
        s.watcher = CreateThread(nullptr, 0, watch, module, 0, nullptr);
        if (s.watcher == nullptr) {
            FreeLibrary(module);
        }
    } catch (...) {
    }
}

}  // namespace

void frame_open() noexcept {
    if (!g_enabled.load(std::memory_order_relaxed)) {
        return;
    }
    State& s = state();
    if (!s.watching.load(std::memory_order_relaxed)) {
        start(s);
    }
    // A frame begun twice without an end (discarded): the later one counts.
    const std::uint64_t serial = s.serial.load(std::memory_order_relaxed);
    const std::uint64_t closed = serial + (serial & 1U);
    if (closed != serial) {
        s.serial.store(closed, std::memory_order_release);
    }
    const std::uint32_t median = s.neighbours.median();
    s.calls_ticks = 0;
    s.pending_waits = 0;
    s.thread_id.store(GetCurrentThreadId(), std::memory_order_relaxed);
    s.limit.store(median == 0 ? 0 : limit_us(median), std::memory_order_relaxed);
    s.open_processor = processor();
    ULONG64 cycles = 0;
    s.open_cycles_valid = QueryThreadCycleTime(GetCurrentThread(), &cycles) != FALSE;
    s.open_cycles = cycles;
    s.open_counter = __rdtsc();
    s.opened.store(now_ticks(), std::memory_order_relaxed);
    s.serial.store(closed + 1U, std::memory_order_release);
}

void frame_close() noexcept {
    if (!g_enabled.load(std::memory_order_relaxed)) {
        return;
    }
    State& s = state();
    const std::uint64_t serial = s.serial.load(std::memory_order_relaxed);
    if ((serial & 1U) == 0) {
        return;
    }
    s.serial.store(serial + 1U, std::memory_order_release);
    if (s.thread_id.load(std::memory_order_relaxed) != GetCurrentThreadId()) {
        return;  // another thread ends the frame: its own time says nothing
    }
    const std::uint32_t part = to_us(now_ticks() - s.opened.load(std::memory_order_relaxed));
    const std::uint32_t limit = s.limit.load(std::memory_order_relaxed);
    const std::uint32_t median = limit != 0 ? s.neighbours.median() : 0;
    s.neighbours.push(part);
    s.frames.fetch_add(1, std::memory_order_relaxed);
    s.pending_frames.fetch_add(s.pending_waits != 0, std::memory_order_relaxed);
    if (limit == 0 || part <= limit) {
        return;
    }
    const std::uint64_t counter = __rdtsc();
    ULONG64 cycles = 0;
    const bool valid = s.open_cycles_valid && QueryThreadCycleTime(GetCurrentThread(), &cycles) != FALSE;
    const std::uint32_t ran = valid ? running_us(part, cycles - s.open_cycles, counter - s.open_counter) : 0;
    s.stalls.fetch_add(1, std::memory_order_relaxed);
    s.pending_stalls.fetch_add(s.pending_waits != 0, std::memory_order_relaxed);
    s.stalled_us.fetch_add(part, std::memory_order_relaxed);
    s.stalled_running_us.fetch_add(ran, std::memory_order_relaxed);
    if (!s.budget.line()) {
        return;
    }
    const std::uint32_t close_processor = processor();
    const std::uint64_t sampled = s.sampled.load(std::memory_order_relaxed);
    const std::uint64_t samples = sampled >> 2U == serial ? sampled & 3U : 0U;
    bridge_flight_logger().timed_event(BridgeFlightOperation::stall_note, 1, part,
        std::uint64_t{ran} | std::uint64_t{median} << 32U,
        std::uint64_t{s.open_processor & 0xFFFFU} | std::uint64_t{close_processor & 0xFFFFU} << 16U |
            std::uint64_t{processor_class(s.open_processor)} << 32U |
            std::uint64_t{processor_class(close_processor)} << 40U | samples << 48U | (valid ? 0ULL : 1ULL << 56U) |
            std::uint64_t{std::min(s.pending_waits, 127U)} << 57U,
        std::uint64_t{to_us(static_cast<std::int64_t>(s.calls_ticks))} | (serial / 2U + 1U) << 32U);
}

void context_wait(bool pending) noexcept {
    State& s = state();
    if (pending && (s.serial.load(std::memory_order_relaxed) & 1U) != 0 &&
        s.thread_id.load(std::memory_order_relaxed) == GetCurrentThreadId()) {
        ++s.pending_waits;
    }
}

void presenter_thread(std::uint32_t thread_id) noexcept {
    if (g_enabled.load(std::memory_order_relaxed)) {
        state().presenter.store(thread_id, std::memory_order_relaxed);
    }
}

void stop() noexcept {
    if (!g_enabled.load(std::memory_order_relaxed)) {
        return;  // the watcher ends by itself
    }
    State& s = state();
    try {
        std::scoped_lock lock(s.watcher_mutex);
        if (s.watcher != nullptr) {
            SetEvent(s.stop_event);
            WaitForSingleObject(s.watcher, INFINITE);
            CloseHandle(s.watcher);
            s.watcher = nullptr;
        }
        s.watching.store(false, std::memory_order_relaxed);
    } catch (...) {
    }
}

CallScope::CallScope(Call call) noexcept {
    if (!g_enabled.load(std::memory_order_relaxed)) {
        return;
    }
    State& s = state();
    if ((s.serial.load(std::memory_order_relaxed) & 1U) != 0 &&
        s.thread_id.load(std::memory_order_relaxed) == GetCurrentThreadId()) {
        entered_ = now_ticks();
        s.call.store(static_cast<std::uint8_t>(call), std::memory_order_relaxed);
    }
}

CallScope::~CallScope() {
    if (entered_ != 0) {
        State& s = state();
        s.call.store(0, std::memory_order_relaxed);
        s.calls_ticks += static_cast<std::uint64_t>(now_ticks() - entered_);
    }
}

}  // namespace xrfg::stall_note
