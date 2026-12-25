#pragma once

#include <Windows.h>
#include <atomic>
#include <cstdint>

struct ID3D12CommandQueue;
struct ID3D12GraphicsCommandList;

namespace cheeky::foveated_dlss {

void set_addon_modules(HMODULE addon, HMODULE reshade) noexcept;
void log_message(int level, const char* message) noexcept;
void log_info(const char* message) noexcept;
void log_warning(const char* message) noexcept;
void log_error(const char* message) noexcept;
void trace_event(const char* format, ...) noexcept;
void close_trace_log() noexcept;
// DCS Control (audit 2026-12-08, item 4): set by the runtime, whose trace lines wait in a ring; the crash handler calls it.
inline std::atomic<void (*)() noexcept> trace_crash_flush{nullptr};

void note_d3d12_command_list_submission(
    ID3D12CommandQueue* queue,
    ID3D12GraphicsCommandList* command_list
) noexcept;
void note_d3d12_present(ID3D12CommandQueue* queue) noexcept;
void note_d3d12_command_list_reset(ID3D12GraphicsCommandList* command_list) noexcept;
struct GpuTimingStatus {
    std::uint64_t recorded{}, submitted{}, completed{}, published{}, discarded{}, failures{};
    std::uint32_t waiting_submission{}, waiting_gpu{}, last_error{};
};
GpuTimingStatus gpu_timing_status() noexcept;

[[nodiscard]] bool start_interception() noexcept;
struct LateAttachStatus {
    bool streamline_options_hooked{}, streamline_options_seen{}, streamline_native_fallback{};
    std::uint64_t streamline_fallback_calls{};
};
LateAttachStatus late_attach_status() noexcept;
void stop_interception() noexcept;
[[nodiscard]] bool install_early_loader_interception() noexcept;
void uninstall_early_loader_interception() noexcept;

}  // namespace cheeky::foveated_dlss
