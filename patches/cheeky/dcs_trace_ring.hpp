#pragma once
// DCS Control (production overhead audit 2026-12-08, item 4): the memory ring of the runtime's trace lines
// (CheekyFoveatedDLSS-Standalone.log, ...). trace_event appends a line here instead of calling WriteFile on the render
// thread; the persistence worker, an error line, a snapshot/command/flush export, a detach, the crash handler and
// process exit write the ring to the file. Tested by CheekyTests --dcs-trace-ring (no line lost, none reordered).
#include <chrono>
#include <cstddef>
#include <cstring>
#include <thread>

namespace cheeky::dcsvr {

// Lines waiting to be written, in the order they were appended. Not locked itself: the owner calls every member under
// its own lock (the runtime's log_mutex), so an append and a flush never interleave and the file gets the lines in the
// order they were appended.
template <std::size_t Capacity>
class DcsTraceRing {
public:
    static constexpr std::size_t capacity = Capacity;

    // Appends one line. A line that does not fit after the waiting ones writes them first (a burst loses nothing); a
    // line longer than the whole ring is written straight after them.
    template <class Sink>
    void append(const char* line, std::size_t length, Sink&& sink) noexcept {
        if (!line || length == 0U) return;
        if (used_ + length > Capacity) flush(sink);
        if (length > Capacity) { sink(line, length); return; }
        std::memcpy(buffer_ + used_, line, length);
        used_ += length;
    }

    // Writes the waiting lines with one sink call and empties the ring.
    template <class Sink>
    void flush(Sink&& sink) noexcept {
        if (used_ == 0U) return;
        sink(static_cast<const char*>(buffer_), used_);
        used_ = 0U;
    }

    [[nodiscard]] std::size_t pending() const noexcept { return used_; }

private:
    char buffer_[Capacity];
    std::size_t used_{};
};

// Runs `write` (a flush of the ring) under `mutex` when the lock is free within wait_ms (0: one try). Otherwise returns
// false: nothing written, nothing lost (the lines stay for the next flush). For callers that must never block on the
// lock: the crash handler (the faulting thread may hold it), a detach from a host's DllMain and process exit (a thread
// that held it may be gone).
template <class Mutex, class Write>
bool dcs_trace_ring_try_flush(Mutex& mutex, unsigned wait_ms, Write&& write) noexcept {
    for (unsigned waited = 0U; !mutex.try_lock(); ++waited) {
        if (waited >= wait_ms) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    write();
    mutex.unlock();
    return true;
}

} // namespace cheeky::dcsvr
