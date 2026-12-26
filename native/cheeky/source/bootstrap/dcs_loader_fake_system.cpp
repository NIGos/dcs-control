// DCS Control: test fixture for dcs_loader_tests.cpp ("reentrant"). Stands in for Windows' dxgi.dll in the test build of
// the Cheeky loader (CHEEKY_TEST_SYSTEM_DXGI). While it is being loaded, its DllMain does what a program hooked into a
// game can do on such a load: it signals a test event (another thread then calls the loader), calls the loader's
// CreateDXGIFactory1 on the loading thread, and holds the load 300 ms. Its factory exports forward to Windows' DXGI,
// except during its own DllMain, where they answer S_FALSE without a factory (no DXGI work under the loader lock).
#include <Windows.h>

namespace {
volatile LONG g_nested_calls{}, g_forwarded{}, g_nested_result{};
thread_local bool g_in_attach{};

HMODULE windows_dxgi() {
    wchar_t path[MAX_PATH]{};
    if (!GetSystemDirectoryW(path, ARRAYSIZE(path)) || wcscat_s(path, L"\\dxgi.dll") != 0) return nullptr;
    return LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

template <class Fn> Fn windows_export(const char* name) {
    const HMODULE module = windows_dxgi();
    return module ? reinterpret_cast<Fn>(GetProcAddress(module, name)) : nullptr;
}
}

#pragma comment(linker, "/EXPORT:CreateDXGIFactory=FakeSystemCreateDXGIFactory")
#pragma comment(linker, "/EXPORT:CreateDXGIFactory1=FakeSystemCreateDXGIFactory1")
#pragma comment(linker, "/EXPORT:CreateDXGIFactory2=FakeSystemCreateDXGIFactory2")
extern "C" HRESULT WINAPI FakeSystemCreateDXGIFactory(REFIID iid, void** factory) {
    InterlockedIncrement(&g_forwarded);
    if (g_in_attach) { if (factory) *factory = nullptr; return S_FALSE; }
    const auto target = windows_export<HRESULT (WINAPI*)(REFIID, void**)>("CreateDXGIFactory");
    return target ? target(iid, factory) : E_FAIL;
}
extern "C" HRESULT WINAPI FakeSystemCreateDXGIFactory1(REFIID iid, void** factory) {
    InterlockedIncrement(&g_forwarded);
    if (g_in_attach) { if (factory) *factory = nullptr; return S_FALSE; }
    const auto target = windows_export<HRESULT (WINAPI*)(REFIID, void**)>("CreateDXGIFactory1");
    return target ? target(iid, factory) : E_FAIL;
}
extern "C" HRESULT WINAPI FakeSystemCreateDXGIFactory2(UINT flags, REFIID iid, void** factory) {
    InterlockedIncrement(&g_forwarded);
    if (g_in_attach) { if (factory) *factory = nullptr; return S_FALSE; }
    const auto target = windows_export<HRESULT (WINAPI*)(UINT, REFIID, void**)>("CreateDXGIFactory2");
    return target ? target(flags, iid, factory) : E_FAIL;
}

// A private DXGI export stand-in with five arguments (the fifth on the stack) that sets the last error: the loader's
// MASM thunk must pass all of them and leave the last error as the target set it.
extern "C" __declspec(dllexport) unsigned long long CompatValue(unsigned long long a, unsigned long long b,
    unsigned long long c, unsigned long long d, unsigned long long e) {
    SetLastError(1234);
    return a + 2 * b + 3 * c + 4 * d + 5 * e;
}

// 0: calls made into the loader during the load, 1: factory calls that reached this module, 2: the result of the call
// made during the load.
extern "C" __declspec(dllexport) LONG CheekyLoaderFakeSystem_Value(unsigned which) {
    volatile LONG* value = which == 0 ? &g_nested_calls : which == 1 ? &g_forwarded : &g_nested_result;
    return InterlockedCompareExchange(value, 0, 0);
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    g_in_attach = true;
    wchar_t name[256]{};
    HANDLE event{};
    if (GetEnvironmentVariableW(L"CHEEKY_TEST_LOAD_EVENT", name, ARRAYSIZE(name)) && (event = OpenEventW(EVENT_MODIFY_STATE, FALSE, name)))
        SetEvent(event);
    // The loader is the module named dxgi.dll in this process.
    if (const HMODULE loader = GetModuleHandleW(L"dxgi.dll")) {
        if (const auto create = reinterpret_cast<HRESULT (WINAPI*)(REFIID, void**)>(GetProcAddress(loader, "CreateDXGIFactory1"))) {
            static const GUID factory1 = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};
            void* factory{};
            InterlockedExchange(&g_nested_result, create(factory1, &factory));
            InterlockedIncrement(&g_nested_calls);
        }
    }
    if (event) { Sleep(300); CloseHandle(event); }
    g_in_attach = false;
    return TRUE;
}
