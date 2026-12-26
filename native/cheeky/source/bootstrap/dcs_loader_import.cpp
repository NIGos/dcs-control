// DCS Control: test fixture for dcs_loader_tests.cpp ("compat-layer"). A program that imports dxgi.dll, as DCS.exe does:
// Windows maps the loader beside it before main(). Exit 0: a factory was made, 77: no compatibility layer in the process.
#include <Windows.h>
#include <dxgi1_2.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    IDXGIFactory1* factory{};
    const HRESULT result = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory));
    if (factory) factory->Release();
    if (!GetModuleHandleW(L"AcGenral.dll") && !GetModuleHandleW(L"AcLayers.dll")) return 77;
    return SUCCEEDED(result) ? 0 : 1;
}
