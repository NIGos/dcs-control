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
// The "done" value is always signalled, also when the worker fails: otherwise DCS's D3D11 queue would wait forever;
// and never before DCS's "ready" value (review H1: DCS's context is flushed when the CPU has to wait for it).
// An SR or queue failure on the worker stops it for the session (the next frames run on the render thread as before)
// and is logged; a DLSS 5 failure does not (its frame is the key-off frame, review L1). The first frame of new
// textures, slot or private SR feature runs inline, where its outcome is known (review H2).
// Only frames whose composite does not depend on the evaluation's outcome go to the worker (dcs_worker_route): no
// PeripheralDlaa, DLSS 5 off, SR only, or DLSS 5 before upscaling in place (the pilot's setting). The rest is unchanged.

namespace {
using cheeky::dcsvr::DcsSerialWorker;
using cheeky::dcsvr::DcsWorkerRoute;

DcsSerialWorker& dcs_transport_worker() noexcept {
    static auto* const worker = [] {
        auto* made = new DcsSerialWorker; // never destroyed: its thread outlives static destruction
        // DCSVR_TRANSPORT_WORKER_INLINE=1 (tests): as if the thread could not be made, so the inline path runs.
        wchar_t value[2]{};
        if (GetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_INLINE", value, 2) == 1 && value[0] == L'1') made->refuse_thread();
        return made;
    }();
    return *worker;
}

// Session state. latched: a failure on the worker sent every later frame back to the render thread.
std::atomic<bool> dcs_worker_latched{};
std::atomic<std::uint32_t> dcs_worker_last_route{~0U};
// Per-second counters for the log line (render thread writes, the worker only adds failures).
std::atomic<std::uint64_t> dcs_worker_frames{}, dcs_worker_inline{}, dcs_worker_failures{};
std::atomic<std::uint64_t> dcs_worker_drain_waits{}, dcs_worker_drain_us{}, dcs_worker_drain_max_us{};
std::atomic<std::uint64_t> dcs_worker_total_frames{};
// Review H2: frames run inline although the worker could take them (the first frame of new textures, slot or private
// SR feature, whose evaluation outcome is not known yet).
std::atomic<std::uint64_t> dcs_worker_first_frames{}, dcs_worker_first_frames_total{};
// Warm-start gate (dcs_transport_worker.hpp, DcsWorkerWarmGate): frames run inline while their view warms up.
std::atomic<std::uint64_t> dcs_worker_warming{};
ULONGLONG dcs_worker_window_start{};

// DCSVR_TRANSPORT_WORKER_WARM_FRAMES / _WARM_MS / _WARM_GAP_MS (tests only; read once): the gate's numbers. The
// fixtures set frames = ms = 0 (the earlier first-frame rule) except the gate's own fixture.
cheeky::dcsvr::DcsWorkerWarmConfig dcs_worker_warm_config() noexcept {
    const auto read = [](const wchar_t* name, const std::uint64_t fallback) noexcept -> std::uint64_t {
        wchar_t value[24]{};
        const auto length = GetEnvironmentVariableW(name, value, 24);
        if (length == 0U || length >= 24U) return fallback;
        std::uint64_t parsed{};
        for (DWORD i = 0; i < length; ++i) {
            if (value[i] < L'0' || value[i] > L'9') return fallback;
            parsed = parsed * 10U + static_cast<std::uint64_t>(value[i] - L'0');
        }
        return parsed;
    };
    cheeky::dcsvr::DcsWorkerWarmConfig config{};
    config.frames = static_cast<std::uint32_t>((std::min)(read(L"DCSVR_TRANSPORT_WORKER_WARM_FRAMES", config.frames),
        static_cast<std::uint64_t>(UINT32_MAX)));
    config.ms = read(L"DCSVR_TRANSPORT_WORKER_WARM_MS", config.ms);
    config.gap_ms = read(L"DCSVR_TRANSPORT_WORKER_WARM_GAP_MS", config.gap_ms);
    return config;
}

// Under transport_mutex (the render thread's evaluate).
cheeky::dcsvr::DcsWorkerWarmGate<8>& dcs_worker_warm_gate() noexcept {
    static auto gate = [] {
        cheeky::dcsvr::DcsWorkerWarmGate<8> made{};
        made.config = dcs_worker_warm_config();
        trace_event("DCS transport worker: warm-start gate %u frames, %llu ms, gap %llu ms (a view's frames go to the "
            "worker only after that many inline frames with its features made)", made.config.frames,
            static_cast<unsigned long long>(made.config.ms), static_cast<unsigned long long>(made.config.gap_ms));
        return made;
    }();
    return gate;
}

// One worker-route frame through the gate; logs a view becoming warm or going back to the render thread.
cheeky::dcsvr::DcsWorkerWarmGate<8>::Step dcs_worker_warm_gate_step(const std::uint64_t view_id,
    const cheeky::dcsvr::DcsWorkerWarmFrame& frame) noexcept {
    const auto step = dcs_worker_warm_gate().step(view_id, frame);
    static std::uint64_t warm_logs{}, cold_logs{};
    if (step.became_warm && (++warm_logs <= 8U || (warm_logs & (warm_logs - 1U)) == 0U))
        trace_event("DCS transport worker: view %llu warm after %u inline frames in %.1f s; its frames go to the worker (%llu)",
            static_cast<unsigned long long>(view_id), step.streak, static_cast<double>(step.run_ms) / 1000.0,
            static_cast<unsigned long long>(warm_logs));
    if (step.went_cold && (++cold_logs <= 8U || (cold_logs & (cold_logs - 1U)) == 0U))
        trace_event("DCS transport worker: view %llu back on the render thread: %s; warm again after %u inline frames "
            "and %llu ms (%llu)", static_cast<unsigned long long>(view_id), cheeky::dcsvr::dcs_worker_warm_name(step.state),
            dcs_worker_warm_gate().config.frames, static_cast<unsigned long long>(dcs_worker_warm_gate().config.ms),
            static_cast<unsigned long long>(cold_logs));
    return step;
}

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

// Review H1: DCS's "ready" Signal sits in DCS's D3D11 command buffer until DCS's context is flushed. When the worker has
// to wait for it on the CPU (its private queue unusable), it asks the render thread, which may be blocked in a drain,
// to flush that context: only on the thread that pushed the frame (the context's own thread). Guarded by the mutex
// (the worker clears the request before the job, and with it the context reference, ends).
std::mutex dcs_worker_flush_mutex;
ID3D11DeviceContext* dcs_worker_flush_context{};
DWORD dcs_worker_flush_thread{};
std::atomic<bool> dcs_worker_flush_requested{};
std::atomic<std::uint64_t> dcs_worker_flushes{};

void dcs_worker_note_flush(const char* const where) noexcept {
    const auto count = dcs_worker_flushes.fetch_add(1U, std::memory_order_relaxed) + 1U;
    if (count <= 8U || (count & (count - 1U)) == 0U)
        trace_event("DCS transport worker: flushed DCS's context %s so its ready signal reaches the GPU before the "
            "CPU signals done (%llu)", where, static_cast<unsigned long long>(count));
}

// On the render thread, while it waits for the worker: flushes DCS's context when the worker asked for it.
void dcs_worker_serve_flush() noexcept {
    if (!dcs_worker_flush_requested.load(std::memory_order_acquire)) return;
    std::lock_guard lock(dcs_worker_flush_mutex);
    if (dcs_worker_flush_context == nullptr || dcs_worker_flush_thread != GetCurrentThreadId()) return;
    dcs_worker_flush_context->Flush();
    dcs_worker_flush_context = nullptr;
    dcs_worker_note_flush("from the render thread's wait");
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

// Review 3: the deferred done waiters' outcomes that need a line (each new one logged once, on the render thread).
void dcs_worker_log_deferred_done() noexcept {
    static std::uint64_t signalled_seen{}, past_seen{}, abandoned_seen{};
    auto& stats = cheeky::dcsvr::dcs_deferred_done_stats();
    const auto signalled = stats.signalled.load(std::memory_order_relaxed);
    const auto past = stats.past_done.load(std::memory_order_relaxed);
    const auto abandoned = stats.abandoned.load(std::memory_order_relaxed);
    if (signalled != signalled_seen) {
        signalled_seen = signalled;
        trace_event("DCS transport worker: a deferred done reached the fence after DCS's late ready value (%llu)",
            static_cast<unsigned long long>(signalled));
    }
    if (past != past_seen) {
        past_seen = past;
        trace_event("DCS transport worker: a deferred done found the fence already past it and did not move it back (%llu)",
            static_cast<unsigned long long>(past));
    }
    if (abandoned != abandoned_seen) {
        abandoned_seen = abandoned;
        trace_event("DCS transport worker: a deferred done waiter gave up after %lu s: DCS's ready value never came (%llu)",
            static_cast<unsigned long>(cheeky::dcsvr::dcs_deferred_done_give_up_ms / 1000U),
            static_cast<unsigned long long>(abandoned));
    }
}

// About once a second while the worker is used: frames evaluated off the render thread and the render thread's waits.
void dcs_worker_log_second() noexcept {
    dcs_worker_log_deferred_done();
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
    trace_event("DCS transport worker: %llu focus evaluations off the render thread in %.2f s (inline %llu, first "
        "frames of new features or textures inline %llu, warm-up inline %llu, render thread waited for the worker %llu "
        "times, %llu us in all, longest %llu us; since start: failures %llu, frames %llu)",
        static_cast<unsigned long long>(frames), static_cast<double>(elapsed) / 1000.0,
        static_cast<unsigned long long>(inline_frames),
        static_cast<unsigned long long>(dcs_worker_first_frames.exchange(0U, std::memory_order_relaxed)),
        static_cast<unsigned long long>(dcs_worker_warming.exchange(0U, std::memory_order_relaxed)),
        static_cast<unsigned long long>(waits),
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
    // DCS's immediate context (a reference held until the job ends) and its thread, to flush it (review H1).
    ID3D11DeviceContext* context{};
    DWORD render_thread{};
    bool on_worker{}; // false: run inline on the render thread (no thread, or a first frame: review H2)
    // Filled by the run, read by the tests (and the next frame through the slot, as before).
    NgxResult result{0xBAD00005U};
    bool nr_succeeded{}, submitted{};
    bool queue_unusable{}; // tests: DCSVR_TRANSPORT_WORKER_TEST_QUEUE_FAIL_AT
    // How dcs_worker_force_done got "done" to the fence when the job did not submit (review 3: the render thread then
    // still queues DCS's D3D11 Wait on done, unless it can never be reached).
    bool done_forced{};
    cheeky::dcsvr::DcsForceDone done_how{cheeky::dcsvr::DcsForceDone::failed};
};

// One job at a time: every transport frame drains the worker before it starts, so the previous job has ended when the
// render thread fills this one (review L5: no per-frame allocation). Used only under transport_mutex.
DcsTransportJob& dcs_transport_job() noexcept {
    static DcsTransportJob job;
    return job;
}

// DCSVR_TRANSPORT_WORKER_TEST_QUEUE_FAIL_AT=<n> (tests only; read once): job n (from 0) finds the private queue
// unusable, as after a failed Wait or Signal while the fence and DCS's device still work (review H1).
bool dcs_worker_test_queue_unusable() noexcept {
    static const long long at = [] {
        wchar_t value[24]{};
        const auto length = GetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_TEST_QUEUE_FAIL_AT", value, 24);
        return length > 0U && length < 24U ? _wtoi64(value) : -1LL;
    }();
    if (at < 0) return false;
    static std::atomic<long long> jobs{};
    return jobs.fetch_add(1, std::memory_order_relaxed) == at;
}

// DCSVR_TRANSPORT_WORKER_TEST_DEFERRED_DELAY_MS=<ms> (tests only; read once): a deferred done waiter holds its signal
// this long after DCS's ready value arrived (review 3: DCS's queue must wait for it, never run ahead to a later ready).
DWORD dcs_worker_test_deferred_delay_ms() noexcept {
    static const DWORD delay = [] {
        wchar_t value[16]{};
        const auto length = GetEnvironmentVariableW(L"DCSVR_TRANSPORT_WORKER_TEST_DEFERRED_DELAY_MS", value, 16);
        return length > 0U && length < 16U ? static_cast<DWORD>(_wtoi(value)) : 0U;
    }();
    return delay;
}

// The "done" value reaches the fence in every case, never before DCS's "ready" (review H1). Normal path: the queue's
// own Signal after the work. On failure: an empty Wait(ready) + Signal(done) on the queue, so the fence still advances
// in order after DCS's ready signal. If the queue itself is unusable: wait on the CPU (bounded) for the ready value,
// flushing DCS's context so that it gets there (inline: here, on the render thread; on the worker: the render thread
// does it in its drain), then signal from the CPU; if ready is still not there, a waiter signals done once it is.
void dcs_worker_force_done(DcsTransportJob& job) noexcept {
    auto& device = *job.device;
    bool flushed_inline{};
    const auto on_wait = [&]() noexcept {
        if (job.context == nullptr) return;
        if (!job.on_worker) {
            if (!flushed_inline) { job.context->Flush(); flushed_inline = true; dcs_worker_note_flush("inline"); }
            return;
        }
        if (dcs_worker_flush_requested.load(std::memory_order_relaxed)) return;
        {
            std::lock_guard lock(dcs_worker_flush_mutex);
            dcs_worker_flush_context = job.context;
            dcs_worker_flush_thread = job.render_thread;
        }
        dcs_worker_flush_requested.store(true, std::memory_order_release);
        dcs_transport_worker().wake_drainers();
    };
    const auto how = cheeky::dcsvr::dcs_force_fence_done(job.queue_unusable ? nullptr : device.queue12, device.fence12,
        job.ready_value, job.done_value, 2000U, on_wait, cheeky::dcsvr::dcs_deferred_done_give_up_ms,
        dcs_worker_test_deferred_delay_ms());
    job.done_forced = true;
    job.done_how = how;
    if (dcs_worker_flush_requested.load(std::memory_order_acquire)) {
        std::lock_guard lock(dcs_worker_flush_mutex);
        dcs_worker_flush_context = nullptr;
        dcs_worker_flush_requested.store(false, std::memory_order_release);
    }
    if (how == cheeky::dcsvr::DcsForceDone::queue)
        trace_event("DCS transport worker: private work not submitted for fence %llu; the fence is signalled after "
            "DCS's inputs so the game never waits on it", static_cast<unsigned long long>(job.done_value));
    else
        trace_event("DCS transport worker: private queue unusable; fence %llu signalled from the CPU (%s)",
            static_cast<unsigned long long>(job.done_value),
            how == cheeky::dcsvr::DcsForceDone::cpu ? "ok"
            : how == cheeky::dcsvr::DcsForceDone::deferred ? "deferred: DCS's ready value was not there after 2 s; "
                "done follows it as soon as it is"
            : "failed, device removed");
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
    // Destroyed last: DCS's context reference outlives the done signal (which may flush it).
    struct ContextReference {
        DcsTransportJob& job;
        ~ContextReference() { if (job.context) { job.context->Release(); job.context = nullptr; } }
    } context_reference{job};
    struct DoneGuard {
        DcsTransportJob& job;
        bool signalled{};
        ~DoneGuard() { if (!signalled) dcs_worker_force_done(job); }
    } done_guard{job};
    // Only a failure on the worker stops it: inline the outcome is known and handled as with the key off.
    const auto stop = [&](const char* reason, const unsigned long long detail) noexcept {
        if (job.on_worker) dcs_worker_latch(reason, detail);
    };
    // A rejected frame breaks the input history, as the render thread's InputHistoryCompletion did.
    const auto input_history_broken = [&]() noexcept {
        static_cast<void>(dlss_nr_input_history_reset(contract.view_id, settings.nr_processing_order, false,
            render_width, render_height));
        skip_d3d12_history(contract.view_id); // no periphery on the worker (dcs_worker_route)
    };
    // As the render thread did when its preparation was rejected after DCS's signal (before DLSS 5 ran).
    const auto skipped = [&](const char* reason, const unsigned long long detail) noexcept {
        if (settings.nr_enabled && !settings.dcs_nr_suppressed) {
            skip_dlss_nr_history(contract.view_id);
            note_dlss_nr_skipped(DlssNrRoute::d3d11_transport, settings,
                "DX12 Transport preparation rejected; see transport status");
        }
        input_history_broken();
        stop(reason, detail);
    };
    if (device->device12 && FAILED(device->device12->GetDeviceRemovedReason())) {
        static_cast<void>(reject_transport(D3D11TransportStatus::synchronization_failed));
        skipped("private D3D12 device removed", static_cast<unsigned long long>(device->device12->GetDeviceRemovedReason()));
        return;
    }
    if ((job.queue_unusable = dcs_worker_test_queue_unusable()) ||
        FAILED(device->queue12->Wait(device->fence12, job.ready_value)) ||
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
        nr_frame.dcs_exposure = dcs_exposure12;
        nr_frame.dcs_exposure_multiplier = dcs_nr_exposure_multiplier(contract);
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
    inputs.exposure = dcs_sr_exposure(contract, dcs_exposure12);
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
        stop("command list close failed", 0U);
        return;
    }
    device->queue12->ExecuteCommandLists(1U, lists);
    crop_motion12_submitted(device->queue12, 1U, lists);
    collect_crop_motion12();
    if (FAILED(device->queue12->Signal(device->fence12, job.done_value))) {
        // Review L4: every write of view->unordered holds transport_mutex (here: the worker's own lock, or the render
        // thread's when inline; the render thread's evaluate holds it from its drain to its return).
        job.view->unordered = true;
        static_cast<void>(reject_transport(D3D11TransportStatus::synchronization_failed));
        input_history_broken();
        stop("queue signal failed", job.done_value);
        return; // DoneGuard signals from the CPU
    }
    done_guard.signalled = true;
    job.submitted = true;
    if (!ngx_succeeded(job.result)) {
        // On the render thread this frame would have gone to DCS's own DLSS; here the composite already used the
        // private output. Stop the worker so every later frame takes the render thread's path again.
        static_cast<void>(reject_transport(D3D11TransportStatus::ngx_evaluation_failed));
        input_history_broken();
        stop("private DLSS SR evaluation failed", job.result);
        return;
    }
    if (device->device12 && FAILED(device->device12->GetDeviceRemovedReason())) {
        // Removed during this job (e.g. inside DLSS 5) although every call above reported success: stop the worker.
        stop("private D3D12 device removed", static_cast<unsigned long long>(device->device12->GetDeviceRemovedReason()));
        return;
    }
    if (job.on_worker && nr_before && !settings.dcs_nr_suppressed && !nr_before_succeeded) {
        // Review L1: the composite read the NR-in-place copy, which a failed DLSS 5 leaves untouched: DCS's colour, the
        // pixels the render thread's path composites after the same failure (byte-checked by the fixtures, also with
        // the colour at a subrect offset). The image is the key-off image, so the worker goes on.
        static std::atomic<std::uint64_t> nr_failures{};
        const auto count = nr_failures.fetch_add(1U, std::memory_order_relaxed) + 1U;
        if (count <= 8U || (count & (count - 1U)) == 0U)
            trace_event("DCS transport worker: DLSS 5 did not run for this frame; the composite used DCS's colour, as "
                "on the render thread (%llu)", static_cast<unsigned long long>(count));
    }
}
}  // namespace

// DCS Control: waits for the transport worker's queued frames (no-op when idle or when the worker is not used). While
// it waits it flushes DCS's context when the worker asks for it (review H1) and logs a watchdog line after 100 ms
// (review M2). It ends early when the worker thread is gone or the process is exiting (review M3).
void dcs_transport_worker_drain() noexcept {
    auto& worker = dcs_transport_worker();
    if (worker.idle()) return;
    bool warned{};
    const auto drained = worker.drain_for([&](const std::uint64_t waited_us) noexcept {
        dcs_worker_serve_flush();
        if (!warned && waited_us >= 100000U) {
            warned = true;
            trace_event("DCS transport worker watchdog: the render thread has waited %.1f ms for the worker (thread %lu)",
                static_cast<double>(waited_us) / 1000.0, static_cast<unsigned long>(worker.thread_id()));
        }
    }, INFINITE);
    dcs_worker_note_drain(drained.waited_us);
    using End = DcsSerialWorker::DrainEnd;
    if (warned || drained.end != End::idle)
        trace_event("DCS transport worker watchdog: the render thread's wait ended after %.1f ms (%s)",
            static_cast<double>(drained.waited_us) / 1000.0,
            // "finished": the wait lasted as long as the worker's queued work (e.g. a DLSS-NR feature create at DLSS 5's
            // start, the same time the render thread spends on it with the key off), not a missed wakeup.
            drained.end == End::idle ? "the worker finished its queued work" : drained.end == End::thread_gone ? "worker thread gone"
            : drained.end == End::process_exit ? "process exiting" : "timeout");
}

// DCS Control (review M3): before the transport is released at unload. True when the worker is idle (released as
// before). False when its work cannot be waited for: the process is exiting or the worker thread is gone (a job killed
// mid-way may hold transport_mutex: never lock it then) or it is still busy after 2 s; the transport is then left
// alone (the process is going away; nothing waits under the loader lock).
bool dcs_transport_worker_drain_for_release() noexcept {
    auto& worker = dcs_transport_worker();
    if (worker.idle()) return true;
    const auto drained = worker.drain_for([](std::uint64_t) noexcept {}, 2000U);
    if (drained.end == DcsSerialWorker::DrainEnd::idle) return true;
    using End = DcsSerialWorker::DrainEnd;
    trace_event("DCS transport worker: the transport is not released (%s, waited %.1f ms)",
        drained.end == End::thread_gone ? "worker thread gone" : drained.end == End::process_exit ? "process exiting"
        : "worker still busy", static_cast<double>(drained.waited_us) / 1000.0);
    return false;
}

