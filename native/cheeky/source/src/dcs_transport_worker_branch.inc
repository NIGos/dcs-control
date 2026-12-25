    // DCS Control (A1): the render thread's half of a frame whose private D3D12 work runs on the transport worker
    // (dcs_transport_worker.inc). Included inside evaluate_d3d11_via_d3d12 (scripts/patch-cheeky.py).
    // Start-up stall review: the shared fence is always below the next value handed out (every value comes from this
    // counter). If it is not, never queue on the worker (its Wait(done) on DCS's queue could wait for a value the fence
    // has to move back to): the worker stops for the session, the counter moves past the fence, the frame runs inline.
    bool dcs_fence_ordered = true;
    if (device->fence12 != nullptr) {
        const auto completed = device->fence12->GetCompletedValue();
        if (cheeky::dcsvr::dcs_fence_past_next(completed, device->next_fence_value)) {
            dcs_fence_ordered = false;
            dcs_worker_latch("the shared fence is already at or past the next value", completed);
            trace_event("DCS transport worker: shared fence at %llu, next value %llu; values continue after the fence",
                static_cast<unsigned long long>(completed), static_cast<unsigned long long>(device->next_fence_value));
            device->next_fence_value = completed + 1U;
        }
    }
    const auto ready_value = device->next_fence_value++;
    if (FAILED(context4->Signal(device->fence11, ready_value))) {
        release(context4);
        return reject_transport(D3D11TransportStatus::synchronization_failed);
    }
    // DCS's parameter block is read here, on DCS's thread: DCS changes it after this call returns. The private block
    // gets the same values the render thread wrote before (nothing on the worker reads or writes them before SR).
    mirror_transport_parameters(device->ngx_parameters, parameters, contract);
    dcs_mirror_transport_exposure(*device, contract, dcs_exposure12);
    const auto done_value = device->next_fence_value++;
    slot.done_value = done_value;
    // The worker reports a skipped DLSS 5 and breaks the input history itself when it fails.
    nr_attempt.attempted = true;
    input_completion.complete = true;
    sr_history.evaluated = true;
    // Warm-start gate (dcs_transport_worker.hpp): the worker takes this view's frames only once its private SR and DLSS 5
    // features exist and it ran its warm-up inline (review H2's first frames are part of it). Every other frame runs
    // inline below, where the private queue's Signal(done) is submitted before DCS's Wait(done).
    const bool dcs_sr_feature_ready = dcs_d3d12_feature_ready(contract, reconstruction, device->ngx_parameters);
    const bool dcs_nr_runs = nr_before && !settings.dcs_nr_suppressed;
    const auto dcs_nr_feature = dcs_nr_runs ? dcs_dlss_nr_feature_identity(contract.view_id) : std::uintptr_t{};
    const auto warm = dcs_worker_warm_gate_step(static_cast<std::uint64_t>(contract.view_id),
        {dcs_slot_fresh, dcs_sr_feature_ready, dcs_nr_runs, dcs_nr_feature, GetTickCount64()});
    const bool first_frame = dcs_slot_fresh || !dcs_sr_feature_ready || (dcs_nr_runs && dcs_nr_feature == 0U);
    // Only a frame that may be queued uses the one shared job storage, and only while the worker is idle (nothing of an
    // earlier frame still in it); an inline frame keeps its job on this stack (start-up stall review: a queued job's
    // storage is never refilled before the worker has run it, whatever thread calls).
    const bool may_queue = cheeky::dcsvr::dcs_worker_may_queue({warm.worker, dcs_fence_ordered,
        dcs_transport_worker().idle(), !dcs_transport_worker().thread_gone()});
    DcsTransportJob inline_job_storage{};
    auto& job_storage = may_queue ? dcs_transport_job() : inline_job_storage;
    job_storage = DcsTransportJob{};
    auto* const job = &job_storage;
    job->device = device;
    job->view = view;
    job->slot = &slot;
    job->ready_value = ready_value;
    job->done_value = done_value;
    job->settings = settings;
    job->nr_settings = nr_settings;
    job->contract = contract;
    job->crop = crop;
    job->reconstruction = reconstruction;
    job->backend = ngx.backend;
    job->nr_center = nr_center;
    job->has_nr_center = has_nr_center;
    job->nr_gaze_reset = nr_gaze_reset;
    job->nr_before = nr_before;
    job->nr_in_place = nr_in_place;
    job->measure_dlss = measure_dlss;
    job->dcs_exposure12 = dcs_exposure12;
    job->render_width = render_width;
    job->render_height = render_height;
    job->out_width = out_width;
    job->out_height = out_height;
    job->nr_motion_width = nr_motion_width;
    job->nr_motion_height = nr_motion_height;
    job->context = context; // released by the job when it ends
    context->AddRef();
    job->render_thread = GetCurrentThreadId();
    // Review H2: the first frame of new textures or slot, or of a private SR feature that this evaluation would create
    // (new view, mission switch, changed size, quality or preset), runs here, where its outcome is known before the
    // composite: a failure then gives DCS's own DLSS, exactly as with the key off, never a stale or empty output. The
    // same for the first frame of a DLSS 5 feature (its create runs here, as with the key off: start-up stall review).
    if (first_frame) {
        dcs_worker_first_frames.fetch_add(1U, std::memory_order_relaxed);
        const auto count = dcs_worker_first_frames_total.fetch_add(1U, std::memory_order_relaxed) + 1U;
        if (count <= 8U || (count & (count - 1U)) == 0U)
            trace_event("DCS transport worker: first frame of a new %s on the render thread (%llu)",
                dcs_slot_fresh ? "slot or textures" : !dcs_sr_feature_ready ? "private SR feature" : "DLSS 5 feature",
                static_cast<unsigned long long>(count));
    } else if (!warm.worker) {
        dcs_worker_warming.fetch_add(1U, std::memory_order_relaxed);
    }
    job->on_worker = true;
    // The worker takes the transport lock, so it starts once this call has returned.
    const bool queued = may_queue && dcs_transport_worker().push([job]() noexcept { dcs_run_transport_job(*job, true); });
    dcs_worker_total_frames.fetch_add(1U, std::memory_order_relaxed);
    if (queued) {
        dcs_worker_frames.fetch_add(1U, std::memory_order_relaxed);
        // DCS's evaluate returns before the private evaluation has run: it gets NGX success, as for every evaluation
        // that succeeds (an SR failure on the worker composites the previous output once and stops the worker; nothing
        // reads the code).
        result = 1U;
    } else {
        // No worker thread, a first frame or a view still warming up: the same work here, with the outcome known now,
        // exactly as before (and as with the key off: the private queue's Signal(done) is in before DCS's Wait(done)).
        job->on_worker = false;
        if (!first_frame && warm.worker) dcs_worker_inline.fetch_add(1U, std::memory_order_relaxed);
        dcs_run_transport_job(*job, false);
        result = job->result;
        if (!job->submitted) { // the job signalled the fence itself; rejected and logged by it
            // Review 3 (A1): DCS's queue still waits for done here, right after its ready. The job's done may come
            // later than this return (deferred: a waiter signals it once DCS's ready reaches the GPU, which can be
            // seconds late); without this Wait DCS's queue could run on to the next frame's ready, a higher value,
            // and the late CPU done would move the fence back below it (the H1 hang). Not when done can never be
            // signalled (no fence, failed CPU signal or no waiter): that Wait would block DCS's queue forever.
            if (job->done_forced && job->done_how != cheeky::dcsvr::DcsForceDone::failed &&
                FAILED(context4->Wait(device->fence11, done_value))) {
                view->unordered = true;
                dcs_worker_latch("D3D11 wait on the private fence failed", done_value);
            }
            release(context4);
            return false;
        }
    }
    if (FAILED(context4->Wait(device->fence11, done_value))) {
        // Review L4: under transport_mutex (held by this evaluate; the worker takes it for its job).
        view->unordered = true;
        dcs_worker_latch("D3D11 wait on the private fence failed", done_value);
        release(context4);
        return reject_transport(D3D11TransportStatus::synchronization_failed);
    }
    if (!queued && !ngx_succeeded(job->result)) {
        slot.dlss_timing_pending = measure_dlss;
        release(context4);
        return false; // rejected and logged by the job
    }
    // DLSS 5 in place: the composite reads the SR input it wrote. When it does not run, that input holds DCS's colour
    // unchanged (the same pixels the render thread's path reads from DCS's texture; review L1/L2).
    const bool dcs_nr_in_input = nr_before && !settings.dcs_nr_suppressed && (queued || job->nr_succeeded);
    auto composite_contract = contract;
    ID3D11Resource* const composite_base = dcs_nr_in_input ? textures.color.texture11 : color;
    if (dcs_nr_in_input) {
        composite_contract.color_base_x = 0U;
        composite_contract.color_base_y = 0U;
    }
    auto composite_settings = effective_settings;
    if (nr_before && settings.nr_alignment_border_enabled) {
        DlssNrGeometry border{};
        if (calculate_dlss_nr_geometry(nr_settings, render_width, render_height, border, has_nr_center ? &nr_center : nullptr)) {
            const auto x = scale_range(border.base_x, border.width, out_width, render_width);
            const auto y = scale_range(border.base_y, border.height, out_height, render_height);
            composite_settings.nr_border_x = x.base;
            composite_settings.nr_border_y = y.base;
            composite_settings.nr_border_width = x.extent;
            composite_settings.nr_border_height = y.extent;
        }
    }
    if (!composite_d3d11_crop(
            context,
            composite_base,
            output,
            textures.output.texture11,
            composite_contract,
            crop,
            composite_settings
        )) {
        slot.dlss_timing_pending = measure_dlss;
        release(context4);
        return reject_transport(D3D11TransportStatus::compositing_failed);
    }
    dcs_worker_log_second();
