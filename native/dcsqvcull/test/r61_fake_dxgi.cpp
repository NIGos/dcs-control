// REVIEW_R1 #2: two stand-in dxgi.dll proxies for r61_test.h, copied next to the test programs as r61_cheeky\dxgi.dll (built
// with R61_CHEEKY: DCS Control's Cheeky loader, recognised by Cheeky's own CheekyBootstrap_Status export) and
// r61_proxy\dxgi.dll (another program's dxgi.dll: a wrapper). Neither is ever called; they are only loaded and scanned.
#include <windows.h>

#ifdef R61_CHEEKY
extern "C" __declspec(dllexport) unsigned CheekyBootstrap_Status() noexcept { return 2; }  // 2 = host started
#endif

extern "C" __declspec(dllexport) HRESULT WINAPI CreateDXGIFactory1(REFIID, void** factory) {
  if (factory) *factory = nullptr;
  return E_NOTIMPL;
}

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
