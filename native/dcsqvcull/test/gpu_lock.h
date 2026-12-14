// One test process on the real GPU at a time, on the whole machine (bugcheck 0x119 of 2026-12-14: several test
// processes drove the display driver at once). ctest's RESOURCE_LOCK covers one ctest run only; another worktree's run
// may hold the quiet lane's shared level beside it. The first hardware device of a process takes an unshared file and
// keeps it until the process ends (Windows closes it, also after a crash), or until Release.
#pragma once
#include <windows.h>

#include <cstdio>

namespace gpulock {
inline HANDLE g_file = INVALID_HANDLE_VALUE;
// False: another process kept the GPU for maxWaitMs (the caller must not open a device then).
inline bool Take(DWORD maxWaitMs = 15 * 60 * 1000) {
  if (g_file != INVALID_HANDLE_VALUE) return true;
  wchar_t path[MAX_PATH + 32] = {};
  const DWORD n = GetTempPathW(MAX_PATH, path);
  if (!n || n > MAX_PATH) return false;
  wcscat_s(path, L"dcsqv-gpu-tests.lock");
  const ULONGLONG t0 = GetTickCount64();
  for (bool told = false;;) {
    g_file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_file != INVALID_HANDLE_VALUE) return true;
    if (GetTickCount64() - t0 >= maxWaitMs) return false;
    if (!told) printf("     (waiting: another test process is using the GPU)\n"), told = true;
    Sleep(200);
  }
}
// Only with no hardware device left in this process.
inline void Release() {
  if (g_file != INVALID_HANDLE_VALUE) CloseHandle(g_file);
  g_file = INVALID_HANDLE_VALUE;
}
}  // namespace gpulock
