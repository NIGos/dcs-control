#pragma once
// DCS Control (final audit P_EFFICIENCY P1): when Cheeky's interception worker rescans the loaded modules.
//
// Upstream rescanned every module every 250 ms for the whole session (patch_loaded_modules, install_direct_export_hooks:
// ~5 GetModuleHandleW per module, the loader lock thousands of times a second, ~2.8 % of a core in DCS). The hooks they
// install depend only on the loaded modules, and Cheeky already counts every DLL load and unload
// (LdrRegisterDllNotification). A scan now runs
//   - on every tick while the loader notification is not registered (upstream behaviour);
//   - on every tick for the first dcs_hook_scan_startup_ms after the worker starts;
//   - on every tick for dcs_hook_scan_settle_ms after any load or unload: covers the 3 consecutive scans and the 1.5 s
//     a runtime must stay loaded before its hooks go in (runtime_ready_for_direct_hooks, find_rr_runtime);
//   - otherwise once every dcs_hook_scan_safety_ms (anything else that could undo a hook: an IAT rewritten by
//     another component).
#include <cstdint>

namespace cheeky::dcsvr {
inline constexpr std::uint64_t dcs_hook_scan_startup_ms = 20000U;
inline constexpr std::uint64_t dcs_hook_scan_settle_ms = 5000U;
inline constexpr std::uint64_t dcs_hook_scan_safety_ms = 10000U;

struct DcsHookScanPolicy {
    bool started{};
    std::uint64_t sequence{}, start_ms{}, changed_ms{}, scanned_ms{};
    std::uint64_t scans{}, skipped{};
    // notified: the loader notification is registered; sequence: its event count; now_ms: GetTickCount64.
    [[nodiscard]] bool due(const bool notified, const std::uint64_t loader_sequence, const std::uint64_t now_ms) noexcept {
        if (!started) {
            started = true;
            sequence = loader_sequence;
            start_ms = changed_ms = now_ms;
        } else if (loader_sequence != sequence) {
            sequence = loader_sequence;
            changed_ms = now_ms;
        }
        const bool scan = !notified || now_ms - start_ms < dcs_hook_scan_startup_ms ||
            now_ms - changed_ms < dcs_hook_scan_settle_ms || now_ms - scanned_ms >= dcs_hook_scan_safety_ms;
        if (scan) { scanned_ms = now_ms; ++scans; } else ++skipped;
        return scan;
    }
};
}  // namespace cheeky::dcsvr
