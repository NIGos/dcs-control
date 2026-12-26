"""early_limit.py (2026-12-23): the watchdog of a start whose verdict stands on the frame interval: early_generic's checks, and is the scene off the headset's limit? Round 20261223-0137 sat at
90 fps (p50 11.0 ms): there an interval cannot show a gain. Exit 3 (INVALID): the median interval of the last 20 s and more is within 3 % of the headset's own, or shorter.
  py -3 -I early_limit.py --early --arm <run>\\early --item <item>       early_ccull.py asks limit() too"""
import os
import re
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import early  # noqa: E402
import readout_block1 as rb  # noqa: E402


def limit(arm):
    """(problems, info)"""
    log = [str(x) for x in rb.lines(rb.qvlog(arm)) or []]
    hz = [float(m[1]) for x in log for m in [re.search(r'perf: headset at ([\d.]+) Hz', x)] if m]
    size = [m[1] for x in log for m in [re.search(r'Quad Views sizes periphery \d+x\d+, focus (\d+x\d+)', x)] if m]
    ft = [(float(m[1]), int(m[2])) for x in log for m in [re.search(r'perf: fps=[\d.]+ ft p50/p95=([\d.]+)/.*?gpu util=(\d+)%', x)] if m][-11:]
    if not hz or len(ft) < 5:
        return ['headset limit not checked: %d rate line(s), %d perf lines' % (len(hz), len(ft))], []
    own, med = 1000 / hz[-1], statistics.median(x for x, _ in ft)
    said = 'interval %.1f ms, the headset has %.1f ms (%.0f Hz), GPU %.0f %%, focus view %s' % (med, own, hz[-1], statistics.median(g for _, g in ft), size[-1] if size else 'size not in the log')
    return ([said + ': at the headset limit, the interval cannot show a gain'], []) if med <= 1.03 * own else ([], [said])


def main(argv):
    a = early.args(argv)
    probs, info = early.common(a.arm, a.min_fps, module=True, need_marks=False)
    p, i = limit(a.arm)
    return early.finish(probs + p, info + i)


if __name__ == '__main__':
    sys.exit(early.guarded(main, sys.argv[1:]))
