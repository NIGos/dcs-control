#pragma once
// DCS VR Control (0007): what the GPU is doing, sampled off the render path.
//
// A thread of its own reads, a few times a second:
//  - busy time: the operating system's GPU scheduler counters
//    (D3DKMTQueryStatistics) - per engine (node), how long this process's
//    work ran on it, and how long anything ran on it at all - reduced to the
//    busiest engine and handed with the application frames counted since the
//    last sample to an xrfg::latency::GpuBusyMeter (see there for what the
//    figure is and is not);
//  - memory, when asked for: IDXGIAdapter3::QueryVideoMemoryInfo for the
//    local segment group (this process's CurrentUsage and its Budget), the
//    adapter's dedicated memory from its description, and what every process
//    together has resident in the adapter's dedicated segments (the
//    scheduler's segment statistics; 0 where they cannot be read).
// Nothing here is on any frame call: the frame paths only read the last
// snapshot. gdi32's D3DKMTQueryStatistics is looked up at run time and
// nothing else is needed (no NVML, no vendor library); where it is missing
// the busy reading simply never becomes valid.
#include <atomic>
#include <cstdint>
#include <memory>

#include <windows.h>

#include "xrfg/diagnostic_overlay_model.hpp"
#include "xrfg/latency_control.hpp"

namespace xrfg {

struct GpuStatsSnapshot {
    latency::GpuBusyReading busy;
    VramStatus vram;
    // DCS Control (0153): when `vram` was read (steady clock, ns; 0 never)
    // and how many memory readings the sampler has taken.
    latency::Nanoseconds vram_at{};
    std::uint64_t vram_samples{};
};

// DCS Control (0153): the memory reading has two consumers, both behind
// `[ofxr] diag_vram`: the flight log's vram_status record (once a second
// while logging is on) and the diagnostic panel's VRAM line (while the panel
// is shown). It is sampled only while one of them reads it; with neither
// (diag_vram on, logging off, panel hidden) the sampler reads no memory.
[[nodiscard]] inline constexpr bool gpu_stats_vram_wanted(
    bool diag_vram, bool logging, bool panel_visible) noexcept {
    return diag_vram && (logging || panel_visible);
}

// DCS Control (0153): the reading the panel is given. While memory is wanted
// the sampler reads it every kVramIntervalMs, so this is the snapshot's
// reading, as before. A reading older than kVramStaleNs (the panel just
// opened after memory was not wanted, and the fresh reading the sampler takes
// at once has not landed) is not shown as current: the panel's line reads
// "not available", as before the first reading of a session, until it lands.
inline constexpr latency::Nanoseconds kVramStaleNs = 1000 * latency::kMillisecond;
[[nodiscard]] inline VramStatus gpu_stats_vram_for_panel(
    const GpuStatsSnapshot& snapshot, latency::Nanoseconds now) noexcept {
    if (snapshot.vram_at == 0 || now - snapshot.vram_at > kVramStaleNs) {
        return VramStatus{};
    }
    return snapshot.vram;
}

class GpuStatsSampler {
public:
    // `frames`: the application frames ended so far, read at each busy
    // sample; must outlive the sampler.
    GpuStatsSampler(
        LUID adapter,
        bool sample_busy,
        bool sample_vram,
        const std::atomic<std::uint64_t>* frames) noexcept;
    ~GpuStatsSampler();
    GpuStatsSampler(const GpuStatsSampler&) = delete;
    GpuStatsSampler& operator=(const GpuStatsSampler&) = delete;

    [[nodiscard]] GpuStatsSnapshot snapshot() const noexcept;
    // DCS Control (0095): memory sampling on or off while the sampler runs
    // (`[ofxr] diag_vram` changed live). Its thread takes it at its next
    // wake, within kBusyIntervalMs; off keeps the last reading. A sampler
    // made with neither busy time nor memory has no thread: nothing changes.
    // DCS Control (0153): the layer turns it on and off as a consumer starts
    // or stops reading memory (gpu_stats_vram_wanted). On wakes the thread
    // at once, so the first reading lands without waiting for the next busy
    // sample; the busy sampling keeps its own schedule either way.
    void set_sample_vram(bool sample_vram) noexcept;

    static constexpr std::int64_t kBusyIntervalMs = 250;
    // At most twice a second.
    static constexpr std::int64_t kVramIntervalMs = 500;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace xrfg
