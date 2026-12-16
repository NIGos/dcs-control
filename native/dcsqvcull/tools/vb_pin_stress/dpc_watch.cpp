// dpc_watch: the longest DPC burst per CPU while something else runs (a DCS start), without admin rights (dpc_meter.h).
//   dpc_watch --out FILE [--seconds N] [--pid P] [--min-ms 45]
// Writes a line when a burst that still runs passes 45, 100 and 240 ms (a crash follows the end of the long DPC within about
// 1 ms, so a line at the end would be lost), a line when one of at least min-ms ends, and a summary every 10 s and at the end, each flushed to the disk at once
// (write-through: what was written survives a blue screen). Ends after N seconds or when process P ends. One query of
// about 10 us every 20 ms, on any CPU but 0 and 1 (where the dumps have the stall); it touches neither the GPU nor DCS.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "dpc_meter.h"

static HANDLE g_out = INVALID_HANDLE_VALUE;
static void Line(const char* fmt, ...) {
  char b[512];
  SYSTEMTIME t;
  GetLocalTime(&t);
  int n = snprintf(b, sizeof b, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  va_list a;
  va_start(a, fmt);
  n += vsnprintf(b + n, sizeof b - n - 2, fmt, a);
  va_end(a);
  b[n++] = '\n', b[n] = 0;
  fputs(b, stdout);
  DWORD w;
  if (g_out != INVALID_HANDLE_VALUE) WriteFile(g_out, b, DWORD(n), &w, nullptr);
}

int main(int argc, char** argv) {
  const char* out = nullptr;
  double seconds = 600, minMs = 45;
  DWORD pid = 0;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!strcmp(argv[i], "--out")) out = argv[i + 1];
    else if (!strcmp(argv[i], "--seconds")) seconds = atof(argv[i + 1]);
    else if (!strcmp(argv[i], "--pid")) pid = strtoul(argv[i + 1], nullptr, 10);
    else if (!strcmp(argv[i], "--min-ms")) minMs = atof(argv[i + 1]);
  }
  if (out) g_out = CreateFileA(out, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, nullptr);
  if (out && g_out == INVALID_HANDLE_VALUE) return 2;
  HANDLE p = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
  if (pid && !p) return 3;
  dpcmeter::Meter m;
  if (!m.Open()) return 4;
  dpcmeter::PlaceWatcher();
  Line("dpc_watch: start, bursts of at least %.0f ms", minMs);
  const ULONGLONG t0 = GetTickCount64();
  ULONGLONG last = t0;
  int n45 = 0, n100 = 0;
  bool hit100 = false;  // also one that never ended
  for (;;) {
    const bool ended = p ? WaitForSingleObject(p, 20) == WAIT_OBJECT_0 : (Sleep(20), false);
    std::vector<dpcmeter::Burst> b, run;
    m.Sample(&b, &run);
    for (const auto& x : run) hit100 |= x.ms >= 100;
    for (const auto& x : run) Line("dpc_watch: RUNNING for %.0f ms now on CPU %d, %.1f s after the start", x.ms, x.cpu, double(GetTickCount64() - t0) / 1e3);
    for (const auto& x : b)
      if (x.ms >= minMs) ++n45, n100 += x.ms >= 100, Line("dpc_watch: BURST %.0f ms of DPC time on CPU %d, %.1f s after the start", x.ms, x.cpu, double(GetTickCount64() - t0) / 1e3);
    const ULONGLONG now = GetTickCount64();
    const bool done = ended || double(now - t0) >= seconds * 1e3;
    if (done || now - last >= 10000) {
      last = now;
      Line("dpc_watch: %s %.0f s: longest burst %.0f ms (CPU %d), %d of at least %.0f ms, %d of at least 100 ms, DPC time %.0f ms on all CPUs",
           done ? "end after" : "after", double(now - t0) / 1e3, m.longest.ms, m.longest.cpu, n45, minMs, n100, m.total);
    }
    if (done) return n100 || hit100 ? 10 : 0;
  }
}
