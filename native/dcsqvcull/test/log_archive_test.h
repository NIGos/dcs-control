// [Log] ArchiveSessions (src/log_archive.h): the previous session's log copied once into logs\ under its write time,
// a second payload start of the same session copies nothing, the newest N kept, nothing without a prev log.
#pragma once

namespace logarchtest {

void Run() {
  printf("-- log archive ([Log] ArchiveSessions) --\n");
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  const std::wstring dir = std::wstring(tmp) + L"qv_logarch_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
  CreateDirectoryW(dir.c_str(), nullptr);
  const std::wstring logs = dir + L"logs\\";
  auto writeFile = [](const std::wstring& p, const char* text) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD n = 0;
    if (h != INVALID_HANDLE_VALUE) WriteFile(h, text, static_cast<DWORD>(strlen(text)), &n, nullptr), CloseHandle(h);
  };
  auto setTime = [](const std::wstring& p, int minutes) {  // 2026-12-03 10:00 + minutes, UTC
    SYSTEMTIME st{2026, 12, 3, 3, 10, 0, 0, 0};
    FILETIME ft{};
    SystemTimeToFileTime(&st, &ft);
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime, u.HighPart = ft.dwHighDateTime;
    u.QuadPart += static_cast<ULONGLONG>(minutes) * 60ull * 10000000ull;
    ft.dwLowDateTime = u.LowPart, ft.dwHighDateTime = u.HighPart;
    HANDLE h = CreateFileW(p.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) SetFileTime(h, nullptr, nullptr, &ft), CloseHandle(h);
  };
  auto count = [&]() {
    int n = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((logs + L"DcsQvCull_*.log").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
      do ++n;
      while (FindNextFileW(h, &fd));
      FindClose(h);
    }
    return n;
  };
  const qvlogarch::Result none = qvlogarch::ArchivePrevious(dir, 3);
  bool ok = !none.copied && count() == 0;
  const std::wstring prev = dir + L"DcsQvCull.prev.log";
  for (int s = 0; s < 5; ++s) {  // five sessions, each archived at the next start, twice (a payload reload)
    writeFile(prev, "session");
    setTime(prev, s);
    const qvlogarch::Result a = qvlogarch::ArchivePrevious(dir, 3);
    const qvlogarch::Result b = qvlogarch::ArchivePrevious(dir, 3);
    ok = ok && a.copied && !b.copied;
  }
  FILETIME ft{};
  {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    GetFileAttributesExW(prev.c_str(), GetFileExInfoStandard, &fa);
    ft = fa.ftLastWriteTime;
  }
  const bool newestKept = GetFileAttributesW((logs + qvlogarch::NameFor(ft)).c_str()) != INVALID_FILE_ATTRIBUTES;
  ok = ok && count() == 3 && newestKept;
  // The key: deployed ini, the dev ini wins when given; clamped.
  const std::wstring ini = dir + L"a.ini", dev = dir + L"b.ini";
  WritePrivateProfileStringW(L"Log", L"ArchiveSessions", L"7", ini.c_str());
  WritePrivateProfileStringW(L"Log", L"ArchiveSessions", L"9999", dev.c_str());
  ok = ok && qvlogarch::ReadKeep(ini, L"") == 7 && qvlogarch::ReadKeep(ini, dev) == 500 &&
       qvlogarch::ReadKeep(dir + L"missing.ini", L"") == 0;
  // Clean up.
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW((logs + L"*").c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do
      if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((logs + fd.cFileName).c_str());
    while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  RemoveDirectoryW(logs.c_str());
  for (const std::wstring& f : {prev, ini, dev}) DeleteFileW(f.c_str());
  RemoveDirectoryW(dir.c_str());
  Check(ok, "log archive: nothing without a prev log; each session copied once under its write time (a second start "
            "of the same session copies nothing); newest 3 of 5 kept; the key from the deployed ini, the dev ini wins, "
            "clamped to 500");
}

}  // namespace logarchtest
