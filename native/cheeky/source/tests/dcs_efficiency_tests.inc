// DCS Control: final audit P_EFFICIENCY items in Cheeky. Included by tests/openxr_calibration_tests.cpp (--dcs-status);
// uses its require().
// P1: when the interception worker rescans the loaded modules (dcs_hook_scan_policy.hpp). The worker ticks every 250 ms.
void dcs_hook_scan_policy_test() {
    using namespace cheeky::dcsvr;
    constexpr std::uint64_t tick = 250U, t0 = 1000000U;
    // Without the loader notification every tick scans, as upstream.
    DcsHookScanPolicy blind;
    for (std::uint64_t t = t0; t < t0 + 60000U; t += tick)
        require(blind.due(false, 7U, t), "No loader notification: every tick scans");
    DcsHookScanPolicy policy;
    std::uint64_t t = t0;
    // Startup: every tick for 20 s.
    for (; t < t0 + dcs_hook_scan_startup_ms; t += tick) require(policy.due(true, 3U, t), "Every tick scans during startup");
    // Quiet: one safety rescan every 10 s, nothing else.
    unsigned scans{};
    const auto quiet_from = t;
    for (; t < quiet_from + 60000U; t += tick) scans += policy.due(true, 3U, t) ? 1U : 0U;
    require(scans == 6U, "Quiet session: one rescan every 10 s");
    // A DLL load: every tick scans for 5 s (3 consecutive scans and a 1.5 s stability window fit), from that tick on.
    const auto load_at = t;
    require(policy.due(true, 4U, t), "The tick after a load scans");
    for (t += tick; t < load_at + dcs_hook_scan_settle_ms; t += tick)
        require(policy.due(true, 4U, t), "Every tick scans while a load settles");
    // An unload counts the same; so does a load during the settle window (the window restarts).
    const auto unload_at = t;
    require(policy.due(true, 5U, t), "The tick after an unload scans");
    t += 3U * tick;
    require(policy.due(true, 6U, t), "A second load in the window scans");
    for (t += tick; t < unload_at + 3U * tick + dcs_hook_scan_settle_ms; t += tick)
        require(policy.due(true, 6U, t), "The window restarts at the last load");
    // Then quiet again, and the safety interval counts from the last scan.
    const auto settled = t;
    unsigned later{};
    for (; t < settled + dcs_hook_scan_safety_ms - tick; t += tick) later += policy.due(true, 6U, t) ? 1U : 0U;
    require(later == 0U, "No rescan before the safety interval after the last scan");
    require(policy.due(true, 6U, t), "The safety rescan comes 10 s after the last scan");
    require(policy.scans > 0U && policy.skipped > 0U, "Counters for the idle log line");
}
