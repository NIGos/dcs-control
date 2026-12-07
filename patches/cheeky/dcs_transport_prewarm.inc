// DCS Control (final audit Q_LOAD3D_BURST #1): the private D3D12 device, its NGX Init_Ext and the DLSS-NR runtime
// made when DCS creates a deferred focus feature (mission load, session start), not at the first focus evaluation.
// Included by d3d11_d3d12_transport.cpp after its anonymous namespace (scripts/patch-cheeky.py).
//
// Upstream created them inside the first 3D frame, on DCS's render thread: ~2 s (device, queue, fences, depth
// converter, NGX Init_Ext mapping the 266 MB DLSS-NR runtime) of a first frame that lasted 2.5-3.7 s. The objects are
// the same (find_or_create_device's cache is keyed by DCS's D3D11 device and the SR snippet, both known at creation),
// made with the same calls, so the first evaluation finds them ready. Anything missing or failing leaves today's lazy
// path untouched: the retry deadline a failed attempt sets is cleared, so the first evaluation tries again at once.
// Per-view work (shared textures, the SR and NR features) still needs DCS's real texture formats and stays at the
// first evaluation.

namespace {
double dcs_prewarm_ms(const LARGE_INTEGER& from) noexcept {
    LARGE_INTEGER now{}, frequency{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return frequency.QuadPart ? 1000.0 * static_cast<double>(now.QuadPart - from.QuadPart) /
        static_cast<double>(frequency.QuadPart) : 0.0;
}
}  // namespace

bool dcs_prewarm_d3d11_transport(ID3D11DeviceContext* const context, const D3D11TransportNgx& ngx,
    const bool with_nr) noexcept {
    if (context == nullptr || ngx.runtime_module == nullptr || ngx.feature_module == nullptr ||
        ngx.init_ext == nullptr || ngx.allocate_parameters == nullptr || ngx.shutdown == nullptr ||
        ngx.backend.create_feature == nullptr || ngx.backend.evaluate_feature == nullptr ||
        ngx.backend.release_feature == nullptr) {
        trace_event("DCS transport prewarm skipped: NGX transport callbacks not available yet; "
            "the private D3D12 device is made at the first focus evaluation");
        return false;
    }
    ID3D11Device* device11{};
    context->GetDevice(&device11);
    if (device11 == nullptr) return false;
    LARGE_INTEGER started{};
    QueryPerformanceCounter(&started);
    const char* device_state = "failed";
    const char* nr_state = with_nr ? "failed" : "not needed (DLSS 5 off)";
    double device_ms{}, nr_ms{};
    bool ready{};
    dcs_transport_worker_drain(); // DCS Control (A1): never with the transport worker running
    {
        std::lock_guard lock(transport_mutex);
        if (!recover_init_contract(ngx)) {
            device_state = "skipped (no NGX init contract yet)";
        } else {
            bool existed{};
            for (const auto& device : transport_devices)
                existed = existed || (device.device11 == device11 && device.feature_module == ngx.feature_module &&
                    device.ngx_initialized);
            dcs_device_create_site = "focus feature creation (prewarm)";
            auto* const device = find_or_create_device(device11, ngx);
            dcs_device_create_site = nullptr;
            device_ms = dcs_prewarm_ms(started);
            if (device == nullptr) {
                // Keep the first evaluation exactly as it was without the prewarm: no retry deadline.
                for (auto& entry : transport_devices)
                    if (entry.device11 == device11 && entry.feature_module == ngx.feature_module)
                        entry.initialization_retry_after = 0U;
            } else {
                ready = true;
                device_state = existed ? "already ready" : "made";
                if (with_nr) {
                    LARGE_INTEGER nr_started{};
                    QueryPerformanceCounter(&nr_started);
                    nr_state = dcs_prewarm_dlss_nr_runtime(device->device12) ? "ready" : "failed (as it would at the first NR frame)";
                    nr_ms = dcs_prewarm_ms(nr_started);
                }
            }
        }
    }
    release(device11);
    trace_event("DCS transport prewarm at the focus feature's creation: private D3D12 device + NGX init %s in %.1f ms; "
        "DLSS-NR runtime %s in %.1f ms; total %.1f ms (before the first 3D frame)", device_state, device_ms, nr_state,
        nr_ms, dcs_prewarm_ms(started));
    return ready;
}
