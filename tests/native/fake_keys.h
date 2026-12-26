// A keyboard for a layer under test: the loaded DLL's own imports of GetAsyncKeyState, of the window in front and of Beep
// go to the test. No key of this PC is read or pressed, no window is made and nothing is heard.
#pragma once
#include <windows.h>

#include <cstring>
#include <initializer_list>
#include <set>

namespace fake_keys {
inline std::set<int> held;
inline bool dcs_in_front = true;

// The keys held from now on, by side; Windows' generic ones follow from them. Hold({}) lets go of all.
inline void Hold(std::initializer_list<int> keys) {
    held = keys;
    const auto either = [](int left, int right, int generic) { if (held.count(left) || held.count(right)) held.insert(generic); };
    either(VK_LCONTROL, VK_RCONTROL, VK_CONTROL);
    either(VK_LMENU, VK_RMENU, VK_MENU);
    either(VK_LSHIFT, VK_RSHIFT, VK_SHIFT);
}

inline SHORT WINAPI KeyState(int vk) { return held.count(vk) ? static_cast<SHORT>(0x8000) : 0; }
inline HWND WINAPI FrontWindow() { return reinterpret_cast<HWND>(1); }
inline DWORD WINAPI WindowProcess(HWND, DWORD* process) {
    if (process) *process = dcs_in_front ? GetCurrentProcessId() : 4;
    return 1;
}
inline BOOL WINAPI Silent(DWORD, DWORD) { return TRUE; }

// Puts them into the module's import table. False when it does not import GetAsyncKeyState.
inline bool Install(HMODULE module) {
    const struct { const char* name; void* fake; } fakes[] = {
        {"GetAsyncKeyState", reinterpret_cast<void*>(&KeyState)}, {"GetForegroundWindow", reinterpret_cast<void*>(&FrontWindow)},
        {"GetWindowThreadProcessId", reinterpret_cast<void*>(&WindowProcess)}, {"Beep", reinterpret_cast<void*>(&Silent)}};
    auto* const base = reinterpret_cast<unsigned char*>(module);
    const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    bool keys = false;
    if (!directory.VirtualAddress) return false;
    for (auto* from = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress); from->Name; ++from) {
        if (!from->OriginalFirstThunk) continue;
        const auto* name = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + from->OriginalFirstThunk);
        auto* call = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + from->FirstThunk);
        for (; name->u1.AddressOfData; ++name, ++call) {
            if (IMAGE_SNAP_BY_ORDINAL64(name->u1.Ordinal)) continue;
            const char* const is = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + name->u1.AddressOfData)->Name;
            for (const auto& f : fakes) {
                if (std::strcmp(is, f.name) != 0) continue;
                DWORD old = 0;
                if (!VirtualProtect(&call->u1.Function, sizeof(call->u1.Function), PAGE_READWRITE, &old)) return false;
                call->u1.Function = reinterpret_cast<ULONGLONG>(f.fake);
                VirtualProtect(&call->u1.Function, sizeof(call->u1.Function), old, &old);
                if (f.fake == reinterpret_cast<void*>(&KeyState)) keys = true;
            }
        }
    }
    return keys;
}
} // namespace fake_keys
