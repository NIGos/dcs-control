#pragma once

#include "backend.hpp"

namespace cheeky::foveated_dlss {

using NgxD3D12InitFn = NgxResult (*)(
    unsigned long long,
    const wchar_t*,
    ID3D12Device*,
    const void*,
    std::uint32_t
);
using NgxD3D12InitExtFn = NgxResult (*)(
    unsigned long long,
    const wchar_t*,
    ID3D12Device*,
    int,
    const void*
);
using NgxD3D12AllocateParametersFn = NgxResult (*)(NgxParameters**);
// DCS Control (audit 2026-12-08): four register arguments, the status pointer second (see hooks.cpp).
using NgxD3D12Shutdown1Fn = NgxResult (*)(ID3D12Device*, std::uint32_t*, void*, void*);
using NgxGetApplicationIdFn = unsigned long long (*)();
using NgxGetApiVersionFn = std::uint32_t (*)();

struct D3D11TransportNgx {
    HMODULE runtime_module{};
    HMODULE feature_module{};
    NgxD3D12InitExtFn init_ext{};
    NgxD3D12AllocateParametersFn allocate_parameters{};
    NgxD3D12Shutdown1Fn shutdown{};
    NgxGetApplicationIdFn get_application_id{};
    NgxGetApiVersionFn get_api_version{};
    D3D12BackendCallbacks backend{};
};

void remember_d3d11_ngx_init(
    unsigned long long application_id,
    const wchar_t* application_data_path,
    const void* feature_common_info,
    std::uint32_t sdk_version
) noexcept;

// The game's own DX11 evaluation of the current frame (NR-only after-upscaling
// mode runs it instead of a private D3D12 SR feature).
struct D3D11NativeEvaluate {
    NgxResult (*invoke)(void* state) noexcept{};
    void* state{};
};
template<class F>
[[nodiscard]] D3D11NativeEvaluate make_d3d11_native_evaluate(F& evaluate) noexcept {
    return {[](void* state) noexcept -> NgxResult { return (*static_cast<F*>(state))(); }, &evaluate};
}

// Returns true only when the D3D12 transport owned the frame. A false return
// leaves the game parameter block untouched so the caller can use native DX11.
[[nodiscard]] bool evaluate_d3d11_via_d3d12(
    ID3D11DeviceContext* context,
    const NgxHandle* game_handle,
    const NgxParameters* parameters,
    const Settings& settings,
    const D3D11TransportNgx& ngx,
    NgxResult& result,
    const D3D11NativeEvaluate* native = nullptr
) noexcept;

// DCS VR Control: wait_ms bounds the wait for the view's private DX12 work; on
// timeout nothing is released and false is returned (call again later).
inline constexpr std::uint32_t dcs_transport_release_wait_forever = 0xFFFFFFFFU;
inline constexpr std::uint32_t dcs_transport_release_wait_ms = 1500U;
bool release_d3d11_transport_view(const NgxHandle* game_handle,
    std::uint32_t wait_ms = dcs_transport_release_wait_ms) noexcept;
void release_d3d11_d3d12_transport() noexcept;
// DCS Control (Q_LOAD3D_BURST #1): makes the private D3D12 device and NGX init for DCS's device (and the DLSS-NR
// runtime when with_nr) ahead of the first evaluation. False leaves the lazy path exactly as it was.
bool dcs_prewarm_d3d11_transport(ID3D11DeviceContext* context, const D3D11TransportNgx& ngx, bool with_nr) noexcept;
// DCS Control (A1): returns once the transport worker's queued frames have been submitted (no-op when idle, and on the
// worker itself). Called before every NGX entry point Cheeky hooks and every use of the transport state.
void dcs_transport_worker_drain() noexcept;

}  // namespace cheeky::foveated_dlss
