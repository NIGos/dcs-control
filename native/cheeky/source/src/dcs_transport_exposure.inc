// DCS Control: the game's exposure on the D3D11 -> D3D12 transport (included by d3d11_d3d12_transport.cpp, inside its
// anonymous namespace, by scripts/patch-cheeky.py).
//
// Upstream mirrors the frame onto the private D3D12 parameter block with ExposureTexture = null and writes the
// pre-exposure under "Pre.Exposure" / "Exposure.Scale", which are not NGX names (NGX reads "DLSS.Pre.Exposure",
// "DLSS.Exposure.Scale"; Cheeky's own D3D12 path, ngx_frame_contract.hpp, already uses them). With DLSS auto exposure
// off (DLSS.Feature.Create.Flags without 0x40) DLSS then evaluated DCS's scene-linear HDR colour at exposure 1: a night
// scene some 30x below the level DLSS's history heuristics are tuned for.
//
// Auto exposure off: the game's ExposureTexture is copied (like Color, Depth and MotionVectors) into a shared texture
//   and passed to the private feature, with DLSS.Pre.Exposure / DLSS.Exposure.Scale as the game set them.
// Auto exposure on: nothing changes against upstream. No texture is copied or passed (DLSS computes its own exposure),
//   and the DLSS.* exposure names are never written; after an auto-exposure-off feature on the same device (a
//   mission loaded with the option the other way) they are put back to NGX's defaults, 1.
// Without bundled Quad Views (DCSVR_QUAD_FOCUS not 1) DLSS gets what upstream gives it, auto exposure on or off: those
//   profiles ran Cheeky's released runtime, and foveated DLSS keeps the picture it had there.
// DLSS 5 (NrGameExposure, dcs_nr_exposure.hpp) needs the game's exposure whatever DLSS gets: the texture is then copied
//   in every case, and only the DLSS 5 evaluation reads it (dcs_sr_exposure).
constexpr std::uint32_t dcs_dlss_feature_flag_auto_exposure = 1U << 6U;

[[nodiscard]] constexpr bool dcs_transport_auto_exposure(const std::uint32_t create_flags) noexcept {
    return (create_flags & dcs_dlss_feature_flag_auto_exposure) != 0U;
}

// The private DLSS evaluates with the game's exposure: auto exposure off, with bundled Quad Views.
[[nodiscard]] bool dcs_sr_takes_game_exposure(const DlssFrameContract& contract) noexcept {
    return !dcs_transport_auto_exposure(contract.create_flags) && cheeky::dcsvr::dcs_quad_focus_env();
}

// The game's value under the NGX name; an older integration's unprefixed name next; NGX's default 1 otherwise.
[[nodiscard]] float dcs_exposure_float(const NgxParameters* const parameters, const char* const name,
    const char* const legacy_name) noexcept {
    float value{};
    if (parameters != nullptr && ngx_succeeded(parameters->Get(name, &value))) return value;
    return get_float(parameters, legacy_name, 1.0F);
}

// The copied exposure as the private DLSS may see it.
[[nodiscard]] ID3D12Resource* dcs_sr_exposure(const DlssFrameContract& contract, ID3D12Resource* const exposure) noexcept {
    return dcs_sr_takes_game_exposure(contract) ? exposure : nullptr;
}

// What NGX divides an exposed colour by besides the texture: colour x texture x scale / pre-exposure is on display.
[[nodiscard]] float dcs_nr_exposure_multiplier(const DlssFrameContract& contract) noexcept {
    return contract.pre_exposure / contract.exposure_scale;
}

