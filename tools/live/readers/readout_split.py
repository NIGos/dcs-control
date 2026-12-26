"""readout_split.py (2026-12-23): the verdict of night-1222-items3.json (written there on 2026-12-22, not changed): EmptyItemSkip in flight, from the engine's own pairs.
  py -3 -I readout_split.py --run <round>     writes readout-split.md / .json; exit 0 with any verdict

Lines 'empty items skip: split ... saved=<ms> watch_ms=<ms> net=<ms>' (32 frames with the items left out, 32 with DCS's whole calls, the same calls timed), one value a line, averaged by list
("empty items lever: list N along the way made"): the lines of one list are not independent. GO: the one-sided 95 % lower bound of net over the lists is above 0 and no KILLED line of the lever
stands in the log. NO-GO: the upper bound is at or below 0. KILLED: the lever took itself out: no GO, the reason is quoted, net stands beside it. OPEN: else. NO DATA: under 3 lists with lines."""
import argparse
import glob
import json
import math
import os
import re
import statistics as st
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bgrule  # noqa: E402,F401  (no verdict on a background flight)

T = {1: 6.314, 2: 2.920, 3: 2.353, 4: 2.132, 5: 2.015, 6: 1.943, 7: 1.895, 8: 1.860, 9: 1.833, 10: 1.812, 12: 1.782, 15: 1.753, 20: 1.725, 30: 1.697}


def read(log):
    cur, by, killed = 0, {}, []
    for l in open(log, encoding='utf-8', errors='replace'):
        if 'empty items' not in l:
            continue
        m = re.search(r'empty items lever: list (\d+) along the way made', l)
        if m:
            cur += 1
        m = re.search(r'empty items skip: split .*?\bnet=([+-]?[\d.]+)', l)
        if m:
            by.setdefault(cur, []).append(float(m[1]))
        if 'KILLED' in l:
            killed.append(l.strip()[:220])
    return by, killed


def judge(by, killed):
    v = [st.fmean(x) for _, x in sorted(by.items())]
    if len(v) < 3:
        return 'NO DATA', '%d list(s) with split lines' % len(v) + ('; ' + killed[0] if killed else ''), v
    m, h = st.fmean(v), T[max(k for k in T if k <= len(v) - 1)] * st.stdev(v) / math.sqrt(len(v))
    said = 'net %.3f ms a frame (one-sided 95 %% bounds %.3f and %.3f), %d lists, %d lines' % (m, m - h, m + h, len(v), sum(map(len, by.values())))
    if killed:
        return 'KILLED', said + '; ' + killed[0], v
    return ('GO' if m - h > 0 else 'NO-GO' if m + h <= 0 else 'OPEN'), said, v


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--run', required=True)
    a = p.parse_args()
    logs = glob.glob(os.path.join(glob.escape(a.run), 'rig', '*_*', 'DcsQvCull.log')) or glob.glob(os.path.join(glob.escape(a.run), 'DcsQvCull.log'))
    v, why, each = judge(*read(max(logs, key=os.path.getmtime))) if logs else ('NO DATA', 'no log', [])
    json.dump(dict(verdict='%s: %s' % (v, why), lists=each), open(os.path.join(a.run, 'readout-split.json'), 'w', encoding='utf-8'), indent=1)
    open(os.path.join(a.run, 'readout-split.md'), 'w', encoding='utf-8').write('# EmptyItemSkip in flight\n\n**%s**. %s\n\nPer list: %s\n' % (v, why, ', '.join('%.3f' % x for x in each)))
    print('VERDICT split: %s: %s' % (v, why))
    return 0


if __name__ == '__main__':
    sys.exit(main())
