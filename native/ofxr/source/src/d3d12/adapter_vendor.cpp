#include "xrfg/adapter_vendor.hpp"

#include <winternl.h> // NTSTATUS, which d3dkmthk.h expects
#include <d3dkmthk.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

namespace xrfg {
using Microsoft::WRL::ComPtr;

std::uint32_t dxgi_adapter_vendor(LUID luid) noexcept {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 description{};
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(factory.GetAddressOf()))) ||
        FAILED(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(adapter.GetAddressOf()))) ||
        FAILED(adapter->GetDesc1(&description))) {
        return 0;
    }
    return description.VendorId;
}

std::uint32_t kernel_adapter_vendor(LUID luid) noexcept {
    // Loaded by every process with a device: dxgi.dll needs it.
    const HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
    if (gdi == nullptr) {
        return 0;
    }
    const auto open = reinterpret_cast<PFND3DKMT_OPENADAPTERFROMLUID>(GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid"));
    const auto query = reinterpret_cast<PFND3DKMT_QUERYADAPTERINFO>(GetProcAddress(gdi, "D3DKMTQueryAdapterInfo"));
    const auto close = reinterpret_cast<PFND3DKMT_CLOSEADAPTER>(GetProcAddress(gdi, "D3DKMTCloseAdapter"));
    if (open == nullptr || query == nullptr || close == nullptr) {
        return 0;
    }
    D3DKMT_OPENADAPTERFROMLUID opened{};
    opened.AdapterLuid = luid;
    if (open(&opened) != 0) {
        return 0;
    }
    D3DKMT_QUERY_DEVICE_IDS ids{}; // of the first card, where several are linked
    D3DKMT_QUERYADAPTERINFO request{};
    request.hAdapter = opened.hAdapter;
    request.Type = KMTQAITYPE_PHYSICALADAPTERDEVICEIDS;
    request.pPrivateDriverData = &ids;
    request.PrivateDriverDataSize = sizeof(ids);
    const bool known = query(&request) == 0;
    const D3DKMT_CLOSEADAPTER closed{opened.hAdapter};
    static_cast<void>(close(&closed));
    return known ? ids.DeviceIds.VendorID : 0;
}

std::uint32_t adapter_vendor(LUID adapter) noexcept {
    const std::uint32_t dxgi = dxgi_adapter_vendor(adapter);
    return dxgi == kNvidiaVendorId ? resolved_vendor(dxgi, kernel_adapter_vendor(adapter)) : dxgi;
}

} // namespace xrfg