// Copies the game's exposure texture into the view's shared texture on the D3D11 context (before the fence signal
// that the private D3D12 queue waits on, like the other inputs). Returns the D3D12 side, or null: nobody takes it
// (neither DLSS nor `for_nr`), no or an unusable game texture, or a shared texture that could not be made (the frame
// then runs as upstream did). `private_sr`: the transport evaluates DLSS itself, so the log line says what it gets.
[[nodiscard]] ID3D12Resource* dcs_copy_transport_exposure(TransportDevice& device, TransportView& view,
    ID3D11DeviceContext* const context, const NgxParameters* const parameters, const DlssFrameContract& contract,
    const bool private_sr, const bool for_nr) noexcept {
    auto& texture = view.textures.dcs_exposure;
    const bool auto_exposure = dcs_transport_auto_exposure(contract.create_flags);
    const bool for_sr = dcs_sr_takes_game_exposure(contract);
    auto* const source = for_sr || for_nr ? get_resource(parameters, "ExposureTexture") : nullptr;
    D3D11_TEXTURE2D_DESC desc{};
    if (source != nullptr) {
        ID3D11Texture2D* source_texture{};
        if (SUCCEEDED(source->QueryInterface(IID_PPV_ARGS(&source_texture)))) {
            source_texture->GetDesc(&desc);
            release(source_texture);
        }
    }
    const bool usable = source != nullptr && desc.Width != 0U && desc.Height != 0U && desc.SampleDesc.Count == 1U &&
        desc.Format != DXGI_FORMAT_UNKNOWN;
    // One line per view whenever what DLSS gets changes (mission load, option change): the live check.
    const std::uint64_t state = (auto_exposure ? 1ULL : 0ULL) | (source != nullptr ? 2ULL : 0ULL) |
        (usable ? 4ULL : 0ULL) | (static_cast<std::uint64_t>(desc.Format) << 3U) |
        (static_cast<std::uint64_t>(desc.Width) << 16U) | (static_cast<std::uint64_t>(desc.Height) << 40U);
    if (private_sr && (state != view.dcs_exposure_logged || contract.pre_exposure != view.dcs_exposure_logged_pre ||
        contract.exposure_scale != view.dcs_exposure_logged_scale)) {
        view.dcs_exposure_logged = state;
        view.dcs_exposure_logged_pre = contract.pre_exposure;
        view.dcs_exposure_logged_scale = contract.exposure_scale;
        // The game's pre-exposure and scale; DLSS gets them only where it takes the texture.
        trace_event("DCS transport exposure view=%llu autoExposure=%u flags=0x%X ExposureTexture=%s format=%u size=%ux%u "
            "gamePreExposure=%.6g gameExposureScale=%.6g",
            static_cast<unsigned long long>(view.view_id), auto_exposure ? 1U : 0U, contract.create_flags,
            auto_exposure ? "ignored (auto exposure)" : !for_sr ? "ignored (no Quad Views)"
                : source == nullptr ? "none from the game"
                : usable ? "passed" : "unusable", static_cast<unsigned>(desc.Format), desc.Width, desc.Height,
            static_cast<double>(contract.pre_exposure), static_cast<double>(contract.exposure_scale));
    }
    if (!usable) return nullptr;
    if (texture.resource12 == nullptr || texture.width != desc.Width || texture.height != desc.Height ||
        texture.format != desc.Format) {
        // A texture to replace may still be read by queued private work of any view (they share it).
        if (texture.resource12 != nullptr) {
            std::uint64_t pending{};
            for (const auto& other : device.views) pending = (std::max)(pending, pending_work(other));
            if (!wait_for_value(device, context, pending)) return nullptr;
        }
        if (!create_shared_texture(device, "exposure", desc.Width, desc.Height, desc.Format,
                D3D12_RESOURCE_FLAG_NONE, texture)) {
            release_shared_texture(texture);
            return nullptr;
        }
    }
    const D3D11_BOX box{0U, 0U, 0U, desc.Width, desc.Height, 1U};
    context->CopySubresourceRegion(texture.texture11, 0U, 0U, 0U, 0U, source, 0U, &box);
    return texture.resource12;
}

// After mirror_transport_parameters (which leaves ExposureTexture null): the exposure DLSS evaluates with.
void dcs_mirror_transport_exposure(TransportDevice& device, const DlssFrameContract& contract,
    ID3D12Resource* const exposure) noexcept {
    auto* const destination = device.ngx_parameters;
    if (destination == nullptr) return;
    if (dcs_sr_takes_game_exposure(contract)) {
        destination->Set("ExposureTexture", exposure);
        destination->Set("DLSS.Pre.Exposure", contract.pre_exposure);
        destination->Set("DLSS.Exposure.Scale", contract.exposure_scale);
        device.dcs_exposure_named = true;
        return;
    }
    destination->Set("ExposureTexture", static_cast<ID3D12Resource*>(nullptr));
    if (device.dcs_exposure_named) {
        destination->Set("DLSS.Pre.Exposure", 1.0F);
        destination->Set("DLSS.Exposure.Scale", 1.0F);
        device.dcs_exposure_named = false;
    }
}
