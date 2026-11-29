// The library a loader_path_probe manifest names: an empty DLL, so the probe's load step loads real code.
#include <windows.h>

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
