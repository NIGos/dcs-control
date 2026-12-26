// Whose graphics card an adapter is.
#pragma once

#include <windows.h>

#include <cstdint>

namespace xrfg {

inline constexpr std::uint32_t kNvidiaVendorId = 0x10DEU;

// Tools that bring DLSS to other cards make DXGI name every card NVIDIA. So
// only that answer is checked, against what the Windows kernel says (0: it
// says nothing). A real NVIDIA card is NVIDIA in both.
[[nodiscard]] constexpr std::uint32_t resolved_vendor(std::uint32_t dxgi, std::uint32_t kernel) noexcept {
    return dxgi == kNvidiaVendorId && kernel != 0U ? kernel : dxgi;
}

// The PCI vendor by DXGI, by the kernel, and the one to go by; 0 when it
// cannot be told.
[[nodiscard]] std::uint32_t dxgi_adapter_vendor(LUID adapter) noexcept;
[[nodiscard]] std::uint32_t kernel_adapter_vendor(LUID adapter) noexcept;
[[nodiscard]] std::uint32_t adapter_vendor(LUID adapter) noexcept;

} // namespace xrfg
