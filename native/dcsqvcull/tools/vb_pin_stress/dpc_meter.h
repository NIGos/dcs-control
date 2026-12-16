// Longest DPC burst per CPU, without admin rights (BSOD 2026-12-16): the kernel's own per-CPU DPC time
// (NtQuerySystemInformation class 8, SystemProcessorPerformanceInformation, documented in winternl.h; DpcTime is its
// first Reserved1 entry), read every few ms. A long DPC shows as one CPU whose DPC time grows by (nearly) the whole
// window, window after window; the sum of such a run of windows is the burst. The kernel adds DPC time per clock tick
// (up to 15.6 ms), so one burst is known to about a tick; below ~30 ms it says nothing (use the ETW recorder, dpc_etw.ps1).
// It cannot name the driver either, and 45 ms (three ticks) comes by chance about once in 4 minutes: judge on 100 ms and
// more. A start that crashes does so within about 1 ms of the END of its long DPC, so a burst is reported while it still
// runs (kMarks), by a thread kept off CPU 0 and 1, where the nine dumps have it (a stalled CPU runs no thread).
// Normal (3 ETW traces in flight, 206,698 nvlddmkm DPCs): none longer than 0.5 ms;
// the nine 0x139 dumps: 486-555 ms on one CPU.
#pragma once

#include <windows.h>
#include <winternl.h>

#include <cstdint>
#include <vector>

namespace dpcmeter {

constexpr double kMarks[] = {45, 100, 240};  // ms: hint, near miss, the driver's queue is full at 90 Hz

struct Burst {
  double ms = 0;      // DPC time of the run of busy windows
  int cpu = -1;
  int64_t endQpc = 0;
};

// The pure part: feeds one CPU's windows, returns a burst when a run of busy windows ends.
struct Run {
  double ms = 0;
  int marks = 0;  // how many of kMarks this run has passed
  // The next mark just passed (0: none). Asked after every Feed until it says 0.
  double Passed() {
    return marks < 3 && ms >= kMarks[marks] ? kMarks[marks++] : 0;
  }
  // dpcMs of DPC time in a window of wallMs. A window is busy when at least half of it was DPC time, or 45 ms of it (a
  // window made long by a reader that was held up itself must not hide a stall).
  bool Feed(double dpcMs, double wallMs, double* done) {
    const bool busy = wallMs > 0 && (dpcMs >= 0.5 * wallMs || dpcMs >= kMarks[0]);
    if (busy || (ms > 0 && dpcMs > 0)) ms += dpcMs;  // the window a run ends in belongs to it
    if (busy || ms == 0) return false;
    *done = ms;
    ms = 0, marks = 0;
    return true;
  }
};

class Meter {
 public:
  bool Open() {
    query_ = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation")));
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    now_.resize(si.dwNumberOfProcessors);
    last_.resize(si.dwNumberOfProcessors);
    runs_.resize(si.dwNumberOfProcessors);
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    freq_ = double(f.QuadPart);
    return query_ && Read(last_) && (lastQpc_ = Qpc(), true);
  }
  // One window (call every ~20 ms). ended gets every burst that ended in it, running a line for every mark a burst that
  // still runs has just passed.
  void Sample(std::vector<Burst>* ended, std::vector<Burst>* running) {
    if (!Read(now_)) return;
    const int64_t q = Qpc();
    const double wall = double(q - lastQpc_) * 1e3 / freq_;
    if (wall < 16.0) return;  // shorter than a clock tick: a whole tick's DPC time would look like a busy window
    lastQpc_ = q;
    for (size_t i = 0; i < now_.size(); ++i) {
      const double d = double(now_[i].Reserved1[0].QuadPart - last_[i].Reserved1[0].QuadPart) / 1e4;
      double done = 0;
      total += d;
      if (runs_[i].Feed(d, wall, &done)) {
        if (done > longest.ms) longest = {done, int(i), q};
        if (ended) ended->push_back({done, int(i), q});
      }
      while (runs_[i].Passed() > 0) {
        if (runs_[i].ms > longest.ms) longest = {runs_[i].ms, int(i), q};
        if (running) running->push_back({runs_[i].ms, int(i), q});
      }
    }
    last_.swap(now_);
  }
  static int64_t Qpc() {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
  }
  Burst longest;
  double total = 0;  // ms of DPC time on all CPUs since Open

 private:
  using Fn = LONG(NTAPI*)(ULONG, void*, ULONG, ULONG*);
  bool Read(std::vector<SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION>& v) {
    ULONG got = 0;
    return query_(8, v.data(), ULONG(v.size() * sizeof v[0]), &got) >= 0 && got == v.size() * sizeof v[0];
  }
  Fn query_ = nullptr;
  std::vector<SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION> now_, last_;
  std::vector<Run> runs_;
  int64_t lastQpc_ = 0;
  double freq_ = 1;
};

// The calling thread off CPU 0 and 1 and ahead of ordinary threads.
inline void PlaceWatcher() {
  DWORD_PTR p = 0, s = 0;
  if (GetProcessAffinityMask(GetCurrentProcess(), &p, &s) && (p & ~DWORD_PTR{3})) SetThreadAffinityMask(GetCurrentThread(), p & ~DWORD_PTR{3});
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
}

}  // namespace dpcmeter
