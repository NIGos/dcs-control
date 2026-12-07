    // DCS Control (A1): the render thread's half of a frame whose private D3D12 work runs on the transport worker
    // (dcs_transport_worker.inc). Included inside evaluate_d3d11_via_d3d12 (scripts/patch-cheeky.py).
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
    // One job at a time (the worker was drained when this call began): reused, no allocation per frame.
    auto& job_storage = dcs_transport_job();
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
    // composite: a failure then gives DCS's own DLSS, exactly as with the key off, never a stale or empty output.
    const bool first_frame = dcs_slot_fresh || !dcs_d3d12_feature_ready(contract, reconstruction, device->ngx_parameters);
    if (first_frame) {
        dcs_worker_first_frames.fetch_add(1U, std::memory_order_relaxed);
        const auto count = dcs_worker_first_frames_total.fetch_add(1U, std::memory_order_relaxed) + 1U;
        if (count <= 8U || (count & (count - 1U)) == 0U)
            trace_event("DCS transport worker: first frame of a new %s on the render thread (%llu)",
                dcs_slot_fresh ? "slot or textures" : "private SR feature", static_cast<unsigned long long>(count));
    }
    job->on_worker = true;
    // The worker takes the transport lock, so it starts once this call has returned.
    const bool queued = !first_frame && dcs_transport_worker().push([job]() noexcept { dcs_run_transport_job(*job, true); });
    dcs_worker_total_frames.fetch_add(1U, std::memory_order_relaxed);
    if (queued) {
        dcs_worker_frames.fetch_add(1U, std::memory_order_relaxed);
        // DCS's evaluate returns before the private evaluation has run: it gets NGX success, as for every evaluation
        // that succeeds (an SR failure on the worker composites the previous output once and stops the worker; nothing
        // reads the code).
        result = 1U;
    } else {
        // No worker thread, or a first frame: the same work here, with the outcome known now, exactly as before.
        job->on_worker = false;
        if (!first_frame) dcs_worker_inline.fetch_add(1U, std::memory_order_relaxed);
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
