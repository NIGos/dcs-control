// Runtime probe: the graphics card's time a process has used, from Windows' own counter (what Task Manager shows as a
// percentage: "GPU Engine", Running Time, kept by the kernel for every process), and the card's clocks through NVML.
#pragma once
#include "common.h"
#include <pdh.h>
#include <pdhmsg.h>
#include <tlhelp32.h>
#include <algorithm>
#include <set>
#pragma comment(lib, "pdh.lib")

inline std::set<DWORD> ProcessesNamed(const std::string& name) {
  std::set<DWORD> found; HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return found;
  PROCESSENTRY32W e{sizeof(e)}; std::wstring want = Wide(name);
  for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e))
    if (!_wcsicmp(e.szExeFile, want.c_str())) found.insert(e.th32ProcessID);
  CloseHandle(snap); return found;
}

class GpuTime {
 public:
  struct Sample { double at = 0; std::map<std::string, double> ms; }; // seconds; milliseconds per kind of engine so far
  bool Open(const std::string& process) {
    pids_ = ProcessesNamed(process);
    return !pids_.empty() && PdhOpenQueryW(nullptr, 0, &query_) == ERROR_SUCCESS &&
           PdhAddEnglishCounterW(query_, L"\\GPU Engine(*)\\Running Time", 0, &counter_) == ERROR_SUCCESS;
  }
  bool Read(Sample& out) {
    out = Sample();
    if (!query_ || PdhCollectQueryData(query_) != ERROR_SUCCESS) return false;
    LARGE_INTEGER now, hz; QueryPerformanceCounter(&now); QueryPerformanceFrequency(&hz);
    out.at = double(now.QuadPart) / double(hz.QuadPart);
    DWORD bytes = 0, count = 0;
    if (PdhGetRawCounterArrayW(counter_, &bytes, &count, nullptr) != PDH_MORE_DATA) return false;
    std::vector<uint8_t> buffer(bytes); auto* items = reinterpret_cast<PDH_RAW_COUNTER_ITEM_W*>(buffer.data());
    if (PdhGetRawCounterArrayW(counter_, &bytes, &count, items) != ERROR_SUCCESS) return false;
    for (DWORD i = 0; i < count; ++i) { // pid_<n>_luid_<..>_phys_<n>_eng_<n>_engtype_<kind>
      unsigned long pid = 0; const wchar_t* kind = wcsstr(items[i].szName, L"engtype_");
      if (swscanf_s(items[i].szName, L"pid_%lu", &pid) != 1 || !kind || !pids_.count(pid)) continue;
      std::string name; for (const wchar_t* c = kind + 8; *c; ++c) name += char(*c);
      out.ms[name.empty() ? "other" : name] += double(items[i].RawValue.FirstValue) / 1e4; // counted in 100 ns
    }
    return !out.ms.empty();
  }
  ~GpuTime() { if (query_) PdhCloseQuery(query_); }

 private:
  std::set<DWORD> pids_; PDH_HQUERY query_ = nullptr; PDH_HCOUNTER counter_ = nullptr;
};

// Core and memory clock in MHz, 0 without an NVIDIA driver.
class GpuClocks {
 public:
  GpuClocks() {
    HMODULE m = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); if (!m) return;
    auto init = (int (*)())GetProcAddress(m, "nvmlInit_v2");
    auto device = (int (*)(unsigned, void**))GetProcAddress(m, "nvmlDeviceGetHandleByIndex_v2");
    clock_ = (int (*)(void*, int, unsigned*))GetProcAddress(m, "nvmlDeviceGetClockInfo");
    if (!init || !device || !clock_ || init() != 0 || device(0, &device_) != 0) device_ = nullptr;
  }
  unsigned Core() const { return Get(1); }
  unsigned Memory() const { return Get(2); }

 private:
  unsigned Get(int kind) const { unsigned mhz = 0; return device_ && clock_(device_, kind, &mhz) == 0 ? mhz : 0; }
  int (*clock_)(void*, int, unsigned*) = nullptr; void* device_ = nullptr;
};
