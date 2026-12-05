// [Log] ArchiveSessions=N (default 0 = off; re-test 2026-12-03, perf audit RETESTS B/C): the loader keeps only the
// previous session's log (DcsQvCull.prev.log, replaced at every DCS start), so a pilot flight's counters were lost by
// the second relaunch. With N > 0 the payload copies DcsQvCull.prev.log once, at its start, into
// <module folder>\logs\DcsQvCull_<its last write time, local yyyyMMdd-HHmmss>.log (a name that exists already is not
// copied again: the same session), then keeps the newest N files of that family (by name = by time). The session's
// own log is archived at the next DCS start, next to the OFXR flight logs it belongs to by time. Nothing else is touched.
// Pure Win32 file calls on the payload worker, once per payload start; offline test: test/log_archive_test.h.
#pragma once
#include <windows.h>

#include <algorithm>
#include <string>
#include <vector>

namespace qvlogarch {

struct Result {
  std::wstring what;  // for the log line
  unsigned pruned = 0;
  bool copied = false;
};

// The key from the deployed ini, or from the developer ini when one is in use (it replaces the deployed one).
inline int ReadKeep(const std::wstring& deployedIni, const std::wstring& devIni) {
  const std::wstring& ini = devIni.empty() ? deployedIni : devIni;
  const int n = static_cast<int>(GetPrivateProfileIntW(L"Log", L"ArchiveSessions", 0, ini.c_str()));
  return std::clamp(n, 0, 500);
}

// The archive name of a file written at t (local time): DcsQvCull_yyyyMMdd-HHmmss.log.
inline std::wstring NameFor(const FILETIME& t) {
  FILETIME lt{};
  SYSTEMTIME st{};
  FileTimeToLocalFileTime(&t, &lt);
  FileTimeToSystemTime(&lt, &st);
  wchar_t b[64];
  swprintf_s(b, L"DcsQvCull_%04u%02u%02u-%02u%02u%02u.log", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
  return b;
}

// dir: the module folder (ends with a backslash).
inline Result ArchivePrevious(const std::wstring& dir, int keep) {
  Result r;
  const std::wstring prev = dir + L"DcsQvCull.prev.log";
  const std::wstring out = dir + L"logs\\";
  WIN32_FILE_ATTRIBUTE_DATA fa{};
  if (!GetFileAttributesExW(prev.c_str(), GetFileExInfoStandard, &fa)) {
    r.what = L"no DcsQvCull.prev.log (first start)";
  } else {
    CreateDirectoryW(out.c_str(), nullptr);
    const std::wstring name = NameFor(fa.ftLastWriteTime);
    const std::wstring to = out + name;
    if (GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES) {
      r.what = L"previous session already in logs\\" + name;
    } else if (CopyFileW(prev.c_str(), to.c_str(), TRUE)) {
      r.copied = true;
      r.what = L"previous session copied to logs\\" + name;
    } else {
      r.what = L"copy of DcsQvCull.prev.log failed (error " + std::to_wstring(GetLastError()) + L")";
    }
  }
  std::vector<std::wstring> names;
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW((out + L"DcsQvCull_*.log").c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  std::sort(names.begin(), names.end());
  for (size_t i = 0; keep > 0 && names.size() > static_cast<size_t>(keep) && i < names.size() - static_cast<size_t>(keep); ++i)
    r.pruned += DeleteFileW((out + names[i]).c_str()) ? 1u : 0u;
  return r;
}

}  // namespace qvlogarch
