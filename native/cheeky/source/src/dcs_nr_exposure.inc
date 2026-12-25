// DCS Control: the evaluator's half of the game's exposure for DLSS 5 (dcs_nr_exposure.hpp). Included by dlss_nr.cpp
// inside its anonymous namespace, after dispatch_codec (scripts/patch-cheeky.py); runs under nr_mutex.

// The buffer of a new codec: the one the other codecs of this device use, so every view reads the same value.
void dcs_attach_nr_exposure(ID3D12Device* const device, GpuResources& gpu) noexcept {
    if (auto shared = dcs_nr_exposure_shared.lock()) {
        Microsoft::WRL::ComPtr<ID3D12Device> owner;
        if (SUCCEEDED(shared->state->GetDevice(IID_PPV_ARGS(&owner))) && owner.Get() == device) {
            gpu.dcs_exposure = std::move(shared);
            return;
        }
    }
    gpu.dcs_exposure = cheeky::dcsvr::DcsNrExposure::create(device);
    dcs_nr_exposure_shared = gpu.dcs_exposure;
    if (!gpu.dcs_exposure) trace_event("DLSS-NR exposure: no buffer; DLSS 5 runs without the game's exposure");
}

// Before the encode: sets gpu.dcs_exposure_flags for this evaluation's passes and, in the first view of a frame, moves
// the value towards the game's exposure. `cut`: DLSS 5's history starts afresh (a reset or its first frame).
void dcs_begin_nr_exposure(const DlssNrFrame& frame, GpuResources& gpu, const Settings& settings,
    const NrRegion& region, const bool cut) noexcept {
    using namespace cheeky::dcsvr;
    gpu.dcs_exposure_flags = 0U;
    if (!gpu.dcs_exposure || !gpu.dcs_exposure_pipeline || frame.route != DlssNrRoute::d3d11_transport) return;
    auto& exposure = *gpu.dcs_exposure;
    const bool hdr = (frame.create_flags & 1U) != 0U;
    const auto format = frame.dcs_exposure != nullptr ? frame.dcs_exposure->GetDesc().Format : DXGI_FORMAT_UNKNOWN;
    const auto bits = dcs_exposure_channel_bits(format);
    // One line whenever what DLSS 5 gets changes.
    const std::uint64_t state = (settings.nr_game_exposure ? 1ULL : 0ULL) | (hdr ? 2ULL : 0ULL) |
        (static_cast<std::uint64_t>(format) << 8U);
    if (state != exposure.logged) {
        exposure.logged = state;
        trace_event("DLSS-NR exposure view=%llu: %s (NrGameExposure=%u hdr=%u format=%u multiplier=%.6g)",
            static_cast<unsigned long long>(frame.view_id),
            !settings.nr_game_exposure ? "off" : !hdr ? "not used, the colour is not HDR" : bits != 0U ? "from the game"
                : frame.dcs_exposure == nullptr ? "none from the game" : "a format it cannot read",
            settings.nr_game_exposure ? 1U : 0U, hdr ? 1U : 0U, static_cast<unsigned>(format),
            static_cast<double>(frame.dcs_exposure_multiplier));
    }
    if (!settings.nr_game_exposure || !hdr) {
        exposure.restart = true;
        return;
    }
    const bool first = exposure.frames.begins(frame.view_id);
    if (first) {
        exposure.frame_done = false;
        const auto phase = exposure.frame_count++ % 450U;
        exposure.copy_value = phase == 20U && exposure.mapped != nullptr;
        if (phase == 30U && exposure.mapped != nullptr) {
            std::uint32_t valid{};
            std::memcpy(&valid, exposure.mapped + 1, sizeof(valid));
            trace_event("DLSS-NR exposure: paper white x%.6g valid=%u (10 frames ago)",
                static_cast<double>(exposure.mapped[0]), valid);
        }
    }
    const bool snap = exposure.restart || (first && cut);
    const bool update = !exposure.frame_done && (bits != 0U || snap);
    exposure.begin(frame.command_list, update && bits != 0U ? frame.dcs_exposure : nullptr);
    if (update) {
        const float multiplier = frame.dcs_exposure_multiplier;
        gpu.dcs_exposure_multiplier = std::isfinite(multiplier) && multiplier > 0.0F ? multiplier : 1.0F;
        gpu.dcs_exposure_flags = dcs_exposure_use | (bits != 0U ? dcs_exposure_texel : 0U) |
            (bits == 16U ? dcs_exposure_half : 0U) | (snap ? dcs_exposure_snap : 0U);
        dispatch_codec(frame, gpu, gpu.dcs_exposure_pipeline, 0U, 4U, settings, region, 0U, true);
        uav_barrier(frame.command_list, exposure.state.Get());
        exposure.frame_done = bits != 0U;
        exposure.restart = bits == 0U;
    }
    gpu.dcs_exposure_flags = dcs_exposure_use;
}

// After the last pass that reads the value, on every way out of the evaluation.
void dcs_finish_nr_exposure(const DlssNrFrame& frame, GpuResources& gpu) noexcept {
    if (gpu.dcs_exposure_flags == 0U) return;
    gpu.dcs_exposure->finish(frame.command_list);
    gpu.dcs_exposure_flags = 0U;
}
