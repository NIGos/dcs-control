// DCS Control: test fixture for dcs_loader_tests.cpp ("early"). A DLL that calls DXGI from its own DllMain, as a
// program's start-up code can, through the module named dxgi.dll in the process (the Cheeky loader).
#include <Windows.h>
#include <Unknwn.h>

namespace {
volatile LONG g_called{}, g_result{};
}

// 0: 1 when the DllMain call was made, 1: its HRESULT.
extern "C" __declspec(dllexport) LONG CheekyLoaderEarly_Value(unsigned which) {
    return InterlockedCompareExchange(which == 0 ? &g_called : &g_result, 0, 0);
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    if (const HMODULE loader = GetModuleHandleW(L"dxgi.dll")) {
        if (const auto create = reinterpret_cast<HRESULT (WINAPI*)(REFIID, void**)>(GetProcAddress(loader, "CreateDXGIFactory1"))) {
            static const GUID factory1 = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};
            void* factory{};
            const HRESULT result = create(factory1, &factory);
            if (factory) static_cast<IUnknown*>(factory)->Release();
            InterlockedExchange(&g_result, result);
            InterlockedExchange(&g_called, 1);
        }
    }
    return TRUE;
}
