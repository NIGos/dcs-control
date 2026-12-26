// Runtime probe, edge mode: how much dearer one way of handing over is than today's, from short blocks in turn. The probe
// asks it while it measures (are more rounds needed?), the reader for the verdict.
#pragma once
#include "common.h"

struct TimeBlock { double ms = 0, mhz = 0; };                                                // milliseconds a refresh; the card's clock
struct TimeDifference { int rounds = 0, uneven = 0; double today = 0, more = 0, doubt = 99; }; // doubt: twice the error of the mean
// By round. A round counts only if both blocks ran at the same clock, or the clock is what is measured.
inline TimeDifference DifferenceOf(const std::map<int, TimeBlock>& today, const std::map<int, TimeBlock>& way) {
  TimeDifference d; std::vector<double> more;
  for (auto& t : today) { auto w = way.find(t.first); if (w == way.end()) continue;
    double a = t.second.mhz, b = w->second.mhz; if (fabs(a - b) > 0.05 * (a > b ? a : b)) { ++d.uneven; continue; }
    more.push_back(w->second.ms - t.second.ms); d.today += t.second.ms; }
  d.rounds = int(more.size()); if (!d.rounds) return d;
  d.today /= d.rounds; double var = 0; for (double m : more) d.more += m / d.rounds;
  for (double m : more) var += (m - d.more) * (m - d.more);
  if (d.rounds > 1) d.doubt = 2 * sqrt(var / (d.rounds - 1) / d.rounds);
  return d;
}
