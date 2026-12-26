#pragma once
// DCS Control: DCSVR_QUAD_FOCUS=1, read once. DCS Control sets it in the environment the DCS process is started with
// (DeploymentPlanner), so it never changes during a process; the hooks and the OpenXR layer asked for it on every
// call (GetEnvironmentVariableW, about 15 times a frame on the render thread). The first call reads it, every later
// call returns that value.
// The Cheeky tests change the variable inside one process to drive both modes; they set
// DCSVR_QUAD_FOCUS_UNCACHED_FOR_TESTS=1 before the first call and get the old read on every call.
#include <windows.h>

namespace cheeky::dcsvr {
[[nodiscard]] inline bool dcs_quad_focus_env_read() noexcept {
    wchar_t value[2]{};
    return GetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS", value, 2) == 1 && value[0] == L'1';
}

[[nodiscard]] inline bool dcs_quad_focus_env() noexcept {
    static const bool uncached = GetEnvironmentVariableW(L"DCSVR_QUAD_FOCUS_UNCACHED_FOR_TESTS", nullptr, 0) != 0;
    if (uncached) return dcs_quad_focus_env_read();
    static const bool value = dcs_quad_focus_env_read();
    return value;
}
}  // namespace cheeky::dcsvr
