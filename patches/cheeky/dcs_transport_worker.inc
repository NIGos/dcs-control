// DCS Control (A1, Fable audit 2026-12-07): the private D3D12 part of a transport frame on a Cheeky worker thread.
// Included by d3d11_d3d12_transport.cpp after its anonymous namespace (scripts/patch-cheeky.py).
//
// With DcsTransportWorker=1 a focus view's frame is split in two:
//   render thread: everything it did before up to and including the D3D11 Signal of the "inputs ready" fence value
//     (input copies, depth conversion, exposure copy), the copy of DCS's DLSS parameters into the private parameter
//     block (DCS changes its block after the call returns), the D3D11 Wait on the "done" value the private queue will
//     signal, and the composite into DCS's output (GPU-ordered after that Wait);
//   worker: the private queue's Wait on "inputs ready", the command list (barriers, DLSS 5 / DLSS-NR evaluation, DLSS
//     SR evaluation, timestamps), Close, ExecuteCommandLists and the Signal of "done".
// The worker makes the same calls with the same values in the same order as the render thread did, so the GPU work
// and the image are the same; the GPU order is still set by the two fence values. Every NGX call of the transport is
// made on the one worker thread, never two at once: the render thread drains the worker before it uses the private
// device, the NGX runtime or the transport state again (dcs_transport_worker_drain, called at every NGX entry point
// Cheeky hooks and before every transport lock).
//
// The "done" value is always signalled, also when the worker fails: otherwise DCS's D3D11 queue would wait forever.
// A failure on the worker stops it for the session (the next frames run on the render thread as before) and is logged.
// Only frames whose composite does not depend on the evaluation's outcome go to the worker (dcs_worker_route): no
// PeripheralDlaa, DLSS 5 off, SR only, or DLSS 5 before upscaling in place (the pilot's setting). The rest is unchanged.

