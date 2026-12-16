// The pure part of dpc_meter.h: what a run of windows says, and when. Exit 0 = all passed.
#include <cstdio>

#include "dpc_meter.h"

static int g_fail = 0;
static void Check(bool ok, const char* what) { printf("%s %s\n", ok ? "PASS" : "FAIL", what), g_fail += !ok; }

int main() {
  dpcmeter::Run r;
  double done = 0;
  int at45 = -1, at100 = -1, at240 = -1;
  bool ended = false;
  for (int w = 0; w < 25; ++w) {  // a CPU stalled for 500 ms, read every 20 ms, crashing before any quiet window
    ended |= r.Feed(20, 20, &done);
    for (double m; (m = r.Passed()) > 0;) (m == 45 ? at45 : m == 100 ? at100 : at240) = w;
  }
  Check(!ended && at45 == 2 && at100 == 4 && at240 == 11, "a stall that never ends is reported while it runs: at 60, 100 and 240 ms");
  Check(r.Feed(0, 20, &done) && done == 500, "its end: the whole length");
  Check(r.Passed() == 0 && r.ms == 0 && r.marks == 0, "then a fresh run");
  Check(!r.Feed(0, 20, &done) && !r.Feed(4, 20, &done) && r.ms == 0, "ordinary DPC time (4 ms in 20) is no run");
  Check(!r.Feed(15.6, 20, &done) && r.Passed() == 0 && r.Feed(0, 20, &done) && done == 15.6, "one clock tick: a run of 15.6 ms, no line while it runs");
  Check(!r.Feed(500, 1100, &done) && r.Passed() == 45 && r.Passed() == 100 && r.Passed() == 240 && r.Passed() == 0,
        "the reader itself held up for 1.1 s: the 500 ms inside are still reported");
  return g_fail ? 1 : 0;
}
