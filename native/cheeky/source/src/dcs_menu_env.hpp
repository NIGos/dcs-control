#pragma once
// DCS Control: Cheeky's own menu (F8) and its two keys (Alt+Shift+/ and Alt+Shift+.) work only with
// DCSVR_CHEEKY_MENU=1 in the environment of DCS, for developers: pilots bind these keys in DCS, the open menu takes the
// mouse, and both change the profile behind DCS Control's back. A missing variable means off, because DCS started from
// its own shortcut has none of DCS Control's. Read once per process and module.
#include <windows.h>

namespace cheeky::dcsvr {
[[nodiscard]] inline bool dcs_cheeky_menu() noexcept {
    static const bool on = [] {
        wchar_t value[2]{};
        return GetEnvironmentVariableW(L"DCSVR_CHEEKY_MENU", value, 2) == 1 && value[0] == L'1';
    }();
    return on;
}
}  // namespace cheeky::dcsvr
