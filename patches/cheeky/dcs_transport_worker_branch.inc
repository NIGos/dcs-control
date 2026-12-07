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
    auto job = std::make_shared<DcsTransportJob>();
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
    // The worker takes the transport lock, so it starts once this call has returned.
    const bool queued = dcs_transport_worker().push([job]() noexcept { dcs_run_transport_job(*job, true); });
    dcs_worker_total_frames.fetch_add(1U, std::memory_order_relaxed);
    if (queued) {
        dcs_worker_frames.fetch_add(1U, std::memory_order_relaxed);
        // DCS's evaluate returns before the private evaluation has run: it gets NGX success, as for every evaluation
        // that succeeds (a failure on the worker composites that frame and stops the worker; nothing reads the code).
        result = 1U;
    } else {
        // No worker thread: the same work here, with the outcome known now, exactly as before.
        dcs_worker_inline.fetch_add(1U, std::memory_order_relaxed);
        dcs_run_transport_job(*job, false);
        result = job->result;
        if (!job->submitted) { // the job signalled the fence itself; rejected and logged by it
            release(context4);
            return false;
        }
    }
    if (FAILED(context4->Wait(device->fence11, done_value))) {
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
    // unchanged (the same pixels the render thread's path reads from DCS's texture), and the worker stops itself.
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