namespace {
using cheeky::dcsvr::DcsSerialWorker;
using cheeky::dcsvr::DcsWorkerRoute;

DcsSerialWorker& dcs_transport_worker() noexcept {
    static auto* const worker = new DcsSerialWorker; // never destroyed: its thread outlives static destruction
    return *worker;
}

// Session state. latched: a failure on the worker sent every later frame back to the render thread.
std::atomic<bool> dcs_worker_latched{};
std::atomic<std::uint32_t> dcs_worker_last_route{~0U};
// Per-second counters for the log line (render thread writes, the worker only adds failures).
std::atomic<std::uint64_t> dcs_worker_frames{}, dcs_worker_inline{}, dcs_worker_failures{};
std::atomic<std::uint64_t> dcs_worker_drain_waits{}, dcs_worker_drain_us{}, dcs_worker_drain_max_us{};
std::atomic<std::uint64_t> dcs_worker_total_frames{};
ULONGLONG dcs_worker_window_start{};

void dcs_worker_note_drain(const std::uint64_t waited_us) noexcept {
    if (waited_us == 0U) return;
    dcs_worker_drain_waits.fetch_add(1U, std::memory_order_relaxed);
    dcs_worker_drain_us.fetch_add(waited_us, std::memory_order_relaxed);
    auto previous = dcs_worker_drain_max_us.load(std::memory_order_relaxed);
    while (waited_us > previous && !dcs_worker_drain_max_us.compare_exchange_weak(previous, waited_us)) {}
}

void dcs_worker_latch(const char* const reason, const unsigned long long detail) noexcept {
    if (!dcs_worker_latched.exchange(true, std::memory_order_acq_rel))
        trace_event("DCS transport worker stopped for this session: %s (0x%llX); DLSS evaluation is back on the render "
            "thread", reason, detail);
    dcs_worker_failures.fetch_add(1U, std::memory_order_relaxed);
}

// The route of this frame, logged when it changes (engaged, or why not).
void dcs_worker_note_route(const DcsWorkerRoute route) noexcept {
    const auto value = static_cast<std::uint32_t>(route);
    if (dcs_worker_last_route.exchange(value, std::memory_order_acq_rel) == value) return;
    if (route == DcsWorkerRoute::worker && !dcs_transport_worker().start())
        trace_event("DCS transport worker not used: its thread could not be made; DLSS evaluation on the render thread");
    else if (route == DcsWorkerRoute::worker)
        trace_event("DCS transport worker engaged: focus DLSS (transport parameters, NGX SR/DLSS 5 evaluation, "
            "ExecuteCommandLists) runs on thread %lu; the render thread keeps the D3D11 fence signal, wait and composite",
            static_cast<unsigned long>(dcs_transport_worker().thread_id()));
    else
        trace_event("DCS transport worker not used: %s; DLSS evaluation on the render thread",
            cheeky::dcsvr::dcs_worker_route_name(route));
}

// About once a second while the worker is used: frames evaluated off the render thread and the render thread's waits.
void dcs_worker_log_second() noexcept {
    const auto now = GetTickCount64();
    if (dcs_worker_window_start == 0U) { dcs_worker_window_start = now; return; }
    const auto elapsed = now - dcs_worker_window_start;
    if (elapsed < 1000U) return;
    dcs_worker_window_start = now;
    const auto frames = dcs_worker_frames.exchange(0U, std::memory_order_relaxed);
    const auto inline_frames = dcs_worker_inline.exchange(0U, std::memory_order_relaxed);
    const auto waits = dcs_worker_drain_waits.exchange(0U, std::memory_order_relaxed);
    const auto waited = dcs_worker_drain_us.exchange(0U, std::memory_order_relaxed);
    const auto longest = dcs_worker_drain_max_us.exchange(0U, std::memory_order_relaxed);
    trace_event("DCS transport worker: %llu focus evaluations off the render thread in %.2f s (inline %llu, render "
        "thread waited for the worker %llu times, %llu us in all, longest %llu us; failures %llu; total %llu)",
        static_cast<unsigned long long>(frames), static_cast<double>(elapsed) / 1000.0,
        static_cast<unsigned long long>(inline_frames), static_cast<unsigned long long>(waits),
        static_cast<unsigned long long>(waited), static_cast<unsigned long long>(longest),
        static_cast<unsigned long long>(dcs_worker_failures.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(dcs_worker_total_frames.load(std::memory_order_relaxed)));
}

// Everything the worker needs, captured by value on the render thread (pointers into the transport's own state stay
// valid: views and devices are only released after a drain).
struct DcsTransportJob {
    TransportDevice* device{};
    TransportView* view{};
    TransportSlot* slot{};
    std::uint64_t ready_value{}, done_value{};
    Settings settings{};
    Settings nr_settings{};
    DlssFrameContract contract{};
    CropGeometry crop{}, reconstruction{};
    D3D12BackendCallbacks backend{};
    FoveationCenter nr_center{};
    bool has_nr_center{}, nr_gaze_reset{}, nr_before{}, nr_in_place{}, measure_dlss{};
    ID3D12Resource* dcs_exposure12{};
    std::uint32_t render_width{}, render_height{}, out_width{}, out_height{};
    std::uint32_t nr_motion_width{}, nr_motion_height{};
    // Filled by the run, read by the tests (and the next frame through the slot, as before).
    NgxResult result{0xBAD00005U};
    bool nr_succeeded{}, submitted{};
};

// The "done" value reaches the fence in every case. Normal path: the queue's own Signal after the work. On failure:
// an empty Wait(ready) + Signal(done) on the queue, so the fence still advances in order after DCS's ready signal.
// If the queue itself is gone (device removed): wait on the CPU (bounded) for the ready value, then signal from the CPU.
void dcs_worker_force_done(const DcsTransportJob& job) noexcept {
    auto& device = *job.device;
    if (device.queue12 && device.fence12 && SUCCEEDED(device.queue12->Wait(device.fence12, job.ready_value)) &&
        SUCCEEDED(device.queue12->Signal(device.fence12, job.done_value))) {
        trace_event("DCS transport worker: private work not submitted for fence %llu; the fence is signalled after "
            "DCS's inputs so the game never waits on it", static_cast<unsigned long long>(job.done_value));
        return;
    }
    if (!device.fence12) return;
    const auto start = GetTickCount64();
    for (;;) {
        const auto completed = device.fence12->GetCompletedValue();
        if (completed == UINT64_MAX || completed >= job.ready_value) break; // removed, or DCS's inputs are there
        if (GetTickCount64() - start >= 2000U) break;
        Sleep(1);
    }
    const auto signalled = SUCCEEDED(device.fence12->Signal(job.done_value));
    trace_event("DCS transport worker: private queue unusable; fence %llu signalled from the CPU (%s)",
        static_cast<unsigned long long>(job.done_value), signalled ? "ok" : "failed, device removed");
}

// The render thread's private D3D12 work of a transport frame, unchanged, from the queue's Wait on DCS's inputs to
// the Signal of "done" (d3d11_d3d12_transport.cpp, the private SR branch). On the worker it takes the transport lock
// the render thread held for this work.
void dcs_run_transport_job(DcsTransportJob& job, const bool take_lock) noexcept {
    D3D12NgxInterceptionScope private_dx12_scope;
    std::unique_lock lock(transport_mutex, std::defer_lock);
    if (take_lock) lock.lock(); // inline on the render thread it is already held
    auto* const device = job.device;
    auto& slot = *job.slot;
    auto& textures = job.view->textures;
    const auto& settings = job.settings;
    auto& contract = job.contract;
    const auto& crop = job.crop;
    const auto render_width = job.render_width, render_height = job.render_height;
    const auto out_width = job.out_width, out_height = job.out_height;
    const bool nr_before = job.nr_before, measure_dlss = job.measure_dlss; // NR in place (dcs_worker_route)
    auto* const dcs_exposure12 = job.dcs_exposure12;
    ID3D12CommandList* lists[]{device->command_list12};
    struct DoneGuard {
        const DcsTransportJob& job;
        bool signalled{};
        ~DoneGuard() { if (!signalled) dcs_worker_force_done(job); }
    } done_guard{job};
    // A rejected frame breaks the input history, as the render thread's InputHistoryCompletion did.
    const auto input_history_broken = [&]() noexcept {
        static_cast<void>(dlss_nr_input_history_reset(contract.view_id, settings.nr_processing_order, false,
            render_width, render_height));
    };
    // As the render thread did when its preparation was rejected after DCS's signal (before DLSS 5 ran).
    const auto skipped = [&](const char* reason, const unsigned long long detail) noexcept {
        if (settings.nr_enabled && !settings.dcs_nr_suppressed) {
            skip_dlss_nr_history(contract.view_id);
            note_dlss_nr_skipped(DlssNrRoute::d3d11_transport, settings,
                "DX12 Transport preparation rejected; see transport status");
        }
        input_history_broken();
        dcs_worker_latch(reason, detail);
    };
    if (device->device12 && FAILED(device->device12->GetDeviceRemovedReason())) {
        static_cast<void>(reject_transport(D3D11TransportStatus::synchronization_failed));
        skipped("private D3D12 device removed", static_cast<unsigned long long>(device->device12->GetDeviceRemovedReason()));
        return;
    }
    if (FAILED(device->queue12->Wait(device->fence12, job.ready_value)) ||
        FAILED(slot.allocator->Reset()) ||
        FAILED(device->command_list12->Reset(slot.allocator, nullptr))) {
        static_cast<void>(reject_transport(D3D11TransportStatus::synchronization_failed));
        skipped("queue wait or command list reset failed", 0U);
        return;
    }

    transition(device->command_list12, textures.color.resource12,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(device->command_list12, textures.depth.resource12,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(device->command_list12, textures.motion_vectors.resource12,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(device->command_list12, textures.output.resource12,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (dcs_exposure12) transition(device->command_list12, dcs_exposure12,
        D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

    if (measure_dlss) {
        slot.dlss_peripheral_timing_recorded = false;
    }

    bool nr_before_succeeded{};
    if (nr_before && settings.dcs_nr_suppressed) {
        if (measure_dlss) device->command_list12->EndQuery(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP, 4U);
        slot.dlss_nr_timing_foveated = settings.nr_foveated;
    } else if (nr_before) {
        // dcs_worker_route: in place only (the SR input is NR's input; the depth and motion copies are NR's).
        if (measure_dlss) device->command_list12->EndQuery(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP, 4U);
        slot.dlss_nr_timing_foveated = settings.nr_foveated;
        transition(device->command_list12, textures.color.resource12,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        DlssNrFrame nr_frame{contract.view_id, DlssNrRoute::d3d11_transport,
            device->command_list12, textures.color.resource12, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            textures.depth.resource12, textures.motion_vectors.resource12,
            render_width, render_height, out_width, out_height,
            0U, 0U, render_width, render_height, 0U, 0U, job.nr_motion_width, job.nr_motion_height,
            dlss_nr_ngx_motion_uv_scale(contract.motion_vector_scale_x, render_width),
            dlss_nr_ngx_motion_uv_scale(contract.motion_vector_scale_y, render_height),
            contract.depth_inverted, contract.reset, contract.create_flags};
        nr_frame.jitter_uv_x = dlss_nr_ngx_motion_uv_scale(contract.jitter_x, render_width);
        nr_frame.jitter_uv_y = dlss_nr_ngx_motion_uv_scale(contract.jitter_y, render_height);
        nr_frame.motion_vectors_jittered = (contract.create_flags & (1U << 2U)) != 0U;
        nr_frame.reset = nr_frame.reset || !dlss_nr_input_history_compatible(contract.view_id,
            settings.nr_processing_order, true, render_width, render_height);
        nr_frame.processing_width = render_width;
        nr_frame.processing_height = render_height;
        nr_frame.center = job.nr_center;
        nr_frame.has_center = job.has_nr_center;
        nr_frame.reset = nr_frame.reset || job.nr_gaze_reset;
        auto processing_settings = job.nr_settings;
        processing_settings.nr_alignment_border_enabled = false;
        nr_before_succeeded = evaluate_dlss_nr(nr_frame, processing_settings);
        transition(device->command_list12, textures.color.resource12,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    if (nr_before && measure_dlss) {
        device->command_list12->EndQuery(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP, 5U);
        device->command_list12->ResolveQueryData(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP,
            4U, 2U, slot.dlss_timing_readback, 4U * sizeof(std::uint64_t));
    }
    contract.reset = dlss_nr_input_history_reset(contract.view_id, settings.nr_processing_order,
        nr_before_succeeded, render_width, render_height) || contract.reset;
    job.nr_succeeded = nr_before_succeeded;

    D3D12DlssInputs inputs{};
    inputs.color = textures.color.resource12;
    inputs.depth = textures.depth.resource12;
    inputs.motion_vectors = textures.motion_vectors.resource12;
    inputs.output = textures.output.resource12;
    inputs.exposure = dcs_exposure12;
    // mirror_transport_parameters / dcs_mirror_transport_exposure ran on the render thread (DCS's block).
    if (measure_dlss) {
        device->command_list12->EndQuery(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP, 0U);
    }
    D3D12BackendTiming backend_timing{};
    backend_timing.query_heap = measure_dlss ? slot.dlss_timing_heap : nullptr;
    job.result = evaluate_d3d12_backend(
        device->command_list12, contract, inputs,
        device->ngx_parameters, job.reconstruction, job.backend,
        &backend_timing, &crop
    );
    if (measure_dlss) {
        if (!backend_timing.sr_timestamp_written) {
            device->command_list12->EndQuery(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP, 1U);
        }
        device->command_list12->ResolveQueryData(slot.dlss_timing_heap, D3D12_QUERY_TYPE_TIMESTAMP,
            0U, 2U, slot.dlss_timing_readback, 0U);
        slot.dlss_timing_query_count = nr_before ? 6U : slot.dlss_peripheral_timing_recorded ? 4U : 2U;
    }

    transition(device->command_list12, textures.output.resource12,
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    transition(device->command_list12, textures.motion_vectors.resource12,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    transition(device->command_list12, textures.depth.resource12,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    transition(device->command_list12, textures.color.resource12,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    if (dcs_exposure12) transition(device->command_list12, dcs_exposure12,
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    if (FAILED(device->command_list12->Close())) {
        static_cast<void>(reject_transport(D3D11TransportStatus::synchronization_failed));
        input_history_broken();
        dcs_worker_latch("command list close failed", 0U);
        return;
    }
    device->queue12->ExecuteCommandLists(1U, lists);
    crop_motion12_submitted(device->queue12, 1U, lists);
    collect_crop_motion12();
    if (FAILED(device->queue12->Signal(device->fence12, job.done_value))) {
        job.view->unordered = true;
        static_cast<void>(reject_transport(D3D11TransportStatus::synchronization_failed));
        input_history_broken();
        dcs_worker_latch("queue signal failed", job.done_value);
        return; // DoneGuard signals from the CPU
    }
    done_guard.signalled = true;
    job.submitted = true;
    if (!ngx_succeeded(job.result)) {
        // On the render thread this frame would have gone to DCS's own DLSS; here the composite already used the
        // private output. Stop the worker so every later frame takes the render thread's path again.
        static_cast<void>(reject_transport(D3D11TransportStatus::ngx_evaluation_failed));
        input_history_broken();
        dcs_worker_latch("private DLSS SR evaluation failed", job.result);
        return;
    }
    if (nr_before && !settings.dcs_nr_suppressed && !nr_before_succeeded) {
        // The composite read the NR-in-place copy, which a failed NR leaves untouched (the same pixels as DCS's
        // colour). Later frames go back to the render thread's path, where the failure picks DCS's colour itself.
        dcs_worker_latch("DLSS 5 evaluation did not run", 0U);
    }
}
}  // namespace

// DCS Control: waits for the transport worker's queued frames (no-op when idle or when the worker is not used).
void dcs_transport_worker_drain() noexcept {
    dcs_worker_note_drain(dcs_transport_worker().drain());
}

